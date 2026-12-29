// The SH-4, one instruction after the other. See Sh4.h.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Sh4.h"

#pragma STDC FP_CONTRACT OFF

#define STATUS_BITS 0x700083F2u             // without T
#define FLOAT_STATUS_BITS 0x003FFFFFu

static void stop(Sh4 *cpu, const char *why, uint32_t at) { if (!cpu->stopped) { cpu->stopped = why; cpu->stoppedAt = at; } }

// MARK: - Status

static void lookForInterrupt(Sh4 *cpu) { cpu->isAsked = cpu->line > (cpu->sr >> 4 & 15) && (!(cpu->sr & Sh4Blocked) || cpu->isAsleep); }
void sh4Ask(Sh4 *cpu, uint32_t line, uint32_t code) { cpu->line = line; cpu->lineCode = code; lookForInterrupt(cpu); }

uint32_t sh4Status(const Sh4 *cpu) { return cpu->sr | cpu->t; }
static int usesBank(uint32_t status) { return (status & (Sh4Supervisor | Sh4Bank)) == (Sh4Supervisor | Sh4Bank); }
void sh4SetStatus(Sh4 *cpu, uint32_t value) {
    if (usesBank(cpu->sr) != usesBank(value)) for (int index = 0; index < 8; index++) { uint32_t one = cpu->r[index]; cpu->r[index] = cpu->otherR[index]; cpu->otherR[index] = one; }
    cpu->sr = value & STATUS_BITS;
    cpu->t = value & 1;
    lookForInterrupt(cpu);
}

// How this computer calculates: as the program wants it, while the SH-4 runs. X51's cc has no assembly language: it always rounds to the nearest.
#if defined __aarch64__ && defined __clang__
static uint64_t floatControl(void) { uint64_t value; __asm__ volatile("mrs %0, fpcr" : "=r"(value)); return value; }
static void setFloatControl(uint64_t value) { __asm__ volatile("msr fpcr, %0" : : "r"(value)); }
static void applyFloatStatus(const Sh4 *cpu) { setFloatControl(1u << 25 | (cpu->fpscr & Sh4Flushes ? 1u << 24 : 0) | (cpu->fpscr & Sh4RoundsDown ? 3u << 22 : 0)); }
#else
static uint64_t floatControl(void) { return 0; }
static void setFloatControl(uint64_t value) { (void)value; }
static void applyFloatStatus(const Sh4 *cpu) { (void)cpu; }
#endif

static void swapFloatBanks(Sh4 *cpu) { for (int index = 0; index < 16; index++) { uint32_t one = cpu->f.bits[index]; cpu->f.bits[index] = cpu->f.bits[index + 16]; cpu->f.bits[index + 16] = one; } }
static void changeFloatStatus(Sh4 *cpu, uint32_t value) {
    if ((cpu->fpscr ^ value) & Sh4FloatBank) swapFloatBanks(cpu);
    cpu->fpscr = value & FLOAT_STATUS_BITS;
}
void sh4SetFloatStatus(Sh4 *cpu, uint32_t value) { changeFloatStatus(cpu, value); }

float (*sh4Angles)[2];
static void makeAngles(void) {
    if (sh4Angles) return;
    sh4Angles = malloc(65536 * sizeof *sh4Angles);
    for (int angle = 0; sh4Angles && angle < 65536; angle++) { double turned = 2 * 3.141592653589793 * angle / 65536; sh4Angles[angle][0] = (float)sin(turned); sh4Angles[angle][1] = (float)cos(turned); }
}

static int help(Sh4 *cpu, uint32_t n, uint32_t at, uint32_t left);
void sh4Reset(Sh4 *cpu, uint8_t *ram, void *board, const Sh4Bus *bus) {
    makeAngles();
    memset(cpu, 0, sizeof *cpu);
    cpu->ram = ram; cpu->board = board; cpu->bus = *bus; cpu->help = help;
    if (!sh4Angles) stop(cpu, "there is no memory", 0);
    cpu->pc = 0xA0000000u;
    cpu->sr = Sh4Supervisor | Sh4Bank | Sh4Blocked | Sh4Mask;
    cpu->fpscr = Sh4Flushes | Sh4RoundsDown;
}

// MARK: - Memory

