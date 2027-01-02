// The kernel's own Mouse.c with a made-up Apple trackpad, whose description is that of a real one (05ac:0324). By Tests/trackpad.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RASPBERRY_PI 5
#include "../X51/Kernel/RaspberryPi/Mouse.c"

static const uint8_t description[] = {
    0x05,0x01,0x09,0x02,0xa1,0x01,0x09,0x01,0xa1,0x00,0x05,0x09,0x19,0x01,0x29,0x03,0x15,0x00,0x25,0x01,0x85,0x02,0x95,0x03,0x75,0x01,0x81,0x02,
    0x95,0x01,0x75,0x05,0x81,0x01,0x05,0x01,0x09,0x30,0x09,0x31,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x02,0x81,0x06,0x95,0x04,0x75,0x08,0x81,0x01,
    0xc0,0xc0,0x05,0x0d,0x09,0x05,0xa1,0x01,0x06,0x00,0xff,0x09,0x0c,0x15,0x00,0x26,0xff,0x00,0x75,0x08,0x95,0x10,0x85,0x3f,0x81,0x22,0xc0,
    0x06,0x00,0xff,0x09,0x0c,0xa1,0x01,0x06,0x00,0xff,0x09,0x0c,0x15,0x00,0x26,0xff,0x00,0x85,0x44,0x75,0x08,0x96,0x6b,0x05,0x81,0x00,0xc0 };
static uint32_t now = 1000, model = TRACKPAD_USB_C;
static int refuses, wasAsked, points, lines, scrolls, buttonsDown, buttonsUp, placeX, placeY;

uint32_t uptimeMilliseconds(void) { return now; }
uint32_t heldModifiers(void) { return 0; }
void *kernelAllocate(size_t size) { return calloc(1, size); }
void kernelRelease(void *memory, size_t size) { free(memory); }
static char said[400];
static void printCharacter(char character) { size_t length = strlen(said); if (length + 1 < sizeof said) said[length] = character; }
#include <stdarg.h>
#include "print.h"
uint32_t readDisplaySizes(struct X51DisplaySizes *sizes) { sizes->count = 1; sizes->sizes[0].width = 1920; sizes->sizes[0].height = 1080; sizes->sizes[0].scale = 1; return 0; }
void addInputEvent(uint32_t kind, uint32_t code, uint32_t value) {
    if (kind == X51InputScrolled) { points += (int16_t)code; lines += (int32_t)value; scrolls++; }
    if (kind == X51InputPointerMoved) { placeX = (int)(value >> 16); placeY = (int)(value & 0xFFFF); }
    if (kind == X51InputButtonDown) buttonsDown++;
    if (kind == X51InputButtonUp) buttonsUp++;
}
void readPointerRoom(int *width, int *height) { }
void movePointerController(uint32_t *place, int x, int y, int wheel, uint32_t pressed) { }
void nameController(UsbReader *reader, uint32_t place) { }
void leaveController(uint32_t place) { }
int askUsbDevice(UsbDevice *device, uint32_t request, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    if (value == 0x2200) memcpy(data, description, byteCount);
    if (value == 0x0100) { memset(data, 0, byteCount); uint8_t *text = data; text[8] = 0xAC; text[9] = 5; text[10] = (uint8_t)model; text[11] = (uint8_t)(model >> 8); }
    if (value == 0x0302) { wasAsked = request == USB_REQUEST(0x21, 9) && index == 1 && byteCount == 2 && ((uint8_t *)data)[0] == 2 && ((uint8_t *)data)[1] == 1; return refuses ? -1 : 0; }
    return 0;
}

static void letPass(uint32_t milliseconds) { for (uint32_t end = now + milliseconds; (int32_t)(end - now) > 0; now += 4) coastScrolling(); }

#define CHECK(what) do { if (!(what)) { printf("WRONG, line %d: %s (points %d, lines %d, pointer %d,%d)\n", __LINE__, #what, points, lines, placeX, placeY); return 1; } } while (0)

