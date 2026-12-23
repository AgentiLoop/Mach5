// A function's tree to Arm64 machine code, in one walk over it.
//
// What is being worked out is in x9 ... x15 or v16 ... v22, one for each level of an expression
// that waits for another part. The variables used most are in registers a called function keeps.
// x0 ... x8, x16, x17 and v29 ... v31 are for the moment only. x29 is the frame: the saved
// registers at its start, then the variables, then places for what does not fit elsewhere.
#include "Compiler.h"
#include <stdlib.h>
#include <string.h>

int avoidsFloatingPoint;

enum { Zero = 31, Stack = 31, Frame = 29, Link = 30, ScratchAddress = 16, ScratchValue = 17, FirstLevel = 9, FirstFloatingLevel = 16, LevelCount = 7,
       FirstKept = 19, KeptCount = 10, FirstFloatingKept = 8, FloatingKeptCount = 8, FloatingScratch = 31 };

typedef enum { Equal = 0, NotEqual = 1, HigherOrSame = 2, Lower = 3, Negative = 4, Positive = 5, Higher = 8, LowerOrSame = 9, GreaterOrEqual = 10, LessThan = 11, GreaterThan = 12, LessOrEqual = 13 } Condition;

static Function *function;
static Section *code;
static uint32_t frameSize, slotPlace, firstSlot;    // slotPlace: the first byte of the frame that is not used
static uint32_t savedCount, savedFloatingCount;
static enum { Empty, HoldsNumber, HoldsReal } levels[LevelCount];   // which wait
static Local *resultPlace;              // where the caller wants a large result: its address
static Local *stackArguments, *savedRegisters;
static uint32_t returnLabel, breakLabel, continueLabel;

// MARK: - Instructions

static uint32_t here(void) { return code->size; }
static void emit(uint32_t instruction) {
    uint8_t *bytes = extendSection(code, 4);
    for (int index = 0; index < 4; index++) bytes[index] = (uint8_t)(instruction >> 8 * index);
}
static void change(uint32_t offset, uint32_t bits) { for (int index = 0; index < 4; index++) code->bytes[offset + (uint32_t)index] |= (uint8_t)(bits >> 8 * index); }

static uint32_t wide(const Type *type) { return sizeOf(type) == 8 ? 1u << 31 : 0; }
static uint32_t twofold(const Type *type) { return type->kind == TypeDouble ? 1u << 22 : 0; }

static void move(int to, int from) { if (to != from) emit(0xAA0003E0u | (uint32_t)from << 16 | (uint32_t)to); }
static void moveReal(int to, int from, const Type *type) { if (to != from) emit(0x1E204000u | twofold(type) | (uint32_t)from << 5 | (uint32_t)to); }

static void loadNumber(int to, uint64_t number, int isWide) {
    if (!isWide) number = (uint32_t)number;
    uint32_t sign = isWide ? 1u << 31 : 0, halves = isWide ? 4 : 2, zeros = 0, ones = 0;
    for (uint32_t half = 0; half < halves; half++) {
        uint32_t part = number >> 16 * half & 0xFFFF;
        zeros += part == 0;
        ones += part == 0xFFFF;
    }
    int isInverted = ones > zeros, isFirst = 1;
    uint32_t usual = isInverted ? 0xFFFF : 0;
    for (uint32_t half = 0; half < halves; half++) {
        uint32_t part = number >> 16 * half & 0xFFFF;
        if (part == usual && !(isFirst && half == halves - 1)) continue;
        uint32_t instruction = isFirst ? (isInverted ? 0x12800000u : 0x52800000u) : 0x72800000u;
        emit(instruction | sign | half << 21 | (isFirst && isInverted ? part ^ 0xFFFF : part) << 5 | (uint32_t)to);
        isFirst = 0;
    }
}

// to = from + number. The scratch register is used if the number is large.
static void addNumber(int to, int from, int64_t number, int isWide) {
    uint32_t sign = isWide ? 1u << 31 : 0, isBelow = number < 0;
    uint64_t size = isBelow ? 0 - (uint64_t)number : (uint64_t)number;
    uint32_t instruction = 0x11000000u | sign | isBelow << 30, registers = (uint32_t)from << 5 | (uint32_t)to;
    if (size < 4096) { if (size || to != from) emit(instruction | (uint32_t)size << 10 | registers); return; }
    if (size < 1u << 24) {
        emit(instruction | 1u << 22 | (uint32_t)(size >> 12) << 10 | registers);
        if (size & 4095) emit(instruction | (uint32_t)(size & 4095) << 10 | (uint32_t)to << 5 | (uint32_t)to);
        return;
    }
    loadNumber(ScratchAddress, size, 1);
    emit(0x0B206000u | sign | isBelow << 30 | (uint32_t)ScratchAddress << 16 | registers);     // extended: from may be the stack
}

static uint32_t countOnes(uint64_t number) {
    uint32_t count = 0;
    for (; number; number &= number - 1) count++;
    return count;
}

// The form in which and, or, exclusive or take a number: a run of ones, turned and repeated.
static int isPattern(uint64_t number, int isWide, uint32_t *form) {
    if (!isWide) number = (uint32_t)number | number << 32;
    if (number == 0 || ~number == 0) return 0;
    uint32_t size = 64;
    while (size > 2 && (number & ((1ull << size / 2) - 1)) == (number >> size / 2 & ((1ull << size / 2) - 1))) size /= 2;
    uint64_t mask = size == 64 ? ~0ull : (1ull << size) - 1, element = number & mask;
    uint32_t ones = countOnes(element);
    for (uint32_t turn = 0; turn < size; turn++) {
        uint64_t turned = turn ? ((element << turn) | (element >> (size - turn))) & mask : element;
        if (turned != (1ull << ones) - 1) continue;
        *form = (size == 64 ? 1u << 22 : 0) | turn << 16 | (((~(size * 2 - 1)) & 0x3F) | (ones - 1)) << 10;
        return 1;
    }
    return 0;
}

uint32_t lowestOne(uint64_t number) {
    uint32_t place = 0;
    while (!(number >> place & 1)) place++;
    return place;
}

// MARK: - Labels: numbers for places, and the jumps that wait for them

typedef struct { uint32_t offset, label; } Jump;
static uint32_t *labelPlaces, labelCount, labelCapacity;
static Jump *jumps;
static uint32_t jumpCount, jumpCapacity;
#define NOWHERE 0xFFFFFFFFu

static uint32_t newLabel(void) {
    labelPlaces = withRoom(labelPlaces, labelCount, &labelCapacity, sizeof *labelPlaces);
    labelPlaces[labelCount] = NOWHERE;
    return labelCount++;
}
static void placeLabel(uint32_t label) { labelPlaces[label] = here(); }
static void jumpWith(uint32_t instruction, uint32_t label) {
    jumps = withRoom(jumps, jumpCount, &jumpCapacity, sizeof *jumps);
    jumps[jumpCount++] = (Jump){ here(), label };
    emit(instruction);
}
static void jump(uint32_t label) { jumpWith(0x14000000u, label); }
static void jumpIf(Condition condition, uint32_t label) { jumpWith(0x54000000u | condition, label); }
static void jumpIfZero(int from, int isWide, int isOpposite, uint32_t label) { jumpWith(0x34000000u | (isWide ? 1u << 31 : 0) | (isOpposite ? 1u << 24 : 0) | (uint32_t)from, label); }

static void finishJumps(void) {
    for (uint32_t index = 0; index < jumpCount; index++) {
        uint32_t distance = (labelPlaces[jumps[index].label] - jumps[index].offset) / 4;       // wraps, as it should
        int isLong = (code->bytes[jumps[index].offset + 3] & 0xFC) == 0x14;
        change(jumps[index].offset, isLong ? distance & 0x3FFFFFF : (distance & 0x7FFFF) << 5);
    }
}

// MARK: - The frame

