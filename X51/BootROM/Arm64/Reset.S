// Power on. The processor starts here, at 0xFFF00000, in exception level 1 with translation off.
// It is turned on at once, with every address leading to itself, because without it memory is
// not cached and the drive's blocks would not be seen for certain.
#include "Translation.h"
#define START_PROCESSORS 0xF000002C     // Keystone's register, as in Mach5Board.h, which is for C
    .section .reset, "ax"
    b       resetEntry
    .ascii  "Mach5 Boot ROM for Arm64"  // the Mac tells by this which processor the computer has
    .balign 4
    .globl resetEntry
resetEntry:
    adrp    x0, bootVectors
    add     x0, x0, :lo12:bootVectors
    msr     vbar_el1, x0
    ldr     x0, =MEMORY_ATTRIBUTES
    msr     mair_el1, x0
    ldr     x0, =TRANSLATION_CONTROL | TRANSLATION_CONTROL_NO_KERNEL
    msr     tcr_el1, x0
    adrp    x0, bootLevel1
    msr     ttbr0_el1, x0
    tlbi    vmalle1
    ic      iallu
    dsb     sy
    isb
    ldr     x0, =SYSTEM_CONTROL
    msr     sctlr_el1, x0
    isb
    mrs     x19, mpidr_el1      // which processor this is
    ands    x19, x19, #0xFF
    b.ne    otherEntry
    mov     x0, #0x00C00000     // the stack grows down from 12 MiB; the ROM's data is above
    mov     sp, x0
    mov     x29, xzr
    mov     x30, xzr
    bl      bootMain
1:  b       1b

// A processor after the first, with its number in x19. The board starts it only when the kernel has written
// where the others are to go: there, with no stack and nothing else of the ROM's.
otherEntry:
    ldr     x1, =START_PROCESSORS
    ldr     w0, [x1]
    // fall through

    .globl enterKernel
enterKernel:                    // x0: physical entry address, in memory written a moment ago
    ic      iallu
    dsb     sy
    isb
    br      x0
    .ltorg

// An exception before the kernel has its own vectors: say so and stop.
    .balign 2048
bootVectors:
    .rept 16
    .balign 128
    mrs     x0, elr_el1
    mrs     x1, far_el1
    b       bootException
    .endr

    .section .rodata
    .balign 4096
bootLevel1:                     // a gigabyte each
    .quad   0x00000000 + BLOCK_MEMORY
    .quad   0x40000000 + BLOCK_MEMORY
    .quad   0
    .quad   bootLevel2 + DESCRIPTOR_TABLE
    .fill   508, 8, 0
bootLevel2:                     // two megabytes each, from 0xC0000000
    .fill   384, 8, 0
    .quad   0xF0000000 + BLOCK_BOARD
    .fill   126, 8, 0
    .quad   0xFFE00000 + BLOCK_MEMORY + DESCRIPTOR_READ_ONLY
