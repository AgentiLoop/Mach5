// Wi-Fi: the CYW43455 of the Pi 5. The chip has a processor of its own, whose program X51 gives it from
// /System/Firmware; that finds networks, joins them and does all that keeps them secret (WPA2). X51
// tells it what to do and exchanges frames with it.
//
// An M1 Mac's chip is of the same family. It has another program and another way to it (AppleSilicon/RadioRings.c).
//
// One kernel process does everything with the chip. It starts when a program first asks for the Wi-Fi.
#include "Radio.h"

#ifdef HAS_RADIO

#define FIRMWARE_FOLDER "/System/Firmware/"

#ifndef APPLE_SILICON
// Registers of the chip's inside, function 1.
#define INSIDE_WINDOW           0x1000Au    // which 32 KB of the inside are seen below
#define INSIDE_FRAMES           0x1000Du
#define INSIDE_CLOCK            0x1000Eu
#define INSIDE_PULLS            0x1000Fu
#define INSIDE_READ_LEFT        0x1001Bu
#define WINDOW_BYTES            0x8000u
#define WHOLE_WORDS             0x8000u
#define FRAMES_STOP_READING     1u
#define CLOCK_SLOW_FORCED       0x01u
#define CLOCK_FAST_FORCED       0x02u
#define CLOCK_SLOW_WANTED       0x08u
#define CLOCK_FAST_WANTED       0x10u
#define CLOCK_NOT_BY_ITSELF     0x20u
#define CLOCK_SLOW_IS_THERE     0x40u
#define CLOCK_FAST_IS_THERE     0x80u

// The parts of the chip, and what each has to switch it off and on.
#define PARTS_START             0x18000000u
#define PART_SETTINGS           0x408u
#define PART_RESET              0x800u
#define PROCESSOR_HALTS         0x20u
#define PART_COMMON             0x800u
#define PART_PROCESSOR          0x83Eu
#define PART_BUS                0x829u
#define PART_AIR                0x812u
#define PROGRAM_START           0x198000u
#define CHIP_43455              0x4345u
#define BUS_CAUSES              0x20u
#define BUS_WANTED_CAUSES       0x24u
#define BUS_ANSWER              0x40u
#define BUS_VERSION             0x48u
#define BUS_MESSAGE             0x4Cu
#define CAUSE_FLOW              0x20u
#define CAUSE_FRAME             0x40u
#define CAUSE_MESSAGE           0x80u
#define MESSAGE_HALTED          0x10u       // the chip's own program has ended
#define ANSWER_TAKEN            2u
#define ANSWER_AGAIN            1u          // the last frame did not get here whole
#endif

// What goes over function 2 has this in front.
typedef struct __attribute__((packed)) { uint16_t length, notLength; uint8_t number, channel, next, dataPlace, flow, limit, version, unused; } Head;
typedef struct __attribute__((packed)) { uint32_t command, length; uint16_t flags, identifier; uint32_t status; } CommandHead;
enum { ChannelCommands = 0, ChannelEvents = 1, ChannelFrames = 2 };
enum { CommandUp = 2, CommandRate = 12, CommandInfrastructure = 20, CommandAuthentication = 22, CommandJoin = 26, CommandPassiveScan = 49, CommandLeave = 52, CommandSaving = 86, CommandSignal = 127, CommandGet = 262, CommandSet = 263, CommandPassword = 268 };
enum { EventJoined = 0, EventLeft = 5, EventLeftByOther = 6, EventDropped = 11, EventDroppedByOther = 12, EventLink = 16, EventKeys = 46, EventFound = 69 };
#define FRAME_PLACE 16u             // of a frame in what is sent: the head, and four bytes about the frame
#define PACKET_BYTES 2048u

#define QUEUE_LENGTH 64u
typedef struct { uint32_t first, count; struct { uint32_t length; uint8_t bytes[1520]; } frames[QUEUE_LENGTH]; } FrameQueue;
static FrameQueue *toSend, *received;

static struct X51Radio radio;
static struct X51RadioNetwork wanted, chosen;       // the one to be in; no name: none. And the next, if wantsChange
static int isStarted, wantsScan, wantsChange, wantsLink, isScanning;     // the wants fall when they have been seen to
static int hasLink, hasKeys, isListening;
static uint64_t scanEnd, joinEnd, nextJoin;
// Several stations may have the wanted name. Those that are heard are compared, and one is joined by its address.
#define FAST_BAND_MORE 20       // dB: so much stronger one on 5 GHz counts, as it is several times as fast
typedef struct { uint8_t address[6]; uint16_t channel; int strength; } Station;     // channel 0: there is none. The chip's word for it, of 20 MHz
static Station best, tried;             // tried: the one that is joined now, or that refused
static enum { StationIsChosen, StationIsWanted, StationsAreHeard } choice;
static const char radioChannel;             // the process sleeps on this
// Whether the chip is still there: it can stop without a word, and then everything looks as if it were joined.
#define QUIET_SECONDS 10u               // after so long without a packet it is asked something
#define UNANSWERED_SECONDS 25u          // so long frames may go out while none come, before the network is joined anew
static const char *trouble;             // why it has to be started again; NULL: it does not
static uint64_t lastPacket, firstUnanswered, noRoomSince;
static uint8_t ownAddress[6];

#ifndef APPLE_SILICON
static uint32_t failedReads;
static uint32_t common, processorControl, processorMemory, busPart, airControl, programBytes, window;
static uint8_t packet[PACKET_BYTES] __attribute__((aligned(8))), answer[PACKET_BYTES] __attribute__((aligned(8)));
static uint8_t sendNumber, sendLimit, sendFlow;
static uint16_t commandIdentifier;
static int hasAnswer;
#else
static uint32_t joinVersion, scanVersion;   // of what the chip's program is told for that
#endif

#ifndef APPLE_SILICON
// MARK: - The chip's inside

static void setWindow(uint32_t address) {
    address &= ~(WINDOW_BYTES - 1);
    if (address == window) return;
    for (uint32_t index = 0; index < 3; index++) writeRadioByte(RadioInside, INSIDE_WINDOW + index, address >> (8 + 8 * index) & 0xFF);
    window = address;
}