static uint32_t takeSlot(uint32_t size, uint32_t alignment) {
    if (alignment < 8) alignment = 8;
    uint32_t place = (slotPlace + alignment - 1) / alignment * alignment;
    slotPlace = place + size;
    if (slotPlace > frameSize) frameSize = slotPlace;
    return place;
}

// Where something is in memory.
typedef struct { int base; int64_t offset; int index; uint32_t extension; } Place;     // index: a register, or -1

static Place framePlace(int64_t offset) { return (Place){ Frame, offset, -1, 0 }; }
static Place placeAt(int base) { return (Place){ base, 0, -1, 0 }; }

static void addressOfPlace(int to, Place place) { addNumber(to, place.base, place.offset, 1); }

// One load or store of 1, 2, 4 or 8 bytes. `operation`: 0 store, 1 load, 2 load with sign to 64
// bits, 3 load with sign to 32.
static void access(int with, Place place, uint32_t size, uint32_t operation, int isReal) {
    uint32_t power = size == 8 ? 3 : size == 4 ? 2 : size == 2 ? 1 : 0;
    uint32_t common = power << 30 | operation << 22 | (isReal ? 1u << 26 : 0) | (uint32_t)with;
    if (place.index >= 0) { emit(0x38200800u | common | (uint32_t)place.index << 16 | place.extension << 13 | (power ? 1u << 12 : 0) | (uint32_t)place.base << 5); return; }
    if (place.offset >= 0 && place.offset % size == 0 && place.offset / size < 4096) { emit(0x39000000u | common | (uint32_t)(place.offset / size) << 10 | (uint32_t)place.base << 5); return; }
    if (place.offset >= -256 && place.offset < 256) { emit(0x38000000u | common | ((uint32_t)place.offset & 0x1FF) << 12 | (uint32_t)place.base << 5); return; }
    addNumber(ScratchAddress, place.base, place.offset, 1);
    emit(0x39000000u | common | (uint32_t)ScratchAddress << 5);
}

static void load(int to, Place place, const Type *type) {
    uint32_t size = sizeOf(type);
    access(to, place, size, isFloating(type) || isUnsigned(type) || size >= 4 ? 1 : 3, isFloating(type));
}
static void store(int from, Place place, const Type *type) { access(from, place, sizeOf(type), 0, isFloating(type)); }

static void pair(int first, int second, int base, int32_t offset, int isLoad, int isReal) {
    emit((isReal ? 0x6D000000u : 0xA9000000u) | (isLoad ? 1u << 22 : 0) | ((uint32_t)(offset / 8) & 0x7F) << 15 | (uint32_t)second << 10 | (uint32_t)base << 5 | (uint32_t)first);
}

// Copies memory, or fills it with zeros if `from` is Zero. Uses x0 ... x4.
static void copyMemory(Place to, int from, uint32_t size) {
    enum { From = 0, To = 1, Rounds = 2, First = 3, Second = 4 };
    int isFilling = from == Zero, first = isFilling ? Zero : First, second = isFilling ? Zero : Second;
    uint32_t done = 0;
    if (size == 0) return;
    addressOfPlace(To, to);
    if (size > 256) {
        if (!isFilling) { move(From, from); from = From; }
        loadNumber(Rounds, size / 16, 1);
        uint32_t start = here();
        if (!isFilling) emit(0xA8C00000u | 2u << 15 | (uint32_t)Second << 10 | (uint32_t)From << 5 | First);
        emit(0xA8800000u | 2u << 15 | (uint32_t)second << 10 | (uint32_t)To << 5 | (uint32_t)first);
        emit(0xF1000400u | (uint32_t)Rounds << 5 | Rounds);
        emit(0x54000000u | ((start - here()) / 4 & 0x7FFFF) << 5 | NotEqual);
        size %= 16;
    }
    for (; size - done >= 16; done += 16) {
        if (!isFilling) pair(First, Second, from, (int32_t)done, 1, 0);
        pair(first, second, To, (int32_t)done, 0, 0);
    }
    for (uint32_t part = 8; part; part /= 2) {
        for (; size - done >= part; done += part) {
            if (!isFilling) access(First, (Place){ from, done, -1, 0 }, part, 1, 0);
            access(first, (Place){ To, done, -1, 0 }, part, 0, 0);
        }
    }
}

static void loadSymbol(int to, Symbol *symbol, int64_t distance) {
    addRelocation(code, here(), RelocationPage, symbol, distance);
    emit(0x90000000u | (uint32_t)to);
    addRelocation(code, here(), RelocationPageOffset, symbol, distance);
    emit(0x91000000u | (uint32_t)to << 5 | (uint32_t)to);
}

// MARK: - Values that wait while another is worked out

static int isReal(const Type *type) { return isFloating(type); }
static int levelRegister(uint32_t level, const Type *type) { return (isReal(type) ? FirstFloatingLevel : FirstLevel) + (int)level; }

typedef struct { int with; uint32_t level; int64_t slot; int isReal, isAway; } Held;

// `with` has a value and must not change; `next` is the level the next one can have.
static Held hold(int with, uint32_t level, int isRealNumber, uint32_t *next) {
    Held held = { with, level, 0, isRealNumber, 0 };
    *next = level;
    if (with != (isRealNumber ? FirstFloatingLevel : FirstLevel) + (int)level) return held;     // a variable, or zero
    if (level + 1 < LevelCount) { levels[level] = isRealNumber ? HoldsReal : HoldsNumber; *next = level + 1; return held; }
    held.isAway = 1;
    held.slot = takeSlot(8, 8);
    access(with, framePlace(held.slot), 8, 0, isRealNumber);
    return held;
}

// The held value's register again. If it was put away and `other`, of the same level, is in the
// way, that goes to a scratch register.
static int release(Held *held, int *other, const Type *otherType) {
    if (!held->isAway) { if (held->with == (held->isReal ? FirstFloatingLevel : FirstLevel) + (int)held->level) levels[held->level] = Empty; return held->with; }
    if (*other == levelRegister(held->level, otherType) && isReal(otherType) == held->isReal) {
        if (held->isReal) { moveReal(FloatingScratch, *other, otherType); *other = FloatingScratch; } else { move(ScratchValue, *other); *other = ScratchValue; }
    }
    access(held->with, framePlace(held->slot), 8, 1, held->isReal);
    return held->with;
}

// MARK: - Expressions

static int value(const Node *node, uint32_t level, int wanted);
static void effect(const Node *node, uint32_t level);
static void jumpOn(const Node *node, uint32_t label, int isWanted, uint32_t level);

static int inLevel(const Node *node, uint32_t level) {
    int with = value(node, level, -1), to = levelRegister(level, node->type);
    if (isReal(node->type)) moveReal(to, with, node->type); else move(to, with);
    return to;
}

// Makes a number fit for its type again, after arithmetic or in a register from elsewhere.
static void narrow(int to, int from, const Type *type) {
    switch (type->kind) {
    case TypeChar: case TypeUnsignedChar: emit(0x53001C00u | (uint32_t)from << 5 | (uint32_t)to); break;
    case TypeSignedChar: emit(0x13001C00u | (uint32_t)from << 5 | (uint32_t)to); break;
    case TypeShort: emit(0x13003C00u | (uint32_t)from << 5 | (uint32_t)to); break;
    case TypeUnsignedShort: emit(0x53003C00u | (uint32_t)from << 5 | (uint32_t)to); break;
    default: move(to, from);
    }
}

