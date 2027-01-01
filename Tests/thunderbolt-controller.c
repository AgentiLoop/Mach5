// Thunderbolt.c with a made-up controller, on the Mac: its firmware's letters, its rings, its router and one behind it.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi Tests/thunderbolt-controller.c -o /tmp/thunderbolt-controller && /tmp/thunderbolt-controller
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
typedef uint64_t PhysicalAddress;
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static uint64_t readDeviceWide(PhysicalAddress address);
static void writeDeviceWide(PhysicalAddress address, uint64_t value);
static uint64_t now;            // in microseconds
static uint64_t readTimeBase(void) { return now += 5; }
static uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return milliseconds * 1000ull; }
static void sleepMilliseconds(uint32_t milliseconds) { now += milliseconds * 1000ull; }
static PhysicalAddress physicalAddress(const void *memory) { return (uintptr_t)memory; }
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length);
static char said[8192];
#define kernelPrint(...) (void)snprintf(said + strlen(said), sizeof said - strlen(said), __VA_ARGS__)
const char *startThunderbolt(uint32_t cable);
const char *tendThunderbolt(void);
void stopThunderbolt(void);
const char *thunderboltName(void);
static uint32_t monitorsStarted, plugsTold, halfTold, halfPort, monitorsLost;
static int isMonitorSlow;
enum { X51SecondIsNone, X51SecondComes, X51SecondShows };
static int monitorState;
static int secondMonitorState(void) { return monitorState; }
static void startSecondMonitor(void) { monitorsStarted++; }
static int secondMonitorListens(uint32_t way, uint32_t farPort) { if (way) halfPort = farPort; else assert(farPort == 5); return !isMonitorSlow; }
static void loseSecondMonitor(void);
static void tellSecondMonitor(uint32_t way) { if (way) halfTold++; else plugsTold++; }
static uint32_t tunnelsOpened, chipsReached, tunnelsClosed;
static const char *chipTrouble;
static int areChipsLost;
static const char *openTunnel(void) { tunnelsOpened++; return NULL; }
static const char *reachFarChips(void);
static uint64_t farUsbController(uint32_t index) { assert(!index); return areChipsLost ? 0 : 0x480000000; }
static void closeTunnel(void);
#include "../X51/Kernel/AppleSilicon/Thunderbolt.c"

static struct { PhysicalAddress address; uint32_t value; } registers[128];
static uint32_t registerCount;
static uint32_t *at(PhysicalAddress address) {
    assert(!(address & 3));
    for (uint32_t index = 0; index < registerCount; index++) if (registers[index].address == address) return &registers[index].value;
    assert(registerCount < 128);
    registers[registerCount].address = address;
    return &registers[registerCount++].value;
}

// What can be wrong
static int isDead, isMute, hasNoLink, isComputer, isUsb4, isDamaged, wantsMemory;
static const char *missing;

// MARK: - The firmware
static uint64_t letters[32], letterPosts[32];
static uint32_t letterCount, lettersRead, linesRead;
static int runs, hasPosts;
static void say(uint64_t post, uint64_t letter) { assert(letterCount < 32); letterPosts[letterCount] = post; letters[letterCount++] = letter; }
static void hearLetter(uint64_t post, uint64_t letter) {
    uint32_t kind = letter >> 52 & 0xFF;
    if (post == 2 && kind == LogLine) { linesRead++; return; }
    assert(post == 0);
    if (kind == ManagerHelloToo) { assert((uint32_t)letter == (12u << 16 | 12)); say(0, LETTER(ManagerPosts) | 0x1F); say(0, LETTER(ManagerPosts) | 1ull << 51 | 1ull << 32 | 1); }
    else if (kind == ManagerPosts) { if (letter >> 51 & 1) hasPosts = 1; }
    else if (kind == ManagerStart) {
        assert(hasPosts);
        uint32_t which = letter >> 32 & 0xFF;
        assert(which >= 1 && which <= 4);
        if (which == 2) { say(2, LETTER(WantsMemory) | 1ull << 44 | 0x10008000); say(2, LETTER(LogStarts) | 64ull << 24 | 8); }
        if (which == 1) say(1, LETTER(WantsMemory) | 1ull << 44 | (wantsMemory ? 0 : 0x10004000));
        if (which == 4) say(0, LETTER(ManagerPowerIs) | 0x20);
    }
    else if (kind == ManagerOwnPower) { say(0, letter); if (letter & 0xFF) { *at(ROOT_STATE) = 1u << 24; say(2, LETTER(LogLine) | 3); } }
    else if (kind == ManagerPower) say(0, LETTER(ManagerPowerIs) | (letter & 0xFFFF));
    else assert(0);
}

