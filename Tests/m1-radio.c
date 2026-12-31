// The Wi-Fi of an M1 Mac, Radio.c and RadioRings.c, with a made-up BCM4378, on the Mac: its parts, its program, its rings, a
// network that is looked for and joined, frames both ways and many times around, a lost network, and a program that stops.
// clang -std=c11 -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -DAPPLE_SILICON -IX51/Shared -IX51/Strata/include -IX51/Kernel/RaspberryPi Tests/m1-radio.c -o /tmp/m1-radio && /tmp/m1-radio
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
#define HAS_RADIO
#include "Strata.h"
#include "X51System.h"
typedef uint64_t PhysicalAddress;
typedef uint32_t Location;
#define PAGE_SIZE 4096u
#define RADIO_MEMORY 0x6C4000000ull
#define RADIO_REGISTERS 0x6C8000000ull
#define RADIO_SEES_MEMORY_AT 0x10000000
enum { LinkRadio = 2, RescheduleTurnIsOver = 1 };
static const uint32_t timeBaseHertz = 1000000;
static uint64_t now;
static uint64_t readTimeBase(void) { return now += 2; }
static uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return milliseconds * 1000ull; }
static void sleepMilliseconds(uint32_t milliseconds) { now += milliseconds * 1000ull; }
static char said[65536];
#define kernelPrint(...) (void)snprintf(said + strlen(said), sizeof said - strlen(said), __VA_ARGS__)
#define formatText(text, capacity, ...) snprintf(text, capacity, __VA_ARGS__)
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static void *kernelAddress(PhysicalAddress address);
static PhysicalAddress physicalAddress(const void *memory) { return (uintptr_t)memory; }
static uint32_t readRadioHead(uint32_t offset);
static void writeRadioHead(uint32_t offset, uint32_t value);
static int reachRadio(uint64_t memory, uint32_t byteCount);
static void tellRadioTranslation(void) {}
static void *allocatePages(uint32_t order) { return aligned_alloc(16384, PAGE_SIZE << order); }
static void *allocatePageRow(uint32_t count) { return calloc(count, PAGE_SIZE); }
static void releasePageRow(void *pages, uint32_t count) { free(pages); }
static void *kernelAllocate(size_t count) { return calloc(1, count); }
static void kernelRelease(void *memory, size_t count) { free(memory); }
static int readRandomWord(uint32_t *word) { *word = arc4random(); return 1; }
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    static uint8_t measured[2096];
    assert(strcmp(path, "arm-io/wlan") == 0);
    if (strcmp(name, "module-instance") == 0) { *length = 10; return "atlantisb"; }
    assert(strcmp(name, "wifi-calibration-msf") == 0);
    *length = sizeof measured;
    return measured;
}
static int readRadioOwnAddress(uint8_t address[6]) { memcpy(address, "\x14\x98\x77\x01\x02\x03", 6); return 1; }
static int linkIsUp;
static void linkHasChanged(uint32_t link, int isUp) { linkIsUp = isUp; }
static void framesHaveArrived(void) {}
static void notifyStream(const void *stream) {}
static void wakeSleepers(const void *channel) {}
static void yieldProcessor(int why) {}
static void startKernelProcess(const char *name, void (*run)(void)) {}
static int copyToUser(uintptr_t address, const void *from, uint32_t count) { memcpy((void *)address, from, count); return 0; }
static int copyFromUser(void *to, uintptr_t address, uint32_t count) { memcpy(to, (void *)address, count); return 0; }
static jmp_buf ended;
static void endKernelProcess(void) { longjmp(ended, 1); }
static int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime);
// Files: 1 the program, 2 its settings, 3 and 4 the tables
static uint8_t program[300003];
static const char settings[] = "# not real\nboardtype=0x0889\r\n\nmacaddr=00:00:00:00:00:00\nxtalfreq=37400\n";
static int openVolumeNode(const char *path, Location *location, StrataNodeInformation *information) {
    memset(information, 0, sizeof *information);
    if (strcmp(path, "/System/Firmware/atlantisb.trx") == 0) { *location = 1; information->size = sizeof program; }
    else if (strcmp(path, "/System/Firmware/P-atlantisb_M-RASP_V-m__m-6.11.txt") == 0) { *location = 2; information->size = sizeof settings - 1; }
    else if (strcmp(path, "/System/Firmware/atlantisb.clmb") == 0) { *location = 3; information->size = 34061; }
    else if (strcmp(path, "/System/Firmware/atlantisb.txcb") == 0) { *location = 4; information->size = 304; }
    else { printf("no %s\n", path); return -X51ErrorNotFound; }
    return 0;
}
static int readVolumeNode(Location location, uint32_t offset, void *memory, uint32_t count) {
    if (location == 1) memcpy(memory, program + offset, count); else if (location == 2) memcpy(memory, settings + offset, count); else memset(memory, (int)location, count);
    return (int)count;
}
static void releaseNode(Location location) {}
int controlRadio(uint32_t operation, uintptr_t address);
#include "../X51/Kernel/RaspberryPi/Radio.c"
#undef PROGRAM_START
#undef PARTS_START
#define trouble ringTrouble
#define ownAddress ringAddress
#define loadProgram loadRingProgram
#define answerLength ringAnswerLength
#include "../X51/Kernel/AppleSilicon/RadioRings.c"
#undef trouble

