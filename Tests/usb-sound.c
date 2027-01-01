// UsbSound.c on the Mac: what it makes of what an LG UltraFine 5K's loudspeakers say of themselves, what it asks of them, and
// what they get.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi Tests/usb-sound.c -o /tmp/usb-sound && /tmp/usb-sound
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_USB_CONTROLLER_H    // the kernel's own headers stay out
#define SOUND_RATE 44100u
#define SPEAKER_PIECE 512u
#define STREAM_PACKET_LIMIT 1024u
#define USB_REQUEST(kind, request) ((uint32_t)(kind) | (uint32_t)(request) << 8)
#define kernelPrint printf
enum { SpeedFull = 1, SpeedLow = 2, SpeedHigh = 3 };
typedef struct { uint32_t speed; int isFar; } UsbDevice;
static int isFarUsbDevice(const UsbDevice *device) { return device->isFar; }
static uint32_t rates, wakes, settings, rests, stops, mutes, volumes, streams;
static int fails, isStuck;          // the next openings; no packet gets there
static void stopUsbStream(void) { stops++; isStuck = 0; }
static int usbStreamHasFailed(void) { return isStuck; }
static void wakeSound(void) { wakes++; }
static int startUsbStream(UsbDevice *device, uint32_t endpoint, uint32_t packetSize, uint32_t interval) { (void)device; assert(endpoint == 14 && packetSize == 294 && interval == 3); streams++; return 0; }
static int askUsbDevice(UsbDevice *device, uint32_t request, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    (void)device;
    if (request == 0x0B01) { assert(value <= 1 && index == 2 && !byteCount); if (!value) { rests++; return 0; } if (fails) { fails--; return -5; } settings++; return 0; }
    if (request == 0x0122) { assert(value == 0x100 && index == 7 && byteCount == 3 && !memcmp(data, "\x80\xBB\x00", 3)); rates++; return 0; }
    assert(index == 0x200);             // unit 2 of interface 0
    if (request == 0x82A1) { *(int16_t *)data = -60 * 256; return 0; }
    if (request == 0x83A1) { *(int16_t *)data = 0; return 0; }
    assert(request == 0x0121);
    if (value >> 8 == 1) { assert(byteCount == 1 && !*(uint8_t *)data && !(value & 0xFF)); mutes++; }
    else { assert(value >> 8 == 2 && byteCount == 2 && *(int16_t *)data == -2560 && (value & 0xFF)); volumes++; }
    return 0;
}
static uint8_t packet[STREAM_PACKET_LIMIT];
static uint32_t room, hurries;
static uint8_t *nextUsbPacket(void) { return room ? packet : NULL; }
static void sendUsbPacket(uint32_t byteCount);
static void hurryUsbStream(void) { hurries++; }
#include "../X51/Kernel/AppleSilicon/UsbSound.c"

static const uint8_t lg[] = { 0x09,0x02,0xc6,0x00,0x03,0x01,0x04,0xc0,0x00,0x09,0x04,0x00,0x00,0x00,0x01,0x01,0x00,0x06,0x0a,0x24,0x01,0x00,0x01,0x4c,0x00,0x02,0x01,0x02,0x0c,0x24,0x02,0x05,0x01,0x02,0x07,0x01,0x01,0x00,0x00,0x00,0x0b,0x24,0x06,0x06,0x05,0x02,0x01,0x00,0x02,0x00,0x00,0x09,0x24,0x03,0x07,0x01,0x01,0x05,0x06,0x00,0x0c,0x24,0x02,0x01,0x01,0x01,0x03,0x02,0x03,0x00,0x00,0x12,0x09,0x24,0x03,0x03,0x01,0x03,0x01,0x02,0x00,0x0d,0x24,0x06,0x02,0x01,0x02,0x01,0x00,0x02,0x00,0x02,0x00,0x00,0x09,0x04,0x01,0x00,0x00,0x01,0x02,0x00,0x00,0x09,0x04,0x01,0x01,0x01,0x01,0x02,0x00,0x00,0x07,0x24,0x01,0x07,0x01,0x01,0x00,0x0b,0x24,0x02,0x01,0x01,0x03,0x18,0x01,0x80,0xbb,0x00,0x09,0x05,0x84,0x05,0x93,0x00,0x04,0x00,0x00,0x07,0x25,0x01,0x01,0x00,0x00,0x00,0x09,0x04,0x02,0x00,0x00,0x01,0x02,0x00,0x00,0x09,0x04,0x02,0x01,0x01,0x01,0x02,0x00,0x00,0x07,0x24,0x01,0x01,0x01,0x01,0x00,0x0b,0x24,0x02,0x01,0x02,0x03,0x18,0x01,0x80,0xbb,0x00,0x09,0x05,0x07,0x09,0x26,0x01,0x04,0x00,0x84,0x07,0x25,0x01,0x01,0x00,0x00,0x00, };
static double heard[200000];
static uint32_t heardCount;
static void sendUsbPacket(uint32_t byteCount) {
    assert(byteCount == 288);           // 48 samples a millisecond, both channels, three bytes each
    room--;
    for (uint32_t index = 0; index < 288; index += 6) {
        assert(!memcmp(packet + index, packet + index + 3, 3));
        heard[heardCount++] = (int32_t)((uint32_t)packet[index] << 8 | (uint32_t)packet[index + 1] << 16 | (uint32_t)packet[index + 2] << 24) / 65536.0;
    }
}
static double play(double hertz) {      // how far from that wave it is at most, of 12000
    uint32_t sample = 0;
    heardCount = 0;
    speakerIsWanted = 1;
    for (int look = 0; look < 400; look++) {
        for (int32_t *piece; (piece = speakerTakes()); givePieceToSpeaker()) for (uint32_t index = 0; index < SPEAKER_PIECE; index++) piece[index] = (int32_t)lround(256 * 12000 * sin(2 * M_PI * hertz * sample++ / 44100));
        room = 8;
        readySpeaker();
        tendSpeaker();
    }
    speakerIsWanted = 0;
    readySpeaker();
    tendSpeaker();
    assert(!isOpen);
    assert(heardCount > 150000);
    double real = 0, imaginary = 0, most = 0;       // where in the wave it began
    for (uint32_t index = 4800; index < 52800; index++) { real += heard[index] * sin(2 * M_PI * hertz * index / 48000); imaginary += heard[index] * cos(2 * M_PI * hertz * index / 48000); }
    double phase = atan2(imaginary, real);
    for (uint32_t index = 100; index < heardCount; index++) most = fmax(most, fabs(heard[index] - 12000 * sin(2 * M_PI * hertz * index / 48000 + phase)));
    return most;
}