static void convertValue(int to, int from, const Type *source, const Type *type) {
    uint32_t registers = (uint32_t)from << 5 | (uint32_t)to;
    if (type->kind == TypeBool) {
        if (isReal(source)) emit(0x1E202008u | twofold(source) | (uint32_t)from << 5);
        else emit(0x7100001Fu | wide(source) | (uint32_t)from << 5);
        emit(0x1A9F07E0u | (NotEqual ^ 1) << 12 | (uint32_t)to);
    } else if (isReal(source) && isReal(type)) {
        if (source->kind == type->kind) moveReal(to, from, type);
        else emit((source->kind == TypeFloat ? 0x1E22C000u : 0x1E624000u) | registers);
    } else if (isReal(source)) {
        emit((isUnsigned(type) ? 0x1E390000u : 0x1E380000u) | wide(type) | twofold(source) | registers);
        if (sizeOf(type) < 4) narrow(to, to, type);
    } else if (isReal(type)) {
        emit((isUnsigned(source) ? 0x1E230000u : 0x1E220000u) | wide(source) | twofold(type) | registers);
    } else if (sizeOf(type) == 8 && sizeOf(source) < 8) {
        if (isUnsigned(source)) emit(0x2A0003E0u | (uint32_t)from << 16 | (uint32_t)to);
        else emit(0x93407C00u | registers);
    } else if (sizeOf(type) < 4 && !(sizeOf(source) < sizeOf(type) && isUnsigned(source)) && source->kind != type->kind) {
        narrow(to, from, type);
    } else {
        move(to, from);
    }
}

static void operate(NodeKind kind, const Type *type, int to, int left, int right) {
    uint32_t registers = (uint32_t)right << 16 | (uint32_t)left << 5 | (uint32_t)to, sign = wide(type);
    if (isReal(type)) {
        uint32_t operation = kind == NodeAdd ? 0x1E202800u : kind == NodeSubtract ? 0x1E203800u : kind == NodeMultiply ? 0x1E200800u : 0x1E201800u;
        emit(operation | twofold(type) | registers);
        return;
    }
    switch (kind) {
    case NodeAdd: emit(0x0B000000u | sign | registers); break;
    case NodeSubtract: emit(0x4B000000u | sign | registers); break;
    case NodeMultiply: emit(0x1B007C00u | sign | registers); break;
    case NodeDivide: emit((isUnsigned(type) ? 0x1AC00800u : 0x1AC00C00u) | sign | registers); break;
    case NodeRemainder: {
        enum { Quotient = 7 };
        emit((isUnsigned(type) ? 0x1AC00800u : 0x1AC00C00u) | sign | (uint32_t)right << 16 | (uint32_t)left << 5 | Quotient);
        emit(0x1B008000u | sign | (uint32_t)right << 16 | (uint32_t)left << 10 | (uint32_t)Quotient << 5 | (uint32_t)to);
        break;
    }
    case NodeAnd: emit(0x0A000000u | sign | registers); break;
    case NodeOr: emit(0x2A000000u | sign | registers); break;
    case NodeExclusiveOr: emit(0x4A000000u | sign | registers); break;
    case NodeShiftLeft: emit(0x1AC02000u | sign | registers); break;
    default: emit((isUnsigned(type) ? 0x1AC02400u : 0x1AC02800u) | sign | registers);
    }
}

// The same with a number that fits into the instruction. 0: it does not.
static int operateWith(NodeKind kind, const Type *type, int to, int left, int64_t number) {
    uint32_t registers = (uint32_t)left << 5 | (uint32_t)to, sign = wide(type), width = sizeOf(type) * 8, form;
    uint32_t field = sign | (sign ? 1u << 22 : 0);
    if (isReal(type)) return 0;
    switch (kind) {
    case NodeAdd: case NodeSubtract:
        if (number <= -4096 || number >= 4096) return 0;
        addNumber(to, left, kind == NodeAdd ? number : -number, sign != 0);
        return 1;
    case NodeAnd: case NodeOr: case NodeExclusiveOr:
        if (!isPattern((uint64_t)number, sign != 0, &form)) return 0;
        emit(0x12000000u | sign | (kind == NodeAnd ? 0 : kind == NodeOr ? 1u << 29 : 2u << 29) | form | registers);
        return 1;
    case NodeShiftLeft: {
        uint32_t count = (uint32_t)number & (width - 1);
        emit(0x53000000u | field | ((width - count) & (width - 1)) << 16 | (width - 1 - count) << 10 | registers);
        return 1;
    }
    case NodeShiftRight:
        emit((isUnsigned(type) ? 0x53000000u : 0x13000000u) | field | ((uint32_t)number & (width - 1)) << 16 | (width - 1) << 10 | registers);
        return 1;
    case NodeMultiply:
        if (number <= 0 || (number & (number - 1))) return 0;
        return operateWith(NodeShiftLeft, type, to, left, lowestOne((uint64_t)number));
    case NodeDivide:
        if (!isUnsigned(type) || number <= 0 || (number & (number - 1))) return 0;
        return operateWith(NodeShiftRight, type, to, left, lowestOne((uint64_t)number));
    case NodeRemainder:
        if (!isUnsigned(type) || number <= 1 || (number & (number - 1))) return 0;
        return operateWith(NodeAnd, type, to, left, number - 1);
    default: return 0;
    }
}

// Works out both sides; the right one may end in a scratch register.
static void bothSides(const Node *left, const Node *right, uint32_t level, int *first, int *second) {
    uint32_t next;
    *first = value(left, level, -1);
    Held held = hold(*first, level, isReal(left->type), &next);
    *second = value(right, next, -1);
    *first = release(&held, second, right->type);
}

// Compares, and says which condition of the processor then means yes.
static Condition compare(const Node *node, uint32_t level) {
    static const Condition signedOnes[] = { Equal, NotEqual, LessThan, LessOrEqual, GreaterThan, GreaterOrEqual };
    static const Condition naturalOnes[] = { Equal, NotEqual, Lower, LowerOrSame, Higher, HigherOrSame };
    static const Condition realOnes[] = { Equal, NotEqual, Negative, LowerOrSame, GreaterThan, GreaterOrEqual };    // not so if one is no number
    const Type *type = node->left->type;
    int which = (int)node->kind - NodeEqual, left, right;
    if (isReal(type)) {
        if (node->right->kind == NodeReal && node->right->real == 0) {
            left = value(node->left, level, -1);
            emit(0x1E202008u | twofold(type) | (uint32_t)left << 5);
        } else {
            bothSides(node->left, node->right, level, &left, &right);
            emit(0x1E202000u | twofold(type) | (uint32_t)right << 16 | (uint32_t)left << 5);
        }
        return realOnes[which];
    }
    Condition condition = isUnsigned(type) ? naturalOnes[which] : signedOnes[which];
    int64_t number = node->right->kind == NodeNumber ? node->right->number : -1;
    if (number >= 0 && (number < 4096 || (number < 1 << 24 && (number & 4095) == 0))) {
        left = value(node->left, level, -1);
        emit(0x7100001Fu | wide(type) | (number < 4096 ? (uint32_t)number << 10 : 1u << 22 | (uint32_t)(number >> 12) << 10) | (uint32_t)left << 5);
    } else if (node->right->kind == NodeNumber && number < 0 && number > -4096) {
        left = value(node->left, level, -1);
        emit(0x3100001Fu | wide(type) | (uint32_t)-number << 10 | (uint32_t)left << 5);
    } else {
        bothSides(node->left, node->right, level, &left, &right);
        emit(0x6B00001Fu | wide(type) | (uint32_t)right << 16 | (uint32_t)left << 5);
    }
    return condition;
}