// MARK: - The chip

#define COMMON 0x18000000u
#define PROCESSOR 0x18002000u
#define LINK_AT 0x18003000u
#define FUSES_AT 0x18010000u
#define PROCESSOR_CONTROL 0x18102000u
#define AIR_CONTROL 0x18101000u
#define LIST_AT 0x18200000u
#define BANKS 12u
#define CHIP_BYTES (0x352000u + BANKS * 65536u)
#define SAYS_AT 0x360000u
#define RINGS_AT 0x361000u
#define RING_LIST_AT 0x361100u
#define PLACES_AT 0x362000u
static int kindOfChip;          // 0: places in memory, new bells; 1: an older one, with places of its own and notes by mailbox
static uint8_t chip[CHIP_BYTES], fuseBytes[0x2E0], *visible;
static uint32_t chipWindow, chipBank, processorReset, processorSettings, airReset, airSettings, wasReset;
static int isRunning, isJoined, isStopped, isSilent, flowsOpen, flowsEnded;
static uint16_t chipPlace[6];   // where the chip is in: commands, rooms, answers, sent, came, sends
static uint32_t roomNumbers[1024], roomPlaces[1024], roomFirst, roomCount, eventRooms[16], eventPlaces[16], eventCount, answerRooms[16], answerPlaces[16], answerCount;
static uint32_t framesSeen, framesLost;
static char joinedPassword[65];

static uint32_t word(uint32_t at) { uint32_t value; assert(at + 4 <= CHIP_BYTES); memcpy(&value, chip + at, 4); return value; }
static uint32_t half(uint32_t at) { uint16_t value; memcpy(&value, chip + at, 2); return value; }
static void setWord(uint32_t at, uint32_t value) { memcpy(chip + at, &value, 4); }
static void setHalf(uint32_t at, uint32_t value) { uint16_t is = (uint16_t)value; memcpy(chip + at, &is, 2); }
static uint8_t *seenAt(uint32_t address, uint32_t count) { assert(address >= RADIO_SEES_MEMORY_AT && address - RADIO_SEES_MEMORY_AT + count <= PAGE_SIZE << SHARED_ORDER); return visible + (address - RADIO_SEES_MEMORY_AT); }

