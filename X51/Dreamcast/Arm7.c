// The ARM7DI. See Arm7.h.
#include <string.h>
#include "Arm7.h"

enum { N = 1u << 31, Z = 1 << 30, C = 1 << 29, V = 1 << 28, NoIrq = 1 << 7, NoFiq = 1 << 6 };
enum { User = 16, Fast = 17, Irq = 18, Supervisor = 19, Abort = 23, Undefined = 27, System = 31 };

static int bankOf(uint32_t mode) { return mode == Fast ? 1 : mode == Irq ? 2 : mode == Supervisor ? 3 : mode == Abort ? 4 : mode == Undefined ? 5 : 0; }
static void setMode(Arm7 *cpu, uint32_t mode) {
    int from = bankOf(cpu->cpsr & 31), to = bankOf(mode);
    if (from != to) {
        // r8 to r12 are only the fast interrupt's own; all others share the user's.
        memcpy(cpu->banked[from == 1], cpu->r + 8, 20); memcpy(cpu->banked[from] + 5, cpu->r + 13, 8);
        memcpy(cpu->r + 8, cpu->banked[to == 1], 20); memcpy(cpu->r + 13, cpu->banked[to] + 5, 8);
    }
    cpu->cpsr = (cpu->cpsr & ~31u) | mode;
}
static void setStatus(Arm7 *cpu, uint32_t value) { setMode(cpu, (value & 31) | 16); cpu->cpsr = value | 16; }
static void enter(Arm7 *cpu, uint32_t mode, uint32_t vector, uint32_t back) {
    uint32_t status = cpu->cpsr;
    setMode(cpu, mode);
    cpu->spsr[bankOf(mode)] = status;
    cpu->cpsr |= NoIrq | (mode == Fast ? NoFiq : 0);
    cpu->r[14] = back; cpu->r[15] = vector;
}
void arm7Reset(Arm7 *cpu) {
    memset(cpu->r, 0, sizeof cpu->r); memset(cpu->banked, 0, sizeof cpu->banked); memset(cpu->spsr, 0, sizeof cpu->spsr);
    cpu->cpsr = Supervisor | NoIrq | NoFiq;
    cpu->isAsked = 0;
}

static uint32_t turned(uint32_t value, uint32_t by) { return by & 31 ? value >> (by & 31) | value << (32 - (by & 31)) : value; }
static uint32_t readWord(Arm7 *cpu, uint32_t address) { // from an odd place: the word there, turned
    uint32_t value;
    if (address < 0x800000) memcpy(&value, cpu->ram + (address & cpu->ramMask & ~3u), 4); else value = cpu->read(cpu->board, address & ~3u, 4);
    return turned(value, (address & 3) * 8);
}
static void writeWord(Arm7 *cpu, uint32_t address, uint32_t value) { if (address < 0x800000) memcpy(cpu->ram + (address & cpu->ramMask & ~3u), &value, 4); else cpu->write(cpu->board, address & ~3u, value, 4); }
static uint32_t readByte(Arm7 *cpu, uint32_t address) { return address < 0x800000 ? cpu->ram[address & cpu->ramMask] : cpu->read(cpu->board, address, 1) & 255; }
static void writeByte(Arm7 *cpu, uint32_t address, uint32_t value) { if (address < 0x800000) cpu->ram[address & cpu->ramMask] = (uint8_t)value; else cpu->write(cpu->board, address, value & 255, 1); }

static int isMet(uint32_t status, uint32_t condition) {
    int n = status >> 31, z = status >> 30 & 1, c = status >> 29 & 1, v = status >> 28 & 1, is;
    switch (condition >> 1) {
    case 0: is = z; break;
    case 1: is = c; break;
    case 2: is = n; break;
    case 3: is = v; break;
    case 4: is = c && !z; break;
    case 5: is = n == v; break;
    case 6: is = !z && n == v; break;
    default: return condition == 14;
    }
    return is != (int)(condition & 1);
}

// A register, moved: the second operand. `carry` is C before, and what comes out after. r15 is 8 further on, or 12 if a register says how far.
static uint32_t shifted(const Arm7 *cpu, uint32_t n, uint32_t at, uint32_t *carry) {
    uint32_t kind = n >> 5 & 3, by, value = cpu->r[n & 15], byRegister = n >> 4 & 1;
    if ((n & 15) == 15) value = at + (byRegister ? 12 : 8);
    if (byRegister) { by = (n >> 8 & 15) == 15 ? (at + 12) & 255 : cpu->r[n >> 8 & 15] & 255; if (!by) return value; }
    else {
        by = n >> 7 & 31;
        if (!by) {
            if (kind == 0) return value;
            if (kind == 3) { uint32_t top = *carry << 31; *carry = value & 1; return value >> 1 | top; }
            by = 32;
        }
    }
    switch (kind) {
    case 0: *carry = by <= 32 ? value >> (32 - by) & 1 : 0; return by < 32 ? value << by : 0;
    case 1: *carry = by <= 32 ? value >> (by - 1) & 1 : 0; return by < 32 ? value >> by : 0;
    case 2: if (by > 31) { *carry = value >> 31; return 0u - (value >> 31); } *carry = value >> (by - 1) & 1; return (uint32_t)((int32_t)value >> by);
    }
    value = turned(value, by);
    *carry = value >> 31;
    return value;
}

