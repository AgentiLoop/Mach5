// The way into the kernel: from the boot ROM once, and from every interrupt, fault and
// system call after that.
#include "Translation.h"

#define KERNEL_BASE     0xFFFFFF8000000000
#define TRAP_FRAME_SIZE 304
#define FRAME_LINK      240     // x30, and the program's stack pointer
#define FRAME_COUNTER   256     // where it was, and the state it was in
#define FRAME_SYNDROME  272     // what happened, and at which address
#define FRAME_FLOATING  288     // the use of floating point, and which vector

    .text
    .macro vector kind
    .balign 128
    sub     sp, sp, #TRAP_FRAME_SIZE
    stp     x0, x1, [sp]
    mov     x1, #\kind
    b       saveTrapFrame
    .endm

    .balign 2048
kernelVectors:
    .irp kind, 0,1,2,3          // from the kernel, on the wrong stack: never
    vector \kind
    .endr
    .irp kind, 4,5,6,7          // from the kernel: a fault, an interrupt, a fast one, an error
    vector \kind
    .endr
    .irp kind, 8,9,10,11        // from a program
    vector \kind
    .endr
    .irp kind, 12,13,14,15      // from a 32-bit program: never
    vector \kind
    .endr

saveTrapFrame:
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    mrs     x2, sp_el0
    stp     x30, x2, [sp, #FRAME_LINK]
    mrs     x2, elr_el1
    mrs     x3, spsr_el1
    stp     x2, x3, [sp, #FRAME_COUNTER]
    mrs     x2, esr_el1
    mrs     x3, far_el1
    stp     x2, x3, [sp, #FRAME_SYNDROME]
    mrs     x2, cpacr_el1
    stp     x2, x1, [sp, #FRAME_FLOATING]
    mov     x0, sp
    bl      handleTrap
    // fall through

// sp is a trap frame: go on with what it describes. A new process starts here.
    .globl returnFromTrap
returnFromTrap:
    ldp     x2, x3, [sp, #FRAME_COUNTER]
    tst     x3, #0xF            // to a program: another processor may have the kernel now
    b.ne    1f
    ldr     x0, =kernelServes
    ldr     w1, [x0]
    add     w1, w1, #1
    stlr    w1, [x0]
1:
    msr     elr_el1, x2
    msr     spsr_el1, x3
    ldr     x2, [sp, #FRAME_FLOATING]
    msr     cpacr_el1, x2
    ldp     x30, x2, [sp, #FRAME_LINK]
    msr     sp_el0, x2
    ldp     x2, x3, [sp, #16]
    ldp     x4, x5, [sp, #32]
    ldp     x6, x7, [sp, #48]
    ldp     x8, x9, [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x19, [sp, #144]
    ldp     x20, x21, [sp, #160]
    ldp     x22, x23, [sp, #176]
    ldp     x24, x25, [sp, #192]
    ldp     x26, x27, [sp, #208]
    ldp     x28, x29, [sp, #224]
    ldp     x0, x1, [sp]
    add     sp, sp, #TRAP_FRAME_SIZE
    eret

// void switchStacks(uintptr_t *savedStackPointer, uintptr_t newStackPointer)
    .globl switchStacks
switchStacks:
    sub     sp, sp, #96         // prepareFirstSwitch knows this layout
    stp     x19, x20, [sp]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]
    mov     x2, sp
    str     x2, [x0]
    mov     sp, x1
    ldp     x19, x20, [sp]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #96
    ret

// void saveFloatingPoint(FloatingPointState *) and back. Both leave the processor's use of it allowed.
    .arch_extension fp
    .arch_extension simd
    .macro allowFloatingPoint
    mov     x1, #(3 << 20)
    msr     cpacr_el1, x1
    isb
    .endm
    .globl saveFloatingPoint
saveFloatingPoint:
    allowFloatingPoint
    stp     q0, q1, [x0]
    stp     q2, q3, [x0, #32]
    stp     q4, q5, [x0, #64]
    stp     q6, q7, [x0, #96]
    stp     q8, q9, [x0, #128]
    stp     q10, q11, [x0, #160]
    stp     q12, q13, [x0, #192]
    stp     q14, q15, [x0, #224]
    stp     q16, q17, [x0, #256]
    stp     q18, q19, [x0, #288]
    stp     q20, q21, [x0, #320]
    stp     q22, q23, [x0, #352]
    stp     q24, q25, [x0, #384]
    stp     q26, q27, [x0, #416]
    stp     q28, q29, [x0, #448]
    stp     q30, q31, [x0, #480]
    mrs     x1, fpsr
    mrs     x2, fpcr
    str     x1, [x0, #512]
    str     x2, [x0, #520]
    ret
    .globl loadFloatingPoint
loadFloatingPoint:
    allowFloatingPoint
    ldp     q0, q1, [x0]
    ldp     q2, q3, [x0, #32]
    ldp     q4, q5, [x0, #64]
    ldp     q6, q7, [x0, #96]
    ldp     q8, q9, [x0, #128]
    ldp     q10, q11, [x0, #160]
    ldp     q12, q13, [x0, #192]
    ldp     q14, q15, [x0, #224]
    ldp     q16, q17, [x0, #256]
    ldp     q18, q19, [x0, #288]
    ldp     q20, q21, [x0, #320]
    ldp     q22, q23, [x0, #352]
    ldp     q24, q25, [x0, #384]
    ldp     q26, q27, [x0, #416]
    ldp     q28, q29, [x0, #448]
    ldp     q30, q31, [x0, #480]
    ldr     x1, [x0, #512]
    ldr     x2, [x0, #520]
    msr     fpsr, x1
    msr     fpcr, x2
    ret

// The boot ROM, or the board's own start, comes here at the physical address, with memory cached
// and every address leading to itself. kernelLevel1, what the kernel can reach, is the board's.
    .macro enterKernelMapping
    msr     daifset, #15
    ldr     x0, =MEMORY_ATTRIBUTES
    msr     mair_el1, x0
    adrp    x0, kernelLevel1    // physical: so are the addresses code runs at
    msr     ttbr1_el1, x0
    ldr     x0, =TRANSLATION_CONTROL
    msr     tcr_el1, x0
    isb
    tlbi    vmalle1
    dsb     sy
    isb
    ldr     x0, =SYSTEM_CONTROL
    msr     sctlr_el1, x0
    isb
    ldr     x0, =kernelVectors
    msr     vbar_el1, x0
    msr     cpacr_el1, xzr      // no floating point, until a program wants it
    mov     x29, xzr
    mov     x30, xzr
    .endm

    .section .start, "ax"
    .globl kernelStart
kernelStart:
    enterKernelMapping
    msr     tpidr_el1, xzr
    ldr     x0, =bootStackEnd
    mov     sp, x0
    ldr     x0, =kernelMain
    isb
    br      x0

// The other processors come here later, in the same way, each with its number in x19.
    .globl kernelOtherStart
kernelOtherStart:
    enterKernelMapping
    msr     tpidr_el1, x19
    ldr     x0, =bootStackEnd   // their stacks follow the first one's
    add     x0, x0, x19, lsl #14
    mov     sp, x0
    ldr     x0, =otherProcessorMain
    isb
    br      x0
    .ltorg

    .bss
    .balign 16
    .space 16384
bootStackEnd:
#ifdef APPLE_SILICON
    .space 7 * 16384
#else
    .space 3 * 16384
#endif
