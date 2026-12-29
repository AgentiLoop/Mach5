// The Z80, an instruction at a time, with the time each takes and the flags nobody wrote down.
//
// An instruction's byte is read as three numbers: `group` (its top two bits), `middle` and `low`
// (three bits each). Most of the Z80 is regular in those.
//
// It can also be a Z180, which has some more after ED and takes less time for most: programs depend on it.
#include <string.h>
#include "Arcade.h"

enum { FlagCarry = 1, FlagSubtract = 2, FlagOverflow = 4, FlagThree = 8, FlagHalf = 16, FlagFive = 32, FlagZero = 64, FlagSign = 128 };
#define HIDDEN_FLAGS (FlagThree | FlagFive)

#define A registers[RegisterA]
#define F registers[RegisterF]
#define B registers[RegisterB]
#define C registers[RegisterC]

static const uint8_t plainCycles[256] = {
    4, 10, 7, 6, 4, 4, 7, 4, 4, 11, 7, 6, 4, 4, 7, 4,       8, 10, 7, 6, 4, 4, 7, 4, 12, 11, 7, 6, 4, 4, 7, 4,
    7, 10, 16, 6, 4, 4, 7, 4, 7, 11, 16, 6, 4, 4, 7, 4,     7, 10, 13, 6, 11, 11, 10, 4, 7, 11, 13, 6, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,         4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,         7, 7, 7, 7, 7, 7, 4, 7, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,         4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,         4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    5, 10, 10, 10, 10, 11, 7, 11, 5, 10, 10, 0, 10, 17, 7, 11,  5, 10, 10, 11, 10, 11, 7, 11, 5, 4, 10, 11, 10, 0, 7, 11,
    5, 10, 10, 19, 10, 11, 7, 11, 5, 4, 10, 4, 10, 0, 7, 11,    5, 10, 10, 4, 10, 11, 7, 11, 5, 6, 10, 4, 10, 0, 7, 11
};

// The Z180's, as its maker lists them.
static const uint8_t plainLaterCycles[256] = {
    3, 9, 7, 4, 4, 4, 6, 3, 4, 7, 6, 4, 4, 4, 6, 3,         7, 9, 7, 4, 4, 4, 6, 3, 8, 7, 6, 4, 4, 4, 6, 3,
    6, 9, 16, 4, 4, 4, 6, 4, 6, 7, 15, 4, 4, 4, 6, 3,       6, 9, 13, 4, 10, 10, 9, 3, 6, 7, 12, 4, 4, 4, 6, 3,
    4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,         4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
    4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,         7, 7, 7, 7, 7, 7, 3, 7, 4, 4, 4, 4, 4, 4, 6, 4,
    4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,         4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
    4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,         4, 4, 4, 4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 6, 4,
    5, 9, 6, 9, 6, 11, 6, 11, 5, 9, 6, 0, 6, 16, 6, 11,     5, 9, 6, 10, 6, 11, 6, 11, 5, 3, 6, 9, 6, 0, 6, 11,
    5, 9, 6, 16, 6, 11, 6, 11, 5, 3, 6, 3, 6, 0, 6, 11,     5, 9, 6, 3, 6, 11, 6, 11, 5, 4, 6, 3, 6, 0, 6, 11
};

static inline void spend(Processor *z, int cycles, int laterCycles) { z->cycles -= z->isZ180 ? laterCycles : cycles; }

// MARK: Memory

static inline uint8_t readByte(Processor *z, uint16_t address) {
    const uint8_t *page = z->readPages[address >> 8];
    return page ? page[address & 255] : z->readBoard(z->board, address);
}
static inline void writeByte(Processor *z, uint16_t address, uint8_t value) {
    uint8_t *page = z->writePages[address >> 8];
    if (page) page[address & 255] = value; else z->writeBoard(z->board, address, value);
}
static uint16_t readPair(Processor *z, uint16_t address) { uint8_t low = readByte(z, address); return (uint16_t)(low | readByte(z, (uint16_t)(address + 1)) << 8); }
static void writePair(Processor *z, uint16_t address, uint16_t value) { writeByte(z, address, (uint8_t)value); writeByte(z, (uint16_t)(address + 1), (uint8_t)(value >> 8)); }
static inline uint8_t nextByte(Processor *z) { return readByte(z, z->programCounter++); }
static uint16_t nextPair(Processor *z) { uint8_t low = nextByte(z); return (uint16_t)(low | nextByte(z) << 8); }
static void push(Processor *z, uint16_t value) { z->stackPointer = (uint16_t)(z->stackPointer - 2); writePair(z, z->stackPointer, value); }
static uint16_t pull(Processor *z) { uint16_t value = readPair(z, z->stackPointer); z->stackPointer = (uint16_t)(z->stackPointer + 2); return value; }

