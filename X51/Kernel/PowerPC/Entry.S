// The way into the kernel: from the boot ROM once, and from every interrupt, fault and
// system call after that.
#include "RegisterNames.h"

#define KERNEL_BASE     0xB0000000
#define TRAP_FRAME_SIZE 192
#define FRAME_GPR       16      // r0 ... r31
#define FRAME_SRR0      144
#define FRAME_SRR1      148
#define FRAME_CR        152
#define FRAME_XER       156
#define FRAME_LR        160
#define FRAME_CTR       164
#define FRAME_VECTOR    168
#define FRAME_DAR       172
#define FRAME_DSISR     176
#define KERNEL_MSR      0x1032  // machine check, translation on, recoverable; interrupts off

    .section .vectors, "ax"
    .macro vector address
    .org \address
    mtsprg1 r1
    mtsprg2 r3
    li      r3, \address
    b       saveTrapFrame
    .endm

    vector 0x200    // machine check
    vector 0x300    // data access fault
    vector 0x400    // instruction access fault
    vector 0x500    // a device
    vector 0x600    // alignment
    vector 0x700    // illegal instruction, privilege, trap
    vector 0x800    // floating point is off
    vector 0x900    // the decrementer
    vector 0xC00    // system call
    vector 0xD00    // trace
    vector 0x1300   // instruction address breakpoint
    vector 0x1400

    .org 0x2000
// Translation is off. SPRG0 is the top of the running process's kernel stack, SPRG1 the
// interrupted r1, SPRG2 the interrupted r3; r3 is the vector.
saveTrapFrame:
    mfcr    r1
    mtsprg3 r1
    mfsrr1  r1
    andi.   r1, r1, 0x4000      // was a program running?
    beq     1f
    mfsprg0 r1
    b       2f
1:  mfsprg1 r1
2:  addis   r1, r1, 0x5000      // its physical address: minus 0xB0000000
    addi    r1, r1, -TRAP_FRAME_SIZE
    stw     r3, FRAME_VECTOR(r1)
    stw     r0, FRAME_GPR(r1)
    mfsprg1 r3
    stw     r3, FRAME_GPR+4(r1)
    stw     r3, 0(r1)           // the back chain
    stw     r2, FRAME_GPR+8(r1)
    mfsprg2 r3
    stw     r3, FRAME_GPR+12(r1)
    stmw    r4, FRAME_GPR+16(r1)
    mfsrr0  r4
    stw     r4, FRAME_SRR0(r1)
    mfsrr1  r4
    stw     r4, FRAME_SRR1(r1)
    mfsprg3 r4
    stw     r4, FRAME_CR(r1)
    mfxer   r4
    stw     r4, FRAME_XER(r1)
    mflr    r4
    stw     r4, FRAME_LR(r1)
    mfctr   r4
    stw     r4, FRAME_CTR(r1)
    mfdar   r4
    stw     r4, FRAME_DAR(r1)
    mfdsisr r4
    stw     r4, FRAME_DSISR(r1)
    addis   r1, r1, -0x5000     // back to the kernel's address
    lis     r4, trapInKernel@ha
    addi    r4, r4, trapInKernel@l
    mtsrr0  r4
    li      r4, KERNEL_MSR
    mtsrr1  r4
    rfi

    .text
trapInKernel:
    mr      r3, r1
    addi    r1, r1, -16
    li      r0, 0
    stw     r0, 0(r1)
    bl      handleTrap
    addi    r1, r1, 16
    // fall through

// r1 is a trap frame: go on with what it describes. A new process starts here.
    .globl returnFromTrap