// MARK: - The routers. The first: ports 1 and 2 are the socket's, 3 the rings', and Apple's part is at 0x40. The other is an older one
static uint32_t own[256], ownPorts[7][64], other[256], otherPorts[8][64], ownHops[7][32], otherHops[8][32];
static uint32_t clockChanges;
static int hasNoScreen, isPictureTaken, isAsleep, hasTwoHalves, isNarrow, hasChips;
static uint8_t names[128];
static uint32_t nameBytes, bitsIn, bitsHeard, bitsOut;
static uint32_t cableHeard, inPlace, thanksHeard;
static int wantsToSay;
static void makeNames(const char *maker, const char *name) {
    memset(names, 0, sizeof names);
    uint32_t place = isUsb4 ? 16 : 22;
    names[13] = isUsb4 ? 3 : 1;
    names[place] = 8; names[place + 1] = 0x81; place += 8;          // a port
    const char *both[] = { maker, name };
    for (uint32_t index = 0; index < 2; index++) {
        uint32_t length = (uint32_t)strlen(both[index]) + 1;
        names[place] = (uint8_t)(length + 2); names[place + 1] = (uint8_t)(index + 1);
        memcpy(names + place + 2, both[index], length);
        place += length + 2;
    }
    nameBytes = place;
    names[14] = (uint8_t)(place - 13);
    uint32_t sum = checksum(names + 13, place - 13);
    memcpy(names + 9, &sum, 4);
    if (isDamaged) names[place - 3] ^= 1;
}
static void turnWires(uint32_t before, uint32_t after) {
    if (!(after & 16) || after & 2) { bitsIn = bitsHeard = bitsOut = 0; return; }
    if (before & 1 || !(after & 1)) return;             // only when the clock rises
    if (bitsHeard < 24) { bitsIn = bitsIn << 1 | (after >> 2 & 1); bitsHeard++; return; }
    assert(bitsIn >> 16 == 3);
    uint32_t place = (bitsIn & 0xFFFF) - 0x200 + bitsOut / 8;
    int bit = place < nameBytes && names[place] >> (7 - bitsOut % 8) & 1;
    bitsOut++;
    other[0x24] = (other[0x24] & ~8u) | (bit ? 8 : 0);
}

