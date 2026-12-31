// AppleSilicon/Ethernet.c with a made-up BCM57762, on the Mac: its reset, its rings, the cable, and what can go wrong. It shows
// that the driver keeps to what is known of the chip, not that this is so.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi Tests/apple-ethernet.c -o /tmp/apple-ethernet && /tmp/apple-ethernet
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
#define ETHERNET_ADDRESS 0x6C0100000
#define ETHERNET_SEES_MEMORY_AT 0x10000000
typedef uint64_t PhysicalAddress;
enum { LinkCable = 1 };
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static uint32_t readEthernetHead(uint32_t offset);
static void writeEthernetHead(uint32_t offset, uint32_t value);
static uint64_t now;            // in microseconds
static void runChip(void);
static uint64_t readTimeBase(void) { now++; runChip(); return now; }
static uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return milliseconds * 1000ull; }
static void sleepMilliseconds(uint32_t milliseconds);
static PhysicalAddress physicalAddress(const void *memory) { return (uintptr_t)memory; }
static int reachEthernet(uint64_t memory, uint32_t byteCount);
static void tellEthernetTranslation(void) {}
static int hasTree = 1;
static int openDeviceTree(void) { return hasTree; }
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    assert(!strcmp(path, "arm-io/apcie/pci-bridge2/lan-1gb") && !strcmp(name, "local-mac-address"));
    *length = 6;
    return "\x14\x98\x77\x56\x54\x0A";
}
static char said[8192];
#define kernelPrint(...) (void)snprintf(said + strlen(said), sizeof said - strlen(said), __VA_ARGS__)
static int linkIsUp = -1, linkChanges, arrivals;
static void linkHasChanged(uint32_t link, int isUp) { assert(link == LinkCable); linkIsUp = isUp; linkChanges++; }
static void framesHaveArrived(void) { arrivals++; }
static jmp_buf leave;
static void (*body)(void);
static void startKernelProcess(const char *name, void (*start)(void)) { (void)name; body = start; }
static void __attribute__((noreturn)) endKernelProcess(void) { longjmp(leave, 1); }
int hasEthernet(void);
void readCableAddress(uint8_t address[6]);
void sendEthernetFrame(const uint8_t *frame, uint32_t length);
uint32_t receiveEthernetFrame(uint8_t *frame);
void listenForEthernetFrames(void);
void startEthernet(void);
#include "../X51/Kernel/AppleSilicon/Ethernet.c"

// MARK: - The chip

static int isGone, hasNoCableChip, hasOwnProgram, isStuck, isOther;
static uint32_t registers[0x10000 / 4], head[64], inside[0x8000 / 4];
static uint64_t resetUntil;
static uint32_t resets, chipTaken, chipPlaced, chipSends, chipSendPlace, chipIdentifier;
static int cableResult, wasUnplugged;           // as its register 0x19 has it: 7, a gigabit both ways
static uint16_t cableRegisters[32];
static uint8_t gone[4096][1600]; static uint32_t goneLength[4096], goneCount;
#define AT(offset) registers[(offset) / 4]

static void beginAnew(void) {
    memset(registers, 0, sizeof registers);
    memset(cableRegisters, 0, sizeof cableRegisters);
    chipTaken = chipPlaced = chipSendPlace = chipSends = 0;
    head[HEAD_CONTROL / 4] = isOther ? 0x57200000 : 0xF0000000;
    head[HEAD_STATE / 4] = head[HEAD_WINDOW / 4] = 0;
    head[(0xAC + 8) / 4] = 0x2810;              // it may reorder, and leave the caches out, as every device at first
    for (uint32_t index = 0; index < sizeof inside / 4; index++) inside[index] = 0xDEAD0000 + index;
}

// What the chip reads or writes: only what was opened for it.
static uint8_t *seen(uint32_t high, uint32_t low, uint32_t length) {
    assert(high == 0 && low >= ETHERNET_SEES_MEMORY_AT && low - ETHERNET_SEES_MEMORY_AT + length <= sizeof shared);
    assert(head[1] & 4);
    assert(!(head[(0xAC + 8) / 4] & 0x810));
    return (uint8_t *)&shared + (low - ETHERNET_SEES_MEMORY_AT);
}
static uint32_t *ring(uint32_t place) { return &AT(0x8000 + place); }

static int isAwake(void) {      // all the parts that a frame goes through
    static const uint16_t parts[] = { 0x4000, 0x4400, 0x4800, 0x4C00, 0x3C00, 0x3000, 0x2000, 0x2800, 0x2C00, 0x2400, 0x1C00, 0x1000, 0x0C00, 0x1800, 0x1400 };
    for (uint32_t index = 0; index < sizeof parts / 2; index++) if (!(AT(parts[index]) & 2)) return 0;
    return (AT(0x400) & 0xE00000) == 0xE00000 && (AT(0x6800) & 0x20034) == 0x20034;
}
static void report(void) {
    uint8_t *place = seen(AT(0x3C38), AT(0x3C3C), 32);
    assert(place == (uint8_t *)&shared.report && AT(0x3C00) & 0x100);
    uint16_t both[2] = { (uint16_t)chipPlaced, (uint16_t)chipSendPlace };
    memcpy(place + 16, both, 4);
}

