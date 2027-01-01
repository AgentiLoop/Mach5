// Bluetooth of an M1 Mac, Bluetooth.c and BluetoothRings.c, with a made-up BCM4378 and a keyboard and a mouse like Apple's, on
// the Mac: its program, its rings, looking for them, a code to type, a wrong one, their reports through the kernel's own
// Keyboard.c and Mouse.c, a link that ends and comes back with the key, strangers, and a way to the chip that is opened anew.
// clang -std=gnu11 -g -w -D_FORTIFY_SOURCE=0 -fsanitize=address,undefined -fno-sanitize-recover=all -DAPPLE_SILICON -IX51/Kernel -IX51/Kernel/Arm64 -IX51/Kernel/AppleSilicon -IX51/Kernel/RaspberryPi -IX51/Shared -IX51/Strata/include Tests/m1-bluetooth.c -o /tmp/m1-bluetooth && /tmp/m1-bluetooth
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define kernelAddress kernelAddressOfKernel     // the chip's are made up here
#define physicalAddress physicalAddressOfKernel
#define readDevice readRealDevice
#define writeDevice writeRealDevice
#include "Bluetooth.h"
#include "Usb.h"
#undef kernelAddress
#undef physicalAddress
#undef readDevice
#undef writeDevice
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static void *kernelAddress(PhysicalAddress address);
static PhysicalAddress physicalAddress(const void *memory) { return (uintptr_t)memory; }
#define readTimeBase() (now)
#include "../X51/Kernel/RaspberryPi/Mouse.c"
#undef DESCRIPTION_LIMIT
#include "../X51/Kernel/RaspberryPi/Keyboard.c"
static uint64_t now = 1000000;      // microseconds
#define send sendRing
#include "../X51/Kernel/AppleSilicon/BluetoothRings.c"
#undef send
#undef STATE
#define signal signalDevice
#define start startBluetooth
#include "../X51/Kernel/AppleSilicon/Bluetooth.c"
#undef signal
#undef start

#define CHECK(what) do { if (!(what)) { printf("%s\nWRONG, line %d, step %d: %s (pointer %d,%d, scrolled %d, keys %u %u)\n", said, __LINE__, step, #what, placeX, placeY, (int)scrolledPoints, keyDowns, keyUps); exit(1); } } while (0)
static char said[65536];
static int step, placeX, placeY;
static uint32_t keyDowns, keyUps, scrolledPoints;
uint32_t timeBaseHertz = 1000000;
uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return milliseconds * 1000ull; }
uint32_t uptimeMilliseconds(void) { return (uint32_t)(now / 1000); }
#include <stdarg.h>
void kernelPrint(const char *format, ...) { va_list list; va_start(list, format); vsnprintf(said + strlen(said), sizeof said - strlen(said), format, list); va_end(list); }
int formatText(char *text, uint32_t capacity, const char *format, ...) { va_list list; va_start(list, format); int length = vsnprintf(text, capacity, format, list); va_end(list); return length; }
void copyText(char *to, const char *from, size_t capacity) { strlcpy(to, from, capacity); }
void *kernelAllocate(size_t count) { return calloc(1, count); }
void kernelRelease(void *memory, size_t count) { free(memory); }
void *allocatePages(uint32_t order) { void *pages = aligned_alloc(16384, PAGE_SIZE << order); memset(pages, 0, PAGE_SIZE << order); return pages; }
int readRandomWord(uint32_t *word) { *word = arc4random(); return 1; }
void notifyStream(const void *channel) {}
void wakeSleepers(const void *channel) {}
void inputWasAdded(void) {}
int inputIsWaiting(void) { return 0; }
Process *startKernelProcess(const char *name, void (*body)(void)) { return NULL; }
int copyToUser(UserAddress to, const void *from, uint32_t count) { memcpy((void *)to, from, count); return 0; }
int copyFromUser(void *to, UserAddress from, uint32_t count) { memcpy(to, (void *)from, count); return 0; }
static jmp_buf ended;
void endKernelProcess(void) { longjmp(ended, 2); }
void tellRadioTranslation(void) {}