static uint32_t readInside(uint32_t address) {
    uint32_t value = ~0u;
    setWindow(address);
    moveRadioBytes(RadioInside, 0, (address & (WINDOW_BYTES - 1)) | WHOLE_WORDS, 1, &value, 4);
    return value;
}

static int writeInside(uint32_t address, uint32_t value) {
    setWindow(address);
    return moveRadioBytes(RadioInside, 1, (address & (WINDOW_BYTES - 1)) | WHOLE_WORDS, 1, &value, 4);
}

static int moveInside(int isWrite, uint32_t address, void *bytes, uint32_t count) {
    uint8_t *place = bytes;
    while (count) {
        uint32_t portion = WINDOW_BYTES - (address & (WINDOW_BYTES - 1));
        if (portion > count) portion = count;
        setWindow(address);
        int status = moveRadioBytes(RadioInside, isWrite, (address & (WINDOW_BYTES - 1)) | WHOLE_WORDS, 1, place, portion);
        if (status < 0) return status;
        address += portion;
        place += portion;
        count -= portion;
    }
    return 0;
}

// While `during` is in its settings a part is reset, and it goes on with `after`.
static void stopPart(uint32_t part, uint32_t during, uint32_t after) {
    if (!(readInside(part + PART_RESET) & 1)) {
        writeInside(part + PART_SETTINGS, 3 | during);
        readInside(part + PART_SETTINGS);
        writeInside(part + PART_RESET, 1);
        for (uint32_t waited = 0; waited < 20 && !(readInside(part + PART_RESET) & 1); waited++) sleepMilliseconds(1);
    }
    writeInside(part + PART_SETTINGS, 3 | after);
    readInside(part + PART_SETTINGS);
}

static void restartPart(uint32_t part, uint32_t during, uint32_t after) {
    stopPart(part, during, after);
    for (uint32_t waited = 0; waited < 20 && readInside(part + PART_RESET) & 1; waited++) {
        writeInside(part + PART_RESET, 0);
        sleepMilliseconds(1);
    }
    writeInside(part + PART_SETTINGS, 1 | after);
    readInside(part + PART_SETTINGS);
}

static int waitForClock(uint32_t wantedBits) {
    for (uint32_t waited = 0; waited < 500; waited++) {
        int clock = readRadioByte(RadioInside, INSIDE_CLOCK);
        if (clock >= 0 && (uint32_t)clock & wantedBits) return 0;
        sleepMilliseconds(1);
    }
    return -X51ErrorTimedOut;
}

// The chip has a list of its parts: a word with each part's number, and then where its registers are.
static int findParts(void) {
    static uint32_t list[128];
    int status = moveInside(0, readInside(PARTS_START + 0xFC), list, sizeof list);
    uint32_t part = 0;
    for (uint32_t index = 0; status == 0 && index + 1 < 128 && (list[index] & 15) != 15; index++) {
        uint32_t word = list[index], address = word & 0xFFFFF000;
        int isControl = (word & 0xC0) != 0;
        if ((word & 15) == 1 && (list[index + 1] & 15) == 1) { part = word >> 8 & 0xFFF; index++; continue; }
        if ((word & 15) != 5) continue;
        if (part == PART_COMMON && !isControl && !common) common = address;
        if (part == PART_PROCESSOR && isControl && !processorControl) processorControl = address;
        if (part == PART_PROCESSOR && !isControl && !processorMemory) processorMemory = address;
        if (part == PART_BUS && !isControl && !busPart) busPart = address;
        if (part == PART_AIR && isControl && !airControl) airControl = address;
    }
    if (status == 0 && (!common || !processorControl || !processorMemory || !busPart || !airControl)) status = -X51ErrorNotFound;
    return status;
}

static int prepareChip(void) {
    window = ~0u;
    uint32_t identifier = readInside(PARTS_START);
    kernelPrint("Wi-Fi: chip %x\n", identifier);
    if ((identifier & 0xFFFF) != CHIP_43455) return -X51ErrorNotSupported;
    int status = findParts();
    kernelPrint("Wi-Fi: parts %x %x %x %x %x\n", common, processorControl, processorMemory, busPart, airControl);
    if (status < 0) return status;
    restartPart(processorControl, PROCESSOR_HALTS, PROCESSOR_HALTS);
    restartPart(airControl, 12, 4);
    uint32_t banks = readInside(processorMemory + 4);
    programBytes = 0;
    for (uint32_t bank = 0; bank < (banks >> 4 & 15) + (banks & 15); bank++) {
        writeInside(processorMemory + 0x40, bank);
        programBytes += 8192 * ((readInside(processorMemory + 0x44) & 63) + 1);
    }
    writeRadioByte(RadioInside, INSIDE_CLOCK, 0);
    writeRadioByte(RadioInside, INSIDE_CLOCK, CLOCK_NOT_BY_ITSELF | CLOCK_SLOW_WANTED);
    status = waitForClock(CLOCK_SLOW_IS_THERE | CLOCK_FAST_IS_THERE);
    writeRadioByte(RadioInside, INSIDE_CLOCK, CLOCK_NOT_BY_ITSELF | CLOCK_SLOW_FORCED);
    writeRadioByte(RadioInside, INSIDE_PULLS, 0);
    writeInside(common + 0x58, 0);
    writeInside(common + 0x5C, 0);
    return status;
}

#endif

// MARK: - The chip's program

int openRadioFile(const char *name, Location *location, uint32_t *length) {
    char path[64];
    StrataNodeInformation information;
    formatText(path, sizeof path, FIRMWARE_FOLDER "%s", name);
    int status = openVolumeNode(path, location, &information);
    if (status < 0) { kernelPrint("Wi-Fi: %s is missing\n", path); return status; }
    *length = information.size;
    return 0;
}