static uint8_t *inRam(const Sh4 *cpu, uint32_t address) { return (address & 0x1C000000u) == 0x0C000000u && address < 0xE0000000u ? cpu->ram + (address & 0xFFFFFF) : NULL; }
static uint8_t *inCache(Sh4 *cpu, uint32_t address) { // CCR's ORA; its OIX says which bit chooses the half
    return address >> 26 == 0x7C000000u >> 26 && cpu->cacheControl & 0x20 ? cpu->cacheMemory + ((address & 0xFFF) | (address >> (cpu->cacheControl & 0x80 ? 25 : 13) & 1) << 12) : NULL;
}
uint32_t sh4Read(Sh4 *cpu, uint32_t address, int size) {
    uint32_t value = 0;
    if (address & (uint32_t)(size - 1)) { stop(cpu, "it reads at an odd place", address); return 0; }
    const uint8_t *from = inRam(cpu, address);
    if (!from) from = inCache(cpu, address);
    if (from) { memcpy(&value, from, (size_t)size); return value; }
    if (address >> 26 == 0xE0000000u >> 26) { memcpy(&value, (const uint8_t *)cpu->queues[address >> 5 & 1] + (address & 31), (size_t)size); return value; }
    return cpu->bus.read(cpu->board, address, size);
}
void sh4Touch(Sh4 *cpu, uint32_t address, uint32_t byteCount) {
    if (!cpu->map || !byteCount) return;
    uint32_t place = address & 0xFFFFFF, last = place + byteCount - 1;
    for (uint32_t part = place >> 4; part <= last >> 4 && part < 1 << 20; part++) if (cpu->map[part]) { sh4ForgetCode(cpu, place, byteCount); return; }
}
void sh4Write(Sh4 *cpu, uint32_t address, uint32_t value, int size) {
    if (address & (uint32_t)(size - 1)) { stop(cpu, "it writes at an odd place", address); return; }
    uint8_t *to = inRam(cpu, address);
    if (to) { memcpy(to, &value, (size_t)size); sh4Touch(cpu, address, (uint32_t)size); return; }
    if (!to) to = inCache(cpu, address);
    if (!to && address >> 26 == 0xE0000000u >> 26) to = (uint8_t *)cpu->queues[address >> 5 & 1] + (address & 31);
    if (to) memcpy(to, &value, (size_t)size); else cpu->bus.write(cpu->board, address, value, size);
}
static void sendQueue(Sh4 *cpu, uint32_t address) {
    int which = address >> 5 & 1;
    uint32_t to = (address & 0x03FFFFE0u) | (cpu->queueAreas[which] >> 2 & 7) << 26;
    uint8_t *memory = inRam(cpu, to);
    if (memory) { memcpy(memory, cpu->queues[which], 32); sh4Touch(cpu, to, 32); } else cpu->bus.burst(cpu->board, to, cpu->queues[which]);
}

// MARK: - Exceptions

static void enter(Sh4 *cpu, uint32_t back, uint32_t offset) {
    uint32_t status = sh4Status(cpu), stack = cpu->r[15];
    cpu->ssr = status; cpu->spc = back; cpu->sgr = stack;
    cpu->isAsleep = 0;
    sh4SetStatus(cpu, status | Sh4Supervisor | Sh4Bank | Sh4Blocked);
    cpu->pc = cpu->vbr + offset;
}
// place: of the instruction, or of the jump in front of it. While exceptions are blocked the SH-4 would start anew.
static void raise(Sh4 *cpu, uint32_t code, uint32_t place) {
    if (cpu->sr & Sh4Blocked) { stop(cpu, "an exception inside of another", place); return; }
    cpu->exceptionCode = code;
    enter(cpu, place, 0x100);
}

// MARK: - Numbers with a point

static double wide(const Sh4 *cpu, uint32_t number) { uint64_t bits = (uint64_t)cpu->f.bits[number] << 32 | cpu->f.bits[number + 1]; double value; memcpy(&value, &bits, 8); return value; }
static void setWide(Sh4 *cpu, uint32_t number, double value) { uint64_t bits; memcpy(&bits, &value, 8); cpu->f.bits[number] = (uint32_t)(bits >> 32); cpu->f.bits[number + 1] = (uint32_t)bits; }
static uint32_t whole(double value) { return value != value || value <= -2147483648.0 ? 0x80000000u : value >= 2147483647.0 ? 0x7FFFFFFFu : (uint32_t)(int32_t)value; }

// x * y + z, rounded once.
#if defined __clang__ && defined __aarch64__
static float addProduct(float x, float y, float z) { float sum; __asm__("fmadd %s0, %s1, %s2, %s3" : "=w"(sum) : "w"(x), "w"(y), "w"(z)); return sum; }
#else
static float addProduct(float x, float y, float z) { // the product is exact, and what the sum loses goes into its last bit
    double product = (double)x * y, sum = product + z, part = sum - product, lost = (product - (sum - part)) + (z - part);
    uint64_t bits;
    memcpy(&bits, &sum, 8);
    if (lost == lost && lost != 0 && !(bits & 1) && sum - sum == 0) { bits += (lost > 0) == (sum > 0) ? 1 : (uint64_t)-1; memcpy(&sum, &bits, 8); }
    return (float)sum;
}
#endif