static uint32_t lastKey, lastModifiers, buttonDowns, buttonUps;
void addInputEvent(uint32_t kind, uint32_t code, uint32_t value) {
    if (kind == X51InputKeyDown) { keyDowns++; lastKey = code; lastModifiers = value; }
    if (kind == X51InputKeyUp) keyUps++;
    if (kind == X51InputScrolled) scrolledPoints += (uint32_t)(int16_t)code;
    if (kind == X51InputPointerMoved) { placeX = (int)(value >> 16); placeY = (int)(value & 0xFFFF); }
    if (kind == X51InputButtonDown) buttonDowns++;
    if (kind == X51InputButtonUp) buttonUps++;
}
uint32_t readDisplaySizes(struct X51DisplaySizes *sizes) { sizes->count = 1; sizes->sizes[0].width = 1920; sizes->sizes[0].height = 1080; sizes->sizes[0].scale = 1; return 0; }
void readPointerRoom(int *width, int *height) {}
int readMainPart(struct X51DisplayInformation *information, uint32_t *left, uint32_t *top) { return 0; }
void keepPointerInSight(int *x, int *y) {}
void movePointerController(uint32_t *place, int x, int y, int wheel, uint32_t pressed) {}
void nameController(UsbReader *reader, uint32_t place) {}
void leaveController(uint32_t place) {}
static UsbDevice cableUsb;
static uint8_t cableHost[25] = { 0x35, 1, 1, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
static int cableWrites, cableReads, cableError, cableBadAddress, cableBadReadback, cableIgnoresKey;
int askUsbDevice(UsbDevice *device, uint32_t request, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    CHECK(device == &cableUsb && index == 0);
    cableReads++;
    if (cableError) return -X51ErrorDevice;
    if (value == 0x0100) {
        CHECK(byteCount == 18);
        memset(data, 0, byteCount);
        memcpy((uint8_t *)data + 8, "\xAC\x05\x65\x02", 4);
    } else if (value == 0x0302) {
        CHECK(request == USB_REQUEST(0x21, 9) && byteCount == 2);
    } else if (value == 0x0334) {
        CHECK(request == USB_REQUEST(0xA1, 1) && byteCount == 77);
        memset(data, 0, byteCount);
        ((uint8_t *)data)[0] = 0x34;
        if (!cableBadAddress) memcpy((uint8_t *)data + 4, "\x16\x15\x14\x13\x12\x11", 6);
    } else {
        CHECK(value == 0x0335 && byteCount == 25);
        if (request == USB_REQUEST(0x21, 9)) {
            CHECK(!memcmp(data, "\x35\1\1", 3));
            CHECK(!memcmp((uint8_t *)data + 3, "\x14\x98\x77\x0A\x0B\x0C", 6));
            memcpy(cableHost, data, byteCount);
            cableWrites++;
        } else {
            CHECK(request == USB_REQUEST(0xA1, 1));
            memcpy(data, cableHost, byteCount);
            if (cableBadReadback && cableWrites) ((uint8_t *)data)[3] ^= 1;
        }
    }
    return 0;
}

static uint8_t program[358605], region[786], measured[1000];
int openVolumeNode(const char *path, Location *location, StrataNodeInformation *information) {
    memset(information, 0, sizeof *information);
    if (strcmp(path, "/System/Firmware/atlantisb-bluetooth-u.bin") == 0) { location->node = 1; information->size = sizeof program; return 0; }
    if (strcmp(path, "/System/Firmware/atlantisb-bluetooth-u.ptb") == 0) { location->node = 2; information->size = sizeof region; return 0; }
    return -X51ErrorNotFound;
}
int readVolumeNode(Location location, uint32_t offset, void *memory, uint32_t count) { memcpy(memory, (location.node == 1 ? program : region) + offset, count); return (int)count; }
void releaseNode(Location location) {}
const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    if (strcmp(name, "module-instance") == 0) { *length = 10; return "atlantisb"; }
    if (strcmp(name, "name") == 0) { *length = 10; return "bluetooth"; }
    if (strcmp(name, "bluetooth-taurus-calibration-bf") == 0) { *length = sizeof measured; return measured; }
    if (strcmp(name, "mac-address-bluetooth0") == 0) { *length = 6; return "\x14\x98\x77\x0A\x0B\x0C"; }
    return NULL;
}

// MARK: - The chip

static uint8_t *visible, fuseBytes[FUSES_BYTES];
static uint32_t stage, state, wantedState, age = 1, contextAt, programAt, programSize, calibrationCount, regionCount, ownLinks;
static struct { uint32_t at, count, follow; } tos[9], cames[6];
static uint8_t chipAddress[6], listening, sleepAsked;
static int credits = 4, inFlight, isReset;

