#include <math.h>
#include <stddef.h>
#include "Vu.h"

#define FT (code >> 16 & 31)
#define FS (code >> 11 & 31)
#define FD (code >> 6 & 31)
#define IT (code >> 16 & 15)
#define IS (code >> 11 & 15)
#define ID (code >> 6 & 15)
#define PARTS (code >> 21 & 15)                 // 8 x, 4 y, 2 z, 1 w
#define HAS(part) (PARTS << (part) & 8)
#define EACH_PART for (int n = 0; n < 4; n++) if (HAS(n))
#define FROM (code >> 21 & 3)
#define TO (code >> 23 & 3)

double vuRoot(double value) { return sqrt(value); }

void vuReset(Vu *vu) {
    memset(vu->f, 0, sizeof vu->f); memset(vu->i, 0, sizeof vu->i); memset(vu->ready, 0, sizeof vu->ready);
    memset(&vu->accumulator, 0, sizeof vu->accumulator);
    vu->f[0].w[3] = 0x3F800000;
    vu->mac = vu->status = vu->clip = vu->q = vu->p = vu->immediate = vu->start = vu->breaks = 0;
    vu->random = 0x3F800000;
    vu->pc = vu->top = vu->itop = 0; vu->isRunning = vu->branchAt = 0;
    vu->cycle = 1; vu->qAt = vu->pAt = 0; vu->laterCount = vu->firstLater = 0; vu->seenMac = vu->seenStatus = vu->seenClip = 0;
    vu->changed = 0;
}

uint32_t vuControl(const Vu *vu, int number) {
    if (number < 16) return vu->i[number];
    switch (number) {
    case 16: return vu->status;
    case 17: return vu->mac;
    case 18: return vu->clip;
    case 20: return vu->random & 0x7FFFFF;
    case 21: return vu->immediate;
    case 22: return vu->q;
    case 26: return vu->pc / 8;
    case 27: return vu->start;
    case 28: return vu->breaks;
    case 29: return 0;                          // both have always finished
    }
    return 0;
}
void vuSetControl(Vu *vu, int number, uint32_t value) {
    if (number < 16) { if (number) vu->i[number] = (uint16_t)value; return; }
    switch (number) {
    case 16: vu->status = (vu->status & 0x3F) | (value & 0xFC0); break;
    case 18: vu->clip = value & 0xFFFFFF; break;
    case 20: vu->random = 0x3F800000 | (value & 0x7FFFFF); break;
    case 21: vu->immediate = value; break;
    case 22: vu->q = value; break;
    case 27: vu->start = value & 0xFFFF; break;
    case 28:
        vu->breaks = value & 0xC0C;
        if (value & 2) vuReset(vu);
        if (value & 0x200 && vu->other) { if (vu->settle) vu->settle(vu->context); vuReset(vu->other); }
        break;
    case 31: if (vu->settle) vu->settle(vu->context); if (vu->other) vuStart(vu->other, value & 0x7FF); break;
    }
}

// MARK: - Calculating

static uint32_t note(uint32_t *flags, int part, float value) {
    uint32_t bits, power, bit = 8u >> part;
    memcpy(&bits, &value, 4);
    power = bits & 0x7F800000u;
    if (bits & 0x80000000u) *flags |= bit << 4;
    if (power == 0x7F800000u) { *flags |= bit << 12; return (bits & 0x80000000u) | 0x7F7FFFFFu; }
    if (!power) { *flags |= bit | (bits << 1 ? bit << 8 : 0); return bits & 0x80000000u; }
    return bits;
}
static void setFlags(Vu *vu, uint32_t mac) {
    uint32_t now = (mac & 0xF ? 1 : 0) | (mac & 0xF0 ? 2 : 0) | (mac & 0xF00 ? 4 : 0) | (mac & 0xF000 ? 8 : 0);
    vu->mac = mac;
    vu->status = (vu->status & 0xFF0) | now | now << 6;
}

enum { Add, Subtract, MultiplyAdd, MultiplySubtract, Most, Least, Multiply };
static void calculate(Vu *vu, uint32_t code, int what, const uint32_t other[4], int step, Quad *to) {
    const Quad *from = &vu->f[FS];
    Quad result = *to;
    uint32_t flags = 0;
    EACH_PART {
        uint32_t second = other[n * step];
        if (what == Most) { result.w[n] = vuMost(from->w[n], second); continue; }
        if (what == Least) { result.w[n] = vuLeast(from->w[n], second); continue; }
        float a = ps2Float(from->w[n]), b = ps2Float(second), value;
        switch (what) {
        case Add: value = a + b; break;
        case Subtract: value = a - b; break;
        case Multiply: value = a * b; break;
        case MultiplyAdd: value = ps2Float(vu->accumulator.w[n]) + ps2Float(ps2Bits(a * b)); break;
        default: value = ps2Float(vu->accumulator.w[n]) - ps2Float(ps2Bits(a * b)); break;
        }
        result.w[n] = note(&flags, n, value);
    }
    if (what != Most && what != Least) setFlags(vu, flags);
    if (to != &vu->f[0]) *to = result;
}