// row 0: written to the chip, 1: read by it, 2: written by it, 3: read by X51
static uint16_t *placeOf(uint32_t row, uint32_t ring) {
    if (kindOfChip) return (uint16_t *)(void *)(chip + PLACES_AT + row * 256 + ring * 4);
    return (uint16_t *)(void *)(seenAt(word(RINGS_AT + 20 + row * 8), 256) + ring * 2);
}
static void answer(uint32_t ring, const void *item) {   // ring: 0 answers, 1 sent, 2 came
    uint32_t entry = RING_LIST_AT + (2 + ring) * 16, count = half(entry + 4), bytes = half(entry + 6), *place = &(uint32_t){ chipPlace[2 + ring] };
    assert(count && (*place + 1) % count != *placeOf(3, ring));
    memcpy(seenAt(word(entry + 8) + *place * bytes, bytes), item, bytes);
    chipPlace[2 + ring] = (uint16_t)((*place + 1) % count);
    *placeOf(2, ring) = chipPlace[2 + ring];
}
typedef union { BackItem item; uint8_t bytes[40]; } Back;
static void tell(uint32_t kind, uint32_t flags, uint32_t status, uint32_t reason, const void *bytes, uint32_t length) {
    assert(eventCount);
    uint8_t *event = seenAt(eventPlaces[--eventCount], 8192);
    memset(event, 0, 72);
    event[12] = 0x88; event[13] = 0x6C;
    event[27] = (uint8_t)flags; event[31] = (uint8_t)kind; event[35] = (uint8_t)status; event[39] = (uint8_t)reason;
    if (length) memcpy(event + 72, bytes, length);
    Back back = { .item = { .head = { .kind = KindEvent, .number = eventRooms[eventCount] }, .event = { (uint16_t)(72 + length) } } };
    answer(0, &back);
}
static void tellFound(const char *name, int signal, int isSecret, uint32_t channel) {
    uint8_t found[140] = { 0 }, *station = found + 12;
    station[8] = (uint8_t)channel;
    station[16] = isSecret ? 0x11 : 1;
    station[18] = (uint8_t)strlen(name);
    memcpy(station + 19, name, strlen(name));
    station[72] = (uint8_t)channel; station[73] = channel > 14 ? 0xD0 : 0x10;
    station[78] = (uint8_t)signal; station[79] = (uint8_t)(signal >> 8);
    tell(EventFound, 0, 8, 0, found, sizeof found);
}
static void obey(const CommandItem *item) {
    static uint32_t tableBytes;
    uint8_t *bytes = seenAt(item->bytes.low, item->length), result[2048] = { 0 };
    const char *name = (const char *)bytes;
    const uint8_t *value = bytes + strlen(name) + 1;
    int status = 0;
    char joins[33] = { 0 };
    assert(item->head.number == 0xFFFE && item->length <= sizeof result && item->length == item->answerLength);
    if (item->command == CommandGet && strcmp(name, "scan_ver") == 0) { if (kindOfChip) status = -23; else result[4] = 2; }
    else if (item->command == CommandGet && strcmp(name, "join_ver") == 0) status = -23;
    else if (item->command == CommandGet && strcmp(name, "wlc_ver") == 0) result[12] = kindOfChip ? 12 : 18;
    else if (item->command == CommandGet && strcmp(name, "cur_etheraddr") == 0) memcpy(result, "\x14\x98\x77\x01\x02\x03", 6);
    else if (item->command == CommandGet && strcmp(name, "ver") == 0) strcpy((char *)result, "a chip that is only made up\n");
    else if (item->command == CommandGet && strcmp(name, "chanspec") == 0) { result[0] = 0x2A; result[1] = 0xE1; }
    else if (item->command == CommandSet && strstr("clmload txcapload calload", name)) {
        uint16_t flags; uint32_t length; memcpy(&flags, value, 2); memcpy(&length, value + 4, 4);
        if (flags & 2) tableBytes = 0;
        tableBytes += length;
        if (flags & 4) assert(tableBytes / 8 == (*name == 'c' && name[1] == 'l' ? 34061 + 7 : *name == 't' ? 304 : 2096) / 8);
    }
    else if (item->command == CommandSet && strcmp(name, "escan") == 0) {
        uint32_t version; int32_t probes; memcpy(&version, value, 4);
        assert(version == (kindOfChip ? 1 : 2) && item->length == 6 + (kindOfChip ? 72 : 80));
        memcpy(&probes, value + (kindOfChip ? 52 : 60), 4); assert(probes == -1);
        tellFound("Bench", -61, 1, 11); tellFound("Open", -70, 0, 6); tellFound("Bench", -48, 1, 36); tell(EventFound, 0, 0, 0, NULL, 0);
    }
    else if (item->command == CommandSet && strcmp(name, "join") == 0) {
        const uint8_t *start = value + (kindOfChip ? 0 : 4), *station = start + 56 + (kindOfChip ? 0 : 4);
        memcpy(joins, start + 4, 32);
        if (!kindOfChip) assert(value[0] == 1 && start[56] == 1);
        if (strcmp(joins, "Bench") == 0) assert(station[0] == 36 && station[8] == 1 && station[12] == 36 && station[13] == 0xD0);
    }
    else if (item->command == CommandPassword) { memset(joinedPassword, 0, 65); memcpy(joinedPassword, bytes + 4, bytes[0]); }
    else if (item->command == CommandRate) result[0] = 200;
    else if (item->command == CommandSignal) { int32_t signal = -48; memcpy(result, &signal, 4); }
    assert(answerCount);
    memcpy(seenAt(answerPlaces[--answerCount], 8192), result, item->length);
    Back back = { .item = { .head = { .kind = KindAnswer, .number = answerRooms[answerCount] }, .status = (int16_t)status, .answer = { item->length, item->turn } } };
    answer(0, &back);
    if (joins[0]) {
        int isRight = strcmp(joins, "Open") == 0 || strcmp(joinedPassword, "correct horse") == 0;
        tell(EventJoined, 0, 0, 0, NULL, 0);
        tell(EventLink, 1, 0, 0, NULL, 0);
        if (strcmp(joins, "Bench") == 0) tell(EventKeys, 0, isRight ? 6 : 8, isRight ? 0 : 15, NULL, 0);
        isJoined = isRight;
        if (!isRight) tell(EventLink, 0, 0, 0, NULL, 0);
    }
}
static void takeCommands(void) {
    uint32_t entry = RING_LIST_AT, count = half(entry + 4);
    while (chipPlace[0] != *placeOf(0, 0)) {
        uint8_t item[40];
        memcpy(item, seenAt(word(entry + 8) + chipPlace[0] * 40u, 40), 40);
        chipPlace[0] = (uint16_t)((chipPlace[0] + 1u) % count);
        *placeOf(1, 0) = chipPlace[0];
        const RoomItem *room = (void *)item; const FlowItem *asks = (void *)item; const NoteItem *note = (void *)item;
        switch (item[0]) {
        case KindEventRoom: assert(eventCount < 8 && room->length == 8192); eventRooms[eventCount] = room->head.number; eventPlaces[eventCount++] = room->bytes.low; break;
        case KindAnswerRoom: assert(answerCount < 8); answerRooms[answerCount] = room->head.number; answerPlaces[answerCount++] = room->bytes.low; break;
        case KindCommand: obey((void *)item); break;
        case KindFlowOpen: {
            assert(isJoined && flowsOpen == flowsEnded && asks->ring == 2 && asks->itemCount == SEND_COUNT && asks->itemBytes == 48 && memcmp(asks->from, "\x14\x98\x77\x01\x02\x03", 6) == 0);
            flowsOpen++;
            chipPlace[5] = 0;
            Back back = { .item = { .head = { .kind = KindFlowIsOpen }, .ring = 2 } };
            answer(0, &back);
            break;
        }
        case KindFlowEnd: { flowsEnded++; assert(flowsOpen == flowsEnded); Back back = { .item = { .head = { .kind = KindFlowHasEnded }, .ring = 2 } }; answer(0, &back); break; }
        case KindNoteToIt: assert(note->note == NOTE_MAY_SLEEP && !kindOfChip); wasReset |= 0x100; break;
        default: assert(0);
        }
    }
    entry += 16; count = half(entry + 4);
    for (; chipPlace[1] != *placeOf(0, 1); chipPlace[1] = (uint16_t)((chipPlace[1] + 1u) % count), *placeOf(1, 1) = chipPlace[1]) {
        FrameRoomItem room;
        memcpy(&room, seenAt(word(entry + 8) + chipPlace[1] * 32u, 32), 32);
        assert(room.head.kind == KindFrameRoom && roomCount < 256 && room.length == 2048);
        roomNumbers[(roomFirst + roomCount) % 1024] = room.head.number; roomPlaces[(roomFirst + roomCount++) % 1024] = room.bytes.low;
    }
    // Every frame comes back with its two addresses exchanged.
    for (; flowsOpen > flowsEnded && chipPlace[5] != *placeOf(0, 2); chipPlace[5] = (uint16_t)((chipPlace[5] + 1u) % SEND_COUNT), *placeOf(1, 2) = chipPlace[5]) {
        SendItem *sends = &((Shared *)(void *)visible)->sends[chipPlace[5]];
        assert(sends->head.kind == KindSend && sends->flags == 1 && sends->pieces == 1);
        Back back = { .item = { .head = { .kind = KindSent, .number = sends->head.number }, .ring = 2 } };
        answer(1, &back);
        framesSeen++;
        if (!roomCount) { framesLost++; continue; }
        uint8_t *to = seenAt(roomPlaces[roomFirst], 2048);
        memcpy(to, sends->frameHead + 6, 6); memcpy(to + 6, sends->frameHead, 6); memcpy(to + 12, sends->frameHead + 12, 2);
        memcpy(to + 14, seenAt(sends->bytes.low, sends->length), sends->length);
        Back came = { .item = { .head = { .kind = KindFrame, .number = roomNumbers[roomFirst] }, .frame = { 0, (uint16_t)(sends->length + 14), 0, 1 } } };
        roomFirst = (roomFirst + 1) % 1024; roomCount--;
        answer(2, &came);
    }
}
static void beginProgram(void) {
    uint32_t end = 0x352000 + BANKS * 65536, check = word(end - 4), words = check & 0xFFFF;
    const char *text = (const char *)chip + end - 4 - words * 4;
    assert((check >> 16 ^ words) == 0xFFFF && word(0) == *(uint32_t *)(void *)program && memcmp(chip + 0x352000, program, sizeof program) == 0);
    assert(memcmp(text, "boardtype=0x0889\0xtalfreq=37400\0macaddr=14:98:77:01:02:03\0", 59) == 0);
    assert(word((uint32_t)((const uint8_t *)text - chip) - 4) == SEED_MARK && word((uint32_t)((const uint8_t *)text - chip) - 8) == 256);
    memset(chipPlace, 0, sizeof chipPlace);
    memset(chip + SAYS_AT, 0, 0x3000);
    roomFirst = roomCount = eventCount = answerCount = 0;
    isJoined = isStopped = isSilent = flowsOpen = flowsEnded = 0;
    setWord(SAYS_AT, kindOfChip ? 6 | FLAG_NOTES_BY_MAILBOX : 7 | FLAG_PLACES_IN_MEMORY | FLAG_PLACES_ARE_SHORT | FLAG_READY_BELL | FLAG_NEW_BELLS);
    setHalf(SAYS_AT + 34, 200);
    setWord(SAYS_AT + 40, SAYS_AT + 256); setWord(SAYS_AT + 44, SAYS_AT + 260); setWord(SAYS_AT + 48, RINGS_AT);
    setWord(RINGS_AT, RING_LIST_AT);
    for (uint32_t row = 0; row < 4; row++) setWord(RINGS_AT + 4 + row * 4, PLACES_AT + row * 256);
    setHalf(RINGS_AT + 52, 40); setHalf(RINGS_AT + 54, 42); setHalf(RINGS_AT + 56, 3);
    setWord(end - 4, SAYS_AT);
    isRunning = 1;
}