static void *seen(uint64_t place) {
    assert(*at(TRANSLATE_CONTROL) == 0x80 && *at(TRANSLATE_STREAMS) & 2 && !(*at(TRANSLATE_COMMAND) & 4));
    const uint64_t *first = (const uint64_t *)((uint64_t)(*at(TRANSLATE_TABLES) & 0x7FFFFFFF) << 12);
    assert(first[place >> 25] & 1);
    const uint64_t *second = (const uint64_t *)(first[place >> 25] & 0xFFFFFFC000ull);
    assert(second[place >> 14 & 2047] & 1);
    return (uint8_t *)(second[place >> 14 & 2047] & 0xFFFFFFC000ull) + (place & 0x3FFF);
}
static void sendBack(uint32_t kind, const uint32_t *words, uint32_t count) {
    assert(inPlace != *at(RING_IN + 8) && *at(RING_IN + 0x14) == ~0u && *at(RING_IN_KINDS) == ~0u);
    Entry *entry = seen(*at(RING_IN) + 16ull * inPlace);
    uint32_t *packet = seen(entry->memory);
    assert(!(entry->state & ENTRY_IS_DONE));
    for (uint32_t index = 0; index < count; index++) packet[index] = __builtin_bswap32(words[index]);
    packet[count] = __builtin_bswap32(checksum(packet, count * 4));
    entry->state = 2u << 20 | kind << 16 | kind << 12 | (count + 1) * 4;
    inPlace = (inPlace + 1) % (*at(RING_IN + 12) & 0xFFFF);
}
static void hearPacket(uint32_t kind, const uint32_t *words, uint32_t count) {
    if (kind == 3) { assert(count == 3 && words[2] == (7u | 1u << 8 | 2u << 30)); thanksHeard++; return; }
    uint32_t route = words[1], place = words[2] & 0x1FFF, length = words[2] >> 13 & 0x3F, port = words[2] >> 19 & 0x3F, space = words[2] >> 25 & 3;
    assert(!words[0] && (route == 0 || route == 1) && length && length <= 16);
    uint32_t answer[20] = { 1u << 31, route, words[2] };
    if (isMute) return;
    if (route == 1 && (isComputer || !cableHeard || !(own[3] >> 31))) { answer[2] = 1; sendBack(3, answer, 3); return; }
    uint32_t *from = space == 2 ? route ? other : own : space == 1 ? route ? otherPorts[port] : ownPorts[port] : route ? otherHops[port] : ownHops[port];
    assert(space == 2 ? !port && place + length <= 256 : port >= 1 && port <= (route ? 5u : 4u) + (uint32_t)hasTwoHalves + (uint32_t)hasChips && place + length <= (space ? 64 : 32));
    if (route && port == 2) { answer[2] = 4; sendBack(3, answer, 3); return; }         // there is no such port
    if (space == 2) answer[2] |= (route ? 3u : 3u) << 19;
    if (wantsToSay) { wantsToSay = 0; sendBack(5, (uint32_t[]){ 1u << 31, 0, 1 }, 3); }
    if (kind == 1) { memcpy(answer + 3, from + place, length * 4); sendBack(1, answer, 3 + length); return; }
    assert(kind == 2 && count == 3 + length);
    uint32_t before = from[place];
    memcpy(from + place, words + 3, length * 4);
    if (from == own && place == 0x41) {
        cableHeard = words[3];
        assert(!(ownPorts[1][4] >> 31) && !(ownPorts[2][4] >> 31) && own[3] >> 31);
        ownPorts[1][0x11] = (hasNoLink ? 7u : 2u) << 26; ownPorts[2][0x11] = (isNarrow ? 7u : 2u) << 26;
        wantsToSay = 1;
    }
    if (from == own && place == 26) {
        assert(words[3] >> 31);
        if (words[3] == (1u << 31 | 0x11)) { assert(own[25] == 4 || (hasTwoHalves && own[25] == 5)); own[26] = 0x11 | (isPictureTaken ? 1u << 24 : 0); }
        else { assert(words[3] == (1u << 31 | 0x33)); own[26] = 0x33; own[25] = 2; own[9] = 1u | 9u << 16; own[10] = 2u | 6u << 16; }
    }
    if (!route && space == 1 && port == 1 && place == 0x11 && words[3] >> 15 & 1) {     // the lanes join, when all four ends want it
        assert((ownPorts[1][0x11] & ownPorts[2][0x11] & otherPorts[3][0x29] & otherPorts[4][0x29]) >> 4 & 2);
        ownPorts[1][0x11] |= 2u << 20;
    }
    if (route && space == 1 && port >= 5 && place == 0x30 && words[3] >> 30 == 3) {     // the far end runs last: now all must be right
        assert(ownPorts[port - 1][0x30] >> 30 == 3);
        ownPorts[port - 1][0x32] |= 1u << 6; ownPorts[port - 1][0x37] = 1u << 31;
    }
    if (from == other && place == 0x21) assert(words[3] == 3);
    if (from == other && place == 0xB2) { assert(words[3] == (1u << 30 | 1u << 16) && other[0x21] == 3); if (!isAsleep) otherPorts[5][0x34] = otherPorts[6][0x34] = 3u << 8 | 2u << 12; }     // its screens speak only now, as the real one's
    if (from == other && place == 0x8A) clockChanges |= words[3] >> 22 & 1 ? 1 : clockChanges << 1;        // told, and later that it is over
    if (from == other && place == 0x24) turnWires(before, words[3]);
    if (from == other && isUsb4 && place == 26) {
        uint32_t start = other[25] & 0x7FFC;
        assert(words[3] == (1u << 31 | 0x24) && other[25] >> 15 <= 16);
        memset(other + 9, 0, 64);
        if (start < sizeof names) memcpy(other + 9, names + start, sizeof names - start < 64 ? sizeof names - start : 64);
        other[26] = 0x24;
    }
    sendBack(2, answer, 3);
}

