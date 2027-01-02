// Brightness.c on the Mac: that it finds an LG UltraFine 5K's brightness among its other reports, and that the display has in
// the end what was chosen, also an older one that refuses most of it for a while, or takes it and does nothing.
// clang -std=c11 -Wall -Wextra -Wno-unused-parameter -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi Tests/display-brightness.c -o /tmp/display-brightness && /tmp/display-brightness
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define X51_USB_CONTROLLER_H    // the kernel's own headers stay out
#define USB_REQUEST(kind, request) ((uint32_t)(kind) | (uint32_t)(request) << 8)
#define kernelPrint printf
#define kernelAllocate(size) calloc(1, size)
enum { X51ErrorInvalid = 1, X51ErrorNotFound, X51ErrorNotSupported, X51ErrorOutOfMemory };
typedef struct { int isFar; uint16_t maker; } UsbDevice;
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
static int isFarUsbDevice(const UsbDevice *device) { return device->isFar; }
static uint32_t now;
static uint32_t uptimeMilliseconds(void) { return now; }
static uint8_t kept[6] = { 0xF0, 0xD2 };        // as the real one said it
static int sets, asked, refuses, ignores;       // refuses, ignores: so many times more
static int askUsbDevice(UsbDevice *device, uint32_t request, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    static const uint8_t others[4] = { 0x06, 0x00, 0xFF, 0x09 }, own[4] = { 0x05, 0x80, 0x09, 0x01 };
    if (request == 0x0680) { assert(value == 0x0100 && byteCount == 18); memset(data, 0, 18); memcpy((uint8_t *)data + 8, &device->maker, 2); return 0; }
    if (request == 0x0681) { assert(value == 0x2200 && byteCount == 4); memcpy(data, index == 1 ? own : others, 4); return 0; }
    assert(value == 0x0300 && index == 1 && byteCount == 6);
    asked++;
    if (refuses) { refuses--; return -5; }
    if (request == 0x01A1) { memcpy(data, kept, 6); return 0; }
    assert(request == 0x0921 && !((uint8_t *)data)[4] && !((uint8_t *)data)[5]);
    sets++;
    if (ignores) ignores--; else memcpy(kept, data, 6);
    return 0;
}
static UsbReader reader;
static void sleepMilliseconds(uint32_t milliseconds) { for (uint32_t end = now + milliseconds; now < end; now += 5) if (reader.tend) reader.tend(&reader); }
#include "../X51/Kernel/AppleSilicon/Brightness.c"

static uint32_t keptBrightness(void) { return kept[0] | (uint32_t)kept[1] << 8 | (uint32_t)kept[2] << 16; }
static int plugIn(UsbDevice *device, uint32_t interfaceNumber) { free(reader.state); reader = (UsbReader){ .device = device, .interfaceNumber = interfaceNumber }; return openBrightness(&reader); }
static void letPass(uint32_t milliseconds) { for (uint32_t end = now + milliseconds; now < end; now += 8) reader.tend(&reader); }
int main(void) {
    UsbDevice lg = { 1, 0x043E }, near = { 0, 0x043E }, other = { 1, 0x05AC };
    assert(readBrightness() < 0 && plugIn(&near, 1) < 0 && plugIn(&other, 1) < 0 && plugIn(&lg, 0) < 0 && plugIn(&lg, 2) < 0);
    refuses = 36;                               // at its start
    assert(plugIn(&lg, 1) == 0 && readBrightness() < 0);
    letPass(3000);
    assert(readBrightness() == 100 && !sets);   // as it has it itself until somebody chooses
    asked = 0; letPass(5000);
    assert(!asked);                             // and it is left in peace
    assert(setBrightness(101) < 0 && setBrightness(50) == 0 && readBrightness() == 50);
    letPass(200);
    assert(sets == 1 && asked == 2 && keptBrightness() == 27200 && readBrightness() == 50);
    letPass(5000);
    assert(asked == 2);
    setBrightness(0); letPass(200);
    assert(keptBrightness() == 400);
    sets = 0; ignores = 2; setBrightness(70); letPass(1000);       // it takes it and does nothing
    assert(sets == 3 && keptBrightness() == 37920 && readBrightness() == 70);
    for (int percent = 70; percent >= 20; percent -= 5) { setBrightness((uint32_t)percent); letPass(24); }     // dragged
    letPass(300);
    assert(readBrightness() == 20 && keptBrightness() == 11120);
    refuses = 1000000; setBrightness(40); asked = 0; letPass(200000);      // it gives up, and says what there is
    assert(asked == 1200 && readBrightness() == 20);
    refuses = 0; setBrightness(30); letPass(200);                  // but not for ever
    assert(readBrightness() == 30 && keptBrightness() == 16480);
    reader.leave(&reader);
    assert(readBrightness() < 0);
    kept[0] = 0xF0; kept[1] = 0xD2;
    assert(plugIn(&lg, 1) == 0);                  // it is plugged in again, and gets what was chosen
    letPass(300);
    assert(readBrightness() == 30 && keptBrightness() == 16480);
    for (uint32_t percent = 0; percent <= 100; percent++) { setBrightness(percent); letPass(200); assert(shown == (int)percent && settled == (int)percent); }
    setBrightness(0); letPass(200); brightenForStart();
    assert(keptBrightness() == 27200);            // not dark at the next start
    setBrightness(80); letPass(200); sets = 0; brightenForStart();
    assert(!sets && readBrightness() == 80);
    setBrightness(10); letPass(200); refuses = 1000000; uint32_t before = now; brightenForStart();
    assert(now - before <= 1000);               // and nobody waits for ever
    free(reader.state);
    puts("display brightness: right");
}
