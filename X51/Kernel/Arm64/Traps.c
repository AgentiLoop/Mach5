// Interrupts, faults and system calls as an Arm64 processor reports them, and the frames
// programs are started and interrupted with.
#include "Kernel.h"

#define KIND_FROM_PROGRAM 8u            // the vectors' kinds: from here on, from a program
enum { EventSynchronous = 0, EventInterrupt = 1, EventFastInterrupt = 2 };      // a kind's lowest two bits

// The syndrome's class: what happened.
#define CLASS_FLOATING_POINT 0x07u
#define CLASS_SYSTEM_CALL 0x15u
#define CLASS_FETCH_FROM_PROGRAM 0x20u
#define CLASS_FETCH_FROM_KERNEL 0x21u
#define CLASS_DATA_FROM_PROGRAM 0x24u
#define CLASS_DATA_FROM_KERNEL 0x25u
#define CLASS_BREAKPOINT 0x3Cu
#define SYNDROME_WRITE 0x40u

#define STATE_CONDITIONS 0xF0000000u    // all a program has of the state; otherwise 0: a program, interrupts on

// MARK: - One processor at a time in the kernel

// Whoever wants it draws a number and waits until that is served. A trap from a program takes the
// kernel, the way back gives it up (returnFromTrap); a trap from the kernel finds it taken.
static uint32_t nextNumber __attribute__((aligned(64))) = 1;     // 0 is the one that starts X51, and has it
uint32_t kernelServes __attribute__((aligned(64)));

static void takeKernel(void) {
    uint32_t number, next, status;
    __asm__ volatile("1: ldaxr %w0, [%3]; add %w1, %w0, #1; stxr %w2, %w1, [%3]; cbnz %w2, 1b" : "=&r"(number), "=&r"(next), "=&r"(status) : "r"(&nextNumber) : "memory");
    // Sleeps until somebody writes there.
    __asm__ volatile("sevl; 1: wfe; ldaxr %w0, [%2]; cmp %w0, %w1; b.ne 1b" : "=&r"(status) : "r"(number), "r"(&kernelServes) : "memory", "cc");
    kernelWasTaken();
}

static void giveKernel(void) { __asm__ volatile("stlr %w0, [%1]" :: "r"(kernelServes + 1), "r"(&kernelServes) : "memory"); }

static int isOutside[PROCESSOR_LIMIT];  // it is in kernel code, but has left the kernel to others

void leaveKernel(void) {
    isOutside[processorNumber()] = 1;
    giveKernel();
    __asm__ volatile("msr daifclr, " INTERRUPT_BITS ::: "memory");
}

void enterKernel(void) {
    __asm__ volatile("msr daifset, " INTERRUPT_BITS ::: "memory");
    takeKernel();
    isOutside[processorNumber()] = 0;
}

// Stops the processor until there is an interrupt, and has it handled. The others may have the kernel meanwhile.
void waitForInterrupt(void) {
    giveKernel();
#ifdef APPLE_SILICON
    // A fast processor of the M1's sleeps so deeply that all its registers may be empty afterwards, but for the stack pointer and the system's.
    __asm__ volatile("stp x29, x30, [sp, #-16]!; dsb sy; wfi; ldp x29, x30, [sp], #16" ::: "memory", "cc", "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
        "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28");
#else
    __asm__ volatile("dsb sy; wfi" ::: "memory");       // one that came before this ends it at once
#endif
    takeKernel();
    __asm__ volatile("msr daifclr, " INTERRUPT_BITS "; isb; msr daifset, " INTERRUPT_BITS ::: "memory");
}

void __attribute__((noreturn)) otherProcessorMain(void) {
    takeKernel();
    useNoAddressSpace();
    prepareProcessorInterrupts();
    startProcessorTimer();
    joinProcessors();
    runIdleLoop();
}

// MARK: - What happened

static int isTrying, hasFailed;

int readSafely(const volatile void *address, uint32_t *value) {
    uint64_t result = 0;
    isTrying = 1;
    hasFailed = 0;
    __asm__ volatile("dsb sy; ldr %w0, [%1]; dsb sy; isb" : "+r"(result) : "r"(address) : "memory");
    isTrying = 0;
    *value = (uint32_t)result;
    return !hasFailed;
}