// Its settings: the lines of a text that say something, one after another with a zero behind each.
static uint32_t condense(uint8_t *text, uint32_t length) {
    uint32_t end = 0;
    for (uint32_t start = 0, next; start < length; start = next) {
        uint32_t stop = start;
        while (stop < length && text[stop] != '\n' && text[stop] != '\r') stop++;
        next = stop + 1;
        if (stop == start || text[start] == '#' || (stop - start > 8 && memcmp(text + start, "macaddr=", 8) == 0)) continue;
        memmove(text + end, text + start, stop - start);
        end += stop - start;
        text[end++] = 0;
    }
    return end;
}

uint32_t prepareRadioSettings(uint8_t *buffer, uint32_t length, const uint8_t address[6]) {
    uint32_t count = condense(buffer, length);
    memcpy(buffer + count, "macaddr=", 8);
    count += 8;
    for (int index = 0; index < 6; index++) {
        buffer[count++] = (uint8_t)"0123456789abcdef"[address[index] >> 4];
        buffer[count++] = (uint8_t)"0123456789abcdef"[address[index] & 15];
        buffer[count++] = index < 5 ? ':' : 0;
    }
    buffer[count++] = 0;
    while (count & 3) buffer[count++] = 0;
    // They are at the very end of its memory, and behind them how many words they are, twice.
    *(uint32_t *)(buffer + count) = (count / 4 & 0xFFFF) | ~(count / 4) << 16;
    return count + 4;
}

#ifndef APPLE_SILICON
static int loadProgram(void) {
    enum { Portion = 32768, SettingsLimit = 8192 };
    Location location;
    uint32_t length, firstWord = 0;
    uint8_t *buffer = allocatePageRow(2 * Portion / PAGE_SIZE), *check = buffer + Portion;
    if (!buffer) return -X51ErrorOutOfMemory;
    int status = openRadioFile("Radio", &location, &length);
    if (status == 0) {
        for (uint32_t offset = 0; offset < length && status >= 0; offset += Portion) {
            uint32_t count = length - offset < Portion ? length - offset : Portion;
            memset(buffer, 0, Portion);
            status = readVolumeNode(location, offset, buffer, count);
            count = (count + 3) & ~3u;
            if (offset == 0) firstWord = *(uint32_t *)buffer;
            if (status >= 0) status = moveInside(1, PROGRAM_START + offset, buffer, count);
            if (status >= 0) status = moveInside(0, PROGRAM_START + offset, check, count);
            if (status >= 0 && memcmp(buffer, check, count) != 0) { kernelPrint("Wi-Fi: the chip did not keep its program at %x\n", (unsigned)offset); status = -X51ErrorDamaged; }
            sleepMilliseconds(1);
        }
        releaseNode(location);
    }
    if (status >= 0) status = openRadioFile("RadioSettings", &location, &length);
    if (status == 0) {
        memset(buffer, 0, Portion);
        status = length > SettingsLimit ? -X51ErrorFileTooLarge : readVolumeNode(location, 0, buffer, length);
        releaseNode(location);
    }
    if (status >= 0) {
        uint32_t count = prepareRadioSettings(buffer, length, ownAddress);
        status = moveInside(1, PROGRAM_START + programBytes - count, buffer, count);
    }
    releasePageRow(buffer, 2 * Portion / PAGE_SIZE);
    if (status < 0) return status;
    writeInside(busPart + BUS_CAUSES, ~0u);
    status = writeInside(0, firstWord);         // where its processor begins
    restartPart(processorControl, PROCESSOR_HALTS, 0);
    return status;
}

static int startProgram(void) {
    writeRadioByte(RadioInside, INSIDE_CLOCK, 0);
    sleepMilliseconds(1);
    writeRadioByte(RadioInside, INSIDE_CLOCK, CLOCK_FAST_WANTED);
    int status = waitForClock(CLOCK_FAST_IS_THERE);
    if (status < 0) { kernelPrint("Wi-Fi: the chip's program does not start\n"); return status; }
    writeRadioByte(RadioInside, INSIDE_CLOCK, CLOCK_FAST_WANTED | CLOCK_FAST_FORCED);
    sleepMilliseconds(10);
    writeInside(busPart + BUS_VERSION, 4u << 16);
    writeInside(busPart + BUS_WANTED_CAUSES, CAUSE_FRAME | CAUSE_MESSAGE | CAUSE_FLOW);
    writeRadioByte(RadioBus, 2, 1u << RadioInside | 1u << RadioFrames);
    for (uint32_t waited = 0; waited < 300; waited++) {
        int ready = readRadioByte(RadioBus, 3);
        if (ready >= 0 && ready & 1 << RadioFrames) return writeRadioByte(RadioBus, 4, 1u | 1u << RadioInside | 1u << RadioFrames);
        sleepMilliseconds(10);
    }
    kernelPrint("Wi-Fi: the chip's program takes no frames\n");
    return -X51ErrorTimedOut;
}

#endif

// MARK: - What comes from the chip

static uint32_t bigWord(const uint8_t *bytes) { return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3]; }

static void showLink(void) {
    int isIn = hasLink && (hasKeys || !wanted.password[0]);
    if (isIn == (radio.state == X51RadioJoined)) return;
    radio.state = isIn ? X51RadioJoined : wanted.name[0] ? X51RadioJoining : X51RadioIdle;
    if (isIn) { radio.error = 0; joinEnd = 0; tried.channel = 0; }
    else nextJoin = readTimeBase() + ticksFromMilliseconds(2000);
    kernelPrint(isIn ? "Wi-Fi: joined %s\n" : "Wi-Fi: lost %s\n", radio.name);
    linkHasChanged(LinkRadio, isIn);
#ifdef APPLE_SILICON
    if (!isIn) { toSend->count = 0; closeRadioWay(); }
#endif
    notifyStream(&radio);
}

static void failToJoin(int error) {
    if (radio.state != X51RadioJoining || !joinEnd) return;
    radio.error = (uint32_t)-error;
    joinEnd = 0;
    int hasOthers = tried.channel && error != -X51ErrorAccessDenied;
    if (!hasOthers) tried.channel = 0;
    nextJoin = readTimeBase() + (uint64_t)(hasOthers ? 1 : 10) * timeBaseHertz;     // the network may come back
    notifyStream(&radio);
}

