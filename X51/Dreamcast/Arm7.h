// The ARM7DI, the processor beside the Dreamcast's sound chip, written from ARM's description of it. It knows no Thumb and no aborts.
#ifndef ARM7_H
#define ARM7_H

#include <stdint.h>

typedef struct {
    uint32_t r[16], cpsr;               // r[15]: of the instruction that comes next
    uint32_t banked[6][7], spsr[6];     // r8 to r14 of each mode that has them: user, FIQ, IRQ, supervisor, abort, undefined
    int isAsked;                        // a fast interrupt
    uint64_t steps;
    uint8_t *ram;                       // all addresses below 0x800000, over and over
    uint32_t ramMask;
    void *board;
    uint32_t (*read)(void *board, uint32_t address, int size);      // size: 1 or 4 bytes
    void (*write)(void *board, uint32_t address, uint32_t value, int size);
} Arm7;

void arm7Reset(Arm7 *cpu);              // all but the memory and the board
void arm7Run(Arm7 *cpu, uint32_t steps);

#endif