static int upper(Vu *vu, uint32_t code) {
    static const uint8_t broadcasts[7] = { Add, Subtract, MultiplyAdd, MultiplySubtract, Most, Least, Multiply };
    static const uint8_t others[] = { Add, MultiplyAdd, Add, MultiplyAdd, Subtract, MultiplySubtract, Subtract, MultiplySubtract, Add, MultiplyAdd, Multiply, Most, Subtract, MultiplySubtract, 255, Least };
    uint32_t number = code & 63;
    Quad *to = &vu->f[FD];
    int isSpecial = number >= 0x3C;
    if (isSpecial) { number = (code >> 4 & 0x7C) | (code & 3); to = &vu->accumulator; }
    else if (number >= 0x30) return 0;
    const Quad *second = &vu->f[FT];
    if (isSpecial && number >= 0x10 && number < 0x18) { // to and from whole numbers
        static const float sizes[4] = { 1, 16, 4096, 32768 };
        Quad result = *second;
        EACH_PART result.w[n] = number < 0x14 ? ps2Bits((float)vu->f[FS].sw[n] / sizes[number & 3]) : (uint32_t)ps2Whole(vu->f[FS].w[n], sizes[number & 3]);
        if (FT) vu->f[FT] = result;
        return 1;
    }
    if (isSpecial && number == 0x1D) { EACH_PART if (FT) vu->f[FT].w[n] = vu->f[FS].w[n] & 0x7FFFFFFF; return 1; }
    if (isSpecial && number == 0x1F) {
        float most = ps2Float(vu->f[FT].w[3] & 0x7FFFFFFF);
        uint32_t now = 0;
        for (int n = 0; n < 3; n++) { float value = ps2Float(vu->f[FS].w[n]); if (value > most) now |= 1u << n * 2; if (value < -most) now |= 2u << n * 2; }
        vu->clip = (vu->clip << 6 | now) & 0xFFFFFF;
        return 1;
    }
    if (number < 0x1C) { calculate(vu, code, broadcasts[number >> 2], &second->w[number & 3], 0, to); return 1; }
    if (number == 0x1C) { calculate(vu, code, Multiply, &vu->q, 0, to); return 1; }
    if (number == 0x1E) { calculate(vu, code, Multiply, &vu->immediate, 0, to); return 1; }
    if (!isSpecial && number == 0x1D) { calculate(vu, code, Most, &vu->immediate, 0, to); return 1; }
    if (!isSpecial && number == 0x1F) { calculate(vu, code, Least, &vu->immediate, 0, to); return 1; }
    if (number == 0x2E) { // half of a cross product each
        static const uint8_t ones[3] = { 1, 2, 0 }, twos[3] = { 2, 0, 1 };
        Quad result = *to;
        uint32_t flags = 0;
        for (int n = 0; n < 3; n++) {
            float product = ps2Float(ps2Bits(ps2Float(vu->f[FS].w[ones[n]]) * ps2Float(vu->f[FT].w[twos[n]])));
            result.w[n] = note(&flags, n, isSpecial ? product : ps2Float(vu->accumulator.w[n]) - product);
        }
        setFlags(vu, flags);
        if (isSpecial || FD) *to = result;
        return 1;
    }
    if (isSpecial && number == 0x2F) return 1;
    if (number >= 0x30 || (isSpecial && number == 0x2B)) return 0;
    if (number < 0x28) calculate(vu, code, others[number - 0x20], number & 2 ? &vu->immediate : &vu->q, 0, to);
    else calculate(vu, code, others[number - 0x20], second->w, 1, to);
    return 1;
}

// MARK: - The second instruction

static Quad *placeOf(Vu *vu, uint32_t number) { // in 16 bytes
    if (!vu->isVu1 && number & 0x400 && vu->other) { // VU1's registers
        static Quad whole;
        if (vu->settle) vu->settle(vu->context);
        if (number & 0x20) { memset(&whole, 0, sizeof whole); whole.w[0] = vu->other->i[number & 15]; return &whole; }
        return &vu->other->f[number & 31];
    }
    return (Quad *)(void *)(vu->memory + (number * 16 & vu->memoryMask));
}
static void setWhole(Vu *vu, uint32_t number, uint32_t value) {
    if (!number) return;
    vu->changed = (int)number; vu->before = vu->i[number]; vu->changedAt = vu->cycle;
    vu->i[number] = (uint16_t)value;
}
// The same from memory or from flags: a jump behind that sees it, as it does not come out of a calculation.
static void setKnown(Vu *vu, uint32_t number, uint32_t value) { setWhole(vu, number, value); vu->changed = -1; }
static void loadParts(Vu *vu, uint32_t code, uint32_t place) { const Quad from = *placeOf(vu, place); if (FT) EACH_PART vu->f[FT].w[n] = from.w[n]; }
static void storeParts(Vu *vu, uint32_t code, uint32_t place) { Quad *to = placeOf(vu, place); EACH_PART to->w[n] = vu->f[FS].w[n]; }
static uint32_t loadWhole(Vu *vu, uint32_t code, uint32_t place) { const Quad *from = placeOf(vu, place); EACH_PART return from->h[n * 2]; return 0; }
static void storeWhole(Vu *vu, uint32_t code, uint32_t place) { Quad *to = placeOf(vu, place); EACH_PART to->w[n] = vu->i[IT]; }

