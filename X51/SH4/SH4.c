// The SH-4 of SH4.h, one instruction after the other. An instruction that goes wrong says so in `fault`, before it has changed
// anything, and sh4Run then goes where the program wants to hear of it.
#include <math.h>
#include <string.h>
#include "SH4.h"
#include "Floats.h"

enum { ReadError = 0x0E0, WriteError = 0x100, FloatFault = 0x120, Trap = 0x160, Illegal = 0x180, IllegalInSlot = 0x1A0, NoFloatsNow = 0x800, NoFloatsInSlot = 0x820 };

// MARK: - The status register

uint32_t sh4Status(const SH4 *cpu) { return cpu->sr | cpu->t; }

void sh4SetStatus(SH4 *cpu, uint32_t status) {
    int was = (cpu->sr & (SH4Bank | SH4Privileged)) == (SH4Bank | SH4Privileged), is = (status & (SH4Bank | SH4Privileged)) == (SH4Bank | SH4Privileged);
    if (was != is) for (int index = 0; index < 8; index++) { uint32_t one = cpu->r[index]; cpu->r[index] = cpu->otherR[index]; cpu->otherR[index] = one; }
    cpu->sr = status & 0x700083F2;
    cpu->t = status & 1;
}

void sh4SetFloatStatus(SH4 *cpu, uint32_t status) {
    if ((cpu->fpscr ^ status) & SH4FloatBank) for (int index = 0; index < 16; index++) { uint32_t one = cpu->f[index]; cpu->f[index] = cpu->f[index + 16]; cpu->f[index + 16] = one; }
    cpu->fpscr = status & 0x003FFFFF;
}

// MARK: - Memory

static uint32_t get(const uint8_t *from, int bytes) {
    return bytes == 1 ? from[0] : bytes == 2 ? (uint32_t)from[0] | (uint32_t)from[1] << 8 : (uint32_t)from[0] | (uint32_t)from[1] << 8 | (uint32_t)from[2] << 16 | (uint32_t)from[3] << 24;
}
static void put(uint8_t *to, uint32_t value, int bytes) { for (int index = 0; index < bytes; index++) to[index] = (uint8_t)(value >> index * 8); }

// Whether the program may go there; size: what the address has to be a multiple of.
static int isRight(SH4 *cpu, uint32_t address, uint32_t size, uint32_t fault) {
    if (!(address & (size - 1)) && (address < 0x80000000 || cpu->sr & SH4Privileged || (address >> 26 == 0x38 && !(cpu->mmucr & 0x200)))) return 1;
    cpu->fault = fault;
    cpu->tea = address;
    cpu->pteh = (cpu->pteh & 0x3FF) | (address & ~0x3FFu);
    return 0;
}

static uint32_t *ownRegister(SH4 *cpu, uint32_t address) {
    switch (address - 0xFF000000) {
    case 0x00: return &cpu->pteh; case 0x04: return &cpu->ptel; case 0x08: return &cpu->ttb; case 0x0C: return &cpu->tea; case 0x10: return &cpu->mmucr; case 0x1C: return &cpu->ccr;
    case 0x20: return &cpu->tra; case 0x24: return &cpu->expevt; case 0x28: return &cpu->intevt; case 0x34: return &cpu->ptea; case 0x38: return &cpu->qacr[0]; case 0x3C: return &cpu->qacr[1];
    default: return NULL;
    }
}

static uint32_t readAt(SH4 *cpu, uint32_t address, int bytes) { // which is right
    if (address < 0xE0000000) {
        address &= 0x1FFFFFFF;
        const uint8_t *page = cpu->reads[address >> 20];
        if (page) return get(page + (address & 0xFFFFF), bytes);
    } else if (address < 0xE4000000) return get(cpu->queues[address >> 5 & 1] + (address & 31), bytes);
    else { const uint32_t *own = ownRegister(cpu, address); if (own) return *own; }
    return cpu->bus.read ? cpu->bus.read(cpu->bus.context, address, bytes) : 0;
}
static void writeAt(SH4 *cpu, uint32_t address, uint32_t value, int bytes) {
    if (address < 0xE0000000) {
        address &= 0x1FFFFFFF;
        uint8_t *page = cpu->writes[address >> 20];
        if (page) { put(page + (address & 0xFFFFF), value, bytes); return; }
    } else if (address < 0xE4000000) { put(cpu->queues[address >> 5 & 1] + (address & 31), value, bytes); return; }
    else {
        uint32_t *own = ownRegister(cpu, address);
        if (own) { *own = own == &cpu->ccr ? value & ~0x808u : own == &cpu->mmucr ? value & ~4u : value; return; }    // without what only empties the caches and the TLB
    }
    if (cpu->bus.write) cpu->bus.write(cpu->bus.context, address, bytes == 4 ? value : value & ((1u << bytes * 8) - 1), bytes);
}

