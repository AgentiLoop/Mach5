// Writes the programs of Shader.c as instructions of the M1's graphics chip. Every number is 32 bits. The steps' registers
// become the chip's by how long each is needed. A way is only left out if no lane wants it, as in ShaderRun.c.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "AgxCode.h"

#define NONE -1
#define K(index) (-1000 - (index))              // one of the numbers from outside
#define IS_K(operand) ((operand) <= -1000 && (operand) > -100000)
#define FIXED(which) (-100000 - (which))        // a register of the chip itself
#define IS_FIXED(operand) ((operand) <= -100000)
#define FIRST_REGISTER 14                       // before it: 0, which counts ways not gone, and 2 to 13, where things have to be side by side
#define REGISTERS 128
#define UNIFORM_WORDS 256

typedef enum {
    OpFloor, OpInverseRootTimes, OpAcross, OpDown, OpInverse, OpInverseRoot, OpSineFirst, OpSineSecond, OpLogarithm, OpExponential, OpCeiling, OpTruncate,
    OpAddFloat, OpMultiplyAdd, OpMultiply, OpAdd, OpMultiplyWhole, OpLeft, OpRight, OpRightSigned, OpCompare, OpCompareFloat, OpAny, OpBits, OpConvert,
    OpRead, OpIf, OpWhile, OpAlu = OpWhile,     // those that look alike
    OpNumber, OpJumpNone, OpJumpAny, OpEnd, OpLabel, OpLoad, OpStore, OpWait, OpTexture, OpLink, OpGive, OpWaitPixel, OpTileLoad, OpTileStore, OpMask, OpDepth
} Operation;
static const struct { uint64_t code; uint8_t bytes, isLonger, sources, isFloat; } codes[] = {
    [OpFloor] = { 0x0A, 4, 1, 1, 1 }, [OpInverseRootTimes] = { 0x0A | 1ull << 28, 4, 1, 1, 1 }, [OpAcross] = { 0x0A | 4ull << 28, 4, 1, 1, 1 }, [OpDown] = { 0x0A | 6ull << 28, 4, 1, 1, 1 },
    [OpInverse] = { 0x0A | 8ull << 28, 4, 1, 1, 1 }, [OpInverseRoot] = { 0x0A | 9ull << 28, 4, 1, 1, 1 }, [OpSineFirst] = { 0x0A | 10ull << 28, 4, 1, 1, 1 }, [OpSineSecond] = { 0x0A | 14ull << 28, 4, 1, 1, 1 },
    [OpLogarithm] = { 0x0A | 12ull << 28, 4, 1, 1, 1 }, [OpExponential] = { 0x0A | 13ull << 28, 4, 1, 1, 1 }, [OpCeiling] = { 0x0A | 16ull << 28, 4, 1, 1, 1 }, [OpTruncate] = { 0x0A | 32ull << 28, 4, 1, 1, 1 },
    [OpAddFloat] = { 0x2A, 4, 1, 2, 1 }, [OpMultiplyAdd] = { 0x3A, 6, 1, 3, 1 }, [OpMultiply] = { 0x1A, 4, 1, 2, 1 }, [OpAdd] = { 0x0E, 8, 0, 2, 0 }, [OpMultiplyWhole] = { 0x1E, 8, 0, 3, 0 },
    [OpLeft] = { 0x2E, 8, 0, 3, 0 }, [OpRight] = { 0x802E, 8, 0, 3, 0 }, [OpRightSigned] = { 0x802E | 1ull << 26, 8, 0, 2, 0 }, [OpCompare] = { 0x12, 8, 1, 4, 0 }, [OpCompareFloat] = { 0x02, 8, 1, 4, 1 },
    [OpAny] = { 0x32 | 1ull << 48, 8, 0, 2, 0 }, [OpBits] = { 0x7E, 6, 0, 2, 0 }, [OpConvert] = { 0x803E, 6, 0, 2, 0 }, [OpRead] = { 0x72, 4, 0, 0, 0 }, [OpIf] = { 0x52, 6, 0, 2, 0 }, [OpWhile] = { 0x52 | 2ull << 9, 6, 0, 2, 0 }
};
enum { WhenEqual, WhenLess, WhenMore, WhenLessSigned = 5, WhenMoreSigned, WhenAtLeastFloat = 5 };
enum { BitsNot = 5, BitsXor = 6, BitsAnd = 8, BitsMove = 10, BitsOr = 14 };
enum { ToUnsigned = 8, ToWhole, FromUnsigned, FromWhole, FromShort = 6 };
enum { Whole, Low, High, Double };              // which part of a register

typedef struct {
    uint8_t op, half[5], negates, takesSize;    // half: of what is made and of each source; negates: a bit for each source; takesSize: the same, or without a sign for whole numbers
    uint8_t isTurned, when;                     // of comparisons
    int to, from[4];
    int target;                                 // of a jump, or the label's number
    int extra;                                  // what else its instruction wants
    uint64_t words;                             // of OpTexture: all but its registers
    uint32_t more;
} Op;

static struct {
    const Shader *shader;
    Op *ops;
    int count, room, registers, isPixels, turns, *spreadOf, hasWays, usesUniforms;
    GpuNumber *numbers;
    int numberCount, numberRoom;
    const char *problem;
    AgxSamples samples;
    int second[4];                              // how much stays of what was there, where a color is mixed with 0x88F9: the next color
} g;
static const char noMemory[] = "there is no memory for it";

static Op *add(Operation op, int to, int a, int b, int c, int d) {
    static Op spare;
    if (g.count == g.room) {
        int room = g.room ? g.room * 2 : 1024;
        Op *ops = realloc(g.ops, (size_t)room * sizeof *ops);
        if (!ops) { g.problem = noMemory; return &spare; }
        g.ops = ops;
        g.room = room;
    }
    Op *made = &g.ops[g.count++];
    *made = (Op){ .op = (uint8_t)op, .to = to, .from = { a, b, c, d } };
    return made;
}
static int fresh(void) { return g.registers++; }
static uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }
static int outside(int kind, uint32_t value) {
    for (int index = 0; index < g.numberCount; index++) if ((int)g.numbers[index].kind == kind && g.numbers[index].value == value) return K(index);
    if (g.numberCount == g.numberRoom) {
        int room = g.numberRoom ? g.numberRoom * 2 : 256;
        GpuNumber *numbers = realloc(g.numbers, (size_t)room * sizeof *numbers);
        if (!numbers) { g.problem = noMemory; return K(0); }
        g.numbers = numbers;
        g.numberRoom = room;
    }
    g.numbers[g.numberCount] = (GpuNumber){ (enum GpuNumberKind)kind, value };
    return K(g.numberCount++);
}
static int constant(uint32_t bits) { return outside(GpuConstant, bits); }
static int number(float value) { return constant(bitsOf(value)); }
static int isConstant(int operand, uint32_t *bits) { if (!IS_K(operand) || g.numbers[-1000 - operand].kind != GpuConstant) return 0; *bits = g.numbers[-1000 - operand].value; return 1; }

static int do1(Operation op, int to, int a) { add(op, to, a, NONE, NONE, NONE); return to; }
static int do2(Operation op, int to, int a, int b) { add(op, to, a, b, NONE, NONE); return to; }
static int new1(Operation op, int a) { return do1(op, fresh(), a); }
static int new2(Operation op, int a, int b) { return do2(op, fresh(), a, b); }
static int bits2(int to, int which, int a, int b) { add(OpBits, to, a, b, NONE, NONE)->extra = which; return to; }
static int newBits(int which, int a, int b) { return bits2(fresh(), which, a, b); }
static int move(int to, int a) { return bits2(to, BitsMove, a, constant(0)); }
static int subtractFloat(int to, int a, int b) { add(OpAddFloat, to, a, b, NONE, NONE)->negates = 2; return to; }
static int subtract(int to, int a, int b) { add(OpAdd, to, a, b, NONE, NONE)->negates = 2; return to; }
static int multiply(int a, int b) { return new2(OpMultiply, a, b); }
static int plus(int a, int b) { return new2(OpAddFloat, a, b); }
static int minus(int a, int b) { return subtractFloat(fresh(), a, b); }
static int times(int a, float b) { return multiply(a, number(b)); }
static int multiplyAdd(int to, int a, int b, int c) { add(OpMultiplyAdd, to, a, b, c, NONE); return to; }
static int shift(Operation op, int to, int a, int b) {     // by b & 31
    uint32_t bits;
    b = isConstant(b, &bits) ? constant(bits & 31) : newBits(BitsAnd, b, constant(31));
    if (op == OpRightSigned) add(op, to, a, b, NONE, NONE); else add(op, to, constant(0), a, b, NONE);
    return to;
}
static int convert(int to, int how, int a) { add(OpConvert, to, constant((uint32_t)how), a, NONE, NONE)->extra = how == FromUnsigned || how == FromWhole || how == FromShort; return to; }
static int choose(Operation op, int to, int when, int a, int b, int yes, int no) { add(op, to, a, b, yes, no)->when = (uint8_t)when; return to; }
static int truth(Operation op, int to, int when, int a, int b, int isTurned) { return choose(op, to, when, a, b, constant(isTurned ? 0 : ~0u), constant(isTurned ? ~0u : 0)); }
static int least(int to, int a, int b) { return choose(OpCompareFloat, to, WhenLess, b, a, b, a); }
static int most(int to, int a, int b) { return choose(OpCompareFloat, to, WhenLess, a, b, b, a); }

