// The SH-4's arithmetic with floats. A result is what it would be without end, rounded once: to the nearest, or towards zero. Its NaNs
// are the other way round than elsewhere: with the first bit of the fraction it is a signaling one.
#pragma STDC FP_CONTRACT OFF

enum { IsInexact = 1, IsUnderflow = 2, IsOverflow = 4, IsDivideByZero = 8, IsInvalid = 16, IsError = 32 };     // as in the three fields of FPSCR
enum Class { IsZero, IsNormal, IsInfinite, IsDenormal, IsQuiet, IsSignaling };
#define QUIET 0x7FBFFFFFu
#define QUIET_DOUBLE 0x7FF7FFFFFFFFFFFFull
#define SIGN 0x80000000u
#define SIGN_DOUBLE 0x8000000000000000ull

static float asFloat(uint32_t bits) { float value; memcpy(&value, &bits, 4); return value; }
static uint32_t bitsOf(float value) { uint32_t bits; memcpy(&bits, &value, 4); return bits; }
static double asDouble(uint64_t bits) { double value; memcpy(&value, &bits, 8); return value; }
static uint64_t bitsOfDouble(double value) { uint64_t bits; memcpy(&bits, &value, 8); return bits; }

static enum Class classOf(const SH4 *cpu, uint32_t *bits) { // what is treated as zero becomes it
    uint32_t size = *bits & ~SIGN;
    if (size < 0x00800000) { if (size && !(cpu->fpscr & SH4FlushDenormals)) return IsDenormal; *bits &= SIGN; return IsZero; }
    return size < 0x7F800000 ? IsNormal : size == 0x7F800000 ? IsInfinite : size < 0x7FC00000 ? IsQuiet : IsSignaling;
}
static enum Class classOfDouble(const SH4 *cpu, uint64_t *bits) {
    uint64_t size = *bits & ~SIGN_DOUBLE;
    if (size < 0x0010000000000000) { if (size && !(cpu->fpscr & SH4FlushDenormals)) return IsDenormal; *bits &= SIGN_DOUBLE; return IsZero; }
    return size < 0x7FF0000000000000 ? IsNormal : size == 0x7FF0000000000000 ? IsInfinite : size < 0x7FF8000000000000 ? IsQuiet : IsSignaling;
}

// What an instruction found out. 0: the program wants to hear of that, so the result is not kept. could: what the kind of instruction may
// bring about, which is enough for the SH-4 if the program has asked for one of these, whether it came to pass or not.
static int conclude(SH4 *cpu, uint32_t found, uint32_t could) {
    uint32_t wanted = cpu->fpscr >> 7 & 31;
    cpu->fpscr = (cpu->fpscr & ~0x3F000u) | found << 12 | (found & 31) << 2;
    if (!(found & IsError) && !(found & wanted & (IsInvalid | IsDivideByZero)) && !(could & wanted)) return 1;
    cpu->fault = 0x120;
    return 0;
}

// `value` + `rest`, where the rest is less than half of the value's last bit, and only its sign counts.
static uint32_t toSingle(const SH4 *cpu, double value, double rest, uint32_t *found) {
    uint64_t bits = bitsOfDouble(value);
    if (rest != 0) { // the last bit says that there is more: then it is rounded only once
        if ((rest < 0) != (value < 0)) bits--;
        value = asDouble(bits | 1);
    }
    uint32_t sign = (uint32_t)(bits >> 32) & SIGN, result = bitsOf((float)value) & ~SIGN;
    double size = value < 0 ? -value : value;
    if (cpu->fpscr & SH4ToZero) {
        if (size >= 340282366920938463463374607431768211456.0) { *found |= IsOverflow | IsInexact; return sign | 0x7F7FFFFF; }
        if ((double)asFloat(result) > size) result--;
    } else if (result == 0x7F800000) { *found |= IsOverflow | IsInexact; return sign | result; }
    if ((double)asFloat(result) != size) *found |= IsInexact;
    if (result < 0x00800000) {
        if (result && cpu->fpscr & SH4FlushDenormals) { *found |= IsInexact; result = 0; }
        if (*found & IsInexact) *found |= IsUnderflow;
    }
    return sign | result;
}
// The same for a double that was rounded to the nearest already.
static uint64_t toDouble(const SH4 *cpu, double value, double rest, uint32_t *found) {
    uint64_t bits = bitsOfDouble(value), sign = bits & SIGN_DOUBLE, size = bits & ~SIGN_DOUBLE;
    int isToZero = cpu->fpscr & SH4ToZero;
    if (size == 0x7FF0000000000000) { *found |= IsOverflow | IsInexact; return bits - (uint64_t)(isToZero != 0); }
    if (rest != 0) {
        *found |= IsInexact;
        if (isToZero && size && (rest < 0) != (sign != 0)) size--;
    }
    if (size < 0x0010000000000000) {
        if (size && cpu->fpscr & SH4FlushDenormals) { *found |= IsInexact; size = 0; }
        if (*found & IsInexact) *found |= IsUnderflow;
    }
    return sign | size;
}