void placeMemory(Processor *z, uint32_t address, uint32_t byteCount, const uint8_t *readable, uint8_t *writable) {
    for (uint32_t offset = 0; offset < byteCount; offset += 256) {
        z->readPages[(address + offset) >> 8] = readable ? readable + offset : NULL;
        z->writePages[(address + offset) >> 8] = writable ? writable + offset : NULL;
    }
}

// Counts the instructions' bytes, in seven bits; the eighth is the program's.
static inline void refresh(Processor *z) { z->refreshCount = (uint8_t)((z->refreshCount & 0x80) | ((z->refreshCount + 1) & 0x7F)); }

// MARK: Pairs of registers

static inline uint16_t pair(const Processor *z, int high) { return (uint16_t)(z->registers[high] << 8 | z->registers[high + 1]); }
static inline void setPair(Processor *z, int high, uint16_t value) { z->registers[high] = (uint8_t)(value >> 8); z->registers[high + 1] = (uint8_t)value; }

// HL, or the index register that a prefix puts in its place. `index` is NULL for HL.
static uint16_t readBase(const Processor *z, const uint16_t *index) { return index ? *index : pair(z, RegisterH); }
static void writeBase(Processor *z, uint16_t *index, uint16_t value) { if (index) *index = value; else setPair(z, RegisterH, value); }

static uint16_t readWide(const Processor *z, int number, const uint16_t *index) { return number == 3 ? z->stackPointer : number == 2 ? readBase(z, index) : pair(z, number * 2); }
static void writeWide(Processor *z, int number, uint16_t *index, uint16_t value) {
    if (number == 3) z->stackPointer = value; else if (number == 2) writeBase(z, index, value); else setPair(z, number * 2, value);
}

static uint8_t readNarrow(const Processor *z, int number, const uint16_t *index) {
    if (index && number == RegisterH) return (uint8_t)(*index >> 8);
    if (index && number == RegisterL) return (uint8_t)*index;
    return z->registers[number];
}
static void writeNarrow(Processor *z, int number, uint16_t *index, uint8_t value) {
    if (index && number == RegisterH) *index = (uint16_t)(value << 8 | (*index & 0xFF));
    else if (index && number == RegisterL) *index = (uint16_t)((*index & 0xFF00) | value);
    else z->registers[number] = value;
}

// Where (HL) is, or (IX + distance), which takes the Z80 eight cycles more and the Z180 five.
static uint16_t placeOfMemory(Processor *z, const uint16_t *index) {
    if (!index) return pair(z, RegisterH);
    z->hiddenAddress = (uint16_t)(*index + (int8_t)nextByte(z));
    spend(z, 8, 5);
    return z->hiddenAddress;
}

// MARK: Arithmetic

static uint8_t hasEvenBits(uint8_t value) { value ^= value >> 4; value ^= value >> 2; value ^= value >> 1; return value & 1 ? 0 : FlagOverflow; }
static uint8_t signFlags(uint8_t value) { return (uint8_t)((value & (FlagSign | HIDDEN_FLAGS)) | (value ? 0 : FlagZero)); }

static void addToA(Processor *z, uint8_t value, int carry) {
    int sum = z->A + value + carry;
    uint8_t result = (uint8_t)sum;
    z->F = (uint8_t)(signFlags(result) | ((z->A ^ value ^ result) & FlagHalf) | (((z->A ^ result) & (value ^ result)) >> 5 & FlagOverflow) | (sum >> 8 & FlagCarry));
    z->A = result;
}
static uint8_t subtractFromA(Processor *z, uint8_t value, int carry) {
    int difference = z->A - value - carry;
    uint8_t result = (uint8_t)difference;
    z->F = (uint8_t)(signFlags(result) | FlagSubtract | ((z->A ^ value ^ result) & FlagHalf) | (((z->A ^ value) & (z->A ^ result)) >> 5 & FlagOverflow) | (difference >> 8 & FlagCarry));
    return result;
}