// A network that was heard. Several stations may have the same: the strongest counts.
static void takeFound(const uint8_t *found, uint32_t length) {
    if (length < 128 || !found[18] || found[18] > X51_LONGEST_RADIO_NAME) return;
    struct X51RadioFound entry;
    memset(&entry, 0, sizeof entry);
    memcpy(entry.name, found + 19, found[18]);
    if (!entry.name[0]) return;
    entry.signal = (int16_t)(found[78] | found[79] << 8);
    entry.channel = found[88] ? found[88] : found[72];
    entry.isSecret = found[16] >> 4 & 1;
    int isFast = found[73] >> 6 != 0, strength = entry.signal + (isFast ? FAST_BAND_MORE : 0);
    if (strcmp(entry.name, wanted.name) == 0 && (!best.channel || strength > best.strength) && !(tried.channel && memcmp(tried.address, found + 8, 6) == 0)) {
        memcpy(best.address, found + 8, 6);
        best.channel = (uint16_t)(entry.channel | 2u << 11 | (isFast ? 3u << 14 : 0));
        best.strength = strength;
    }
    uint32_t place = 0;
    while (place < radio.foundCount && strcmp(radio.found[place].name, entry.name) != 0) place++;
    if (place == X51_RADIO_FOUND_LIMIT || (place < radio.foundCount && radio.found[place].signal >= entry.signal)) return;
    radio.found[place] = entry;
    if (place == radio.foundCount) radio.foundCount++;
}

void takeRadioEvent(const uint8_t *event, uint32_t length) {
    if (length < 72 || event[12] != 0x88 || event[13] != 0x6C) return;
    event += 24;                    // the Ethernet head, and Broadcom's
    uint32_t flags = event[2] << 8 | event[3], kind = bigWord(event + 4), status = bigWord(event + 8), reason = bigWord(event + 12);
    switch (kind) {
    case EventJoined: if (status) failToJoin(status == 3 ? -X51ErrorNotFound : -X51ErrorRefused); break;
    case EventLink:
        hasLink = flags & 1;
        if (!hasLink) hasKeys = 0;
        showLink();
        break;
    case EventKeys:
        if (status == 6 && !reason) { hasKeys = 1; showLink(); }
        else if (reason == 14 || reason == 15) failToJoin(-X51ErrorAccessDenied);       // the other end did not accept the password
        break;
    case EventLeft: case EventLeftByOther: case EventDropped: case EventDroppedByOther:
        hasLink = hasKeys = 0;
        showLink();
        break;
    case EventFound:
        if (status == 8 && length >= 72 + 12) takeFound(event + 48 + 12, length - 72 - 12);
        else if (isScanning) { isScanning = 0; notifyStream(&radio); }
        break;
    default: break;
    }
}

int hasRoomForRadioFrame(void) { return received->count < QUEUE_LENGTH; }
void takeRadioFrame(const uint8_t *frame, uint32_t length) {
    if (length < 14 || length > sizeof received->frames[0].bytes || received->count == QUEUE_LENGTH) return;
    uint32_t place = (received->first + received->count++) % QUEUE_LENGTH;
    received->frames[place].length = length;
    memcpy(received->frames[place].bytes, frame, length);
    firstUnanswered = 0;
    if (isListening) { isListening = 0; framesHaveArrived(); }
}

#ifndef APPLE_SILICON
// One packet. 0: there was none.
static int takePacket(void) {
    Head *head = (Head *)packet;
    int isRead = moveRadioBytes(RadioFrames, 0, 0, 0, packet, sizeof *head) >= 0;
    if (isRead && !head->length) return 0;
    uint32_t length = head->length;
    if (!isRead || (head->length ^ head->notLength) != 0xFFFF || length < sizeof *head || length > PACKET_BYTES
        || (length > sizeof *head && moveRadioBytes(RadioFrames, 0, 0, 0, packet + sizeof *head, (length - sizeof *head + 3) & ~3u) < 0)) {
        writeRadioByte(RadioInside, INSIDE_FRAMES, FRAMES_STOP_READING);
        for (uint32_t tries = 0; tries < 1000 && (readRadioByte(RadioInside, INSIDE_READ_LEFT) > 0 || readRadioByte(RadioInside, INSIDE_READ_LEFT + 1) > 0); tries++) {}
        writeInside(busPart + BUS_ANSWER, ANSWER_AGAIN);
        if (++failedReads == 1 || failedReads % 100 == 0) kernelPrint("Wi-Fi: a packet did not get here whole, %u by now\n", (unsigned)failedReads);
        return 1;
    }
    lastPacket = readTimeBase();
    sendLimit = head->limit;
    sendFlow = head->flow;
    uint32_t place = head->dataPlace, channel = head->channel & 15;
    if (channel == ChannelCommands) {
        const CommandHead *command = (const CommandHead *)(packet + place);
        if (place + sizeof *command <= length && command->identifier == commandIdentifier) { memset(answer, 0, sizeof answer); memcpy(answer, command, length - place); hasAnswer = 1; }
        return 1;
    }
    if (place + 4 > length) return 1;
    place += 4 + packet[place + 3] * 4u;
    if (place >= length) return 1;
    if (channel == ChannelEvents) takeRadioEvent(packet + place, length - place);
    if (channel == ChannelFrames) takeRadioFrame(packet + place, length - place);
    return 1;
}

static int takePackets(void) {
    int pending = readRadioByte(RadioBus, 5), count = 0;
    if (pending <= 0) return 0;
    uint32_t causes = readInside(busPart + BUS_CAUSES);
    writeInside(busPart + BUS_CAUSES, causes);
    if (causes & CAUSE_MESSAGE) {
        uint32_t message = readInside(busPart + BUS_MESSAGE);
        writeInside(busPart + BUS_ANSWER, ANSWER_TAKEN);
        if (message & MESSAGE_HALTED) trouble = "its program has stopped";
    }
    while (count < 64 && takePacket()) count++;
    return count;
}
#else
static int takePackets(void) {
    int count = takeRadioPackets();
    if (count) lastPacket = readTimeBase();
    const char *what = radioTrouble();
    if (what) trouble = what;
    return count;
}
#endif