static void divideNow(Vu *vu, uint32_t code, uint32_t number, uint64_t *takes) {
    float over = ps2Float(vu->f[FS].w[FROM]), under = ps2Float(vu->f[FT].w[TO]);
    uint32_t sign = (vu->f[FS].w[FROM] ^ vu->f[FT].w[TO]) & 0x80000000u, flags = 0;
    *takes = number == 0x3A ? 13 : 7;
    if (number == 0x38) {
        if (under == 0) { flags = over == 0 ? 0x10 : 0x20; vu->nextQ = sign | 0x7F7FFFFF; } else vu->nextQ = ps2Bits(over / under);
    } else {
        if (under < 0) { flags = 0x10; under = -under; }
        float root = (float)sqrt((double)under);
        if (number == 0x39) vu->nextQ = ps2Bits(root);
        else if (root == 0) { flags = over == 0 ? 0x10 : 0x20; vu->nextQ = sign | 0x7F7FFFFF; } else vu->nextQ = ps2Bits(over / root);
    }
    vu->status = (vu->status & ~0x30u) | flags | flags << 6;
}
static void elementary(Vu *vu, uint32_t code, uint32_t number, uint64_t *takes) {
    const Quad *s = &vu->f[FS];
    double x = (double)ps2Float(s->w[0]), y = (double)ps2Float(s->w[1]), z = (double)ps2Float(s->w[2]), w = (double)ps2Float(s->w[3]), one = (double)ps2Float(s->w[FROM]), value = 0;
    switch (number) {
    case 0x70: value = x * x + y * y + z * z; *takes = 11; break;
    case 0x71: value = x * x + y * y + z * z; value = value != 0 ? 1 / value : 0; *takes = 18; break;
    case 0x72: value = sqrt(x * x + y * y + z * z); *takes = 18; break;
    case 0x73: value = sqrt(x * x + y * y + z * z); value = value != 0 ? 1 / value : 0; *takes = 24; break;
    case 0x74: value = x != 0 ? atan2(y, x) : 0; *takes = 54; break;
    case 0x75: value = x != 0 ? atan2(z, x) : 0; *takes = 54; break;
    case 0x76: value = x + y + z + w; *takes = 12; break;
    case 0x78: value = sqrt(fabs(one)); *takes = 12; break;
    case 0x79: value = sqrt(fabs(one)); value = value != 0 ? 1 / value : 0; *takes = 18; break;
    case 0x7A: value = one != 0 ? 1 / one : 0; *takes = 12; break;
    case 0x7C: value = sin(one); *takes = 29; break;
    case 0x7D: value = atan(one); *takes = 54; break;
    default: value = exp(-one); *takes = 44; break;
    }
    vu->nextP = ps2Bits((float)value);
}

