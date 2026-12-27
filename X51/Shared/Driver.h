// For drivers: C files that become part of the running kernel.
//
//   cc -driver light.c              makes light.driver
//   driver load light.driver        starts it; `driver remove light` ends it, `driver list` shows all
//
// A driver has a function startDriver, which looks whether its device is there, sets it up and
// returns 0, or a negated X51Error: then the driver goes again. If it has a function stopDriver,
// that is called before it is removed, and may refuse with an error; it has to see to it that the
// driver's tasks end. Devices and interrupts are taken back by the kernel.
//
// What a driver should know:
// - It has no library but this file, no floating point, and 16 KB of stack.
// - Nothing else runs in the kernel until it sleeps, so data needs no locks between two sleeps.
//   Interrupt handlers do not come in between either. They, and `ready`, must not sleep.
// - Whatever it does wrong it does to the whole system: a bad address stops X51.
// - X51 loads the drivers in /System/Drivers and /Home/Drivers when it starts.
#ifndef X51_DRIVER_H
#define X51_DRIVER_H

#include <stddef.h>
#include "DriverKernel.h"
#include "X51System.h"

int startDriver(void);
int stopDriver(void);

extern const DriverKernel *const driverKernel;      // cc makes it, the kernel fills it in

// MARK: Text. Formats have %s, %d, %u, %x (eight digits, or as many as %04x says), %p and %%.

#define print(...) driverKernel->print(__VA_ARGS__)     // on the serial console
// The length, without the zero at the end; what does not fit is left out.
#define formatText(text, capacity, ...) driverKernel->formatText(text, capacity, __VA_ARGS__)
static inline uint32_t strlen(const char *text) { uint32_t length = 0; while (text[length]) length++; return length; }
static inline int strcmp(const char *left, const char *right) {
    while (*left && *left == *right) { left++; right++; }
    return *left - *right;
}
// Whether X51 runs on this computer: "Raspberry Pi 5", "Raspberry Pi 4", "Mach5 Arm64".
static inline int isBoard(const char *name) { return strcmp(driverKernel->boardName, name) == 0; }

// MARK: Memory

static inline void *allocate(uint32_t byteCount) { return driverKernel->allocate(byteCount); }     // cleared; or NULL
// The same for whole pages that only programs and devices with 32 bits of address want: where there is most of it.
static inline void *allocateLarge(uint32_t byteCount) { return driverKernel->allocateLarge(byteCount); }
static inline void release(void *memory, uint32_t byteCount) { driverKernel->release(memory, byteCount); }
static inline void memcpy(void *destination, const void *source, uint32_t byteCount) { driverKernel->copyMemory(destination, source, byteCount); }
static inline void memset(void *memory, int value, uint32_t byteCount) { driverKernel->fillMemory(memory, value, byteCount); }

// A share in main memory that the running program has mapped at `memory`: where the driver finds it, all in a row, or
// NULL. It stays, even when the program gives it up, until it is released.
static inline void *holdShared(const void *memory, uint32_t byteCount) { return driverKernel->holdShared(memory, byteCount); }
static inline void releaseShared(void *held) { driverKernel->releaseShared(held); }

// MARK: Devices' registers, 32 bits wide, by their physical addresses. Accesses keep their order.

static inline uint32_t readRegister(uint64_t address) { return driverKernel->readRegister(address); }
static inline void writeRegister(uint64_t address, uint32_t value) { driverKernel->writeRegister(address, value); }
static inline void changeRegister(uint64_t address, uint32_t cleared, uint32_t set) { writeRegister(address, (readRegister(address) & ~cleared) | set); }
// Reads one that may not be there: 0 if nothing answers.
static inline int tryRegister(uint64_t address, uint32_t *value) { return driverKernel->tryRegister(address, value); }
// The address the driver itself can use, for registers of another width.
static inline volatile void *deviceMemory(uint64_t address) { return driverKernel->deviceMemory(address); }

// For devices that use memory by themselves: where the memory is for them, and before and after
// they use it, that they and the processor see the same in it. Whole pages are best: allocate
// gives those from 4096 bytes on.
static inline uint64_t physicalAddress(const void *memory) { return driverKernel->physicalAddress(memory); }
static inline void settleMemory(const void *memory, uint32_t byteCount) { driverKernel->settleMemory(memory, byteCount); }

// Asks a Raspberry Pi's firmware: a tag and its values, which the answer replaces. 0 or an error.
static inline int askFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount) { return driverKernel->askFirmware(tag, values, valueCount); }

// MARK: Interrupts. The number is the interrupt controller's: 32 more than in a device tree.

// `handler` is called whenever the device wants something; it has to make it stop wanting that.
static inline int handleInterrupt(uint32_t number, void (*handler)(void *context), void *context) { return driverKernel->handleInterrupt(number, handler, context); }

// MARK: Time. Sleeping is measured in hundredths of a second, and never shorter than asked for.

static inline uint32_t uptimeMilliseconds(void) { return driverKernel->uptimeMilliseconds(); }
static inline uint64_t uptimeMicroseconds(void) { return driverKernel->uptimeMicroseconds(); }
static inline void waitMicroseconds(uint32_t microseconds) { driverKernel->waitMicroseconds(microseconds); }  // nobody else runs: only for short times
static inline void sleepMilliseconds(uint32_t milliseconds) { driverKernel->sleepMilliseconds(milliseconds); }
static inline uint32_t clockSeconds(void) { return driverKernel->clockSeconds(); }     // since 1970, as the clock on the wall has it
static inline void setClock(uint32_t seconds) { driverKernel->setClock(seconds); }     // of a computer without one of its own

// MARK: Waiting, and tasks: parts of the driver that run by themselves

// Sleeps until somebody wakes `channel`, any address of the driver's: 0. 1: the milliseconds
// (0: no limit) are over. Negative: the program was interrupted, and gets that as its answer.
static inline int sleepOn(const void *channel, uint32_t milliseconds) { return driverKernel->sleepOn(channel, milliseconds); }
static inline void wake(const void *channel) { driverKernel->wake(channel); }          // and every program that polls
static inline int startTask(const char *name, void (*body)(void *context), void *context) { return driverKernel->startTask(name, body, context); }    // until body returns

// MARK: What programs see

// Makes /dev/NAME, with permissions such as 0666.
static inline int publishDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context) { return driverKernel->publishDevice(name, permissions, calls, context); }
// For `read`: hands out a text, over several reads if need be, and then the end.
static inline int answerText(DeviceRequest *request, const char *text) {
    uint32_t length = strlen(text), start = *request->position < length ? *request->position : length, count = length - start;
    if (count > request->byteCount) count = request->byteCount;
    memcpy(request->bytes, text + start, count);
    *request->position += count;
    return (int)count;
}
// For `write`: whether what was written is this word, with or without a line's end.
static inline int isWord(const DeviceRequest *request, const char *word) {
    uint32_t length = request->byteCount;
    while (length && (request->bytes[length - 1] == '\n' || request->bytes[length - 1] == ' ')) length--;
    if (length != strlen(word)) return 0;
    for (uint32_t index = 0; index < length; index++) if (request->bytes[index] != (uint8_t)word[index]) return 0;
    return 1;
}
// A key, or the pointer: kinds and values as in struct X51InputEvent.
static inline void addInput(enum X51InputKind kind, uint32_t code, uint32_t value) { driverKernel->addInput(kind, code, value); }

#endif