returnFromTrap:
    lwz     r4, FRAME_CR(r1)
    mtcr    r4
    lwz     r4, FRAME_XER(r1)
    mtxer   r4
    lwz     r4, FRAME_LR(r1)
    mtlr    r4
    lwz     r4, FRAME_CTR(r1)
    mtctr   r4
    lwz     r4, FRAME_SRR0(r1)
    lwz     r5, FRAME_SRR1(r1)
    lwz     r0, FRAME_GPR(r1)
    lwz     r2, FRAME_GPR+8(r1)
    lwz     r3, FRAME_GPR+12(r1)
    lmw     r6, FRAME_GPR+24(r1)
    // Nothing below can fault or be interrupted: SRR0 and SRR1 stay as set.
    mtsrr0  r4
    mtsrr1  r5
    lwz     r4, FRAME_GPR+16(r1)
    lwz     r5, FRAME_GPR+20(r1)
    lwz     r1, FRAME_GPR+4(r1)
    rfi

// void switchStacks(uintptr_t *savedStackPointer, uintptr_t newStackPointer)
    .globl switchStacks
switchStacks:
    stwu    r1, -96(r1)
    stmw    r13, 16(r1)
    mflr    r0
    stw     r0, 100(r1)
    mfcr    r0
    stw     r0, 12(r1)
    stw     r1, 0(r3)
    mr      r1, r4
    .globl resumeSwitchedStack
resumeSwitchedStack:
    lwz     r0, 12(r1)
    mtcr    r0
    lwz     r0, 100(r1)
    mtlr    r0
    lmw     r13, 16(r1)
    addi    r1, r1, 96
    blr

// Stops the processor until an interrupt has been handled.
    .globl waitForInterrupt
waitForInterrupt:
    mfmsr   r4
    ori     r3, r4, 0x8000
    oris    r3, r3, 4
    sync
    mtmsr   r3
    isync
    mtmsr   r4
    isync
    blr

// void saveFloatingPoint(FloatingPointState *) and back; the last is the status register.
    .globl saveFloatingPoint
saveFloatingPoint:
    mfmsr   r5
    ori     r4, r5, 0x2000
    mtmsr   r4
    isync
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    stfd    \n, \n*8(r3)
    .endr
    mffs    0
    stfd    0, 256(r3)
    mtmsr   r5
    isync
    blr
    .globl loadFloatingPoint
loadFloatingPoint:
    mfmsr   r5
    ori     r4, r5, 0x2000
    mtmsr   r4
    isync
    lfd     0, 256(r3)
    mtfsf   0xFF, 0
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    lfd     \n, \n*8(r3)
    .endr
    mtmsr   r5
    isync
    blr

// The boot ROM comes here with translation off, at the physical address.
    .globl kernelStart
kernelStart:
    mfspr   r3, 1008
    ori     r3, r3, 0xC000      // caches on
    mtspr   1008, r3
    li      r0, 0
    .irp number, 528,530,532,534,536,538,540,542
    mtspr   \number, r0
    .endr
    // Memory at 0xB0000000, for the kernel alone: 256 MiB in each BAT. Its code is in the first.
    lis     r3, 0xB000
    ori     r3, r3, 0x1FFE
    li      r4, 2
    mtspr   529, r4
    mtspr   528, r3
    mtspr   537, r4
    mtspr   536, r3
    lis     r3, 0xC000
    ori     r3, r3, 0x1FFE
    lis     r4, 0x1000
    ori     r4, r4, 2
    mtspr   541, r4
    mtspr   540, r3
    lis     r3, 0xD000
    ori     r3, r3, 0x1FFE
    lis     r4, 0x2000
    ori     r4, r4, 2
    mtspr   543, r4
    mtspr   542, r3
    lis     r3, 0xE000
    ori     r3, r3, 0x1FFE
    lis     r4, 0x3000
    ori     r4, r4, 2
    mtspr   539, r4
    mtspr   538, r3
    isync
    lis     r1, bootStackEnd@ha
    addi    r1, r1, bootStackEnd@l
    mtsprg0 r1
    addi    r1, r1, -16
    lis     r3, startTranslation@ha // which goes on with kernelMain
    addi    r3, r3, startTranslation@l
    mtsrr0  r3
    li      r3, KERNEL_MSR
    mtsrr1  r3
    rfi

    .bss
    .balign 16
    .space 16384
bootStackEnd:
