// What the kernel needs to know of the PowerPC 750. Another processor has a header of the
// same name with the same types and functions; everything outside this folder uses only those.
#ifndef X51_PROCESSOR_H
#define X51_PROCESSOR_H

#include <stdint.h>

#define PROCESSOR_NAME "PowerPC 750"
#define KERNEL_BASE 0xC0000000u
#define KERNEL_REACHES (512u << 20)     // the most memory the kernel's mapping covers: two BATs

// MARK: What was interrupted

typedef struct TrapFrame {
    uint32_t header[4];
    uint32_t gpr[32];
    uint32_t programCounter, machineState, cr, xer, lr, ctr;
    uint32_t vector, dataAddress, dataStatus;
    uint32_t unused[3];
} TrapFrame;
_Static_assert(sizeof(TrapFrame) == 192, "Entry.S knows this layout");

#define USER_MACHINE_STATE 0xD032u      // interrupts on, program state, machine check, translation
#define MACHINE_STATE_FLOATING_POINT 0x2000u

static inline uint32_t systemCallNumber(const TrapFrame *frame) { return frame->gpr[0]; }
static inline uint32_t systemCallArgument(const TrapFrame *frame, uint32_t index) { return frame->gpr[3 + index]; }
static inline void setSystemCallResult(TrapFrame *frame, int32_t result) { frame->gpr[3] = (uint32_t)result; }
static inline uint32_t stackPointerOf(const TrapFrame *frame) { return frame->gpr[1]; }
static inline uint32_t returnAddressOf(const TrapFrame *frame) { return frame->lr; }

// MARK: Time

static inline uint64_t readTimeBase(void) {
    uint32_t upper, lower, upperAgain;
    // Spelled out: LLVM assembles mftb as an mfspr the 750 does not have.
    do __asm__ volatile(".long 0x7C0D42E6 | %0 << 21; .long 0x7C0C42E6 | %1 << 21; .long 0x7C0D42E6 | %2 << 21" : "=r"(upper), "=r"(lower), "=r"(upperAgain)); while (upper != upperAgain);
    return (uint64_t)upper << 32 | lower;
}
// The timer interrupts once that many ticks of the time base have passed.
static inline void startTimer(uint32_t ticks) { __asm__ volatile("mtdec %0" :: "r"(ticks)); }

// MARK: Memory

// Whole pages.
static inline void clearMemory(void *memory, uint32_t byteCount) {
    for (uint32_t offset = 0; offset < byteCount; offset += 32) __asm__ volatile("dcbz 0, %0" :: "r"((uint8_t *)memory + offset) : "memory");
}

// MARK: Processes

typedef struct { double registers[33]; } FloatingPointState;    // the last is the status register
void saveFloatingPoint(FloatingPointState *state);
void loadFloatingPoint(const FloatingPointState *state);

void switchStacks(uint32_t *savedStackPointer, uint32_t newStackPointer);
void returnFromTrap(void);
void waitForInterrupt(void);

// Prepares the kernel stack below `frame` so that switchStacks "returns" to `body`; the stack
// pointer to switch to. The frame's first words are written to.
uint32_t prepareFirstSwitch(TrapFrame *frame, void (*body)(void));
// Traps from programs go on this stack from now on.
static inline void useKernelStack(uint8_t *top) { __asm__ volatile("mtsprg0 %0" :: "r"(top)); }
// Leaves the kernel for what the frame describes.
static inline void __attribute__((noreturn)) enterFrame(TrapFrame *frame) {
    __asm__ volatile("mr 1, %0; b returnFromTrap" :: "r"(frame));
    __builtin_unreachable();
}

// Makes `frame` that of a program about to begin.
void prepareProgramFrame(TrapFrame *frame, uint32_t entry, uint32_t stackPointer, uint32_t argumentCount, uint32_t arguments, uint32_t environment);
// Makes `frame` call a signal's handler, with its stack below `recordAddress`, where what it
// interrupts is kept. 0 or an error.
int prepareSignalFrame(TrapFrame *frame, uint32_t recordAddress, uint32_t handler, uint32_t number, uint32_t trampoline);
// Where that record is, when the handler has returned.
uint32_t signalRecordAddress(const TrapFrame *frame);
// Goes back to a frame the program had in its hands: it may not have become more than a program.
void restoreProgramFrame(TrapFrame *frame, const TrapFrame *saved, int usesFloatingPoint);

#endif