enum { Done, Unknown };
static int doFloat(Sh4 *cpu, uint32_t n) {
    uint32_t to = n >> 8 & 15, from = n >> 4 & 15, *bits = cpu->f.bits, *r = cpu->r, a;
    float *f = cpu->f.values;
    int isWide = (cpu->fpscr & Sh4Double) != 0;
    switch (n & 15) {
    case 6: case 7: case 8: case 9: case 10: case 11: case 12: { // moves
        int isPair = (cpu->fpscr & Sh4Pairs) != 0, kind = n & 15;
        uint32_t size = isPair ? 8 : 4, *one = bits + (isPair ? (to & 14) + (to & 1) * 16 : to), *other = bits + (isPair ? (from & 14) + (from & 1) * 16 : from);
        if (kind == 12) { uint32_t first = other[0], second = other[isPair]; one[0] = first; one[isPair] = second; return Done; }
        if (kind == 6 || kind == 8 || kind == 9) {
            a = r[from] + (kind == 6 ? r[0] : 0);
            uint32_t first = sh4Read(cpu, a, 4), second = isPair ? sh4Read(cpu, a + 4, 4) : 0;
            one[0] = first; if (isPair) one[1] = second;
            if (kind == 9) r[from] += size;
        } else {
            a = r[to] + (kind == 7 ? r[0] : kind == 11 ? 0u - size : 0);
            sh4Write(cpu, a, other[0], 4); if (isPair) sh4Write(cpu, a + 4, other[1], 4);
            if (kind == 11) r[to] = a;
        }
        return Done;
    }
    case 0: case 1: case 2: case 3: case 4: case 5:
        if (isWide) {
            if ((to | from) & 1) return Unknown;
            double x = wide(cpu, to), y = wide(cpu, from);
            switch (n & 15) {
            case 0: setWide(cpu, to, x + y); break;
            case 1: setWide(cpu, to, x - y); break;
            case 2: setWide(cpu, to, x * y); break;
            case 3: setWide(cpu, to, x / y); break;
            case 4: cpu->t = x == y; break;
            case 5: cpu->t = x > y; break;
            }
        } else switch (n & 15) {
            case 0: f[to] = f[to] + f[from]; break;
            case 1: f[to] = f[to] - f[from]; break;
            case 2: f[to] = f[to] * f[from]; break;
            case 3: f[to] = f[to] / f[from]; break;
            case 4: cpu->t = f[to] == f[from]; break;
            case 5: cpu->t = f[to] > f[from]; break;
        }
        return Done;
    case 14: if (isWide) return Unknown; f[to] = addProduct(f[0], f[from], f[to]); return Done;
    case 15: return Unknown;
    }
    if (n == 0xF3FD) { cpu->fpscr ^= Sh4Pairs; return Done; }
    if (n == 0xFBFD) { swapFloatBanks(cpu); cpu->fpscr ^= Sh4FloatBank; return Done; }
    switch (from) {
    case 0: bits[to] = cpu->fpul; return Done;
    case 1: cpu->fpul = bits[to]; return Done;
    case 2: if (isWide) { if (to & 1) return Unknown; setWide(cpu, to, (int32_t)cpu->fpul); } else f[to] = (float)(int32_t)cpu->fpul; return Done;
    case 3: if (isWide && to & 1) return Unknown; cpu->fpul = whole(isWide ? wide(cpu, to) : (double)f[to]); return Done;
    case 4: bits[to] ^= 0x80000000u; return Done;
    case 5: bits[to] &= 0x7FFFFFFFu; return Done;
    case 6: if (isWide) { if (to & 1) return Unknown; setWide(cpu, to, sqrt(wide(cpu, to))); } else f[to] = (float)sqrt((double)f[to]); return Done;
    case 7: if (isWide) return Unknown; f[to] = (float)(1 / sqrt((double)f[to])); return Done;
    case 8: if (isWide) return Unknown; bits[to] = 0; return Done;
    case 9: if (isWide) return Unknown; bits[to] = 0x3F800000u; return Done;
    case 10: if (!isWide || to & 1) return Unknown; { float value; memcpy(&value, &cpu->fpul, 4); setWide(cpu, to, (double)value); } return Done;
    case 11: if (!isWide || to & 1) return Unknown; { float value = (float)wide(cpu, to); memcpy(&cpu->fpul, &value, 4); } return Done;
    case 14: { // two rows of four
        if (isWide) return Unknown;
        const float *left = f + (to & 12), *right = f + (to & 3) * 4;
        double sum = 0;
        for (int index = 0; index < 4; index++) sum += (double)right[index] * (double)left[index];
        f[(to & 12) + 3] = (float)sum;
        return Done;
    }
    case 15:
        if (isWide) return Unknown;
        if (!(to & 1)) { const float *two = sh4Angles[cpu->fpul & 65535]; f[to] = two[0]; f[to + 1] = two[1]; return Done; }
        if ((to & 3) == 1) { // the bank behind is a matrix
            const float *m = f + 16;
            float *row = f + (to & 12);
            double p = row[0], q = row[1], s = row[2], u = row[3];
            for (int index = 0; index < 4; index++) row[index] = (float)((double)m[index] * p + (double)m[index + 4] * q + (double)m[index + 8] * s + (double)m[index + 12] * u);
            return Done;
        }
    }
    return Unknown;
}