// Jumps if the node is true, or if it is not, as `isWanted` says; goes on otherwise.
static void jumpOn(const Node *node, uint32_t label, int isWanted, uint32_t level) {
    if (node->kind == NodeNumber) { if ((node->number != 0) == isWanted) jump(label); return; }
    if (node->kind == NodeBoth || node->kind == NodeEither) {
        if ((node->kind == NodeEither) == isWanted) {
            jumpOn(node->left, label, isWanted, level);
            jumpOn(node->right, label, isWanted, level);
        } else {
            uint32_t end = newLabel();
            jumpOn(node->left, end, !isWanted, level);
            jumpOn(node->right, label, isWanted, level);
            placeLabel(end);
        }
        return;
    }
    if ((node->kind == NodeEqual || node->kind == NodeUnequal) && node->right->kind == NodeNumber && node->right->number == 0) {
        const Node *inner = node->left;
        int isTruth = inner->kind == NodeBoth || inner->kind == NodeEither || (inner->kind >= NodeEqual && inner->kind <= NodeGreaterOrEqual);
        if (isTruth) { jumpOn(inner, label, (node->kind == NodeUnequal) == isWanted, level); return; }
        int from = value(inner, level, -1);
        jumpIfZero(from, sizeOf(inner->type) == 8, (node->kind == NodeUnequal) == isWanted, label);
        return;
    }
    if (node->kind >= NodeEqual && node->kind <= NodeGreaterOrEqual) {
        Condition condition = compare(node, level);
        jumpIf(isWanted ? condition : (Condition)(condition ^ 1), label);
        return;
    }
    int from = value(node, level, -1);
    jumpIfZero(from, sizeOf(node->type) == 8, isWanted, label);
}

// Where the node is, of which `size` bytes are wanted at once (0: more than one access).
static Place place(const Node *node, uint32_t level, uint32_t size) {
    switch (node->kind) {
    case NodeLocal: return framePlace(node->local->place);
    case NodeSymbol: loadSymbol(FirstLevel + (int)level, node->symbol, 0); return placeAt(FirstLevel + (int)level);
    case NodeMember: {
        Place whole = place(node->left, level, 0);
        whole.offset += node->number;
        return whole;
    }
    case NodeSequence:
        for (const Node *part = node->left; part; part = part->next) effect(part, level);
        return place(node->right, level, size);
    case NodeFollow: {
        const Node *pointer = node->left;
        while (pointer->kind == NodeConvert && sizeOf(pointer->left->type) == 8 && !isReal(pointer->left->type)) pointer = pointer->left;
        if (pointer->kind == NodeAddress) return place(pointer->left, level, size);
        if (pointer->kind == NodeIndex && pointer->right->kind == NodeNumber) {
            Place start = placeAt(value(pointer->left, level, -1));
            start.offset = (pointer->isNegative ? -1 : 1) * pointer->right->number * pointer->number;
            return start;
        }
        if (pointer->kind == NodeIndex && pointer->number == size && size <= 8 && (size & (size - 1)) == 0 && !pointer->isNegative && level + 1 < LevelCount) {
            int base, index;
            bothSides(pointer->left, pointer->right, level, &base, &index);
            const Type *type = pointer->right->type;
            return (Place){ base, 0, index, sizeOf(type) == 8 ? 3 : isUnsigned(type) ? 2 : 6 };
        }
        return placeAt(value(pointer, level, -1));
    }
    default: return placeAt(value(node, level, -1));       // a structure that is a result
    }
}

static void loadField(int to, Place where, const Node *node) {
    const Member *member = node->member;
    if (!member || !member->bitCount) { load(to, where, node->type); return; }
    uint32_t width = sizeOf(node->type) * 8 > 32 ? 64 : 32;
    access(to, where, sizeOf(node->type), 1, 0);
    emit((isUnsigned(node->type) ? 0x53000000u : 0x13000000u) | (width == 64 ? 1u << 31 | 1u << 22 : 0) | member->bitOffset << 16 | (member->bitOffset + member->bitCount - 1) << 10
         | (uint32_t)to << 5 | (uint32_t)to);
}

static void storeField(int from, Place where, const Node *node) {
    enum { Old = 6 };
    const Member *member = node->kind == NodeMember ? node->member : NULL;
    if (!member || !member->bitCount) { store(from, where, node->type); return; }
    uint32_t width = sizeOf(node->type) * 8 > 32 ? 64 : 32;
    access(Old, where, sizeOf(node->type), 1, 0);
    emit(0x33000000u | (width == 64 ? 1u << 31 | 1u << 22 : 0) | ((width - member->bitOffset) & (width - 1)) << 16 | (member->bitCount - 1) << 10 | (uint32_t)from << 5 | Old);
    access(Old, where, sizeOf(node->type), 0, 0);
}

static int isInRegister(const Node *node) { return node->kind == NodeLocal && node->local->inRegister >= 0; }
static int isZero(const Node *node) { return node->kind == NodeNumber && node->number == 0; }
static uint32_t accessSize(const Node *node) { return isScalar(node->type) && !(node->kind == NodeMember && node->member->bitCount) ? sizeOf(node->type) : 0; }

// left = right. The register with the value; of a structure, its address.
static int assign(const Node *node, uint32_t level) {
    const Type *type = node->left->type;
    int isVariable = isInRegister(node->left);
    if (isVariable) {
        int to = node->left->local->inRegister, from = value(node->right, level, to);
        if (isReal(type)) moveReal(to, from, type); else move(to, from);
        return to;
    }
    uint32_t next;
    int from = isZero(node->right) ? Zero : value(node->right, level, -1);
    Held held = hold(from, level, isReal(type), &next);
    Place to = place(node->left, next, accessSize(node->left));
    from = release(&held, &to.base, &(Type){ .kind = TypePointer });
    if (isScalar(type)) storeField(from, to, node->left);
    else {
        if (to.base != Frame && to.base == from && to.offset == 0) return from;
        copyMemory(to, from, sizeOf(type));
    }
    return from;
}

// left = left operation right, or the same with the old value as the result.
static int changeValue(const Node *node, uint32_t level, int isResultUsed) {
    enum { Old = 8, New = 7, OldReal = 30, NewReal = 29 };
    const Type *type = node->left->type, *calculation = node->calculation;
    int isAfter = node->kind == NodeChangeAfter, result = levelRegister(level, type), right = -1;
    int isSimple = type->kind == calculation->kind || (!isReal(type) && !isReal(calculation) && sizeOf(type) >= 4 && sizeOf(type) == sizeOf(calculation));
    int hasNumber = node->right->kind == NodeNumber;
    if (isInRegister(node->left)) {
        int variable = node->left->local->inRegister, old = isReal(calculation) ? OldReal : Old;
        if (!hasNumber) right = value(node->right, level, -1);
        if (isAfter && isResultUsed) {
            if (right == result) { if (isReal(type)) { moveReal(FloatingScratch, right, type); right = FloatingScratch; } else { move(ScratchValue, right); right = ScratchValue; } }
            if (isReal(type)) moveReal(result, variable, type); else move(result, variable);
        }
        if (isSimple) {
            if (hasNumber && operateWith(node->operation, calculation, variable, variable, node->right->number)) return isAfter ? result : variable;
            if (hasNumber) right = value(node->right, level + (isAfter && isResultUsed && level + 1 < LevelCount ? 1 : 0), ScratchValue);
            operate(node->operation, calculation, variable, variable, right);
            return isAfter ? result : variable;
        }
        if (hasNumber) { loadNumber(ScratchValue, (uint64_t)node->right->number, sizeOf(node->right->type) == 8); right = ScratchValue; }
        convertValue(old, variable, type, calculation);
        operate(node->operation, calculation, old, old, right);
        convertValue(variable, old, calculation, type);
        return isAfter ? result : variable;
    }
    uint32_t next;
    Place where = place(node->left, level, 0);
    Held held = hold(where.base, level, 0, &next);
    if (!hasNumber) right = value(node->right, next, -1);
    if (hasNumber) right = -1;
    int other = right >= 0 ? right : Zero;
    where.base = release(&held, &other, node->right->type);
    if (right >= 0) right = other;
    int old = isReal(type) ? OldReal : Old, new = isReal(calculation) ? NewReal : New;
    if (node->left->kind == NodeMember) loadField(old, where, node->left); else load(old, where, type);
    if (isSimple) { if (isReal(calculation)) moveReal(new, old, type); else move(new, old); }
    else convertValue(new, old, type, calculation);
    if (hasNumber && !operateWith(node->operation, calculation, new, new, node->right->number)) {
        loadNumber(ScratchValue, (uint64_t)node->right->number, sizeOf(node->right->type) == 8);
        right = ScratchValue;
    }
    if (right >= 0) {
        if (node->operation == NodeRemainder && !isReal(calculation)) { move(5, new); operate(node->operation, calculation, new, 5, right); }
        else operate(node->operation, calculation, new, new, right);
    }
    int final = isReal(type) ? NewReal : New;
    if (!isSimple) convertValue(final, new, calculation, type);
    storeField(final, where, node->left);
    if (isResultUsed) { if (isReal(type)) moveReal(result, isAfter ? old : final, type); else move(result, isAfter ? old : final); }
    return result;
}

