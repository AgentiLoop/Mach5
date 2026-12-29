// From the steps of Shader.c to instructions of the VideoCore VII. Each of its processors does one instruction for 16
// pixels (four squares) or corners at once, and an instruction has two halves: one that adds and one that multiplies.
//
// First every step becomes operations on registers without end (Op), then those get real registers, 32 or 64, then
// neighbours that do not depend on each other share an instruction, and then the words are written. Which bits mean
// what is known from Mesa's description of the hardware (src/broadcom/qpu, MIT licence).
#include <stdlib.h>
#include <string.h>
#include "GpuCode.h"

// MARK: - Operations

typedef enum { // of the half that adds, and from Multiply on of the other
    OpNothing, OpAddFloat, OpSubtractFloat, OpLeastFloat, OpMostFloat, OpCompareFloat, OpAdd, OpSubtract, OpLeast, OpMost, OpLeastUnsigned, OpMostUnsigned,
    OpLeft, OpRight, OpRightSigned, OpAnd, OpOr, OpXor, OpNot, OpNegate, OpSetMask, OpPlaceX, OpPlaceY, OpIsBack, OpThread, OpLane, OpSettled, OpBarrier, OpIsThere,
    OpInverse, OpInverseRoot, OpExponential, OpLogarithm, OpSine, OpReadCorner, OpWriteCorner,
    OpRound, OpToNearest, OpTruncate, OpToWhole, OpFloor, OpToUnsigned, OpCeiling, OpToSamples, OpAcross, OpDown, OpFromWhole, OpFromUnsigned,
    OpMove, OpAbsolute, OpHalfLow, OpHalfHigh, OpPackHalves,
    OpMultiply, OpMultiplyHigh, OpMultiplyLow, OpMoveToo, OpAddToo, OpSubtractToo,
    // Not of either half:
    OpLoad, OpVarying, OpBranch, OpLabel, OpConfigure, OpResult
} Operation;

enum { AnyOrder, Ascending, Descending };   // two operations are the same number and differ by which operand comes first

// b: what stands where the second operand would be, if there is none; -1: there is one.
static const struct { uint8_t code; int8_t b; uint8_t operands, order; } operations[] = {
    [OpNothing] = { 187, 0, 0, 0 }, [OpAddFloat] = { 5, -1, 2, Ascending }, [OpSubtractFloat] = { 69, -1, 2, 0 }, [OpLeastFloat] = { 133, -1, 2, Ascending }, [OpMostFloat] = { 133, -1, 2, Descending },
    [OpCompareFloat] = { 197, -1, 2, 0 }, [OpAdd] = { 56, -1, 2, 0 }, [OpSubtract] = { 60, -1, 2, 0 }, [OpLeast] = { 120, -1, 2, 0 }, [OpMost] = { 121, -1, 2, 0 },
    [OpLeastUnsigned] = { 122, -1, 2, 0 }, [OpMostUnsigned] = { 123, -1, 2, 0 }, [OpLeft] = { 124, -1, 2, 0 }, [OpRight] = { 125, -1, 2, 0 }, [OpRightSigned] = { 126, -1, 2, 0 },
    [OpAnd] = { 181, -1, 2, 0 }, [OpOr] = { 182, -1, 2, 0 }, [OpXor] = { 183, -1, 2, 0 }, [OpNot] = { 186, 0, 1, 0 }, [OpNegate] = { 186, 1, 1, 0 }, [OpSetMask] = { 186, 6, 1, 0 },
    [OpPlaceX] = { 187, 32, 0, 0 }, [OpPlaceY] = { 187, 36, 0, 0 }, [OpIsBack] = { 187, 11, 0, 0 }, [OpThread] = { 187, 1, 0, 0 }, [OpLane] = { 187, 2, 0, 0 }, [OpSettled] = { 187, 15, 0, 0 }, [OpBarrier] = { 187, 14, 0, 0 }, [OpIsThere] = { 187, 10, 0, 0 },
    [OpInverse] = { 188, 32, 1, 0 }, [OpInverseRoot] = { 188, 33, 1, 0 }, [OpExponential] = { 188, 34, 1, 0 }, [OpLogarithm] = { 188, 35, 1, 0 }, [OpSine] = { 188, 36, 1, 0 },
    [OpReadCorner] = { 188, 0, 1, 0 }, [OpWriteCorner] = { 190, -1, 2, 0 },
    [OpRound] = { 245, 4, 1, 0 }, [OpToNearest] = { 245, 7, 1, 0 }, [OpTruncate] = { 245, 20, 1, 0 }, [OpToWhole] = { 245, 23, 1, 0 }, [OpFloor] = { 245, 36, 1, 0 },
    [OpToUnsigned] = { 245, 39, 1, 0 }, [OpCeiling] = { 245, 52, 1, 0 }, [OpToSamples] = { 245, 55, 1, 0 }, [OpAcross] = { 246, 4, 1, 0 }, [OpDown] = { 246, 20, 1, 0 }, [OpFromWhole] = { 246, 32, 1, 0 }, [OpFromUnsigned] = { 246, 36, 1, 0 },
    [OpMove] = { 249, 3, 1, 0 }, [OpAbsolute] = { 249, 0, 1, 0 }, [OpHalfLow] = { 249, 8, 1, 0 }, [OpHalfHigh] = { 249, 12, 1, 0 }, [OpPackHalves] = { 53, -1, 2, 0 },
    [OpMultiply] = { 21, -1, 2, 0 }, [OpMultiplyHigh] = { 10, -1, 2, 0 }, [OpMultiplyLow] = { 3, -1, 2, 0 }, [OpMoveToo] = { 14, 3, 1, 0 }, [OpAddToo] = { 1, -1, 2, 0 }, [OpSubtractToo] = { 2, -1, 2, 0 }
};
static int isOfMultiplier(Operation op) { return op >= OpMultiply && op <= OpSubtractToo; }

// What an operand or a result is: a register of the steps or one made here (0 and up), a real one, one of 48
// small numbers that need no register, or a place results go to.
#define NONE (-1)
#define REAL(number) (-100 - (number))
#define SMALL(number) (-200 - (number))
#define TO_NOTHING (-306)           // these are -300 minus the hardware's number
#define TO_TILE (-307)
#define TO_TILE_AS_SAID (-308)      // and a number from outside says what comes
#define TO_TEXTURE(which) (-300 - (which))  // of these the last that is written begins the lookup
enum { LookT = 34, LookR, LookSlice, LookLevel, LookCompared, LookS = 33, LookSOfCube = 40, LookSOfTexel, LookSAtLevel };
#define IS_TO_TEXTURE(operand) ((operand) <= TO_TEXTURE(32) && (operand) >= TO_TEXTURE(46))
#define TO_MEMORY (-311)             // what is to be written,
#define TO_ADDRESS (-313)            // and where; without the first it is read. A number from outside says how
#define TO_BARRIER (-318)
#define WORDS_AT_ONCE(count) (0xFFFFFF78u | ((count) == 1 ? 7u : (count)))       // for all four pixels of a square
#define IS_REAL(operand) ((operand) <= -100 && (operand) > -200)
#define IS_SMALL(operand) ((operand) <= -200 && (operand) > -300)
#define IS_PLACE(operand) ((operand) <= -300)

enum When { Always, WhenSet, WhenNotSet };      // the flag of each lane
enum Sets { SetsNothing, SetsIfZero, SetsIfNegative, SetsIfCarry };
enum Jump { JumpIfNone, JumpIfAny };            // has its flag set
typedef struct {
    uint8_t op, when, sets, isFixed;            // isFixed: it stays where it is, and alone
    int to, a, b;
    int target;                                 // of a branch: which label; of a label: its number
    GpuNumber number;                           // of OpLoad, and of what goes to TO_TILE_AS_SAID
    int partners[2];                            // those that share its instruction, or NONE: one that adds, one that multiplies and one that loads can
    int isTaken;                                // it is another one's partner
    int joins;                                  // it was made to share with the one before
    int isFirst;                                // of those that belong together
    int isSwitch;                               // two instructions later others go on, until what was looked up is there
} Op;

#define INVERSES 8
static struct {
    const Shader *shader;
    struct { int of, is; } inverses[INVERSES];  // registers whose inverse is known already
    int inverseCount;
    Op *ops;
    int count, room, registers, labels;
    int flagsOf, flagsAreTurned;                // which register's truth is in the flags; NONE: another thing
    int *spreadOf;                              // for each register of the steps: which one of `spread` it is, or -1
    int aside, asideCount;                      // where this one's part of GpuAside is, once there is something in it, and how much
    int isKernel, group[2], hasBarrier;         // group: what it is given: where its group is, and which lane of it this is
    int isPixels, turns, isInParts, putsAside, usesUniforms, needsRoom;  // needsRoom: only two may be at it at the same time
    const char *problem;
} g;

static Op *add(Operation op, int to, int a, int b) {
    static Op spare;
    if (g.count == g.room) {
        int room = g.room ? g.room * 2 : 1024;
        Op *ops = realloc(g.ops, (size_t)room * sizeof *ops);
        if (!ops) { g.problem = "there is no memory for it"; return &spare; }
        g.ops = ops;
        g.room = room;
    }
    Op *made = &g.ops[g.count++];
    *made = (Op){ .op = (uint8_t)op, .to = to, .a = a, .b = b, .partners = { NONE, NONE } };
    for (int one = 0; one < INVERSES; one++) if (to >= 0 && g.inverses[one].of == to) g.inverses[one].of = NONE;
    if (to >= 0 && to == g.flagsOf) g.flagsOf = NONE;
    return made;
}
static int fresh(void) { return g.registers++; }
static uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }

static int loadNumber(enum GpuNumberKind kind, uint32_t value) {
    int to = fresh();
    add(OpLoad, to, NONE, NONE)->number = (GpuNumber){ kind, value };
    return to;
}
static int smallNumber(uint32_t bits) { // which one of the 48, or -1
    if (bits < 16) return (int)bits;
    if (bits >= 0xFFFFFFF0u) return (int)(bits + 32);
    if (!(bits & 0x7FFFFF) && bits >= 0x3B800000 && bits <= 0x43000000) return 32 + (int)((bits - 0x3B800000) >> 23);
    return -1;
}
static int constant(uint32_t bits) {
    int small = smallNumber(bits);
    return small >= 0 ? SMALL(small) : loadNumber(GpuConstant, bits);
}
static int number(float value) { return constant(bitsOf(value)); }

// An instruction has room for one small number.
static int do2(Operation op, int to, int a, int b) {
    if (IS_SMALL(a) && IS_SMALL(b)) { int moved = fresh(); add(OpMove, moved, a, NONE); a = moved; }
    add(op, to, a, b);
    return to;
}
static int do1(Operation op, int to, int a) { add(op, to, a, NONE); return to; }
static int new2(Operation op, int a, int b) { return do2(op, fresh(), a, b); }
static int new1(Operation op, int a) { return do1(op, fresh(), a); }

// What a step's register holds. What is the same everywhere comes from outside each time.
static int from(int which) {
    int spread = g.spreadOf[which];
    if (spread < 0) return which;
    int same = g.shader->spread[spread].same;
    return same < g.shader->sameCount - g.shader->beforeCount ? constant(g.shader->sameStart[same].u) : loadNumber(GpuSame, (uint32_t)same);
}

// MARK: - Truths, which are all bits or none, and the flags