static int load(SH4 *cpu, uint32_t address, int bytes, uint32_t *value) { // 0: it goes wrong
    if (!isRight(cpu, address, (uint32_t)bytes, ReadError)) return 0;
    *value = readAt(cpu, address, bytes);
    return 1;
}
static int store(SH4 *cpu, uint32_t address, int bytes, uint32_t value) {
    if (!isRight(cpu, address, (uint32_t)bytes, WriteError)) return 0;
    writeAt(cpu, address, value, bytes);
    return 1;
}
static uint32_t extended(uint32_t value, int bytes) { return bytes == 1 ? (uint32_t)(int8_t)value : bytes == 2 ? (uint32_t)(int16_t)value : value; }
static void loadExtended(SH4 *cpu, uint32_t address, int bytes, uint32_t *to) { uint32_t value; if (load(cpu, address, bytes, &value)) *to = extended(value, bytes); }

static int fetch(SH4 *cpu, uint32_t address, uint32_t *op) {
    if (address & 1 || (address >= 0x80000000 && !(cpu->sr & SH4Privileged)) || address >= 0xE0000000) { cpu->fault = ReadError; cpu->tea = address; cpu->pteh = (cpu->pteh & 0x3FF) | (address & ~0x3FFu); return 0; }
    *op = readAt(cpu, address, 2) & 0xFFFF;
    return 1;
}

static void sendQueue(SH4 *cpu, uint32_t address) { // PREF
    if (address >> 26 != 0x38) return;
    if (!isRight(cpu, address & ~3u, 4, WriteError)) return;
    int which = address >> 5 & 1;
    const uint8_t *queue = cpu->queues[which];
    uint32_t to = (cpu->qacr[which] & 0x1C) << 24 | (address & 0x03FFFFE0);
    uint8_t *page = cpu->writes[to >> 20];
    if (page) memcpy(page + (to & 0xFFFFF), queue, 32);
    else if (cpu->bus.writeQueue) cpu->bus.writeQueue(cpu->bus.context, to, queue);
    else for (uint32_t index = 0; index < 32; index += 4) writeAt(cpu, to + index, get(queue + index, 4), 4);
}

// MARK: - Instructions

static void perform(SH4 *cpu, uint32_t op);

static void illegal(SH4 *cpu) { cpu->fault = cpu->isInSlot ? IllegalInSlot : Illegal; }
static int isPrivileged(SH4 *cpu) { if (cpu->sr & SH4Privileged) return 1; illegal(cpu); return 0; }
// What may not follow a branch. The PC is another one there already.
static int isAlone(SH4 *cpu) { if (!cpu->isInSlot) return 1; cpu->fault = IllegalInSlot; return 0; }

// The instruction after the branch, and then to `target`. status: a new one for in between, or NULL.
static void branch(SH4 *cpu, uint32_t target, const uint32_t *status) {
    uint32_t op;
    if (!fetch(cpu, cpu->at + 2, &op)) return;
    if (status) sh4SetStatus(cpu, *status);
    cpu->isInSlot = 1;
    perform(cpu, op);
    cpu->isInSlot = 0;
    cpu->steps++;
    cpu->pc = target;
}
static void call(SH4 *cpu, uint32_t target) {
    uint32_t before = cpu->pr;
    cpu->pr = cpu->at + 4;
    branch(cpu, target, NULL);
    if (cpu->fault) cpu->pr = before;
}

static void divideStep(SH4 *cpu, int m, int n) {
    uint32_t wasQ = cpu->sr >> 8 & 1, ownM = cpu->sr >> 9 & 1, by = cpu->r[m], q = cpu->r[n] >> 31, before = cpu->r[n] << 1 | cpu->t, after, carries;
    if (wasQ == ownM) { after = before - by; carries = after > before; } else { after = before + by; carries = after < before; }
    cpu->r[n] = after;
    q ^= ownM ^ carries;
    cpu->sr = (cpu->sr & ~(uint32_t)SH4Q) | q << 8;
    cpu->t = q == ownM;
}