// MARK: - Calls, as all compilers for these processors make them

typedef enum { InGeneral, InFloating, OnStack } Whereabouts;
typedef struct { Whereabouts where; int first; uint32_t count, stack; int isCopied; TypeKind member; } Passing;
typedef struct { int general, floating; uint32_t stack; } Counters;

// How a value of this type goes to a function. isCopied: its address goes.
static Passing passingOf(const Type *type, Counters *counters) {
    Passing passing = { InGeneral, 0, 1, 0, 0, TypeVoid };
    uint32_t size = sizeOf(type);
    if (isFloating(type)) { passing.where = InFloating; passing.member = type->kind; }
    if (type->kind == TypeStructure) {
        passing.member = TypeVoid;
        uint32_t members = floatingMembers(type, &passing.member);
        if (members) { passing.where = InFloating; passing.count = members; }
        else if (size > 16) passing.isCopied = 1;
        else passing.count = (size + 7) / 8;
    }
    if (passing.where == InFloating && avoidsFloatingPoint) fail(function->body->token, "a driver cannot use floating point");
    int *used = passing.where == InFloating ? &counters->floating : &counters->general;
    if (*used + (int)passing.count <= 8) { passing.first = *used; *used += (int)passing.count; return passing; }
    *used = 8;
    passing.where = OnStack;
    passing.stack = counters->stack;
    counters->stack += passing.isCopied || type->kind != TypeStructure ? 8 : (size + 7) / 8 * 8;
    return passing;
}

// A part of a structure of 1 to 8 bytes, without touching what is behind it.
static void loadPart(int to, Place from, uint32_t size) {
    enum { More = 16 };
    uint32_t done = 0;
    for (uint32_t part = 8; part; part /= 2) {
        if (size - done < part) continue;
        Place where = from;
        where.offset += done;
        if (done == 0) access(to, where, part, 1, 0);
        else { access(More, where, part, 1, 0); emit(0xAA000000u | (uint32_t)More << 16 | done * 8 << 10 | (uint32_t)to << 5 | (uint32_t)to); }
        done += part;
    }
}
static void storePart(int from, Place to, uint32_t size) {
    uint32_t done = 0;
    for (uint32_t part = 8; part; part /= 2) {
        if (size - done < part) continue;
        Place where = to;
        where.offset += done;
        access(from, where, part, 0, 0);
        done += part;
        if (done < size) emit(0xD340FC00u | part * 8 << 16 | (uint32_t)from << 5 | (uint32_t)from);
    }
}

// Between a structure in memory and the registers it is passed in.
static void structureRegisters(Place where, const Type *type, const Passing *passing, int isLoad) {
    uint32_t size = sizeOf(type), step = passing->where == InFloating ? (passing->member == TypeFloat ? 4 : 8) : 8;
    for (uint32_t index = 0; index < passing->count; index++) {
        Place part = where;
        part.offset += index * step;
        int with = passing->first + (int)index;
        if (passing->where == InFloating) access(with, part, step, isLoad ? 1 : 0, 1);
        else if (isLoad) loadPart(with, part, size - index * 8 < 8 ? size - index * 8 : 8);
        else storePart(with, part, size - index * 8 < 8 ? size - index * 8 : 8);
    }
}

// Whether it can be loaded when all others are done: it needs no register but its own.
static int isSimple(const Node *node) {
    if (node->kind == NodeNumber || node->kind == NodeReal || isInRegister(node)) return 1;
    if (node->kind == NodeLocal) return isScalar(node->type);
    if (node->kind == NodeAddress) return node->left->kind == NodeSymbol || (node->left->kind == NodeLocal);
    return 0;
}

static void loadSimple(int to, const Node *node) {
    if (isInRegister(node)) { if (isReal(node->type)) moveReal(to, node->local->inRegister, node->type); else move(to, node->local->inRegister); return; }
    if (node->kind == NodeLocal) { load(to, framePlace(node->local->place), node->type); return; }
    if (node->kind == NodeNumber) { loadNumber(to, (uint64_t)node->number, sizeOf(node->type) == 8); return; }
    if (node->kind == NodeAddress) { if (node->left->kind == NodeLocal) addressOfPlace(to, framePlace(node->left->local->place)); else loadSymbol(to, node->left->symbol, 0); return; }
    value(node, 0, to);
}

#define ARGUMENT_LIMIT 64

static int call(const Node *node, uint32_t level, int wanted) {
    typedef struct { const Node *node; Passing passing; int with; int64_t slot; } Argument;   // with -1: in the slot; -2: simple; -3: a copy in the slot, whose address goes
    Argument arguments[ARGUMENT_LIMIT];
    Counters counters = { 0, 0, 0 };
    uint32_t count = 0, next = level;
    int called = -1;
    int64_t calledSlot = 0, resultSlot = 0;
    const Type *type = node->type;

    // First everything is worked out: into levels while there are any, then into the frame.
    if (node->left) {
        called = value(node->left, next, -1);
        if (called == FirstLevel + (int)next) {
            if (next + 1 < LevelCount) levels[next++] = HoldsNumber;
            else { calledSlot = takeSlot(8, 8); access(called, framePlace(calledSlot), 8, 0, 0); called = -1; }
        }
    }
    for (const Node *each = node->right; each; each = each->next, count++) {
        if (count == ARGUMENT_LIMIT) fail(node->token, "a call can have at most %d arguments", ARGUMENT_LIMIT);
        Argument *argument = &arguments[count];
        *argument = (Argument){ each, passingOf(each->type, &counters), -2, 0 };
        if (isSimple(each)) continue;
        int with = value(each, next, -1), isRealNumber = isReal(each->type);
        if (argument->passing.isCopied) {
            argument->slot = takeSlot(sizeOf(each->type), 16);
            argument->with = -3;
            copyMemory(framePlace(argument->slot), with, sizeOf(each->type));
            continue;
        }
        argument->with = with;
        if (with != levelRegister(next, each->type)) continue;
        if (next + 1 < LevelCount) { levels[next++] = isRealNumber ? HoldsReal : HoldsNumber; continue; }
        argument->slot = takeSlot(8, 8);
        access(with, framePlace(argument->slot), 8, 0, isRealNumber);
        argument->with = -1;
    }
    for (uint32_t index = level; index < next; index++) levels[index] = Empty;

    Counters resultCounters = { 0, 0, 0 };
    Passing result = passingOf(type->kind == TypeVoid ? &(Type){ .kind = TypeInt } : type, &resultCounters);
    if (type->kind == TypeStructure) resultSlot = takeSlot(sizeOf(type), 16);

    // What waits below is put away.
    int64_t away[LevelCount];
    for (uint32_t index = 0; index < level; index++) {
        if (levels[index] == Empty) continue;
        away[index] = takeSlot(8, 8);
        access((levels[index] == HoldsReal ? FirstFloatingLevel : FirstLevel) + (int)index, framePlace(away[index]), 8, 0, levels[index] == HoldsReal);
    }

    uint32_t stack = (counters.stack + 15) / 16 * 16;
    if (stack) addNumber(Stack, Stack, -(int64_t)stack, 1);
    // Those on the stack first: they need registers the others then have.
    for (int isOnStack = 1; isOnStack >= 0; isOnStack--) {
        for (uint32_t index = 0; index < count; index++) {
            const Argument *argument = &arguments[index];
            const Passing *passing = &argument->passing;
            const Type *own = argument->node->type;
            if ((passing->where == OnStack) != isOnStack) continue;
            int isRealNumber = isReal(own), to = isOnStack ? (isRealNumber ? FloatingScratch : 0) : passing->first;
            Place onStack = { Stack, passing->stack, -1, 0 };
            if (argument->with == -3) {
                addressOfPlace(to, framePlace(argument->slot));
            } else if (own->kind == TypeStructure) {
                int from = argument->with;
                if (from < 0) { from = ScratchValue; access(from, framePlace(argument->slot), 8, 1, 0); }
                if (isOnStack) copyMemory(onStack, from, sizeOf(own)); else structureRegisters(placeAt(from), own, passing, 1);
                continue;
            } else if (argument->with == -2) {
                loadSimple(to, argument->node);
            } else if (argument->with == -1) {
                access(to, framePlace(argument->slot), 8, 1, isRealNumber);
            } else if (isRealNumber) {
                moveReal(to, argument->with, own);
            } else {
                move(to, argument->with);
            }
            if (isOnStack) access(to, onStack, 8, 0, isRealNumber);
        }
    }
    if (type->kind == TypeStructure && result.isCopied) addressOfPlace(8, framePlace(resultSlot));
    if (node->symbol) {
        addRelocation(code, here(), RelocationCall, node->symbol, 0);
        emit(0x94000000u);
    } else {
        if (called < 0) { called = ScratchValue; access(called, framePlace(calledSlot), 8, 1, 0); }
        emit(0xD63F0000u | (uint32_t)called << 5);
    }
    if (stack) addNumber(Stack, Stack, stack, 1);
    for (uint32_t index = 0; index < level; index++) {
        if (levels[index] != Empty) access((levels[index] == HoldsReal ? FirstFloatingLevel : FirstLevel) + (int)index, framePlace(away[index]), 8, 1, levels[index] == HoldsReal);
    }
    if (type->kind == TypeVoid) return Zero;
    int to = wanted >= 0 ? wanted : levelRegister(level, type);
    if (type->kind == TypeStructure) {
        if (!result.isCopied) structureRegisters(framePlace(resultSlot), type, &result, 0);
        addressOfPlace(to, framePlace(resultSlot));
    } else if (isReal(type)) {
        moveReal(to, 0, type);
    } else if (type->kind == TypeBool) {
        emit(0x53001C00u | (uint32_t)to);
    } else {
        narrow(to, 0, type);
    }
    return to;
}