static int from(int which) {
    int spread = g.spreadOf[which];
    if (spread < 0) return which;
    int same = g.shader->spread[spread].same;
    return same < g.shader->sameCount - g.shader->beforeCount ? constant(g.shader->sameStart[same].u) : outside(GpuSame, (uint32_t)same);
}

// MARK: - Mathematics

static int root(int to, int x) { return do2(OpMultiply, to, x, new1(OpInverseRootTimes, x)); }
static int logarithm2(int x) { return most(fresh(), new1(OpLogarithm, x), number(-1e30f)); }
static int inverse(int x) { uint32_t bits; Word word; if (!isConstant(x, &bits)) return new1(OpInverse, x); word.u = bits; word.f = 1 / word.f; return constant(word.u); }
static int wave(int x, float quarter) { // the chip counts in quarters of a turn, from 0 to 4
    int turns = multiplyAdd(fresh(), x, number(0.15915494f), number(quarter));
    int part = new1(OpSineFirst, times(minus(turns, new1(OpFloor, turns)), 4));
    return multiply(new1(OpSineSecond, part), part);
}
static int sizeOf(int x) { return newBits(BitsAnd, x, constant(0x7FFFFFFF)); }
static int arcTangent2(int y, int x) { // as in ShaderRun.c
    static const float parts[] = { -0.01616574f, 0.04290961f, -0.07528964f, 0.10656264f, -0.14208899f, 0.19993551f, -0.33333145f };
    int wide = sizeOf(x), high = sizeOf(y), smaller = least(fresh(), wide, high), larger = most(fresh(), wide, high);
    int t = multiply(smaller, new1(OpInverse, most(fresh(), larger, number(1e-37f)))), s = multiply(t, t), sum = number(0.00286623f);
    for (int part = 0; part < 7; part++) sum = multiplyAdd(fresh(), sum, s, number(parts[part]));
    int angle = multiplyAdd(fresh(), multiply(t, s), sum, t);
    angle = choose(OpCompareFloat, fresh(), WhenLess, wide, high, minus(number(1.57079633f), angle), angle);
    angle = choose(OpCompareFloat, fresh(), WhenLess, x, number(0), minus(number(3.14159265f), angle), angle);
    return newBits(BitsXor, angle, newBits(BitsAnd, y, constant(0x80000000u)));
}
static int besideOne(int x) { return root(fresh(), multiply(minus(number(1), x), plus(x, number(1)))); }
static int withinOne(int x) { return least(fresh(), most(fresh(), x, number(-1)), number(1)); }

static void divide(int a, int b, int *quotient, int *rest) { // whole numbers without a sign; by nothing: 0
    int part = times(new1(OpInverse, convert(fresh(), FromUnsigned, b)), 0.9999990f), left = a, sum = NONE, none = constant(0);
    for (int turn = 0; turn < 3; turn++) {
        int more = convert(fresh(), ToUnsigned, multiply(convert(fresh(), FromUnsigned, left), part)), product = fresh();
        add(OpMultiplyWhole, product, more, b, none, NONE);
        sum = turn ? new2(OpAdd, sum, more) : more;
        left = subtract(fresh(), left, product);
    }
    for (int turn = 0; turn < 2; turn++) {
        sum = choose(OpCompare, fresh(), WhenLess, left, b, sum, new2(OpAdd, sum, constant(1)));
        left = choose(OpCompare, fresh(), WhenLess, left, b, left, subtract(fresh(), left, b));
    }
    *quotient = choose(OpCompare, fresh(), WhenEqual, b, none, none, sum);
    *rest = choose(OpCompare, fresh(), WhenEqual, b, none, none, left);
}
static void divideSigned(int to, int a, int b, int isRest) {
    int quotient, rest, signA = shift(OpRightSigned, fresh(), a, constant(31)), signB = shift(OpRightSigned, fresh(), b, constant(31));
    divide(subtract(fresh(), newBits(BitsXor, a, signA), signA), subtract(fresh(), newBits(BitsXor, b, signB), signB), &quotient, &rest);
    int sign = isRest ? signA : newBits(BitsXor, signA, signB);
    subtract(to, newBits(BitsXor, isRest ? rest : quotient, sign), sign);
}

// MARK: - Memory and textures

static void loadWord(int to, int place, int index) { add(OpLoad, to, index, NONE, NONE, NONE)->extra = place | AgxWords << 8 | 1 << 16; add(OpWait, NONE, NONE, NONE, NONE, NONE); }