static int loadBoth(SH4 *cpu, int m, int n, int bytes, uint32_t *one, uint32_t *other) { // @Rn+ first, then @Rm+, which may be the same register
    uint32_t size = (uint32_t)bytes;
    if (!load(cpu, cpu->r[n], bytes, other) || !load(cpu, cpu->r[m] + (m == n ? size : 0), bytes, one)) return 0;
    cpu->r[n] += size;
    cpu->r[m] += size;
    return 1;
}
static void accumulateLong(SH4 *cpu, int m, int n) {
    uint32_t one, other;
    if (!loadBoth(cpu, m, n, 4, &one, &other)) return;
    int64_t product = (int64_t)(int32_t)one * (int32_t)other;
    uint64_t sum = (uint64_t)cpu->mach << 32 | cpu->macl;
    if (cpu->sr & SH4S) {
        const int64_t most = 0x7FFFFFFFFFFF;
        int64_t result = ((int64_t)(sum << 16) >> 16) + product;
        result = result > most ? most : result < -most - 1 ? -most - 1 : result;
        cpu->mach = (cpu->mach & 0xFFFF0000) | ((uint32_t)((uint64_t)result >> 32) & 0xFFFF);
        cpu->macl = (uint32_t)result;
        return;
    }
    sum += (uint64_t)product;
    cpu->mach = (uint32_t)(sum >> 32);
    cpu->macl = (uint32_t)sum;
}
static void accumulateWord(SH4 *cpu, int m, int n) {
    uint32_t one, other;
    if (!loadBoth(cpu, m, n, 2, &one, &other)) return;
    int64_t product = (int32_t)(int16_t)one * (int32_t)(int16_t)other;
    if (cpu->sr & SH4S) {
        int64_t sum = (int32_t)cpu->macl + product;
        if (sum > INT32_MAX || sum < INT32_MIN) { cpu->mach |= 1; sum = sum < 0 ? INT32_MIN : INT32_MAX; }
        cpu->macl = (uint32_t)sum;
        return;
    }
    uint64_t sum = ((uint64_t)cpu->mach << 32 | cpu->macl) + (uint64_t)product;
    cpu->mach = (uint32_t)(sum >> 32);
    cpu->macl = (uint32_t)sum;
}

static int hasFloats(SH4 *cpu) { if (!(cpu->sr & SH4NoFloats)) return 1; cpu->fault = cpu->isInSlot ? NoFloatsInSlot : NoFloatsNow; return 0; }

// What STC, STS, LDC and LDS have in common: a register by the middle digit of the instruction, for the first group (…2, …3, …E, …7) and the second (…A, …2, …6).
static uint32_t *controlRegister(SH4 *cpu, uint32_t which) { // NULL: SR, or none
    if (which & 8) return &cpu->otherR[which & 7];
    uint32_t *const all[5] = { NULL, &cpu->gbr, &cpu->vbr, &cpu->ssr, &cpu->spc };
    return which < 5 ? all[which] : NULL;
}
static uint32_t *systemRegister(SH4 *cpu, uint32_t which) {
    switch (which) {
    case 0: return &cpu->mach; case 1: return &cpu->macl; case 2: return &cpu->pr; case 3: return &cpu->sgr; case 5: return &cpu->fpul; case 6: return &cpu->fpscr; case 15: return &cpu->dbr;
    default: return NULL;
    }
}
static int mayUse(SH4 *cpu, uint32_t which, int isControl) { // whether there is such a register, and the program may have it now
    if (isControl ? which > 4 && which < 8 : !systemRegister(cpu, which)) { illegal(cpu); return 0; }
    if (isControl ? which != 1 : which == 3 || which == 15) return isPrivileged(cpu);
    return isControl || (which != 5 && which != 6) || hasFloats(cpu);
}
static uint32_t valueOf(SH4 *cpu, uint32_t which, int isControl) { return isControl ? which ? *controlRegister(cpu, which) : sh4Status(cpu) : *systemRegister(cpu, which); }
static void setRegister(SH4 *cpu, uint32_t which, int isControl, uint32_t value) {
    if (isControl && !which) sh4SetStatus(cpu, value); else if (isControl) *controlRegister(cpu, which) = value; else if (which == 6) sh4SetFloatStatus(cpu, value); else *systemRegister(cpu, which) = value;
}
static void storeRegister(SH4 *cpu, uint32_t which, int isControl, int n) { if (mayUse(cpu, which, isControl) && store(cpu, cpu->r[n] - 4, 4, valueOf(cpu, which, isControl))) cpu->r[n] -= 4; }
static void loadRegister(SH4 *cpu, uint32_t which, int isControl, int m, int isFromMemory) {
    uint32_t value = cpu->r[m];
    if (isControl && !which && !isAlone(cpu)) return;
    if (!isControl && which == 3) { illegal(cpu); return; }            // SGR is only read
    if (!mayUse(cpu, which, isControl) || (isFromMemory && !load(cpu, cpu->r[m], 4, &value))) return;
    if (isFromMemory) cpu->r[m] += 4;
    setRegister(cpu, which, isControl, value);
}