// Where the next argument behind ... is: among the kept registers, or on the stack.
static int argumentPlace(const Node *node, uint32_t level) {
    enum { Offset = 0, After = 1, Top = 2 };
    int list = value(node->left, level, -1), to = FirstLevel + (int)level, isRealNumber = node->number < 0;
    uint32_t offsetPlace = isRealNumber ? 28 : 24, topPlace = isRealNumber ? 16 : 8, step = (uint32_t)(isRealNumber ? -node->number : node->number);
    uint32_t onStack = newLabel(), end = newLabel();
    access(Offset, (Place){ list, offsetPlace, -1, 0 }, 4, 1, 0);
    emit(0x7100001Fu | (uint32_t)Offset << 5);
    jumpIf(GreaterOrEqual, onStack);
    addNumber(After, Offset, step, 0);
    access(After, (Place){ list, offsetPlace, -1, 0 }, 4, 0, 0);
    emit(0x7100001Fu | (uint32_t)After << 5);
    jumpIf(GreaterThan, onStack);
    access(Top, (Place){ list, topPlace, -1, 0 }, 8, 1, 0);
    emit(0x8B20C000u | (uint32_t)Offset << 16 | (uint32_t)Top << 5 | (uint32_t)to);
    jump(end);
    placeLabel(onStack);
    access(Offset, placeAt(list), 8, 1, 0);
    addNumber(After, Offset, isRealNumber ? 8 : step, 1);
    access(After, placeAt(list), 8, 0, 0);
    move(to, Offset);
    placeLabel(end);
    return to;
}

static void startArguments(const Node *node, uint32_t level) {
    enum { Value = 0 };
    int list = value(node->left, level, -1);
    Counters counters = { 0, 0, 0 };
    for (const Parameter *parameter = function->type->parameters; parameter; parameter = parameter->next) passingOf(parameter->type, &counters);
    access(Value, framePlace(stackArguments->place), 8, 1, 0);
    addNumber(Value, Value, counters.stack, 1);
    access(Value, (Place){ list, 0, -1, 0 }, 8, 0, 0);
    addNumber(Value, Frame, savedRegisters->place + 64, 1);
    access(Value, (Place){ list, 8, -1, 0 }, 8, 0, 0);
    addNumber(Value, Frame, savedRegisters->place + 192, 1);
    access(Value, (Place){ list, 16, -1, 0 }, 8, 0, 0);
    loadNumber(Value, (uint64_t)-(int64_t)((8 - counters.general) * 8), 0);
    access(Value, (Place){ list, 24, -1, 0 }, 4, 0, 0);
    loadNumber(Value, avoidsFloatingPoint ? 0 : (uint64_t)-(int64_t)((8 - counters.floating) * 16), 0);
    access(Value, (Place){ list, 28, -1, 0 }, 4, 0, 0);
}

static void loadReal(int to, double real, const Type *type) {
    union { double real; uint64_t bits; } wideBits = { real };
    union { float real; uint32_t bits; } narrowBits = { (float)real };
    int isWide = type->kind == TypeDouble;
    uint64_t bits = isWide ? wideBits.bits : narrowBits.bits;
    int from = Zero;
    if (bits) { from = ScratchAddress; loadNumber(from, bits, isWide); }
    emit((isWide ? 0x9E670000u : 0x1E270000u) | (uint32_t)from << 5 | (uint32_t)to);
}