static void calculate(Processor *z, int operation, uint8_t value) {
    switch (operation) {
    case 0: addToA(z, value, 0); break;
    case 1: addToA(z, value, z->F & FlagCarry); break;
    case 2: z->A = subtractFromA(z, value, 0); break;
    case 3: z->A = subtractFromA(z, value, z->F & FlagCarry); break;
    case 4: z->A &= value; z->F = (uint8_t)(signFlags(z->A) | hasEvenBits(z->A) | FlagHalf); break;
    case 5: z->A ^= value; z->F = (uint8_t)(signFlags(z->A) | hasEvenBits(z->A)); break;
    case 6: z->A |= value; z->F = (uint8_t)(signFlags(z->A) | hasEvenBits(z->A)); break;
    default: subtractFromA(z, value, 0); z->F = (uint8_t)((z->F & ~HIDDEN_FLAGS) | (value & HIDDEN_FLAGS)); break;   // a comparison
    }
}

static uint8_t increase(Processor *z, uint8_t value) {
    value++;
    z->F = (uint8_t)((z->F & FlagCarry) | signFlags(value) | (value & 15 ? 0 : FlagHalf) | (value == 0x80 ? FlagOverflow : 0));
    return value;
}
static uint8_t decrease(Processor *z, uint8_t value) {
    value--;
    z->F = (uint8_t)((z->F & FlagCarry) | FlagSubtract | signFlags(value) | ((value & 15) == 15 ? FlagHalf : 0) | (value == 0x7F ? FlagOverflow : 0));
    return value;
}

static uint16_t addWide(Processor *z, uint16_t left, uint16_t right) {
    uint32_t sum = (uint32_t)left + right;
    z->hiddenAddress = (uint16_t)(left + 1);
    z->F = (uint8_t)((z->F & (FlagSign | FlagZero | FlagOverflow)) | (sum >> 8 & HIDDEN_FLAGS) | ((left ^ right ^ sum) >> 8 & FlagHalf) | (sum >> 16));
    return (uint16_t)sum;
}
static void addWideWithCarry(Processor *z, uint16_t right, int subtracts) {
    uint16_t left = pair(z, RegisterH);
    uint32_t carry = z->F & FlagCarry, sum = subtracts ? (uint32_t)left - right - carry : (uint32_t)left + right + carry;
    uint16_t result = (uint16_t)sum;
    int overflows = subtracts ? ((left ^ right) & (left ^ result)) >> 15 : ((left ^ result) & (right ^ result)) >> 15;
    z->hiddenAddress = (uint16_t)(left + 1);
    z->F = (uint8_t)((result >> 8 & (FlagSign | HIDDEN_FLAGS)) | (result ? 0 : FlagZero) | ((left ^ right ^ result) >> 8 & FlagHalf) | (overflows ? FlagOverflow : 0) | (subtracts ? FlagSubtract : 0) | (sum >> 16 & FlagCarry));
    setPair(z, RegisterH, result);
}

static uint8_t turnBits(Processor *z, int operation, uint8_t value) {
    uint8_t carry;
    switch (operation) {
    case 0: carry = value >> 7; value = (uint8_t)(value << 1 | carry); break;
    case 1: carry = value & 1; value = (uint8_t)(value >> 1 | carry << 7); break;
    case 2: carry = value >> 7; value = (uint8_t)(value << 1 | (z->F & FlagCarry)); break;
    case 3: carry = value & 1; value = (uint8_t)(value >> 1 | (z->F & FlagCarry) << 7); break;
    case 4: carry = value >> 7; value = (uint8_t)(value << 1); break;
    case 5: carry = value & 1; value = (uint8_t)(value >> 1 | (value & 0x80)); break;
    case 6: carry = value >> 7; value = (uint8_t)(value << 1 | 1); break;
    default: carry = value & 1; value >>= 1; break;
    }
    z->F = (uint8_t)(signFlags(value) | hasEvenBits(value) | carry);
    return value;
}

