// The Emotion Engine's processor, an R5900: MIPS III with registers of 128 bits. An interpreter, one instruction after the other.
// There is no MMU: places are where the PlayStation's own kernel has them.
#ifndef EE_H
#define EE_H

#include "Vu.h"

#define EE_CYCLES 2                     // that an instruction is taken to need, of 294.912 million a second

typedef struct Ee {
    Quad r[32], hi, lo;
    uint32_t pc, next, sa;
    uint32_t f[32], accumulator, floatControl;
    uint32_t cop0[32];
    struct { uint32_t mask, high, low[2]; } pages[48];
    int isSlot;                         // the instruction at pc is behind a jump
    int hasNews;                        // an interrupt may be due
    uint64_t notBefore;                 // and it is not taken before then
    uint64_t cycles, until;             // until: eeRun goes back then; who makes it less wants to be looked at now
    struct { uint32_t at, code; int isWaiting; uint64_t seen[33]; } loop;       // the last short one, and the registers when it began again
    const char *stopped;                // why it cannot go on
    uint32_t stoppedAt;

    // Main memory and the like, for each 64 KB of the address space; NULL: `read` and `write` know.
    uint8_t **reads, **writes;
    void *board;
    Quad (*read)(void *board, uint32_t address, int size);          // size: 1, 2, 4, 8 or 16 bytes
    void (*write)(void *board, uint32_t address, const Quad *value, int size);
    int (*isTrue)(void *board);         // what BC0T asks for: DMA channels are done
    Vu *vu;                             // VU0, its second coprocessor
    void (*startVu)(void *board, uint32_t place);
    uint32_t watched;                   // `arrived` is called when the kernel lets a program go on there
    void (*arrived)(void *board);
} Ee;

void eeReset(Ee *cpu);
void eeRun(Ee *cpu, uint64_t until);    // until its cycles are so many, or something stops it
void eeInterrupt(Ee *cpu, int line, int isOn);      // 0: INTC, 1: DMAC
#endif