// Works the node out. The answer is in the register that is returned: `wanted` or the level's, or
// a variable's own. Of a structure it is the address.
static int value(const Node *node, uint32_t level, int wanted) {
    const Type *type = node->type;
    int to = wanted >= 0 ? wanted : levelRegister(level, type), left, right;
    if (avoidsFloatingPoint && isReal(type)) fail(node->token, "a driver cannot use floating point");
    switch (node->kind) {
    case NodeNumber: loadNumber(to, (uint64_t)node->number, sizeOf(type) == 8); return to;
    case NodeReal: loadReal(to, node->real, type); return to;
    case NodeLocal: case NodeSymbol: case NodeFollow: case NodeMember: {
        if (isInRegister(node)) return node->local->inRegister;
        Place where = place(node, level, accessSize(node));
        if (!isScalar(type)) { addressOfPlace(to, where); return to; }
        if (node->kind == NodeMember) loadField(to, where, node); else load(to, where, type);
        return to;
    }
    case NodeAddress: addressOfPlace(to, place(node->left, level, 0)); return to;
    case NodeIndex: {
        uint32_t size = (uint32_t)node->number, sign = node->isNegative ? 1u << 30 : 0;
        const Type *indexType = node->right->type;
        int isWide = sizeOf(indexType) == 8, isPower = size && (size & (size - 1)) == 0;
        if (node->right->kind == NodeNumber) {
            left = value(node->left, level, -1);
            addNumber(to, left, (node->isNegative ? -1 : 1) * node->right->number * node->number, 1);
            return to;
        }
        bothSides(node->left, node->right, level, &left, &right);
        uint32_t registers = (uint32_t)right << 16 | (uint32_t)left << 5 | (uint32_t)to;
        if (isPower && isWide) emit(0x8B000000u | sign | lowestOne(size) << 10 | registers);
        else if (isPower && size <= 16) emit(0x8B200000u | sign | (isUnsigned(indexType) ? 2u : 6u) << 13 | lowestOne(size) << 10 | registers);
        else {
            loadNumber(7, size, 1);
            uint32_t multiply = isWide ? 0x9B000000u : isUnsigned(indexType) ? 0x9BA00000u : 0x9B200000u;
            emit(multiply | (sign ? 1u << 15 : 0) | 7u << 16 | (uint32_t)left << 10 | (uint32_t)right << 5 | (uint32_t)to);
        }
        return to;
    }
    case NodeAdd: case NodeSubtract: case NodeMultiply: case NodeDivide: case NodeRemainder: case NodeAnd: case NodeOr: case NodeExclusiveOr: case NodeShiftLeft: case NodeShiftRight:
        if (node->right->kind == NodeNumber && !isReal(type)) {
            left = value(node->left, level, -1);
            if (operateWith(node->kind, type, to, left, node->right->number)) return to;
            loadNumber(ScratchValue, (uint64_t)node->right->number, sizeOf(type) == 8);
            operate(node->kind, type, to, left, ScratchValue);
            return to;
        }
        bothSides(node->left, node->right, level, &left, &right);
        operate(node->kind, type, to, left, right);
        return to;
    case NodeEqual: case NodeUnequal: case NodeLess: case NodeLessOrEqual: case NodeGreater: case NodeGreaterOrEqual: {
        Condition condition = compare(node, level);
        emit(0x1A9F07E0u | (condition ^ 1) << 12 | (uint32_t)to);
        return to;
    }
    case NodeBoth: case NodeEither: {
        uint32_t isFalse = newLabel(), end = newLabel();
        jumpOn(node, isFalse, 0, level);
        loadNumber(to, 1, 0);
        jump(end);
        placeLabel(isFalse);
        loadNumber(to, 0, 0);
        placeLabel(end);
        return to;
    }
    case NodeNegate:
        left = value(node->left, level, -1);
        if (isReal(type)) emit(0x1E214000u | twofold(type) | (uint32_t)left << 5 | (uint32_t)to);
        else emit(0x4B0003E0u | wide(type) | (uint32_t)left << 16 | (uint32_t)to);
        return to;
    case NodeComplement:
        left = value(node->left, level, -1);
        emit(0x2A2003E0u | wide(type) | (uint32_t)left << 16 | (uint32_t)to);
        return to;
    case NodeSwapBytes:
        left = value(node->left, level, -1);
        if (type->kind == TypeUnsignedLong) emit(0xDAC00C00u | (uint32_t)left << 5 | (uint32_t)to);
        else {
            emit(0x5AC00800u | (uint32_t)left << 5 | (uint32_t)to);
            if (type->kind == TypeUnsignedShort) emit(0x53107C00u | (uint32_t)to << 5 | (uint32_t)to);
        }
        return to;
    case NodeConvert:
        if (type->kind == TypeVoid) { effect(node->left, level); return Zero; }
        left = value(node->left, level, isReal(type) == isReal(node->left->type) ? wanted : -1);
        if (!isReal(type) && !isReal(node->left->type) && sizeOf(type) == sizeOf(node->left->type) && sizeOf(type) >= 4) return left;
        if (!isReal(type) && sizeOf(type) == 4 && sizeOf(node->left->type) <= 8 && !isReal(node->left->type)) return left;
        if (type->kind == node->left->type->kind) return left;
        convertValue(to, left, node->left->type, type);
        return to;
    case NodeChoose: {
        uint32_t other = newLabel(), end = newLabel();
        // Both ends in the same place, which nothing before the end of either may use.
        to = levelRegister(level, isScalar(type) ? type : &(Type){ .kind = TypePointer });
        jumpOn(node->left, other, 0, level);
        if (type->kind == TypeVoid) effect(node->right, level); else inLevel(node->right, level);
        jump(end);
        placeLabel(other);
        if (type->kind == TypeVoid) effect(node->third, level); else inLevel(node->third, level);
        placeLabel(end);
        return to;
    }
    case NodeSequence:
        for (const Node *part = node->left; part; part = part->next) effect(part, level);
        return node->right ? value(node->right, level, wanted) : Zero;
    case NodeAssign:
        left = assign(node, level);
        if (left != Zero) return left;
        move(to, Zero);             // in other places that number is the stack
        return to;
    case NodeChange: case NodeChangeAfter: return changeValue(node, level, 1);
    case NodeCall: return call(node, level, wanted);
    case NodeArgumentPlace: return argumentPlace(node, level);
    case NodeStartArguments: startArguments(node, level); return Zero;
    case NodeZero: copyMemory(place(node->left, level, 0), Zero, sizeOf(node->left->type)); return Zero;
    case NodeInstruction: emit((uint32_t)node->number); return Zero;
    default: abort();
    }
}

// Works the node out for what it does.
static void effect(const Node *node, uint32_t level) {
    if (node->kind == NodeChange || node->kind == NodeChangeAfter) { changeValue(node, level, 0); return; }
    if (node->kind == NodeAssign) { assign(node, level); return; }
    if (node->kind == NodeNumber || node->kind == NodeReal || node->kind == NodeAddress) return;
    value(node, level, -1);
}

// MARK: - Statements

static uint32_t *labelMap;      // of the function's own labels

static void statement(Node *node) {
    for (; node; node = node->next) {
        slotPlace = firstSlot;
        switch (node->kind) {
        case NodeBlock: statement(node->left); break;
        case NodeEvaluate: effect(node->left, 0); break;
        case NodeIf: {
            uint32_t other = newLabel(), end = newLabel();
            jumpOn(node->left, other, 0, 0);
            statement(node->right);
            if (node->third) jump(end);
            placeLabel(other);
            statement(node->third);
            placeLabel(end);
            break;
        }
        case NodeLoop: case NodeLoopAfter: {
            // The condition is at the end, so that a round has one jump.
            uint32_t outerBreak = breakLabel, outerContinue = continueLabel, start = newLabel(), test = newLabel(), isAfter = node->kind == NodeLoopAfter;
            breakLabel = newLabel();
            continueLabel = newLabel();
            int isEndless = !node->left || (node->left->kind == NodeNumber && node->left->number);
            if (!isAfter && !isEndless) jump(test);
            placeLabel(start);
            statement(node->right);
            placeLabel(continueLabel);
            statement(node->third);
            placeLabel(test);
            slotPlace = firstSlot;
            if (isEndless) jump(start); else jumpOn(node->left, start, 1, 0);
            placeLabel(breakLabel);
            breakLabel = outerBreak;
            continueLabel = outerContinue;
            break;
        }
        case NodeSwitch: {
            uint32_t outerBreak = breakLabel;
            const Type *type = node->left->type;
            const Node *others = NULL;
            int from = value(node->left, 0, -1);
            breakLabel = newLabel();
            for (Node *each = node->third; each; each = each->third) {
                each->label = newLabel();
                if (each->isNegative) { others = each; continue; }
                if (each->number >= 0 && each->number < 4096) emit(0x7100001Fu | wide(type) | (uint32_t)each->number << 10 | (uint32_t)from << 5);
                else if (each->number < 0 && each->number > -4096) emit(0x3100001Fu | wide(type) | (uint32_t)-each->number << 10 | (uint32_t)from << 5);
                else { loadNumber(ScratchValue, (uint64_t)each->number, sizeOf(type) == 8); emit(0x6B00001Fu | wide(type) | (uint32_t)ScratchValue << 16 | (uint32_t)from << 5); }
                jumpIf(Equal, each->label);
            }
            jump(others ? others->label : breakLabel);
            statement(node->right);
            placeLabel(breakLabel);
            breakLabel = outerBreak;
            break;
        }
        case NodeCase: placeLabel(node->label); statement(node->left); break;
        case NodeLabel: placeLabel(labelMap[node->number]); statement(node->left); break;
        case NodeGoto: jump(labelMap[node->number]); break;
        case NodeBreak: jump(breakLabel); break;
        case NodeContinue: jump(continueLabel); break;
        case NodeReturn:
            if (node->left) {
                const Type *type = node->left->type;
                int from = value(node->left, 0, isReal(type) || isScalar(type) ? 0 : -1);
                if (type->kind == TypeStructure) {
                    Counters counters = { 0, 0, 0 };
                    Passing passing = passingOf(type, &counters);
                    if (passing.isCopied) {
                        if (from < FirstLevel || from == Frame) { move(FirstLevel, from); from = FirstLevel; }
                        access(5, framePlace(resultPlace->place), 8, 1, 0);
                        copyMemory(placeAt(5), from, sizeOf(type));
                    } else {
                        move(ScratchValue, from);
                        structureRegisters(placeAt(ScratchValue), type, &passing, 1);
                    }
                } else if (isReal(type)) moveReal(0, from, type);
                else if (type->kind != TypeVoid) move(0, from);
            }
            jump(returnLabel);
            break;
        default: abort();
        }
    }
}