// MARK: - The registers
static uint32_t outPlace;
static int isOn(PhysicalAddress address) { return (*at(address) & 0xF0) == 0xF0; }
static void closeTunnel(void) { assert(isOn(POWER_ROUTER)); tunnelsClosed++; }
static const char *reachFarChips(void) { assert(tunnelsOpened && otherPorts[7][0x30] >> 31 && ownPorts[6][0x30] >> 31); if (!chipTrouble) chipsReached++; return chipTrouble; }
static void loseSecondMonitor(void) { assert(isOn(POWER_ROUTER)); monitorsLost++; }     // before the power goes
static void check(PhysicalAddress address) {            // reaching what is not there would stop a real Mac
    if (address >> 24 != 0x381) return;
    assert(isOn(POWER_ROUTER) && isOn(POWER_ROUTER_PCI) && isOn(POWER_ROUTER_USB) && *at(RESET) == 4);
    if (address >= FIRMWARE && address < FIRMWARE + 0x4000) return;
    assert(address >= ROOT && address < ROOT + 0xC000 ? 1 : *at(ROOT_STATE));
}
static uint32_t readDevice(PhysicalAddress address) {
    check(address);
    if (address == LETTERS_IN_STATE) return lettersRead == letterCount ? LETTERS_EMPTY : 0;
    if (address == RINGS) return 12;
    if (address >= FIRMWARE_MEMORY && address < FIRMWARE_MEMORY + 0x20000) {        // line 3 of the log
        uint32_t place = (uint32_t)(address - FIRMWARE_MEMORY), start = 0x8000 + 3 * 96 + 32, word = 0;
        static const char line[64] = "up and well\n";
        if (place >= start && place < start + 64) memcpy(&word, line + (place - start), 4);
        return word;
    }
    return *at(address);
}
static void writeDevice(PhysicalAddress address, uint32_t value) {
    check(address);
    if (address == POWER_ROUTER || address == POWER_ROUTER_PCI || address == POWER_ROUTER_USB) {
        if (value & 0xF && address != POWER_ROUTER) assert(isOn(POWER_ROUTER));
        if (!(value & 0xF) && address == POWER_ROUTER) { assert(!isOn(POWER_ROUTER_PCI) && !isOn(POWER_ROUTER_USB)); *at(RESET) = 0; *at(ROOT_STATE) = 0; }
        *at(address) = (value & ~0xF0u) | (value & 0xF) << 4;
        return;
    }
    if (address == RESET) { assert(isOn(POWER_ROUTER) && value == 1); *at(address) = 4; return; }
    if (address == TRANSLATE_COMMAND) value = 0;
    *at(address) = value;
    if (address == ROOT_CONTROL && !isDead) { assert(value == 2); runs = 1; say(0, LETTER(ManagerHello) | 12u << 16 | 11); }
    if (address == RING_IN + 8 && *at(RING_IN + 16)) assert(value < 16);
    if (address == RING_OUT + 8) {
        assert(*at(RING_OUT + 16) >> 30 == 3 && !(value & 0xFFFF));
        while (outPlace != value >> 16) {
            Entry *entry = seen(*at(RING_OUT) + 16ull * outPlace);
            const uint32_t *packet = seen(entry->memory);
            uint32_t length = entry->state & 0xFFF, words[64];
            assert(length >= 16 && !(length & 3) && (entry->state >> 12 & 15) == (entry->state >> 16 & 15) && packet[length / 4 - 1] == __builtin_bswap32(checksum(packet, length - 4)));
            for (uint32_t index = 0; index < length / 4 - 1; index++) words[index] = __builtin_bswap32(packet[index]);
            hearPacket(entry->state >> 16 & 15, words, length / 4 - 1);
            outPlace = (outPlace + 1) % 16;
        }
    }
}
static uint64_t readDeviceWide(PhysicalAddress address) {
    assert(lettersRead < letterCount);
    if (address == LETTERS_IN) return letters[lettersRead];
    assert(address == LETTERS_IN + 8);
    return letterPosts[lettersRead++];
}
static void writeDeviceWide(PhysicalAddress address, uint64_t value) {
    static uint64_t letter;
    assert(runs);
    if (address == LETTERS_OUT) { letter = value; return; }
    assert(address == LETTERS_OUT + 8);
    hearLetter(value, letter);
}