uint32_t radioLinkAge(void) { return age; }
uint32_t readBluetoothHead(uint32_t offset) { return 0; }
void writeBluetoothHead(uint32_t offset, uint32_t value) {}
int reachBluetooth(uint64_t memory, uint32_t byteCount) {
    visible = (uint8_t *)memory;
    CHECK(!(memory & 0x3FFF));
    stage = state = contextAt = 0;
    inFlight = 0;
    memset(tos, 0, sizeof tos);
    memset(cames, 0, sizeof cames);
    return 1;
}
static uint8_t *seenAt(uint32_t address, uint32_t count) {
    CHECK(address >= BLUETOOTH_SEES_MEMORY_AT && address - BLUETOOTH_SEES_MEMORY_AT + count <= PAGE_SIZE << SHARED_ORDER);
    return visible + (address - BLUETOOTH_SEES_MEMORY_AT);
}
static uint16_t *placeOf(uint32_t field, uint32_t ring) { return (uint16_t *)(void *)seenAt(readNumber(seenAt(contextAt, 104) + field, 4) + ring * 2, 2); }
#define CAME_HEAD 16
#define TO_TAIL 24
#define CAME_TAIL 32
#define TO_HEAD 40
static void give(uint32_t came, uint32_t ring, uint32_t number, const uint8_t *bytes, uint32_t length) {
    uint16_t *head = placeOf(CAME_HEAD, came);
    uint32_t next = (*head + 1u) % cames[came].count;
    CHECK(cames[came].count && next != *placeOf(CAME_TAIL, came));
    uint8_t *item = seenAt(cames[came].at + *head * (16 + cames[came].follow), 16 + cames[came].follow);
    memset(item, 0, 16);
    writeNumber(item + 2, 2, ring);
    writeNumber(item + 4, 2, number);
    writeNumber(item + 6, 4, length);
    if (length && length <= cames[came].follow && !(ring == 6 && length > 100)) { item[0] = 2; memcpy(item + 16, bytes, length); }
    else if (length) {                          // one of the rooms X51 has given
        uint8_t *room = seenAt(tos[6].at + *placeOf(TO_TAIL, 6) * 16, 16);
        CHECK(ring == 6 && room[0] == 1 && readNumber(room + 1, 2) >= length);
        item[0] = 1;
        writeNumber(item + 4, 2, readNumber(room + 12, 2));
        memcpy(seenAt(readNumber(room + 4, 4), length), bytes, length);
    }
    if (ring == 2 || ring == 6) {
        CHECK(*placeOf(TO_TAIL, ring) != *placeOf(TO_HEAD, ring));
        *placeOf(TO_TAIL, ring) = (uint16_t)((*placeOf(TO_TAIL, ring) + 1u) % tos[ring].count);
    }
    *head = (uint16_t)next;
}
static void event(uint32_t kind, const void *bytes, uint32_t length) {
    uint8_t all[300] = { (uint8_t)kind, (uint8_t)length };
    memcpy(all + 2, bytes, length);
    give(2, 2, 0, all, length + 2);
}
#define EVENT(kind, ...) event(kind, (uint8_t[]){ __VA_ARGS__ }, sizeof((uint8_t[]){ __VA_ARGS__ }))

// Two devices: 0 a keyboard that wants a code, 1 a mouse. 2 is somebody's telephone.
#define KEYBOARD_ADDRESS 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
#define MOUSE_ADDRESS 0x11, 0x12, 0x13, 0x14, 0x15, 0x16
#define PHONE_ADDRESS 0x21, 0x22, 0x23, 0x24, 0x25, 0x26
static const uint8_t addresses[3][6] = { { KEYBOARD_ADDRESS }, { MOUSE_ADDRESS }, { PHONE_ADDRESS } };
static struct { int isLinked, isEncrypted, hasKey, isPairing; uint8_t key[16]; uint16_t remote[2]; int settled[2]; uint32_t lights, features, fingers; } far[3];
static int typesRightCode = 1, isRejected, callAnswered;
static uint32_t shownCode;
static int farOf(const uint8_t *address) { for (int index = 0; index < 3; index++) if (!memcmp(addresses[index], address, 6)) return index; CHECK(!"an address nobody has"); return 0; }
static void eventFor(uint32_t kind, int who, const void *more, uint32_t length) { uint8_t bytes[64]; memcpy(bytes, addresses[who], 6); memcpy(bytes + 6, more, length); event(kind, bytes, 6 + length); }
static void link(int who) {
    uint8_t bytes[11] = { 0, (uint8_t)(0x40 + who), 0 };
    memcpy(bytes + 3, addresses[who], 6);
    bytes[9] = 1;
    far[who].isLinked = 1; far[who].isEncrypted = 0;
    memset(far[who].remote, 0, 4); memset(far[who].settled, 0, 8);
    event(3, bytes, 11);
}
static void unlink_(int who, uint8_t reason) { far[who].isLinked = far[who].isEncrypted = 0; EVENT(5, 0, (uint8_t)(0x40 + who), 0, reason); }
static void farSends(int who, uint32_t channel, const void *bytes, uint32_t length) {      // in two parts when it is long
    uint8_t all[1100];
    uint32_t whole = length + 4, first = whole > 24 ? 24 : whole;
    writeNumber(all + 4, 2, length); writeNumber(all + 6, 2, channel);
    memcpy(all + 8, bytes, length);
    writeNumber(all, 2, (0x40u + who) | 0x2000); writeNumber(all + 2, 2, first);
    give(2, 6, 0, all, first + 4);
    if (first == whole) return;
    uint8_t rest[1100];
    writeNumber(rest, 2, (0x40u + who) | 0x1000); writeNumber(rest + 2, 2, whole - first);
    memcpy(rest + 4, all + 4 + first, whole - first);
    give(2, 6, 0, rest, whole - first + 4);
}
#define FAR(who, channel, ...) farSends(who, channel, (uint8_t[]){ __VA_ARGS__ }, sizeof((uint8_t[]){ __VA_ARGS__ }))
static void endAuthentication(int who, int isRight) {
    if (!isRight) { uint8_t failed[7] = { 5 }; memcpy(failed + 1, addresses[who], 6); event(0x36, failed, 7); EVENT(6, 5, (uint8_t)(0x40 + who), 0); return; }
    if (far[who].isPairing) {
        uint8_t done[7] = { 0 }; memcpy(done + 1, addresses[who], 6); event(0x36, done, 7);
        uint8_t key[17]; for (int index = 0; index < 16; index++) far[who].key[index] = key[index] = (uint8_t)arc4random(); key[16] = 5;
        far[who].hasKey = 1; far[who].isPairing = 0;
        eventFor(0x18, who, key, 17);
    }
    EVENT(6, 0, (uint8_t)(0x40 + who), 0);
}