// Those that macros have too, numbers from 0x30 on.
static int special(Vu *vu, uint32_t code, uint32_t number) {
    uint64_t takes;
    switch (number) {
    case 0x30: { const Quad from = vu->f[FS]; if (FT) EACH_PART vu->f[FT].w[n] = from.w[n]; return 1; }
    case 0x31: { const Quad from = vu->f[FS]; if (FT) EACH_PART vu->f[FT].w[n] = from.w[(n + 1) & 3]; return 1; }
    case 0x34: { uint32_t place = vu->i[IS]; loadParts(vu, code, place); setWhole(vu, IS, place + 1); return 1; }
    case 0x35: { uint32_t place = vu->i[IT]; storeParts(vu, code, place); setWhole(vu, IT, place + 1); return 1; }
    case 0x36: setWhole(vu, IS, vu->i[IS] - 1u); loadParts(vu, code, vu->i[IS]); return 1;
    case 0x37: setWhole(vu, IT, vu->i[IT] - 1u); storeParts(vu, code, vu->i[IT]); return 1;
    case 0x38: case 0x39: case 0x3A: divideNow(vu, code, number, &takes); vu->qAt = vu->cycle + takes; return 1;
    case 0x3B: return 1;
    case 0x3C: setWhole(vu, IT, vu->f[FS].h[FROM * 2]); return 1;
    case 0x3D: if (FT) EACH_PART vu->f[FT].sw[n] = (int16_t)vu->i[IS]; return 1;
    case 0x3E: setKnown(vu, IT, loadWhole(vu, code, vu->i[IS])); return 1;
    case 0x3F: storeWhole(vu, code, vu->i[IS]); return 1;
    case 0x40: vu->random = 0x3F800000 | ((vu->random << 1 | ((vu->random >> 4 ^ vu->random >> 22) & 1)) & 0x7FFFFF); if (FT) EACH_PART vu->f[FT].w[n] = vu->random; return 1;
    case 0x41: if (FT) EACH_PART vu->f[FT].w[n] = vu->random; return 1;
    case 0x42: vu->random = 0x3F800000 | (vu->f[FS].w[FROM] & 0x7FFFFF); return 1;
    case 0x43: vu->random = 0x3F800000 | ((vu->random ^ vu->f[FS].w[FROM]) & 0x7FFFFF); return 1;
    }
    return 0;
}
static int wholes(Vu *vu, uint32_t code) {
    switch (code & 63) {
    case 0x30: setWhole(vu, ID, vu->i[IS] + (uint32_t)vu->i[IT]); return 1;
    case 0x31: setWhole(vu, ID, vu->i[IS] - (uint32_t)vu->i[IT]); return 1;
    case 0x32: setWhole(vu, IT, vu->i[IS] + (uint32_t)((int32_t)(code << 21) >> 27)); return 1;
    case 0x34: setWhole(vu, ID, vu->i[IS] & vu->i[IT]); return 1;
    case 0x35: setWhole(vu, ID, vu->i[IS] | vu->i[IT]); return 1;
    }
    return 0;
}

int vuMacro(Vu *vu, uint32_t code) {
    uint32_t number = code & 63, index = (code >> 4 & 0x7C) | (code & 3);
    if (number < 0x30 || (number >= 0x3C && index < 0x30)) return upper(vu, code);
    if (number < 0x3C) return wholes(vu, code);
    if (!special(vu, code, index)) return 0;
    if (index >= 0x38 && index <= 0x3A) { vu->q = vu->nextQ; vu->qAt = 0; }
    return 1;
}

// MARK: - Programs

static void showFlags(Vu *vu) {
    while (vu->laterCount && vu->later[vu->firstLater].at <= vu->cycle) {
        vu->seenMac = vu->later[vu->firstLater].mac; vu->seenStatus = vu->later[vu->firstLater].status; vu->seenClip = vu->later[vu->firstLater].clip;
        vu->firstLater = (vu->firstLater + 1) & 7; vu->laterCount--;
    }
}
static void branch(Vu *vu, uint32_t to) { vu->branchAt = 2; vu->branchTo = to & vu->programMask; }
static uint32_t asked(const Vu *vu, uint32_t number) { return vu->changed == (int)number && vu->changedAt + 1 >= vu->cycle ? vu->before : vu->i[number]; }