static uint32_t readInsideOf(uint32_t address) {
    static const uint32_t list[] = {
        0x00080001, 0x41000001, COMMON | 5, 0x00083E01, 0x00000001, PROCESSOR | 5, PROCESSOR_CONTROL | 0xC5, 0x00083C01, 0x44000001, LINK_AT | 5,
        0x00084001, 0x00000001, FUSES_AT | 5, 0x00081201, 0x00000001, 0x18001005, AIR_CONTROL | 0xC5, 0xF
    };
    if (address >= LIST_AT) return list[(address - LIST_AT) / 4];
    switch (address) {
    case COMMON: return 0x15134378;
    case COMMON + 0xFC: return LIST_AT;
    case PROCESSOR + 4: return BANKS;
    case PROCESSOR + 0x44: return chipBank < BANKS ? 7 : 0;
    case PROCESSOR_CONTROL + 0x408: return processorSettings;
    case PROCESSOR_CONTROL + 0x800: return processorReset;
    case AIR_CONTROL + 0x408: return airSettings;
    case AIR_CONTROL + 0x800: return airReset;
    default: return 0;
    }
}
static uint32_t readDevice(PhysicalAddress address) {
    assert(!(address & 3));
    if (address < RADIO_REGISTERS) { if (address - RADIO_MEMORY == SAYS_AT + 260 && isStopped && kindOfChip) return NOTE_HALTED; return word((uint32_t)(address - RADIO_MEMORY)); }
    return address - RADIO_REGISTERS < 0x1000 ? readInsideOf(chipWindow + (uint32_t)(address - RADIO_REGISTERS)) : 0;
}
static void writeDevice(PhysicalAddress address, uint32_t value) {
    if (address < RADIO_REGISTERS) { setWord((uint32_t)(address - RADIO_MEMORY), value); return; }
    uint32_t place = (uint32_t)(address - RADIO_REGISTERS);
    if (place >= 0x2000) { if (isRunning && !isSilent && place - 0x2000 == (kindOfChip ? 0x140 : 0xA20)) takeCommands(); return; }
    switch (chipWindow + place) {
    case COMMON + 0x80: if (value & 0xFFFFFFF) { wasReset |= 1; isRunning = 0; processorReset = airReset = 1; } break;
    case PROCESSOR + 0x40: chipBank = value; break;
    case PROCESSOR_CONTROL + 0x408: processorSettings = value; if (!processorReset && value == 1) beginProgram(); break;
    case PROCESSOR_CONTROL + 0x800: processorReset = value; if (value) isRunning = 0; break;
    case AIR_CONTROL + 0x408: airSettings = value; break;
    case AIR_CONTROL + 0x800: airReset = value; break;
    default: break;
    }
}
static void *kernelAddress(PhysicalAddress address) {
    if (address < RADIO_REGISTERS) return chip + (address - RADIO_MEMORY);
    assert(chipWindow == FUSES_AT + 0x1000);
    return fuseBytes + (address - RADIO_REGISTERS - 0x120);
}
static uint32_t readRadioHead(uint32_t offset) { return offset == 0x80 ? chipWindow : offset == 0xBC ? 0x10110003 : 0x442514E4; }
static void writeRadioHead(uint32_t offset, uint32_t value) { if (offset == 0x80) chipWindow = value; }
static int reachRadio(uint64_t memory, uint32_t byteCount) { visible = (uint8_t *)(uintptr_t)memory; assert(!(memory & 0x3FFF)); return 1; }