#define AT 2                    // the registers side by side: the place looked at, which gets the texel too; its level or slopes; and what is compared and by how much it is moved
#define LEVEL 6
#define BESIDE 12
static void fetchSample(uint32_t unit, int sample) { // of the texel whose place is at AT, which gets all of it
    move(FIXED(AT + 2), constant((uint32_t)sample));
    add(OpTexture, NONE, NONE, NONE, NONE, NONE)->words = 0x31 | 1u << 6 | 1u << 8 | AT * 2u << 9 | AT * 2u << 16 | (uint64_t)unit << 32 | 4ull << 40 | 12ull << 43 | 15ull << 48;
    add(OpWait, NONE, NONE, NONE, NONE, NONE);
}
static void lookUp(const TextureUse *use) {
    static const uint8_t shapes[] = { [SamplerFlat] = 2, [SamplerCube] = 6, [SamplerDeep] = 5, [SamplerLayers] = 3 };
    int axes = use->shape == SamplerFlat ? 2 : 3, isTexel = use->kind == LookTexel, how = 0, beside = 0;
    uint32_t wanted = 0, unit = (uint32_t)use->number;
    if (isImageLook(use->kind)) { g.problem = "images are not known yet"; return; }
    if (use->number >= AGX_TEXTURES) { g.problem = "too many textures"; return; }
    if (use->kind == LookSize) {
        for (int axis = 0; axis < (use->shape == SamplerCube ? 2 : axes); axis++) if (use->to[axis] >= 0) {
            int size = outside(GpuTextureSize, unit << 4 | (uint32_t)axis);
            if (axis == 2 && use->shape == SamplerLayers) move(use->to[axis], size);
            else { size = shift(OpRight, fresh(), size, from(use->level)); choose(OpCompare, use->to[axis], WhenLess, size, constant(1), constant(1), size); }
        }
        return;
    }
    for (int channel = 0; channel < 4; channel++) if (use->to[channel] >= 0) wanted |= 1u << channel;
    if (!wanted) return;
    if (isTexel && g.samples.many >> unit & 1) {
        int isFirst = g.samples.first >> unit & 1, sums[4];
        for (int sample = 0; sample < (isFirst ? 1 : 4); sample++) {
            for (int axis = 0; axis < 2; axis++) move(FIXED(AT + axis), from(use->place[axis]));
            fetchSample(unit, sample);
            for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) { int one = move(fresh(), FIXED(AT + channel)); sums[channel] = sample ? plus(sums[channel], one) : one; }
        }
        for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) move(use->to[channel], isFirst ? sums[channel] : times(sums[channel], 0.25f));
        return;
    }
    int slopes = use->shape == SamplerCube || use->shape == SamplerDeep ? 3 : 2;
    for (int axis = 0; axis < axes; axis++) {
        int place = from(use->place[axis]);
        if (axis == 2 && use->shape == SamplerLayers) {
            if (!isTexel) place = convert(fresh(), ToUnsigned, new1(OpFloor, plus(most(fresh(), place, number(0)), number(0.5f))));
            int last = new2(OpAdd, outside(GpuTextureSize, unit << 4 | 2), constant(~0u));
            place = choose(OpCompare, fresh(), WhenLess, place, last, place, last);
        }
        move(FIXED(AT + axis), place);
    }
    if (use->kind == LookAt || isTexel || (!g.isPixels && use->kind != LookSlopes)) {
        how = 6;
        if (isTexel) move(FIXED(LEVEL), from(use->level));
        else add(OpAddFloat, FIXED(LEVEL), use->kind == LookAt ? from(use->level) : number(0), number(-0.0f), NONE, NONE)->half[0] = Low;
    } else if (use->kind == LookSlopes && use->shape == SamplerCube) { // of a cube the chip wants the level itself
        how = 6;
        int size = number(0), sums[2], widest = most(fresh(), most(fresh(), sizeOf(from(use->place[0])), sizeOf(from(use->place[1]))), sizeOf(from(use->place[2])));
        size = multiply(convert(fresh(), FromUnsigned, outside(GpuTextureSize, unit << 4)), multiply(new1(OpInverse, widest), number(0.5f)));
        for (int side = 0; side < 2; side++) {
            sums[side] = number(0);
            for (int axis = 0; axis < 3; axis++) { int by = multiply(from(use->slopes[side * 3 + axis]), size); sums[side] = multiplyAdd(fresh(), by, by, sums[side]); }
        }
        add(OpAddFloat, FIXED(LEVEL), times(logarithm2(most(fresh(), sums[0], sums[1])), 0.5f), number(-0.0f), NONE, NONE)->half[0] = Low;
    } else if (use->kind == LookSlopes) {
        how = 4;
        for (int axis = 0; axis < slopes; axis++) for (int side = 0; side < 2; side++) move(FIXED(LEVEL + axis * 2 + side), from(use->slopes[side * 3 + axis]));
    } else if (use->hasBias) { how = 5; add(OpAddFloat, FIXED(LEVEL), from(use->level), number(-0.0f), NONE, NONE)->half[0] = Low; }
    if (use->isShadow) move(FIXED(BESIDE + beside++), from(use->place[3]));
    int isMoved = use->offset[0] >= 0;
    if (isMoved) {
        int sum = NONE;
        for (int axis = 0; axis < axes; axis++) if (use->offset[axis] >= 0) {
            int by = shift(OpLeft, fresh(), newBits(BitsAnd, from(use->offset[axis]), constant(15)), constant((uint32_t)axis * 4));
            sum = sum == NONE ? by : newBits(BitsOr, sum, by);
        }
        move(FIXED(BESIDE + beside++), sum);
    }
    uint32_t at = AT * 2, level = how ? LEVEL * 2 : 0, extra = (beside ? BESIDE * 2u : 0) << 16 | (uint32_t)isMoved << 27;
    Op *look = add(OpTexture, NONE, NONE, NONE, NONE, NONE);
    look->words = 0x31 | (isTexel ? 1u << 6 : 0) | 1u << 8 | at << 9 | (extra ? 1u << 15 : 0) | at << 16 | (uint32_t)use->isShadow << 23 | level << 24
        | (uint64_t)unit << 32 | (uint64_t)shapes[use->shape] << 40 | 12ull << 43 | (uint64_t)wanted << 48 | (uint64_t)how << 52 | (uint64_t)(isTexel ? 0 : unit + 1) << 56;
    look->more = extra;
    add(OpWait, NONE, NONE, NONE, NONE, NONE);
    for (int channel = 0, next = 0; channel < 4; channel++) if (wanted >> channel & 1) move(use->to[channel], FIXED(AT + next++));
}

// MARK: - Steps

static void half(int to, int which, int part) { add(OpAddFloat, to, which, number(-0.0f), NONE, NONE)->half[1] = (uint8_t)part; }

static void translateStep(const Step *step) {
    int to = step->to, a = 0, b = 0, c = 0, quotient, rest, none = constant(0);
    if (step->doing >= DoAdd && step->doing <= DoChoose) {
        a = from(step->a);
        if (step->b < g.shader->registerCount) b = from(step->b);
        if (step->c < g.shader->registerCount) c = from(step->c);
    }
    switch (step->doing) {
    case DoAdd: do2(OpAddFloat, to, a, b); break;
    case DoSubtract: subtractFloat(to, a, b); break;
    case DoMultiply: do2(OpMultiply, to, a, b); break;
    case DoDivide: do2(OpMultiply, to, a, inverse(b)); break;
    case DoMultiplyAdd: multiplyAdd(to, a, b, c); break;
    case DoNegate: bits2(to, BitsXor, a, constant(0x80000000u)); break;
    case DoAbsolute: bits2(to, BitsAnd, a, constant(0x7FFFFFFF)); break;
    case DoSign: choose(OpCompareFloat, to, WhenLess, number(0), a, number(1), choose(OpCompareFloat, fresh(), WhenLess, a, number(0), number(-1), none)); break;
    case DoFloor: do1(OpFloor, to, a); break;
    case DoCeiling: do1(OpCeiling, to, a); break;
    case DoTruncate: do1(OpTruncate, to, a); break;
    case DoRound: do1(OpFloor, to, plus(a, number(0.5f))); break;
    case DoFraction: subtractFloat(to, a, new1(OpFloor, a)); break;
    case DoLeast: least(to, a, b); break;
    case DoMost: most(to, a, b); break;
    case DoModulo: subtractFloat(to, a, multiply(b, new1(OpFloor, multiply(a, inverse(b))))); break;
    case DoRoot: root(to, a); break;
    case DoInverseRoot: do1(OpInverseRoot, to, a); break;
    case DoSine: move(to, wave(a, 0)); break;
    case DoCosine: move(to, wave(a, 0.25f)); break;
    case DoTangent: do2(OpMultiply, to, wave(a, 0), new1(OpInverse, wave(a, 0.25f))); break;
    case DoArcSine: a = withinOne(a); move(to, arcTangent2(a, besideOne(a))); break;
    case DoArcCosine: a = withinOne(a); move(to, arcTangent2(besideOne(a), a)); break;
    case DoArcTangent: move(to, arcTangent2(a, number(1))); break;
    case DoArcTangent2: move(to, arcTangent2(a, b)); break;
    case DoSineH: case DoCosineH: {
        int power = new1(OpExponential, times(a, 1.44269504f)), other = new1(OpInverse, power);
        do2(OpMultiply, to, step->doing == DoSineH ? minus(power, other) : plus(power, other), number(0.5f));
        break;
    }
    case DoTangentH: {
        int power = new1(OpExponential, times(least(fresh(), most(fresh(), a, number(-9)), number(9)), 2.88539008f));
        do2(OpMultiply, to, minus(power, number(1)), new1(OpInverse, plus(power, number(1))));
        break;
    }
    case DoArcSineH: {
        int result = times(logarithm2(plus(sizeOf(a), root(fresh(), multiplyAdd(fresh(), a, a, number(1))))), 0.69314718f);
        bits2(to, BitsXor, result, newBits(BitsAnd, a, constant(0x80000000u)));
        break;
    }
    case DoArcCosineH: do2(OpMultiply, to, logarithm2(plus(a, root(fresh(), multiplyAdd(fresh(), a, a, number(-1))))), number(0.69314718f)); break;
    case DoArcTangentH: do2(OpMultiply, to, logarithm2(multiply(plus(a, number(1)), new1(OpInverse, minus(number(1), a)))), number(0.5f * 0.69314718f)); break;
    case DoPower: do1(OpExponential, to, multiply(logarithm2(a), b)); break;
    case DoExponential: do1(OpExponential, to, times(a, 1.44269504f)); break;
    case DoLogarithm: do2(OpMultiply, to, logarithm2(a), number(0.69314718f)); break;
    case DoExponential2: do1(OpExponential, to, a); break;
    case DoLogarithm2: move(to, logarithm2(a)); break;
    case DoLess: truth(OpCompareFloat, to, WhenLess, a, b, 0); break;
    case DoLessEqual: truth(OpCompareFloat, to, WhenAtLeastFloat, b, a, 0); break;
    case DoEqual: truth(OpCompareFloat, to, WhenEqual, a, b, 0); break;
    case DoDifferent: truth(OpCompareFloat, to, WhenEqual, a, b, 1); break;
    case DoIsNan: truth(OpCompare, to, WhenMore, sizeOf(a), constant(0x7F800000u), 0); break;
    case DoIsInfinite: truth(OpCompare, to, WhenEqual, sizeOf(a), constant(0x7F800000u), 0); break;
    case DoAddWhole: do2(OpAdd, to, a, b); break;
    case DoSubtractWhole: subtract(to, a, b); break;
    case DoMultiplyWhole: add(OpMultiplyWhole, to, a, b, none, NONE); break;
    case DoDivideWhole: divideSigned(to, a, b, 0); break;
    case DoRestWhole: divideSigned(to, a, b, 1); break;
    case DoDivideUnsigned: case DoRestUnsigned: divide(a, b, &quotient, &rest); move(to, step->doing == DoDivideUnsigned ? quotient : rest); break;
    case DoNegateWhole: subtract(to, none, a); break;
    case DoAbsoluteWhole: { int turned = subtract(fresh(), none, a); choose(OpCompare, to, WhenLessSigned, a, none, turned, a); break; }
    case DoSignWhole: choose(OpCompare, to, WhenLessSigned, none, a, constant(1), shift(OpRightSigned, fresh(), a, constant(31))); break;
    case DoLeastWhole: choose(OpCompare, to, WhenLessSigned, a, b, a, b); break;
    case DoMostWhole: choose(OpCompare, to, WhenMoreSigned, a, b, a, b); break;
    case DoLeastUnsigned: choose(OpCompare, to, WhenLess, a, b, a, b); break;
    case DoMostUnsigned: choose(OpCompare, to, WhenMore, a, b, a, b); break;
    case DoLessWhole: truth(OpCompare, to, WhenLessSigned, a, b, 0); break;
    case DoLessEqualWhole: truth(OpCompare, to, WhenMoreSigned, a, b, 1); break;
    case DoLessUnsigned: truth(OpCompare, to, WhenLess, a, b, 0); break;
    case DoLessEqualUnsigned: truth(OpCompare, to, WhenMore, a, b, 1); break;
    case DoEqualWhole: truth(OpCompare, to, WhenEqual, a, b, 0); break;
    case DoDifferentWhole: truth(OpCompare, to, WhenEqual, a, b, 1); break;
    case DoAnd: bits2(to, BitsAnd, a, b); break;
    case DoOr: bits2(to, BitsOr, a, b); break;
    case DoXor: bits2(to, BitsXor, a, b); break;
    case DoNot: bits2(to, BitsNot, a, none); break;
    case DoLeft: shift(OpLeft, to, a, b); break;
    case DoRightWhole: shift(OpRightSigned, to, a, b); break;
    case DoRightUnsigned: shift(OpRight, to, a, b); break;
    case DoToWhole: convert(to, ToWhole, a); break;
    case DoToUnsigned: convert(to, ToUnsigned, a); break;
    case DoFromWhole: convert(to, FromWhole, a); break;
    case DoFromUnsigned: convert(to, FromUnsigned, a); break;
    case DoPackHalf: {
        int parts[2] = { fresh(), fresh() };
        for (int part = 0; part < 2; part++) add(OpAddFloat, parts[part], part ? b : a, number(-0.0f), NONE, NONE)->half[0] = Low;
        int low = newBits(BitsAnd, parts[0], constant(0xFFFF));
        bits2(to, BitsOr, low, shift(OpLeft, fresh(), parts[1], constant(16)));
        break;
    }
    case DoUnpackLow: case DoUnpackHigh: if (a < 0) a = move(fresh(), a); half(to, a, step->doing == DoUnpackLow ? Low : High); break;
    case DoChoose: choose(OpCompare, to, WhenEqual, a, none, c, b); break;
    case DoKeep: choose(OpCompare, to, WhenEqual, from(step->b), none, to, from(step->a)); break;
    case DoCopy: move(to, from(step->a)); break;
    case DoAcross: case DoDown: if (g.isPixels) do1(step->doing == DoAcross ? OpAcross : OpDown, to, from(step->a)); else move(to, none); break;
    case DoUniformAt: {
        int last = constant((step->c | (uint32_t)step->d << 16) - 1), index = from(step->a);
        index = choose(OpCompare, fresh(), WhenMoreSigned, index, none, index, none);
        index = choose(OpCompare, fresh(), WhenLessSigned, index, last, index, last);
        if (step->extra) index = new2(OpAdd, index, constant((uint32_t)step->extra));
        loadWord(to, AgxUniformsPlace, index);
        g.usesUniforms = 1;
        break;
    }
    case DoTexture: lookUp(&g.shader->textures[step->extra]); break;
    default: g.problem = "memory that others see is not known yet"; break;
    }
}