static void performFirst(SH4 *cpu, uint32_t op, int m, int n) { // 0…
    uint32_t *r = cpu->r;
    switch (op & 15) {
    case 2: if (mayUse(cpu, op >> 4 & 15, 1)) r[n] = valueOf(cpu, op >> 4 & 15, 1); return;
    case 3:
        switch (op >> 4 & 15) {
        case 0: if (isAlone(cpu)) call(cpu, cpu->at + 4 + r[n]); return;
        case 2: if (isAlone(cpu)) branch(cpu, cpu->at + 4 + r[n], NULL); return;
        case 8: sendQueue(cpu, r[n]); return;
        case 9: case 10: case 11: return;           // the caches are not there
        case 12: store(cpu, r[n], 4, r[0]); return;
        default: illegal(cpu); return;
        }
    case 4: store(cpu, r[0] + r[n], 1, r[m]); return;
    case 5: store(cpu, r[0] + r[n], 2, r[m]); return;
    case 6: store(cpu, r[0] + r[n], 4, r[m]); return;
    case 7: cpu->macl = r[n] * r[m]; return;
    case 8:
        switch (op & 0xFFF) {
        case 0x008: cpu->t = 0; return;
        case 0x018: cpu->t = 1; return;
        case 0x028: cpu->mach = cpu->macl = 0; return;
        case 0x038:
            if (isPrivileged(cpu)) { uint32_t *entry = cpu->tlb[cpu->mmucr >> 10 & 63]; entry[0] = cpu->pteh; entry[1] = cpu->ptel; entry[2] = cpu->ptea; }
            return;
        case 0x048: cpu->sr &= ~(uint32_t)SH4S; return;
        case 0x058: cpu->sr |= SH4S; return;
        default: illegal(cpu); return;
        }
    case 9:
        if ((op & 0xFF) == 0x29) r[n] = cpu->t;
        else if ((op & 0xFFF) == 0x19) { cpu->sr &= ~(uint32_t)(SH4Q | SH4M); cpu->t = 0; }
        else if ((op & 0xFFF) != 0x09) illegal(cpu);
        return;
    case 10: if (mayUse(cpu, op >> 4 & 15, 0)) r[n] = valueOf(cpu, op >> 4 & 15, 0); return;
    case 11:
        if (op == 0x000B) { if (isAlone(cpu)) branch(cpu, cpu->pr, NULL); }
        else if (op == 0x001B) { if (isPrivileged(cpu)) cpu->isAsleep = 1; }
        else if (op == 0x002B) { if (isAlone(cpu) && isPrivileged(cpu)) { uint32_t status = cpu->ssr; branch(cpu, cpu->spc, &status); } }
        else illegal(cpu);
        return;
    case 12: loadExtended(cpu, r[0] + r[m], 1, &r[n]); return;
    case 13: loadExtended(cpu, r[0] + r[m], 2, &r[n]); return;
    case 14: loadExtended(cpu, r[0] + r[m], 4, &r[n]); return;
    case 15: accumulateLong(cpu, m, n); return;
    default: illegal(cpu); return;
    }
}

static void performSecond(SH4 *cpu, uint32_t op, int m, int n) { // 2…
    uint32_t *r = cpu->r, value = r[m];
    switch (op & 15) {
    case 0: case 1: case 2: store(cpu, r[n], 1 << (op & 3), value); return;
    case 4: case 5: case 6: { uint32_t size = 1u << (op & 3); if (store(cpu, r[n] - size, (int)size, value)) r[n] -= size; return; }
    case 7: { uint32_t q = r[n] >> 31, own = value >> 31; cpu->sr = (cpu->sr & ~(uint32_t)(SH4Q | SH4M)) | q << 8 | own << 9; cpu->t = q ^ own; return; }
    case 8: cpu->t = !(r[n] & value); return;
    case 9: r[n] &= value; return;
    case 10: r[n] ^= value; return;
    case 11: r[n] |= value; return;
    case 12: { uint32_t other = r[n] ^ value; cpu->t = !(other & 0xFF) || !(other & 0xFF00) || !(other & 0xFF0000) || !(other & 0xFF000000); return; }
    case 13: r[n] = r[n] >> 16 | value << 16; return;
    case 14: cpu->macl = (r[n] & 0xFFFF) * (value & 0xFFFF); return;
    case 15: cpu->macl = (uint32_t)((int32_t)(int16_t)r[n] * (int32_t)(int16_t)value); return;
    default: illegal(cpu); return;
    }
}

