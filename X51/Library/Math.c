// Mathematics, by argument reduction and short series.
#include <math.h>
#include <stdint.h>

typedef union { double value; uint64_t bits; } DoubleBits;
#define SIGN_BIT 0x8000000000000000ull
#define ENDLESS_BITS 0x7FF0000000000000ull

// x * y + z, rounded once.
static inline double fused(double x, double y, double z) {
    double result;
#ifdef __aarch64__
    __asm__("fmadd %d0, %d1, %d2, %d3" : "=w"(result) : "w"(x), "w"(y), "w"(z));
#elif defined(__powerpc__)
    __asm__("fmadd %0, %1, %2, %3" : "=d"(result) : "d"(x), "d"(y), "d"(z));
#else
    result = __builtin_fma(x, y, z);
#endif
    return result;
}

#undef fabs
#undef floor
#undef ceil
#undef fmin
#undef fmax
#undef fma
double fma(double x, double y, double z) { return fused(x, y, z); }
double fabs(double x) { return __builtin_fabs(x); }
double copysign(double x, double sign) {
    DoubleBits number = { x }, other = { sign };
    number.bits = (number.bits & ~SIGN_BIT) | (other.bits & SIGN_BIT);
    return number.value;
}

// MARK: - Whole numbers

#define NO_FRACTION 4503599627370496.0      // from here on every double is whole
double rint(double x) {
    if (!(fabs(x) < NO_FRACTION)) return x;
    double shift = copysign(NO_FRACTION, x);
    volatile double shifted = x + shift;    // rounded there, which must not be left out
    return copysign(shifted - shift, x);
}
double floor(double x) { double whole = rint(x); return whole > x ? copysign(whole - 1, x) : whole; }
double ceil(double x) { return -floor(-x); }
double trunc(double x) { return x < 0 ? ceil(x) : floor(x); }
double round(double x) {
    double whole = trunc(x);
    return fabs(x - whole) >= 0.5 ? whole + copysign(1, x) : whole;     // for endless ones the difference is no number
}
long lrint(double x) { return (long)rint(x); }
double fmin(double x, double y) { return isnan(x) || y < x ? y : x; }
double fmax(double x, double y) { return isnan(x) || y > x ? y : x; }

double frexp(double x, int *exponent) {
    DoubleBits number = { x };
    int stated = (int)(number.bits >> 52 & 0x7FF);
    *exponent = 0;
    if (x == 0 || stated == 0x7FF) return x;
    if (!stated) { x = frexp(x * 18014398509481984.0, exponent); *exponent -= 54; return x; }
    *exponent = stated - 1022;
    number.bits = (number.bits & ~ENDLESS_BITS) | 0x3FE0000000000000ull;
    return number.value;
}
static double powerOfTwo(int exponent) { DoubleBits power = { .bits = (uint64_t)(exponent + 1023) << 52 }; return power.value; }
double scalbn(double x, int exponent) {
    if (exponent > 1023) { x *= powerOfTwo(1023); exponent -= 1023; if (exponent > 1023) { x *= powerOfTwo(1023); exponent = exponent > 2046 ? 1023 : exponent - 1023; } }
    // Down in steps that lose nothing before the last one.
    if (exponent < -1022) { x *= powerOfTwo(-969); exponent += 969; if (exponent < -1022) { x *= powerOfTwo(-969); exponent = exponent < -1991 ? -1022 : exponent + 969; } }
    return x * powerOfTwo(exponent);
}
double ldexp(double x, int exponent) { return scalbn(x, exponent); }

// What is left of x after taking away y as often as it goes, exactly: bit by bit.
double fmod(double x, double y) {
    DoubleBits left = { fabs(x) }, right = { fabs(y) };
    if (isnan(x) || isnan(y) || isinf(x) || y == 0) return (x * y) / (x * y);
    if (left.value < right.value) return x;
    if (left.value < 9007199254740992.0 && right.value >= 1) { // the quotient is exact enough, and so is what is taken away
        double quotient = floor(left.value / right.value), rest = fused(-quotient, right.value, left.value);
        if (rest < 0) rest += right.value;
        if (rest >= right.value) rest -= right.value;
        return copysign(rest, x);
    }
    int leftExponent, rightExponent;
    uint64_t rest = (uint64_t)scalbn(frexp(left.value, &leftExponent), 53), divisor = (uint64_t)scalbn(frexp(right.value, &rightExponent), 53);
    for (int step = leftExponent - rightExponent; step >= 0; step--) {
        if (rest >= divisor) rest -= divisor;
        if (step) rest <<= 1;
    }
    return copysign(scalbn((double)rest, rightExponent - 53), x);
}

// MARK: - Roots

