// What the kernel needs to know of an Arm64 processor: the types and functions of
// PowerPC/Processor.h.
#ifndef X51_PROCESSOR_H
#define X51_PROCESSOR_H

#include <stdint.h>

#define PROCESSOR_NAME "Arm64"
#ifdef APPLE_SILICON
#define PROCESSOR_LIMIT 8u
#define FAST_PROCESSORS 4u      // the first so many; those after them are slow
#else
#define PROCESSOR_LIMIT 4u
#endif
#define KERNEL_BASE 0xFFFFFF8000000000u
// The most memory the kernel's mapping covers: Start.S on the Raspberry Pi and the M1, Map.S on the Mach5.
#if defined RASPBERRY_PI || defined APPLE_SILICON
#define KERNEL_REACHES (512u << 20)
#define PICTURES_END (4ull << 30)       // draw commands have addresses of 32 bits
#else
#define KERNEL_REACHES (1536u << 20)
#define PICTURES_END (8ull << 30)       // all there is: addressForBoard leaves out the gap
#endif
// Interrupts that are held back in the kernel, in the processor's state: an M1's timer comes as a fast one.
#ifdef APPLE_SILICON
#include "AppleM1.h"
#define INTERRUPT_BITS "#3"
#else
#define INTERRUPT_BITS "#2"
#endif
#define ONE_MEMORY 1        // programs and pictures share it (Memory.c)
#define BOARD_ADDRESS_OFFSET KERNEL_BASE
#include "Mach5Board.h"
#include "Board.h"

// MARK: What was interrupted

typedef struct TrapFrame {
    uint64_t x[31];
    uint64_t stackPointer;          // the program's
    uint64_t programCounter, programState;
    uint64_t syndrome, dataAddress;
    uint64_t floatingPointAccess;   // CPACR_EL1: whether the program may use floating point
    uint64_t kind;                  // which vector
} TrapFrame;
_Static_assert(sizeof(TrapFrame) == 304, "Entry.S knows this layout");

#define FLOATING_POINT_ALLOWED (3u << 20)

static inline uint32_t systemCallNumber(const TrapFrame *frame) { return (uint32_t)frame->x[8]; }
static inline uintptr_t systemCallArgument(const TrapFrame *frame, uint32_t index) { return frame->x[index]; }
static inline void setSystemCallResult(TrapFrame *frame, intptr_t result) { frame->x[0] = (uint64_t)result; }
static inline uintptr_t stackPointerOf(const TrapFrame *frame) { return frame->stackPointer; }
static inline uintptr_t returnAddressOf(const TrapFrame *frame) { return frame->x[30]; }

// MARK: Several of them

// Which one this is, from 0. It can be another after every sleep.
static inline uint32_t processorNumber(void) {
    uint64_t number;
    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(number));
    return (uint32_t)number;
}

// MARK: Time

static inline uint64_t readTimeBase(void) {
    uint64_t ticks;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(ticks));
    return ticks;
}
static inline uint32_t timeBaseFrequency(void) {
    uint64_t hertz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hertz));
    return (uint32_t)hertz;
}
// The timer interrupts once that many ticks of the time base have passed.
static inline void startTimer(uint32_t ticks) {
    __asm__ volatile("msr cntv_tval_el0, %0; msr cntv_ctl_el0, %1; isb" :: "r"((uint64_t)ticks), "r"((uint64_t)1));
    timerWasSet();
}

// MARK: Memory

// Reads 32 bits of a device that may not be there. 0: nothing answered.
int readSafely(const volatile void *address, uint32_t *value);

// Whole pages.
static inline void clearMemory(void *memory, uint32_t byteCount) {
    uint64_t *words = memory;
    for (uint32_t index = 0; index < byteCount / 8; index += 2) __asm__ volatile("stp xzr, xzr, [%0]" :: "r"(words + index) : "memory");
}

// Entries of the kernel's tables are the processor's own: these bits, some of which only the
// kernel looks at, and those tableEntry adds.
#define ENTRY_PRESENT       0x1ul
#define ENTRY_WRITABLE      (1ul << 55)
#define ENTRY_COPY_ON_WRITE (1ul << 56)
#define ENTRY_SHARED        (1ul << 57)     // the page belongs to a Share
static inline uintptr_t tableEntry(uintptr_t page, uintptr_t flags) {
    uintptr_t entry = page | flags | 0xF42;                 // a page; for programs, of one space, shared, used
    if (!(flags & ENTRY_WRITABLE)) entry |= 1ul << 7;       // read-only
    if (flags & ENTRY_SHARED) entry |= 1ul << 54;           // no program is run from it
    return entry | 1ul << 53;                               // nor does the kernel run any
}
static inline uintptr_t entryPage(uintptr_t entry) { return entry & 0x0000FFFFFFFFF000ul; }

typedef struct { uint64_t *directory; uint32_t identifier; } SpaceTranslation;

// There is a program in these bytes now.
void makeExecutable(void *memory, uint32_t byteCount);

// MARK: Processes

typedef struct { uint64_t registers[64]; uint64_t status, control; } FloatingPointState;
void saveFloatingPoint(FloatingPointState *state);
void loadFloatingPoint(const FloatingPointState *state);

// Whatever a program keeps there for each of its threads.
static inline uintptr_t readThreadPointer(void) { uintptr_t value; __asm__ volatile("mrs %0, tpidr_el0" : "=r"(value)); return value; }
static inline void writeThreadPointer(uintptr_t value) { __asm__ volatile("msr tpidr_el0, %0" :: "r"(value)); }

// For work that needs nothing of the kernel's but what it was given: others may have the kernel until enterKernel, and
// interrupts are taken here, but the thread stays on this processor.
void leaveKernel(void);
void enterKernel(void);

void switchStacks(uintptr_t *savedStackPointer, uintptr_t newStackPointer);
void returnFromTrap(void);
void waitForInterrupt(void);

// Prepares the kernel stack below `frame` so that switchStacks "returns" to `body`; the stack
// pointer to switch to.
uintptr_t prepareFirstSwitch(TrapFrame *frame, void (*body)(void));
// The stack a program was left with is the one its next trap finds: at the top, once the frame is off it.
static inline void useKernelStack(uint8_t *top) { (void)top; }
// Leaves the kernel for what the frame describes.
static inline void __attribute__((noreturn)) enterFrame(TrapFrame *frame) {
    __asm__ volatile("mov sp, %0; b returnFromTrap" :: "r"(frame));
    __builtin_unreachable();
}

// As in PowerPC/Processor.h.
void prepareProgramFrame(TrapFrame *frame, uintptr_t entry, uintptr_t stackPointer, uint32_t argumentCount, uintptr_t arguments, uintptr_t environment);
int prepareSignalFrame(TrapFrame *frame, uintptr_t recordAddress, uintptr_t handler, uint32_t number, uintptr_t trampoline);
uintptr_t signalRecordAddress(const TrapFrame *frame);
void restoreProgramFrame(TrapFrame *frame, const TrapFrame *saved, int usesFloatingPoint);

#endif