static int lower(Vu *vu, uint32_t code, uint32_t at) {
    int32_t offset = (int32_t)(code << 21) >> 21;
    uint32_t long15 = (code & 0x7FF) | (code >> 10 & 0x7800), next = at + 8 + (uint32_t)(offset * 8), flags12 = (code & 0x7FF) | (code >> 10 & 0x800);
    switch (code >> 25) {
    case 0x00: loadParts(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF); return 1;
    case 0x01: storeParts(vu, code, (uint32_t)(vu->i[IT] + offset) & 0xFFFF); return 1;
    case 0x04: setKnown(vu, IT, loadWhole(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF)); return 1;
    case 0x05: storeWhole(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF); return 1;
    case 0x08: setWhole(vu, IT, vu->i[IS] + long15); return 1;
    case 0x09: setWhole(vu, IT, vu->i[IS] - long15); return 1;
    case 0x10: setKnown(vu, 1, vu->seenClip == (code & 0xFFFFFF)); return 1;
    case 0x11: vu->clip = vu->seenClip = code & 0xFFFFFF; vu->laterCount = 0; return 1;
    case 0x12: setKnown(vu, 1, (vu->seenClip & code & 0xFFFFFF) != 0); return 1;
    case 0x13: setKnown(vu, 1, ((vu->seenClip | code) & 0xFFFFFF) == 0xFFFFFF); return 1;
    case 0x14: setKnown(vu, IT, vu->seenStatus == flags12); return 1;
    case 0x15: vu->status = (vu->status & 0x3F) | (flags12 & 0xFC0); vu->seenStatus = (vu->seenStatus & 0x3F) | (flags12 & 0xFC0); return 1;
    case 0x16: setKnown(vu, IT, vu->seenStatus & flags12); return 1;
    case 0x17: setKnown(vu, IT, vu->seenStatus | flags12); return 1;
    case 0x18: setKnown(vu, IT, vu->seenMac == vu->i[IS]); return 1;
    case 0x1A: setKnown(vu, IT, vu->seenMac & vu->i[IS]); return 1;
    case 0x1B: setKnown(vu, IT, vu->seenMac | vu->i[IS]); return 1;
    case 0x1C: setKnown(vu, IT, vu->seenClip & 0xFFF); return 1;
    case 0x20: branch(vu, next); return 1;
    case 0x21: setWhole(vu, IT, at / 8 + 2); branch(vu, next); return 1;
    case 0x24: branch(vu, asked(vu, IS) * 8u); return 1;
    case 0x25: { uint32_t to = asked(vu, IS) * 8u; setWhole(vu, IT, at / 8 + 2); branch(vu, to); return 1; }
    case 0x28: if ((asked(vu, IS) & 0xFFFF) == (asked(vu, IT) & 0xFFFF)) branch(vu, next); return 1;
    case 0x29: if ((asked(vu, IS) & 0xFFFF) != (asked(vu, IT) & 0xFFFF)) branch(vu, next); return 1;
    case 0x2C: if ((int16_t)asked(vu, IS) < 0) branch(vu, next); return 1;
    case 0x2D: if ((int16_t)asked(vu, IS) > 0) branch(vu, next); return 1;
    case 0x2E: if ((int16_t)asked(vu, IS) <= 0) branch(vu, next); return 1;
    case 0x2F: if ((int16_t)asked(vu, IS) >= 0) branch(vu, next); return 1;
    case 0x40: {
        uint32_t number = (code >> 4 & 0x7C) | (code & 3);
        if ((code & 63) < 0x3C) return wholes(vu, code);
        switch (number) {
        case 0x64: if (FT) EACH_PART vu->f[FT].w[n] = vu->p; return 1;
        case 0x68: setWhole(vu, IT, vu->top); return 1;
        case 0x69: setWhole(vu, IT, vu->itop); return 1;
        case 0x6C: if (vu->kick) vu->kick(vu->context, vu->i[IS] * 16u & vu->memoryMask); return 1;
        case 0x7B: return 1;
        }
        if (number >= 0x70 && number <= 0x7E && number != 0x77) { uint64_t takes; elementary(vu, code, number, &takes); vu->pAt = vu->cycle + takes; return 1; }
        return special(vu, code, number);
    } }
    return 0;
}
// Programs are looked at once: what each pair of instructions does is kept, and it holds as long as the same two are there.
typedef int32_t Whole4 __attribute__((vector_size(16)));
typedef float Float4 __attribute__((vector_size(16)));
enum { DoesNothing, DoesAdd, DoesSubtract, DoesMultiply, DoesMultiplyAdd, DoesMultiplySubtract, DoesMost, DoesLeast, DoesOther };
enum { LowNothing, LowLoad, LowStore, LowLoadOn, LowStoreOn, LowMove, LowTurn, LowAdd, LowOther };
typedef struct {
    Whole4 mask, lowMask;
    uint32_t codes[2];
    int32_t number;                             // of the second one: how far it is to its place, or what it adds
    uint16_t second;                            // where the second factor is, in the structure
    uint8_t isKnown, does, low, isSame, toSum, hasFlags, from, to, written, writtenLow, lowFrom, lowTo, whole, parts, lowParts, waitsQ, waitsP, isLast, isNumber, waitCount;
    struct { uint8_t number, parts; } waits[4];
} Pair;
static Pair pairs[2][2048];