// MARK: - The others, but jumps

static void divideStep(Sh4 *cpu, uint32_t to, uint32_t from) {
    uint32_t *r = cpu->r, was = cpu->sr >> 8 & 1, m = cpu->sr >> 9 & 1, top = r[to] >> 31, by = r[from], before = r[to] << 1 | cpu->t, over;
    if (was == m) { r[to] = before - by; over = r[to] > before; } else { r[to] = before + by; over = r[to] < before; }
    uint32_t q = over ^ top ^ m;
    cpu->sr = (cpu->sr & ~(uint32_t)Sh4Q) | q << 8;
    cpu->t = q == m;
}
static void multiplyAdd(Sh4 *cpu, uint32_t to, uint32_t from, int size) {
    uint32_t *r = cpu->r;
    int32_t y = (int32_t)sh4Read(cpu, r[from], size); r[from] += (uint32_t)size;
    int32_t x = (int32_t)sh4Read(cpu, r[to], size); r[to] += (uint32_t)size;
    int64_t sum, before = (int64_t)((uint64_t)cpu->mach << 32 | cpu->macl);
    if (size == 2) {
        int32_t product = (int16_t)x * (int16_t)y;
        if (cpu->sr & Sh4S) {
            sum = (int64_t)(int32_t)cpu->macl + product;
            if (sum != (int32_t)sum) { cpu->mach |= 1; sum = sum < 0 ? INT32_MIN : INT32_MAX; }
            cpu->macl = (uint32_t)sum;
            return;
        }
        sum = (int64_t)((uint64_t)before + (uint64_t)(int64_t)product);
    } else {
        int64_t product = (int64_t)x * y;
        if (cpu->sr & Sh4S) { // 48 bits
            const int64_t most = 0x7FFFFFFFFFFF, least = -most - 1;
            before = (int64_t)((uint64_t)before << 16) >> 16;
            sum = product > most - (before < 0 ? 0 : before) && before >= 0 ? most : product < least - (before < 0 ? before : 0) && before < 0 ? least : before + product;
            sum = sum > most ? most : sum < least ? least : sum;
        } else sum = (int64_t)((uint64_t)before + (uint64_t)product);
    }
    cpu->mach = (uint32_t)((uint64_t)sum >> 32); cpu->macl = (uint32_t)sum;
}

// Those that only the supervisor may use, but for the ones that GBR has a part in.
static int isPrivileged(uint32_t n) {
    uint32_t kind = n >> 12, k = n & 15, i = n >> 4 & 15;
    if (n == 0x001B || n == 0x002B || n == 0x0038) return 1;
    if (kind == 0) return (k == 2 && i != 1) || (k == 10 && (i == 3 || i == 15));
    if (kind != 4) return 0;
    return ((k == 3 || k == 7 || k == 14) && i != 1) || (k == 2 && (i == 3 || i == 15)) || ((k == 6 || k == 10) && i == 15);
}
static uint32_t *control(Sh4 *cpu, uint32_t which) { // of STC and LDC, but SR
    switch (which) {
    case 1: return &cpu->gbr;
    case 2: return &cpu->vbr;
    case 3: return &cpu->ssr;
    case 4: return &cpu->spc;
    }
    return which >= 8 ? &cpu->otherR[which - 8] : NULL;
}
static uint32_t *special(Sh4 *cpu, uint32_t which) { // of STS and LDS, but FPSCR, and with DBR and SGR
    switch (which) {
    case 0: return &cpu->mach;
    case 1: return &cpu->macl;
    case 2: return &cpu->pr;
    case 3: return &cpu->sgr;
    case 5: return &cpu->fpul;
    case 15: return &cpu->dbr;
    }
    return NULL;
}