static void runChip(void) {
    if (isGone || now < resetUntil || !isAwake() || !(AT(0x45C) & 2) || isStuck) return;
    if (chipSendPlace == AT(0x304)) return;
    if (!cableResult) return;
    assert((AT(0x400) & 12) == (cableResult >= 6 ? 8u : 4u));        // the way to the cable has its speed
    uint32_t *known = ring(0x100);
    assert(known[2] == 512u << 16);
    SendPlace place;
    memcpy(&place, seen(known[0], known[1] + chipSendPlace * 16, 16), 16);
    assert(place.marks == 4 && place.length >= 14 && place.length <= 1518 && goneCount < 4096);
    memcpy(gone[goneCount], seen(place.high, place.low, place.length), place.length);
    goneLength[goneCount++] = place.length;
    chipSendPlace = (chipSendPlace + 1) % 512;
    chipSends++;
    report();
}

// A frame comes over the cable. 0: it is lost.
static int bring(const uint8_t *frame, uint32_t length, uint32_t errors) {
    if (!cableResult || !isAwake() || !(AT(0x468) & 2)) return 0;
    static const uint8_t everyone[6] = { 255, 255, 255, 255, 255, 255 };
    uint8_t own[6] = { (uint8_t)(AT(0x410) >> 8), (uint8_t)AT(0x410), (uint8_t)(AT(0x414) >> 24), (uint8_t)(AT(0x414) >> 16), (uint8_t)(AT(0x414) >> 8), (uint8_t)AT(0x414) };
    if (memcmp(frame, own, 6) && memcmp(frame, everyone, 6)) return 0;
    if (chipTaken == AT(0x26C)) return 0;                             // no buffer
    if ((chipPlaced + 1) % 512 == AT(0x284)) return 0;                // no place to say so
    assert(AT(0x2458) >> 16 == 512 && length + 4 <= (AT(0x2458) & 0xFFFC) >> 2 && AT(0x43C) >= length + 4);
    ReceivePlace place;
    memcpy(&place, seen(AT(0x2450), AT(0x2454) + chipTaken * 32, 32), 32);
    assert(place.marks == 4 && place.length >= length + 4);
    uint8_t *to = seen(place.high, place.low, length + 4);
    memcpy(to, frame, length);
    memset(to + length, 0xCC, 4);
    place.length = (uint16_t)(length + 4);
    place.marks = (uint16_t)(4 | errors);
    uint32_t *known = ring(0x200);
    assert(known[2] == 512u << 16);
    memcpy(seen(known[0], known[1] + chipPlaced * 32, 32), &place, 32);
    chipTaken = (chipTaken + 1) % 512;
    chipPlaced = (chipPlaced + 1) % 512;
    report();
    return 1;
}

