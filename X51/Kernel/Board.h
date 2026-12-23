// What the kernel needs of the computer around the processor. Each kind of computer has a
// folder with these: Mach5, or RaspberryPi. The rest of the kernel knows no device's registers.
#ifndef X51_BOARD_H
#define X51_BOARD_H

#include <stdint.h>

extern const char boardName[], boardHostName[];

uint32_t mainMemorySize(void);      // from address 0
uint32_t videoMemorySize(void);     // 0: no display
uintptr_t videoMemoryStart(void);
uint32_t processorHertz(void);      // 0: not known
uint32_t wallClockSeconds(void);    // since 1970
// It is at least that late: a computer without a clock that goes on when it is off takes it from there.
void noteTime(uint32_t seconds);

void printByte(uint8_t byte);       // on the serial console; works from the start
void initializeBoard(void);         // before there are processes
int prepareStorage(void);           // in the first process, which may sleep: finds the volume. 0 or an error
void handleDeviceInterrupt(void);
void timerWasSet(void);             // the processor's own timer, for the next interrupt
void switchPower(uint32_t action) __attribute__((noreturn));

// What boards hand to the rest (Devices.c).
struct X51InputEvent;
void addInputEvent(uint32_t kind, uint32_t code, uint32_t value);
void inputWasAdded(void);

#endif