// MARK: - What it is told

#ifndef APPLE_SILICON
static int sendPacket(uint8_t *bytes, uint32_t length, uint32_t channel, uint32_t dataPlace) {
    *(Head *)bytes = (Head){ (uint16_t)length, (uint16_t)~length, sendNumber, (uint8_t)channel, 0, (uint8_t)dataPlace, 0, 0, 0, 0 };
    int status = moveRadioBytes(RadioFrames, 1, 0, 0, bytes, (length + 3) & ~3u);
    if (status == 0) sendNumber++;
    return status;
}

// `length` bytes for the command; the first `answerLength` of its answer take their place.
static int runCommand(uint32_t command, int isSetting, const char *name, const void *data, uint32_t length, void *result, uint32_t resultLength) {
    static uint8_t message[PACKET_BYTES] __attribute__((aligned(8)));
    CommandHead *head = (CommandHead *)(message + sizeof(Head));
    uint8_t *place = (uint8_t *)(head + 1);
    uint32_t nameLength = name ? (uint32_t)strlen(name) + 1 : 0, whole = nameLength + length > resultLength ? nameLength + length : resultLength;
    if (sizeof(Head) + sizeof *head + whole > sizeof message) return -X51ErrorMessageTooLong;
    memset(message, 0, sizeof message);
    *head = (CommandHead){ command, whole, isSetting ? 2 : 0, ++commandIdentifier, 0 };
    if (nameLength) memcpy(place, name, nameLength);
    if (length) memcpy(place + nameLength, data, length);
    hasAnswer = 0;
    int status = sendPacket(message, sizeof(Head) + sizeof *head + whole, ChannelCommands, sizeof(Head));
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(3000);
    while (status == 0 && !hasAnswer) {
        if (takePackets() == 0) sleepMilliseconds(1);
        if (readTimeBase() > limit) status = -X51ErrorTimedOut;
    }
    if (status == 0 && ((CommandHead *)answer)->status) status = -X51ErrorInvalid;
    if (status < 0) kernelPrint("Wi-Fi: command %u %s: error %d, %x\n", (unsigned)command, name ? name : "", -status, hasAnswer ? (unsigned)((CommandHead *)answer)->status : 0);
    else if (resultLength) memcpy(result, answer + sizeof(CommandHead), resultLength);
    return status;
}
#else
static int runCommand(uint32_t command, int isSetting, const char *name, const void *data, uint32_t length, void *result, uint32_t resultLength) {
    static uint8_t message[PACKET_BYTES];
    uint32_t nameLength = name ? (uint32_t)strlen(name) + 1 : 0, whole = nameLength + length > resultLength ? nameLength + length : resultLength;
    int error = 0;
    (void)isSetting;                    // the command says so
    if (whole > sizeof message) return -X51ErrorMessageTooLong;
    memset(message, 0, whole);
    if (nameLength) memcpy(message, name, nameLength);
    if (length) memcpy(message + nameLength, data, length);
    int status = beginRadioCommand(command, message, whole);
    memset(message, 0, whole);          // it may have been the password
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(3000);
    while (status == 0 && !radioHasAnswered()) {
        if (takePackets() == 0) sleepMilliseconds(1);
        if (trouble) status = -X51ErrorDevice;
        else if (readTimeBase() > limit) status = -X51ErrorTimedOut;
    }
    if (status == 0 && (error = endRadioCommand(result, resultLength)) != 0) status = -X51ErrorInvalid;
    if (status < 0) kernelPrint("Wi-Fi: command %u %s: error %d, %d\n", (unsigned)command, name ? name : "", -status, error);
    return status;
}
#endif
static int setNumber(uint32_t command, uint32_t value) { return runCommand(command, 1, NULL, &value, 4, NULL, 0); }
static int setNamed(const char *name, uint32_t value) { return runCommand(CommandSet, 1, name, &value, 4, NULL, 0); }

// Which channels may be used how, for this chip's program, and other tables of its: from a file, or `length` bytes.
static int loadTable(const char *command, const char *file, const uint8_t *bytes, uint32_t length) {
    enum { Portion = 1400 };
    struct __attribute__((packed)) { uint16_t flags, kind; uint32_t length, check; uint8_t bytes[Portion]; } *part = kernelAllocate(sizeof *part);
    Location location;
    if (!part) return -X51ErrorOutOfMemory;
    int status = file ? openRadioFile(file, &location, &length) : 0;
    if (status == 0) {
        for (uint32_t offset = 0; offset < length && status >= 0; offset += Portion) {
            uint32_t count = length - offset < Portion ? length - offset : Portion;
            memset(part, 0, sizeof *part);
            if (file) status = readVolumeNode(location, offset, part->bytes, count); else memcpy(part->bytes, bytes + offset, count);
            part->flags = 0x1000 | (offset == 0 ? 2 : 0) | (offset + count == length ? 4 : 0);
            part->kind = 2;
            part->length = (count + 7) & ~7u;
            if (status >= 0) status = runCommand(CommandSet, 1, command, part, 12 + part->length, NULL, 0);
        }
        if (file) releaseNode(location);
    }
    kernelRelease(part, sizeof *part);
    return status;
}