static uint32_t sum(uint32_t a, uint32_t b, uint32_t carry, uint32_t *flags) {
    uint64_t all = (uint64_t)a + b + carry;
    uint32_t result = (uint32_t)all;
    *flags = (all >> 32 ? C : 0) | ((a ^ result) & (b ^ result) & N ? V : 0);
    return result;
}

static void calculate(Arm7 *cpu, uint32_t n, uint32_t at) {
    uint32_t operation = n >> 21 & 15, first = n >> 16 & 15, to = n >> 12 & 15, setsFlags = n >> 20 & 1, carry = cpu->cpsr >> 29 & 1, before = carry, b, flags = cpu->cpsr & V, result;
    uint32_t a = first == 15 ? at + (!(n >> 25 & 1) && n >> 4 & 1 ? 12 : 8) : cpu->r[first];
    if (n >> 25 & 1) { uint32_t by = n >> 7 & 30; b = turned(n & 255, by); if (by) carry = b >> 31; } else b = shifted(cpu, n, at, &carry);
    int isLogical = 1;
    switch (operation) {
    case 0: case 8: result = a & b; break;
    case 1: case 9: result = a ^ b; break;
    case 2: case 10: result = sum(a, ~b, 1, &flags); isLogical = 0; break;
    case 3: result = sum(b, ~a, 1, &flags); isLogical = 0; break;
    case 4: case 11: result = sum(a, b, 0, &flags); isLogical = 0; break;
    case 5: result = sum(a, b, before, &flags); isLogical = 0; break;
    case 6: result = sum(a, ~b, before, &flags); isLogical = 0; break;
    case 7: result = sum(b, ~a, before, &flags); isLogical = 0; break;
    case 12: result = a | b; break;
    case 13: result = b; break;
    case 14: result = a & ~b; break;
    default: result = ~b;
    }
    if (isLogical) flags |= carry ? C : 0;
    if (operation < 8 || operation > 11) {
        if (to == 15) { // with the flags it goes back from an exception
            if (setsFlags) { int bank = bankOf(cpu->cpsr & 31); if (bank) setStatus(cpu, cpu->spsr[bank]); }
            cpu->r[15] = result & ~3u;
            return;
        }
        cpu->r[to] = result;
    }
    if (setsFlags) cpu->cpsr = (cpu->cpsr & 0x0FFFFFFF) | flags | (result & N) | (result ? 0 : Z);
}

static void moveOne(Arm7 *cpu, uint32_t n, uint32_t at) { // LDR and STR
    uint32_t base = n >> 16 & 15, to = n >> 12 & 15, carry = cpu->cpsr >> 29 & 1, by = n >> 25 & 1 ? shifted(cpu, n & ~0x10u, at, &carry) : n & 0xFFF;
    uint32_t start = base == 15 ? at + 8 : cpu->r[base], moved = n >> 23 & 1 ? start + by : start - by, address = n >> 24 & 1 ? moved : start;
    int writesBack = !(n >> 24 & 1) || n >> 21 & 1;
    if (n >> 20 & 1) {
        uint32_t value = n >> 22 & 1 ? readByte(cpu, address) : readWord(cpu, address);
        if (writesBack && base != 15) cpu->r[base] = moved;
        if (to == 15) cpu->r[15] = value & ~3u; else cpu->r[to] = value;
    } else {
        uint32_t value = to == 15 ? at + 12 : cpu->r[to];
        if (n >> 22 & 1) writeByte(cpu, address, value); else writeWord(cpu, address, value);
        if (writesBack && base != 15) cpu->r[base] = moved;
    }
}