static void obey(const uint8_t *bytes, uint32_t length) {
    uint32_t which = readNumber(bytes, 2);
    const uint8_t *more = bytes + 3;
    CHECK(bytes[2] == length - 3);
    CHECK(isReset || which == 0xFD97 || which == 0xFE0D || which == 0xFC01 || which == 0x0C03);
    int goesOn = which == 0x0401 || which == 0x0405 || which == 0x0406 || which == 0x0409 || which == 0x040A || which == 0x0411 || which == 0x0413 || which == 0x0419;
    if (goesOn) EVENT(0x0F, 0, 1, (uint8_t)which, (uint8_t)(which >> 8));
    else {
        uint8_t done[20] = { 1, (uint8_t)which, (uint8_t)(which >> 8), 0 };
        uint32_t count = 4;
        if (which == 0x1005) { done[4] = 0xFD; done[5] = 3; done[7] = (uint8_t)credits; count = 11; }
        if (which == 0x1009) { memcpy(done + 4, chipAddress, 6); count = 10; }
        if (which == 0xFE0D) done[3] = 0x12;    // newer programs refuse it
        event(0x0E, done, count);
    }
    int who = which == 0x0405 || which == 0x0409 || which == 0x040A || (which >= 0x040B && which <= 0x040E) || which == 0x0419 || (which >= 0x042B && which <= 0x0434) ? farOf(more) : which == 0x0406 || which == 0x0411 || which == 0x0413 ? (int)more[0] - 0x40 : 0;
    switch (which) {
    case 0xFD97: CHECK(length == 236 && more[0] == 3 && readNumber(more + 1, 2) == 4 - calibrationCount); CHECK(!memcmp(more + 3, measured + calibrationCount * 230, calibrationCount == 4 ? 80 : 230)); calibrationCount++; break;
    case 0xFE0D: CHECK(length == 212); regionCount++; break;
    case 0xFC01: memcpy(chipAddress, more, 6); break;
    case 0x0C03: isReset = 1; break;
    case 0x0C1A: listening = more[0]; break;
    case 0x0401:
        CHECK(readNumber(more, 3) == 0x9E8B33);
        EVENT(2, 1, KEYBOARD_ADDRESS, 1, 0, 0, 0x40, 0x25, 0, 0x34, 0x12);
        EVENT(2, 1, PHONE_ADDRESS, 1, 0, 0, 0x0C, 0x02, 0x5A, 0, 0);
        EVENT(2, 1, MOUSE_ADDRESS, 1, 0, 0, 0x80, 0x25, 0, 0, 0);
        EVENT(2, 1, MOUSE_ADDRESS, 1, 0, 0, 0x80, 0x25, 0, 0, 0);
        EVENT(1, 0);
        break;
    case 0x0419: { uint8_t name[255] = { 0 }; memcpy(name + 1, addresses[who], 6); strcpy((char *)name + 7, who ? "Magic Mouse" : "Magic Keyboard"); event(7, name, 255); break; }
    case 0x0405: if (who == 2) CHECK(!"the telephone is called"); ownLinks++; link(who); break;
    case 0x0409: CHECK(who != 2); callAnswered = 1; link(who); break;
    case 0x040A: isRejected++; break;
    case 0x0406: if (far[who].isLinked) unlink_(who, 0x16); break;
    case 0x0411: eventFor(0x17, who, NULL, 0); break;
    case 0x040B:
        if (who == 1 && cableIgnoresKey) { EVENT(6, REASON_KEY_IS_MISSING, 0x41, 0); break; }
        CHECK(far[who].hasKey); endAuthentication(who, !memcmp(more + 6, far[who].key, 16)); break;
    case 0x040C: far[who].isPairing = 1; far[who].hasKey = 0; eventFor(0x31, who, NULL, 0); break;
    case 0x042B:
        CHECK(more[6] == 1 && more[7] == 0 && more[8] == (who ? 4 : 5));
        if (who == 0) { shownCode = arc4random() % 1000000; uint8_t code[4]; writeNumber(code, 4, shownCode); eventFor(0x3B, 0, code, 4); }
        else eventFor(0x33, who, "\0\0\0\0", 4);
        break;
    case 0x042C: CHECK(who == 1); endAuthentication(1, 1); break;
    case 0x0413: CHECK(more[2] == 1); far[who].isEncrypted = 1; EVENT(8, 0, (uint8_t)(0x40 + who), 0, 1); break;
    default: break;
    }
}