// MARK: - What is done with it: a step each time the driver sleeps

static uint32_t step, sentCount, cameCount;
static uint64_t stepStart;
static void next(void) { step++; stepStart = now; }
static void joinNetwork(const char *name, const char *password) {
    memset(&chosen, 0, sizeof chosen);
    strcpy(chosen.name, name); strcpy(chosen.password, password);
    wantsChange = 1;
}
static int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime) {
    static uint8_t frame[1514], back[2048];
    now += 1000;
    if (step != 5 && step != 9) assert(now - stepStart < 60000000);
    switch (step) {
    case 0: if (radio.state != X51RadioIdle) break; assert(airReset == 1 && wasReset & 1); wantsScan = 1; next(); break;
    case 1:
        if (wantsScan || isScanning) break;
        assert(radio.foundCount == 2 && strcmp(radio.found[0].name, "Bench") == 0 && radio.found[0].signal == -48 && radio.found[0].channel == 36 && !radio.found[1].isSecret);
        joinNetwork("Bench", "wrong horse"); next(); break;
    case 2: if (radio.error != X51ErrorAccessDenied) break; assert(!linkIsUp); joinNetwork("Bench", "correct horse"); next(); break;
    case 3: if (radio.state == X51RadioJoined) { assert(linkIsUp); wantsLink = 1; next(); } break;
    case 4: if (wantsLink) break; assert(radio.gigahertz == 5 && radio.channel == 40 && radio.width == 80 && radio.megabits == 100 && radio.signal == -48); next(); break;
    case 5:                     // frames of every length, more often around than any ring is long
        while (receiveRadioFrame(back)) {
            uint32_t number; memcpy(&number, back + 14, 4);
            assert(number == cameCount && back[0] == 0x14 && back[6] == 0xAA && back[18] == (uint8_t)number);
            cameCount++;
        }
        while (sentCount < 5000 && toSend->count < 60) {
            memset(frame, (int)(uint8_t)sentCount, sizeof frame); memset(frame, 0xAA, 6); memcpy(frame + 6, "\x14\x98\x77\x01\x02\x03", 6); memcpy(frame + 14, &sentCount, 4);
            sendRadioFrame(frame, 60 + sentCount++ % 1455);
        }
        assert(now - stepStart < 100000000);
        if (cameCount == 5000) { assert(framesSeen == 5000 && !framesLost && flowsOpen == 1); next(); }
        break;
    case 6:                     // the network goes, and the way for frames with it; then it is joined again
        tell(EventLeftByOther, 0, 0, 0, NULL, 0); isJoined = 0; next(); break;
    case 7: if (radio.state == X51RadioJoining && flowsEnded == 1) next(); break;
    case 8: if (radio.state != X51RadioJoined) break; sendRadioFrame(frame, 100); next(); break;
    case 9: if (!receiveRadioFrame(back)) { assert(now - stepStart < 2000000); break; } assert(flowsOpen == 2); next(); break;
    case 10:                    // its program stops
        isStopped = 1; wasReset = 0;
        if (!kindOfChip) { Back note = { .item = { .head = { .kind = KindNoteFromIt }, .note = NOTE_WANTS_SLEEP } }; answer(0, &note); note.item.note = NOTE_HALTED; answer(0, &note); }
        next(); break;
    case 11: if (!wasReset || radio.state != X51RadioJoined || !strstr(said, "its program has stopped")) break; isSilent = 1; next(); break;
    case 12: if (!strstr(said, "it does not answer")) break; next(); break;
    case 13: if (radio.state == X51RadioJoined) longjmp(ended, 1); break;
    default: assert(0);
    }
    return 0;
}

int main(void) {
    arc4random_buf(program, sizeof program);
    static const char burnt[] = "\x80\x02zz\x15\x1C\x08\0\0\0s=B1\0M=RASP V=m m=6.11\0";
    fuseBytes[0] = 0x80; fuseBytes[1] = 2;
    memcpy(fuseBytes, burnt, sizeof burnt - 1);
    fuseBytes[5] = (uint8_t)(sizeof burnt - 1 - 6);
    static struct X51RadioNetwork none;
    for (kindOfChip = 0; kindOfChip < 2; kindOfChip++) {
        said[0] = 0; step = sentCount = cameCount = framesSeen = wasReset = 0; stepStart = now;
        memset(&radio, 0, sizeof radio); wanted = chosen = none; choice = StationIsChosen; joinEnd = nextJoin = 0; tried.channel = 0; hasLink = hasKeys = 0; isReached = 0;
        if (!toSend) { toSend = calloc(1, sizeof *toSend); received = calloc(1, sizeof *received); }
        toSend->count = received->count = 0;
        isStarted = 1; linkIsUp = 0;
        if (!setjmp(ended)) runRadio();
        if (step != 13) puts(said);
        assert(step == 13);
    }
    puts("right");
}