// The four turns of A alone leave more flags as they are.
static void turnA(Processor *z, int operation) {
    uint8_t kept = z->F & (FlagSign | FlagZero | FlagOverflow);
    z->A = turnBits(z, operation, z->A);
    z->F = (uint8_t)(kept | (z->A & HIDDEN_FLAGS) | (z->F & FlagCarry));
}

static void adjustDecimal(Processor *z) {
    uint8_t before = z->A, correction = 0, carry = z->F & FlagCarry;
    if (z->F & FlagHalf || (before & 15) > 9) correction = 6;
    if (carry || before > 0x99) { correction |= 0x60; carry = FlagCarry; }
    z->A = (uint8_t)(z->F & FlagSubtract ? before - correction : before + correction);
    z->F = (uint8_t)((z->F & FlagSubtract) | signFlags(z->A) | hasEvenBits(z->A) | ((before ^ z->A) & FlagHalf) | carry);
}

static int isTrue(const Processor *z, int condition) {
    static const uint8_t flags[4] = { FlagZero, FlagCarry, FlagOverflow, FlagSign };
    return ((z->F & flags[condition >> 1]) != 0) == (condition & 1);
}

static void jumpBy(Processor *z, int8_t distance) { z->programCounter = z->hiddenAddress = (uint16_t)(z->programCounter + distance); }
static void call(Processor *z, uint16_t address) { push(z, z->programCounter); z->programCounter = z->hiddenAddress = address; }

// MARK: Instructions after CB: turns, and single bits

static void runBits(Processor *z, uint16_t *index) {
    uint16_t place = 0;
    if (index) place = z->hiddenAddress = (uint16_t)(*index + (int8_t)nextByte(z));
    uint8_t code = nextByte(z);
    int group = code >> 6, middle = code >> 3 & 7, low = code & 7, isMemory = index || low == 6;
    if (!index) { refresh(z); place = pair(z, RegisterH); }
    uint8_t value = isMemory ? readByte(z, place) : z->registers[low];
    if (index) spend(z, group == 1 ? 16 : 19, group == 1 ? 12 : 16);
    else if (isMemory) spend(z, group == 1 ? 12 : 15, group == 1 ? 9 : 13);
    else spend(z, 8, group == 1 ? 6 : 7);
    if (group == 1) {
        uint8_t bit = (uint8_t)(value & 1 << middle);
        z->F = (uint8_t)((z->F & FlagCarry) | FlagHalf | (bit & FlagSign) | (bit ? 0 : FlagZero | FlagOverflow) | ((isMemory ? z->hiddenAddress >> 8 : value) & HIDDEN_FLAGS));
        return;
    }
    value = group == 0 ? turnBits(z, middle, value) : group == 2 ? (uint8_t)(value & ~(1 << middle)) : (uint8_t)(value | 1 << middle);
    if (isMemory) writeByte(z, place, value);
    if (low != 6) z->registers[low] = value;    // with an index register both get it
}

// MARK: Instructions after ED: blocks, ports and the rest

static void moveBlock(Processor *z, int step, int repeats) {
    uint8_t value = readByte(z, pair(z, RegisterH));
    writeByte(z, pair(z, RegisterD), value);
    setPair(z, RegisterH, (uint16_t)(pair(z, RegisterH) + step));
    setPair(z, RegisterD, (uint16_t)(pair(z, RegisterD) + step));
    uint16_t left = (uint16_t)(pair(z, RegisterB) - 1);
    setPair(z, RegisterB, left);
    uint8_t shown = (uint8_t)(value + z->A);
    z->F = (uint8_t)((z->F & (FlagSign | FlagZero | FlagCarry)) | (left ? FlagOverflow : 0) | (shown & FlagThree) | (shown << 4 & FlagFive));
    if (repeats && left) { z->programCounter = (uint16_t)(z->programCounter - 2); z->hiddenAddress = (uint16_t)(z->programCounter + 1); spend(z, 5, 2); }
}