static void performThird(SH4 *cpu, uint32_t op, int m, int n) { // 3…
    uint32_t *r = cpu->r, one = r[n], other = r[m];
    switch (op & 15) {
    case 0: cpu->t = one == other; return;
    case 2: cpu->t = one >= other; return;
    case 3: cpu->t = (int32_t)one >= (int32_t)other; return;
    case 4: divideStep(cpu, m, n); return;
    case 5: { uint64_t product = (uint64_t)one * other; cpu->mach = (uint32_t)(product >> 32); cpu->macl = (uint32_t)product; return; }
    case 6: cpu->t = one > other; return;
    case 7: cpu->t = (int32_t)one > (int32_t)other; return;
    case 8: r[n] = one - other; return;
    case 10: { uint64_t result = (uint64_t)one - other - cpu->t; r[n] = (uint32_t)result; cpu->t = result >> 32 & 1; return; }
    case 11: r[n] = one - other; cpu->t = ((one ^ other) & (one ^ r[n])) >> 31; return;
    case 12: r[n] = one + other; return;
    case 13: { uint64_t product = (uint64_t)((int64_t)(int32_t)one * (int32_t)other); cpu->mach = (uint32_t)(product >> 32); cpu->macl = (uint32_t)product; return; }
    case 14: { uint64_t result = (uint64_t)one + other + cpu->t; r[n] = (uint32_t)result; cpu->t = result >> 32 & 1; return; }
    case 15: r[n] = one + other; cpu->t = (~(one ^ other) & (one ^ r[n])) >> 31; return;
    default: illegal(cpu); return;
    }
}

static void performFourth(SH4 *cpu, uint32_t op, int m, int n) { // 4…
    uint32_t *r = cpu->r, value = r[n], by = r[m];
    switch (op & 15) {
    case 2: storeRegister(cpu, op >> 4 & 15, 0, n); return;
    case 3: storeRegister(cpu, op >> 4 & 15, 1, n); return;
    case 6: loadRegister(cpu, op >> 4 & 15, 0, n, 1); return;
    case 7: loadRegister(cpu, op >> 4 & 15, 1, n, 1); return;
    case 10: loadRegister(cpu, op >> 4 & 15, 0, n, 0); return;
    case 14: loadRegister(cpu, op >> 4 & 15, 1, n, 0); return;
    case 12: r[n] = !(by >> 31) ? value << (by & 31) : by & 31 ? (uint32_t)((int32_t)value >> (32 - (by & 31))) : (uint32_t)((int32_t)value >> 31); return;
    case 13: r[n] = !(by >> 31) ? value << (by & 31) : by & 31 ? value >> (32 - (by & 31)) : 0; return;
    case 15: accumulateWord(cpu, m, n); return;
    default: break;
    }
    switch (op & 0xFF) {
    case 0x00: case 0x20: cpu->t = value >> 31; r[n] = value << 1; return;
    case 0x01: cpu->t = value & 1; r[n] = value >> 1; return;
    case 0x21: cpu->t = value & 1; r[n] = (uint32_t)((int32_t)value >> 1); return;
    case 0x04: cpu->t = value >> 31; r[n] = value << 1 | value >> 31; return;
    case 0x05: cpu->t = value & 1; r[n] = value >> 1 | value << 31; return;
    case 0x24: r[n] = value << 1 | cpu->t; cpu->t = value >> 31; return;
    case 0x25: r[n] = value >> 1 | cpu->t << 31; cpu->t = value & 1; return;
    case 0x08: r[n] = value << 2; return;
    case 0x09: r[n] = value >> 2; return;
    case 0x18: r[n] = value << 8; return;
    case 0x19: r[n] = value >> 8; return;
    case 0x28: r[n] = value << 16; return;
    case 0x29: r[n] = value >> 16; return;
    case 0x10: r[n] = value - 1; cpu->t = !r[n]; return;
    case 0x11: cpu->t = (int32_t)value >= 0; return;
    case 0x15: cpu->t = (int32_t)value > 0; return;
    case 0x0B: if (isAlone(cpu)) call(cpu, value); return;
    case 0x2B: if (isAlone(cpu)) branch(cpu, value, NULL); return;
    case 0x1B: { uint32_t byte; if (load(cpu, value, 1, &byte) && store(cpu, value, 1, byte | 0x80)) cpu->t = !byte; return; }
    default: illegal(cpu); return;
    }
}