static uint32_t readDevice(PhysicalAddress address) {
    uint32_t offset = (uint32_t)(address - ETHERNET_ADDRESS);
    assert(address >= ETHERNET_ADDRESS && offset < 0x10000 && !(offset & 3));
    assert(now >= resetUntil);                  // it would not answer, and a real Mac stops at that
    assert(head[1] & 2);
    return isGone ? ~0u : AT(offset);
}
static void writeDevice(PhysicalAddress address, uint32_t value) {
    uint32_t offset = (uint32_t)(address - ETHERNET_ADDRESS);
    assert(address >= ETHERNET_ADDRESS && offset < 0x10000 && !(offset & 3) && now >= resetUntil && head[1] & 2);
    assert(head[HEAD_CONTROL / 4] & 8);         // else the words are the wrong way round
    if (offset == 0x6804 && value & 1) {
        assert(value == 0x20000083 && AT(0x6804) == 0x20000000);
        int letters = inside[START_PLACE / 4] == START_LETTERS;
        beginAnew();
        inside[START_PLACE / 4] = hasOwnProgram && letters ? ~START_LETTERS : START_LETTERS;
        resetUntil = now + 90000;
        resets++;
        return;
    }
    if (offset == 0x26C || offset == 0x284 || offset == 0x304) assert(value < 512);
    if (offset == 0x26C) assert((value + 512 - chipTaken) % 512 <= RECEIVE_BUFFERS);
    if (offset == 0x7020) { if (hasOwnProgram && value & 2) AT(offset) = 0x200; return; }
    if (offset == 0x44C) {
        uint32_t place = value >> 16 & 31, from = value >> 21 & 31;
        assert(value & CHIP_IS_BUSY);
        AT(offset) = CHIP_FAILED;
        if (from != 1 || hasNoCableChip) return;
        if (value >> 26 & 1) {
            if (place == 0 && value & 0x8000) { memset(cableRegisters, 0, sizeof cableRegisters); return; }
            cableRegisters[place] = (uint16_t)value;
            return;
        }
        uint32_t answer = cableRegisters[place];
        int agrees = cableRegisters[0] == 0x1200 && cableRegisters[4] == 0x01E1 && cableRegisters[9] == 0x0200;
        if (place == 1) { answer = 0x7949 | (cableResult && agrees && !wasUnplugged ? 0x24 : 0); wasUnplugged = 0; }
        if (place == 2) answer = 0x5C0D;
        if (place == 3) answer = 0x8A10;
        if (place == 0x19) answer = agrees ? 0x8000u | (uint32_t)cableResult << 8 | (cableResult ? 4 : 0) : 0;
        AT(offset) = answer & 0xFFFF;
        return;
    }
    AT(offset) = value;
    if (offset == 0x3C00 && value & 8 && isAwake()) report();
}
static uint32_t readEthernetHead(uint32_t offset) {
    assert(offset < 256 && !(offset & 3) && now >= resetUntil);
    if (isGone) return ~0u;
    if (offset == HEAD_WINDOW_DATA) return inside[head[HEAD_WINDOW / 4] / 4];
    return head[offset / 4];
}
static void writeEthernetHead(uint32_t offset, uint32_t value) {
    assert(offset < 256 && !(offset & 3) && now >= resetUntil);
    if (offset == HEAD_WINDOW_DATA) { assert(head[HEAD_CONTROL / 4] & 0x80); inside[head[HEAD_WINDOW / 4] / 4] = value; return; }
    if (offset == HEAD_CONTROL) value = (value & 0xFFFF) | (head[offset / 4] & 0xFFFF0000);
    head[offset / 4] = value;
}
static int reachEthernet(uint64_t memory, uint32_t byteCount) {
    assert(memory == (uintptr_t)&shared && !(memory & 0x3FFF) && !(byteCount & 0x3FFF));
    beginAnew();
    head[0] = chipIdentifier;
    head[1] = 0x406;
    head[HEAD_LIST / 4] = 0x48;                 // power, letters as interrupts, and then PCI Express
    head[0x48 / 4] = 0x5001;
    head[0x50 / 4] = 0x5803;
    head[0x58 / 4] = 0xAC05;
    head[0xAC / 4] = 0x20010;
    head[(0xAC + 4) / 4] = 1;
    head[HEAD_KIND / 4] = 0x57766001;
    return 1;
}

// MARK: - The process, a step at a time: what the rest of the computer does while it sleeps

static void (*meanwhile)(void);
static uint64_t stopAt;
static void sleepMilliseconds(uint32_t milliseconds) {
    for (uint32_t count = 0; count < milliseconds * 20; count++) { now += 50; runChip(); }
    if (meanwhile) meanwhile();
    if (now >= stopAt) longjmp(leave, 2);
}
static int run(uint32_t milliseconds, void (*what)(void)) {     // from the start; 1: it gave up, 2: the time is over
    static int hasBegun;
    now += 1000000;
    stopAt = now + milliseconds * 1000ull;
    resetUntil = 0;
    meanwhile = what;
    said[0] = 0;
    linkChanges = arrivals = 0;
    linkIsUp = -1;
    isRunning = isListening = 0;
    cable = 0;
    goneCount = resets = 0;
    if (!hasBegun) { startEthernet(); hasBegun = 1; }
    assert(body);
    int how = setjmp(leave);
    if (!how) body();
    meanwhile = NULL;
    return how;
}
static void expect(const char *what) { if (!strstr(said, what)) { fprintf(stderr, "not said: %s\nsaid:\n%s", what, said); abort(); } }

static uint8_t frame[2048], other[2048];
static void makeFrame(uint32_t number, uint32_t length) {
    static const uint8_t own[6] = { 0x14, 0x98, 0x77, 0x56, 0x54, 0x0A };
    memcpy(frame, own, 6);
    for (uint32_t index = 6; index < length; index++) frame[index] = (uint8_t)(number * 31 + index * 7);
}