double sqrt(double x) {
#ifdef __aarch64__
    double root;
    __asm__("fsqrt %d0, %d1" : "=w"(root) : "w"(x));
    return root;
#else
    if (!(x > 0)) return x == 0 ? x : (x - x) / (x - x);
    if (isinf(x)) return x;
    if (x < 1e-300) return sqrt(x * 18014398509481984.0) / 134217728.0;
    DoubleBits guess = { x };
    guess.bits = (guess.bits >> 1) + 0x1FF8000000000000ull;
    double root = guess.value;
    for (int step = 0; step < 4; step++) root = 0.5 * (root + x / root);
    return root + fused(-root, root, x) / (2 * root);       // the last bit too
#endif
}
double cbrt(double x) {
    int exponent;
    if (x == 0 || !isfinite(x)) return x;
    double part = frexp(fabs(x), &exponent), root;
    while (exponent % 3) { part *= 0.5; exponent++; }
    root = 0.4 + 0.6 * part;
    for (int step = 0; step < 6; step++) root -= (root * root * root - part) / (3 * root * root);
    return copysign(scalbn(root, exponent / 3), x);
}
double hypot(double x, double y) {
    x = fabs(x); y = fabs(y);
    if (isinf(x) || isinf(y)) return HUGE_VAL;
    if (isnan(x) || isnan(y)) return x + y;
    if (x < y) { double other = x; x = y; y = other; }
    if (x == 0 || y == 0) return x;
    return x * sqrt(1 + (y / x) * (y / x));
}

// MARK: - Angles

// sine and cosine of |x| <= pi/4
static double sineSeries(double x) {
    double square = x * x;
    return x + x * square * (-1.0 / 6 + square * (1.0 / 120 + square * (-1.0 / 5040 + square * (1.0 / 362880 + square * (-1.0 / 39916800 + square * (1.0 / 6227020800.0 - square / 1307674368000.0))))));
}
static double cosineSeries(double x) {
    double square = x * x;
    return 1 + square * (-0.5 + square * (1.0 / 24 + square * (-1.0 / 720 + square * (1.0 / 40320 + square * (-1.0 / 3628800 + square * (1.0 / 479001600 + square * (-1.0 / 87178291200.0 + square / 20922789888000.0)))))));
}
static double quarterTurn(double x, int quarters) {
    if (!isfinite(x)) return x - x;
    if (x == 0 && !quarters) return x;
    if (fabs(x) > 1e9) x = fmod(x, 2 * M_PI);       // where one turn is hardly told from the next
    double turns = rint(x / (M_PI / 2));
    double rest = ((x - turns * 1.57079632673412561417) - turns * 6.07710050630396597660e-11) - turns * 2.02226624879595063154e-21;
    int quarter = ((int)fmod(turns, 4) + 4 + quarters) & 3;
    double value = quarter & 1 ? cosineSeries(rest) : sineSeries(rest);
    return quarter & 2 ? -value : value;
}
double sin(double x) { return quarterTurn(x, 0); }
double cos(double x) { return quarterTurn(x, 1); }
double tan(double x) { return sin(x) / cos(x); }

double atan(double x) {
    if (x < 0) return -atan(-x);
    if (x == 0) return x;
    if (x > 1) return M_PI / 2 - atan(1 / x);
    double offset = 0;
    if (x > 0.4142135623730951) { x = (x - 1) / (x + 1); offset = M_PI / 4; }
    // halve the angle once more, then the series
    x = x / (1 + sqrt(1 + x * x));
    double square = x * x, sum = 0;
    for (int term = 23; term > 0; term -= 2) sum = 1.0 / term - square * sum;
    return offset + 2 * x * sum;
}
double atan2(double y, double x) {
    if (isnan(x) || isnan(y)) return x + y;
    if (isinf(x) && isinf(y)) return copysign(x > 0 ? M_PI / 4 : 3 * M_PI / 4, y);
    if (y == 0) return x > 0 || (x == 0 && !signbit(x)) ? y : copysign(M_PI, y);
    if (x > 0) return atan(y / x);
    if (x < 0) return y < 0 ? atan(y / x) - M_PI : atan(y / x) + M_PI;
    return copysign(M_PI / 2, y);
}
double asin(double x) { return x == 0 ? x : fabs(x) == 1 ? copysign(M_PI / 2, x) : atan(x / sqrt((1 - x) * (1 + x))); }
double acos(double x) { return x == -1 ? M_PI : 2 * atan(sqrt((1 - x) / (1 + x))); }

// MARK: - Powers and logarithms

#define NATURAL_LOG_OF_2 0.69314718055994530942
#define LOG_OF_2_HIGH 6.93147180369123816490e-01     // its first bits, so that small whole numbers of them are exact
#define LOG_OF_2_LOW 1.90821492927058770002e-10

// e^(x + more), `more` being far smaller.
static double exponential(double x, double more) {
    if (isnan(x)) return x;
    if (x > 709.79) return HUGE_VAL;
    if (x < -745.2) return 0;
    double power = rint(x / NATURAL_LOG_OF_2), high = x - power * LOG_OF_2_HIGH, rest = high - power * LOG_OF_2_LOW + more, sum = 1;
    for (int term = 14; term > 1; term--) sum = 1 + rest * sum / term;
    return scalbn(1 + rest * sum, (int)power);
}
double exp(double x) { return exponential(x, 0); }
double expm1(double x) {
    if (fabs(x) > 0.5) return exp(x) - 1;
    double sum = 1;
    for (int term = 16; term > 1; term--) sum = 1 + x * sum / term;
    return x * sum;
}