static int doInstruction(Sh4 *cpu, uint32_t n, uint32_t at) { // at: where it is
    uint32_t *r = cpu->r, to = n >> 8 & 15, i = n >> 4 & 15, k = n & 15, o = n & 255, x = r[to], y = r[i], a, *field;
    int64_t sum;
    switch (n >> 12) {
    case 0:
        switch (n) {
        case 0x0008: cpu->t = 0; return Done;
        case 0x0009: return Done;
        case 0x0018: cpu->t = 1; return Done;
        case 0x0019: cpu->sr &= ~(uint32_t)(Sh4Q | Sh4M); cpu->t = 0; return Done;
        case 0x001B: cpu->isAsleep = 1; lookForInterrupt(cpu); return Done;
        case 0x0028: cpu->mach = cpu->macl = 0; return Done;
        case 0x0048: cpu->sr &= ~(uint32_t)Sh4S; return Done;
        case 0x0058: cpu->sr |= Sh4S; return Done;
        }
        switch (k) {
        case 2: if (!i) { r[to] = sh4Status(cpu); return Done; } field = control(cpu, i); if (!field) return Unknown; r[to] = *field; return Done;
        case 3:
            if (i == 8) { if (x >> 26 == 0xE0000000u >> 26) sendQueue(cpu, x); return Done; }       // PREF
            if (i == 9 || i == 10 || i == 11) return Done;      // the cache: memory is always as it should be
            if (i == 12) { sh4Write(cpu, x, r[0], 4); return Done; }
            return Unknown;
        case 4: sh4Write(cpu, x + r[0], y, 1); return Done;
        case 5: sh4Write(cpu, x + r[0], y, 2); return Done;
        case 6: sh4Write(cpu, x + r[0], y, 4); return Done;
        case 7: cpu->macl = x * y; return Done;
        case 9: if (i != 2) return Unknown; r[to] = cpu->t; return Done;
        case 10: if (i == 6) { r[to] = cpu->fpscr; return Done; } field = special(cpu, i); if (!field) return Unknown; r[to] = *field; return Done;
        case 12: r[to] = (uint32_t)(int8_t)sh4Read(cpu, y + r[0], 1); return Done;
        case 13: r[to] = (uint32_t)(int16_t)sh4Read(cpu, y + r[0], 2); return Done;
        case 14: r[to] = sh4Read(cpu, y + r[0], 4); return Done;
        case 15: multiplyAdd(cpu, to, i, 4); return Done;
        }
        return Unknown;
    case 1: sh4Write(cpu, x + k * 4, y, 4); return Done;
    case 2:
        switch (k) {
        case 0: case 1: case 2: sh4Write(cpu, x, y, 1 << k); return Done;
        case 4: case 5: case 6: a = x - (1u << (k - 4)); sh4Write(cpu, a, y, 1 << (k - 4)); r[to] = a; return Done;
        case 7: cpu->sr = (cpu->sr & ~(uint32_t)(Sh4Q | Sh4M)) | x >> 31 << 8 | y >> 31 << 9; cpu->t = (x ^ y) >> 31; return Done;
        case 8: cpu->t = !(x & y); return Done;
        case 9: r[to] = x & y; return Done;
        case 10: r[to] = x ^ y; return Done;
        case 11: r[to] = x | y; return Done;
        case 12: a = x ^ y; cpu->t = !(a & 0xFF) || !(a & 0xFF00) || !(a & 0xFF0000) || !(a & 0xFF000000u); return Done;
        case 13: r[to] = y << 16 | x >> 16; return Done;
        case 14: cpu->macl = (x & 0xFFFF) * (y & 0xFFFF); return Done;
        case 15: cpu->macl = (uint32_t)((int16_t)x * (int16_t)y); return Done;
        }
        return Unknown;
    case 3:
        switch (k) {
        case 0: cpu->t = x == y; return Done;
        case 2: cpu->t = x >= y; return Done;
        case 3: cpu->t = (int32_t)x >= (int32_t)y; return Done;
        case 4: divideStep(cpu, to, i); return Done;
        case 5: { uint64_t product = (uint64_t)x * y; cpu->mach = (uint32_t)(product >> 32); cpu->macl = (uint32_t)product; return Done; }
        case 6: cpu->t = x > y; return Done;
        case 7: cpu->t = (int32_t)x > (int32_t)y; return Done;
        case 8: r[to] = x - y; return Done;
        case 10: sum = (int64_t)x - y - cpu->t; r[to] = (uint32_t)sum; cpu->t = sum < 0; return Done;
        case 11: sum = (int64_t)(int32_t)x - (int32_t)y; r[to] = (uint32_t)sum; cpu->t = sum != (int32_t)sum; return Done;
        case 12: r[to] = x + y; return Done;
        case 13: { int64_t product = (int64_t)(int32_t)x * (int32_t)y; cpu->mach = (uint32_t)((uint64_t)product >> 32); cpu->macl = (uint32_t)product; return Done; }
        case 14: sum = (int64_t)x + y + cpu->t; r[to] = (uint32_t)sum; cpu->t = sum > 0xFFFFFFFFll; return Done;
        case 15: sum = (int64_t)(int32_t)x + (int32_t)y; r[to] = (uint32_t)sum; cpu->t = sum != (int32_t)sum; return Done;
        }
        return Unknown;
    case 4:
        switch (k) {
        case 2: // STS.L
            if (i == 6) a = cpu->fpscr; else { field = special(cpu, i); if (!field) return Unknown; a = *field; }
            sh4Write(cpu, x - 4, a, 4); r[to] = x - 4; return Done;
        case 3: // STC.L
            if (!i) a = sh4Status(cpu); else { field = control(cpu, i); if (!field) return Unknown; a = *field; }
            sh4Write(cpu, x - 4, a, 4); r[to] = x - 4; return Done;
        case 6: // LDS.L
            field = special(cpu, i);
            if (i == 3 || (i != 6 && !field)) return Unknown;
            a = sh4Read(cpu, x, 4); r[to] = x + 4;
            if (i == 6) changeFloatStatus(cpu, a); else *field = a;
            return Done;
        case 7: // LDC.L
            field = control(cpu, i);
            if (i && !field) return Unknown;
            a = sh4Read(cpu, x, 4); r[to] = x + 4;
            if (i) *field = a; else sh4SetStatus(cpu, a);
            return Done;
        case 10: // LDS
            field = special(cpu, i);
            if (i == 3 || (i != 6 && !field)) return Unknown;
            if (i == 6) changeFloatStatus(cpu, x); else *field = x;
            return Done;
        case 14: // LDC
            field = control(cpu, i);
            if (i && !field) return Unknown;
            if (i) *field = x; else sh4SetStatus(cpu, x);
            return Done;
        case 12: r[to] = !(y >> 31) ? x << (y & 31) : y & 31 ? (uint32_t)((int32_t)x >> (32 - (y & 31))) : 0u - (x >> 31); return Done;
        case 13: r[to] = !(y >> 31) ? x << (y & 31) : y & 31 ? x >> (32 - (y & 31)) : 0; return Done;
        case 15: multiplyAdd(cpu, to, i, 2); return Done;
        }
        switch (o) {
        case 0x00: case 0x20: cpu->t = x >> 31; r[to] = x << 1; return Done;
        case 0x01: cpu->t = x & 1; r[to] = x >> 1; return Done;
        case 0x21: cpu->t = x & 1; r[to] = (uint32_t)((int32_t)x >> 1); return Done;
        case 0x04: cpu->t = x >> 31; r[to] = x << 1 | x >> 31; return Done;
        case 0x05: cpu->t = x & 1; r[to] = x >> 1 | x << 31; return Done;
        case 0x24: r[to] = x << 1 | cpu->t; cpu->t = x >> 31; return Done;
        case 0x25: r[to] = x >> 1 | cpu->t << 31; cpu->t = x & 1; return Done;
        case 0x08: r[to] = x << 2; return Done;
        case 0x09: r[to] = x >> 2; return Done;
        case 0x18: r[to] = x << 8; return Done;
        case 0x19: r[to] = x >> 8; return Done;
        case 0x28: r[to] = x << 16; return Done;
        case 0x29: r[to] = x >> 16; return Done;
        case 0x10: r[to] = x - 1; cpu->t = x == 1; return Done;
        case 0x11: cpu->t = (int32_t)x >= 0; return Done;
        case 0x15: cpu->t = (int32_t)x > 0; return Done;
        case 0x1B: a = sh4Read(cpu, x, 1); cpu->t = !a; sh4Write(cpu, x, a | 0x80, 1); return Done;
        }
        return Unknown;
    case 5: r[to] = sh4Read(cpu, y + k * 4, 4); return Done;
    case 6:
        switch (k) {
        case 0: r[to] = (uint32_t)(int8_t)sh4Read(cpu, y, 1); return Done;
        case 1: r[to] = (uint32_t)(int16_t)sh4Read(cpu, y, 2); return Done;
        case 2: r[to] = sh4Read(cpu, y, 4); return Done;
        case 3: r[to] = y; return Done;
        case 4: a = (uint32_t)(int8_t)sh4Read(cpu, y, 1); r[i] = y + 1; r[to] = a; return Done;
        case 5: a = (uint32_t)(int16_t)sh4Read(cpu, y, 2); r[i] = y + 2; r[to] = a; return Done;
        case 6: a = sh4Read(cpu, y, 4); r[i] = y + 4; r[to] = a; return Done;
        case 7: r[to] = ~y; return Done;
        case 8: r[to] = (y & 0xFFFF0000u) | (y & 255) << 8 | (y >> 8 & 255); return Done;
        case 9: r[to] = y << 16 | y >> 16; return Done;
        case 10: a = cpu->t; cpu->t = y || a; r[to] = 0u - y - a; return Done;
        case 11: r[to] = 0u - y; return Done;
        case 12: r[to] = y & 0xFF; return Done;
        case 13: r[to] = y & 0xFFFF; return Done;
        case 14: r[to] = (uint32_t)(int8_t)y; return Done;
        }
        r[to] = (uint32_t)(int16_t)y;
        return Done;
    case 7: r[to] = x + (uint32_t)(int8_t)o; return Done;
    case 8:
        switch (to) {
        case 0: sh4Write(cpu, y + k, r[0], 1); return Done;
        case 1: sh4Write(cpu, y + k * 2, r[0], 2); return Done;
        case 4: r[0] = (uint32_t)(int8_t)sh4Read(cpu, y + k, 1); return Done;
        case 5: r[0] = (uint32_t)(int16_t)sh4Read(cpu, y + k * 2, 2); return Done;
        case 8: cpu->t = r[0] == (uint32_t)(int8_t)o; return Done;
        }
        return Unknown;
    case 9: r[to] = (uint32_t)(int16_t)sh4Read(cpu, at + 4 + o * 2, 2); return Done;
    case 12:
        switch (to) {
        case 0: case 1: case 2: sh4Write(cpu, cpu->gbr + (o << to), r[0], 1 << to); return Done;
        case 4: r[0] = (uint32_t)(int8_t)sh4Read(cpu, cpu->gbr + o, 1); return Done;
        case 5: r[0] = (uint32_t)(int16_t)sh4Read(cpu, cpu->gbr + o * 2, 2); return Done;
        case 6: r[0] = sh4Read(cpu, cpu->gbr + o * 4, 4); return Done;
        case 7: r[0] = (at & ~3u) + 4 + o * 4; return Done;
        case 8: cpu->t = !(r[0] & o); return Done;
        case 9: r[0] &= o; return Done;
        case 10: r[0] ^= o; return Done;
        case 11: r[0] |= o; return Done;
        case 12: cpu->t = !(sh4Read(cpu, cpu->gbr + r[0], 1) & o); return Done;
        case 13: a = cpu->gbr + r[0]; sh4Write(cpu, a, sh4Read(cpu, a, 1) & o, 1); return Done;
        case 14: a = cpu->gbr + r[0]; sh4Write(cpu, a, sh4Read(cpu, a, 1) ^ o, 1); return Done;
        case 15: a = cpu->gbr + r[0]; sh4Write(cpu, a, sh4Read(cpu, a, 1) | o, 1); return Done;
        }
        return Unknown;
    case 13: r[to] = sh4Read(cpu, (at & ~3u) + 4 + o * 4, 4); return Done;
    case 14: r[to] = (uint32_t)(int8_t)o; return Done;
    }
    return Unknown;
}