static void takeFar(const uint8_t *bytes, uint32_t length) {
    int who = (int)(readNumber(bytes, 2) & 0xFFF) - 0x40;
    if (who < 0 || who > 2 || !far[who].isLinked) return;
    CHECK(readNumber(bytes, 2) >> 12 == 2 && readNumber(bytes + 2, 2) == length - 4 && readNumber(bytes + 4, 2) == length - 8);
    EVENT(0x13, 1, (uint8_t)(0x40 + who), 0, 1, 0);
    uint32_t channel = readNumber(bytes + 6, 2), count;
    const uint8_t *more = bytes + 8;
    if (channel == 1) {
        count = readNumber(more + 2, 2);
        CHECK(count == length - 12);
        uint8_t number = more[1];
        const uint8_t *is = more + 4;
        switch (more[0]) {
        case 2: {                               // it opens one: thinks about it first
            int which = is[0] == 0x13;
            CHECK(far[who].isEncrypted && (is[0] == 0x11 || is[0] == 0x13) && (!which || far[who].settled[0] == 3));
            far[who].remote[which] = (uint16_t)readNumber(is + 2, 2);
            FAR(who, 1, 3, number, 8, 0, 0, 0, is[2], is[3], 1, 0, 0, 0);
            FAR(who, 1, 3, number, 8, 0, (uint8_t)(0x70 + which), 0, is[2], is[3], 0, 0, 0, 0);
            FAR(who, 1, 4, 9, 8, 0, is[2], is[3], 0, 0, 1, 2, 0xA0, 2);
            break;
        }
        case 3: { if (number == 5) { CHECK(readNumber(is + 4, 2) == 2); break; } int which = readNumber(is + 2, 2) == 0x71; CHECK(readNumber(is + 4, 2) == 0); far[who].remote[which] = (uint16_t)readNumber(is, 2); FAR(who, 1, 4, 9, 4, 0, is[0], is[1], 0, 0); break; }
        case 4: { int which = is[0] == 0x71; CHECK(is[0] == 0x70 || is[0] == 0x71); far[who].settled[which] |= 1; FAR(who, 1, 5, number, 6, 0, (uint8_t)far[who].remote[which], 0, 0, 0, 0, 0); break; }
        case 5: { int which = is[0] == 0x71; CHECK(number == 9 && !readNumber(is + 4, 2)); far[who].settled[which] |= 2; break; }
        case 11: CHECK(number == 77 && is[0] == 2); far[who].features++; break;
        default: break;
        }
        return;
    }
    if (who == 0) { CHECK(channel == 0x71 && more[0] == 0xA2 && more[1] == 1 && length == 11); far[0].lights = 0x100 | more[2]; return; }
    CHECK(channel == 0x70 && more[0] == 0x53);
    if (more[1] == 0xF1) { FAR(1, far[1].remote[0], 0x02); return; }        // the first does not understand it
    CHECK(more[1] == 0xD7 && more[2] == 1);
    far[1].fingers++;
}

static void takeBell(uint32_t value) {
    uint32_t bell = value >> 8 & 0xFF, head = value >> 16;
    CHECK(value & 0x20);
    static const uint8_t ringOf[5] = { 0, 1, 2, 5, 6 };
    if (bell == 6) return;
    CHECK(bell < 5);
    uint32_t ring = ringOf[bell];
    if (!tos[ring].count) return;
    CHECK(*placeOf(TO_HEAD, ring) == head);
    if (ring == 2 || ring == 6) return;
    while (*placeOf(TO_TAIL, ring) != *placeOf(TO_HEAD, ring)) {
        uint16_t *tail = placeOf(TO_TAIL, ring);
        uint8_t item[16 + 264];
        memcpy(item, seenAt(tos[ring].at + *tail * (16 + tos[ring].follow), 16 + tos[ring].follow), 16 + tos[ring].follow);
        *tail = (uint16_t)((*tail + 1u) % tos[ring].count);
        uint32_t length = readNumber(item + 1, 2);
        const uint8_t *bytes = item[0] == 2 ? item + 16 : seenAt(readNumber(item + 4, 4), length);
        CHECK(item[0] == (ring == 5 ? 1 : 2));
        uint8_t copy[1100];
        memcpy(copy, bytes, length);
        if (ring == 0) {
            uint32_t which = readNumber(copy + 4, 2), at = readNumber(copy + 8, 4);
            CHECK(length == 52 && which == readNumber(copy + 6, 2));
            if (copy[0] == 2) { cames[which].at = at; cames[which].count = readNumber(copy + 16, 2); cames[which].follow = copy[2] * 4u; }
            else { CHECK(copy[0] == 1); tos[which].at = at; tos[which].count = readNumber(copy + 24, 2); tos[which].follow = copy[2] * 4u; CHECK(cames[readNumber(copy + 26, 2)].count && (at || readNumber(copy + 30, 2) & 0x80)); }
        }
        give(ring == 0 ? 0 : 1, ring, readNumber(item + 12, 2), NULL, 0);
        if (ring == 1) obey(copy, length);
        if (ring == 5) takeFar(copy, length);
    }
}