static void handleAddressFault(TrapFrame *frame, int fromProgram, int isFetch) {
    uint32_t reason = frame->syndrome & 0x3C;       // without the level
    if (!fromProgram && isTrying && !isFetch) { hasFailed = 1; frame->programCounter += 4; return; }
    int isMissing = reason == 0x04, isForbidden = reason == 0x0C;
    int isWrite = !isFetch && frame->syndrome & SYNDROME_WRITE;
    // What the entry does not allow, it never will: except a write, whose page may only have to be copied first.
    if ((isMissing || (isForbidden && isWrite)) && currentProcess->addressSpace && handlePageFault(currentProcess->addressSpace, frame->dataAddress, isWrite) == 0) return;
    if (!fromProgram && !isFetch && currentProcess->addressSpace && replaceLostPage(currentProcess->addressSpace, frame->dataAddress)) return;
    if (!fromProgram) nameDriver(frame->programCounter);
    if (!fromProgram) panic("bad address %p used at %p, called from %p", (void *)frame->dataAddress, (void *)frame->programCounter, (void *)returnAddressOf(frame));
    faultInProgram(frame, X51SignalBadAddress, "bad address used");
}

static void handleSynchronous(TrapFrame *frame, int fromProgram) {
    uint32_t class = frame->syndrome >> 26 & 63;
    switch (class) {
    case CLASS_FETCH_FROM_PROGRAM: case CLASS_FETCH_FROM_KERNEL: handleAddressFault(frame, fromProgram, 1); return;
    case CLASS_DATA_FROM_PROGRAM: case CLASS_DATA_FROM_KERNEL: handleAddressFault(frame, fromProgram, 0); return;
    default: break;
    }
    if (!fromProgram) nameDriver(frame->programCounter);
    if (!fromProgram) panic("trap %x at %p, called from %p", (unsigned)frame->syndrome, (void *)frame->programCounter, (void *)returnAddressOf(frame));
    switch (class) {
    case CLASS_SYSTEM_CALL: handleSystemCall(frame); break;
    case CLASS_FLOATING_POINT:
        loadFloatingPoint(&currentThread->floatingPoint);
        currentThread->usesFloatingPoint = 1;
        frame->floatingPointAccess = FLOATING_POINT_ALLOWED;
        break;
    case CLASS_BREAKPOINT: faultInProgram(frame, X51SignalTrap, "trap instruction"); break;
    default: faultInProgram(frame, X51SignalIllegalInstruction, "illegal instruction");
    }
}

void handleTrap(TrapFrame *frame) {
    int fromProgram = frame->kind >= KIND_FROM_PROGRAM;
    int wasOutside = !fromProgram && isOutside[processorNumber()];
    if (fromProgram || wasOutside) takeKernel();
    if (wasOutside) isOutside[processorNumber()] = 0;
    switch (frame->kind & 3) {
    case EventSynchronous: handleSynchronous(frame, fromProgram); break;
#ifdef APPLE_SILICON
    case EventFastInterrupt:
#endif
    case EventInterrupt: handleDeviceInterrupt(); break;
    default: panic("trap of kind %u, %x, at %p", (unsigned)frame->kind, (unsigned)frame->syndrome, (void *)frame->programCounter);
    }
    if (fromProgram) prepareToLeaveKernel(frame);
    if (wasOutside) { isOutside[processorNumber()] = 1; giveKernel(); }
}

uintptr_t prepareFirstSwitch(TrapFrame *frame, void (*body)(void)) {
    uint64_t *saved = (uint64_t *)frame - 12;       // x19 ... x30, which switchStacks takes off
    memset(saved, 0, 12 * sizeof *saved);
    saved[11] = (uintptr_t)body;
    return (uintptr_t)saved;
}

void prepareProgramFrame(TrapFrame *frame, uintptr_t entry, uintptr_t stackPointer, uint32_t argumentCount, uintptr_t arguments, uintptr_t environment) {
    memset(frame, 0, sizeof *frame);
    frame->programCounter = entry;
    frame->stackPointer = stackPointer;
    frame->x[0] = argumentCount;
    frame->x[1] = arguments;
    frame->x[2] = environment;
}

int prepareSignalFrame(TrapFrame *frame, uintptr_t recordAddress, uintptr_t handler, uint32_t number, uintptr_t trampoline) {
    frame->stackPointer = recordAddress;
    frame->x[0] = number;
    frame->x[30] = trampoline;
    frame->programCounter = handler;
    return 0;
}

uintptr_t signalRecordAddress(const TrapFrame *frame) { return frame->stackPointer; }

void restoreProgramFrame(TrapFrame *frame, const TrapFrame *saved, int usesFloatingPoint) {
    *frame = *saved;
    frame->programState &= STATE_CONDITIONS;
    frame->floatingPointAccess = usesFloatingPoint ? FLOATING_POINT_ALLOWED : 0;
}