static void compare(Operation op, enum Sets sets, int a, int b) { do2(op, TO_NOTHING, a, b); g.ops[g.count - 1].sets = (uint8_t)sets; g.flagsOf = NONE; }
static void makeTruth(int to, int isTurned) {
    add(OpMove, to, SMALL(0), NONE);
    add(OpMove, to, SMALL(31), NONE)->when = isTurned ? WhenNotSet : WhenSet;
    g.flagsOf = to;
    g.flagsAreTurned = isTurned;
}
static void needFlags(int truth) {
    if (truth >= 0 && g.flagsOf == truth && !g.putsAside) return;       // between two that use the same flags nothing can be put aside
    add(OpMove, TO_NOTHING, truth, NONE)->sets = SetsIfZero;
    g.flagsOf = truth;
    g.flagsAreTurned = 1;
}
static enum When whenTrue(void) { return g.flagsAreTurned ? WhenNotSet : WhenSet; }

static void forgetInverses(void) { for (int one = 0; one < INVERSES; one++) g.inverses[one].of = NONE; }
static void place(int label) { add(OpLabel, NONE, NONE, NONE)->target = label; g.flagsOf = NONE; forgetInverses(); }

// MARK: - Mathematics

static int multiply(int a, int b) { return new2(OpMultiply, a, b); }
static int plus(int a, int b) { return new2(OpAddFloat, a, b); }
static int minus(int a, int b) { return new2(OpSubtractFloat, a, b); }
static int times(int a, float b) { return multiply(a, number(b)); }
static int inverseOf(int which) { // of a step's register: many things are often divided by the same
    int spread = g.spreadOf[which];
    if (spread >= 0) { // the same everywhere
        int same = g.shader->spread[spread].same;
        return same < g.shader->sameCount - g.shader->beforeCount ? new1(OpInverse, from(which)) : loadNumber(GpuSameInverse, (uint32_t)same);
    }
    for (int one = 0; one < INVERSES && !g.putsAside; one++) if (g.inverses[one].of == which) return g.inverses[one].is;
    int is = new1(OpInverse, which), next = g.inverseCount++ % INVERSES;
    g.inverses[next].of = which;
    g.inverses[next].is = is;
    return is;
}
static int root(int x) { return new1(OpInverse, new1(OpInverseRoot, new2(OpMostFloat, x, SMALL(0)))); }
static int isAlways(int which) { // a number that is known and not 0
    int spread = g.spreadOf[which], same = spread < 0 ? -1 : g.shader->spread[spread].same;
    return same >= 0 && same < g.shader->sameCount - g.shader->beforeCount && g.shader->sameStart[same].f != 0;
}
static int logarithm2(int x) { return new2(OpMostFloat, new1(OpLogarithm, x), number(-1e30f)); }
static int choose(int isTurned, int yes, int no) { // by the flags
    int to = fresh();
    add(OpMove, to, no, NONE);
    add(OpMove, to, yes, NONE)->when = isTurned ? WhenNotSet : WhenSet;
    return to;
}

static int wave(int x, int isCosine) { // the hardware's goes from a quarter turn back to one on
    int turns = times(x, 0.318309886f);
    if (isCosine) turns = plus(turns, number(0.5f));
    int whole = new1(OpRound, turns), wave = new1(OpSine, minus(turns, whole));
    return new2(OpXor, wave, new2(OpLeft, new1(OpToNearest, whole), SMALL(31)));
}

static int arcTangent2(int y, int x) { // as in ShaderRun.c
    static const float parts[] = { 0.00286623f, -0.01616574f, 0.04290961f, -0.07528964f, 0.10656264f, -0.14208899f, 0.19993551f, -0.33333145f };
    int wide = new1(OpAbsolute, x), high = new1(OpAbsolute, y), least = new2(OpLeastFloat, wide, high), most = new2(OpMostFloat, new2(OpMostFloat, wide, high), number(1e-37f));
    int t = multiply(least, new1(OpInverse, most)), s = multiply(t, t), sum = number(parts[0]);
    for (int index = 1; index < 8; index++) sum = plus(multiply(sum, s), number(parts[index]));
    int angle = plus(t, multiply(multiply(t, s), sum)), other = minus(number(1.57079633f), angle);
    compare(OpCompareFloat, SetsIfNegative, wide, high);
    angle = choose(0, other, angle);
    other = minus(number(3.14159265f), angle);
    compare(OpCompareFloat, SetsIfNegative, x, SMALL(0));
    angle = choose(0, other, angle);
    return new2(OpXor, angle, new2(OpAnd, y, constant(0x80000000u)));
}
static int besideOne(int x) { return root(multiply(minus(SMALL(40), x), plus(x, SMALL(40)))); }     // the other side of a triangle whose longest is 1
static int withinOne(int x) { return new2(OpLeastFloat, new2(OpMostFloat, x, number(-1)), SMALL(40)); }

// a / b and what is left, for whole numbers without a sign: by estimates that are never too large.
static void divide(int a, int b, int *quotient, int *rest) {
    int inverse = times(new1(OpInverse, new1(OpFromUnsigned, b)), 0.9999990f), left = a, sum = SMALL(0);
    for (int turn = 0; turn < 3; turn++) {
        int part = new1(OpToUnsigned, multiply(new1(OpFromUnsigned, left), inverse)), product = fresh();
        add(OpMultiplyHigh, TO_NOTHING, part, b);
        add(OpMultiplyLow, product, part, b);
        sum = turn ? new2(OpAdd, sum, part) : part;
        left = new2(OpSubtract, left, product);
    }
    for (int turn = 0; turn < 2; turn++) {
        int more = new2(OpAdd, sum, SMALL(1)), less = new2(OpSubtract, left, b);
        compare(OpSubtract, SetsIfCarry, left, b);
        int newSum = choose(1, more, sum), newLeft = fresh();
        add(OpMove, newLeft, left, NONE);
        add(OpMove, newLeft, less, NONE)->when = WhenNotSet;
        sum = newSum;
        left = newLeft;
    }
    // By nothing: 0.
    add(OpMove, TO_NOTHING, b, NONE)->sets = SetsIfZero;
    g.flagsOf = NONE;
    add(OpMove, sum, SMALL(0), NONE)->when = WhenSet;
    add(OpMove, left, SMALL(0), NONE)->when = WhenSet;
    *quotient = sum;
    *rest = left;
}

static void divideSigned(int to, int a, int b, int isRest) {
    int quotient, rest, signA = new2(OpRightSigned, a, SMALL(31)), signB = new2(OpRightSigned, b, SMALL(31));      // all bits or none
    divide(new2(OpSubtract, new2(OpXor, a, signA), signA), new2(OpSubtract, new2(OpXor, b, signB), signB), &quotient, &rest);
    int sign = isRest ? signA : new2(OpXor, signA, signB);
    do2(OpSubtract, to, new2(OpXor, isRest ? rest : quotient, sign), sign);
}

// MARK: - Textures

static int numberOfTexture(enum GpuNumberKind kind, const TextureUse *use, uint32_t bits) { return loadNumber(kind, (uint32_t)use->number << 4 | bits); }

static int offsetOf(int which) { // it has to be known now
    int spread = g.spreadOf[which], same = spread < 0 ? -1 : g.shader->spread[spread].same;
    if (same < 0 || same >= g.shader->sameCount - g.shader->beforeCount) { g.problem = "a texture's offset that is not constant"; return 0; }
    return g.shader->sameStart[same].i;
}

// The level for how fast the place moves from pixel to pixel.
static int levelOfSlopes(const TextureUse *use) {
    int sizes[3], most = NONE, axes = use->shape == SamplerCube || use->shape == SamplerDeep ? 3 : 2;
    for (int axis = 0; axis < axes; axis++) sizes[axis] = use->shape == SamplerCube && axis ? sizes[0] : numberOfTexture(GpuTextureSize, use, 8 | (uint32_t)axis);
    for (int side = 0; side < 2; side++) {
        int sum = NONE;
        for (int axis = 0; axis < axes; axis++) {
            int by = multiply(from(use->slopes[side * 3 + axis]), sizes[axis]), square = multiply(by, by);
            sum = sum == NONE ? square : plus(sum, square);
        }
        most = most == NONE ? sum : new2(OpMostFloat, most, sum);
    }
    int level = times(new1(OpLogarithm, most), 0.5f);
    return use->shape == SamplerCube ? minus(level, SMALL(40)) : level;
}

// So many words from there. Others go on until they are here.
static void loadWords(int base, int offset, const int *to, int count) {
    add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = 1;
    g.ops[g.count - 1].isFirst = 1;
    add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = 2;
    add(OpAdd, TO_ADDRESS, base, offset)->number = (GpuNumber){ GpuConstant, WORDS_AT_ONCE((uint32_t)count) };
    for (int index = 0; index < count; index++) add(OpResult, to[index], NONE, NONE);
    g.flagsOf = NONE;
    g.isInParts = 1;
}

// MARK: - Memory that others see too

static int isBelow(int a, int b) { int to = fresh(); compare(OpSubtract, SetsIfCarry, a, b); makeTruth(to, 0); return to; }        // without a sign
static int both(int a, int b) { return new2(OpAnd, a, b); }
static int sharedPlace(void) { // of this group's part of what each has for itself
    int bits = gpuGroupBits(g.shader), number = new2(OpAnd, new2(OpRight, g.group[1], SMALL(16)), constant((1u << (16 - bits)) - 1)), product = fresh(), size = constant((uint32_t)g.shader->sharedWords * 4);
    if (IS_SMALL(size)) size = new1(OpMove, size);
    add(OpMultiplyHigh, TO_NOTHING, number, size);
    add(OpMultiplyLow, product, number, size);
    return new2(OpAdd, loadNumber(GpuStorage, SHADER_SHARED), product);
}
static int memoryPlace(int which) { return which == SHADER_SHARED ? sharedPlace() : loadNumber(GpuStorage, (uint32_t)which); }

static void load(int to, int index, int which) { // 0 where there is nothing
    int place = new2(OpAdd, memoryPlace(which), new2(OpLeft, index, SMALL(2))), nothing = loadNumber(GpuNothing, 0), count = loadNumber(GpuStorageWords, (uint32_t)which);
    compare(OpSubtract, SetsIfCarry, index, count);
    loadWords(choose(0, place, nothing), SMALL(0), &to, 1);
}

// The lanes of which `truth` holds write, or change what is there: then `to` is what it was before.
#define CHANGES(kind, words) (0xFFFFFF80u | (uint32_t)(kind) << 3 | ((words) == 1 ? 7u : (words)))
static void changeWords(int place, int truth, const int *values, int valueCount, uint32_t how, int to) {
    int kept[4];
    for (int index = 0; index < valueCount; index++) kept[index] = IS_SMALL(values[index]) ? new1(OpMove, values[index]) : values[index];
    add(OpMove, TO_NOTHING, truth, NONE)->sets = SetsIfZero;
    for (int index = valueCount; index < 2; index++) { add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = index == valueCount ? 1 : 2; g.ops[g.count - 1].isFirst = index == valueCount; }
    for (int index = 0; index < valueCount; index++) add(OpMove, TO_MEMORY, kept[index], NONE);
    if (valueCount >= 2) g.ops[g.count - 2].isSwitch = 1;
    Op *last = add(OpAdd, TO_ADDRESS, place, SMALL(0));
    last->number = (GpuNumber){ GpuConstant, how };
    last->when = WhenNotSet;
    if (to == NONE) add(OpSettled, TO_NOTHING, NONE, NONE); else add(OpResult, to, NONE, NONE);
    g.flagsOf = NONE;
    g.isInParts = 1;
}

static void changeMemory(const Step *step) {
    int which = step->extra & 255, index = from(step->a), place = new2(OpAdd, memoryPlace(which), new2(OpLeft, index, SMALL(2))), values[2] = { from(step->b) };
    int truth = both(from(step->c), isBelow(index, loadNumber(GpuStorageWords, (uint32_t)which)));
    if (step->doing == DoStore) { changeWords(place, truth, values, 1, CHANGES(15, 1), NONE); return; }
    static const uint8_t kinds[] = { [AtomicAdd] = 0, [AtomicLeastWhole] = 6, [AtomicMostWhole] = 7, [AtomicLeastUnsigned] = 4, [AtomicMostUnsigned] = 5, [AtomicAnd] = 8, [AtomicOr] = 9, [AtomicXor] = 10, [AtomicExchange] = 2, [AtomicSwapIf] = 3 };
    int kind = step->extra >> 8, count = 1, old = fresh();
    if (kind == AtomicSwapIf) { values[1] = values[0]; values[0] = from(step->d); count = 2; }
    changeWords(place, truth, values, count, CHANGES(kinds[kind], count), old);
    do2(OpAnd, step->to, old, truth);           // of the others: 0
}

static void waitForGroup(void) { // all that was written is settled already
    add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = 1;
    g.ops[g.count - 1].isFirst = 1;
    add(OpBarrier, TO_BARRIER, NONE, NONE);
    add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = 2;
    g.flagsOf = NONE;
    g.isInParts = g.hasBarrier = 1;
}

// What a group has together begins as zeros: its lanes share that out.
static void clearShared(int lane, int size, int label) {
    int base = sharedPlace(), place = fresh(), end = constant((uint32_t)g.shader->sharedWords * 4), step = constant((uint32_t)size * 4), nothing = SMALL(0);
    do2(OpLeft, place, lane, SMALL(2));
    add(OpLabel, NONE, NONE, NONE)->target = label;
    g.flagsOf = NONE;
    changeWords(new2(OpAdd, base, place), isBelow(place, end), &nothing, 1, CHANGES(15, 1), NONE);
    do2(OpAdd, place, place, step);
    compare(OpSubtract, SetsIfCarry, place, end);
    Op *branch = add(OpBranch, NONE, NONE, NONE);
    branch->target = label;
    branch->when = WhenSet;
    branch->b = JumpIfAny;
    waitForGroup();
}

// What is outside of an image reads as 0 and stays as it is.
static void useImage(const TextureUse *use) {
    int isDeep = use->shape != SamplerFlat, place[3], truth = NONE, writes[8][2], count = 0;
    if (use->kind == LookImageSize) { for (int axis = 0; axis < 3; axis++) if (use->to[axis] >= 0) do1(OpMove, use->to[axis], numberOfTexture(GpuImageSize, use, (uint32_t)axis)); return; }
    for (int axis = 0; axis < 2 + isDeep; axis++) {
        place[axis] = from(use->place[axis]);
        if (IS_SMALL(place[axis])) place[axis] = new1(OpMove, place[axis]);
        int isIn = isBelow(place[axis], numberOfTexture(GpuImageSize, use, (uint32_t)axis));
        truth = truth == NONE ? isIn : both(truth, isIn);
    }
    writes[count][0] = LookT; writes[count++][1] = place[1];
    if (isDeep) { writes[count][0] = use->shape == SamplerDeep ? LookR : LookSlice; writes[count++][1] = place[2]; }
    if (use->kind == LookImage) {
        int got[4], wanted = 0;
        for (int channel = 0; channel < 4; channel++) if (use->to[channel] >= 0) { wanted |= 1 << channel; got[channel] = fresh(); }
        if (!wanted) return;
        writes[count][0] = LookLevel; writes[count++][1] = new1(OpMove, SMALL(0));
        writes[count][0] = LookSOfTexel; writes[count++][1] = place[0];
        add(OpConfigure, NONE, NONE, NONE)->number = (GpuNumber){ GpuImage, (uint32_t)use->number << 4 | (uint32_t)wanted };
        add(OpConfigure, NONE, NONE, NONE)->number = (GpuNumber){ GpuConstant, 1 };
        for (int index = 0; index < count; index++) add(OpMove, TO_TEXTURE(writes[index][0]), writes[index][1], NONE);
        g.ops[g.count - 3].isSwitch = 1;
        for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) add(OpResult, got[channel], NONE, NONE);
        g.flagsOf = NONE;
        g.isInParts = 1;
        for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) do2(OpAnd, use->to[channel], got[channel], truth);
        return;
    }
    int values[4], words[4], wordCount = 4;
    truth = both(truth, from(use->level));
    for (int channel = 0; channel < 4; channel++) values[channel] = words[channel] = from(use->slopes[channel]);
    switch (gpuImageFormat(use->format)) {
    case GpuBytes:
        wordCount = 1;
        for (int channel = 0; channel < 4; channel++) {
            int byte = new1(OpToNearest, multiply(new2(OpLeastFloat, new2(OpMostFloat, values[channel], SMALL(0)), SMALL(40)), number(255)));
            words[0] = channel ? new2(OpOr, words[0], new2(OpLeft, byte, constant((uint32_t)channel * 8))) : byte;
        }
        break;
    case GpuHalves: wordCount = 2; for (int half = 0; half < 2; half++) words[half] = new2(OpPackHalves, values[half * 2], values[half * 2 + 1]); break;
    default: for (int channel = 0; channel < 4; channel++) if (IS_SMALL(words[channel])) words[channel] = new1(OpMove, words[channel]); break;
    }
    if (count + wordCount + 1 > 4) g.needsRoom = 1;
    add(OpMove, TO_NOTHING, truth, NONE)->sets = SetsIfZero;
    add(OpConfigure, NONE, NONE, NONE)->number = (GpuNumber){ GpuImage, (uint32_t)use->number << 4 };
    for (int index = 0; index < count; index++) add(OpMove, TO_TEXTURE(writes[index][0]), writes[index][1], NONE);
    for (int index = 0; index < wordCount; index++) add(OpMove, TO_MEMORY, words[index], NONE);
    add(OpMove, TO_TEXTURE(LookSOfTexel), place[0], NONE)->when = WhenNotSet;
    g.ops[g.count - 3].isSwitch = 1;
    add(OpSettled, TO_NOTHING, NONE, NONE);
    g.flagsOf = NONE;
    g.isInParts = 1;
}

static void lookUp(const TextureUse *use) {
    if (isImageLook(use->kind)) { useImage(use); return; }
    int isCube = use->shape == SamplerCube, isTexel = use->kind == LookTexel, writes[6][2], writeCount = 0;
    if (use->kind == LookSize) {
        for (int axis = 0; axis < (use->shape == SamplerFlat || isCube ? 2 : 3); axis++) if (use->to[axis] >= 0) {
            int size = numberOfTexture(GpuTextureSize, use, (uint32_t)axis);
            if (axis == 2 && use->shape == SamplerLayers) do1(OpMove, use->to[axis], size);
            else do2(OpMost, use->to[axis], new2(OpRight, size, from(use->level)), SMALL(1));
        }
        return;
    }
    uint32_t wanted = 0, bits = 15u << 20;
    for (int channel = 0; channel < 4; channel++) if (use->to[channel] >= 0) wanted |= 1u << channel;
    if (!wanted) return;
    int place[3] = { from(use->place[0]), from(use->place[1]), use->shape == SamplerFlat ? NONE : from(use->place[2]) }, level = NONE, start = LookS;
    if (use->offset[0] >= 0) for (int axis = 0; axis < 3; axis++) if (use->offset[axis] >= 0 && place[axis] != NONE) {
        int by = offsetOf(use->offset[axis]);
        if (isTexel) place[axis] = new2(OpAdd, place[axis], constant((uint32_t)by)); else bits |= (uint32_t)(by & 15) << (8 + axis * 4);
    }
    if (use->kind == LookAt || isTexel) level = from(use->level);
    else if (use->kind == LookSlopes) level = levelOfSlopes(use);
    else if (!g.isPixels) level = new1(OpMove, SMALL(0));           // corners have no neighbours
    int isSaid = level != NONE;
    if (!isSaid && use->hasBias) level = from(use->level);
    if (isCube) {
        int most = new2(OpMostFloat, new2(OpMostFloat, new1(OpAbsolute, place[0]), new1(OpAbsolute, place[1])), new1(OpAbsolute, place[2])), inverse = new1(OpInverse, most);
        for (int axis = 0; axis < 3; axis++) place[axis] = multiply(place[axis], inverse);
        start = LookSOfCube;
        if (isSaid) bits |= 2;
    } else if (isTexel) start = LookSOfTexel; else if (isSaid) start = LookSAtLevel;
    #define GIVE(where, what) do { writes[writeCount][0] = (where); writes[writeCount++][1] = (what); } while (0)
    GIVE(LookT, place[1]);
    if (use->shape == SamplerLayers) GIVE(LookSlice, isTexel ? place[2] : new1(OpRound, place[2])); else if (place[2] != NONE) GIVE(LookR, place[2]);
    if (level != NONE) GIVE(LookLevel, level);
    if (use->isShadow) GIVE(LookCompared, from(use->place[3]));
    GIVE(start, place[0]);
    #undef GIVE
    for (int index = 0; index < writeCount; index++) if (IS_SMALL(writes[index][1])) writes[index][1] = new1(OpMove, writes[index][1]);
    if (writeCount > 4) g.needsRoom = 1;        // it has 16 places for all that are at it
    // Nothing comes between these. What comes back are always 32 bits a channel.
    add(OpConfigure, NONE, NONE, NONE)->number = (GpuNumber){ GpuTexture, (uint32_t)use->number << 4 | wanted };
    add(OpConfigure, NONE, NONE, NONE)->number = isTexel ? (GpuNumber){ GpuConstant, 1 } : (GpuNumber){ GpuSampler, (uint32_t)use->number << 4 | 1 };
    if (bits != 15u << 20) add(OpConfigure, NONE, NONE, NONE)->number = (GpuNumber){ GpuConstant, bits };
    for (int index = 0; index < writeCount; index++) add(OpMove, TO_TEXTURE(writes[index][0]), writes[index][1], NONE);
    if (!g.problem) g.ops[g.count - 3].isSwitch = 1;
    for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) add(OpResult, use->to[channel], NONE, NONE);
    g.flagsOf = NONE;
    g.isInParts = 1;
}

// What a program makes may only be given out in its last part, which begins with two switches in a row, on every way through it.
static void beginLastPart(void) {
    int last = g.count - 1;
    if (!g.isInParts || g.problem) return;
    while (last >= 0 && !g.ops[last].isSwitch && g.ops[last].op != OpLabel && g.ops[last].op != OpBranch) last--;
    if (last > 0 && g.ops[last].isSwitch == 2) last--;
    if (last >= 0 && g.ops[last].isSwitch && !g.putsAside) { g.ops[last + 1].isSwitch = 1; return; }       // but nothing put aside can come back behind it
    for (int index = 0; index < 3; index++) add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = index < 2 ? 1 : 2;
}

// MARK: - Steps

static void translateStep(const Step *step) {
    int to = step->to, a = 0, b = 0, c = 0, quotient, rest;
    int count = step->doing >= DoAdd && step->doing <= DoCopy ? 1 : 0;
    if (step->doing == DoUniformAt || step->doing == DoAcross || step->doing == DoDown || count) a = step->doing > DoChoose && step->doing != DoKeep && step->doing != DoCopy ? 0 : from(step->a);
    switch (step->doing) {      // those with more than one
    case DoMultiplyAdd: case DoChoose: c = from(step->c);   // and:
    case DoAdd: case DoSubtract: case DoMultiply: case DoDivide: case DoLeast: case DoMost: case DoModulo: case DoArcTangent2: case DoPower:
    case DoLess: case DoLessEqual: case DoEqual: case DoDifferent: case DoAddWhole: case DoSubtractWhole: case DoMultiplyWhole: case DoDivideWhole: case DoDivideUnsigned:
    case DoRestWhole: case DoRestUnsigned: case DoLeastWhole: case DoMostWhole: case DoLeastUnsigned: case DoMostUnsigned: case DoLessWhole: case DoLessEqualWhole:
    case DoLessUnsigned: case DoLessEqualUnsigned: case DoEqualWhole: case DoDifferentWhole: case DoAnd: case DoOr: case DoXor: case DoLeft: case DoRightWhole: case DoRightUnsigned:
    case DoPackHalf: b = from(step->b); break;
    case DoKeep: b = step->b; break;
    default: break;
    }
    switch (step->doing) {
    case DoAdd: do2(OpAddFloat, to, a, b); break;
    case DoSubtract: do2(OpSubtractFloat, to, a, b); break;
    case DoMultiply: do2(OpMultiply, to, a, b); break;
    case DoDivide: do2(OpMultiply, to, a, inverseOf(step->b)); break;
    case DoMultiplyAdd: do2(OpAddFloat, to, multiply(a, b), c); break;
    case DoNegate: do2(OpXor, to, a, constant(0x80000000u)); break;
    case DoAbsolute: do1(OpAbsolute, to, a); break;
    case DoSign: {
        int less = number(-1);
        compare(OpCompareFloat, SetsIfNegative, SMALL(0), a);
        add(OpMove, to, SMALL(0), NONE);
        add(OpMove, to, SMALL(40), NONE)->when = WhenSet;
        compare(OpCompareFloat, SetsIfNegative, a, SMALL(0));
        add(OpMove, to, less, NONE)->when = WhenSet;
        break;
    }
    case DoFloor: do1(OpFloor, to, a); break;
    case DoCeiling: do1(OpCeiling, to, a); break;
    case DoTruncate: do1(OpTruncate, to, a); break;
    case DoRound: do1(OpFloor, to, plus(a, number(0.5f))); break;
    case DoFraction: do2(OpSubtractFloat, to, a, new1(OpFloor, a)); break;
    case DoLeast: do2(OpLeastFloat, to, a, b); break;
    case DoMost: do2(OpMostFloat, to, a, b); break;
    case DoModulo: do2(OpSubtractFloat, to, a, multiply(b, new1(OpFloor, multiply(a, new1(OpInverse, b))))); break;
    case DoRoot: do1(OpMove, to, root(a)); break;
    case DoInverseRoot: do1(OpInverseRoot, to, new2(OpMostFloat, a, number(1e-38f))); break;
    case DoSine: do1(OpMove, to, wave(a, 0)); break;
    case DoCosine: do1(OpMove, to, wave(a, 1)); break;
    case DoTangent: do2(OpMultiply, to, wave(a, 0), new1(OpInverse, wave(a, 1))); break;
    case DoArcSine: a = withinOne(a); do1(OpMove, to, arcTangent2(a, besideOne(a))); break;
    case DoArcCosine: a = withinOne(a); do1(OpMove, to, arcTangent2(besideOne(a), a)); break;
    case DoArcTangent: do1(OpMove, to, arcTangent2(a, new1(OpMove, SMALL(40)))); break;
    case DoArcTangent2: do1(OpMove, to, arcTangent2(a, b)); break;
    case DoSineH: case DoCosineH: {
        int power = new1(OpExponential, times(a, 1.44269504f)), other = new1(OpInverse, power);
        do2(OpMultiply, to, new2(step->doing == DoSineH ? OpSubtractFloat : OpAddFloat, power, other), number(0.5f));
        break;
    }
    case DoTangentH: {
        int power = new1(OpExponential, times(new2(OpLeastFloat, new2(OpMostFloat, a, number(-9)), number(9)), 2.88539008f));
        do2(OpMultiply, to, minus(power, SMALL(40)), new1(OpInverse, plus(power, SMALL(40))));
        break;
    }
    case DoArcSineH: {
        int size = new1(OpAbsolute, a), result = times(logarithm2(plus(size, root(plus(multiply(a, a), SMALL(40))))), 0.69314718f);
        do2(OpXor, to, result, new2(OpAnd, a, constant(0x80000000u)));
        break;
    }
    case DoArcCosineH: do2(OpMultiply, to, logarithm2(plus(a, root(minus(multiply(a, a), SMALL(40))))), number(0.69314718f)); break;
    case DoArcTangentH: do2(OpMultiply, to, logarithm2(multiply(plus(a, SMALL(40)), new1(OpInverse, minus(SMALL(40), a)))), number(0.5f * 0.69314718f)); break;
    case DoPower: do1(OpExponential, to, multiply(isAlways(step->b) ? new1(OpLogarithm, a) : logarithm2(a), b)); break;       // of 0 the logarithm has no end, which times 0 is no number
    case DoExponential: do1(OpExponential, to, times(a, 1.44269504f)); break;
    case DoLogarithm: do2(OpMultiply, to, logarithm2(a), number(0.69314718f)); break;
    case DoExponential2: do1(OpExponential, to, a); break;
    case DoLogarithm2: do1(OpMove, to, logarithm2(a)); break;
    case DoLess: compare(OpCompareFloat, SetsIfNegative, a, b); makeTruth(to, 0); break;
    case DoLessEqual: compare(OpCompareFloat, SetsIfCarry, a, b); makeTruth(to, 0); break;
    case DoEqual: compare(OpCompareFloat, SetsIfZero, a, b); makeTruth(to, 0); break;
    case DoDifferent: compare(OpCompareFloat, SetsIfZero, a, b); makeTruth(to, 1); break;
    case DoIsNan: { int size = new2(OpAnd, a, constant(0x7FFFFFFFu)), most = constant(0x7F800000u); compare(OpSubtract, SetsIfCarry, most, size); makeTruth(to, 0); break; }
    case DoIsInfinite: { int size = new2(OpAnd, a, constant(0x7FFFFFFFu)), most = constant(0x7F800000u); compare(OpXor, SetsIfZero, most, size); makeTruth(to, 0); break; }
    case DoAddWhole: do2(OpAdd, to, a, b); break;
    case DoSubtractWhole: do2(OpSubtract, to, a, b); break;
    case DoMultiplyWhole:
        if (IS_SMALL(a) && IS_SMALL(b)) a = new1(OpMove, a);
        add(OpMultiplyHigh, TO_NOTHING, a, b);
        add(OpMultiplyLow, to, a, b);
        break;
    case DoDivideWhole: divideSigned(to, a, b, 0); break;
    case DoRestWhole: divideSigned(to, a, b, 1); break;
    case DoDivideUnsigned: case DoRestUnsigned:
        if (IS_SMALL(a)) a = new1(OpMove, a);
        if (IS_SMALL(b)) b = new1(OpMove, b);
        divide(a, b, &quotient, &rest);
        do1(OpMove, to, step->doing == DoDivideUnsigned ? quotient : rest);
        break;
    case DoNegateWhole: do1(OpNegate, to, a); break;
    case DoAbsoluteWhole: do2(OpMost, to, a, new1(OpNegate, a)); break;
    case DoSignWhole: do2(OpMost, to, new2(OpLeast, a, SMALL(1)), SMALL(31)); break;
    case DoLeastWhole: do2(OpLeast, to, a, b); break;
    case DoMostWhole: do2(OpMost, to, a, b); break;
    case DoLeastUnsigned: do2(OpLeastUnsigned, to, a, b); break;
    case DoMostUnsigned: do2(OpMostUnsigned, to, a, b); break;
    case DoLessWhole: compare(OpLeast, SetsIfCarry, b, a); makeTruth(to, 0); break;
    case DoLessEqualWhole: compare(OpLeast, SetsIfCarry, a, b); makeTruth(to, 1); break;
    case DoLessUnsigned: compare(OpSubtract, SetsIfCarry, a, b); makeTruth(to, 0); break;
    case DoLessEqualUnsigned: compare(OpSubtract, SetsIfCarry, b, a); makeTruth(to, 1); break;
    case DoEqualWhole: compare(OpXor, SetsIfZero, a, b); makeTruth(to, 0); break;
    case DoDifferentWhole: compare(OpXor, SetsIfZero, a, b); makeTruth(to, 1); break;
    case DoAnd: do2(OpAnd, to, a, b); break;
    case DoOr: do2(OpOr, to, a, b); break;
    case DoXor: do2(OpXor, to, a, b); break;
    case DoNot: do1(OpNot, to, a); break;
    case DoLeft: do2(OpLeft, to, a, b); break;
    case DoRightWhole: do2(OpRightSigned, to, a, b); break;
    case DoRightUnsigned: do2(OpRight, to, a, b); break;
    case DoToWhole: do1(OpToWhole, to, a); break;
    case DoToUnsigned: do1(OpToUnsigned, to, new2(OpMostFloat, a, SMALL(0))); break;
    case DoFromWhole: do1(OpFromWhole, to, a); break;
    case DoFromUnsigned: do1(OpFromUnsigned, to, a); break;
    case DoPackHalf: do2(OpPackHalves, to, a, b); break;
    case DoUnpackLow: do1(OpHalfLow, to, a); break;
    case DoUnpackHigh: do1(OpHalfHigh, to, a); break;
    case DoChoose: {
        needFlags(a);
        enum When when = whenTrue();
        int kept = g.flagsOf, isTurned = g.flagsAreTurned;
        add(OpMove, to, c, NONE);
        add(OpMove, to, b, NONE)->when = (uint8_t)when;
        if (kept != to) { g.flagsOf = kept; g.flagsAreTurned = isTurned; }
        break;
    }
    case DoKeep: {
        needFlags(from(b));
        int kept = g.flagsOf;
        add(OpMove, to, a, NONE)->when = (uint8_t)whenTrue();
        if (kept != to) g.flagsOf = kept;
        break;
    }
    case DoCopy: do1(OpMove, to, a); break;
    case DoAcross: if (g.isPixels) do1(OpAcross, to, a); else do1(OpMove, to, SMALL(0)); break;
    case DoDown: if (g.isPixels) do1(OpDown, to, a); else do1(OpMove, to, SMALL(0)); break;
    case DoUniformAt: {
        int many = (int)(step->c | (uint32_t)step->d << 16);
        int index = new2(OpLeast, new2(OpMost, a, SMALL(0)), constant((uint32_t)many - 1));
        do1(OpMove, to, loadNumber(GpuUniform, (uint32_t)step->extra));
        for (int one = 1; one < many; one++) {
            int value = loadNumber(GpuUniform, (uint32_t)(step->extra + one)), which = constant((uint32_t)one);
            compare(OpXor, SetsIfZero, index, which);
            add(OpMove, to, value, NONE)->when = WhenSet;
        }
        break;
    }
    case DoTexture: lookUp(&g.shader->textures[step->extra]); break;
    case DoLoad: load(to, from(step->a), step->extra); break;
    case DoStore: case DoAtomic: changeMemory(step); break;
    case DoWordCount: do1(OpMove, to, loadNumber(GpuStorageWords, (uint32_t)step->extra)); break;
    case DoBarrier: if (!step->extra) waitForGroup(); break;
    default: g.problem = "an unknown step"; break;
    }
}

#define FEW 8                           // of the uniforms one is chosen here, of more in memory
static int isManyAt(const Step *step) { return step->doing == DoUniformAt && (step->c | step->d << 16) > FEW; }
// Those that follow each other are brought together. How many steps that were.
static int loadUniforms(const Step *step, int most) {
    int count = 1, to[4], many = step->c | step->d << 16;
    while (count < 4 && count < most && isManyAt(&step[count]) && step[count].a == step->a && step[count].c == step->c && step[count].d == step->d && step[count].extra == step->extra + count && step[count - 1].to != step->a) count++;
    if (step->extra % 4) count = 1;
    for (int index = 0; index < count; index++) to[index] = step[index].to;
    int index = new2(OpLeast, new2(OpMost, from(step->a), SMALL(0)), constant((uint32_t)many - 1));
    g.usesUniforms = 1;
    loadWords(loadNumber(GpuUniformPlace, (uint32_t)step->extra), new2(OpLeft, index, SMALL(2)), to, count);
    return count;
}

// A way only some go that is over soon: all go it, which is cheaper than a jump. What is made there nobody else looks at.
#define SHORT 16
static int isShort(const Step *step) {
    if (step->doing != DoIf) return 0;
    const Step *end = &g.shader->steps[step->extra];
    if (end - step > SHORT) return 0;
    for (const Step *one = step + 1; one < end; one++) if ((one->doing < DoAdd || one->doing > DoLogarithm2) && (one->doing < DoLess || one->doing > DoChoose || (one->doing >= DoDivideWhole && one->doing <= DoRestUnsigned)) && one->doing != DoIf && one->doing != DoEnd) return 0;
    return 1;
}
static int isAimedAt(int index) { for (int one = index; one-- > 0;) if (g.shader->steps[one].doing == DoIf && g.shader->steps[one].extra == index) return !isShort(&g.shader->steps[one]); return 1; }

// Labels are numbered by the step that comes after them.
static void translateSteps(void) {
    const Shader *shader = g.shader;
    int hasLoops = 0;
    for (int index = 0; index < shader->stepCount; index++) hasLoops |= shader->steps[index].doing == DoLoop;
    if (hasLoops) { g.turns = fresh(); add(OpMove, g.turns, SMALL(0), NONE); }
    for (int index = 0; index < shader->stepCount && !g.problem; index++) {
        const Step *step = &shader->steps[index];
        switch (step->doing) {
        case DoFinish: return;
        case DoEnd: if (!isAimedAt(index)) break;
            // fall through
        case DoLoop: place(index); break;
        case DoIf: if (isShort(step)) break;
            // fall through
        case DoWhile: {
            needFlags(from(step->a));
            Op *branch = add(OpBranch, NONE, NONE, NONE);
            branch->target = step->doing == DoIf ? step->extra : step->extra + 1;
            branch->when = whenTrue() == WhenSet ? WhenSet : WhenNotSet;
            branch->b = JumpIfNone;
            break;
        }
        case DoAgain: {
            // No program may go round for ever.
            int most = constant(g.isKernel ? 1u << 24 : 65536);
            add(OpAdd, g.turns, g.turns, SMALL(1));
            compare(OpSubtract, SetsIfNegative, g.turns, most);
            Op *branch = add(OpBranch, NONE, NONE, NONE);
            branch->target = step->extra;
            branch->when = WhenSet;
            branch->b = JumpIfAny;
            place(index + 1);
            break;
        }
        case DoUniformAt: if (isManyAt(step)) { index += loadUniforms(step, shader->stepCount - index) - 1; break; }     // or else:
        default: translateStep(step); break;
        }
    }
}

// MARK: - Registers

static uint32_t *liveBefore;        // for each operation a bit for each register, and one for the flags
static int liveWords;
#define HAS(set, bit) ((set)[(bit) / 32] >> (bit) % 32 & 1)
#define PUT(set, bit) ((set)[(bit) / 32] |= 1u << (bit) % 32)
#define TAKE(set, bit) ((set)[(bit) / 32] &= ~(1u << (bit) % 32))
static uint32_t *setAt(int index) { return liveBefore + (size_t)index * (size_t)liveWords; }
static int usesFlags(const Op *op) { return op->when != Always; }
static int isOfLookup(const Op *op) { return op->isSwitch || op->op == OpSettled || op->op == OpBarrier || op->to == TO_MEMORY || op->to == TO_ADDRESS || op->op == OpConfigure || op->op == OpResult || IS_TO_TEXTURE(op->to); }
static int hasEffect(const Op *op) { return op->op == OpBranch || op->op == OpLabel || op->op == OpVarying || op->op == OpSetMask || op->op == OpWriteCorner || op->op == OpReadCorner || op->to == TO_TILE || op->to == TO_TILE_AS_SAID || op->isFixed || isOfLookup(op); }

static int labelPlace(int label) { for (int index = 0; index < g.count; index++) if (g.ops[index].op == OpLabel && g.ops[index].target == label) return index; return -1; }

// What is still wanted before each operation; those whose result nobody wants are taken out. 0: there is no memory.
static int findLive(void) {
    int flags = g.registers;
    for (int again = 1; again;) {
        again = 0;
        liveWords = flags / 32 + 1;
        free(liveBefore);
        liveBefore = calloc((size_t)(g.count + 1) * (size_t)liveWords, 4);
        uint32_t *now = calloc((size_t)liveWords, 4);
        if (!liveBefore || !now) { free(now); return 0; }
        for (int isChanged = 1; isChanged;) {
            isChanged = 0;
            memset(now, 0, (size_t)liveWords * 4);
            for (int index = g.count - 1; index >= 0; index--) {
                const Op *op = &g.ops[index];
                if (op->op == OpBranch) { const uint32_t *there = setAt(labelPlace(op->target)); for (int word = 0; word < liveWords; word++) now[word] |= there[word]; }
                if (op->to >= 0 && op->when == Always) TAKE(now, op->to);
                if (op->sets) TAKE(now, flags);
                if (op->to >= 0 && op->when != Always) PUT(now, op->to);
                if (usesFlags(op)) PUT(now, flags);
                if (op->a >= 0) PUT(now, op->a);
                if (op->b >= 0 && op->op != OpBranch) PUT(now, op->b);
                uint32_t *before = setAt(index);
                for (int word = 0; word < liveWords; word++) if (now[word] & ~before[word]) { isChanged = 1; before[word] |= now[word]; }
                memcpy(now, before, (size_t)liveWords * 4);
            }
        }
        free(now);
        int kept = 0;
        for (int index = 0; index < g.count; index++) {
            const Op *op = &g.ops[index];
            const uint32_t *after = setAt(index + 1);
            int isWanted = hasEffect(op) || (op->to >= 0 && HAS(after, op->to)) || (op->sets && HAS(after, flags));
            if (!isWanted && op->op == OpMultiplyHigh) isWanted = g.ops[index + 1].op == OpMultiplyLow && HAS(setAt(index + 2), g.ops[index + 1].to);
            if (isWanted) g.ops[kept++] = *op; else again = 1;
        }
        g.count = kept;
    }
    // Where some lanes' way leaves out a part, what is wanted before and after it keeps its place in there.
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        if (op->op != OpBranch) continue;
        int end = labelPlace(op->target), start = index;
        if (end < index) { start = end; end = index; }
        for (int word = 0; word < liveWords; word++) {
            uint32_t both = setAt(start)[word] & (start == index ? setAt(end)[word] : ~0u);
            for (int one = start; both && one <= end; one++) setAt(one)[word] |= both;
        }
    }
    return 1;
}

static int staysWithEarlier(int index) { // nothing may be put in front of it
    const Op *op = &g.ops[index];
    if (op->isFirst) return 0;
    if (op->op == OpMultiplyLow) return 1;
    if (op->to == TO_TILE || op->to == TO_TILE_AS_SAID || op->isFixed) return index > 0;
    return isOfLookup(op) && !(op->op == OpConfigure && (!index || g.ops[index - 1].op != OpConfigure));
}

// Where there are too few registers: what was calculated long before it is wanted is moved down to there, if what it is
// made of is still kept anyway. So never more registers are needed.
static int canMove(const Op *op) { return op->to >= 0 && op->when == Always && !op->sets && !hasEffect(op) && op->op != OpMultiplyHigh && op->op != OpMultiplyLow && !IS_REAL(op->a) && !IS_REAL(op->b); }
static void moveDown(void) {
    for (int index = g.count - 2; index >= 0; index--) {
        Op op = g.ops[index];
        if (!canMove(&op)) continue;
        int end = index + 1;
        for (; end < g.count; end++) {
            const Op *next = &g.ops[end];
            if (next->op == OpLabel || next->op == OpBranch || next->a == op.to || next->b == op.to || next->to == op.to) break;
            if (next->to >= 0 && (next->to == op.a || next->to == op.b)) break;
            if ((op.a >= 0 && !HAS(setAt(end + 1), op.a)) || (op.b >= 0 && !HAS(setAt(end + 1), op.b))) break;
        }
        while (end > index + 1 && end < g.count && staysWithEarlier(end)) end--;
        if (end <= index + 1) continue;
        // The registers wanted in front of each of them move along, and it is wanted no longer in between.
        for (int one = index; one < end - 1; one++) {
            g.ops[one] = g.ops[one + 1];
            memcpy(setAt(one), setAt(one + 1), (size_t)liveWords * 4);
            TAKE(setAt(one), op.to);
        }
        g.ops[end - 1] = op;
        uint32_t *before = setAt(end - 1);
        memcpy(before, setAt(end), (size_t)liveWords * 4);
        TAKE(before, op.to);
        if (op.a >= 0) PUT(before, op.a);
        if (op.b >= 0) PUT(before, op.b);
    }
}

// And what uses up two and makes one of them is moved up, to where both are there.
static void moveUp(void) {
    for (int index = 1; index < g.count; index++) {
        Op op = g.ops[index];
        const uint32_t *after = setAt(index + 1);
        if (!canMove(&op) || op.a < 0 || op.b < 0 || op.a == op.b || (HAS(after, op.a) && op.to != op.a) || (HAS(after, op.b) && op.to != op.b)) continue;
        int start = index;
        for (; start > 0; start--) {
            const Op *earlier = &g.ops[start - 1];
            if (earlier->op == OpLabel || earlier->op == OpBranch || earlier->to == op.a || earlier->to == op.b || earlier->to == op.to) break;
            if (earlier->a == op.a || earlier->a == op.b || earlier->a == op.to || earlier->b == op.a || earlier->b == op.b || earlier->b == op.to) break;
        }
        while (start < index && staysWithEarlier(start)) start++;
        if (start == index) continue;
        for (int one = index; one > start; one--) {
            g.ops[one] = g.ops[one - 1];
            memcpy(setAt(one), setAt(one - 1), (size_t)liveWords * 4);
            TAKE(setAt(one), op.a);
            TAKE(setAt(one), op.b);
            PUT(setAt(one), op.to);
        }
        g.ops[start] = op;
    }
}

// Where that does not help either, registers whose number is long not wanted are put aside: into memory as soon as they are
// made, and back into fresh ones for each who wants them.

#define FITTING 58                      // of 64: the rest is for what comes back
static int lastPart, flagsBit;          // where that begins: nothing can be brought any more; and where a set has the flags

static int isPlaceFor(int index) { return index <= lastPart && !HAS(setAt(index), flagsBit) && !staysWithEarlier(index); }     // whether something may be put in front of it. The flags would be lost
static int isMade(const Op *op, int which) { return op->to == which; }
static int isWanted(const Op *op, int which) { return op->a == which || (op->b == which && op->op != OpBranch); }
static int isStep(const Op *op) { return op->op == OpLabel || op->op == OpBranch; }