static void moveMany(Arm7 *cpu, uint32_t n, uint32_t at) { // LDM and STM
    uint32_t base = n >> 16 & 15, list = n & 0xFFFF, isUp = n >> 23 & 1, isBefore = n >> 24 & 1, isLoaded = n >> 20 & 1, count = 0, start = cpu->r[base], status = cpu->cpsr;
    for (uint32_t rest = list; rest; rest &= rest - 1) count++;
    if (!list) { list = 1 << 15; count = 16; }      // as the ARM7 does it: only r15, but room for all
    uint32_t end = isUp ? start + count * 4 : start - count * 4, address = isUp ? start + isBefore * 4 : end + !isBefore * 4;
    int isOther = n >> 22 & 1 && !(isLoaded && list >> 15 & 1), isFirst = 1;       // the user's registers, whatever mode it is
    if (isOther) setMode(cpu, User);
    if (isLoaded && n >> 21 & 1) { if (isOther) { setMode(cpu, status & 31); cpu->r[base] = end; setMode(cpu, User); } else cpu->r[base] = end; }
    for (uint32_t index = 0; index < 16; index++) {
        if (!(list >> index & 1)) continue;
        if (isLoaded) { uint32_t value = readWord(cpu, address & ~3u); cpu->r[index] = index == 15 ? value & ~3u : value; }
        else {
            writeWord(cpu, address, index == 15 ? at + 12 : cpu->r[index]);
            if (isFirst && n >> 21 & 1) { if (isOther) { setMode(cpu, status & 31); cpu->r[base] = end; setMode(cpu, User); } else cpu->r[base] = end; }
        }
        isFirst = 0;
        address += 4;
    }
    if (isOther) setMode(cpu, status & 31);
    if (n >> 22 & 1 && isLoaded && list >> 15 & 1) { int bank = bankOf(cpu->cpsr & 31); if (bank) setStatus(cpu, cpu->spsr[bank]); }
}

void arm7Run(Arm7 *cpu, uint32_t steps) {
    for (uint64_t until = cpu->steps + steps; cpu->steps < until; cpu->steps++) {
        if (cpu->isAsked && !(cpu->cpsr & NoFiq)) enter(cpu, Fast, 0x1C, cpu->r[15] + 4);
        uint32_t at = cpu->r[15], n;
        if (at < 0x800000) memcpy(&n, cpu->ram + (at & cpu->ramMask), 4); else n = cpu->read(cpu->board, at, 4);
        cpu->r[15] = at + 4;
        if (n >> 28 != 14 && !isMet(cpu->cpsr, n >> 28)) continue;
        switch (n >> 25 & 7) {
        case 0:
            if ((n & 0x0FC000F0) == 0x90) { // MUL and MLA
                uint32_t result = cpu->r[n & 15] * cpu->r[n >> 8 & 15] + (n >> 21 & 1 ? cpu->r[n >> 12 & 15] : 0), to = n >> 16 & 15;
                if (to != 15) cpu->r[to] = result;
                if (n >> 20 & 1) cpu->cpsr = (cpu->cpsr & ~(uint32_t)(N | Z)) | (result & N) | (result ? 0 : Z);
                continue;
            }
            if ((n & 0x0FB00FF0) == 0x01000090) { // SWP
                uint32_t address = cpu->r[n >> 16 & 15], value = cpu->r[n & 15], before;
                if (n >> 22 & 1) { before = readByte(cpu, address); writeByte(cpu, address, value); } else { before = readWord(cpu, address); writeWord(cpu, address, value); }
                if ((n >> 12 & 15) != 15) cpu->r[n >> 12 & 15] = before;
                continue;
            }
            /* fall through */
        case 1:
            if ((n & 0x01900000) == 0x01000000) { // comparing without flags: the status
                int bank = bankOf(cpu->cpsr & 31);
                if (n >> 21 & 1) {
                    uint32_t value = n >> 25 & 1 ? turned(n & 255, n >> 7 & 30) : cpu->r[n & 15], mask = (n >> 16 & 1 ? 0xFF : 0) | (n >> 19 & 1 ? 0xFF000000u : 0);
                    if (n >> 22 & 1) { if (bank) cpu->spsr[bank] = (cpu->spsr[bank] & ~mask) | (value & mask); }
                    else { if ((cpu->cpsr & 31) == User) mask &= 0xF0000000u; setStatus(cpu, (cpu->cpsr & ~mask) | (value & mask)); }
                } else if ((n >> 12 & 15) != 15) cpu->r[n >> 12 & 15] = n >> 22 & 1 ? bank ? cpu->spsr[bank] : cpu->cpsr : cpu->cpsr;
                continue;
            }
            calculate(cpu, n, at);
            continue;
        case 3: if (n >> 4 & 1) { enter(cpu, Undefined, 4, at + 4); continue; }
            /* fall through */
        case 2: moveOne(cpu, n, at); continue;
        case 4: moveMany(cpu, n, at); continue;
        case 5:
            if (n >> 24 & 1) cpu->r[14] = at + 4;
            cpu->r[15] = at + 8 + (uint32_t)((int32_t)(n << 8) >> 6);
            continue;
        case 7: if (n >> 24 & 1) { enter(cpu, Supervisor, 8, at + 4); continue; }
        }
        enter(cpu, Undefined, 4, at + 4);           // there is no other processor beside it
    }
}
