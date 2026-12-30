#include <stddef.h>
#include <string.h>
#include "Iop.h"

#define IOP_RAM 0x200000u
#define RS (code >> 21 & 31)
#define RT (code >> 16 & 31)
#define RD (code >> 11 & 31)
#define SA (code >> 6 & 31)
#define IMMEDIATE ((uint32_t)(int32_t)(int16_t)code)
#define S cpu->r[RS]
#define T cpu->r[RT]
#define ADDRESS (S + IMMEDIATE)

void iopReset(Iop *cpu) {
    memset(cpu->r, 0, sizeof cpu->r);
    cpu->hi = cpu->lo = cpu->cause = cpu->exceptionPc = cpu->badAddress = 0;
    cpu->status = 0x400000; cpu->pc = 0xBFC00000u; cpu->next = cpu->pc + 4;
    cpu->isSlot = cpu->hasNews = 0; cpu->loopAt = 1; cpu->cycles = 0; cpu->stopped = NULL;
}
static void except(Iop *cpu, uint32_t reason, uint32_t at, int isSlot) {
    cpu->cause = (cpu->cause & ~0x8000007Cu) | reason << 2 | (uint32_t)isSlot << 31;
    cpu->exceptionPc = isSlot ? at - 4 : at;
    cpu->status = (cpu->status & ~0x3Fu) | (cpu->status << 2 & 0x3C);
    cpu->pc = cpu->status & 0x400000 ? 0xBFC00180u : 0x80000080u;
    cpu->next = cpu->pc + 4; cpu->isSlot = 0;
}
void iopInterrupt(Iop *cpu, int isOn) { if (isOn) { cpu->cause |= 0x400; cpu->hasNews = 1; } else cpu->cause &= ~0x400u; }

static uint32_t load(Iop *cpu, uint32_t address, int size) {
    address &= 0x1FFFFFFF;
    if (address < 0x800000) { uint32_t value = 0; memcpy(&value, cpu->memory + (address & (IOP_RAM - 1)), (size_t)size); return value; }
    return cpu->read(cpu->board, address, size);
}
static void store(Iop *cpu, uint32_t address, uint32_t value, int size) {
    if (cpu->status & 0x10000) return;          // that is for the cache, which is not there
    if (address < 0xC0000000u) address &= 0x1FFFFFFF;
    if (address < 0x800000) memcpy(cpu->memory + (address & (IOP_RAM - 1)), &value, (size_t)size); else cpu->write(cpu->board, address, value, size);
}

#define JUMP(to) do { cpu->next = (to); cpu->isSlot = 1; } while (0)
#define BRANCH(isTaken) do { if (isTaken) { cpu->next = at + 4 + (IMMEDIATE << 2); if ((int16_t)code < 0 && (int16_t)code >= -16) lookForLoop(cpu, at, cpu->next); } cpu->isSlot = 1; } while (0)
#define RESULT(place, value) do { uint32_t result = (value); if (place) cpu->r[place] = result; } while (0)

// As in Ee.c, but here nothing may be read either: some places change when they are.
static void lookForLoop(Iop *cpu, uint32_t at, uint32_t to) {
    if (cpu->loopAt != at) {
        cpu->loopAt = at; cpu->loopSeen[0] = 1; cpu->isWaiting = (at & 0x1FFFFFFF) < 0x7FFFF0;
        for (uint32_t place = to; place <= at + 4 && cpu->isWaiting; place += 4) {
            uint32_t code;
            memcpy(&code, cpu->memory + (place & (IOP_RAM - 4)), 4);
            uint32_t group = code >> 26, number = code & 63;
            if (place != at && (group == 0 ? !(number < 8 || (number >= 0x20 && number < 0x2C)) : !(group >= 8 && group < 16))) cpu->isWaiting = 0;
        }
    }
    if (!cpu->isWaiting) return;
    uint32_t change = cpu->loopSeen[0];
    cpu->loopSeen[0] = 0;
    for (int number = 1; number < 32; number++) { change |= cpu->loopSeen[number] ^ cpu->r[number]; cpu->loopSeen[number] = cpu->r[number]; }
    if (!change && !cpu->hasNews && cpu->cycles < cpu->until) cpu->cycles = cpu->until - IOP_CYCLES;
}