// The logarithm of x > 0 in two parts, the second for what does not fit into the first.
static double logarithm(double x, double *more) {
    int exponent;
    double part = frexp(x, &exponent);
    if (part < 0.70710678118654752) { part *= 2; exponent--; }
    double above = part - 1, below = part + 1, ratio = above / below;
    double lost = ((part - (below - 1)) * -ratio + fused(-ratio, below, above)) / below;    // of the division
    double square = ratio * ratio, sum = 0;
    for (int term = 23; term > 1; term -= 2) sum = 1.0 / term + square * sum;
    double first = exponent * LOG_OF_2_HIGH, second = 2 * ratio, result = first + second;
    double rest = (fabs(first) >= fabs(second) ? first - result + second : second - result + first) + 2 * ratio * square * sum + 2 * lost + exponent * LOG_OF_2_LOW;
    double whole = result + rest;
    *more = result - whole + rest;
    return whole;
}
static int hasNoLogarithm(double x, double *instead) {
    if (x > 0 && !isinf(x)) return 0;
    *instead = x == 0 ? -HUGE_VAL : x < 0 ? (x - x) / (x - x) : x;
    return 1;
}
double log(double x) { double more; return hasNoLogarithm(x, &more) ? more : logarithm(x, &more); }
double log1p(double x) {
    if (fabs(x) > 0.25) return log(1 + x);
    double ratio = x / (2 + x), square = ratio * ratio, sum = 0;
    if (x == 0) return x;
    for (int term = 25; term > 0; term -= 2) sum = 1.0 / term + square * sum;
    return 2 * ratio * sum;
}
double log2(double x) {
    double instead;
    int exponent;
    if (hasNoLogarithm(x, &instead)) return instead;
    double part = frexp(x, &exponent);
    return part == 0.5 ? exponent - 1 : log(x) / NATURAL_LOG_OF_2;
}
double log10(double x) {
    double more;
    if (hasNoLogarithm(x, &more)) return more;
    double result = logarithm(x, &more) / 2.30258509299404568402, whole = rint(result);
    return fabs(result - whole) < 1e-14 * fabs(whole) && whole > 0 && whole < 23 && pow(10, whole) == x ? whole : result;
}
double pow(double x, double y) {
    if (y == 0 || x == 1) return 1;
    if (isnan(x) || isnan(y)) return x + y;
    int isWhole = floor(y) == y, isOdd = isWhole && fabs(y) < 9007199254740992.0 && fmod(y, 2) != 0;
    if (isinf(y)) return fabs(x) == 1 ? 1 : (fabs(x) > 1) == (y > 0) ? HUGE_VAL : 0;
    if (x == 0 || isinf(x)) { double value = (x == 0) == (y > 0) ? 0 : HUGE_VAL; return isOdd ? copysign(value, x) : value; }
    if (x < 0 && !isWhole) return (x - x) / (x - x);
    if (isWhole && y > 0 && y <= 64) { // exact as long as the result is
        double result = 1, factor = x;
        int remaining = (int)y, isExact = 1;
        for (; remaining; remaining >>= 1) {
            if (remaining & 1) { double next = result * factor; isExact &= fused(result, factor, -next) == 0; result = next; }
            if (remaining > 1) { double next = factor * factor; isExact &= fused(factor, factor, -next) == 0; factor = next; }
        }
        if (isExact && isfinite(result)) return result;
    }
    double more, high = logarithm(fabs(x), &more), product = high * y, value;
    if (fabs(product) > 1000) value = product > 0 ? HUGE_VAL : 0;
    else value = exponential(product, fused(high, y, -product) + more * y);
    return isOdd ? copysign(value, x) : value;
}

double sinh(double x) {
    if (fabs(x) < 1) { double part = expm1(x); return x == 0 ? x : (part + part / (part + 1)) / 2; }
    double half = exp(fabs(x) / 2);
    return copysign(fabs(x) > 40 ? half / 2 * half : (half * half - 1 / (half * half)) / 2, x);
}
double cosh(double x) { double half = exp(fabs(x) / 2); return fabs(x) > 40 ? half / 2 * half : (half * half + 1 / (half * half)) / 2; }
double tanh(double x) { double part = expm1(2 * fabs(x)); return x == 0 ? x : copysign(fabs(x) > 20 ? 1 : part / (part + 2), x); }
double asinh(double x) {
    double size = fabs(x);
    if (x == 0 || !isfinite(x)) return x;
    return copysign(size > 1e8 ? log(size) + NATURAL_LOG_OF_2 : log1p(size + size * size / (1 + sqrt(size * size + 1))), x);
}
double acosh(double x) { return x < 1 ? NAN : x > 1e8 ? log(x) + NATURAL_LOG_OF_2 : log1p(x - 1 + sqrt((x - 1) * (x + 1))); }
double atanh(double x) { return x == 0 ? x : 0.5 * (fabs(x) < 0.1 ? log1p(2 * x / (1 - x)) : log((1 + x) / (1 - x))); }