// All lanes go the same way: one that is not wanted by any is left out.
static void leave(Operation op, int truth, int target) {
    int any = fresh();
    Op *asked = add(OpAny, any, truth, constant(0), NONE, NONE);
    asked->isTurned = 1;
    asked = add(op, NONE, any, constant(0), NONE, NONE);
    asked->isTurned = 1;
    asked->extra = 1;
    add(OpJumpNone, NONE, NONE, NONE, NONE, NONE)->target = target;
}
static void place(int label) { add(OpLabel, NONE, NONE, NONE, NONE, NONE)->target = label; }
static void endWay(int label) { place(label); add(OpEnd, NONE, NONE, NONE, NONE, NONE)->extra = 1; }

#define SHORT 16                // steps that are done although nobody wants them, which is cheaper than a jump
static int isShort(const Step *step) {
    const Step *end = &g.shader->steps[step->extra];
    if (end - step > SHORT) return 0;
    for (const Step *one = step + 1; one < end; one++) if ((one->doing < DoAdd || one->doing > DoChoose || (one->doing >= DoDivideWhole && one->doing <= DoRestUnsigned)) && one->doing != DoIf && one->doing != DoEnd) return 0;
    return 1;
}

static void translateSteps(void) {
    const Shader *shader = g.shader;
    int hasLoops = 0;
    for (int index = 0; index < shader->stepCount; index++) { hasLoops |= shader->steps[index].doing == DoLoop; g.hasWays |= shader->steps[index].doing == DoLoop || shader->steps[index].doing == DoIf; }
    if (hasLoops) move(g.turns = fresh(), constant(0));
    for (int index = 0; index < shader->stepCount && !g.problem; index++) {
        const Step *step = &shader->steps[index];
        switch (step->doing) {
        case DoFinish: return;
        case DoEnd: for (int one = index; one-- > 0;) if (shader->steps[one].doing == DoIf && shader->steps[one].extra == index) { if (!isShort(&shader->steps[one])) endWay(index); break; } break;
        case DoLoop: {
            Op *kept = add(OpIf, NONE, constant(0), constant(0), NONE, NONE);       // those that are here: none is lost on the way round
            kept->extra = 1;
            place(index);
            break;
        }
        case DoIf: if (!isShort(step)) leave(OpIf, from(step->a), step->extra); break;
        case DoWhile: leave(OpWhile, from(step->a), step->extra + 1); break;
        case DoAgain: {
            do2(OpAdd, g.turns, g.turns, constant(1));
            Op *on = add(OpWhile, NONE, g.turns, constant(65536), NONE, NONE);     // no program may go round for ever
            on->when = WhenLess;
            on->extra = 1;
            add(OpJumpAny, NONE, NONE, NONE, NONE, NONE)->target = step->extra;
            endWay(index + 1);
            break;
        }
        default: translateStep(step); break;
        }
    }
}

// MARK: - Numbers from outside: in an instruction itself, in a uniform register, or in memory

static int isOfFloat(const Op *op, int source) { return op->op <= OpAlu && codes[op->op].isFloat && !(op->op == OpCompareFloat && source > 1); }
static int smallNumber(int operand, int isFloat) { // 8 bits, or -1
    uint32_t bits;
    if (!isConstant(operand, &bits)) return -1;
    if (!isFloat) return bits < 256 ? (int)bits : -1;
    uint32_t sign = bits >> 24 & 0x80, size = bits & 0x7FFFFFFF;
    if (!size) return (int)sign;
    Word word = { .u = size };
    if (word.f < 0.25f) { float steps = word.f * 64; return steps == (float)(int)steps ? (int)(sign | (uint32_t)steps) : -1; }
    if (word.f > 31 || size & 0x7FFFF) return -1;
    return (int)(sign | ((size >> 23) - 124) << 4 | (size >> 19 & 15));
}
static int wantsRegister(const Op *op, int source) { return (op->op == OpAny && !source) || op->op == OpLoad || op->op == OpStore || op->op == OpGive || op->op == OpMask || op->op == OpDepth || op->op == OpTileStore; }