// MARK: - A function

// The variables that are used most get registers, if nobody asks where they are.
static void chooseRegisters(void) {
    savedCount = savedFloatingCount = 0;
    for (;;) {
        Local *best = NULL;
        for (Local *local = function->locals; local; local = local->next) {
            if (local->inRegister >= 0 || local->needsMemory || local->useCount < 3 || !isScalar(local->type) || local->type->isVolatile) continue;
            if (isReal(local->type) ? savedFloatingCount == FloatingKeptCount : savedCount == KeptCount) continue;
            if (!best || local->useCount > best->useCount) best = local;
        }
        if (!best) return;
        best->inRegister = isReal(best->type) ? FirstFloatingKept + (int)savedFloatingCount++ : FirstKept + (int)savedCount++;
    }
}

static Local *addHidden(Type *type) {
    Local *local = make(sizeof *local);
    local->type = type;
    local->alignment = 16;
    local->inRegister = -1;
    local->next = function->locals;
    function->locals = local;
    return local;
}

static void keepRegisters(int isLoad) {
    int32_t place = 16;
    for (uint32_t index = 0; index < savedCount; index += 2, place += 16) {
        if (index + 1 < savedCount) pair(FirstKept + (int)index, FirstKept + (int)index + 1, Frame, place, isLoad, 0);
        else access(FirstKept + (int)index, framePlace(place), 8, (uint32_t)isLoad, 0);
    }
    for (uint32_t index = 0; index < savedFloatingCount; index += 2, place += 16) {
        if (index + 1 < savedFloatingCount) pair(FirstFloatingKept + (int)index, FirstFloatingKept + (int)index + 1, Frame, place, isLoad, 1);
        else access(FirstFloatingKept + (int)index, framePlace(place), 8, (uint32_t)isLoad, 1);
    }
}

void generateFunction(Function *made) {
    static Type addressType = { .kind = TypeUnsignedLong }, areaElement = { .kind = TypeUnsignedLong };
    static Type areaType = { .kind = TypeArray, .base = &areaElement, .length = 24 };       // x0 ... x7, v0 ... v7
    function = made;
    const Type *type = function->type;
    size_t length = strlen(function->symbol->name) + 7;
    char *name = make(length);
    memcpy(name, ".text.", 6);
    strlcpy(name + 6, function->symbol->name, length - 6);
    code = addSection(function->object, name, SectionCode, 4);
    function->symbol->section = code;

    labelCount = jumpCount = 0;
    memset(levels, 0, sizeof levels);
    labelMap = make((function->labelCount + 1) * sizeof *labelMap);
    for (uint32_t index = 0; index < function->labelCount; index++) labelMap[index] = newLabel();
    returnLabel = newLabel();
    chooseRegisters();

    Local *parameters = function->parameters;
    Counters counters = { 0, 0, 0 };
    Passing result = passingOf(type->base->kind == TypeVoid ? &addressType : type->base, &counters);
    resultPlace = type->base->kind == TypeStructure && result.isCopied ? addHidden(&addressType) : NULL;
    stackArguments = addHidden(&addressType);
    savedRegisters = function->usesArgumentList ? addHidden(&areaType) : NULL;

    frameSize = 16 + (savedCount + 1) / 2 * 16 + (savedFloatingCount + 1) / 2 * 16;
    slotPlace = frameSize;
    for (Local *local = function->locals; local; local = local->next) {
        if (local->inRegister < 0) local->place = takeSlot(sizeOf(local->type) ? sizeOf(local->type) : 1, local->alignment < 16 ? (sizeOf(local->type) >= 16 ? 16 : local->alignment) : local->alignment);
    }
    firstSlot = slotPlace;

    emit(0x910003F1u);              // x17: what is on the stack for this function
    uint32_t frameMade = here();
    emit(0xD10003FFu);              // both get the frame's size at the end
    emit(0xD14003FFu);
    pair(Frame, Link, Stack, 0, 0, 0);
    emit(0x910003FDu);
    keepRegisters(0);
    access(ScratchValue, framePlace(stackArguments->place), 8, 0, 0);
    if (resultPlace) access(8, framePlace(resultPlace->place), 8, 0, 0);
    if (savedRegisters) {
        addNumber(ScratchAddress, Frame, savedRegisters->place, 1);
        for (int index = 0; index < 8; index += 2) pair(index, index + 1, ScratchAddress, index * 8, 0, 0);
        if (!avoidsFloatingPoint) for (int index = 0; index < 8; index++) access(index, (Place){ ScratchAddress, 64 + index * 16, -1, 0 }, 8, 0, 1);
    }
    counters = (Counters){ 0, 0, 0 };
    Local *local = parameters;
    for (const Parameter *parameter = type->parameters; parameter; parameter = parameter->next, local = local->next) {
        Passing passing = passingOf(local->type, &counters);
        Place from = { ScratchValue, passing.stack, -1, 0 }, to = framePlace(local->place);
        int isOnStack = passing.where == OnStack, isRealNumber = isReal(local->type);
        if (local->type->kind == TypeStructure) {
            if (!passing.isCopied && !isOnStack) { structureRegisters(to, local->type, &passing, 0); continue; }
            // The registers of later parameters are in use: only what is no parameter may be.
            int source = ScratchAddress;
            if (isOnStack) { if (passing.isCopied) access(source, from, 8, 1, 0); else addressOfPlace(source, from); } else move(source, passing.first);
            uint32_t size = sizeOf(local->type);
            move(9, source);
            addressOfPlace(10, to);
            for (uint32_t done = 0; done < size;) {
                uint32_t part = size - done >= 8 ? 8 : size - done >= 4 ? 4 : size - done >= 2 ? 2 : 1;
                access(11, (Place){ 9, done, -1, 0 }, part, 1, 0);
                access(11, (Place){ 10, done, -1, 0 }, part, 0, 0);
                done += part;
            }
            continue;
        }
        int with = passing.first;
        if (isOnStack) { with = isRealNumber ? FloatingScratch : 9; access(with, from, 8, 1, isRealNumber); }
        if (local->inRegister < 0) { store(with, to, local->type); continue; }
        if (isRealNumber) moveReal(local->inRegister, with, local->type); else narrow(local->inRegister, with, local->type);
    }

    statement(function->body);
    if (strcmp(function->symbol->name, "main") == 0) loadNumber(0, 0, 0);
    placeLabel(returnLabel);
    keepRegisters(1);
    pair(Frame, Link, Stack, 0, 1, 0);
    frameSize = (frameSize + 15) / 16 * 16;
    if (frameSize >= 1u << 24) fail(function->body->token, "the variables of %s need more than 16 MB", function->symbol->name);
    addNumber(Stack, Stack, frameSize, 1);
    emit(0xD65F03C0u);
    change(frameMade, (frameSize & 4095) << 10);
    change(frameMade + 4, (frameSize >> 12) << 10);
    finishJumps();
    function->symbol->size = code->size;
}