static UsbReader reader;
static void begin(void) { points = lines = scrolls = buttonsDown = buttonsUp = 0; }
// Each finger: number, x, y (up is more), state.
static void touch(int button, int count, const int fingers[][4]) {
    uint8_t report[FINGERS_START + 7 * FINGER_BYTES] = { 2, (uint8_t)button };
    for (int index = 0; index < count; index++) {
        uint8_t *at = report + FINGERS_START + index * FINGER_BYTES;
        uint32_t places = ((uint32_t)fingers[index][1] & 0x1FFF) | ((uint32_t)fingers[index][2] & 0x1FFF) << 13 | (uint32_t)fingers[index][3] << 30;
        for (int byte = 0; byte < 4; byte++) at[byte] = (uint8_t)(places >> 8 * byte);
        at[8] = (uint8_t)(fingers[index][0] | 0x80);
    }
    uint32_t length = FINGERS_START + (uint32_t)count * FINGER_BYTES;
    for (uint32_t sent = 0; sent < length; sent += 64) {
        uint8_t packet[64];
        uint32_t part = length - sent < 64 ? length - sent : 64;
        memcpy(packet, report + sent, part);
        takeMovement(&reader, packet, part);
    }
    now += 8;
}
static void touch1(int button, int x, int y) { touch(button, 1, (const int[][4]){ { 3, x, y, 2 } }); }
static void touch2(int button, int x, int y, int otherX, int otherY) { touch(button, 2, (const int[][4]){ { 3, x, y, 2 }, { 7, otherX, otherY, 2 } }); }

