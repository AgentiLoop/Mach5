// Where the firmware comes to: at the image's first byte, at 2 MB, in exception level 2 with
// translation off. The head is that of an Arm64 boot image, by which QEMU too finds the place.
#include "Translation.h"
#include "Peripherals.h"
#define KERNEL_BASE     0xFFFFFF8000000000
#define PHYSICAL(symbol) (symbol - KERNEL_BASE)

    // From exception level 2 to 1, if it is in 2: then on at `next`.
    .macro enterLevel1 next
    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.ne    \next
    mov     x0, #(1 << 31)      // exception level 1 is 64 bits wide, and nothing it does is caught
    msr     hcr_el2, x0
    mov     x0, #3              // it may read the counter
    msr     cnthctl_el2, x0
    msr     cntvoff_el2, xzr
    mov     x0, #0x33FF         // and use floating point
    msr     cptr_el2, x0
    msr     hstr_el2, xzr
    mrs     x0, midr_el1
    msr     vpidr_el2, x0
    mrs     x0, mpidr_el1
    msr     vmpidr_el2, x0
    ldr     x0, =0x30D00800     // translation and caches off
    msr     sctlr_el1, x0
    mov     x0, #0x3C5          // exception level 1, its own stack, no interrupts
    msr     spsr_el2, x0
    adr     x0, \next
    msr     elr_el2, x0
    isb
    eret
    .endm

    // Every address leads to itself, for as long as the kernel is not at its own.
    .macro translateToItself
    ldr     x0, =MEMORY_ATTRIBUTES
    msr     mair_el1, x0
    ldr     x0, =TRANSLATION_CONTROL | TRANSLATION_CONTROL_NO_KERNEL
    msr     tcr_el1, x0
    ldr     x0, =PHYSICAL(startLevel1)
    msr     ttbr0_el1, x0
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    ldr     x0, =SYSTEM_CONTROL
    msr     sctlr_el1, x0
    isb
    .endm

    .section .header, "ax"
    b       start
    .long   0
    .quad   0                               // how far from a multiple of 2 MB it wants to be
    .quad   kernelImageEnd - imageStart
    .quad   0xA                             // little-endian, 4 KB pages, anywhere
    .quad   0, 0, 0
    .ascii  "ARM\x64"
    .long   0
.set imageStart, . - 64

start:
    msr     daifset, #15
    mov     x20, x0             // where the firmware has put its device tree
    mrs     x0, mpidr_el1       // the others wait until they are wanted (Processors.c)
    tst     x0, #0xFFFFFF
    b.eq    2f
1:  wfe
    b       1b

2:  enterLevel1 3f

    // The memory of the image that is not in the file: zeros, and nothing older in the cache.
3:  ldr     x0, =PHYSICAL(boardZeroStart)
    ldr     x1, =PHYSICAL(kernelImageEnd)
4:  stp     xzr, xzr, [x0], #16
    cmp     x0, x1
    b.lo    4b
    ldr     x0, =PHYSICAL(deviceTreeAddress)
    str     x20, [x0]
    dsb     sy
    ldr     x0, =PHYSICAL(imageStart)
    mrs     x2, ctr_el0
    ubfx    x2, x2, #16, #4
    mov     x3, #4
    lsl     x2, x3, x2
5:  dc      civac, x0
    add     x0, x0, x2
    cmp     x0, x1
    b.lo    5b
    dsb     sy

    translateToItself
    ldr     x0, =PHYSICAL(kernelStart)
    br      x0

// The other processors, once they are started: as the first was, but memory is ready.
    .globl  otherProcessorStart
otherProcessorStart:
    msr     daifset, #15
    enterLevel1 6f
6:  mrs     x19, mpidr_el1
#if RASPBERRY_PI == 5
    ubfx    x19, x19, #8, #8    // its number is one level up there
#else
    ubfx    x19, x19, #0, #8
#endif
    translateToItself
    ldr     x0, =PHYSICAL(kernelOtherStart)
    br      x0
    .ltorg

    .bss
    .balign 8
    .globl  deviceTreeAddress
deviceTreeAddress:
    .space  8

    .data
    .balign 4096
startLevel1:                    // a gigabyte each
    .quad   PHYSICAL(kernelLevel2Memory) + DESCRIPTOR_TABLE
    .fill   511, 8, 0
    .globl  kernelLevel1
kernelLevel1:                   // from KERNEL_BASE, which is physical 0
    .quad   PHYSICAL(kernelLevel2Memory) + DESCRIPTOR_TABLE
#if RASPBERRY_PI == 5
    .fill   63, 8, 0
    .quad   0x1000000000 + BLOCK_BOARD      // the card slot, PCI Express
    .quad   0x1040000000 + BLOCK_BOARD      // the rest of the main chip
    .fill   58, 8, 0
    .quad   0x1F00000000 + BLOCK_BOARD      // RP1, behind PCI Express: USB, the pins, Ethernet
    .fill   387, 8, 0
#else
    .fill   2, 8, 0
    .quad   0xC0000000 + BLOCK_BOARD
    .fill   508, 8, 0
#endif
    .globl  kernelLevel2Memory
kernelLevel2Memory:             // two megabytes each: 512 MB of memory, but not the firmware's at the start
    .quad   0
    .set    address, 0x200000
    .rept   254
    .quad   address + BLOCK_MEMORY
    .set    address, address + 0x200000
    .endr
    .quad   SHARED_MEMORY_ADDRESS + BLOCK_GLASS
    .fill   256, 8, 0           // Display.c puts video memory and the frame buffer here