static void waitFor(Pair *pair, uint32_t number, uint32_t parts) { if (number) { pair->waits[pair->waitCount].number = (uint8_t)number; pair->waits[pair->waitCount++].parts = (uint8_t)parts; } }
// What it waits for, and which register of floats it writes: 0, none.
static uint32_t prepareLower(Pair *pair, uint32_t code) {
    uint32_t group = code >> 25, number = (code >> 4 & 0x7C) | (code & 3);
    if (group == 0x00) return FT;
    if (group == 0x01) { waitFor(pair, FS, PARTS); return 0; }
    if (group != 0x40 || (code & 63) < 0x3C) return 0;
    switch (number) {
    case 0x30: waitFor(pair, FS, PARTS); return FT;
    case 0x31: waitFor(pair, FS, 15); return FT;
    case 0x34: case 0x36: case 0x3D: case 0x40: case 0x41: case 0x64: return FT;
    case 0x35: case 0x37: waitFor(pair, FS, PARTS); return 0;
    case 0x38: case 0x39: case 0x3A:
        if (number != 0x39) waitFor(pair, FS, 8u >> FROM);
        waitFor(pair, FT, 8u >> TO);
        pair->waitsQ = 1;
        return 0;
    case 0x3B: pair->waitsQ = 1; return 0;
    case 0x3C: case 0x42: case 0x43: waitFor(pair, FS, 8u >> FROM); return 0;
    case 0x7B: pair->waitsP = 1; return 0;
    }
    if (number >= 0x70) { waitFor(pair, FS, number < 0x78 ? 15 : 8u >> FROM); pair->waitsP = 1; }
    return 0;
}
static uint32_t prepareUpper(Pair *pair, uint32_t code) {
    uint32_t number = code & 63, isSpecial = number >= 0x3C;
    if (isSpecial) number = (code >> 4 & 0x7C) | (code & 3);
    if (isSpecial && number >= 0x2F) return 0;
    if (isSpecial && number == 0x1F) { waitFor(pair, FS, 14); waitFor(pair, FT, 1); return 0; }
    waitFor(pair, FS, number == 0x2E ? 14 : PARTS);
    if (isSpecial && ((number >= 0x10 && number < 0x18) || number == 0x1D)) return FT;
    if (number < 0x1C) waitFor(pair, FT, 8u >> (number & 3)); else if (number >= 0x28) waitFor(pair, FT, number == 0x2E ? 14 : PARTS);
    return isSpecial ? 0 : FD;
}
static Whole4 maskOf(uint32_t code) { return (Whole4){ -(int32_t)(PARTS >> 3 & 1), -(int32_t)(PARTS >> 2 & 1), -(int32_t)(PARTS >> 1 & 1), -(int32_t)(PARTS & 1) }; }
static void learnUpper(Pair *pair, uint32_t code) {
    static const uint8_t broadcasts[7] = { DoesAdd, DoesSubtract, DoesMultiplyAdd, DoesMultiplySubtract, DoesMost, DoesLeast, DoesMultiply };
    static const uint8_t ones[4] = { DoesAdd, DoesMultiplyAdd, DoesSubtract, DoesMultiplySubtract };
    uint32_t number = code & 63, isSpecial = number >= 0x3C;
    if (isSpecial) number = (code >> 4 & 0x7C) | (code & 3);
    pair->does = DoesOther; pair->mask = maskOf(code); pair->parts = PARTS; pair->toSum = (uint8_t)isSpecial; pair->from = FS; pair->to = FD; pair->isSame = 1;
    // These say something about their result, or about more than that.
    pair->hasFlags = !(isSpecial && ((number >= 0x10 && number < 0x18) || number == 0x1D || number >= 0x2F));
    if (isSpecial && number == 0x2F) { pair->does = DoesNothing; return; }
    if (isSpecial && number >= 0x10 && number < 0x18) return;
    if (number < 0x1C) { pair->does = broadcasts[number >> 2]; pair->second = (uint16_t)(offsetof(Vu, f) + FT * 16 + (number & 3) * 4); }
    else if (number == 0x1C || number == 0x1E) { pair->does = DoesMultiply; pair->second = number == 0x1C ? offsetof(Vu, q) : offsetof(Vu, immediate); }
    else if (isSpecial && number < 0x20) return;
    else if (number < 0x20) { pair->does = number == 0x1D ? DoesMost : DoesLeast; pair->second = offsetof(Vu, immediate); }
    else if (number < 0x28) { pair->does = ones[(number & 1) | (number >> 1 & 2)]; pair->second = number & 2 ? offsetof(Vu, immediate) : offsetof(Vu, q); }
    else if (number < 0x30 && number != 0x2E && !(isSpecial && number == 0x2B)) {
        static const uint8_t wholes[8] = { DoesAdd, DoesMultiplyAdd, DoesMultiply, DoesMost, DoesSubtract, DoesMultiplySubtract, DoesOther, DoesLeast };
        pair->does = wholes[number - 0x28]; pair->second = (uint16_t)(offsetof(Vu, f) + FT * 16); pair->isSame = 0;
    }
    if (pair->does == DoesMost || pair->does == DoesLeast) pair->hasFlags = 0;
}
static void learnLower(Pair *pair, uint32_t code, int isVu1) {
    uint32_t group = code >> 25, number = (code >> 4 & 0x7C) | (code & 3);
    int32_t offset = (int32_t)(code << 21) >> 21;
    pair->low = LowOther; pair->lowMask = maskOf(code); pair->lowParts = PARTS; pair->number = offset;
    if (code == 0x8000033C) { pair->low = LowNothing; return; }
    if (group == 0x08 || group == 0x09) { pair->low = LowAdd; pair->lowTo = IT; pair->lowFrom = IS; pair->number = (int32_t)((code & 0x7FF) | (code >> 10 & 0x7800)); if (group == 0x09) pair->number = -pair->number; return; }
    if (group == 0x40 && (code & 63) >= 0x3C && (number == 0x30 || number == 0x31)) { pair->low = !FT ? LowNothing : number == 0x30 ? LowMove : LowTurn; pair->lowFrom = FS; pair->lowTo = FT; return; }
    if (!isVu1) return;                         // whose memory is all there is at its places
    if (group == 0x00) { pair->low = FT ? LowLoad : LowNothing; pair->whole = IS; pair->lowTo = FT; }
    else if (group == 0x01) { pair->low = LowStore; pair->whole = IT; pair->lowFrom = FS; }
    else if (group == 0x40 && (code & 63) >= 0x3C && number == 0x34 && FT) { pair->low = LowLoadOn; pair->whole = IS; pair->lowTo = FT; }
    else if (group == 0x40 && (code & 63) >= 0x3C && number == 0x35) { pair->low = LowStoreOn; pair->whole = IT; pair->lowFrom = FS; }
}
static void learn(Pair *pair, const uint32_t codes[2], int isVu1) {
    memset(pair, 0, sizeof *pair);
    pair->codes[0] = codes[0]; pair->codes[1] = codes[1]; pair->isKnown = 1;
    pair->isLast = codes[1] >> 30 & 1; pair->isNumber = codes[1] >> 31;
    pair->written = (uint8_t)prepareUpper(pair, codes[1]);
    learnUpper(pair, codes[1]);
    if (pair->isNumber) return;
    pair->writtenLow = (uint8_t)prepareLower(pair, codes[0]);
    learnLower(pair, codes[0], isVu1);
}