static uint32_t brought, taken, given, step;
static void bothWays(void) {
    if (!cable) return;
    if (step == 0) { listenForEthernetFrames(); assert(isListening && !arrivals); makeFrame(0, 60); assert(bring(frame, 60, 0)); brought++; step++; return; }
    if (step++ == 1) assert(arrivals == 1 && !isListening);
    for (uint32_t count = 0; count < 200 && brought < 5000; count++, brought++) { makeFrame(brought, 60 + brought % 1455); assert(bring(frame, 60 + brought % 1455, 0)); }
    for (uint32_t length; (length = receiveEthernetFrame(other)); taken++) {
        makeFrame(taken, 60 + taken % 1455);
        assert(length == 60 + taken % 1455 && !memcmp(frame, other, length));
    }
    assert(taken == brought);
    for (uint32_t count = 0; count < 150 && given < 3000; count++, given++) { makeFrame(given, 60 + given % 1455); sendEthernetFrame(frame, 60 + given % 1455); }
}

static void tooMany(void) {
    if (!cable || brought) return;
    makeFrame(1, 100);
    while (bring(frame, 100, 0)) brought++;
    assert(brought == RECEIVE_BUFFERS);         // then they are lost, and nothing else happens
    while (receiveEthernetFrame(other)) taken++;
    assert(taken == brought && bring(frame, 100, 0) && receiveEthernetFrame(other) == 100);
    assert(bring(frame, 100, 0x400) && bring(frame, 64, 0) && receiveEthernetFrame(other) == 64);   // a damaged one is left out
    frame[0] = 0x99;
    assert(!bring(frame, 100, 0));
    sendEthernetFrame(frame, 1519);             // too long
    assert(nextSent == 0);
}

static void plugsAndUnplugs(void) {
    static uint64_t since;
    if (!since) since = now;
    uint64_t time = (now - since) / 1000;
    cableResult = time < 1000 ? 0 : time < 2000 ? 5 : time < 3000 ? 0 : time < 4000 ? 3 : 7;
    if (time > 2300 && time < 2900) { assert(linkIsUp == 0); sendEthernetFrame(frame, 60); assert(nextSent == chipSendPlace); }
    if (time > 3300 && time < 3900) assert((AT(0x400) & 0xE) == 6);
    if (time > 4300) assert((AT(0x400) & 0xE) == 8 && linkIsUp == 1);
}

static void sticks(void) {
    if (!cable) return;
    if (!step) { isStuck = 1; step = 1; makeFrame(7, 80); for (int count = 0; count < 70; count++) sendEthernetFrame(frame, 80); assert(nextSent == SEND_BUFFERS); }
    if (resets == 2 && step == 1) { isStuck = 0; step = 2; makeFrame(8, 90); sendEthernetFrame(frame, 90); assert(bring(frame, 90, 0) && receiveEthernetFrame(other) == 90 && !memcmp(frame, other, 90)); }
}
static void clearCounts(void) { brought = taken = given = step = 0; }

int main(void) {
    uint8_t own[6];
    hasTree = 0;
    assert(!hasEthernet());
    startEthernet();
    assert(!body);
    hasTree = 1;
    assert(hasEthernet());
    readCableAddress(own);
    assert(!memcmp(own, "\x14\x98\x77\x56\x54\x0A", 6));

    chipIdentifier = 0x168214E4;
    cableResult = 7;
    assert(run(8000, bothWays) == 2);
    expect("controller 57766001"); expect("cable's chip 5c0d8a10"); expect("1000 megabits a second\n");
    assert(linkIsUp == 1 && linkChanges == 2 && resets == 1 && taken == 5000 && given == 3000 && goneCount == 3000 && arrivals == 1);
    for (uint32_t number = 0; number < goneCount; number++) { makeFrame(number, 60 + number % 1455); assert(goneLength[number] == 60 + number % 1455 && !memcmp(gone[number], frame, goneLength[number])); }

    clearCounts(); hasOwnProgram = 1;           // as in a PC, with a store of its own
    assert(run(8000, bothWays) == 2 && taken == 5000 && goneCount == 3000);
    clearCounts();
    assert(run(3000, tooMany) == 2 && brought == RECEIVE_BUFFERS);
    hasOwnProgram = 0;

    clearCounts();
    assert(run(8000, plugsAndUnplugs) == 2 && linkChanges == 4);
    expect("100 megabits a second\n"); expect("unplugged"); expect("100 megabits a second, one way at a time\n"); expect("1000 megabits a second\n");

    cableResult = 7;
    clearCounts();
    assert(run(12000, sticks) == 2 && resets == 2 && step == 2 && goneCount == 1 && goneLength[0] == 90 && linkIsUp == 1);
    expect("nothing is sent any more");

    hasNoCableChip = 1; assert(run(8000, NULL) == 1); expect("nothing answers at the cable"); assert(linkIsUp == 0 && !receiveEthernetFrame(other)); hasNoCableChip = 0;
    isOther = 1; assert(run(8000, NULL) == 1); expect("no driver for it"); assert(resets == 0); isOther = 0;
    cableResult = 0; assert(run(3000, NULL) == 2 && linkIsUp == 0 && linkChanges == 1);
    puts("The network's chip: all right.");
    return 0;
}