static int placeNumbers(AgxCode *code, int first) {
    Op *old = g.ops;
    int count = g.count, *slots = malloc((size_t)(g.numberCount + 1) * sizeof *slots);
    if (!slots || !(code->numbers = malloc((size_t)(g.numberCount + 1) * sizeof *code->numbers))) { free(slots); return 0; }
    for (int index = 0; index < g.numberCount; index++) slots[index] = -1;
    g.ops = NULL; g.count = g.room = 0;
    code->firstNumber = first;
    for (int index = 0; index < count; index++) {
        Op op = old[index];
        for (int source = 0; source < 4; source++) if (IS_K(op.from[source])) {
            int operand = op.from[source], which = -1000 - operand, wants = wantsRegister(&op, source);
            if (smallNumber(operand, isOfFloat(&op, source)) >= 0 && !wants) continue;
            if (smallNumber(operand, 0) >= 0 && wants) { op.from[source] = move(fresh(), operand); continue; }
            if (slots[which] < 0) {
                if (code->numberCount >= UNIFORM_WORDS - first && g.numbers[which].kind == GpuConstant) { add(OpNumber, op.from[source] = fresh(), NONE, NONE, NONE, NONE)->extra = (int)g.numbers[which].value; continue; }
                slots[which] = code->numberCount;
                code->numbers[code->numberCount++] = g.numbers[which];
            }
            if (slots[which] >= UNIFORM_WORDS - first) { op.from[source] = fresh(); int at = fresh(); add(OpNumber, at, NONE, NONE, NONE, NONE)->extra = slots[which]; loadWord(op.from[source], AgxNumbersPlace, at); }
            else if (wants) op.from[source] = move(fresh(), operand);
        }
        *add((Operation)op.op, NONE, NONE, NONE, NONE, NONE) = op;
    }
    code->boundCount = code->numberCount < UNIFORM_WORDS - first ? code->numberCount : UNIFORM_WORDS - first;
    for (int index = 0; index < g.count; index++) for (int source = 0; source < 4; source++) {     // from here on a number is its uniform register, or itself
        int operand = g.ops[index].from[source];
        if (!IS_K(operand)) continue;
        int small = smallNumber(operand, isOfFloat(&g.ops[index], source));
        g.ops[index].from[source] = small >= 0 ? K(1000 + small) : K(first + slots[-1000 - operand]);
    }
    free(old);
    free(slots);
    return !g.problem;
}

// MARK: - Registers

#define HAS(set, bit) ((set)[(bit) / 32] >> ((bit) % 32) & 1)
#define SET(set, bit) ((set)[(bit) / 32] |= 1u << (bit) % 32)
#define UNSET(set, bit) ((set)[(bit) / 32] &= ~(1u << (bit) % 32))
static int giveRegisters(void) { // how many, or 0
    int words = g.registers / 32 + 1, highest = FIRST_REGISTER, isRight = 0;
    uint32_t *live = calloc((size_t)(g.count + 1) * (size_t)words, 4), *now = malloc((size_t)words * 4);
    int *starts = malloc((size_t)(g.registers + 1) * 3 * sizeof *starts), *ends = starts + g.registers, *places = ends + g.registers, *labels = malloc((size_t)(g.shader->stepCount + 2) * sizeof *labels);
    if (!live || !now || !starts || !labels) { g.problem = noMemory; goto end; }
    for (int index = 0; index < g.count; index++) if (g.ops[index].op == OpLabel) labels[g.ops[index].target] = index;
    #define LIVE(index) (live + (size_t)(index) * (size_t)words)
    for (int isChanged = 1; isChanged;) {
        isChanged = 0;
        for (int index = g.count; index-- > 0;) {
            const Op *op = &g.ops[index];
            memcpy(now, LIVE(index + 1), (size_t)words * 4);
            if (op->op == OpJumpNone || op->op == OpJumpAny) { const uint32_t *there = LIVE(labels[op->target]); for (int word = 0; word < words; word++) now[word] |= there[word]; }
            if (op->to < 0 || HAS(now, op->to)) {       // nobody wants the others
                if (op->to >= 0) UNSET(now, op->to);
                for (int source = 0; source < 4; source++) if (op->from[source] >= 0) SET(now, op->from[source]);
            }
            if (memcmp(now, LIVE(index), (size_t)words * 4)) { memcpy(LIVE(index), now, (size_t)words * 4); isChanged = 1; }
        }
    }
    int kept = 0;
    for (int which = 0; which < g.registers; which++) { starts[which] = g.count; ends[which] = -1; places[which] = -1; }
    for (int index = 0; index < g.count; index++) {
        int to = g.ops[index].to;
        for (int word = 0; word < words; word++) for (uint32_t left = LIVE(index)[word]; left; left &= left - 1) { int which = word * 32 + __builtin_ctz(left); if (starts[which] > index) starts[which] = index; ends[which] = index; }
        if (to >= 0 && HAS(LIVE(index + 1), to)) { if (starts[to] > index) starts[to] = index; if (ends[to] < index) ends[to] = index; }
    }
    int holders[REGISTERS];
    for (int place = 0; place < REGISTERS; place++) holders[place] = -1;
    for (int index = 0; index < g.count; index++) {
        Op op = g.ops[index];
        if (op.to >= 0 && !HAS(LIVE(index + 1), op.to)) continue;
        for (int turn = 0; turn < 2; turn++) for (int word = 0; word < words; word++) {   // what is there already, and then what is made
            uint32_t left = turn ? (op.to >= 0 && op.to / 32 == word ? 1u << op.to % 32 : 0) : LIVE(index)[word];
            for (; left; left &= left - 1) {
                int which = word * 32 + __builtin_ctz(left), found = -1;
                if (places[which] >= 0) continue;
                #define IS_FREE(place) (holders[place] < 0 || ends[holders[place]] <= index - !turn)
                if (turn && op.op == OpBits && op.extra == BitsMove && op.from[0] >= 0 && places[op.from[0]] >= 0 && IS_FREE(places[op.from[0]])) found = places[op.from[0]];
                for (int place = FIRST_REGISTER; place < REGISTERS && found < 0; place++) if (IS_FREE(place)) found = place;
                if (found < 0) { g.problem = "too many registers"; goto end; }
                holders[found] = which;
                places[which] = found;
                if (found >= highest) highest = found + 1;
            }
        }
        for (int source = 0; source < 4; source++) if (op.from[source] >= 0) op.from[source] = FIXED(places[op.from[source]]);
        if (op.to >= 0) op.to = FIXED(places[op.to]);
        if (op.op == OpBits && op.extra == BitsMove && op.to == op.from[0]) continue;
        g.ops[kept++] = op;
    }
    g.count = kept;
    isRight = 1;
end:
    free(live); free(now); free(starts); free(labels);
    return isRight ? highest : 0;
}

// MARK: - Instructions

static uint8_t *bytes;
static int byteCount, byteRoom;
static void put(const void *from, int count) {
    if (byteCount + count > byteRoom) {
        uint8_t *larger = realloc(bytes, (size_t)(byteRoom = byteRoom * 2 + 4096));
        if (!larger) { g.problem = noMemory; byteRoom = byteCount; return; }
        bytes = larger;
    }
    memcpy(bytes + byteCount, from, (size_t)count);
    byteCount += count;
}
static void putWord(uint64_t word, int count) { put(&word, count); }

static uint32_t halfOf(int operand, int part) { return (uint32_t)(-100000 - operand) * 2 + (part == High); }     // the chip counts registers of 16 bits
static uint32_t source(int operand, int part) {
    if (IS_K(operand)) {
        uint32_t value = (uint32_t)(-1000 - operand);
        if (value >= 1000) { value -= 1000; return (value & 63) | (value >> 6) << 10; }
        value *= 2;
        return (value & 63) | (value >> 8) << 6 | 1u << 7 | 1u << 8 | (value >> 6 & 3) << 10;
    }
    uint32_t value = halfOf(operand, part);
    return (value & 63) | 1u << 6 | (part == Double ? 3u : part == Whole ? 2u : 0) << 8 | (value >> 6) << 10;
}
static uint32_t sourceChosen(int operand) { // of the last two of a comparison
    if (IS_K(operand)) {
        uint32_t value = (uint32_t)(-1000 - operand);
        if (value >= 1000) { value -= 1000; return (value & 63) | 4u << 6 | (value >> 6) << 10; }
        value *= 2;
        return (value & 63) | (value >> 8) << 6 | 3u << 7 | (value >> 6 & 3) << 10;
    }
    uint32_t value = halfOf(operand, Whole);
    return (value & 63) | 1u << 6 | (value >> 6) << 10;
}
static uint32_t destination(int operand, int part) { return halfOf(operand, part) << 2 | (part == Whole || part == Double ? 2u : 0) | (part == Double ? 4u : 0); }