int main(void) {
    reader = (UsbReader){ .interfaceNumber = 1, .packetSize = 64 };
    CHECK(openMouse(&reader, 1, 2, sizeof description) == 0 && wasAsked);
    CHECK(strcmp(said, "USB: pointer 05ac:0324, interface 1, tells its fingers\n") == 0);
    memset(said, 0, sizeof said);
    kernelPrint("%x %04x %2u %d %s%%", 0x5AC, 0x12345, 7, -3, "end");
    CHECK(strcmp(said, "000005ac 12345 07 -3 end%") == 0);
    takeMovement(&reader, (uint8_t[8]){ 2, 0, 10, 5 }, 8);      // still as a mouse
    CHECK(placeX == 970 && placeY == 545);

    begin();                                                    // one finger: right and up
    for (int step = 0; step <= 50; step++) touch1(0, -500 + step * 20, -400 + step * 20);
    CHECK(placeX > 1050 && placeY < 460 && placeX - 970 == 545 - placeY && !scrolls);
    int x = placeX, y = placeY;
    touch(0, 0, NULL);
    touch1(0, 3000, 2000);                                      // put down elsewhere, it stays
    CHECK(placeX == x && placeY == y);
    touch(0, 0, NULL);

    begin();                                                    // two fingers up: towards the end of the page
    for (int step = 0; step <= 50; step++) touch2(0, -100, -1000 + step * 20, 900, -900 + step * 20);
    CHECK(points > 100 && lines == points / POINTS_PER_LINE && placeX == x && placeY == y);
    int up = points;
    for (int step = 50; step >= 0; step--) touch2(0, -100, -1000 + step * 20, 900, -900 + step * 20);
    CHECK(abs(points) <= up / 30 && abs(lines) <= 1);               // as far back, but for the first reports, when the speed is not known yet
    touch(0, 0, NULL);
    letPass(5000);
    begin();                                                    // slowly, too: less than a point a report adds up
    for (int step = 0; step <= 100; step++) touch2(0, -100, step, 900, step);
    CHECK(points >= 100 * SCROLL_SLOWEST / 256 && points <= 100 * SCROLL_SLOWEST / 256 + 2);
    touch1(0, 300, 300); touch1(0, 340, 340);                   // one leaves later
    CHECK(placeX == x && placeY == y);
    now += 200;
    touch1(0, 380, 380);
    CHECK(placeX > x && placeY < y);
    touch(0, 0, NULL);

    begin();                                                    // one holds the button, the other drags
    touch2(1, 0, -2000, 900, 0);
    CHECK(buttonsDown == 1);
    x = placeX;
    for (int step = 1; step <= 20; step++) touch2(1, 0, -2000, 900 + step * 20, 0);
    CHECK(placeX > x && !scrolls);
    touch(0, 0, NULL);
    CHECK(buttonsUp == 1);

    begin();                                                    // seven are two packets, of which the second is no report
    x = placeX; y = placeY;
    for (int step = 0; step < 10; step++) {
        int many[7][4];
        for (int index = 0; index < 7; index++) memcpy(many[index], (int[4]){ index, index * 300, step * 30, 2 }, sizeof many[index]);
        touch(0, 7, many);
    }
    CHECK(placeX == x && placeY == y && !scrolls && !buttonsDown);
    touch(0, 0, NULL);
    touch(0, 2, (const int[][4]){ { 3, 0, 0, 2 }, { 7, 900, 0, 1 } });      // one that only comes near is none
    touch(0, 2, (const int[][4]){ { 3, 40, 0, 2 }, { 7, 900, 60, 1 } });
    CHECK(placeX > x && !scrolls);

    // The same travel in the same time, in either direction, split into small or large reports.
    const int steps[] = { 4, 8, 16, 32, 64 };
    int whole = 0;
    for (int direction = -1; direction <= 1; direction += 2) {
        for (unsigned part = 0; part < sizeof steps / sizeof *steps; part++) {
            touch(0, 0, NULL);
            begin();
            x = placeX; y = placeY;
            touch2(0, 0, 0, 900, 0);
            for (int distance = steps[part]; distance <= 1024; distance += steps[part]) {
                now += (uint32_t)steps[part] / 4 - 8;            // 4 steps a millisecond; touch2 adds the 8
                touch2(0, 0, direction * distance, 900, direction * distance);
            }
            if (!whole) whole = points;
            CHECK(direction * points > 280 && direction * points < 340 && lines == points / POINTS_PER_LINE);
            CHECK(abs(direction * points - abs(whole)) < 30);
            CHECK(placeX == x && placeY == y);
        }
    }
    for (int direction = -1; direction <= 1; direction += 2) {
        touch(0, 0, NULL);
        begin();
        touch2(0, 0, 0, 900, 0);
        // Alternating fingers: each report has a half-unit average, which must accumulate.
        for (int step = 1; step <= 128; step++) {
            touch2(0, 0, direction * ((step + 1) / 2), 900, direction * (step / 2));
            CHECK(abs(points - direction * step * SCROLL_SLOWEST / 512) <= 1);
        }
        CHECK(abs(points - direction * 12) <= 1 && lines == 0);
        for (int step = 127; step >= 0; step--) touch2(0, 0, direction * ((step + 1) / 2), 900, direction * (step / 2));
        CHECK(abs(points) <= 1 && lines == 0);
    }
    touch(0, 0, NULL);
    begin();
    touch2(0, 0, 0, 900, 0);
    for (int step = 0; step < 100; step++) {             // opposing finger motion is not scrolling
        touch2(0, 0, 1, 900, -1);
        touch2(0, 0, 0, 900, 0);
    }
    CHECK(!scrolls);
    touch2(0, 0, 7, 900, 7);
    CHECK(!scrolls);
    touch(0, 0, NULL);                                 // a new gesture must not inherit fractions
    touch2(0, 0, 0, 900, 0);
    touch2(0, 0, 1, 900, 1);
    CHECK(!scrolls);
    touch2(0, 0, 8, 900, 8);
    CHECK(points == 1 && lines == 0);
    touch(0, 0, NULL);

    for (int direction = -1; direction <= 1; direction += 2) {     // a flick: it goes on, ever slower, until it stands
        letPass(5000);
        begin();
        for (int step = 0; step <= 10; step++) touch2(0, 0, direction * step * 60, 900, direction * step * 60);
        int dragged = points, before;
        touch1(0, 0, direction * 600);                             // they do not leave together
        touch(0, 0, NULL);
        before = points; letPass(100);
        int early = direction * (points - before);
        before = points; letPass(100);
        int later = direction * (points - before);
        CHECK(early > 100 && later > 50 && later < early);
        letPass(5000);
        CHECK(direction * (points - dragged) > 1000 && direction * (points - dragged) < 3000 && abs(lines - points / POINTS_PER_LINE) <= 1);
        before = points; letPass(1000);
        CHECK(points == before);
        // A finger put down holds it.
        for (int step = 0; step <= 10; step++) touch2(0, 0, direction * step * 60, 900, direction * step * 60);
        touch(0, 0, NULL);
        letPass(100);
        touch1(0, 0, 0);
        before = points; letPass(1000);
        CHECK(points == before);
        touch(0, 0, NULL);
        // Fingers that stop before they leave do not throw it, nor do slow ones.
        for (int step = 0; step <= 10; step++) touch2(0, 0, direction * step * 60, 900, direction * step * 60);
        now += 100;
        before = points; touch(0, 0, NULL); letPass(1000);
        CHECK(points == before);
        for (int step = 0; step <= 30; step++) touch2(0, 0, direction * step * 4, 900, direction * step * 4);
        before = points; touch(0, 0, NULL); letPass(1000);
        CHECK(points == before);
    }

    letPass(5000);
    for (int thumbFirst = 0; thumbFirst < 2; thumbFirst++) {    // a thumb rests, and trembles, while a finger points
        begin();
        x = placeX; y = placeY;
        if (thumbFirst) touch1(0, 0, -2000);
        for (int step = 0; step <= 40; step++) touch2(0, step % 3, -2000 + step % 2, 900 - step * 10, step * 10);
        CHECK(placeX < x - 30 && placeY < y - 30 && !scrolls);
        x = placeX; y = placeY;
        for (int step = 0; step < 50; step++) touch2(0, step % 3, -2000 + step % 2, 500, 400);      // the finger waits: so does the pointer
        CHECK(placeX == x && placeY == y && !scrolls);
        for (int step = 1; step <= 40; step++) {                // the thumb comes and goes
            if (step % 2) touch(0, 1, (const int[][4]){ { 7, 500 + step * 10, 400 - step * 10, 2 } });
            else touch2(0, 0, -2000, 500 + step * 10, 400 - step * 10);
        }
        CHECK(placeX > x + 40 && placeY > y + 40 && !scrolls);
        x = placeX; y = placeY;
        for (int step = 0; step <= 50; step++) touch2(0, 0, -2000 + step * 20, 900, step * 20);     // then both go: that scrolls
        CHECK(points > 80);
        touch(0, 0, NULL);
        now += 200;
    }
    begin();                                                    // two rest beside it
    x = placeX;
    for (int step = 0; step <= 40; step++) touch(0, 3, (const int[][4]){ { 1, -900, -2000, 2 }, { 2, -500, -2000, 2 }, { 7, step * 10, 0, 2 } });
    CHECK(placeX > x + 30 && !scrolls);
    touch(0, 0, NULL);

    refuses = 1;                                                // it stays a mouse
    CHECK(openMouse(&reader, 1, 2, sizeof description) == 0 && !((Mouse *)reader.state)->hasFingers);
    x = placeX;
    takeMovement(&reader, (uint8_t[8]){ 2, 0, 10, 0 }, 8);
    CHECK(placeX == x + 10);
    refuses = wasAsked = 0; model = 0x1234;                     // another model is not asked
    CHECK(openMouse(&reader, 1, 2, sizeof description) == 0 && !wasAsked && !((Mouse *)reader.state)->hasFingers);
    puts("trackpad: right");
    return 0;
}