static void searchBlock(Processor *z, int step, int repeats) {
    uint8_t value = readByte(z, pair(z, RegisterH)), result = (uint8_t)(z->A - value), half = (z->A ^ value ^ result) & FlagHalf, shown = (uint8_t)(result - (half ? 1 : 0));
    setPair(z, RegisterH, (uint16_t)(pair(z, RegisterH) + step));
    uint16_t left = (uint16_t)(pair(z, RegisterB) - 1);
    setPair(z, RegisterB, left);
    z->hiddenAddress = (uint16_t)(z->hiddenAddress + step);
    z->F = (uint8_t)((z->F & FlagCarry) | FlagSubtract | (result & FlagSign) | (result ? 0 : FlagZero) | half | (left ? FlagOverflow : 0) | (shown & FlagThree) | (shown << 4 & FlagFive));
    if (repeats && left && result) { z->programCounter = (uint16_t)(z->programCounter - 2); z->hiddenAddress = (uint16_t)(z->programCounter + 1); spend(z, 5, 2); }
}

static void movePortBlock(Processor *z, int step, int repeats, int isOutput) {
    uint8_t value;
    int sum;
    if (isOutput) {
        value = readByte(z, pair(z, RegisterH));
        z->B--;
        z->hiddenAddress = (uint16_t)(pair(z, RegisterB) + step);
        z->writePort(z->board, pair(z, RegisterB), value);
        setPair(z, RegisterH, (uint16_t)(pair(z, RegisterH) + step));
        sum = value + z->registers[RegisterL];
    } else {
        value = z->readPort(z->board, pair(z, RegisterB));
        z->hiddenAddress = (uint16_t)(pair(z, RegisterB) + step);
        z->B--;
        writeByte(z, pair(z, RegisterH), value);
        setPair(z, RegisterH, (uint16_t)(pair(z, RegisterH) + step));
        sum = value + ((z->C + step) & 255);
    }
    z->F = (uint8_t)(signFlags(z->B) | (value >> 6 & FlagSubtract) | (sum > 255 ? FlagHalf | FlagCarry : 0) | hasEvenBits((uint8_t)((sum & 7) ^ z->B)));
    if (repeats && z->B) { z->programCounter = (uint16_t)(z->programCounter - 2); spend(z, 5, 2); }
}

static void turnDigits(Processor *z, int goesLeft) {
    uint16_t place = pair(z, RegisterH);
    uint8_t value = readByte(z, place), digit = z->A & 15;
    writeByte(z, place, goesLeft ? (uint8_t)(value << 4 | digit) : (uint8_t)(value >> 4 | digit << 4));
    z->A = (uint8_t)((z->A & 0xF0) | (goesLeft ? value >> 4 : value & 15));
    z->F = (uint8_t)((z->F & FlagCarry) | signFlags(z->A) | hasEvenBits(z->A));
    z->hiddenAddress = (uint16_t)(place + 1);
}

// What only the Z180 has; 0 if this is not of it.
static int runLater(Processor *z, uint8_t code) {
    int group = code >> 6, middle = code >> 3 & 7, low = code & 7;
    if (group == 0 && low <= 1) {               // ports 0 to 255, whatever B is
        uint8_t port = nextByte(z);
        if (low == 1) z->writePort(z->board, port, middle == 6 ? 0 : z->registers[middle]);
        else {
            uint8_t value = z->readPort(z->board, port);
            if (middle != 6) z->registers[middle] = value;
            z->F = (uint8_t)((z->F & FlagCarry) | signFlags(value) | hasEvenBits(value));
        }
        z->cycles -= 12 + low;
    } else if ((group == 0 && low == 4) || code == 0x64 || code == 0x74) {      // what A and it, or a port and it, have in common
        uint8_t value = group ? nextByte(z) : middle == 6 ? readByte(z, pair(z, RegisterH)) : z->registers[middle];
        value &= code == 0x74 ? z->readPort(z->board, z->C) : z->A;
        z->F = (uint8_t)(signFlags(value) | hasEvenBits(value) | FlagHalf);
        z->cycles -= code == 0x74 ? 12 : group ? 9 : middle == 6 ? 10 : 7;
    } else if (group == 1 && low == 4 && middle & 1) {      // the halves of a pair times each other
        uint16_t value = readWide(z, middle >> 1, NULL);
        writeWide(z, middle >> 1, NULL, (uint16_t)((value >> 8) * (value & 255)));
        z->cycles -= 17;
    } else if (code == 0x76) { z->isHalted = 1; z->cycles -= 8; }
    else if (group == 2 && low == 3 && middle < 4) {        // bytes to ports one after another
        int step = middle & 1 ? -1 : 1;
        uint8_t value = readByte(z, pair(z, RegisterH));
        z->writePort(z->board, z->C, value);
        setPair(z, RegisterH, (uint16_t)(pair(z, RegisterH) + step));
        z->C = (uint8_t)(z->C + step);
        z->B = decrease(z, z->B);
        z->F = (uint8_t)((z->F & ~FlagSubtract) | (value >> 6 & FlagSubtract));
        z->cycles -= 14;
        if (middle >= 2 && z->B) { z->programCounter = (uint16_t)(z->programCounter - 2); z->cycles -= 2; }
    } else return 0;
    return 1;
}