int main(void) {
    assert(sizeof lg == 198);
    Format found = readFormat(lg, sizeof lg);
    assert(found.address == 7 && found.interface == 2 && found.setting == 1 && found.sampleBytes == 3 && found.packetSize == 294 && found.interval == 4 && found.rateCount == 1);
    assert(found.unit == 2 && found.controlInterface == 0 && found.changes[0] == 1 && found.changes[1] == 2 && found.changes[2] == 2);      // not the microphone's
    for (uint32_t part = 0; part < sizeof lg; part++) { uint8_t cut[sizeof lg]; memcpy(cut, lg, part); readFormat(cut, part); }
    uint32_t seed = 1;
    for (int turn = 0; turn < 300000; turn++) {
        uint8_t broken[sizeof lg + 1];
        memcpy(broken, lg, sizeof lg);
        for (int change = 0; change < 3; change++) { seed = seed * 1664525 + 1013904223; broken[(seed >> 8) % sizeof lg] = (uint8_t)(seed >> 24); }
        readFormat(broken, sizeof lg);
    }
    UsbDevice device = { SpeedHigh, 0 };
    openSpeaker(&device, lg, sizeof lg); assert(!speakerIsThere && !streams);       // one in a socket of the computer's is not the display's
    assert(!speakerTakes());
    device.isFar = 1;
    openSpeaker(&device, lg, sizeof lg); assert(speakerIsThere && streams == 1 && settings == 1 && rests == 1 && stops == 1 && !isOpen && mutes == 1 && volumes == 2 && wakes == 1);
    static const struct { double hertz, most; } waves[] = { { 440, 2 }, { 1000, 2 }, { 3000, 30 }, { 8000, 1200 } };
    for (uint32_t index = 0; index < 4; index++) { double far = play(waves[index].hertz); printf("%.0f Hz: at most %.1f of 12000 off\n", waves[index].hertz, far); assert(far < waves[index].most); }
    assert(hurries && settings == 5 && rates == 5 && rests == 5 && streams == 5);      // opened for each, closed after it
    speakerIsWanted = 1; readySpeaker(); readySpeaker(); assert(isOpen && settings == 6);
    isStuck = 1; readySpeaker(); assert(isOpen && settings == 7 && rests == 6);     // begins anew
    speakerIsWanted = 0; readySpeaker(); assert(!isOpen);
    fails = 2; speakerIsWanted = 1; readySpeaker(); readySpeaker(); assert(!isOpen && speakerIsThere); readySpeaker(); assert(isOpen);
    speakerIsWanted = 0; readySpeaker();
    fails = 3; speakerIsWanted = 1; for (int look = 0; look < 3; look++) readySpeaker();
    assert(!speakerIsThere && wakes == 2); speakerIsWanted = 0;          // the computer's own has it
    openSpeaker(&device, lg, sizeof lg); assert(speakerIsThere && wakes == 3); wakes = 1;
    leaveSpeaker(&device); assert(!speakerIsThere && wakes == 2 && !speakerTakes()); tendSpeaker();
    openSpeaker(&device, lg, sizeof lg); assert(speakerIsThere);                     // plugged in again
    puts("right");
}