#ifdef APPLE_SILICON
// Apple's program has its tables under the board's name, and what was measured of this one Mac is in the device tree.
static int loadTables(void) {
    char name[32];
    uint8_t version[16] = { 0 };
    uint32_t length;
    const char *board = readDeviceTree("arm-io/wlan", "module-instance", &length);
    int status = runCommand(CommandSet, 1, "cur_etheraddr", ownAddress, 6, NULL, 0);
    if (status < 0) return status;
    formatText(name, sizeof name, "%s.clmb", board);
    status = loadTable("clmload", name, NULL, 0);
    if (status < 0) return status;
    formatText(name, sizeof name, "%s.txcb", board);
    status = loadTable("txcapload", name, NULL, 0);
    if (status < 0) return status;
    const uint8_t *measured = readDeviceTree("arm-io/wlan", "wifi-calibration-msf", &length);
    if (measured && length) loadTable("calload", NULL, measured, length);
    // How it wants to be told what to look for and what to join. An older one does not know of versions.
    scanVersion = runCommand(CommandGet, 0, "scan_ver", NULL, 0, version, 6) == 0 ? version[4] : 1;
    if (runCommand(CommandGet, 0, "join_ver", NULL, 0, version, 8) == 0) joinVersion = version[4];
    else {
        joinVersion = 0;
        if (runCommand(CommandGet, 0, "wlc_ver", NULL, 0, version, 16) == 0) joinVersion = version[12] >= 17 || (version[12] == 16 && version[14] >= 1) || (version[12] == 14 && (version[14] == 2 || version[14] == 4));
    }
    kernelPrint("Wi-Fi: versions %u to look and %u to join\n", (unsigned)scanVersion, (unsigned)joinVersion);
    return scanVersion <= 3 && joinVersion <= 1 ? 0 : -X51ErrorNotSupported;
}
#endif

static int setUp(void) {
    char version[128];
    uint8_t events[16];
#ifdef APPLE_SILICON
    int status = loadTables();
#else
    int status = loadTable("clmload", "RadioChannels", NULL, 0);
#endif
    if (status >= 0) status = runCommand(CommandGet, 0, "cur_etheraddr", NULL, 0, ownAddress, 6);
    if (status < 0) return status;
    if (runCommand(CommandGet, 0, "ver", NULL, 0, version, sizeof version) == 0) {
        version[sizeof version - 1] = 0;
        for (char *end = version; *end; end++) if (*end == '\n') *end = 0;
        kernelPrint("Wi-Fi: %s\n", version);
    }
    memset(events, 0, sizeof events);
    static const uint8_t wantedEvents[] = { EventJoined, EventLeft, EventLeftByOther, EventDropped, EventDroppedByOther, EventLink, EventKeys, EventFound };
    for (uint32_t index = 0; index < sizeof wantedEvents; index++) events[wantedEvents[index] / 8] |= (uint8_t)(1u << wantedEvents[index] % 8);
#ifndef APPLE_SILICON
    setNamed("bus:txglom", 0);
#endif
    setNamed("roam_off", 1);        // X51 joins again itself
    // Where the chip chooses a station itself: first that, then what the strength is by itself; each a kind, the length of what follows, and that.
    static const uint8_t preferences[] = { 4, 2, FAST_BAND_MORE, 1, 1, 2, 0, 0 };
    runCommand(CommandSet, 1, "join_pref", preferences, sizeof preferences, NULL, 0);
    status = runCommand(CommandSet, 1, "event_msgs", events, sizeof events, NULL, 0);
    if (status == 0) status = setNumber(CommandUp, 0);
    if (status == 0) status = setNumber(CommandInfrastructure, 1);
    setNumber(CommandSaving, 0);
    return status;
}

// How it is joined. The chip's word for a channel: the band in the two highest bits, then three for the width and three for
// which 20 MHz of it are the channel's own, and the number of its middle.
static void readLink(void) {
    uint32_t channel = 0, rate = 0;
    int32_t signal[3] = { 0 };
    radio.channel = 0;
    if (radio.state != X51RadioJoined || runCommand(CommandGet, 0, "chanspec", NULL, 0, &channel, 4) < 0) return;
    uint32_t width = channel >> 11 & 7, middle = channel & 0xFF;
    if (width < 2 || width > 4) return;
    radio.gigahertz = channel >> 14 & 3 ? 5 : 2;
    radio.width = 20u << (width - 2);
    radio.megabits = runCommand(CommandRate, 0, NULL, NULL, 0, &rate, 4) == 0 ? rate / 2 : 0;
    radio.signal = runCommand(CommandSignal, 0, NULL, signal, sizeof signal, signal, sizeof signal) == 0 ? signal[0] : 0;
    radio.channel = middle + 2 - radio.width / 10 + 4 * (channel >> 8 & 7);
}

static void startScan(void) {
    struct __attribute__((packed)) {
        uint32_t version; uint16_t action, identifier; uint32_t nameLength; uint8_t name[32], station[6], kind, way;
        int32_t probes, activeTime, passiveTime, homeTime; uint32_t channels;
    } scan = { 1, 1, 0x5151, 0, { 0 }, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 2, 0, -1, -1, -1, -1, 0 };
    radio.foundCount = 0;
    setNumber(CommandPassiveScan, 0);
    isScanning = 1;             // it may be over before the command is
    scanEnd = readTimeBase() + (uint64_t)12 * timeBaseHertz;
#ifdef APPLE_SILICON
    if (scanVersion >= 2) {
        struct __attribute__((packed)) {
            uint32_t version; uint16_t action, identifier, ownVersion, length; uint32_t nameLength; uint8_t name[32], station[6], kind, nameKind;
            uint32_t way; int32_t probes, activeTime, passiveTime, homeTime; uint32_t channels;
        } newer = { scanVersion, 1, 0x5151, (uint16_t)scanVersion, sizeof newer - 8, 0, { 0 }, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 2, 0, 0, -1, -1, -1, -1, 0 };
        if (runCommand(CommandSet, 1, "escan", &newer, sizeof newer, NULL, 0) < 0) isScanning = 0;
        return;
    }
#endif
    if (runCommand(CommandSet, 1, "escan", &scan, sizeof scan, NULL, 0) < 0) isScanning = 0;
}

