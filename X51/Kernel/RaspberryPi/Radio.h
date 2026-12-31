// Wi-Fi: what the driver of the chip, Radio.c, and the way to it know of each other. On the Pi 5 that is
// a card controller of its own (RadioBus.c); on the test bench a chip that is only made up (RadioBench.c). An M1 Mac's chip
// is on PCI Express, where packets go another way (AppleSilicon/RadioRings.c).
#ifndef X51_RADIO_H
#define X51_RADIO_H

#include "Peripherals.h"

#ifdef HAS_RADIO
#ifdef APPLE_SILICON
int startRadioRings(const uint8_t address[6]);      // finds the chip and gives it its program. 0 or an error. Sleeps
int takeRadioPackets(void);                         // how many there were
const char *radioTrouble(void);                     // why it has to be started again, told once; NULL: it does not
int beginRadioCommand(uint32_t command, const void *bytes, uint32_t length);    // 0 or an error
int radioHasAnswered(void);
int endRadioCommand(void *result, uint32_t length); // after that. 0 or the chip's own error
int radioTakesFrames(const uint8_t *frame);         // now; or it prepares for frames like this one
void sendFrameToRadio(const uint8_t *frame, uint32_t length);
void closeRadioWay(void);                           // the network is gone

// Radio.c, for that
int openRadioFile(const char *name, Location *location, uint32_t *length);
uint32_t prepareRadioSettings(uint8_t *text, uint32_t length, const uint8_t address[6]);    // as the chip wants them, in place; the length
void takeRadioEvent(const uint8_t *event, uint32_t length);
int hasRoomForRadioFrame(void);
void takeRadioFrame(const uint8_t *frame, uint32_t length);
#else
// The chip has three "functions" with registers of their own: the bus itself, the inside of the chip, and frames.
enum { RadioBus = 0, RadioInside = 1, RadioFrames = 2 };
#define RADIO_INSIDE_BLOCK 64u
#define RADIO_FRAMES_BLOCK 512u

int startRadioBus(void);            // switches the chip on, and finds it. 0 or an error
int readRadioByte(uint32_t function, uint32_t address);                     // or an error
int writeRadioByte(uint32_t function, uint32_t address, uint32_t value);    // 0 or an error
// A multiple of 4 bytes, to or from addresses that go on, or always the same. 0 or an error.
int moveRadioBytes(uint32_t function, int isWrite, uint32_t address, int goesOn, void *bytes, uint32_t count);
#endif

// Radio.c, for Board.c
void readRadioAddress(uint8_t address[6]);
void sendRadioFrame(const uint8_t *frame, uint32_t length);
uint32_t receiveRadioFrame(uint8_t *frame);
void listenForRadioFrames(void);
#endif
#endif