static void performSixth(SH4 *cpu, uint32_t op, int m, int n) { // 6…
    uint32_t *r = cpu->r, value = r[m];
    switch (op & 15) {
    case 0: case 1: case 2: loadExtended(cpu, value, 1 << (op & 3), &r[n]); return;
    case 3: r[n] = value; return;
    case 4: case 5: case 6: {
        uint32_t size = 1u << (op & 3), got;
        if (load(cpu, value, (int)size, &got)) { r[m] = value + size; r[n] = extended(got, (int)size); }
        return;
    }
    case 7: r[n] = ~value; return;
    case 8: r[n] = (value & 0xFFFF0000) | (value >> 8 & 0xFF) | (value & 0xFF) << 8; return;
    case 9: r[n] = value >> 16 | value << 16; return;
    case 10: { uint64_t result = (uint64_t)0 - value - cpu->t; r[n] = (uint32_t)result; cpu->t = result >> 32 & 1; return; }
    case 11: r[n] = 0 - value; return;
    case 12: r[n] = value & 0xFF; return;
    case 13: r[n] = value & 0xFFFF; return;
    case 14: r[n] = extended(value, 1); return;
    default: r[n] = extended(value, 2); return;
    }
}

static void performEighth(SH4 *cpu, uint32_t op, int m) { // 8…
    uint32_t *r = cpu->r, low = op & 15, target = cpu->at + 4 + (uint32_t)((int32_t)(int8_t)op * 2);
    switch (op >> 8 & 15) {
    case 0: store(cpu, r[m] + low, 1, r[0]); return;
    case 1: store(cpu, r[m] + low * 2, 2, r[0]); return;
    case 4: loadExtended(cpu, r[m] + low, 1, &r[0]); return;
    case 5: loadExtended(cpu, r[m] + low * 2, 2, &r[0]); return;
    case 8: cpu->t = r[0] == (uint32_t)(int32_t)(int8_t)op; return;
    case 9: if (isAlone(cpu) && cpu->t) cpu->pc = target; return;
    case 11: if (isAlone(cpu) && !cpu->t) cpu->pc = target; return;
    case 13: if (isAlone(cpu)) branch(cpu, cpu->t ? target : cpu->at + 4, NULL); return;       // what follows belongs to it also if it does not jump
    case 15: if (isAlone(cpu)) branch(cpu, cpu->t ? cpu->at + 4 : target, NULL); return;
    default: illegal(cpu); return;
    }
}

static void performTwelfth(SH4 *cpu, uint32_t op) { // C…
    uint32_t *r = cpu->r, low = op & 0xFF, place = cpu->gbr + r[0], value;
    switch (op >> 8 & 15) {
    case 0: store(cpu, cpu->gbr + low, 1, r[0]); return;
    case 1: store(cpu, cpu->gbr + low * 2, 2, r[0]); return;
    case 2: store(cpu, cpu->gbr + low * 4, 4, r[0]); return;
    case 3: if (isAlone(cpu)) { cpu->tra = low << 2; cpu->fault = Trap; } return;
    case 4: loadExtended(cpu, cpu->gbr + low, 1, &r[0]); return;
    case 5: loadExtended(cpu, cpu->gbr + low * 2, 2, &r[0]); return;
    case 6: loadExtended(cpu, cpu->gbr + low * 4, 4, &r[0]); return;
    case 7: if (isAlone(cpu)) r[0] = (cpu->at & ~3u) + 4 + low * 4; return;
    case 8: cpu->t = !(r[0] & low); return;
    case 9: r[0] &= low; return;
    case 10: r[0] ^= low; return;
    case 11: r[0] |= low; return;
    case 12: if (load(cpu, place, 1, &value)) cpu->t = !(value & low); return;
    case 13: if (load(cpu, place, 1, &value)) store(cpu, place, 1, value & low); return;
    case 14: if (load(cpu, place, 1, &value)) store(cpu, place, 1, value ^ low); return;
    default: if (load(cpu, place, 1, &value)) store(cpu, place, 1, value | low); return;
    }
}

// MARK: - Instructions for floats

static int pairPlace(int number) { return (number & 14) | (number & 1) << 4; }     // of DR and XD in f
static int loadFloats(SH4 *cpu, uint32_t address, int n) { // one or two, as FPSCR says; 0: it goes wrong
    if (!(cpu->fpscr & SH4Pairs)) return load(cpu, address, 4, &cpu->f[n]);
    if (!isRight(cpu, address, 8, ReadError)) return 0;
    uint32_t *to = &cpu->f[pairPlace(n)];
    to[0] = readAt(cpu, address, 4);
    to[1] = readAt(cpu, address + 4, 4);
    return 1;
}
static int storeFloats(SH4 *cpu, uint32_t address, int m) {
    if (!(cpu->fpscr & SH4Pairs)) return store(cpu, address, 4, cpu->f[m]);
    if (!isRight(cpu, address, 8, WriteError)) return 0;
    const uint32_t *from = &cpu->f[pairPlace(m)];
    writeAt(cpu, address, from[0], 4);
    writeAt(cpu, address + 4, from[1], 4);
    return 1;
}