// In front of which operation it can be brought back for the one at `index`; -1: nowhere.
static int bringPlace(int index, int which) {
    for (;; index--) {
        if (isPlaceFor(index)) return index;
        if (!index || isStep(&g.ops[index - 1]) || isMade(&g.ops[index - 1], which)) return -1;
    }
}
// The same for keeping what is made at `index`: whoever makes or wants it before that place shares its register.
static int keepPlace(int index) {
    for (index++; index <= g.count; index++) {
        if (index < g.count && isPlaceFor(index)) return index;
        if (index == g.count || isStep(&g.ops[index])) return -1;
    }
    return -1;
}
static int needsOld(int index, int which) { return g.ops[index].when != Always && HAS(setAt(index), which); }    // not all lanes make it

static int canPutAside(int which) {
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        if (!isMade(op, which) && !isWanted(op, which)) continue;
        if ((isWanted(op, which) || needsOld(index, which)) && bringPlace(index, which) < 0) return 0;
        if (!isMade(op, which)) continue;
        int end = keepPlace(index);
        if (end < 0) return 0;
        index = end - 1;
    }
    return 1;
}

typedef struct { int before, slot, which, isKept; } Move;    // in front of which operation; isKept: into memory
static int comparePlaces(const void *one, const void *other) { const Move *a = one, *b = other; return a->before != b->before ? a->before - b->before : b->isKept - a->isKept; }

// 1: some were put aside; 0: none has to be; -1: it cannot be done.
static int putAside(void) {
    int most = 0, count = 0, result = 0, prologue = 0, *pressure = calloc((size_t)g.count + 1, sizeof *pressure), *slotOf = malloc(((size_t)g.registers + 1) * sizeof *slotOf), *uses = calloc((size_t)g.registers + 1, sizeof *uses), *spans = calloc((size_t)g.registers + 1, sizeof *spans), registers = g.registers;
    Move *moves = malloc(((size_t)g.count * 3 + 1) * sizeof *moves);
    Op *old = NULL;
    flagsBit = registers;
    if (!pressure || !slotOf || !uses || !spans || !moves) { result = -1; goto end; }
    for (lastPart = g.count - 1; lastPart > 0 && !(g.ops[lastPart].isSwitch == 1 && g.ops[lastPart - 1].isSwitch == 1); lastPart--) {}
    while (lastPart > 0 && staysWithEarlier(lastPart)) lastPart--;
    for (int which = 0; which < registers; which++) slotOf[which] = -1;
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        if (op->isFixed && index == prologue) prologue = index + 1;
        for (int which = 0; which < registers; which++) if (HAS(setAt(index), which)) pressure[index]++;
        if (op->a >= 0) uses[op->a]++;
        if (op->b >= 0 && op->op != OpBranch) uses[op->b]++;
        if (op->to >= 0) uses[op->to]++;
    }
    for (int index = 0; index < g.count; index++) if (pressure[index] > FITTING) for (int which = 0; which < registers; which++) if (HAS(setAt(index), which)) spans[which]++;
    for (;;) {
        int worst = -1, best = -1;
        most = FITTING;
        for (int index = 0; index < g.count; index++) if (pressure[index] > most) { most = pressure[index]; worst = index; }
        if (worst < 0) break;
        while (best < 0) { // that is in the way for longest, for each time it is moved
            float value = 0;
            for (int which = 0; which < registers; which++) if (slotOf[which] == -1 && which != g.aside && HAS(setAt(worst), which) && uses[which] && (float)spans[which] / (float)uses[which] > value) { best = which; value = (float)spans[which] / (float)uses[which]; }
            if (best < 0 || g.asideCount == GPU_ASIDE_SLOTS) { result = -1; goto end; }
            if (!canPutAside(best)) { slotOf[best] = -2; best = -1; }
        }
        slotOf[best] = g.asideCount++;
        result = 1;
        for (int index = 0; index < g.count; index++) if (HAS(setAt(index), best)) pressure[index]--;
    }
    if (!result) goto end;
    // Which one goes and comes where; its operations get registers of their own.
    if (g.aside < 0) moves[count++] = (Move){ .before = prologue, .slot = -1, .isKept = 1 };
    for (int which = 0; which < registers; which++) if (slotOf[which] >= 0) for (int index = 0; index < g.count; index++) {
        Op *op = &g.ops[index];
        if (!isMade(op, which) && !isWanted(op, which)) continue;
        int own = fresh();
        if (isWanted(op, which) || needsOld(index, which)) moves[count++] = (Move){ bringPlace(index, which), slotOf[which], own, 0 };
        int end = isMade(op, which) ? keepPlace(index) : index + 1;
        if (isMade(op, which)) moves[count++] = (Move){ end, slotOf[which], own, 1 };
        for (; index < end; index++) {
            op = &g.ops[index];
            if (op->a == which) op->a = own;
            if (op->b == which && op->op != OpBranch) op->b = own;
            if (op->to == which) op->to = own;
        }
        index = end - 1;
    }
    qsort(moves, (size_t)count, sizeof *moves, comparePlaces);
    old = g.ops;
    int oldCount = g.count, done = 0;
    g.ops = NULL;
    g.count = g.room = 0;
    for (int index = 0; index < oldCount; index++) {
        for (; done < count && moves[done].before == index; done++) {
            const Move *move = &moves[done];
            if (move->slot < 0) {
                int thread = new1(OpThread, NONE), lane = new1(OpLane, NONE);
                g.aside = new2(OpAdd, new2(OpAdd, new2(OpLeft, new2(OpAnd, thread, constant(63)), constant(13)), new2(OpLeft, lane, SMALL(2))), loadNumber(GpuAside, 0));
                _Static_assert(GPU_ASIDE_SLOTS * 64 == 1 << 13, "for one of them");
                continue;
            }
            int offset = constant((uint32_t)move->slot * 64);
            if (!move->isKept) { loadWords(g.aside, offset, &move->which, 1); continue; }
            add(OpNothing, TO_NOTHING, NONE, NONE)->isSwitch = 1;
            g.ops[g.count - 1].isFirst = 1;
            add(OpMove, TO_MEMORY, move->which, NONE);
            add(OpAdd, TO_ADDRESS, g.aside, offset)->number = (GpuNumber){ GpuConstant, WORDS_AT_ONCE(1) };
            add(OpSettled, TO_NOTHING, NONE, NONE);
        }
        if (g.problem) break;
        *add(OpNothing, NONE, NONE, NONE) = old[index];
    }
end:
    free(pressure); free(slotOf); free(uses); free(spans); free(moves); free(old);
    return g.problem ? -1 : result;
}

// Gives every register a real one. How many were needed, or 0 if there are not enough.
static int giveRegisters(int available, int firstFree) {
    int *real = malloc((size_t)(g.registers + 1) * sizeof *real), owner[64], most = 0, prologue = 0;
    if (!real) return 0;
    for (int index = 0; index < g.registers; index++) real[index] = -1;
    for (int index = 0; index < 64; index++) owner[index] = NONE;
    for (int index = 0; index < g.count; index++) if (g.ops[index].isFixed) prologue = index + 1;
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        const uint32_t *before = setAt(index), *after = setAt(index + 1);
        int lowest = index < prologue ? firstFree : 0, wanted[3] = { op->a, op->op == OpBranch ? NONE : op->b, op->to };
        for (int one = 0; one < available; one++) if (owner[one] != NONE && !HAS(before, owner[one])) { real[owner[one]] = -1; owner[one] = NONE; }
        for (int which = 0; which < 3; which++) {
            int one = wanted[which];
            if (one < 0 || real[one] >= 0) continue;
            int place = -1;
            if (which == 2 && op->op == OpMove && op->when == Always && index >= prologue && wanted[0] >= 0 && real[wanted[0]] >= 0 && !HAS(after, wanted[0])) place = real[wanted[0]];        // then it need not move
            for (int free = lowest; free < available && place < 0; free++) if (owner[free] == NONE || (which == 2 && !HAS(after, owner[free]) && owner[free] != op->to && op->op != OpMultiplyHigh)) place = free;
            if (place < 0) { free(real); return 0; }
            if (owner[place] != NONE && owner[place] != one) { // its last use is right here: both operands are read before
                int last = owner[place];
                if (g.ops[index].a == last) g.ops[index].a = REAL(place);
                if (op->op != OpBranch && g.ops[index].b == last) g.ops[index].b = REAL(place);
                real[last] = -1;
            }
            owner[place] = one;
            real[one] = place;
            if (place + 1 > most) most = place + 1;
        }
        Op *changed = &g.ops[index];
        if (changed->a >= 0) changed->a = REAL(real[changed->a]);
        if (changed->b >= 0 && changed->op != OpBranch) changed->b = REAL(real[changed->b]);
        if (changed->to >= 0) changed->to = REAL(real[changed->to]);
    }
    free(real);
    int kept = 0;
    for (int index = 0; index < g.count; index++) { const Op *op = &g.ops[index]; if (op->op != OpMove || !IS_REAL(op->to) || op->to != op->a || op->sets || op->isFixed) g.ops[kept++] = *op; }
    g.count = kept;
    return most ? most : 1;
}

// MARK: - Two in one instruction

static int isLoad(const Op *op) { return op->op == OpLoad; }
static int takesNumber(const Op *op) { return op->op == OpLoad || op->to == TO_ADDRESS || op->op == OpConfigure || op->to == TO_TILE_AS_SAID || op->op == OpBranch; }
static int hasSmall(const Op *op) { return op->op != OpBranch && (IS_SMALL(op->a) || IS_SMALL(op->b)); }
static int stays(const Op *op) { return op->isFixed || op->op == OpBranch || op->op == OpLabel || op->op == OpVarying || op->op == OpWriteCorner || op->op == OpReadCorner || op->op == OpSetMask || op->op == OpMultiplyHigh || op->op == OpMultiplyLow || op->to == TO_TILE || op->to == TO_TILE_AS_SAID || isOfLookup(op); }

// Whether `later` may be done before or together with `earlier`, which stays in front of it otherwise.
static int isFreeOf(const Op *later, const Op *earlier, int isTogether) {
    if (IS_REAL(earlier->to) && (later->a == earlier->to || later->b == earlier->to || later->to == earlier->to)) return 0;
    if (IS_REAL(later->to) && !isTogether && (earlier->a == later->to || earlier->b == later->to)) return 0;
    if (IS_REAL(later->to) && earlier->when != Always && earlier->to == later->to) return 0;
    if (later->sets && earlier->isSwitch) return 0;     // the flags are not kept
    if (earlier->sets && (later->when != Always || later->sets)) return 0;
    if (later->sets && ((earlier->when != Always && !isTogether) || earlier->sets)) return 0;
    return 1;
}

// The same for the other half, if there is one.
static int otherHalf(int op) { return op == OpMove ? OpMoveToo : op == OpAdd ? OpAddToo : op == OpSubtract ? OpSubtractToo : NONE; }

static int canShare(Op *first, Op *second) {
    if (takesNumber(first) && takesNumber(second)) return 0;
    if (isLoad(first) && isLoad(second)) return 0;
    if (isLoad(first) || isLoad(second)) { // it takes the bits that would say what is done with the flags, and which number is small
        const Op *other = isLoad(first) ? second : first;
        return other->when == Always && !other->sets && !hasSmall(other);
    }
    if (hasSmall(first) && hasSmall(second)) return 0;
    if ((first->when != Always || first->sets) && (second->when != Always || second->sets)) {
        if (first->sets && second->sets) return 0;
        if (first->sets || second->sets) return 0;      // rare; and then the order matters
    }
    if (isOfMultiplier(first->op) != isOfMultiplier(second->op)) return 1;
    if (isOfMultiplier(first->op)) return 0;
    if (otherHalf(second->op) != NONE) { second->op = (uint8_t)otherHalf(second->op); return 1; }
    if (otherHalf(first->op) != NONE) { first->op = (uint8_t)otherHalf(first->op); return 1; }
    return 0;
}