static Setting treeSettings[2];
static uint32_t treeLength;
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    assert(!strcmp(path, "arm-io/acio0"));
    if (missing && !strcmp(name, missing)) return NULL;
    *length = treeLength;
    return treeSettings;
}

static void begin(void) {
    memset(registers, 0, sizeof registers); registerCount = 0;
    isDead = isMute = hasNoLink = isComputer = isUsb4 = isDamaged = wantsMemory = hasNoScreen = isPictureTaken = isAsleep = isMonitorSlow = hasTwoHalves = isNarrow = hasChips = areChipsLost = 0; chipTrouble = NULL; tunnelsOpened = chipsReached = tunnelsClosed = 0; hasMonitor = 0; monitorsStarted = plugsTold = halfTold = halfPort = 0; missing = NULL;
    said[0] = 0;
    treeSettings[0] = (Setting){ 0x20, 4, 0xFF00, 0x1200 }; treeSettings[1] = (Setting){ 0x20, 4, 0xF0, 0x30 }; treeLength = sizeof treeSettings;
    *at(POWER_ROUTER) = *at(POWER_ROUTER_PCI) = *at(POWER_ROUTER_USB) = 0x300;
}
static const char *plugIn(uint32_t cable) {
    letterCount = lettersRead = linesRead = bitsHeard = cableHeard = inPlace = outPlace = thanksHeard = 0; runs = hasPosts = wantsToSay = 0;
    memset(own, 0, sizeof own); memset(ownPorts, 0, sizeof ownPorts); memset(other, 0, sizeof other);
    own[0] = 0x1234106B; own[1] = 0x20 | 4u << 14; own[4] = 0x20000000;
    own[0x20] = 0x40u | 3u << 8;                                        // something else first
    own[0x40] = 0x00u | 5u << 8 | 0u << 16 | 8u << 24;
    for (int port = 1; port <= 3; port++) { ownPorts[port][1] = 0x08; ownPorts[port][2] = port < 3 ? 1 : 2; ownPorts[port][4] = 1u << 31; ownPorts[port][8] = 0x10u | 4u << 8; ownPorts[port][0x10] = 0x18 | 1u << 8; ownPorts[port][0x18] = 3u << 8; ownPorts[port][0x1B] = 1u << 29 | 5; ownPorts[port][0x1E] = 2; }
    memset(ownHops, 0, sizeof ownHops); memset(otherHops, 0, sizeof otherHops); memset(otherPorts, 0, sizeof otherPorts);
    ownPorts[4][1] = 0x30; ownPorts[4][2] = 0x0E0101; ownPorts[4][0x30] = 4u << 8; ownPorts[4][0x34] = 3u << 8 | 2u << 12;
    otherPorts[3][2] = 1; otherPorts[3][4] = 60u << 20 | 5; otherPorts[5][2] = hasNoScreen ? 0 : 0x0E0102; otherPorts[5][1] = 0x30; otherPorts[5][0x30] = 4u << 8; other[0x21] = 0x7F; if (isUsb4) otherPorts[5][0x34] = 3u << 8 | 2u << 12;
    ownHops[4][16] = 3u << 17; ownHops[4][17] = 1u << 24;               // the maker's own
    otherHops[3][16] = 1u << 31 | 77;                                   // from before
    other[0] = 0x15408086; other[1] = 0x10 | 5u << 14; other[4] = isUsb4 ? 0x20000000 : 0x03000000;
    other[0x10] = 5u << 8 | 6u << 16; other[0x11] = 0x20 | 0x10u << 16; // a long part first
    if (hasTwoHalves) { own[1] += 1u << 14; other[1] += 1u << 14; memcpy(ownPorts[5], ownPorts[4], sizeof ownPorts[5]); memcpy(otherPorts[6], otherPorts[5], sizeof otherPorts[6]); }
    if (hasChips) { own[1] += 1u << 14; other[1] += 1u << 14; ownPorts[6][1] = otherPorts[7][1] = 0x30; ownPorts[6][2] = 0x100101; otherPorts[7][2] = 0x100102; ownPorts[6][0x30] = otherPorts[7][0x30] = 4u << 8; }
    other[0x20] = 0x60 | 5u << 8 | 1u << 16 | 13u << 24; other[0x60] = 0x70 | 3u << 8; other[0x63] = 7; other[0x70] = 5u << 8 | 3u << 16 | 0x20u << 24; clockChanges = 0;
    otherPorts[3][1] = 0x10; otherPorts[3][0x10] = 0x28 | 3u << 8; otherPorts[3][0x28] = 1u << 8; otherPorts[4][1] = 0x28; otherPorts[4][0x28] = 1u << 8; otherPorts[3][0x13] = 1u << 29 | 5; otherPorts[3][0x16] = 2; other[0x12] = 8u << 16 | 4u << 8 | 2; other[0x24] = 0x82; other[0x2C] = 0x200;
    makeNames("LG Electronics", "UltraFine 5K");
    return startThunderbolt(cable);
}
static void is(const char *what, const char *wanted) {
    if (!what || !wanted ? what != wanted : strcmp(what, wanted) != 0) { printf("%s\nin place of\n%s\nsaid: %s", what ? what : "(nothing)", wanted ? wanted : "(nothing)", said); assert(0); }
}
static void ends(void) { stopThunderbolt(); assert(!isOn(POWER_ROUTER) && !isOn(POWER_ROUTER_PCI) && !isOn(POWER_ROUTER_USB)); is(thunderboltName(), NULL); }