static void putAlu(const Op *op) {
    uint64_t raw = codes[op->op].code;
    uint32_t extend = 0;
    int length = codes[op->op].bytes;
    if (op->to != NONE) {
        uint32_t to = destination(op->to, op->half[0]);
        raw |= (uint64_t)(to & 255) << 7 | (uint64_t)(op->op == OpAny && op->isTurned) << 47;
        extend = to >> 8 << 12;
    } else raw |= (uint64_t)op->isTurned << 8 | (uint64_t)op->extra << 11 | (uint64_t)op->when << 13;
    for (int index = 0; index < codes[op->op].sources; index++) {
        int isChosen = index > 1 && (op->op == OpCompare || op->op == OpCompareFloat), isWhole = op->op == OpAdd || op->op == OpMultiplyWhole;
        uint32_t from = isChosen ? sourceChosen(op->from[index]) : source(op->from[index], op->half[1 + index]), low = from & 1023;
        int isNegated = op->negates >> index & 1, isSize = op->takesSize >> index & 1;
        if (codes[op->op].isFloat && !isChosen) low |= (uint32_t)isSize << 10 | (uint32_t)isNegated << 11;
        else if (isWhole) { if (!isSize && !(IS_K(op->from[index]) && op->from[index] <= K(1000))) low |= 1u << 10; if (isNegated) raw |= 1u << 27; }
        raw |= (uint64_t)low << (16 + 12 * index);
        extend |= from >> 10 << (10 - 2 * index);
    }
    if (op->op == OpBits) raw |= (uint64_t)(op->extra & 3) << 26 | (uint64_t)(op->extra >> 2) << 38;
    if (op->op == OpConvert) raw |= (uint64_t)op->extra << 26;
    if (op->op == OpRead) raw |= (uint64_t)(op->extra & 63) << 16 | (uint64_t)(op->extra >> 6) << 26;
    if (op->op == OpCompare || op->op == OpCompareFloat || op->op == OpAny) raw |= (uint64_t)op->when << 61;
    if (codes[op->op].isLonger && (extend || (length < 8 && raw >> (length * 8)))) { raw |= 1u << 15; length += 2; }
    if (length > 8) { putWord(raw, 8); putWord(extend, 2); return; }
    raw |= (uint64_t)extend << ((length - 2) * 8 - (op->op == OpAdd || op->op == OpAny ? 16 : 0));
    putWord(raw, length);
}

static int writeInstructions(void) {
    typedef struct { int at, label; } Jump;
    int jumpCount = 0, *labels = calloc((size_t)g.shader->stepCount + 2, sizeof *labels);
    Jump *jumps = malloc((size_t)(g.count + 1) * sizeof *jumps);
    bytes = NULL; byteCount = byteRoom = 0;
    if (!labels || !jumps) { free(labels); free(jumps); return 0; }
    if (g.hasWays) putWord(0x62, 4);           // register 0: nobody has left the way
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        uint32_t to = op->to == NONE ? 0 : halfOf(op->to, op->half[0]), a = IS_FIXED(op->from[0]) ? halfOf(op->from[0], op->half[1]) : 0;
        uint64_t extra = (uint64_t)op->extra;
        switch (op->op) {
        default: putAlu(op); break;
        case OpNumber: {
            uint32_t made = destination(op->to, Whole);
            uint64_t raw = 0x62 | (uint64_t)(made & 255) << 7 | (uint64_t)(uint32_t)op->extra << 16;
            if (made >> 8) { putWord(raw | 1u << 15, 6); putWord((made >> 8) << 12, 2); } else putWord(raw, 6);
            break;
        }
        case OpJumpNone: case OpJumpAny: jumps[jumpCount++] = (Jump){ byteCount, op->target }; putWord(op->op == OpJumpNone ? 0xC020 : 0xC000, 6); break;
        case OpEnd: putWord(0x52 | 3u << 9 | extra << 11, 6); break;
        case OpLabel: labels[op->target] = byteCount; break;
        case OpLoad: case OpStore: { // extra: which address, the format, and which numbers side by side
            uint32_t what = op->op == OpLoad ? to : AT * 2, format = extra >> 8 & 255, base = (uint32_t)(extra & 255) * 4;
            putWord((op->op == OpLoad ? 0x05 : 0x45) | (uint64_t)(format & 7) << 7 | (what & 63) << 10 | (base & 15) << 16 | (a & 15) << 20 | 3u << 25 | 1u << 27 | (uint64_t)(a >> 4 & 15) << 32 | (uint64_t)(base >> 4) << 36
                | (uint64_t)(what >> 6) << 40 | 4ull << 44 | 1ull << 47 | (uint64_t)(format >> 3) << 48 | 1ull << 49 | (extra >> 16) << 52, 8);
            break;
        }
        case OpWait: putWord(0x38, 2); break;
        case OpTexture: putWord(op->words, 8); if (op->more) putWord(op->more, 4); break;
        case OpLink: { // extra: which one; target: 0 as it lies in space, 1 as it lies on the picture, 2 the same everywhere, which gives three numbers
            uint32_t made = destination(op->to, Whole);
            uint32_t channels = op->target == 2 ? 3 : 1;
            putWord(0x21 | (op->target == 2 ? 1u << 7 : 0) | (op->target ? 0 : 1u << 6) | (uint64_t)(made & 255) << 7 << 0 | 1u << 15 | (extra & 63) << 16 | (uint64_t)channels << 30 | (uint64_t)(made >> 8) << 56 | (extra >> 6) << 58, 8);
            break;
        }
        case OpGive: putWord(0x11 | (a & 63) << 9 | (extra & 63) << 16 | 1u << 23 | (a >> 6) << 24 | (extra >> 6) << 26 | 8u << 28 | (op->target ? 1u << 7 : 0), 4); break;
        case OpWaitPixel: putWord(0x48 | extra << 8, 4); break;
        case OpTileLoad: case OpTileStore: { // extra: offset, format and mask; target: a bit for each sample, or 0 for all of them
            uint64_t samples = op->target ? (uint64_t)op->target : 255;
            uint32_t made = destination(FIXED(op->op == OpTileLoad ? LEVEL : AT), Whole), offset = extra & 511;
            putWord((op->op == OpTileLoad ? 0x49 | 1ull << 35 : 0x09) | (uint64_t)(made & 255) << 7 | (extra >> 16 & 15) << 24 | (uint64_t)(offset & 127) << 28 | (extra >> 24) << 36 | (uint64_t)(offset >> 7) << 40 | (samples & 63) << 42 | (samples >> 6) << 56, 8);
            break;
        }
        case OpMask: // extra: 0 all samples but these are gone, and these are tested; 1 these are gone, and nothing is tested
            if (extra) { putWord(0xC1 | (a & 63) << 9 | 1u << 23 | (a >> 6) << 24, 4); break; }
            putWord(0xC1 | 1u << 8 | (255u & 63) << 9 | (a & 63) << 16 | (255u >> 6) << 24 | (a >> 6) << 26, 4); break;
        case OpDepth: { uint32_t mask = halfOf(op->from[1], Low); putWord(0x41 | (mask & 63) << 9 | (a & 63) << 16 | (mask >> 6) << 24 | (a >> 6) << 26 | 1u << 29, 4); break; }
        }
    }
    putWord(0x88, 2);
    for (int index = 0; index < 8; index++) putWord(0x08, 2);
    if (!g.problem) for (int index = 0; index < jumpCount; index++) { int32_t by = labels[jumps[index].label] - jumps[index].at; memcpy(bytes + jumps[index].at + 2, &by, 4); }
    free(labels);
    free(jumps);
    return !g.problem;
}

// MARK: - All of it

