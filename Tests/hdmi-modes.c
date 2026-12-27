// What Hdmi.c makes of a monitor's answer, on the Mac:
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined Tests/hdmi-modes.c -o /tmp/hdmi-modes && /tmp/hdmi-modes
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HDMI_IS_TESTED
#define HDMI_READS_ONLY
#include "../X51/Kernel/RaspberryPi/Hdmi.c"

static const char *monitor =    // an LG HDR 4K, as read on a Pi 5
    "00 ff ff ff ff ff ff 00 1e 6d 06 77 71 02 0c 00 01 20 01 03 80 3c 22 78 ea 3e 31 ae 50 47 ac 27 0c 50 54 21 08 00 71 40 81 80 81 c0 a9 c0 d1 c0 "
    "81 00 01 01 01 01 4d d0 00 a0 f0 70 3e 80 30 20 35 00 58 54 21 00 00 1a a3 66 00 a0 f0 70 1f 80 30 20 35 00 58 54 21 00 00 1a 00 00 00 fd 00 38 "
    "3d 1e 87 3c 00 0a 20 20 20 20 20 20 00 00 00 fc 00 4c 47 20 48 44 52 20 34 4b 0a 20 20 20 01 39 02 03 3b 71 4d 90 22 20 1f 12 03 04 01 61 60 5d "
    "5e 5f 23 09 07 07 6d 03 0c 00 20 00 b8 3c 20 00 60 01 02 03 67 d8 5d c4 01 78 80 03 e3 0f 00 03 e3 05 c0 00 e6 06 05 01 52 48 5d 02 3a 80 18 71 "
    "38 2d 40 58 2c 45 00 58 54 21 00 00 1e 56 5e 00 a0 a0 a0 29 50 30 20 35 00 58 54 21 00 00 1a 00 00 00 ff 00 32 30 31 4e 54 48 4d 50 35 30 35 37 "
    "0a 00 00 00 00 00 00 00 00 00 00 00 00 00 00 df";
static uint8_t bytes[256];
static HdmiMode modes[HDMI_MODE_LIMIT];

static void read(void) { for (int index = 0; index < 256; index++) bytes[index] = (uint8_t)strtoul(monitor + index * 3, NULL, 16); }
static void seal(uint8_t *block) { uint32_t sum = 0; for (int index = 0; index < 127; index++) sum += block[index]; block[127] = (uint8_t)(0u - sum); }
static const HdmiMode *find(uint32_t count, uint32_t width, uint32_t height) {
    for (uint32_t index = 0; index < count; index++) if (modes[index].width == width && modes[index].height == height) return &modes[index];
    return NULL;
}

int main(void) {
    read();
    uint32_t count = readHdmiModes(bytes, 256, modes);
    static const uint32_t wanted[][3] = { { 3840, 2160, 533250000 }, { 2560, 1440, 241500000 }, { 1920, 1080, 148500000 }, { 1600, 900, 108000000 }, { 1280, 1024, 108000000 }, { 1280, 800, 71000000 }, { 1280, 720, 74250000 }, { 1024, 768, 65000000 } };
    assert(count == 8);
    for (int index = 0; index < 8; index++) { const HdmiMode *mode = find(count, wanted[index][0], wanted[index][1]); assert(mode && mode->clock == wanted[index][2]); }
    assert(modes[0].width == 3840 && find(count, 1920, 1080)->code == 16 && !modes[0].code && modes[0].verticalIsLow && !modes[0].horizontalIsLow);

    // Without the fast link 4K is only there with 30 pictures a second, and a DVI monitor has no 1440p.
    bytes[170] = 0; seal(bytes + 128);
    count = readHdmiModes(bytes, 256, modes);
    assert(find(count, 3840, 2160)->clock < 300000000 && find(count, 2560, 1440));
    read();
    count = readHdmiModes(bytes, 128, modes);
    assert(!find(count, 3840, 2160) && !find(count, 2560, 1440) && find(count, 1920, 1080));
    bytes[20] = 0; seal(bytes); assert(readHdmiModes(bytes, 256, modes) == 0);      // for an analog cable
    read(); bytes[60] ^= 1; assert(readHdmiModes(bytes, 256, modes) == 0);          // damaged
    read(); bytes[200] ^= 1; assert(readHdmiModes(bytes, 256, modes) == readHdmiModes(bytes, 128, modes));

    srand(5);
    for (int round = 0; round < 300000; round++) {
        read();
        for (int change = rand() % 12; change >= 0; change--) bytes[8 + rand() % 248] = (uint8_t)rand();
        seal(bytes); seal(bytes + 128);
        count = readHdmiModes(bytes, 256, modes);
        assert(count <= HDMI_MODE_LIMIT);
        for (uint32_t index = 0; index < count; index++) assert(modes[index].width >= 1024 && modes[index].width <= 4096 && modes[index].clock <= 600000000 && modes[index].back && picturesPerSecond(&modes[index]) <= 6100);
    }
    puts("The monitor's sizes are read right.");
    return 0;
}