static double sumRest(double one, double other, double sum) { // what one + other is more than `sum`
    double part = sum - one;
    return (one - (sum - part)) + (other - part);
}
static int exponentOf(double value) { return (int)(bitsOfDouble(value) >> 52 & 0x7FF) - 1023; }
static double powerOfTwo(int exponent) { return asDouble((uint64_t)(exponent + 1023) << 52); }
static double scaled(double value, int exponent) { int half = exponent / 2; return value * powerOfTwo(half) * powerOfTwo(exponent - half); }

enum Operation { DoAdd, DoSubtract, DoMultiply, DoDivide };

// What comes out of the kinds of the two alone, which is the same for both sizes; -1: it has to be calculated. outcome: 0 zero, 1 infinite, 2 NaN, 3 the first, 4 the second.
enum Outcome { ToCalculate = -1, OutZero, OutInfinite, OutQuiet, OutLeft, OutRight, OutNothing };
static enum Outcome outcomeOf(enum Operation operation, enum Class left, enum Class right, int isOpposite, uint32_t *found) { // isOpposite: of the signs, for a sum as it is added
    if (left == IsSignaling || right == IsSignaling) { *found = IsInvalid; return OutQuiet; }
    if (left == IsQuiet || right == IsQuiet) return OutQuiet;
    if (operation == DoDivide && right == IsZero && left == IsDenormal) { *found = IsDivideByZero; return OutInfinite; }
    if (left == IsDenormal || right == IsDenormal) { *found = IsError; return OutNothing; }
    switch (operation) {
    case DoAdd: case DoSubtract:
        if (left == IsInfinite) { if (right == IsInfinite && isOpposite) { *found = IsInvalid; return OutQuiet; } return OutLeft; }
        return right == IsInfinite ? OutRight : ToCalculate;
    case DoMultiply:
        if (left == IsInfinite || right == IsInfinite) { if (left == IsZero || right == IsZero) { *found = IsInvalid; return OutQuiet; } return OutInfinite; }
        return left == IsZero || right == IsZero ? OutZero : ToCalculate;
    default:
        if ((left == IsZero && right == IsZero) || (left == IsInfinite && right == IsInfinite)) { *found = IsInvalid; return OutQuiet; }
        if (left == IsInfinite) return OutInfinite;
        if (right == IsZero) { *found = IsDivideByZero; return OutInfinite; }
        return left == IsZero || right == IsInfinite ? OutZero : ToCalculate;
    }
}

static void calculate(SH4 *cpu, enum Operation operation, int m, int n) {
    uint32_t left = cpu->f[n], right = cpu->f[m], found = 0, result = 0;
    enum Class leftClass = classOf(cpu, &left), rightClass = classOf(cpu, &right);
    if (operation == DoSubtract) right ^= SIGN;
    uint32_t sign = (left ^ right) & SIGN;
    enum Outcome outcome = outcomeOf(operation, leftClass, rightClass, sign != 0, &found);
    double one = asFloat(left), other = asFloat(right), value, rest = 0;
    switch (outcome) {
    case OutZero: result = sign; break;
    case OutInfinite: result = sign | 0x7F800000; break;
    case OutQuiet: result = QUIET; break;
    case OutLeft: result = left; break;
    case OutRight: result = right; break;
    case OutNothing: break;
    case ToCalculate:
        if (operation == DoMultiply) value = one * other;
        else if (operation == DoDivide) { value = one / other; rest = fma(-value, other, one); if (other < 0) rest = -rest; }
        else { value = one + other; rest = sumRest(one, other, value); }
        result = toSingle(cpu, value, rest, &found);
    }
    if (conclude(cpu, found, outcome == ToCalculate ? IsOverflow | IsUnderflow | IsInexact : 0)) cpu->f[n] = result;
}