static uint32_t readDevice(PhysicalAddress address) {
    if (address == STAGE) return stage;
    if (address == BLUETOOTH_MEMORY + 0x20045C) return state;
    CHECK(!"read elsewhere");
    return 0;
}
static void writeDevice(PhysicalAddress address, uint32_t value) {
    CHECK(age);
    if (address == PROGRAM_LOW) programAt = value;
    else if (address == PROGRAM_SIZE) programSize = value;
    else if (address == PROGRAM_BELL) { CHECK(programSize == sizeof program && !memcmp(seenAt(programAt, programSize), program, programSize)); stage = 2; calibrationCount = regionCount = isReset = 0; }
    else if (address == CONTEXT_LOW) contextAt = value;
    else if (address == STATE_WANTED) {
        CHECK(value == state + 1);
        state = value;
        if (value == 2) { const uint8_t *context = seenAt(contextAt, 104); CHECK(readNumber(context, 4) == (1 | 0x68 << 16) && readNumber(context + 48, 4) == (6 | 9 << 16)); cames[0].at = readNumber(context + 52, 4); cames[0].count = readNumber(context + 70, 2); tos[0].at = readNumber(context + 60, 4); tos[0].count = readNumber(context + 68, 2); tos[0].follow = context[81] * 4u; }
    }
    else if (address == BELL) takeBell(value);
}
static void *kernelAddress(PhysicalAddress address) { CHECK(address >= FUSES && address < FUSES + FUSES_BYTES); return fuseBytes + (address - FUSES); }

// MARK: - What is done with it

static uint64_t stepStart;
static void next(void) { step++; stepStart = now; }
static struct X51Bluetooth told;
static const struct X51BluetoothDevice *toldOf(const char *name) { controlBluetooth(X51BluetoothGet, (uintptr_t)&told); for (uint32_t index = 0; index < told.deviceCount; index++) if (!strcmp(told.devices[index].name, name)) return &told.devices[index]; return NULL; }
static void want(int who) { memcpy(wantedAddress, addresses[who], 6); wantsPairing = 1; }
static struct X51BluetoothKeys kept;