int main(void) {
    assert(checksum("123456789", 9) == 0xE3069283);         // CRC-32C's known one
    begin();
    is(plugIn(0x413), NULL);
    is(thunderboltName(), "UltraFine 5K");
    is(strstr(said, "Thunderbolt: LG"), "Thunderbolt: LG Electronics UltraFine 5K, router 8086:1540, 5 ports, Thunderbolt 3 or older\n"
       "Thunderbolt: a picture can go from port 4 (00002300) to port 5 (00002300: speed 3, 4 lanes)\nThunderbolt: way 1 for a picture is open; a screen is at its end, read (80000000)\n");
    assert(monitorsStarted == 1 && plugsTold == 1 && !halfTold);
    // one clock
    assert(own[0x23] >> 16 == 16 && other[0x63] == (16u << 16 | 7) && ownPorts[1][0x1B] == 5 && !ownPorts[1][0x1E] && otherPorts[3][0x13] == 5 && !otherPorts[3][0x16] && clockChanges == 3);
    assert(ownPorts[2][0x1E] == 2);         // not the other lane's
    // the three ways, hop by hop
    assert(ownHops[4][18] == (1u << 31 | 1u << 11 | 8) && ownHops[4][19] == 0x101);
    assert(otherHops[3][16] == (1u << 31 | 5u << 11 | 9) && otherHops[3][17] == 0x101);
    assert(ownHops[4][16] == (1u << 31 | 3u << 17 | 1u << 11 | 9) && ownHops[4][17] == (3u << 24 | 0x201));
    assert(otherHops[3][18] == (1u << 31 | 1u << 17 | 5u << 11 | 8) && otherHops[3][19] == (1u << 24 | 0x201));
    assert(otherHops[5][16] == (1u << 31 | 1u << 17 | 3u << 11 | 8) && otherHops[5][17] == (3u << 24 | 0x201));
    assert(ownHops[1][16] == (1u << 31 | 6u << 17 | 4u << 11 | 8) && ownHops[1][17] == (1u << 24 | 0x201));
    assert(otherPorts[3][4] == (60u << 20 | 12) && otherPorts[5][0x30] == (3u << 30 | 9u << 16 | 4u << 8) && otherPorts[5][0x31] == (8u << 11 | 8));
    assert(otherPorts[5][0x35] == (3u << 8 | 2u << 12) && ownPorts[4][0x35] == (2u << 8 | 2u << 12));
    assert(strstr(said, "Thunderbolt's firmware: up and well\n"));
    assert(cableHeard == 0x413 && linesRead == 1 && thanksHeard == 1 && !(other[0x24] & 16) && other[0x24] & 2);
    assert(other[3] == 1u << 31 && other[2] == 1 && (other[1] >> 20 & 7) == 1 && (other[1] >> 8 & 0x3F) == 3 && (other[4] & 0xFF) == 0xFF);
    assert(own[4] == 0x200010FF && !(own[1] >> 20 & 7));
    for (uint32_t index = 0; index < GROUP_COUNT; index++) assert(*at(groups[index].place + 0x20) == 0x1230);
    assert(*at(0x24A82009C) == 0x220 && *at(TRANSLATE_STREAMS) == 2);      // as in the real mini's device tree
    for (int count = 0; count < 100; count++) { sendBack(5, (uint32_t[]){ 1u << 31, 0, 1 }, 3); is(tendThunderbolt(), NULL); }      // around both rings
    assert(thanksHeard == 101 && !monitorsLost);
    ends(); assert(monitorsLost == 1); is(tendThunderbolt(), NULL);
    is(plugIn(0x411), NULL); is(thunderboltName(), "UltraFine 5K"); ends();       // again
    stopThunderbolt();

    begin(); isUsb4 = 1; is(plugIn(0x13), NULL); is(thunderboltName(), "UltraFine 5K"); assert(strstr(said, "4 or USB4")); ends();
    begin(); hasNoScreen = 1; is(plugIn(1), NULL); is(thunderboltName(), "UltraFine 5K"); assert(strstr(said, "the device has no screen")); ends();
    begin(); isAsleep = 1; is(plugIn(1), NULL); assert(!strstr(said, "picture")); is(tendThunderbolt(), NULL); assert(!strstr(said, "picture"));
    otherPorts[5][0x34] = 2u << 8 | 2u << 12; is(tendThunderbolt(), NULL); assert(strstr(said, "a screen is at its end")); ends();       // it wakes later
    begin(); isMonitorSlow = 1; is(plugIn(1), NULL); is(tendThunderbolt(), NULL); assert(monitorsStarted == 1 && !plugsTold && !strstr(said, "a picture can go"));
    isMonitorSlow = 0; is(tendThunderbolt(), NULL); assert(monitorsStarted == 1 && plugsTold == 1 && strstr(said, "a screen is at its end")); ends();        // the way waits for who listens at it
    begin(); hasTwoHalves = 1; is(plugIn(1), NULL); is(tendThunderbolt(), NULL);       // a 5K screen: two ways, and no number on the link is used twice
    assert(monitorsStarted == 1 && plugsTold == 1 && halfTold == 1 && halfPort == 6 && strstr(said, "way 2 for a picture is open; a screen is at its end"));
    assert(ownHops[4][18] == (1u << 31 | 1u << 11 | 8) && ownHops[5][18] == (1u << 31 | 1u << 11 | 10) && ownHops[5][16] << 21 == 11u << 21);
    assert(otherHops[3][20] == (1u << 31 | 6u << 11 | 9) && otherHops[3][22] == (1u << 31 | 1u << 17 | 6u << 11 | 8));
    assert(otherHops[6][16] == (1u << 31 | 1u << 17 | 3u << 11 | 9) && ownHops[1][18] == (1u << 31 | 6u << 17 | 5u << 11 | 8) && ownHops[1][16] == (1u << 31 | 6u << 17 | 4u << 11 | 8));
    assert(otherPorts[3][4] == (60u << 20 | 24)); ends();
    begin(); hasTwoHalves = hasChips = 1; monitorState = X51SecondComes;
    is(plugIn(1), NULL); assert(!tunnelsOpened);
    for (int count = 0; count < 50; count++) is(tendThunderbolt(), NULL);
    assert(halfTold == 1 && !tunnelsOpened && !chipsReached && !chipAttempts);      // HPD is not a finished display setup
    monitorState = X51SecondShows;
    is(tendThunderbolt(), NULL); is(tendThunderbolt(), NULL);
    monitorState = X51SecondIsNone;      // a failed or absent display must not hold up the chips
    assert(tunnelsOpened == 1 && chipsReached == 1 && halfTold == 1 && strstr(said, "from port 6 to port 7, room for 32"));
    assert((ownHops[6][16] & ~(127u << 17)) == (1u << 31 | 1u << 11 | 12) && (ownHops[6][17] & ~(5u << 24)) == (1u << 25 | 0x301));
    assert(otherHops[3][24] == (1u << 31 | 32u << 17 | 7u << 11 | 8) && otherHops[3][25] == (1u << 24 | 0x301));
    assert(otherHops[7][16] == (1u << 31 | 7u << 17 | 3u << 11 | 10) && otherHops[7][17] == (3u << 24 | 0x301));
    assert(ownHops[1][20] == (1u << 31 | 32u << 17 | 6u << 11 | 8) && ownHops[1][21] == (1u << 24 | 0x301));
    assert(otherHops[3][16] >> 31 && otherHops[3][18] >> 31 && otherHops[3][20] >> 31 && otherHops[3][22] >> 31 && ownHops[1][16] >> 31 && ownHops[1][18] >> 31);       // the pictures' are as they were
    for (int count = 0; count < 50; count++) is(tendThunderbolt(), NULL);
    assert(tunnelsOpened == 1 && chipsReached == 1);
    areChipsLost = 1; is(tendThunderbolt(), NULL); areChipsLost = 0; assert(tunnelsOpened == 1 && chipsReached == 2);
    ends(); assert(tunnelsClosed == 1);
    begin(); hasTwoHalves = hasChips = 1; chipTrouble = "no"; is(plugIn(1), NULL);      // it is tried so many times, and no more; the pictures stay
    for (int count = 0; count < 50; count++) is(tendThunderbolt(), NULL);
    assert(tunnelsOpened == 1 && chipAttempts == CHIPS_ATTEMPTS && !chipsReached); ends();
    begin(); isNarrow = 1; is(plugIn(1), NULL); assert(strstr(said, "the link has only one lane") && strstr(said, "a screen is at its end")); ends();
    begin(); isPictureTaken = 1; is(plugIn(1), NULL); assert(strstr(said, "has no picture to take")); ends();
    begin(); isDamaged = 1; is(plugIn(1), NULL); is(thunderboltName(), "a device without a name"); ends();
    begin(); isComputer = 1; is(plugIn(1), NULL); is(thunderboltName(), NULL); assert(strstr(said, "no router answers there (1)")); ends();
    begin(); hasNoLink = 1; is(plugIn(1), "no link"); assert(strstr(said, "state is 7, the slow wire's pin 220")); ends();
    begin(); isMute = 1; is(plugIn(1), "its router does not answer"); ends();
    begin(); isDead = 1; is(plugIn(1), "its firmware does not start"); ends();
    begin(); wantsMemory = 1; is(plugIn(1), "its firmware wants memory"); ends();
    begin(); is(plugIn(1), NULL); say(1, LETTER(WantsMemory) | 1); is(tendThunderbolt(), "its firmware has stopped"); ends();
    for (uint32_t index = 0; index < GROUP_COUNT; index++) { begin(); missing = groups[index].name; is(plugIn(1), missing); stopThunderbolt(); assert(*at(POWER_ROUTER) == 0x300); }
    begin(); treeLength = 20; is(plugIn(1), groups[0].name);
    begin(); treeSettings[1].place = 0x4000; is(plugIn(1), groups[0].name);
    begin(); treeSettings[1].byteCount = 8; is(plugIn(1), groups[0].name);
    puts("right");
}