static void performSpecial(SH4 *cpu, uint32_t op, int n) { // F.…D
    int isDouble = (cpu->fpscr & SH4Double) != 0;
    uint32_t *f = cpu->f;
    switch (op >> 4 & 15) {
    case 0: f[n] = cpu->fpul; return;
    case 1: cpu->fpul = f[n]; return;
    case 2: fromInteger(cpu, n); return;
    case 3: toInteger(cpu, n); return;
    case 4: f[isDouble ? n & 14 : n] ^= SIGN; return;
    case 5: f[isDouble ? n & 14 : n] &= ~SIGN; return;
    case 6: squareRoot(cpu, isDouble ? n & 14 : n); return;
    case 7: if (isDouble) break; inverseRoot(cpu, n); return;
    case 8: if (isDouble) break; f[n] = 0; return;
    case 9: if (isDouble) break; f[n] = 0x3F800000; return;
    case 10: if (!isDouble) break; widen(cpu, n & 14); return;
    case 11: if (!isDouble) break; narrow(cpu, n & 14); return;
    case 14: { // FIPR
        if (isDouble) break;
        uint32_t found = 0, result = innerProduct(cpu, &f[(n & 3) * 4], 1, &f[n & 12], &found);
        if (conclude(cpu, found, IsOverflow | IsUnderflow | IsInexact)) f[(n & 12) + 3] = result;
        return;
    }
    case 15:
        if (op == 0xFBFD) { sh4SetFloatStatus(cpu, cpu->fpscr ^ SH4FloatBank); return; }
        if (op == 0xF3FD) { cpu->fpscr ^= SH4Pairs; return; }
        if (isDouble) break;
        if (!(n & 1)) { sineAndCosine(cpu, n); return; }
        if ((n & 3) == 1) { // FTRV
            uint32_t found = 0, results[4], *vector = &f[n & 12];
            for (int row = 0; row < 4; row++) results[row] = innerProduct(cpu, &f[16 + row], 4, vector, &found);
            if (conclude(cpu, found, IsInvalid | IsOverflow | IsUnderflow | IsInexact)) memcpy(vector, results, sizeof results);
            return;
        }
        break;
    default: break;
    }
    illegal(cpu);
}

static void performFloats(SH4 *cpu, uint32_t op, int m, int n) { // F…
    if (op == 0xFFFD) { illegal(cpu); return; }
    if (!hasFloats(cpu)) return;
    uint32_t *r = cpu->r, size = cpu->fpscr & SH4Pairs ? 8 : 4, kind = op & 15;
    switch (kind) {
    case 0: case 1: case 2: case 3: {
        static const enum Operation operations[4] = { DoAdd, DoSubtract, DoMultiply, DoDivide };
        if (cpu->fpscr & SH4Double) calculateDouble(cpu, operations[kind], m & 14, n & 14); else calculate(cpu, operations[kind], m, n);
        return;
    }
    case 4: case 5: compare(cpu, m, n, kind == 5); return;
    case 6: loadFloats(cpu, r[0] + r[m], n); return;
    case 7: storeFloats(cpu, r[0] + r[n], m); return;
    case 8: loadFloats(cpu, r[m], n); return;
    case 9: if (loadFloats(cpu, r[m], n)) r[m] += size; return;
    case 10: storeFloats(cpu, r[n], m); return;
    case 11: if (storeFloats(cpu, r[n] - size, m)) r[n] -= size; return;
    case 12:
        if (size == 4) cpu->f[n] = cpu->f[m];
        else { uint32_t pair[2]; memcpy(pair, &cpu->f[pairPlace(m)], 8); memcpy(&cpu->f[pairPlace(n)], pair, 8); }
        return;
    case 13: performSpecial(cpu, op, n); return;
    case 14: if (cpu->fpscr & SH4Double) illegal(cpu); else multiplyAndAdd(cpu, m, n); return;
    default: illegal(cpu); return;
    }
}