static void runExtended(Processor *z) {
    uint8_t code = nextByte(z);
    int group = code >> 6, middle = code >> 3 & 7, low = code & 7;
    refresh(z);
    if (z->isZ180 && runLater(z, code)) return;
    if (group == 2 && middle >= 4 && low <= 3) {
        int step = middle & 1 ? -1 : 1, repeats = middle >= 6;
        spend(z, 16, 12);
        if (low == 0) moveBlock(z, step, repeats); else if (low == 1) searchBlock(z, step, repeats); else movePortBlock(z, step, repeats, low == 3);
        return;
    }
    if (group != 1) { spend(z, 8, 6); return; }
    switch (low) {
    case 0: {
        uint8_t value = z->readPort(z->board, pair(z, RegisterB));
        z->hiddenAddress = (uint16_t)(pair(z, RegisterB) + 1);
        if (middle != 6) z->registers[middle] = value;
        z->F = (uint8_t)((z->F & FlagCarry) | signFlags(value) | hasEvenBits(value));
        spend(z, 12, 9);
        break;
    }
    case 1:
        z->writePort(z->board, pair(z, RegisterB), middle == 6 ? 0 : z->registers[middle]);
        z->hiddenAddress = (uint16_t)(pair(z, RegisterB) + 1);
        spend(z, 12, 10);
        break;
    case 2: addWideWithCarry(z, readWide(z, middle >> 1, NULL), !(middle & 1)); spend(z, 15, 10); break;
    case 3: {
        uint16_t place = nextPair(z);
        if (middle & 1) writeWide(z, middle >> 1, NULL, readPair(z, place)); else writePair(z, place, readWide(z, middle >> 1, NULL));
        z->hiddenAddress = (uint16_t)(place + 1);
        spend(z, 20, middle & 1 ? 18 : 19);
        break;
    }
    case 4: { uint8_t value = z->A; z->A = 0; z->A = subtractFromA(z, value, 0); spend(z, 8, 6); break; }
    case 5: z->takesInterrupts = z->keepsInterrupts; z->programCounter = z->hiddenAddress = pull(z); spend(z, 14, 12); break;
    case 6: { static const uint8_t modes[4] = { 0, 0, 1, 2 }; z->interruptMode = modes[middle & 3]; spend(z, 8, 6); break; }
    default:
        if (middle == 0) z->interruptPage = z->A;
        else if (middle == 1) z->refreshCount = z->A;
        else if (middle <= 3) {
            z->A = middle == 2 ? z->interruptPage : z->refreshCount;
            z->F = (uint8_t)((z->F & FlagCarry) | signFlags(z->A) | (z->keepsInterrupts ? FlagOverflow : 0));
        } else if (middle <= 5) turnDigits(z, middle == 5);
        spend(z, middle <= 3 ? 9 : middle <= 5 ? 18 : 8, middle == 4 || middle == 5 ? 16 : 6);
        break;
    }
}

// MARK: All others

static void exchange(uint8_t *left, uint8_t *right, int count) { while (count--) { uint8_t kept = left[count]; left[count] = right[count]; right[count] = kept; } }