// MARK: - One after the other

static int jumps(uint32_t n) {
    uint32_t kind = n >> 12, o = n & 255;
    return kind == 10 || kind == 11 || (kind == 8 && (n >> 8 & 9) == 9) || n == 0x000B || n == 0x002B || (kind == 0 && (o == 0x03 || o == 0x23)) || (kind == 4 && (o == 0x0B || o == 0x2B)) || n >> 8 == 0xC3;
}
static int touchesFloats(uint32_t n) {
    uint32_t i = n >> 4 & 15, k = n & 15;
    return n >> 12 == 15 || ((i == 5 || i == 6) && ((n >> 12 == 0 && k == 10) || (n >> 12 == 4 && (k == 2 || k == 6 || k == 10))));
}

// One that is no jump. 0: it was not done, but an exception came of it. jump: where the one in front of it is, if it is behind one.
static int step(Sh4 *cpu, uint32_t n, uint32_t at, uint32_t jump, int isBehind) {
    int isKnown = !(isBehind && jumps(n)) && !(isPrivileged(n) && !(cpu->sr & Sh4Supervisor));
    if (isKnown && touchesFloats(n) && cpu->sr & Sh4NoFloats) { raise(cpu, isBehind ? 0x820 : 0x800, isBehind ? jump : at); return 0; }
    if (isKnown) {
        if (n == 0x0038) { stop(cpu, "it wants the MMU", at); return 0; }
        uint32_t floats = cpu->fpscr;
        isKnown = (n >> 12 == 15 ? doFloat(cpu, n) : doInstruction(cpu, n, at)) == Done;
        if (floats != cpu->fpscr) applyFloatStatus(cpu);
    }
    if (!isKnown) raise(cpu, isBehind ? 0x1A0 : 0x180, isBehind ? jump : at);
    return isKnown;
}