static uint64_t pairOf(const SH4 *cpu, int n) { return (uint64_t)cpu->f[n] << 32 | cpu->f[n + 1]; }
static void setPair(SH4 *cpu, int n, uint64_t bits) { cpu->f[n] = (uint32_t)(bits >> 32); cpu->f[n + 1] = (uint32_t)bits; }

static void calculateDouble(SH4 *cpu, enum Operation operation, int m, int n) {
    uint64_t left = pairOf(cpu, n), right = pairOf(cpu, m), result = 0;
    uint32_t found = 0;
    enum Class leftClass = classOfDouble(cpu, &left), rightClass = classOfDouble(cpu, &right);
    if (operation == DoSubtract) right ^= SIGN_DOUBLE;
    uint64_t sign = (left ^ right) & SIGN_DOUBLE;
    enum Outcome outcome = outcomeOf(operation, leftClass, rightClass, sign != 0, &found);
    double one = asDouble(left), other = asDouble(right), value, rest = 0;
    int from = exponentOf(one), to = exponentOf(other);
    switch (outcome) {
    case OutZero: result = sign; break;
    case OutInfinite: result = sign | 0x7FF0000000000000; break;
    case OutQuiet: result = QUIET_DOUBLE; break;
    case OutLeft: result = left; break;
    case OutRight: result = right; break;
    case OutNothing: break;
    case ToCalculate: // the rest of a product and of a quotient is found where nothing gets too small
        if (operation == DoMultiply) {
            value = one * other;
            if ((bitsOfDouble(value) & ~SIGN_DOUBLE) != 0x7FF0000000000000) rest = fma(scaled(one, -from), scaled(other, -to), -scaled(value, -from - to));
        } else if (operation == DoDivide) {
            value = one / other;
            if ((bitsOfDouble(value) & ~SIGN_DOUBLE) != 0x7FF0000000000000) rest = fma(-scaled(value, to - from), scaled(other, -to), scaled(one, -from));
            if (other < 0) rest = -rest;
        } else { value = one + other; if ((bitsOfDouble(value) & ~SIGN_DOUBLE) != 0x7FF0000000000000) rest = sumRest(one, other, value); }
        result = toDouble(cpu, value, rest, &found);
        if (operation >= DoMultiply) result = (result & ~SIGN_DOUBLE) | sign;
    }
    if (conclude(cpu, found, outcome == ToCalculate ? IsOverflow | IsUnderflow | IsInexact : 0)) setPair(cpu, n, result);
}

static void squareRoot(SH4 *cpu, int n) {
    uint32_t found = 0;
    if (cpu->fpscr & SH4Double) {
        uint64_t bits = pairOf(cpu, n), result = bits;
        enum Class class = classOfDouble(cpu, &bits);
        int isToCalculate = 0;
        if (class == IsQuiet) result = QUIET_DOUBLE;
        else if (class == IsSignaling || (class != IsZero && bits & SIGN_DOUBLE)) { found = IsInvalid; result = QUIET_DOUBLE; }
        else if (class == IsDenormal) found = IsError;
        else if (class == IsZero) result = bits;
        else if (class == IsNormal) {
            double value = asDouble(bits), root = sqrt(value);
            int half = exponentOf(value) / 2;
            double small = scaled(root, -half);
            result = toDouble(cpu, root, fma(-small, small, scaled(value, -half * 2)), &found);
            isToCalculate = 1;
        }
        if (conclude(cpu, found, isToCalculate ? IsInexact : 0)) setPair(cpu, n, result);
        return;
    }
    uint32_t bits = cpu->f[n], result = bits;
    enum Class class = classOf(cpu, &bits);
    int isToCalculate = 0;
    if (class == IsQuiet) result = QUIET;
    else if (class == IsSignaling || (class != IsZero && bits & SIGN)) { found = IsInvalid; result = QUIET; }
    else if (class == IsDenormal) found = IsError;
    else if (class == IsZero) result = bits;
    else if (class == IsNormal) {
        double value = asFloat(bits), root = sqrt(value);
        result = toSingle(cpu, root, fma(-root, root, value), &found);
        isToCalculate = 1;
    }
    if (conclude(cpu, found, isToCalculate ? IsInexact : 0)) cpu->f[n] = result;
}