static inline Whole4 wholesAt(const void *place) { Whole4 value; memcpy(&value, place, 16); return value; }
static inline Whole4 chosen(Whole4 mask, Whole4 yes, Whole4 no) { return (yes & mask) | (no & ~mask); }
static inline Whole4 bounded(Whole4 bits) { // as ps2Float: neither infinity nor no number
    const Whole4 most = { 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF };
    Whole4 size = bits & 0x7FFFFFFF;
    return chosen(size > most, most, size) | (bits & (int32_t)0x80000000);
}
static inline uint32_t flagsOf(Whole4 bits, Whole4 mask) { // zeros and signs; the computer rounds so that nothing becomes too large, and has no smaller ones than there are
    const Whole4 zeros = { 8, 4, 2, 1 }, signs = { 128, 64, 32, 16 };
    Whole4 flags = ((((bits & 0x7FFFFFFF) == 0) & zeros) | ((bits < 0) & signs)) & mask;
#ifdef __aarch64__
    return (uint32_t)__builtin_reduce_add(flags);
#else
    return (uint32_t)(flags[0] + flags[1] + flags[2] + flags[3]);
#endif
}
static inline Whole4 inOrder(Whole4 bits) { return bits ^ (bits >> 31 & 0x7FFFFFFF); }
static void noteFlags(Vu *vu) {
    if (vu->laterCount == 8) { // the first of eight is long over
        vu->seenMac = vu->later[vu->firstLater].mac; vu->seenStatus = vu->later[vu->firstLater].status; vu->seenClip = vu->later[vu->firstLater].clip;
        vu->firstLater = (vu->firstLater + 1) & 7; vu->laterCount--;
    }
    uint32_t place = (vu->firstLater + vu->laterCount++) & 7;
    vu->later[place].at = vu->cycle + 4; vu->later[place].mac = vu->mac; vu->later[place].status = vu->status; vu->later[place].clip = vu->clip;
}

void vuStart(Vu *vu, uint32_t place) { vu->pc = place * 8 & vu->programMask; vu->isRunning = 1; vu->branchAt = 0; }