static void runInstruction(Processor *z, uint8_t code, uint16_t *index) {
    int group = code >> 6, middle = code >> 3 & 7, low = code & 7;
    spend(z, plainCycles[code], plainLaterCycles[code]);
    if (group == 1) {
        if (code == 0x76) z->isHalted = 1;
        // Beside memory H and L are themselves, whatever the prefix.
        else if (low == 6) z->registers[middle] = readByte(z, placeOfMemory(z, index));
        else if (middle == 6) { uint16_t place = placeOfMemory(z, index); writeByte(z, place, z->registers[low]); }
        else writeNarrow(z, middle, index, readNarrow(z, low, index));
        return;
    }
    if (group == 2) { calculate(z, middle, low == 6 ? readByte(z, placeOfMemory(z, index)) : readNarrow(z, low, index)); return; }
    if (group == 0) switch (low) {
    case 0:
        if (middle == 0) break;
        if (middle == 1) { exchange(z->registers + RegisterF, z->otherRegisters + RegisterF, 2); break; }
        {
            int8_t distance = (int8_t)nextByte(z);
            if (middle == 2 ? --z->B != 0 : middle == 3 || isTrue(z, middle - 4)) { jumpBy(z, distance); if (middle != 3) spend(z, 5, 2); }
        }
        break;
    case 1:
        if (middle & 1) writeBase(z, index, addWide(z, readBase(z, index), readWide(z, middle >> 1, index)));
        else writeWide(z, middle >> 1, index, nextPair(z));
        break;
    case 2: {
        uint16_t place = middle < 4 ? pair(z, middle >> 1 ? RegisterD : RegisterB) : nextPair(z);
        if (middle == 4) { writePair(z, place, readBase(z, index)); z->hiddenAddress = (uint16_t)(place + 1); }
        else if (middle == 5) { writeBase(z, index, readPair(z, place)); z->hiddenAddress = (uint16_t)(place + 1); }
        else if (middle & 1) { z->A = readByte(z, place); z->hiddenAddress = (uint16_t)(place + 1); }
        else { writeByte(z, place, z->A); z->hiddenAddress = (uint16_t)(((place + 1) & 255) | z->A << 8); }
        break;
    }
    case 3: writeWide(z, middle >> 1, index, (uint16_t)(readWide(z, middle >> 1, index) + (middle & 1 ? -1 : 1))); break;
    case 4: case 5:
        if (middle == 6) { uint16_t place = placeOfMemory(z, index); uint8_t value = readByte(z, place); writeByte(z, place, low == 4 ? increase(z, value) : decrease(z, value)); }
        else { uint8_t value = readNarrow(z, middle, index); writeNarrow(z, middle, index, low == 4 ? increase(z, value) : decrease(z, value)); }
        break;
    case 6:
        if (middle == 6) { uint16_t place = placeOfMemory(z, index); if (index) spend(z, -3, -2); uint8_t value = nextByte(z); writeByte(z, place, value); }
        else writeNarrow(z, middle, index, nextByte(z));
        break;
    default:
        if (middle < 4) turnA(z, middle);
        else if (middle == 4) adjustDecimal(z);
        else if (middle == 5) { z->A = (uint8_t)~z->A; z->F = (uint8_t)((z->F & (FlagSign | FlagZero | FlagOverflow | FlagCarry)) | FlagHalf | FlagSubtract | (z->A & HIDDEN_FLAGS)); }
        else {
            uint8_t carry = z->F & FlagCarry;
            z->F = (uint8_t)((z->F & (FlagSign | FlagZero | FlagOverflow)) | (z->A & HIDDEN_FLAGS) | (middle == 6 ? FlagCarry : carry ? FlagHalf : FlagCarry));
        }
        break;
    }
    else switch (low) {
    case 0: if (isTrue(z, middle)) { z->programCounter = z->hiddenAddress = pull(z); spend(z, 6, 5); } break;
    case 1:
        if (!(middle & 1)) {
            uint16_t value = pull(z);
            if (middle == 6) { z->A = (uint8_t)(value >> 8); z->F = (uint8_t)value; } else writeWide(z, middle >> 1, index, value);
        } else if (middle == 1) z->programCounter = z->hiddenAddress = pull(z);
        else if (middle == 3) exchange(z->registers, z->otherRegisters, 6);
        else if (middle == 5) z->programCounter = readBase(z, index);
        else z->stackPointer = readBase(z, index);
        break;
    case 2: { uint16_t place = nextPair(z); z->hiddenAddress = place; if (isTrue(z, middle)) z->programCounter = place; break; }
    case 3:
        switch (middle) {
        case 0: z->programCounter = z->hiddenAddress = nextPair(z); break;
        case 2: { uint8_t port = nextByte(z); z->writePort(z->board, (uint16_t)(z->A << 8 | port), z->A); z->hiddenAddress = (uint16_t)(((port + 1) & 255) | z->A << 8); break; }
        case 3: { uint16_t port = (uint16_t)(z->A << 8 | nextByte(z)); z->A = z->readPort(z->board, port); z->hiddenAddress = (uint16_t)(port + 1); break; }
        case 4: { uint16_t value = readPair(z, z->stackPointer); writePair(z, z->stackPointer, readBase(z, index)); writeBase(z, index, value); z->hiddenAddress = value; break; }
        case 5: { uint8_t kept[2]; memcpy(kept, z->registers + RegisterD, 2); memcpy(z->registers + RegisterD, z->registers + RegisterH, 2); memcpy(z->registers + RegisterH, kept, 2); break; }
        case 6: z->takesInterrupts = z->keepsInterrupts = 0; break;
        default: z->takesInterrupts = z->keepsInterrupts = z->hasJustAllowedInterrupts = 1; break;
        }
        break;
    case 4: { uint16_t place = nextPair(z); z->hiddenAddress = place; if (isTrue(z, middle)) { call(z, place); spend(z, 7, 10); } break; }
    case 5:
        if (middle & 1) call(z, nextPair(z));   // the other three are prefixes
        else push(z, middle == 6 ? (uint16_t)(z->A << 8 | z->F) : readWide(z, middle >> 1, index));
        break;
    case 6: calculate(z, middle, nextByte(z)); break;
    default: call(z, (uint16_t)(middle * 8)); break;
    }
}