static int begin(const Shader *shader, int isPixels) {
    memset(&g, 0, sizeof g);
    g.shader = shader;
    g.isPixels = isPixels;
    g.registers = shader->registerCount;
    if (!(g.spreadOf = malloc((size_t)(shader->registerCount + 1) * sizeof *g.spreadOf))) return 0;
    for (int index = 0; index < shader->registerCount; index++) g.spreadOf[index] = -1;
    for (int index = 0; index < shader->spreadCount; index++) g.spreadOf[shader->spread[index].to] = index;
    return 1;
}
static void finish(AgxCode *code, int first) {
    if (!g.problem && !placeNumbers(code, first * 2) && !g.problem) g.problem = noMemory;
    if (!g.problem) code->registerCount = giveRegisters();
    if (!g.problem && !writeInstructions() && !g.problem) g.problem = noMemory;
    if (g.problem) { free(bytes); free(code->numbers); code->numbers = NULL; } else { code->bytes = bytes; code->byteCount = byteCount; }
    bytes = NULL;
    code->problem = g.problem;
    code->readsUniforms = g.usesUniforms;
    free(g.ops); free(g.numbers); free(g.spreadOf);
    memset(&g, 0, sizeof g);
}

static int factor(int which, int channel, const int *color, const int *there, int isAlpha) {
    int one = number(1), value;
    if (which >= 0x8001 && which <= 0x8004) { value = outside(AgxBlendColor, (uint32_t)(which >= 0x8003 ? 3 : channel)); return which & 1 ? value : minus(one, value); }
    switch (which) {
    case 0: return number(0);
    case 0x300: return color[channel];
    case 0x301: return minus(one, color[channel]);
    case 0x302: return color[3];
    case 0x303: return minus(one, color[3]);
    case 0x304: return there[3];
    case 0x305: return minus(one, there[3]);
    case 0x306: return there[channel];
    case 0x307: return minus(one, there[channel]);
    case 0x88F9: return g.second[channel];
    case 0x308: return isAlpha ? one : least(fresh(), color[3], minus(one, there[3]));
    default: return one;
    }
}
static int blend(const AgxTarget *target, int channel, const int *color, const int *there) {
    int isAlpha = channel == 3, equation = target->equation[isAlpha];
    if (equation == 0x8007) return least(fresh(), color[channel], there[channel]);
    if (equation == 0x8008) return most(fresh(), color[channel], there[channel]);
    int one = multiply(color[channel], factor(target->from[isAlpha], channel, color, there, isAlpha)), other = multiply(there[channel], factor(target->to[isAlpha], channel, color, there, isAlpha));
    return equation == 0x800A ? minus(one, other) : equation == 0x800B ? minus(other, one) : plus(one, other);
}

static int read16(int which) { int to = fresh(); Op *op = add(OpRead, to, NONE, NONE, NONE, NONE); op->extra = which; op->half[0] = Low; return to; }     // the other half is anything
static int link(int to, int which, int how) { Op *op = add(OpLink, to, NONE, NONE, NONE, NONE); op->extra = which; op->target = how; return to; }

AgxCode agxPixels(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const AgxTarget *targets, int targetCount, AgxSamples samples) {
    AgxCode code = { .linkCount = linkCount, .pointLink = -1, .depthLink = -1 };
    if (!begin(shader, 1)) { code.problem = noMemory; return code; }
    g.samples = samples;
    int next = 1 + linkCount, places[2] = { NONE, NONE };
    for (int index = 0; index < linkCount; index++) if (links[index] >= 0) {
        if (isFlat[index]) { link(FIXED(AT), 1 + index, 2); move(links[index], FIXED(AT + 2)); } else link(links[index], 1 + index, 0);
    }
    if (shader->pointPlace[0] >= 0 || shader->pointPlace[1] >= 0) {
        code.pointLink = next;
        for (int axis = 0; axis < 2; axis++, next++) if (shader->pointPlace[axis] >= 0) link(shader->pointPlace[axis], next, 1);
    }
    if (shader->fragPlace[2] >= 0) link(shader->fragPlace[2], code.depthLink = next++, 1);
    if (shader->fragPlace[3] >= 0) link(shader->fragPlace[3], 0, 1);
    for (int axis = 0; axis < 2; axis++) {
        int isMemory = 0;
        for (int which = 0; which < targetCount; which++) isMemory |= targets[which].isMemory;
        if (isMemory || shader->fragPlace[axis] >= 0) places[axis] = newBits(BitsAnd, read16(80 + axis), constant(0xFFFF));
        if (shader->fragPlace[axis] >= 0) do2(OpAddFloat, shader->fragPlace[axis], convert(fresh(), FromUnsigned, places[axis]), number(0.5f));
    }
    if (shader->isFront >= 0) truth(OpCompare, shader->isFront, WhenEqual, newBits(BitsAnd, read16(62), constant(0xFFFF)), constant(0), 0);
    translateSteps();
    if (!g.problem) {
        int mask = NONE;
        int fades = samples.fades && samples.count > 1 && targets[0].isThere && shader->outputRegisters[3] >= 0;
        if (fades) {
            static const struct { float least; uint32_t seen; } steps[] = { { 0.125f, 1 }, { 0.375f, 5 }, { 0.625f, 7 }, { 0.875f, 255 } };
            int alpha = from(shader->outputRegisters[3]);
            mask = constant(0);
            for (int step = 0; step < 4; step++) mask = choose(OpCompareFloat, fresh(), WhenLess, alpha, number(steps[step].least), mask, constant(steps[step].seen));
        }
        if (shader->discarded >= 0) mask = choose(OpCompare, fresh(), WhenEqual, from(shader->discarded), constant(0), fades ? mask : constant(255), constant(0));
        if (shader->depth >= 0) {
            int depth = least(fresh(), most(fresh(), from(shader->depth), number(0)), number(1));
            int killed = mask == NONE ? NONE : newBits(BitsXor, mask, constant(255)), all = move(fresh(), constant(255));
            add(OpWaitPixel, NONE, NONE, NONE, NONE, NONE)->extra = 1;
            if (killed != NONE) add(OpMask, NONE, killed, NONE, NONE, NONE)->extra = 1;     // else they would be seen without a test
            add(OpDepth, NONE, depth, all, NONE, NONE);
            code.writesDepth = 1;
        } else if (mask != NONE) { add(OpWaitPixel, NONE, NONE, NONE, NONE, NONE)->extra = 1; add(OpMask, NONE, mask, NONE, NONE, NONE); }
        code.discards = shader->discarded >= 0 || fades;
        int hasWaited = 0;
        for (int which = 0; which < targetCount; which++) if (targets[which].isThere) {
            const AgxTarget *target = &targets[which];
            int color[4], there[4], isLimited = target->format == AgxBytes || target->format == AgxCurvedBytes, how = target->offset | target->format << 16;
            for (int channel = 0; channel < 4; channel++) {
                int register_ = which * 4 + channel < shader->outputWords ? shader->outputRegisters[which * 4 + channel] : -1;
                color[channel] = register_ >= 0 ? from(register_) : constant(0);
                if (isLimited && target->blends) color[channel] = least(fresh(), most(fresh(), color[channel], number(0)), number(1));
            }
            for (int channel = 0; target->to[0] == 0x88F9 && channel < 4; channel++) g.second[channel] = from(shader->outputRegisters[4 + channel]);
            if (target->isMemory) {
                int at = fresh();
                add(OpMultiplyWhole, at, places[1], outside(AgxMemoryRow, 0), places[0], NONE);
                at = shift(OpLeft, fresh(), at, constant(2));
                for (int channel = 0; channel < 4; channel++) move(FIXED(AT + channel), color[channel]);
                add(OpStore, NONE, at, NONE, NONE, NONE)->extra = AgxMemoryPlace | AgxWords << 8 | 15 << 16;
                continue;
            }
            if (!hasWaited) add(OpWaitPixel, NONE, NONE, NONE, NONE, NONE)->extra = 12;
            hasWaited = 1;
            for (int sample = 0, all = target->blends ? samples.count : 1; sample < all; sample++) { // what is there may be another color in each
            int own[4], seen = all > 1 ? 1 << sample : 0;
            memcpy(own, color, sizeof own);
            if (target->blends) {
                int mixed[4];
                int isHalf = target->format == AgxHalves;       // those come as bits
                Op *load = add(OpTileLoad, NONE, NONE, NONE, NONE, NONE);
                load->extra = (isHalf ? target->offset | 1 << 16 : how) | 15 << 24;
                load->target = seen;
                for (int channel = 0; channel < 4; channel++) { there[channel] = move(fresh(), FIXED(LEVEL + channel)); if (isHalf) { int bits = there[channel]; half(there[channel] = fresh(), bits, Low); } }
                for (int channel = 0; channel < 4; channel++) mixed[channel] = blend(target, channel, color, there);
                memcpy(own, mixed, sizeof own);
                code.readsTile = 1;
            }
            int count = 0;
            for (int channel = 0; channel < 4; channel++) if (target->mask >> channel & 1) move(FIXED(AT + count++), own[channel]);
            if (count) { Op *store = add(OpTileStore, NONE, NONE, NONE, NONE, NONE); store->extra = how | target->mask << 24; store->target = seen; }
            }
        }
    }
    finish(&code, AgxAttributePlaces);
    return code;
}