static void multiplyAndAdd(SH4 *cpu, int m, int n) { // FR0 * FRm + FRn, rounded once
    uint32_t one = cpu->f[0], other = cpu->f[m], more = cpu->f[n], found = 0, result = 0;
    enum Class oneClass = classOf(cpu, &one), otherClass = classOf(cpu, &other), moreClass = classOf(cpu, &more);
    uint32_t sign = (one ^ other) & SIGN;
    int isToCalculate = 0, isInfinite = oneClass == IsInfinite || otherClass == IsInfinite;
    if (oneClass == IsSignaling || otherClass == IsSignaling || moreClass == IsSignaling) { found = IsInvalid; result = QUIET; }
    else if (oneClass == IsQuiet || otherClass == IsQuiet) result = QUIET;
    else if (isInfinite && (oneClass == IsZero || otherClass == IsZero)) { found = IsInvalid; result = QUIET; }
    else if (moreClass == IsQuiet) result = QUIET;
    else if (oneClass == IsDenormal || otherClass == IsDenormal || moreClass == IsDenormal) found = IsError;
    else if (isInfinite) { if (moreClass == IsInfinite && (sign ^ more) & SIGN) { found = IsInvalid; result = QUIET; } else result = sign | 0x7F800000; }
    else if (moreClass == IsInfinite) result = more;
    else if (oneClass == IsZero || otherClass == IsZero) result = moreClass == IsZero ? sign & more : more;
    else {
        double product = (double)asFloat(one) * asFloat(other), add = asFloat(more), value = product + add;
        result = toSingle(cpu, value, sumRest(product, add, value), &found);
        isToCalculate = 1;
    }
    if (conclude(cpu, found, isToCalculate ? IsOverflow | IsUnderflow | IsInexact : 0)) cpu->f[n] = result;
}

// The sum of four products, each `step` apart in one of them. The processor leaves out what is small; this does not.
static uint32_t innerProduct(const SH4 *cpu, const uint32_t *one, int step, const uint32_t *other, uint32_t *found) {
    double sum = 0;
    int infinities = 0, isQuiet = 0, isInvalid = 0;
    uint32_t signs = SIGN;          // of a sum of nothing but zeros
    for (int index = 0; index < 4; index++) {
        uint32_t left = one[index * step], right = other[index];
        enum Class leftClass = classOf(cpu, &left), rightClass = classOf(cpu, &right);
        uint32_t sign = (left ^ right) & SIGN;
        if (leftClass == IsSignaling || rightClass == IsSignaling) isInvalid = 1;
        else if (leftClass == IsQuiet || rightClass == IsQuiet) isQuiet = 1;
        else if (leftClass == IsInfinite || rightClass == IsInfinite) { if (leftClass == IsZero || rightClass == IsZero) isInvalid = 1; else infinities |= sign ? 2 : 1; }
        else { sum += (double)asFloat(left) * asFloat(right); if (!sign) signs = 0; }
    }
    if (isInvalid || (!isQuiet && infinities == 3)) { *found |= IsInvalid; return QUIET; }
    if (isQuiet) return QUIET;
    if (infinities) return infinities == 2 ? 0xFF800000 : 0x7F800000;
    *found |= IsInexact;            // always, as it is not exact there
    if (sum == 0) return signs;
    uint32_t own = 0, result = toSingle(cpu, sum, 0, &own);
    *found |= own;
    return result;
}

static void compare(SH4 *cpu, int m, int n, int isGreater) {
    int isInvalid, isUnordered, isSo;
    if (cpu->fpscr & SH4Double) {
        uint64_t left = pairOf(cpu, n & 14), right = pairOf(cpu, m & 14);
        enum Class leftClass = classOfDouble(cpu, &left), rightClass = classOfDouble(cpu, &right);
        isInvalid = leftClass == IsSignaling || rightClass == IsSignaling;
        isUnordered = leftClass >= IsQuiet || rightClass >= IsQuiet;
        isSo = isGreater ? asDouble(left) > asDouble(right) : asDouble(left) == asDouble(right);
    } else {
        uint32_t left = cpu->f[n], right = cpu->f[m];
        enum Class leftClass = classOf(cpu, &left), rightClass = classOf(cpu, &right);
        isInvalid = leftClass == IsSignaling || rightClass == IsSignaling;
        isUnordered = leftClass >= IsQuiet || rightClass >= IsQuiet;
        isSo = isGreater ? asFloat(left) > asFloat(right) : asFloat(left) == asFloat(right);
    }
    if (conclude(cpu, isInvalid || (isGreater && isUnordered) ? IsInvalid : 0, 0)) cpu->t = !isUnordered && isSo;
}