static void step(Iop *cpu) {
    uint32_t at = cpu->pc, code, place = at & 0x1FFFFFFF;
    int isSlot = cpu->isSlot;
    if (place < 0x800000) memcpy(&code, cpu->memory + (place & (IOP_RAM - 4)), 4);
    else {
        const uint8_t *page = cpu->program(cpu->board, place);
        if (!page) { cpu->stopped = "The IOP has no program"; cpu->stoppedAt = at; return; }
        memcpy(&code, page + (place & 0xFFFC), 4);
    }
    cpu->pc = cpu->next; cpu->next += 4; cpu->isSlot = 0;
    switch (code >> 26) {
    case 0x00: switch (code & 63) {
        case 0x00: RESULT(RD, T << SA); break;
        case 0x02: RESULT(RD, T >> SA); break;
        case 0x03: RESULT(RD, (uint32_t)((int32_t)T >> SA)); break;
        case 0x04: RESULT(RD, T << (S & 31)); break;
        case 0x06: RESULT(RD, T >> (S & 31)); break;
        case 0x07: RESULT(RD, (uint32_t)((int32_t)T >> (S & 31))); break;
        case 0x08: JUMP(S); break;
        case 0x09: { uint32_t to = S; RESULT(RD, at + 8); JUMP(to); break; }
        case 0x0C: except(cpu, 8, at, isSlot); break;
        case 0x0D: except(cpu, 9, at, isSlot); break;
        case 0x10: RESULT(RD, cpu->hi); break;
        case 0x11: cpu->hi = S; break;
        case 0x12: RESULT(RD, cpu->lo); break;
        case 0x13: cpu->lo = S; break;
        case 0x18: { uint64_t product = (uint64_t)((int64_t)(int32_t)S * (int32_t)T); cpu->lo = (uint32_t)product; cpu->hi = (uint32_t)(product >> 32); break; }
        case 0x19: { uint64_t product = (uint64_t)S * T; cpu->lo = (uint32_t)product; cpu->hi = (uint32_t)(product >> 32); break; }
        case 0x1A:
            if (!T) { cpu->lo = (int32_t)S < 0 ? 1 : 0xFFFFFFFFu; cpu->hi = S; }
            else if (S == 0x80000000u && T == 0xFFFFFFFFu) { cpu->lo = S; cpu->hi = 0; }
            else { uint32_t over = S, under = T; cpu->lo = (uint32_t)((int32_t)over / (int32_t)under); cpu->hi = (uint32_t)((int32_t)over % (int32_t)under); }
            break;
        case 0x1B: if (!T) { cpu->lo = 0xFFFFFFFFu; cpu->hi = S; } else { uint32_t over = S, under = T; cpu->lo = over / under; cpu->hi = over % under; } break;
        case 0x20: { int32_t sum; if (__builtin_add_overflow((int32_t)S, (int32_t)T, &sum)) except(cpu, 12, at, isSlot); else RESULT(RD, (uint32_t)sum); break; }
        case 0x21: RESULT(RD, S + T); break;
        case 0x22: { int32_t rest; if (__builtin_sub_overflow((int32_t)S, (int32_t)T, &rest)) except(cpu, 12, at, isSlot); else RESULT(RD, (uint32_t)rest); break; }
        case 0x23: RESULT(RD, S - T); break;
        case 0x24: RESULT(RD, S & T); break;
        case 0x25: RESULT(RD, S | T); break;
        case 0x26: RESULT(RD, S ^ T); break;
        case 0x27: RESULT(RD, ~(S | T)); break;
        case 0x2A: RESULT(RD, (int32_t)S < (int32_t)T); break;
        case 0x2B: RESULT(RD, S < T); break;
        default: except(cpu, 10, at, isSlot); break;
        } break;
    case 0x01: { int isTaken = ((int32_t)S < 0) != (int)(RT & 1); if ((RT & 0x1E) == 0x10) cpu->r[31] = at + 8; BRANCH(isTaken); break; }
    case 0x02: { uint32_t to = ((at + 4) & 0xF0000000u) | (code & 0x3FFFFFF) << 2; JUMP(to); if (to <= at && at - to <= 64) lookForLoop(cpu, at, to); break; }
    case 0x03: cpu->r[31] = at + 8; JUMP(((at + 4) & 0xF0000000u) | (code & 0x3FFFFFF) << 2); break;
    case 0x04: BRANCH(S == T); break;
    case 0x05: BRANCH(S != T); break;
    case 0x06: BRANCH((int32_t)S <= 0); break;
    case 0x07: BRANCH((int32_t)S > 0); break;
    case 0x08: { int32_t sum; if (__builtin_add_overflow((int32_t)S, (int32_t)IMMEDIATE, &sum)) except(cpu, 12, at, isSlot); else RESULT(RT, (uint32_t)sum); break; }
    case 0x09: RESULT(RT, S + IMMEDIATE); break;
    case 0x0A: RESULT(RT, (int32_t)S < (int32_t)IMMEDIATE); break;
    case 0x0B: RESULT(RT, S < IMMEDIATE); break;
    case 0x0C: RESULT(RT, S & (code & 0xFFFF)); break;
    case 0x0D: RESULT(RT, S | (code & 0xFFFF)); break;
    case 0x0E: RESULT(RT, S ^ (code & 0xFFFF)); break;
    case 0x0F: RESULT(RT, code << 16); break;
    case 0x10:
        if (RS == 0) RESULT(RT, RD == 12 ? cpu->status : RD == 13 ? cpu->cause : RD == 14 ? cpu->exceptionPc : RD == 8 ? cpu->badAddress : RD == 15 ? 0x1F : 0);
        else if (RS == 4) { if (RD == 12) cpu->status = T; else if (RD == 13) cpu->cause = (cpu->cause & ~0x300u) | (T & 0x300); cpu->hasNews = 1; }
        else if (RS == 16 && (code & 63) == 0x10) { cpu->status = (cpu->status & ~0xFu) | (cpu->status >> 2 & 0xF); cpu->hasNews = 1; }
        else except(cpu, 10, at, isSlot);
        break;
    case 0x20: RESULT(RT, (uint32_t)(int32_t)(int8_t)load(cpu, ADDRESS, 1)); break;
    case 0x21: RESULT(RT, (uint32_t)(int32_t)(int16_t)load(cpu, ADDRESS, 2)); break;
    case 0x22: { uint32_t address = ADDRESS, shift = (3 - (address & 3)) * 8, memory = load(cpu, address & ~3u, 4); RESULT(RT, memory << shift | (shift ? T & ((1u << shift) - 1) : 0)); break; }
    case 0x23: RESULT(RT, load(cpu, ADDRESS, 4)); break;
    case 0x24: RESULT(RT, load(cpu, ADDRESS, 1)); break;
    case 0x25: RESULT(RT, load(cpu, ADDRESS, 2)); break;
    case 0x26: { uint32_t address = ADDRESS, shift = (address & 3) * 8, memory = load(cpu, address & ~3u, 4); RESULT(RT, memory >> shift | (shift ? T & ~(0xFFFFFFFFu >> shift) : 0)); break; }
    case 0x28: store(cpu, ADDRESS, T & 0xFF, 1); break;
    case 0x29: store(cpu, ADDRESS, T & 0xFFFF, 2); break;
    case 0x2A: { uint32_t address = ADDRESS, shift = (3 - (address & 3)) * 8, memory = load(cpu, address & ~3u, 4); store(cpu, address & ~3u, T >> shift | (shift ? memory & ~(0xFFFFFFFFu >> shift) : 0), 4); break; }
    case 0x2B: store(cpu, ADDRESS, T, 4); break;
    case 0x2E: { uint32_t address = ADDRESS, shift = (address & 3) * 8, memory = load(cpu, address & ~3u, 4); store(cpu, address & ~3u, T << shift | (shift ? memory & ((1u << shift) - 1) : 0), 4); break; }
    default: except(cpu, 10, at, isSlot); break;
    }
}
void iopRun(Iop *cpu, uint64_t until) {
    cpu->until = until;
    while (cpu->cycles < until && !cpu->stopped) {
        if (cpu->hasNews) {
            cpu->hasNews = 0;
            if (cpu->status & 1 && cpu->status & cpu->cause & 0x700) except(cpu, 0, cpu->pc, cpu->isSlot);
        }
        step(cpu);
        cpu->cycles += IOP_CYCLES;
    }
}