static const Shader nothing = { .isFragment = 1 };
AgxCode agxTileBegin(const AgxTarget *targets, int targetCount, uint32_t loads, int samples) {
    AgxCode code = { .pointLink = -1, .depthLink = -1 };
    if (!begin(&nothing, 1)) { code.problem = noMemory; return code; }
    int places[2], unit = 0;
    for (int axis = 0; axis < 2; axis++) places[axis] = newBits(BitsAnd, read16(80 + axis), constant(0xFFFF));
    for (int which = 0; which < targetCount; which++) if (targets[which].isThere) {
        if (loads >> which & 1 && samples > 1) {
            for (int sample = 0; sample < samples; sample++) {
                for (int axis = 0; axis < 2; axis++) move(FIXED(AT + axis), places[axis]);
                fetchSample((uint32_t)unit, sample);
                Op *store = add(OpTileStore, NONE, NONE, NONE, NONE, NONE);
                store->extra = targets[which].offset | targets[which].format << 16 | 15 << 24;
                store->target = 1 << sample;
            }
            unit++;
            continue;
        }
        if (loads >> which & 1) {
            for (int axis = 0; axis < 2; axis++) move(FIXED(AT + axis), places[axis]);
            move(FIXED(LEVEL), constant(0));
            add(OpTexture, NONE, NONE, NONE, NONE, NONE)->words = 0x31 | 1u << 6 | 1u << 8 | AT * 2u << 9 | AT * 2u << 16 | LEVEL * 2u << 24 | (uint64_t)unit++ << 32 | 2ull << 40 | 12ull << 43 | 15ull << 48 | 6ull << 52;
            add(OpWait, NONE, NONE, NONE, NONE, NONE);
        } else for (int channel = 0; channel < 4; channel++) move(FIXED(AT + channel), outside(AgxClearColor, (uint32_t)(which * 4 + channel)));
        add(OpTileStore, NONE, NONE, NONE, NONE, NONE)->extra = targets[which].offset | targets[which].format << 16 | 15 << 24;
    }
    finish(&code, AgxAttributePlaces);
    return code;
}

AgxCode agxTileEnd(const AgxTarget *targets, int targetCount, int samples) {
    AgxCode code = { .registerCount = 4, .pointLink = -1, .depthLink = -1 };
    uint32_t unit = 0;
    bytes = NULL; byteCount = byteRoom = 0;
    memset(&g, 0, sizeof g);
    for (int which = 0; which < targetCount; which++) if (targets[which].isThere) {
        uint32_t format = targets[which].format == AgxHalves ? 1 : (uint32_t)targets[which].format;     // halves go as bits
        putWord(0x62 | (uint32_t)targets[which].offset << 16, 4);
        putWord(0x800080B1u | (format & 1) << 8, 4);
        putWord(unit++ | (samples > 1 ? 4u : 2) << 8 | 9 << 11, 4);
        putWord(format >> 1 | 1 << 3, 2);
    }
    putWord(0x88, 2);
    for (int index = 0; index < 8; index++) putWord(0x08, 2);
    if (g.problem) free(bytes); else { code.bytes = bytes; code.byteCount = byteCount; }
    code.problem = g.problem;
    bytes = NULL;
    return code;
}

// What a corner has of its own, out of memory.
static void fetchAttribute(const AgxAttribute *attribute, int which, int number_, int instance) {
    int type = attribute->type, isPacked = type == 0x8D9F || type == 0x8368;
    int bytes_ = type == 0x1400 || type == 0x1401 ? 1 : type == 0x1402 || type == 0x1403 || type == 0x140B ? 2 : 4, isSigned = type == 0x1400 || type == 0x1402 || type == 0x1404 || type == 0x8D9F;
    int index = attribute->divisor ? instance : number_, quotient, rest;
    if (attribute->stride % bytes_) { g.problem = "an attribute that lies askew"; return; }
    if (attribute->divisor > 1) { divide(index, constant((uint32_t)attribute->divisor), &quotient, &rest); index = quotient; }
    int last = outside(AgxLastCorner, (uint32_t)which), at = fresh();     // behind the buffer there may be nothing, which would stop the chip
    index = choose(OpCompare, fresh(), WhenLess, index, last, index, last);
    add(OpMultiplyWhole, at, index, constant((uint32_t)(attribute->stride / bytes_)), constant(0), NONE);
    int count = isPacked ? 1 : attribute->size;
    add(OpLoad, FIXED(AT), at, NONE, NONE, NONE)->extra = (AgxAttributePlaces + which) | (bytes_ == 1 ? 0 : bytes_ == 2 ? 1 : 2) << 8 | ((1 << count) - 1) << 16;
    add(OpWait, NONE, NONE, NONE, NONE, NONE);
    int raw[4];
    for (int one = 0; one < count; one++) raw[one] = move(fresh(), FIXED(AT + one));
    for (int one = 0; one < 4; one++) {
        int to = attribute->registers[one], width = isPacked ? (one == 3 ? 2 : 10) : bytes_ * 8;
        if (to < 0) continue;
        if (one >= (isPacked ? 4 : attribute->size)) { move(to, one < 3 ? constant(0) : attribute->isWhole ? constant(1) : number(1)); continue; }
        int value = isPacked ? raw[0] : raw[one];
        if (type == 0x1406 || type == 0x140B) {
            if (type == 0x140B) { int made = fresh(); half(made, value, Low); value = made; }
            if (attribute->isWhole) convert(to, ToWhole, value); else move(to, value);
            continue;
        }
        if (width < 32) {
            value = shift(OpLeft, fresh(), value, constant((uint32_t)(32 - width - (isPacked ? one * 10 : 0))));
            value = shift(isSigned ? OpRightSigned : OpRight, fresh(), value, constant((uint32_t)(32 - width)));
        }
        if (attribute->isWhole) { move(to, value); continue; }
        value = convert(fresh(), isSigned ? FromWhole : FromUnsigned, value);
        if (attribute->isNormal) value = most(fresh(), times(value, 1 / (float)((1ull << (width - isSigned)) - 1)), number(-1));
        move(to, value);
    }
}

AgxCode agxCorners(const Shader *shader, const AgxAttribute *attributes, int attributeCount, const int *links, int linkCount, int hasPointSize) {
    AgxCode code = { .linkCount = linkCount, .pointLink = -1, .depthLink = -1 };
    if (!begin(shader, 0)) { code.problem = noMemory; return code; }
    int number_ = move(fresh(), FIXED(5)), instance = move(fresh(), FIXED(6)), corner[4];
    if (shader->number >= 0) move(shader->number, number_);
    if (shader->instance >= 0) move(shader->instance, instance);
    for (int which = 0; which < attributeCount; which++) {
        const int *to = attributes[which].registers;
        if (to[0] >= 0 || to[1] >= 0 || to[2] >= 0 || to[3] >= 0) fetchAttribute(&attributes[which], which, number_, instance);
    }
    translateSteps();
    if (!g.problem) {
        for (int axis = 0; axis < 4; axis++) corner[axis] = shader->place[axis] >= 0 ? from(shader->place[axis]) : number(axis == 3);
        corner[2] = multiplyAdd(fresh(), corner[2], outside(GpuScaleZ, 0), multiply(corner[3], outside(GpuOffsetZ, 0)));
        int out = 0;
        #define GIVE(value) do { int given = (value); add(OpGive, NONE, given, NONE, NONE, NONE)->extra = out++; } while (0)
        for (int axis = 0; axis < 4; axis++) GIVE(corner[axis]);
        for (int index = 0; index < linkCount; index++) GIVE(links[index] >= 0 ? from(links[index]) : constant(0));
        if (hasPointSize) GIVE(shader->pointSize >= 0 ? from(shader->pointSize) : number(1));
        if (!g.problem) g.ops[g.count - 1].target = 1;
        code.outputCount = out;
    }
    finish(&code, AgxAttributePlaces + attributeCount);
    return code;
}

void freeAgxCode(AgxCode *code) {
    free(code->bytes);
    free(code->numbers);
    *code = (AgxCode){ 0 };
}