int vuRun(Vu *vu, uint64_t most) {
    if (!vu->isRunning) return 0;
    uint64_t before = ps2Round(), last = vu->cycle + most;
    int isEnding = 0;
    vu->seenMac = vu->mac; vu->seenStatus = vu->status; vu->seenClip = vu->clip; vu->laterCount = 0;
    while (vu->cycle < last || isEnding) {
        uint32_t at = vu->pc, codes[2];
        Pair *pair = &pairs[vu->isVu1][at / 8];
        memcpy(codes, vu->program + at, 8);
        if (!pair->isKnown || pair->codes[0] != codes[0] || pair->codes[1] != codes[1]) learn(pair, codes, vu->isVu1);
        vu->pc = (at + 8) & vu->programMask;
        uint64_t cycle = vu->cycle;
        for (uint32_t index = 0; index < pair->waitCount; index++) {
            uint32_t number = pair->waits[index].number;
            if (vu->ready[number] > cycle && vu->written[number] & pair->waits[index].parts) cycle = vu->ready[number];
        }
        if (pair->waitsQ && vu->qAt > cycle) cycle = vu->qAt;
        if (pair->waitsP && vu->pAt > cycle) cycle = vu->pAt;
        vu->cycle = cycle;
        if (vu->qAt && vu->qAt <= cycle) { vu->q = vu->nextQ; vu->qAt = 0; }
        if (vu->pAt && vu->pAt <= cycle) { vu->p = vu->nextP; vu->pAt = 0; }

        // Both see what was there before; where both write the same, the first one counts.
        Whole4 made = { 0, 0, 0, 0 };
        if (pair->does == DoesOther) {
            const Quad old = vu->f[pair->written];
            if (!upper(vu, codes[1])) vu->unknown = "a VU's calculation";
            made = wholesAt(&vu->f[pair->written]);
            if (pair->written) vu->f[pair->written] = old;
        } else if (pair->does) {
            Whole4 one = wholesAt(&vu->f[pair->from]), two, result;
            const uint8_t *second = (const uint8_t *)vu + pair->second;
            if (pair->isSame) { int32_t value; memcpy(&value, second, 4); two = (Whole4){ value, value, value, value }; } else two = wholesAt(second);
            if (pair->does == DoesMost) result = chosen(inOrder(one) > inOrder(two), one, two);
            else if (pair->does == DoesLeast) result = chosen(inOrder(one) > inOrder(two), two, one);
            else {
                Float4 a = (Float4)bounded(one), b = (Float4)bounded(two), sum = (Float4)wholesAt(&vu->accumulator), value;
                switch (pair->does) {
                case DoesAdd: value = a + b; break;
                case DoesSubtract: value = a - b; break;
                case DoesMultiply: value = a * b; break;
                case DoesMultiplyAdd: value = a * b; value = sum + value; break;
                default: value = a * b; value = sum - value; break;
                }
                result = bounded((Whole4)value);
                setFlags(vu, flagsOf(result, pair->mask));
            }
            if (pair->toSum) { result = chosen(pair->mask, result, wholesAt(&vu->accumulator)); memcpy(&vu->accumulator, &result, 16); }
            else made = chosen(pair->mask, result, wholesAt(&vu->f[pair->to]));
        }
        if (pair->hasFlags) noteFlags(vu);
        switch (pair->low) {
        case LowNothing: break;
        case LowLoad: case LowLoadOn: {
            uint32_t place = vu->i[pair->whole] + (pair->low == LowLoad ? (uint32_t)pair->number : 0);
            Whole4 value = chosen(pair->lowMask, wholesAt(vu->memory + (place * 16 & vu->memoryMask)), wholesAt(&vu->f[pair->lowTo]));
            memcpy(&vu->f[pair->lowTo], &value, 16);
            if (pair->low == LowLoadOn) setWhole(vu, pair->whole, place + 1);
            break;
        }
        case LowStore: case LowStoreOn: {
            uint32_t place = vu->i[pair->whole] + (pair->low == LowStore ? (uint32_t)pair->number : 0);
            uint8_t *to = vu->memory + (place * 16 & vu->memoryMask);
            Whole4 value = chosen(pair->lowMask, wholesAt(&vu->f[pair->lowFrom]), wholesAt(to));
            memcpy(to, &value, 16);
            if (pair->low == LowStoreOn) setWhole(vu, pair->whole, place + 1);
            break;
        }
        case LowMove: case LowTurn: {
            Whole4 value = wholesAt(&vu->f[pair->lowFrom]);
            if (pair->low == LowTurn) value = (Whole4){ value[1], value[2], value[3], value[0] };
            value = chosen(pair->lowMask, value, wholesAt(&vu->f[pair->lowTo]));
            memcpy(&vu->f[pair->lowTo], &value, 16);
            break;
        }
        case LowAdd: setWhole(vu, pair->lowTo, vu->i[pair->lowFrom] + (uint32_t)pair->number); break;
        default:
            if (codes[0] >> 28 <= 3) showFlags(vu);     // those that ask for them
            if (!lower(vu, codes[0], at)) vu->unknown = "a VU's instruction";
        }
        if (pair->isNumber) vu->immediate = codes[0];
        if (pair->written) memcpy(&vu->f[pair->written], &made, 16);
        if (pair->writtenLow) { vu->ready[pair->writtenLow] = vu->cycle + 4; vu->written[pair->writtenLow] = pair->lowParts; }
        if (pair->written) { vu->ready[pair->written] = vu->cycle + 4; vu->written[pair->written] = pair->parts; }
        vu->cycle++;
        if (vu->branchAt && --vu->branchAt == 0) vu->pc = vu->branchTo;
        if (isEnding) { vu->isRunning = 0; break; }
        isEnding = pair->isLast;
    }
    // What is not finished yet is, before anybody looks.
    if (!vu->isRunning) { if (vu->qAt) { vu->q = vu->nextQ; vu->qAt = 0; } if (vu->pAt) { vu->p = vu->nextP; vu->pAt = 0; } }
    ps2RoundAsBefore(before);
    return vu->isRunning;
}