static void act(void) {
    const struct X51BluetoothDevice *keyboard, *mouse;
    CHECK(now - stepStart < 90000000);
    switch (step) {
    case 0: CHECK(calibrationCount == 5 && regionCount >= 1 && !listening && !memcmp(chipAddress, "\x0C\x0B\x0A\x77\x98\x14", 6)); wantsScan = 1; next(); break;
    case 1:
        if (looksAround()) break;
        keyboard = toldOf("Magic Keyboard"); mouse = toldOf("Magic Mouse");
        CHECK(told.deviceCount == 2 && keyboard && mouse && !keyboard->isPaired && keyboard->kind == X51BluetoothKeyboard && mouse->kind == X51BluetoothMouse && !memcmp(keyboard->address, "\6\5\4\3\2\1", 6));
        want(0); next(); break;
    case 2:                                     // a wrong code first
        toldOf(""); if (!told.codeDigits) break;
        CHECK(told.code == shownCode && told.codeDigits == 6 && told.isPairing);
        endAuthentication(0, 0); next(); break;
    case 3: toldOf(""); if (told.isPairing || far[0].isLinked) break; CHECK(told.error == X51ErrorAccessDenied && !told.codeDigits && !toldOf("Magic Keyboard")->isPaired); want(0); next(); break;
    case 4:
        toldOf(""); if (!told.codeDigits) break;
        FAR(0, 0x41, 0xA1, 1, 0, 0, 4, 0, 0, 0, 0, 0, 0);       // letters from one that has not proved itself
        endAuthentication(0, 1); next(); break;
    case 5:
        if (!toldOf("Magic Keyboard")->isConnected) break;
        CHECK(!told.isPairing && !told.error && toldOf("Magic Keyboard")->isPaired && !keyDowns && far[0].settled[0] == 3 && far[0].settled[1] == 3);
        FAR(0, far[0].remote[1], 0xA1, 1, 2, 0, 4, 0, 0, 0, 0, 0, 0);
        FAR(0, 1, 10, 77, 2, 0, 2, 0);
        next(); break;
    case 6:
        if (!keyDowns || !far[0].features) break;
        CHECK(keyDowns == 1 && lastKey == 4 && lastModifiers == X51_MODIFIER_SHIFT);
        FAR(0, far[0].remote[1], 0xA1, 1, 0, 0, 0x39, 0, 0, 0, 0, 0, 0);        // caps lock, and its light
        FAR(0, far[0].remote[1], 0xA1, 0x90, 1, 50);
        next(); break;
    case 7: if (far[0].lights != 0x102) break; CHECK(keyUps == 1); want(1); next(); break;
    case 8:
        if (!far[1].fingers) break;
        CHECK(toldOf("Magic Mouse")->isConnected && toldOf("Magic Mouse")->isPaired);
        controlBluetooth(X51BluetoothGetKeys, (uintptr_t)&kept);
        CHECK(kept.count == 2 && (!memcmp(kept.keys[0].key, far[0].key, 16) || !memcmp(kept.keys[1].key, far[0].key, 16)));
        FAR(1, far[1].remote[1], 0xA1, 0x29, 10, 0xF6, 0x31, 0, 0);     // 10 to the right, 10 up, the button
        FAR(1, far[1].remote[1], 0xA1, 0x12, 0, 0xFE, 0xFF, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        next(); break;
    case 9: {                                   // a finger goes up the mouse, 20 each time
        static int index;
        if (index < 30) {
            uint32_t places = 100 | ((uint32_t)(-200 + index * 20) & 0xFFF) << 12;
            FAR(1, far[1].remote[1], 0xA1, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, (uint8_t)places, (uint8_t)(places >> 8), (uint8_t)(places >> 16), 0, 0, 0x40, 1, index ? 0x40 : 0x30);
            index++;
            break;
        }
        if (index++ == 30) break;               // until the last has been taken
        CHECK(placeX == 960 + 10 - 2 && placeY == 540 - 10 + 3 && buttonDowns == 1 && buttonUps == 1 && (int32_t)scrolledPoints > 70 && (int32_t)scrolledPoints < 90);
        FAR(0, far[0].remote[1], 0xA1, 1, 0, 0, 5, 0, 0, 0, 0, 0, 0);
        next(); break;
    }
    case 10: if (keyDowns != 2) break; unlink_(0, 8); next(); break;     // it goes away with a key down
    case 11: if (toldOf("Magic Keyboard")->isConnected) break; CHECK(keyUps == 3 && listening == 2); ownLinks = 0; eventFor(4, 2, "\x0C\x02\x5A\x01", 4); eventFor(4, 0, "\x40\x25\x00\x01", 4); next(); break;
    case 12:                                    // it calls, and opens its channels itself; the telephone does not get in
        if (!far[0].isEncrypted) break;
        CHECK(isRejected == 1 && callAnswered && !ownLinks);
        FAR(0, 1, 2, 5, 4, 0, 1, 0, 0x72, 0);
        FAR(0, 1, 2, 6, 4, 0, 0x11, 0, 0x70, 0);
        FAR(0, 1, 2, 7, 4, 0, 0x13, 0, 0x71, 0);
        next(); break;
    case 13: if (!toldOf("Magic Keyboard")->isConnected) break; FAR(0, far[0].remote[1], 0xA1, 1, 0, 0, 6, 0, 0, 0, 0, 0, 0); next(); break;
    case 14: if (keyDowns != 3) break; FAR(0, far[0].remote[1], 0xA1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0); next(); break;
    case 15: if (keyUps != 4) break; age++; memset(far[0].remote, 0, 4); far[0].isLinked = far[1].isLinked = 0; ownLinks = 0; next(); break;     // Wi-Fi begins anew
    case 16: if (!toldOf("Magic Keyboard")->isConnected || !toldOf("Magic Mouse")->isConnected || ownLinks != 2) break; CHECK(strstr(said, "started again")); far[0].key[3] ^= 1; unlink_(0, 8); next(); break;
    case 17: if (toldOf("Magic Keyboard")->isConnected) break; callAnswered = 0; eventFor(4, 0, "\x40\x25\x00\x01", 4); next(); break;
    case 18: if (!callAnswered || far[0].isLinked) break; CHECK(!far[0].isEncrypted && strstr(said, "does not prove")); memcpy(wantedAddress, addresses[1], 6); wantsForgetting = 1; next(); break;
    case 19: if (far[1].isLinked || wantsForgetting) break; controlBluetooth(X51BluetoothGetKeys, (uintptr_t)&kept); CHECK(kept.count == 1); stage = 0; stepStart = now; next(); break;
    case 20: if (now - stepStart < 8000000) break; CHECK(stage == 2); longjmp(ended, 1);
    }
}
int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime) {
    now = wakeTime > now ? wakeTime : now + 1000;
    if (bluetooth.state == X51RadioIdle && channel == &bluetoothChannel) act();
    return 1;
}
void sleepMilliseconds(uint32_t milliseconds) { now += milliseconds * 1000ull; }
static void pumpCable(uint32_t milliseconds) {
    uint32_t end = uptimeMilliseconds() + milliseconds;
    while (!isDue(end)) {
        takeFromBluetooth();
        tendWishes();
        tendCalls();
        for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere) tendDevice(&devices[index]);
        sendAll();
        now += 4000;
    }
}