void sh4Next(Sh4 *cpu) {
    uint32_t at = cpu->pc, n = sh4Read(cpu, at, 2), to = n >> 8 & 15, o = n & 255, target;
    int isTaken = 1, isLinked = 0;
    if (cpu->stopped) return;
    cpu->steps++;
    if (!jumps(n)) { if (step(cpu, n, at, at, 0)) cpu->pc = at + 2; return; }
    switch (n >> 12) {
    case 0:
        if (n == 0x002B) { // RTE: the one behind it is done as what it goes back to
            if (!(cpu->sr & Sh4Supervisor)) { raise(cpu, 0x180, at); return; }
            target = cpu->spc;
            sh4SetStatus(cpu, cpu->ssr);
        } else if (n == 0x000B) target = cpu->pr;
        else { target = at + 4 + cpu->r[to]; isLinked = o == 0x03; }
        break;
    case 4: target = cpu->r[to]; isLinked = o == 0x0B; break;
    case 8:
        target = at + 4 + (uint32_t)(int8_t)o * 2;
        isTaken = cpu->t == (to == 9 || to == 13);
        if (to == 9 || to == 11) { cpu->pc = isTaken ? target : at + 2; return; }
        break;
    case 12: // TRAPA
        if (cpu->sr & Sh4Blocked) { stop(cpu, "an exception inside of another", at); return; }
        cpu->trapNumber = o << 2; cpu->exceptionCode = 0x160;
        enter(cpu, at + 2, 0x100);
        return;
    default: target = at + 4 + (uint32_t)((int32_t)(n << 20) >> 20) * 2; isLinked = n >> 12 == 11;
    }
    uint32_t before = cpu->pr, behind = sh4Read(cpu, at + 2, 2);
    if (isLinked) cpu->pr = at + 4;
    cpu->steps++;
    if (!step(cpu, behind, at + 2, at, 1)) { if (isLinked) cpu->pr = before; return; }
    cpu->pc = isTaken ? target : at + 4;
}