static void takeInterrupt(Processor *z) {
    z->isHalted = 0;
    refresh(z);
    if (z->hasUrgentInterrupt) {
        z->hasUrgentInterrupt = z->takesInterrupts = 0;
        call(z, 0x66);
        z->cycles -= 11;
        return;
    }
    int isInner = !z->interruptLine;
    if (z->endsInterruptWhenTaken) z->interruptLine = 0;
    z->takesInterrupts = z->keepsInterrupts = 0;
    if (isInner) { call(z, readPair(z, (uint16_t)(z->interruptPage << 8 | z->innerInterruptByte))); z->cycles -= 18; return; }
    if (z->interruptMode == 2) { call(z, readPair(z, (uint16_t)(z->interruptPage << 8 | z->interruptByte))); z->cycles -= 19; }
    else if (z->interruptMode == 1) { call(z, 0x38); z->cycles -= 13; }
    else { z->cycles -= 2; runInstruction(z, z->interruptByte, NULL); }     // the board says an instruction
}

void runProcessor(Processor *z, int cycles) {
    z->cycles += cycles;
    while (z->cycles > 0) {
        if (z->hasUrgentInterrupt || ((z->interruptLine || z->hasInnerInterrupt) && z->takesInterrupts && !z->hasJustAllowedInterrupts)) { takeInterrupt(z); continue; }
        z->hasJustAllowedInterrupts = 0;
        if (z->isHalted) {
            // Nothing happens before the board does something, which it cannot do in the middle of this.
            if (!((z->interruptLine || z->hasInnerInterrupt) && z->takesInterrupts)) z->cycles = 0;
            continue;
        }
        uint16_t *index = NULL;
        uint8_t code = nextByte(z);
        refresh(z);
        while (code == 0xDD || code == 0xFD) { index = code == 0xDD ? &z->indexX : &z->indexY; spend(z, 4, 3); code = nextByte(z); }
        if (code == 0xCB) runBits(z, index); else if (code == 0xED) runExtended(z); else runInstruction(z, code, index);
    }
}

void resetProcessor(Processor *z) {
    memset(z->registers, 0xFF, sizeof z->registers);
    memset(z->otherRegisters, 0xFF, sizeof z->otherRegisters);
    z->indexX = z->indexY = z->stackPointer = 0xFFFF;
    z->programCounter = z->hiddenAddress = 0;
    z->interruptPage = z->refreshCount = z->interruptMode = 0;
    z->takesInterrupts = z->keepsInterrupts = z->hasJustAllowedInterrupts = z->isHalted = 0;
    z->interruptLine = z->hasInnerInterrupt = z->hasUrgentInterrupt = 0;
    z->cycles = 0;
}