static void join(void) {
    // Without a station of its own to join the chip looks for one, for 80 milliseconds on each channel: in less it did not hear all.
    struct {
        uint32_t length; char name[32];
        uint8_t kind, unused[3]; int32_t probes, activeTime, passiveTime, homeTime;
        uint8_t station[6]; uint16_t alsoUnused; uint32_t channelCount; uint16_t channels[2];
    } name = { (uint32_t)strlen(wanted.name), { 0 }, 0, { 0 }, 4, 80, 120, -1, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, 0, 0, { 0 } };
    struct { uint16_t length, isPassword; char bytes[128]; } password = { (uint16_t)strlen(wanted.password), 1, { 0 } };
    int isSecret = password.length != 0, status;
    memcpy(name.name, wanted.name, name.length);
    tried = best;
    if (best.channel) { memcpy(name.station, best.address, 6); name.channelCount = 1; name.channels[0] = best.channel; }
    memcpy(password.bytes, wanted.password, password.length);
    hasLink = hasKeys = 0;
    joinEnd = readTimeBase() + (uint64_t)(best.channel ? 8 : 20) * timeBaseHertz;
    status = setNamed("wsec", isSecret ? 4 : 0);                // AES
    if (status == 0) status = setNamed("sup_wpa", (uint32_t)isSecret);  // the chip does WPA's part itself
    sleepMilliseconds(2);
    if (status == 0 && isSecret) status = runCommand(CommandPassword, 1, NULL, &password, sizeof password, NULL, 0);
    if (status == 0) status = setNumber(CommandAuthentication, 0);
    if (status == 0) status = setNamed("wpa_auth", isSecret ? 0x80 : 0);    // WPA2, by password
#ifdef APPLE_SILICON
    if (status == 0 && joinVersion == 1) {
        struct {
            uint16_t version, unused; uint8_t start[56];
            uint16_t stationVersion, flags; uint8_t station[6]; uint16_t alsoUnused; uint32_t channelCount; uint16_t channels[2];
        } newer = { .version = 1, .stationVersion = 1, .channelCount = name.channelCount, .channels = { name.channels[0] } };
        memcpy(newer.start, &name, sizeof newer.start);
        memcpy(newer.station, name.station, 6);
        status = runCommand(CommandSet, 1, "join", &newer, sizeof newer, NULL, 0);
    } else
#endif
    if (status == 0) status = runCommand(CommandSet, 1, "join", &name, sizeof name, NULL, 0);
    if (status < 0 && status != -X51ErrorTimedOut) status = runCommand(CommandJoin, 1, NULL, &name, 4 + sizeof name.name, NULL, 0);     // a program that does not know that
    memset(&password, 0, sizeof password);
    if (status < 0) failToJoin(status);
}

// MARK: - The process

#ifdef APPLE_SILICON
static int isReadyToSend(void) { return radioTakesFrames(toSend->frames[toSend->first].bytes); }

static void sendFrames(void) {
    while (toSend->count && isReadyToSend()) {
        sendFrameToRadio(toSend->frames[toSend->first].bytes, toSend->frames[toSend->first].length);
        toSend->first = (toSend->first + 1) % QUEUE_LENGTH;
        toSend->count--;
        if (!firstUnanswered) firstUnanswered = readTimeBase();
    }
}
#else
static int isReadyToSend(void) { return (uint8_t)(sendLimit - sendNumber) - 1u < 0x7F && !(sendFlow & 1 << ChannelFrames); }

static void sendFrames(void) {
    static uint8_t message[PACKET_BYTES] __attribute__((aligned(8)));
    while (toSend->count && isReadyToSend()) {
        uint32_t length = toSend->frames[toSend->first].length;
        *(uint32_t *)(message + sizeof(Head)) = 0x20;
        memcpy(message + FRAME_PLACE, toSend->frames[toSend->first].bytes, length);
        toSend->first = (toSend->first + 1) % QUEUE_LENGTH;
        toSend->count--;
        if (sendPacket(message, FRAME_PLACE + length, ChannelFrames, sizeof(Head)) < 0) return;
        if (!firstUnanswered) firstUnanswered = readTimeBase();
    }
}
#endif

static void giveUpRadio(int error) {
    kernelPrint("Wi-Fi: does not start: error %d\n", -error);
    radio.state = X51RadioFailed;
    radio.error = (uint32_t)-error;
    notifyStream(&radio);
    endKernelProcess();
}

static void changeNetwork(void) {
    if (hasLink) setNumber(CommandLeave, 0);
    wanted.name[0] = wanted.password[0] = 0;
    hasLink = hasKeys = 0;
    showLink();
    wanted = chosen;
    memcpy(radio.name, wanted.name, sizeof radio.name);
    radio.state = wanted.name[0] ? X51RadioJoining : X51RadioIdle;
    radio.error = 0;
    joinEnd = nextJoin = 0;
    tried.channel = 0;
    choice = wanted.name[0] ? StationIsWanted : StationIsChosen;
    wantsChange = 0;
    notifyStream(&radio);
}

static int startChip(void) {
#ifdef APPLE_SILICON
    int status = startRadioRings(ownAddress);
#else
    sendNumber = sendLimit = sendFlow = 0;
    int status = startRadioBus();
    if (status == 0) status = prepareChip();
    if (status == 0) status = loadProgram();
    if (status == 0) status = startProgram();
#endif
    if (status == 0) status = setUp();
    lastPacket = readTimeBase();
    firstUnanswered = noRoomSince = 0;
    return status;
}

// Finds out whether the chip still does its work.
static void lookAfterChip(uint64_t now) {
    uint32_t word;
    if (!toSend->count || isReadyToSend()) noRoomSince = 0; else if (!noRoomSince) noRoomSince = now;
    if (noRoomSince && now - noRoomSince > (uint64_t)QUIET_SECONDS * timeBaseHertz) trouble = "it takes no frames";
    if (!trouble && now - lastPacket > (uint64_t)QUIET_SECONDS * timeBaseHertz) {
        for (int attempt = 0; attempt < 2 && now - lastPacket > (uint64_t)QUIET_SECONDS * timeBaseHertz; attempt++) { runCommand(CommandGet, 0, "chanspec", NULL, 0, &word, 4); now = readTimeBase(); }      // its answer is later than what was the time before
        if (now - lastPacket > (uint64_t)QUIET_SECONDS * timeBaseHertz) trouble = "it does not answer";
    }
    if (trouble || radio.state != X51RadioJoined || !firstUnanswered || now < firstUnanswered || now - firstUnanswered < (uint64_t)UNANSWERED_SECONDS * timeBaseHertz) return;
    kernelPrint("Wi-Fi: nothing comes from %s any more\n", radio.name);
    setNumber(CommandLeave, 0);
    hasLink = hasKeys = 0;
    firstUnanswered = 0;
    showLink();
}