// Two are in there already. One of the three has to be a load, and the others may not both want the same half; canShare changes which one that is.
static int canBeThird(Op *first, Op *second, Op *third) {
    if (isLoad(first) + isLoad(second) + isLoad(third) != 1) return 0;
    Op *load = isLoad(first) ? first : isLoad(second) ? second : third, *one = load == first ? second : first, *other = load == third ? second : third;
    if (one->when != Always || one->sets || hasSmall(one) || other->when != Always || other->sets || hasSmall(other) || takesNumber(one) || takesNumber(other)) return 0;
    return canShare(one, other);
}

#define LOOKS_AHEAD 16
static void share(void) {
    for (int index = 0; index < g.count; index++) {
        Op *first = &g.ops[index];
        if (first->isTaken) continue;
        for (int one = 0; one < 2 && index + one + 1 < g.count && g.ops[index + one + 1].joins; one++) { first->partners[one] = index + one + 1; g.ops[index + one + 1].isTaken = 1; }
        if (stays(first)) continue;
        int count = 0;
        for (int one = index + 1; one < g.count && one <= index + LOOKS_AHEAD && count < 2; one++) {
            Op *second = &g.ops[one];
            if (second->op == OpBranch || second->op == OpLabel) break;
            if (second->isTaken || stays(second) || second->joins) continue;
            Op *other = count ? &g.ops[first->partners[0]] : NULL;
            int isFree = isFreeOf(second, first, 1) && (!other || isFreeOf(second, other, 1));
            for (int between = index + 1; between < one && isFree; between++) if (!g.ops[between].isTaken) isFree = isFreeOf(second, &g.ops[between], 0);
            if (!isFree || !(other ? canBeThird(first, other, second) : canShare(first, second))) continue;
            first->partners[count++] = one;
            second->isTaken = 1;
        }
    }
}

// MARK: - Words

static uint32_t realPlace(int operand) { return IS_REAL(operand) ? (uint32_t)(-100 - operand) : IS_SMALL(operand) ? (uint32_t)(-200 - operand) : 0; }

#define WORD_NOTHING 0x38003186BB03F000ull
enum { SignalSwitch = 1, SignalResult = 4, SignalConfigure = 18, SignalSwitchAndConfigure = 19, SignalVarying = 8, SignalLoad = 12, SignalSmallA = 14, SignalSmallB = 15, SignalBranch = 16, SignalSmallC = 30, SignalSmallD = 31 };

static uint64_t putOperation(uint64_t word, const Op *op, uint32_t *signal) {
    int isMultiplier = isOfMultiplier(op->op), a = op->a, b = op->b, small = NONE;
    uint32_t code = operations[op->op].code, to = IS_PLACE(op->to) ? (uint32_t)(-300 - op->to) : realPlace(op->to), isPlace = IS_PLACE(op->to);
    if (operations[op->op].order) {
        int first = (int)realPlace(a) + (IS_SMALL(a) ? 256 : 0), second = (int)realPlace(b) + (IS_SMALL(b) ? 256 : 0);
        if (operations[op->op].order == Ascending ? first > second : first <= second) { int other = a; a = b; b = other; }
    }
    uint32_t left = realPlace(a), right = operations[op->op].b >= 0 ? (uint32_t)operations[op->op].b : realPlace(b);
    if (IS_SMALL(a)) small = 0;
    if (IS_SMALL(b)) small = 1;
    if (op->op == OpWriteCorner) { to = 0; isPlace = 0; }
    if (isMultiplier) {
        word = (word & ~(0xFFFull << 12 | 63ull << 58 | 0x3Full << 38 | 1ull << 45)) | (uint64_t)left << 18 | (uint64_t)right << 12 | (uint64_t)code << 58 | (uint64_t)to << 38 | (uint64_t)isPlace << 45;
        if (small != NONE) *signal = small ? SignalSmallD : SignalSmallC;
    } else {
        word = (word & ~(0xFFFull | 255ull << 24 | 0x3Full << 32 | 1ull << 44)) | (uint64_t)left << 6 | (uint64_t)right | (uint64_t)code << 24 | (uint64_t)to << 32 | (uint64_t)isPlace << 44;
        if (small != NONE) *signal = small ? SignalSmallB : SignalSmallA;
    }
    return word;
}

static uint32_t flagBits(const Op *adder, const Op *multiplier) {
    uint32_t whenAdd = adder && adder->when ? adder->when == WhenSet ? 0 : 2 : 9, whenMultiply = multiplier && multiplier->when ? multiplier->when == WhenSet ? 0 : 2 : 9;
    if (whenAdd != 9 && whenMultiply != 9) return 1u << 6 | whenMultiply << 4 | whenAdd;
    if (whenAdd != 9) return 1u << 5 | whenAdd << 2;
    if (whenMultiply != 9) return 3u << 4 | whenMultiply << 2;
    if (adder && adder->sets) return adder->sets;
    if (multiplier && multiplier->sets) return 1u << 4 | multiplier->sets;
    return 0;
}

static int writeWords(GpuCode *code) {
    int *wordOf = malloc((size_t)(g.count + 1) * sizeof *wordOf), *numberOf = malloc((size_t)(g.count + 1) * sizeof *numberOf), words = 0, numbers = 0;
    size_t most = (size_t)g.count * 4 + 8;
    code->words = malloc(most * sizeof *code->words);
    code->numbers = malloc((size_t)(g.count + 1) * sizeof *code->numbers);
    if (!wordOf || !numberOf || !code->words || !code->numbers) { free(wordOf); free(numberOf); return 0; }
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        wordOf[index] = words;
        numberOf[index] = numbers;
        if (op->isTaken || op->op == OpLabel) continue;
        if (op->op == OpBranch) {
            code->numbers[numbers++] = (GpuNumber){ GpuConstant, 0 };
            for (int one = 0; one < 4; one++) code->words[words++] = WORD_NOTHING;      // the three after it are done in any case
            continue;
        }
        const Op *both[3] = { op, op->partners[0] != NONE ? &g.ops[op->partners[0]] : NULL, op->partners[1] != NONE ? &g.ops[op->partners[1]] : NULL }, *adder = NULL, *multiplier = NULL, *load = NULL;
        uint64_t word = WORD_NOTHING;
        uint32_t signal = 0, bits = 0;
        for (int one = 0; one < 3 && both[one]; one++) {
            const Op *half = both[one];
            if (takesNumber(half)) code->numbers[numbers++] = half->number;
            if (half->op == OpLoad || half->op == OpVarying || half->op == OpResult) { load = half; signal = half->op == OpLoad ? SignalLoad : half->op == OpVarying ? SignalVarying : SignalResult; continue; }
            if (half->op == OpConfigure) { signal = half->isSwitch ? SignalSwitchAndConfigure : SignalConfigure; continue; }
            word = putOperation(word, half, &signal);
            if (half->isSwitch == 1) signal = SignalSwitch;
            if (isOfMultiplier(half->op)) multiplier = half; else adder = half;
        }
        bits = load ? realPlace(load->to) : flagBits(adder, multiplier);
        code->words[words++] = (word & ~(31ull << 53 | 127ull << 46)) | (uint64_t)signal << 53 | (uint64_t)bits << 46;
    }
    for (int index = 0; index < g.count; index++) {
        const Op *op = &g.ops[index];
        if (op->op != OpBranch) continue;
        int there = labelPlace(op->target);
        uint32_t distance = (uint32_t)((wordOf[there] - (wordOf[index] + 4)) * 8);
        // Of the lanes that have a pixel: none has its flag set (or, turned, all have), or any has.
        uint64_t which = op->b == JumpIfNone ? (op->when == WhenSet ? 7 : 4) : op->when == WhenSet ? 6 : 5;
        code->words[wordOf[index]] = (uint64_t)SignalBranch << 53 | which << 32 | (uint64_t)(distance >> 3 & 0x1FFFFF) << 35 | (uint64_t)(distance >> 24) << 24 | (uint64_t)(g.isPixels ? 2 : 1) << 21 | 1ull << 15 | 1ull << 14 | 1ull << 12;
        code->numbers[numberOf[index]].value = (uint32_t)((numberOf[there] - (numberOf[index] + 1)) * 4);
    }
    code->words[words++] = WORD_NOTHING | (uint64_t)SignalSwitch << 53;    // the end, after two more
    code->words[words++] = WORD_NOTHING;
    code->words[words++] = WORD_NOTHING;
    code->wordCount = words;
    code->numberCount = numbers;
    free(wordOf);
    free(numberOf);
    return 1;
}

// MARK: - All of it

static int begin(const Shader *shader, int isPixels, int putsAside) {
    memset(&g, 0, sizeof g);
    g.shader = shader;
    g.isPixels = isPixels;
    g.aside = NONE;
    g.putsAside = putsAside;
    g.isInParts = putsAside;
    g.registers = shader->registerCount;
    g.flagsOf = NONE;
    forgetInverses();
    g.spreadOf = malloc((size_t)(shader->registerCount + 1) * sizeof *g.spreadOf);
    if (!g.spreadOf) return 0;
    for (int index = 0; index < shader->registerCount; index++) g.spreadOf[index] = -1;
    for (int index = 0; index < shader->spreadCount; index++) g.spreadOf[shader->spread[index].to] = index;
    return 1;
}

static const char tooMany[] = "too many registers";
static void finish(GpuCode *code, int firstFree) {
    if (!g.problem) {
        int count = 0;
        Op *kept = NULL;
        if (!findLive() || !(kept = malloc((size_t)(g.count + 1) * sizeof *kept))) g.problem = "there is no memory for it";
        else {
            memcpy(kept, g.ops, (size_t)g.count * sizeof *kept);
            // Four at a time need no more than 32 registers each, two may have 64.
            for (int turn = 0; turn < 4 && !count; turn++) {
                if (turn < 2 && g.needsRoom) continue;
                memcpy(g.ops, kept, (size_t)g.count * sizeof *kept);
                if (turn && !findLive()) break;
                if (turn & 1) { moveDown(); moveUp(); if (!findLive()) break; }
                if (turn == 3 && g.putsAside) for (int round = 0; round < 8 && putAside() > 0; round++) if (!findLive()) break;
                count = giveRegisters(turn < 2 ? 32 : 64, firstFree);
                code->isFourWay = turn < 2;
            }
            code->registerCount = count;
            if (!count && g.count) g.problem = tooMany;
        }
        free(kept);
    }
    if (!g.problem) {
        share();
        if (!writeWords(code)) g.problem = "there is no memory for it";
    }
    code->problem = g.problem;
    code->isInParts = g.isInParts;
    code->usesAside = g.asideCount > 0;
    code->hasBarrier = g.hasBarrier;
    code->readsUniforms = g.usesUniforms;
    free(liveBefore);
    liveBefore = NULL;
    free(g.ops);
    free(g.spreadOf);
    g.ops = NULL;
    g.spreadOf = NULL;
}

// Between the corners a number is `share` * w + rf0, which comes an instruction later than the share.
static void readLinks(const int *links, const uint8_t *isFlat, int count) {
    // The hardware gives how it changes, and an instruction later what it is at the corner, in rf0. So three are at it at the same time:
    // for one the last part is done, for the next one the second, and the one after that is fetched.
    int parts[2] = { NONE, NONE }, products[2] = { NONE, NONE };
    for (int turn = 0; turn < count + 2 && count; turn++) {
        int isFirst = 1;
        #define JOINED(op) do { Op *made = (op); made->isFixed = 1; made->joins = !isFirst; isFirst = 0; } while (0)
        if (turn >= 2) JOINED(isFlat[turn - 2] ? add(OpMove, links[turn - 2], REAL(0), NONE) : add(OpAddFloat, links[turn - 2], products[turn & 1], REAL(0)));
        if (turn >= 1 && turn <= count && !isFlat[turn - 1]) { products[(turn - 1) & 1] = fresh(); JOINED(add(OpMultiply, products[(turn - 1) & 1], parts[(turn - 1) & 1], REAL(3))); }
        if (turn < count) { parts[turn & 1] = fresh(); JOINED(add(OpVarying, parts[turn & 1], NONE, NONE)); }
        if (isFirst) JOINED(add(OpNothing, TO_NOTHING, NONE, NONE));        // it takes its time all the same
        #undef JOINED
    }
}