static void testCable(void) {
    isStarted = allowsCablePairing = 1;
    Mouse wired = { .hasReportNumbers = 1 };
    UsbReader reader = { .device = &cableUsb, .state = &wired };
    askForFingers(&reader, &wired);
    CHECK(wired.pairsByCable && wired.hasFingers);
    for (int mode = 0; mode < 2; mode++) {
        cableIgnoresKey = mode;
        Device *device = findAddress(addresses[1]);
        if (device && device->isConnected) { unlink_(1, 0x13); pumpCable(20); }
        if (device) { device->hasKey = device->wantsCall = device->needsName = 0; }
        wired.cableStatus = 0;
        wired.cableTime = uptimeMilliseconds();
        int writes = cableWrites, reads = cableReads;
        isScanning = 1;
        CHECK(pairBluetoothCable(&cableUsb) == 0 && cableReads == reads);
        isScanning = 0;
        cableBadAddress = 1;
        CHECK(pairBluetoothCable(&cableUsb) == -X51ErrorInvalid && cableWrites == writes);
        cableBadAddress = 0;
        cableError = 1;
        tendMouse(&reader);
        CHECK(wired.cableStatus == -X51ErrorDevice && wired.hasFingers);
        reads = cableReads;
        tendMouse(&reader);
        CHECK(cableReads == reads);
        cableError = 0;
        cableBadReadback = 1;
        CHECK(pairBluetoothCable(&cableUsb) == -X51ErrorDevice);
        device = findAddress(addresses[1]);
        CHECK(device && !device->cable && !device->cablePending);
        cableBadReadback = 0;
        now += 5000000;
        tendMouse(&reader);
        CHECK(wired.cableStatus == 1 && device->cableReady && device->cable == &cableUsb);
        CHECK(!memcmp(cableHost + 9, device->key, 16));
        memcpy(far[1].key, cableHost + 9, 16);
        far[1].hasKey = 1;
        far[1].isPairing = 0;
        far[1].key[0] ^= mode;       // firmware may keep its old key until radio pairing
        forgetNewDevices();
        CHECK(findAddress(addresses[1]) == device);
        CHECK(controlBluetooth(X51BluetoothGetKeys, (uintptr_t)&kept) == -X51ErrorBusy);
        unsigned calls = ownLinks;
        pumpCable(100);
        CHECK(ownLinks == calls);
        leaveMouse(&reader);
        CHECK(!device->cable && device->cablePending);
        tendWishes();
        tendCalls();
        CHECK(pairing == device && !calling && device->cablePairing);
        endCall(device, REASON_NO_ANSWER);
        tendCalls();
        CHECK(!calling && pairing == device);    // the retry delay is not bypassed
        pumpCable(1400);
        CHECK(ownLinks == calls);
        eventFor(4, 2, "\x0C\x02\x5A\x01", 4);
        int rejected = isRejected;
        pumpCable(6000);
        CHECK(isRejected == rejected + 1 && device->isReady && device->isEncrypted && !pairing);
        CHECK(!memcmp(device->key, far[1].key, 16));
        controlBluetooth(X51BluetoothGetKeys, (uintptr_t)&kept);
        CHECK(kept.count == 2);
        uint32_t downs = buttonDowns, ups = buttonUps;
        FAR(1, far[1].remote[1], 0xA1, 0x31, 1, 0, 0);
        pumpCable(20);
        FAR(1, far[1].remote[1], 0xA1, 0x31, 0, 0, 0);
        pumpCable(20);
        CHECK(buttonDowns == downs + 1 && buttonUps == ups + 1 && device->mouseTellsFingers);
        int beforeX = pointerX;
        uint32_t beforeScroll = scrolledPoints;
        for (int gesture = 0; gesture < 2; gesture++) {
            for (int sample = 0; sample < 20; sample++) {
                uint8_t report[23] = { 0xA1, 0x31, 0, 0, 0 };
                for (int finger = 0; finger <= gesture; finger++) {
                    uint32_t places = (uint32_t)(100 + (gesture ? finger * 100 : sample * 16)) | ((uint32_t)(gesture ? sample * 16 : 100) & 0x1FFF) << 13 | 2u << 30;
                    writeNumber(report + 5 + finger * 9, 4, places);
                    report[13 + finger * 9] = (uint8_t)finger;
                }
                farSends(1, far[1].remote[1], report, 5 + (gesture + 1) * 9);
                pumpCable(8);
            }
            FAR(1, far[1].remote[1], 0xA1, 0x31, 0, 0, 0);
            pumpCable(120);
        }
        CHECK(pointerX > beforeX && scrolledPoints != beforeScroll);
        unlink_(1, 0x13);
        pumpCable(20);
        cableIgnoresKey = 0;
        device->hasKey = 0;
        memset(device->key, 0, sizeof device->key);
        CHECK(controlBluetooth(X51BluetoothSetKeys, (uintptr_t)&kept) == 0);
        pumpCable(6000);
        CHECK(device->isReady && device->isEncrypted && !pairing);
    }
    puts("Bluetooth cable: host replacement, USB errors, delays, both key modes, encrypted input, and saved-key reconnect: right");
}



int main(void) {
    arc4random_buf(program, sizeof program);
    arc4random_buf(measured, sizeof measured);
    memcpy(fuseBytes, "\x80\x02\1\1\x15\x16\x08\0\0\0s=B1\0M=RASP V=u m=6.11", 30);
    fuseBytes[5] = 4 + 5 + 17;
    stepStart = now;
    CHECK(begin() == 0);
    int how = setjmp(ended);
    if (!how) runBluetooth();
    CHECK(how == 1);
    testCable();
    puts("Bluetooth: right");
    return 0;
}