static void startChipAgain(void) {
    kernelPrint("Wi-Fi: the chip is started again: %s\n", trouble);
    trouble = NULL;
    hasLink = hasKeys = isScanning = 0;
    joinEnd = 0;
    toSend->count = 0;
    choice = StationIsChosen;
    showLink();
    if (startChip() < 0) { trouble = "it did not start"; sleepMilliseconds(10000); return; }
    if (wanted.name[0]) nextJoin = readTimeBase();
}

static void runRadio(void) {
#ifdef APPLE_SILICON
    readRadioOwnAddress(ownAddress);
#else
    readCableAddress(ownAddress);
    ownAddress[5]++;                // the next is the Wi-Fi's on a Pi
#endif
    int status = startChip();
    if (status < 0) giveUpRadio(status);
    radio.state = X51RadioIdle;
    notifyStream(&radio);
    for (uint32_t quiet = 0;;) {
        int count = takePackets();
        uint64_t now = readTimeBase();
        if (toSend->count) { sendFrames(); quiet = 0; }
        if (count) quiet = 0; else quiet++;
        lookAfterChip(now);
        if (trouble) { startChipAgain(); continue; }
        if (wantsChange) changeNetwork();
        if (wantsLink) { readLink(); wantsLink = 0; notifyStream(&radio); }
        if (wantsScan) { startScan(); wantsScan = 0; if (!isScanning) notifyStream(&radio); }
        if (isScanning && now > scanEnd) { isScanning = 0; notifyStream(&radio); }
        if (joinEnd && now > joinEnd) failToJoin(-X51ErrorTimedOut);
        if (radio.state == X51RadioJoining && !joinEnd && nextJoin && now > nextJoin) { nextJoin = 0; choice = StationIsWanted; }
        if (choice == StationIsWanted && !isScanning) { best.channel = 0; choice = StationsAreHeard; startScan(); }
        else if (choice == StationsAreHeard && !isScanning) { choice = StationIsChosen; join(); }
        if (!count) sleepOn(&radioChannel, 0, readTimeBase() + ticksFromMilliseconds(quiet < 100 ? 1 : 5));
        else yieldProcessor(RescheduleTurnIsOver);
    }
}

// MARK: - For the rest of the kernel

void readRadioAddress(uint8_t address[6]) { memcpy(address, ownAddress, 6); }

void sendRadioFrame(const uint8_t *frame, uint32_t length) {
    if (radio.state != X51RadioJoined || toSend->count == QUEUE_LENGTH || length > sizeof toSend->frames[0].bytes) return;
    uint32_t place = (toSend->first + toSend->count++) % QUEUE_LENGTH;
    toSend->frames[place].length = length;
    memcpy(toSend->frames[place].bytes, frame, length);
    wakeSleepers(&radioChannel);
}

uint32_t receiveRadioFrame(uint8_t *frame) {
    if (!received || !received->count) return 0;
    uint32_t length = received->frames[received->first].length;
    memcpy(frame, received->frames[received->first].bytes, length);
    received->first = (received->first + 1) % QUEUE_LENGTH;
    received->count--;
    return length;
}

void listenForRadioFrames(void) {
    isListening = 1;
    if (received && received->count) { isListening = 0; framesHaveArrived(); }
}

static int startRadio(void) {
    if (isStarted) return radio.state == X51RadioFailed ? -(int)radio.error : 0;
    uint32_t pages = (uint32_t)((sizeof(FrameQueue) + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!toSend) toSend = allocatePageRow(pages);
    if (!received) received = allocatePageRow(pages);
    if (!toSend || !received) return -X51ErrorOutOfMemory;
    isStarted = 1;
    radio.state = X51RadioStarting;
    startKernelProcess("Wi-Fi", runRadio);
    return 0;
}

// Until the radio's process has done what was asked, or cannot.
static int waitForRadio(const int *isWanted, const int *isUnderWay) {
    uint64_t limit = readTimeBase() + (uint64_t)30 * timeBaseHertz;
    wakeSleepers(&radioChannel);
    while (*isWanted || *isUnderWay) {
        if (radio.state == X51RadioFailed) return -(int)radio.error;
        int status = sleepOn(&radio, 1, limit);
        if (status < 0) return status;
        if (status == 1) return -X51ErrorTimedOut;
    }
    return 0;
}

int controlRadio(uint32_t operation, uintptr_t address) {
    static const int nothing;
    struct X51RadioNetwork next;
#ifdef APPLE_SILICON
    if (!readRadioOwnAddress(ownAddress)) return -X51ErrorNotSupported;
#endif
    if (operation == X51NetworkGetRadio) {
        if (radio.state == X51RadioJoined) { wantsLink = 1; waitForRadio(&wantsLink, &nothing); }
        else radio.channel = 0;
        return copyToUser(address, &radio, sizeof radio);
    }
    if (operation == X51NetworkLeaveRadio && !isStarted) return 0;
    memset(&next, 0, sizeof next);
    if (operation == X51NetworkJoinRadio) {
        int status = copyFromUser(&next, address, sizeof next);
        if (status < 0) return status;
        next.name[X51_LONGEST_RADIO_NAME] = next.password[X51_LONGEST_RADIO_PASSWORD] = 0;
        uint32_t length = (uint32_t)strlen(next.password);
        if (!next.name[0] || (length && length < 8)) return -X51ErrorInvalid;
    }
    int status = startRadio();
    if (status < 0) return status;
    if (operation == X51NetworkScanRadio) {
        wantsScan = 1;
        return waitForRadio(&wantsScan, &isScanning);
    }
    chosen = next;                  // or none, to leave
    wantsChange = 1;
    return waitForRadio(&wantsChange, &nothing);
}

#endif