static void toInteger(SH4 *cpu, int m) {
    double value;
    int isNumber;
    if (cpu->fpscr & SH4Double) { uint64_t bits = pairOf(cpu, m & 14); isNumber = classOfDouble(cpu, &bits) < IsQuiet; value = asDouble(bits); }
    else { uint32_t bits = cpu->f[m]; isNumber = classOf(cpu, &bits) < IsQuiet; value = asFloat(bits); }
    int isAbove = isNumber && value >= 2147483648.0, isBelow = !isNumber || value <= -2147483649.0;
    if (conclude(cpu, isAbove || isBelow ? IsInvalid : 0, 0)) cpu->fpul = isAbove ? 0x7FFFFFFF : isBelow ? SIGN : (uint32_t)(int32_t)value;
}
static void fromInteger(SH4 *cpu, int n) {
    double value = (int32_t)cpu->fpul;
    uint32_t found = 0;
    if (cpu->fpscr & SH4Double) { conclude(cpu, 0, 0); setPair(cpu, n & 14, bitsOfDouble(value)); return; }
    uint32_t result = toSingle(cpu, value, 0, &found);
    if (conclude(cpu, found, IsInexact)) cpu->f[n] = result;
}
static void narrow(SH4 *cpu, int m) {
    uint64_t bits = pairOf(cpu, m);
    enum Class class = classOfDouble(cpu, &bits);
    uint32_t found = 0, result = 0, sign = (uint32_t)(bits >> 32) & SIGN;
    if (class == IsZero) result = sign;
    else if (class == IsInfinite) result = sign | 0x7F800000;
    else if (class >= IsQuiet) { result = QUIET; if (class == IsSignaling) found = IsInvalid; }
    else if (class == IsDenormal) found = IsError;
    else result = toSingle(cpu, asDouble(bits), 0, &found);
    if (conclude(cpu, found, class <= IsNormal ? IsOverflow | IsUnderflow | IsInexact : 0)) cpu->fpul = result;
}
static void widen(SH4 *cpu, int n) {
    uint32_t bits = cpu->fpul, found = 0;
    enum Class class = classOf(cpu, &bits);
    uint64_t result = class >= IsQuiet ? QUIET_DOUBLE : bitsOfDouble(asFloat(bits));
    if (class == IsSignaling) found = IsInvalid; else if (class == IsDenormal) found = IsError;
    if (conclude(cpu, found, 0)) setPair(cpu, n, result);
}

// These two are in the Dreamcast's processor, but not in the manual: near enough, they are what their names say.
static void inverseRoot(SH4 *cpu, int n) {
    uint32_t bits = cpu->f[n], found = 0, result = 0;
    enum Class class = classOf(cpu, &bits);
    if (class == IsQuiet) result = QUIET;
    else if (class == IsZero) { found = IsDivideByZero; result = bits | 0x7F800000; }
    else if (class == IsSignaling || bits & SIGN) { found = IsInvalid; result = QUIET; }
    else if (class == IsDenormal) found = IsError;
    else if (class == IsNormal) { result = toSingle(cpu, 1 / sqrt((double)asFloat(bits)), 0, &found); found = IsInexact; }
    if (conclude(cpu, found, class == IsNormal ? IsInexact : 0)) cpu->f[n] = result;
}
static void sineAndCosine(SH4 *cpu, int n) { // of FPUL's lower half, of which 65536 are a full turn
    static const double quarters[5] = { 0, 1, 0, -1, 0 };
    uint32_t angle = cpu->fpul & 0xFFFF, quarter = angle >> 14;
    double way = (angle & 0x3FFF) * (6.283185307179586 / 65536), sine = angle & 0x3FFF ? sin(way) : 0, cosine = angle & 0x3FFF ? cos(way) : 1;
    double up = quarters[(quarter + 1) & 3], along = quarters[quarter];     // the cosine and the sine of the quarters before it
    if (!conclude(cpu, IsInexact, IsInexact)) return;
    cpu->f[n] = bitsOf((float)(along * cosine + up * sine + 0.0));
    cpu->f[n + 1] = bitsOf((float)(up * cosine - along * sine + 0.0));
}
