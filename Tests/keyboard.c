// Keyboard.c on the Mac: the brightness keys of a Mac's wireless keyboard, as a real one sent them, and F1 and F2 with Fn.
// clang -std=c11 -Wall -Wextra -Wno-unused-parameter -Werror -fsanitize=address,undefined -IX51/Shared Tests/keyboard.c -o /tmp/keyboard && /tmp/keyboard
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "X51System.h"
#define X51_USB_H               // the kernel's own headers stay out
#define USB_REQUEST(kind, request) ((uint32_t)(kind) | (uint32_t)(request) << 8)
#define kernelAllocate(size) calloc(1, size)
typedef struct UsbDevice UsbDevice;
typedef struct UsbReader UsbReader;
struct UsbReader {
    UsbDevice *device;
    uint32_t interfaceNumber;
    void (*take)(UsbReader *reader, const uint8_t *report, uint32_t byteCount);
    void (*tend)(UsbReader *reader);
    void (*leave)(UsbReader *reader);
    void *state;
    uint32_t stateSize;
};
static uint32_t now, kinds[32], codes[32], count;
static uint32_t uptimeMilliseconds(void) { return now; }
static void addInputEvent(uint32_t kind, uint32_t code, uint32_t value) { kinds[count] = kind; codes[count++] = code; }
static int askUsbDevice(UsbDevice *device, uint32_t request, uint32_t value, uint32_t index, void *data, uint32_t byteCount) { return 0; }
#include "../X51/Kernel/RaspberryPi/Keyboard.c"

static UsbReader reader;
static void press(uint8_t held, uint8_t key, uint8_t more, uint32_t length) { count = 0; reader.take(&reader, (uint8_t[9]){ held, 0, key, 0, 0, 0, 0, 0, more }, length); }
#define IS(number, kind, code) assert(count > (number) && kinds[number] == (kind) && codes[number] == (code))
int main(void) {
    assert(openWirelessKeyboard(&reader) == 0);
    press(0, 0x3B, 0, 9); IS(0, X51InputKeyDown, X51_KEY_BRIGHTER);
    now = 500; count = 0; repeatKeys(); IS(0, X51InputKeyDown, X51_KEY_BRIGHTER);      // held
    press(0, 0, 0, 9); IS(0, X51InputKeyUp, X51_KEY_BRIGHTER);
    now = 5000; count = 0; repeatKeys(); assert(!count);
    press(1, 0x3A, 0, 9); IS(0, X51InputKeyDown, X51_KEY_DARKER);                      // with Control
    press(0, 0, 0, 9);
    press(0, 0x3A, 2, 9); IS(0, X51InputKeyDown, 0x3A);
    press(0, 0, 2, 9); IS(0, X51InputKeyUp, 0x3A);
    press(0, 0x04, 0, 9); IS(0, X51InputKeyDown, 0x04);
    press(0, 0, 0, 9);
    free(reader.state);
    assert(openKeyboard(&reader, 1, 1) == 0);           // by a cable: as before
    press(0, 0x3B, 0, 8); IS(0, X51InputKeyDown, 0x3B);
    press(0, 0, 0, 8);
    free(reader.state);
    puts("keyboard: right");
}
