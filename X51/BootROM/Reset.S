// Power on. The processor starts here, at 0xFFF00100, with translation off.
#include "RegisterNames.h"
    .section .reset, "ax"
    .ascii "Mach5 Boot ROM"
    .org 0x100
    .globl resetEntry
resetEntry:
    lis     r1, 0x00C0          // the stack grows down from 12 MiB; the ROM's data is above
    li      r0, 0
    stwu    r0, -16(r1)
    lis     r3, bootMain@ha
    addi    r3, r3, bootMain@l
    mtctr   r3
    bctrl
1:  b       1b

// An exception before the kernel has its own vectors: say so and stop.
    .org 0x200
    .rept 14
    b       unexpectedException
    .balign 0x100
    .endr
unexpectedException:
    mfsrr0  r3
    mfdar   r4
    lis     r5, bootException@ha
    addi    r5, r5, bootException@l
    mtctr   r5
    bctr

    .globl enterKernel
enterKernel:                    // r3: physical entry address
    mtctr   r3
    bctr
