#include <math.h>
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
        if (value & 0x200 && vu->other) vuReset(vu->other);
        break;
    case 31: if (vu->other) vuStart(vu->other, value & 0x7FF); break;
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
    case 0x3E: setWhole(vu, IT, loadWhole(vu, code, vu->i[IS])); return 1;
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
static void waitFor(Vu *vu, uint32_t number, uint32_t parts) { if (number && vu->ready[number] > vu->cycle && vu->written[number] & parts) vu->cycle = vu->ready[number]; }
static void branch(Vu *vu, uint32_t to) { vu->branchAt = 2; vu->branchTo = to & vu->programMask; }
static uint32_t asked(const Vu *vu, uint32_t number) { return vu->changed == (int)number && vu->changedAt + 1 >= vu->cycle ? vu->before : vu->i[number]; }

static int lower(Vu *vu, uint32_t code, uint32_t at) {
    int32_t offset = (int32_t)(code << 21) >> 21;
    uint32_t long15 = (code & 0x7FF) | (code >> 10 & 0x7800), next = at + 8 + (uint32_t)(offset * 8), flags12 = (code & 0x7FF) | (code >> 10 & 0x800);
    switch (code >> 25) {
    case 0x00: loadParts(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF); return 1;
    case 0x01: storeParts(vu, code, (uint32_t)(vu->i[IT] + offset) & 0xFFFF); return 1;
    case 0x04: setWhole(vu, IT, loadWhole(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF)); return 1;
    case 0x05: storeWhole(vu, code, (uint32_t)(vu->i[IS] + offset) & 0xFFFF); return 1;
    case 0x08: setWhole(vu, IT, vu->i[IS] + long15); return 1;
    case 0x09: setWhole(vu, IT, vu->i[IS] - long15); return 1;
    case 0x10: setWhole(vu, 1, vu->seenClip == (code & 0xFFFFFF)); return 1;
    case 0x11: vu->clip = vu->seenClip = code & 0xFFFFFF; vu->laterCount = 0; return 1;
    case 0x12: setWhole(vu, 1, (vu->seenClip & code & 0xFFFFFF) != 0); return 1;
    case 0x13: setWhole(vu, 1, ((vu->seenClip | code) & 0xFFFFFF) == 0xFFFFFF); return 1;
    case 0x14: setWhole(vu, IT, vu->seenStatus == flags12); return 1;
    case 0x15: vu->status = (vu->status & 0x3F) | (flags12 & 0xFC0); vu->seenStatus = (vu->seenStatus & 0x3F) | (flags12 & 0xFC0); return 1;
    case 0x16: setWhole(vu, IT, vu->seenStatus & flags12); return 1;
    case 0x17: setWhole(vu, IT, vu->seenStatus | flags12); return 1;
    case 0x18: setWhole(vu, IT, vu->seenMac == vu->i[IS]); return 1;
    case 0x1A: setWhole(vu, IT, vu->seenMac & vu->i[IS]); return 1;
    case 0x1B: setWhole(vu, IT, vu->seenMac | vu->i[IS]); return 1;
    case 0x1C: setWhole(vu, IT, vu->seenClip & 0xFFF); return 1;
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
// What it waits for, and which register of floats it writes: 0, none.
static uint32_t prepareLower(Vu *vu, uint32_t code) {
    uint32_t group = code >> 25, number = (code >> 4 & 0x7C) | (code & 3);
    if (group == 0x00) return FT;
    if (group == 0x01) { waitFor(vu, FS, PARTS); return 0; }
    if (group != 0x40 || (code & 63) < 0x3C) return 0;
    switch (number) {
    case 0x30: waitFor(vu, FS, PARTS); return FT;
    case 0x31: waitFor(vu, FS, 15); return FT;
    case 0x34: case 0x36: case 0x3D: case 0x40: case 0x41: case 0x64: return FT;
    case 0x35: case 0x37: waitFor(vu, FS, PARTS); return 0;
    case 0x38: case 0x39: case 0x3A:
        if (number != 0x39) waitFor(vu, FS, 8u >> FROM);
        waitFor(vu, FT, 8u >> TO);
        if (vu->qAt > vu->cycle) vu->cycle = vu->qAt;
        return 0;
    case 0x3B: if (vu->qAt > vu->cycle) vu->cycle = vu->qAt; return 0;
    case 0x3C: case 0x42: case 0x43: waitFor(vu, FS, 8u >> FROM); return 0;
    case 0x7B: if (vu->pAt > vu->cycle) vu->cycle = vu->pAt; return 0;
    }
    if (number >= 0x70) { waitFor(vu, FS, number < 0x78 ? 15 : 8u >> FROM); if (vu->pAt > vu->cycle) vu->cycle = vu->pAt; }
    return 0;
}
static uint32_t prepareUpper(Vu *vu, uint32_t code) {
    uint32_t number = code & 63, isSpecial = number >= 0x3C;
    if (isSpecial) number = (code >> 4 & 0x7C) | (code & 3);
    if (isSpecial && number >= 0x2F) return 0;
    if (isSpecial && number == 0x1F) { waitFor(vu, FS, 14); waitFor(vu, FT, 1); return 0; }
    waitFor(vu, FS, number == 0x2E ? 14 : PARTS);
    if (isSpecial && ((number >= 0x10 && number < 0x18) || number == 0x1D)) return FT;
    if (number < 0x1C) waitFor(vu, FT, 8u >> (number & 3)); else if (number >= 0x28) waitFor(vu, FT, number == 0x2E ? 14 : PARTS);
    return isSpecial ? 0 : FD;
}

void vuStart(Vu *vu, uint32_t place) { vu->pc = place * 8 & vu->programMask; vu->isRunning = 1; vu->branchAt = 0; }

int vuRun(Vu *vu, uint64_t most) {
    if (!vu->isRunning) return 0;
    uint64_t before = ps2Round(), last = vu->cycle + most;
    int isEnding = 0;
    vu->seenMac = vu->mac; vu->seenStatus = vu->status; vu->seenClip = vu->clip; vu->laterCount = 0;
    while (vu->cycle < last || isEnding) {
        uint32_t at = vu->pc, codes[2];
        memcpy(codes, vu->program + at, 8);
        vu->pc = (at + 8) & vu->programMask;
        uint32_t code = codes[1], first = codes[0];
        int hasLower = !(code & 0x80000000u);
        uint32_t written = prepareUpper(vu, code), writtenLower = hasLower ? prepareLower(vu, first) : 0;
        if (vu->qAt && vu->qAt <= vu->cycle) { vu->q = vu->nextQ; vu->qAt = 0; }
        if (vu->pAt && vu->pAt <= vu->cycle) { vu->p = vu->nextP; vu->pAt = 0; }
        showFlags(vu);
        // Both see what was there before; where both write the same, the first one counts.
        uint32_t mac = vu->mac, status = vu->status, clip = vu->clip;
        const Quad old = vu->f[written];
        if (!upper(vu, code)) vu->unknown = "a VU's calculation";
        if (vu->mac != mac || vu->status != status || vu->clip != clip || (code & 63) < 0x10 || vu->laterCount) {
            uint32_t place = (vu->firstLater + vu->laterCount) & 7;
            if (vu->laterCount == 8) { vu->firstLater = (vu->firstLater + 1) & 7; vu->laterCount--; }
            vu->later[place].at = vu->cycle + 4; vu->later[place].mac = vu->mac; vu->later[place].status = vu->status; vu->later[place].clip = vu->clip;
            vu->laterCount++;
        }
        if (hasLower) {
            const Quad made = vu->f[written];
            if (written) vu->f[written] = old;
            if (first != 0x8000033C && !lower(vu, first, at)) vu->unknown = "a VU's instruction";
            if (written) vu->f[written] = made;
        } else vu->immediate = first;
        if (writtenLower) { vu->ready[writtenLower] = vu->cycle + 4; vu->written[writtenLower] = first >> 21 & 15; }
        if (written) { vu->ready[written] = vu->cycle + 4; vu->written[written] = code >> 21 & 15; }
        vu->cycle++;
        if (vu->branchAt && --vu->branchAt == 0) vu->pc = vu->branchTo;
        if (isEnding) { vu->isRunning = 0; break; }
        if (code & 0x40000000u) isEnding = 1;
    }
    // What is not finished yet is, before anybody looks.
    if (!vu->isRunning) { if (vu->qAt) { vu->q = vu->nextQ; vu->qAt = 0; } if (vu->pAt) { vu->p = vu->nextP; vu->pAt = 0; } }
    ps2RoundAsBefore(before);
    return vu->isRunning;
}
