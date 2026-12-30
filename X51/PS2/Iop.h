// The PlayStation 2's second processor, an R3000A, which has the disc, the controllers and the sound. An interpreter.
#ifndef IOP_H
#define IOP_H

#include <stdint.h>

#define IOP_CYCLES 2                    // that an instruction is taken to need, of 36.864 million a second

typedef struct {
    uint32_t r[32], hi, lo, pc, next;
    uint32_t status, cause, exceptionPc, badAddress;
    int isSlot, hasNews;
    uint64_t cycles, until;
    uint32_t loopAt, loopSeen[32];      // a short one that waits: see Ee.c
    int isWaiting;
    uint8_t *memory;                    // 2 MB
    void *board;
    uint32_t (*read)(void *board, uint32_t address, int size);      // what is no memory, without the address's upper 3 bits
    void (*write)(void *board, uint32_t address, uint32_t value, int size);
    const uint8_t *(*program)(void *board, uint32_t address);       // 64 KB with that address in it, or NULL
    const char *stopped;
    uint32_t stoppedAt;
} Iop;

void iopReset(Iop *cpu);
void iopRun(Iop *cpu, uint64_t until);
void iopInterrupt(Iop *cpu, int isOn);
#endif