static GpuCode pixelsWith(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const enum GpuTarget *targets, int targetCount, int fades, int putsAside) {
    GpuCode code = { 0 };
    if (!begin(shader, 1, putsAside)) { code.problem = "there is no memory for it"; return code; }
    // At the start rf1 to rf3 have what the pixel is: w at its middle, its depth, and w.
    if (shader->pointPlace[0] >= 0 || shader->pointPlace[1] >= 0) {
        code.readsPoint = 1;
        for (int axis = 0; axis < 2; axis++) { int place = shader->pointPlace[axis] >= 0 ? shader->pointPlace[axis] : fresh(); uint8_t isFlatPlace = 0; readLinks(&place, &isFlatPlace, 1); }
    }
    readLinks(links, isFlat, linkCount);
    int w = fresh();
    if (shader->fragPlace[2] >= 0) add(OpMove, shader->fragPlace[2], REAL(2), NONE)->isFixed = 1;
    if (shader->fragPlace[3] >= 0) add(OpMove, w, REAL(3), NONE)->isFixed = 1;
    if (shader->fragPlace[0] >= 0) add(OpPlaceX, shader->fragPlace[0], NONE, NONE);
    if (shader->fragPlace[1] >= 0) add(OpPlaceY, shader->fragPlace[1], NONE, NONE);
    if (shader->fragPlace[3] >= 0) add(OpInverse, shader->fragPlace[3], w, NONE);
    if (shader->isFront >= 0) do2(OpAdd, shader->isFront, new1(OpIsBack, NONE), SMALL(31));
    int isSeen = 0;                 // it has to write something
    for (int which = 0; which < targetCount; which++) isSeen |= targets[which] != GpuNoTarget;
    if (isSeen || shader->discarded >= 0 || shader->depth >= 0 || fades) translateSteps();
    #define RESULT(which) ((which) >= 0 ? from(which) : SMALL(0))
    if (!g.problem) {
        // All that is wanted is made ready first: nothing may come between what is written to the tile.
        int results[GPU_COLORS * 4], deep = shader->depth >= 0 ? RESULT(shader->depth) : NONE;
        for (int index = 0; index < targetCount * 4; index++) results[index] = targets[index / 4] == GpuNoTarget ? NONE : RESULT(index < shader->outputWords ? shader->outputRegisters[index] : -1);
        // How much of it can be seen says how many of its samples are drawn.
        int alpha = fades && shader->outputWords > 3 ? shader->outputRegisters[3] : -1, samples = alpha >= 0 ? new2(OpAnd, new1(OpIsThere, NONE), new1(OpToSamples, from(alpha))) : NONE;
        g.isInParts = 1;            // at its last part a pixel waits for those before it at the same place
        beginLastPart();
        g.flagsOf = NONE;
        if (samples != NONE) add(OpSetMask, TO_NOTHING, samples, NONE);
        if (shader->discarded >= 0) {
            needFlags(from(shader->discarded));
            add(OpSetMask, TO_NOTHING, SMALL(0), NONE)->when = (uint8_t)whenTrue();
        }
        code.writesDepth = shader->discarded >= 0 || shader->depth >= 0 || samples != NONE || !isSeen;
        if (code.writesDepth) add(OpMove, TO_TILE_AS_SAID, deep == NONE ? REAL(0) : deep, NONE)->number = (GpuNumber){ GpuConstant, deep == NONE ? 0xFFFFFF84u : 0xFFFFFF8Cu };     // the pixel's own depth, or this
        for (int which = 0; which < targetCount; which++) {
            const int *color = &results[which * 4];
            uint32_t kind = 0xFFFFFF04u | (uint32_t)(7 - which) << 3;
            if (targets[which] == GpuFloatTarget || targets[which] == GpuWholeTarget) for (int channel = 0; channel < 4; channel++) {
                add(OpMove, channel ? TO_TILE : TO_TILE_AS_SAID, color[channel], NONE)->number = (GpuNumber){ GpuConstant, kind | (targets[which] == GpuWholeTarget ? 1u << 6 : 0) | 3 };
            }
            if (targets[which] == GpuHalfTarget) for (int half = 0; half < 2; half++) {
                do2(OpPackHalves, half ? TO_TILE : TO_TILE_AS_SAID, color[half * 2], color[half * 2 + 1]);
                g.ops[g.count - 1].number = (GpuNumber){ GpuConstant, kind | 3 << 6 | 3 };
            }
        }
    }
    finish(&code, 4);
    return code;
}

static GpuCode cornersWith(const Shader *shader, const int *inputs, const uint8_t *becomesWhole, int inputCount, const int *links, int linkCount, int hasPointSize, int isSorting, const int32_t *captured, int capturedCount, int putsAside) {
    GpuCode code = { 0 };
    if (!begin(shader, 0, putsAside)) { code.problem = "there is no memory for it"; return code; }
    int at = 0;
    if (shader->instance >= 0) { do1(OpReadCorner, shader->instance, constant((uint32_t)at++)); code.readsInstance = 1; }
    if (shader->number >= 0) { do1(OpReadCorner, shader->number, constant((uint32_t)at++)); code.readsNumber = 1; }
    for (int index = 0; index < inputCount; index++, at++) if (inputs[index] >= 0) {
        int isMade = becomesWhole && becomesWhole[index], read = isMade ? fresh() : inputs[index];
        do1(OpReadCorner, read, constant((uint32_t)at));
        if (isMade) do1(OpToWhole, inputs[index], read);
    }
    code.inputWords = at;
    translateSteps();
    if (!g.problem) {
        int out = 0, corner[4], seen[2];
        for (int axis = 0; axis < 4; axis++) corner[axis] = shader->place[axis] >= 0 ? from(shader->place[axis]) : axis == 3 ? SMALL(40) : SMALL(0);
        int inverse = new1(OpInverse, corner[3]);
        for (int axis = 0; axis < 2; axis++) seen[axis] = new1(OpToNearest, multiply(multiply(corner[axis], loadNumber(axis ? GpuScaleY : GpuScaleX, 0)), inverse));
        beginLastPart();
        #define WRITE(value) do { int written = (value); do2(OpWriteCorner, NONE, constant((uint32_t)out++), written); } while (0)
        if (isSorting) for (int axis = 0; axis < 4; axis++) WRITE(corner[axis]);
        WRITE(seen[0]);
        WRITE(seen[1]);
        if (!isSorting) {
            WRITE(plus(multiply(multiply(corner[2], loadNumber(GpuScaleZ, 0)), inverse), loadNumber(GpuOffsetZ, 0)));
            WRITE(inverse);
        }
        if (hasPointSize) WRITE(shader->pointSize >= 0 ? from(shader->pointSize) : SMALL(40));
        if (!isSorting) {
            for (int index = 0; index < linkCount; index++) WRITE(links[index] >= 0 ? from(links[index]) : SMALL(0));
        }
        for (int index = 0; index < capturedCount; index++) WRITE(captured[index] >= 0 ? from(captured[index]) : SMALL(0));
        code.outputWords = out;
    }
    finish(&code, 0);
    return code;
}

GpuCode translatePixels(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const enum GpuTarget *targets, int targetCount, int fades) {
    GpuCode code = pixelsWith(shader, links, isFlat, linkCount, targets, targetCount, fades, 0);
    return code.problem == tooMany ? pixelsWith(shader, links, isFlat, linkCount, targets, targetCount, fades, 1) : code;
}
GpuCode translateCorners(const Shader *shader, const int *inputs, const uint8_t *becomesWhole, int inputCount, const int *links, int linkCount, int hasPointSize, int isSorting, const int32_t *captured, int capturedCount) {
    GpuCode code = cornersWith(shader, inputs, becomesWhole, inputCount, links, linkCount, hasPointSize, isSorting, captured, capturedCount, 0);
    return code.problem == tooMany ? cornersWith(shader, inputs, becomesWhole, inputCount, links, linkCount, hasPointSize, isSorting, captured, capturedCount, 1) : code;
}

int gpuGroupBits(const Shader *shader) { int bits = 6; while (1 << bits < shader->groupSize[0] * shader->groupSize[1] * shader->groupSize[2]) bits++; return bits; }

static GpuCode kernelWith(const Shader *shader, int putsAside) {
    GpuCode code = { 0 };
    if (shader->groupSize[0] * shader->groupSize[1] * shader->groupSize[2] > GPU_GROUP) { code.problem = "its groups are too large"; return code; }
    if (!begin(shader, 0, putsAside)) { code.problem = "there is no memory for it"; return code; }
    g.isKernel = 1;
    for (int which = 0; which < 2; which++) { g.group[which] = fresh(); add(OpMove, g.group[which], REAL(3 - which), NONE)->isFixed = 1; }
    // Which lane of its group it is, and which group.
    int lane = new2(OpRight, g.group[1], constant((uint32_t)(32 - gpuGroupBits(shader)))), rest = lane;
    for (int axis = 0; axis < 3; axis++) {
        int size = shader->groupSize[axis], next = axis == 2 || size == 1 ? NONE : new1(OpToWhole, multiply(plus(new1(OpFromWhole, rest), SMALL(39)), number(1 / (float)size)));      // it is at most 255
        if (shader->inGroup[axis] >= 0) {
            if (size == 1) do1(OpMove, shader->inGroup[axis], SMALL(0));
            else if (next == NONE) do1(OpMove, shader->inGroup[axis], rest);
            else {
                int product = fresh(), by = constant((uint32_t)size);
                if (IS_SMALL(by)) by = new1(OpMove, by);
                add(OpMultiplyHigh, TO_NOTHING, next, by);
                add(OpMultiplyLow, product, next, by);
                do2(OpSubtract, shader->inGroup[axis], rest, product);
            }
        }
        if (next != NONE) rest = next;
    }
    if (shader->group[0] >= 0) do2(OpAnd, shader->group[0], g.group[0], constant(0xFFFF));
    if (shader->group[1] >= 0) do2(OpRight, shader->group[1], g.group[0], SMALL(16));
    if (shader->group[2] >= 0) do2(OpAnd, shader->group[2], g.group[1], constant(0xFFFF));
    for (int axis = 0; axis < 3; axis++) if (shader->groupCounts[axis] >= 0) do1(OpMove, shader->groupCounts[axis], loadNumber(GpuGroups, (uint32_t)axis));
    if (shader->isThere >= 0) { compare(OpAnd, SetsIfZero, new1(OpIsThere, NONE), constant(0xFFFF)); makeTruth(shader->isThere, 1); }
    if (shader->sharedWords) clearShared(lane, shader->groupSize[0] * shader->groupSize[1] * shader->groupSize[2], shader->stepCount + 2);
    translateSteps();
    if (!g.problem) beginLastPart();
    finish(&code, 4);
    return code;
}
GpuCode translateKernel(const Shader *shader) { GpuCode code = kernelWith(shader, 0); return code.problem == tooMany ? kernelWith(shader, 1) : code; }

void freeGpuCode(GpuCode *code) {
    free(code->words);
    free(code->numbers);
    *code = (GpuCode){ 0 };
}
