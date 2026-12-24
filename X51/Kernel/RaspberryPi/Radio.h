// Wi-Fi: what the driver of the chip, Radio.c, and the way to it know of each other. On the Pi 5 that is
// a card controller of its own (RadioBus.c); on the test bench a chip that is only made up (RadioBench.c).
#ifndef X51_RADIO_H
#define X51_RADIO_H

#include "Peripherals.h"

#ifdef HAS_RADIO
// The chip has three "functions" with registers of their own: the bus itself, the inside of the chip, and frames.
enum { RadioBus = 0, RadioInside = 1, RadioFrames = 2 };
#define RADIO_INSIDE_BLOCK 64u
#define RADIO_FRAMES_BLOCK 512u

int startRadioBus(void);            // switches the chip on, and finds it. 0 or an error
int readRadioByte(uint32_t function, uint32_t address);                     // or an error
int writeRadioByte(uint32_t function, uint32_t address, uint32_t value);    // 0 or an error
// A multiple of 4 bytes, to or from addresses that go on, or always the same. 0 or an error.
int moveRadioBytes(uint32_t function, int isWrite, uint32_t address, int goesOn, void *bytes, uint32_t count);

// Radio.c, for Board.c
void readRadioAddress(uint8_t address[6]);
void sendRadioFrame(const uint8_t *frame, uint32_t length);
uint32_t receiveRadioFrame(uint8_t *frame);
void listenForRadioFrames(void);
#endif
#endif
