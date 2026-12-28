// The Pi 5's first HDMI socket (Hdmi.c): the sizes the monitor there says it has, and sending one of them.
#ifndef X51_HDMI_H
#define X51_HDMI_H
#include <stdint.h>

typedef struct {
    uint32_t clock, width, front, sync, back, height, above, pulse, below;      // pixels a second, pixels, rows
    uint8_t horizontalIsLow, verticalIsLow, code;       // code: the number the size has in television's list, 0: none
} HdmiMode;
#define HDMI_MODE_LIMIT 16

// Asks the monitor. How many sizes can be sent to it, each once; 0: it does not say, or this board's display chip is another.
uint32_t findHdmiModes(HdmiMode *modes);
// From the bytes of the monitor's answer alone, `length` 128 or 256.
uint32_t readHdmiModes(const uint8_t *bytes, uint32_t length, HdmiMode *modes);
// Sends that from now on, with the picture at `address`: rows of pixels that are the numbers 0xRRGGBB. It sleeps. 0: it did not begin.
int sendHdmiMode(const HdmiMode *mode, uint32_t address, uint32_t bytesPerRow);
// Pictures as programs have them (alpha, red, green, blue), shown from memory: one, and another smaller one above it. In pixels.
typedef struct { uint32_t x, y, width, height, address, bytesPerRow; } HdmiLayer;
int findRoomForLayers(void);    // 0: the display chip has none, or is another
void showLayers(const HdmiLayer *picture, const HdmiLayer *above);      // from the next frame on
int layerIsShown(uint32_t address);     // whether the monitor is sent the picture there now
void leaveLayers(void);         // for the picture of sendHdmiMode, or the firmware's
void leaveHdmiMode(void);       // before the computer starts again: the firmware sends a size of its own, unscrambled
#endif