static void perform(SH4 *cpu, uint32_t op) {
    int n = op >> 8 & 15, m = op >> 4 & 15;
    uint32_t *r = cpu->r;
    switch (op >> 12) {
    case 0x0: performFirst(cpu, op, m, n); return;
    case 0x1: store(cpu, r[n] + (op & 15) * 4, 4, r[m]); return;
    case 0x2: performSecond(cpu, op, m, n); return;
    case 0x3: performThird(cpu, op, m, n); return;
    case 0x4: performFourth(cpu, op, m, n); return;
    case 0x5: loadExtended(cpu, r[m] + (op & 15) * 4, 4, &r[n]); return;
    case 0x6: performSixth(cpu, op, m, n); return;
    case 0x7: r[n] += (uint32_t)(int32_t)(int8_t)op; return;
    case 0x8: performEighth(cpu, op, m); return;
    case 0x9: if (isAlone(cpu)) loadExtended(cpu, cpu->at + 4 + (op & 0xFF) * 2, 2, &r[n]); return;
    case 0xA: if (isAlone(cpu)) branch(cpu, cpu->at + 4 + (uint32_t)((int32_t)(op << 20) >> 19), NULL); return;
    case 0xB: if (isAlone(cpu)) call(cpu, cpu->at + 4 + (uint32_t)((int32_t)(op << 20) >> 19)); return;
    case 0xC: performTwelfth(cpu, op); return;
    case 0xD: if (isAlone(cpu)) loadExtended(cpu, (cpu->at & ~3u) + 4 + (op & 0xFF) * 4, 4, &r[n]); return;
    case 0xE: r[n] = (uint32_t)(int32_t)(int8_t)op; return;
    default: performFloats(cpu, op, m, n); return;
    }
}

// MARK: - From one to the next

static void goAside(SH4 *cpu, uint32_t from, uint32_t offset) { // the program hears of something at VBR + offset, and goes on at `from` later
    cpu->spc = from;
    cpu->ssr = sh4Status(cpu);
    cpu->sgr = cpu->r[15];
    sh4SetStatus(cpu, cpu->ssr | SH4Privileged | SH4Bank | SH4Blocked);
    cpu->pc = cpu->vbr + offset;
}

static void restart(SH4 *cpu, uint32_t why) {
    sh4SetStatus(cpu, SH4Privileged | SH4Bank | SH4Blocked | SH4Mask);
    sh4SetFloatStatus(cpu, 0x00040001);
    cpu->vbr = cpu->mmucr = cpu->ccr = 0;
    cpu->expevt = why;
    cpu->pc = 0xA0000000;
    cpu->isAsleep = cpu->isInSlot = 0;
}

void sh4Reset(SH4 *cpu) {
    SH4 kept = *cpu;
    memset(cpu, 0, sizeof *cpu);
    memcpy(cpu->reads, kept.reads, sizeof cpu->reads);
    memcpy(cpu->writes, kept.writes, sizeof cpu->writes);
    cpu->bus = kept.bus;
    restart(cpu, 0);
}

void sh4Map(SH4 *cpu, uint32_t address, uint32_t byteCount, void *memory, int isReadOnly) {
    for (uint32_t offset = 0; offset < byteCount; offset += 1 << 20) {
        uint32_t page = ((address + offset) & 0x1FFFFFFF) >> 20;
        cpu->reads[page] = memory ? (uint8_t *)memory + offset : NULL;
        cpu->writes[page] = isReadOnly ? NULL : cpu->reads[page];
    }
}

void sh4Interrupt(SH4 *cpu, uint32_t level, uint32_t code) { cpu->interruptLevel = level; cpu->interruptCode = code; }

uint32_t sh4Run(SH4 *cpu, uint32_t count) {
    uint64_t start = cpu->steps;
    while (cpu->steps - start < count) {
        if (cpu->interruptLevel > (cpu->sr >> 4 & 15) && (cpu->isAsleep || !(cpu->sr & SH4Blocked))) {
            cpu->isAsleep = 0;
            cpu->intevt = cpu->interruptCode;
            goAside(cpu, cpu->pc, 0x600);
        }
        if (cpu->isAsleep) break;
        uint32_t op;
        cpu->at = cpu->pc;
        cpu->pc += 2;
        cpu->steps++;
        if (fetch(cpu, cpu->at, &op)) perform(cpu, op);
        if (cpu->fault) {
            uint32_t fault = cpu->fault;
            cpu->fault = 0;
            if (cpu->sr & SH4Blocked) restart(cpu, 0x020);          // nobody could hear of it
            else { cpu->expevt = fault; goAside(cpu, fault == Trap ? cpu->at + 2 : cpu->at, 0x100); }
        }
    }
    return (uint32_t)(cpu->steps - start);
}