// For code: one instruction in the middle of it, with `left` more behind it. 1: the code cannot go on as it was made.
static int help(Sh4 *cpu, uint32_t n, uint32_t at, uint32_t left) {
    uint32_t floats = cpu->fpscr, status = cpu->sr;
    cpu->steps = (uint64_t)((int64_t)cpu->until - 1 - cpu->budget - (int64_t)left);
    cpu->pc = at; cpu->isTouched = 0;
    if (step(cpu, n, at, at, 0)) cpu->pc = at + 2;
    return cpu->pc != at + 2 || cpu->stopped || cpu->isAsked || cpu->isAsleep || cpu->isTouched || (floats ^ cpu->fpscr) & (Sh4Double | Sh4Pairs) || (status ^ cpu->sr) & (Sh4NoFloats | Sh4Supervisor);
}

int sh4Interrupt(Sh4 *cpu) {
    if (cpu->isAsked) { cpu->interruptCode = cpu->lineCode; enter(cpu, cpu->pc, 0x600); }
    return cpu->isAsleep;
}

void sh4Run(Sh4 *cpu, uint64_t steps) {
    uint64_t until = cpu->steps + steps, own = floatControl();
    applyFloatStatus(cpu);
    if (cpu->code) sh4RunCode(cpu, until);
    else while (cpu->steps < until && !cpu->stopped) {
        if (sh4Interrupt(cpu)) { cpu->steps = until; break; }
        sh4Next(cpu);
    }
    setFloatControl(own);
}
