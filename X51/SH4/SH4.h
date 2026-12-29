// The SH-4, as in a Dreamcast: every instruction, written after Renesas's "SH-4 Software Manual" (REJ09B0318). This one does them one
// after the other; it is slow, and what a faster one has to agree with.
//
// Memory is little-endian. The translation of addresses (MMUCR.AT), the caches as memory (CCR.ORA) and the time each instruction takes
// are not here. Of the registers of the processor's own devices only those of exceptions, the store queues, the cache's switches and
// the TLB are; the bus is asked for the others.
#ifndef SH4_H
#define SH4_H

#include <stdint.h>

enum { SH4T = 1, SH4S = 2, SH4Mask = 0xF0, SH4Q = 0x100, SH4M = 0x200, SH4NoFloats = 0x8000, SH4Blocked = 1 << 28, SH4Bank = 1 << 29, SH4Privileged = 1 << 30 };     // of the status register
enum { SH4ToZero = 1, SH4FlushDenormals = 1 << 18, SH4Double = 1 << 19, SH4Pairs = 1 << 20, SH4FloatBank = 1 << 21 };       // of FPSCR

// What is not plain memory. address: 0 to 0x1FFFFFFF, or from 0xE0000000 on as the program says it. bytes: 1, 2 or 4.
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address, int bytes);
    void (*write)(void *context, uint32_t address, uint32_t value, int bytes);
    void (*writeQueue)(void *context, uint32_t address, const uint8_t bytes[32]);       // what a store queue held; NULL: `write` gets it, four bytes at a time
} SH4Bus;

typedef struct SH4 {
    uint32_t r[16], otherR[8];      // otherR: the bank that is not in front
    uint32_t f[32];                 // the bits of FR0 to FR15 and, from 16 on, of XF0 to XF15
    uint32_t pc, pr, gbr, vbr, ssr, spc, sgr, dbr, mach, macl, fpul, fpscr;
    uint32_t sr, t;                 // sr lacks T, which is in t; sh4Status gives all of it
    uint32_t pteh, ptel, ptea, ttb, tea, mmucr, ccr, tra, expevt, intevt, qacr[2];
    uint32_t tlb[64][3];            // PTEH, PTEL and PTEA, as LDTLB put them there
    uint8_t queues[2][32];
    uint8_t *reads[512], *writes[512];      // plain memory for each megabyte of 0 to 0x1FFFFFFF, or NULL: the bus has it
    SH4Bus bus;
    uint32_t interruptLevel, interruptCode;     // level 0: nothing wants attention
    int isAsleep;
    uint64_t steps;                 // instructions that were done
    uint32_t at, fault;             // for sh4Run: the instruction that is done, or the branch in front of it; and what went wrong with it
    int isInSlot;
} SH4;

void sh4Reset(SH4 *cpu);            // as when it is switched on. Memory and the bus stay
void sh4Map(SH4 *cpu, uint32_t address, uint32_t byteCount, void *memory, int isReadOnly);      // whole megabytes. What is written where it is read-only goes to the bus
// At most so many instructions, or one more, as a branch and what follows it are not parted. It ends early when the processor sleeps. How many it was.
uint32_t sh4Run(SH4 *cpu, uint32_t count);
void sh4Interrupt(SH4 *cpu, uint32_t level, uint32_t code);     // from now on, until it is said again: 1 to 15, and what INTEVT is then; 0: none
uint32_t sh4Status(const SH4 *cpu);
void sh4SetStatus(SH4 *cpu, uint32_t status);
void sh4SetFloatStatus(SH4 *cpu, uint32_t status);

#endif
