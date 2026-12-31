// The way to the Wi-Fi's chip of an M1 Mac, a BCM4378 on PCI Express. X51 gives its processor Apple's program for it, and then
// they talk over rings in memory both see: what X51 asks, room for frames that come, answers, frames that were sent and frames
// that came; and one more, made for each network, with the frames to send. Radio.c is the rest of the driver, and what of it the
// Pi's chip has too.
//
// Where registers are and what goes over the rings is known from Broadcom's own driver in Linux (brcmfmac; ISC licence).
#include "Radio.h"

#define CHIP_4378               0x4378u
#define PROGRAM_START           0x352000u
#define PARTS_START             0x18000000u

// In the head every PCI device has, the maker's own.
#define HEAD_WINDOW             0x80u           // which 4 KB of the chip's inside are at the start of its registers
#define HEAD_LINK               0xBCu
#define LINK_RESTS              3u
#define WINDOW_BYTES            0x1000u

// The parts of the chip, and what each has to switch it off and on.
#define PART_COMMON             0x800u
#define PART_AIR                0x812u
#define PART_LINK               0x83Cu
#define PART_PROCESSOR          0x83Eu
#define PART_FUSES              0x840u
#define PART_SETTINGS           0x408u
#define PART_RESET              0x800u
#define PROCESSOR_HALTS         0x20u
#define AIR_LIMIT               4u
#define COMMON_CAUSES           0x20u
#define COMMON_WATCHDOG         0x80u
#define WATCHDOG_KINDS          0xF0000000u
#define WATCHDOG_THIS           0x10000000u
#define WATCHDOG_EVERYBODY      0x80000000u
#define FUSES_PLACE             0x1120u
#define FUSES_BYTES             0x2E0u

// The link's part is always there, behind the window.
#define LINK_PART               (RADIO_REGISTERS + 0x2000)
#define LINK_HEAD_PLACE         (LINK_PART + 0x120)
#define LINK_HEAD_VALUE         (LINK_PART + 0x124)
#define LINK_BELL               (LINK_PART + (hasNewBells ? 0xA20 : 0x140))
#define LINK_READY_BELL         (LINK_PART + (hasNewBells ? 0xA24 : 0x144))
#define LINK_CAUSES             (LINK_PART + (linkRevision >= 64 ? 0xC30 : 0x48))
#define LINK_WANTED_CAUSES      (LINK_PART + (linkRevision >= 64 ? 0xC34 : 0x4C))

// What the program says of itself when it runs, in the chip's memory.
#define SAYS_FLAGS              0u
#define SAYS_CONSOLE            20u
#define SAYS_MOST_POSTED        34u
#define SAYS_NOTE_TO_IT         40u
#define SAYS_NOTE_FROM_IT       44u
#define SAYS_RINGS              48u
#define SAYS_SCRATCH_BYTES      52u
#define SAYS_SCRATCH            56u
#define SAYS_UPDATES_BYTES      64u
#define SAYS_UPDATES            68u
#define SAYS_OUR_ABILITIES      84u
#define SAYS_OUR_ABILITIES_2    112u
#define FLAG_PLACES_IN_MEMORY   0x10000u        // the places in the rings are in memory, not in the chip
#define FLAG_PLACES_ARE_SHORT   0x100000u
#define FLAG_NOTES_BY_MAILBOX   0x2000000u
#define FLAG_READY_BELL         0x10000000u
#define FLAG_NEW_BELLS          0x80000000u
#define ABILITY_READY_BELL      0x400u
#define ABILITY_NO_SLEEP_WIRE   0x1000u
#define ABILITY_NEW_BELLS       0x10000u
#define NOTE_WANTS_SLEEP        2u
#define NOTE_MAY_SLEEP          2u
#define NOTE_HALTED             0x10000000u
#define SEED_MARK               0xFEEDC0DEu
#define SEED_BYTES              256u

// What goes over the rings. Each has a kind, whose network it is, and a number that comes back.
enum {
    KindFlowOpen = 0x03, KindFlowIsOpen = 0x04, KindFlowEnd = 0x05, KindFlowHasEnded = 0x06, KindCommand = 0x09, KindAnswerRoom = 0x0B, KindAnswer = 0x0C,
    KindEventRoom = 0x0D, KindEvent = 0x0E, KindSend = 0x0F, KindSent = 0x10, KindFrameRoom = 0x11, KindFrame = 0x12, KindNoteToIt = 0x23, KindNoteFromIt = 0x24
};
typedef struct { uint8_t kind, network, flags, unused; uint32_t number; } ItemHead;
typedef struct { uint32_t low, high; } SeenAddress;
typedef struct { ItemHead head; uint32_t command; uint16_t turn, length, answerLength, unused[3]; SeenAddress bytes; uint32_t unused2[2]; } CommandItem;
typedef struct { ItemHead head; uint16_t length, unused[3]; SeenAddress bytes; uint32_t unused2[4]; } RoomItem;            // for an answer or an event
typedef struct { ItemHead head; uint16_t unused, length; uint32_t unused2; SeenAddress unused3, bytes; } FrameRoomItem;
typedef struct { ItemHead head; uint8_t to[6], from[6], priority, flags; uint16_t ring; uint8_t unused[2]; uint16_t interrupt, itemCount, itemBytes; SeenAddress items; } FlowItem;
typedef struct { ItemHead head; uint16_t ring, reason; uint32_t unused[7]; } FlowEndItem;
typedef struct { ItemHead head; uint32_t note, unused[7]; } NoteItem;
typedef struct { ItemHead head; uint8_t frameHead[14], flags, pieces; SeenAddress unused, bytes; uint16_t unused2, length; uint32_t unused3; } SendItem;
_Static_assert(sizeof(CommandItem) == 40 && sizeof(RoomItem) == 40 && sizeof(FlowItem) == 40 && sizeof(FlowEndItem) == 40 && sizeof(NoteItem) == 40, "as the chip has them");
_Static_assert(sizeof(FrameRoomItem) == 32 && sizeof(SendItem) == 48, "as the chip has them");
// What comes back begins alike: the head, how it went, and which ring it is about.
typedef struct { ItemHead head; int16_t status; uint16_t ring; union { struct { uint16_t length, turn; } answer; struct { uint16_t length; } event; struct { uint16_t unused, length, start, flags; } frame; uint32_t note; }; } BackItem;
#define SEND_IS_ETHERNET        1u
#define FRAME_IS_OF_THE_AIR     2u
#define FRAME_HEAD_BYTES        14u

// Everything both see. The chip has it from RADIO_SEES_MEMORY_AT on.
#define COMMAND_COUNT           64u
#define ROOM_COUNT              512u            // of items; there are fewer frames, so that ring is never full
#define FRAME_COUNT             256u
#define SEND_COUNT              256u
#define SMALL_COUNT             8u              // answers, and events
#define FRAME_BYTES             2048u
#define SMALL_BYTES             8192u
#define COMMAND_BYTES           2048u
#define PLACE_COUNT             1024u           // of rings, times 2 for where each is read and written
#define MOST_RINGS              256u
typedef struct {
    uint8_t commands[COMMAND_COUNT][40] __attribute__((aligned(64))), rooms[ROOM_COUNT][32] __attribute__((aligned(64)));
    uint8_t answers[COMMAND_COUNT][24] __attribute__((aligned(64))), sent[ROOM_COUNT][24] __attribute__((aligned(64))), came[ROOM_COUNT][40] __attribute__((aligned(64)));
    SendItem sends[SEND_COUNT] __attribute__((aligned(64)));
    uint32_t places[PLACE_COUNT] __attribute__((aligned(64)));
    uint8_t scratch[64], updates[1024], command[COMMAND_BYTES] __attribute__((aligned(64)));
    uint8_t answerBytes[SMALL_COUNT][SMALL_BYTES], eventBytes[SMALL_COUNT][SMALL_BYTES];
    uint8_t frames[FRAME_COUNT][FRAME_BYTES], sendFrames[SEND_COUNT][FRAME_BYTES];
} Shared;
#define SHARED_ORDER            9u
_Static_assert(sizeof(Shared) <= PAGE_SIZE << SHARED_ORDER, "it is allocated so");
#define FIRST_ANSWER            0x1000u         // numbers of what there is room in; those of frames begin with 1
#define FIRST_EVENT             0x2000u

typedef struct { uint8_t *items; uint32_t itemBytes, count, next, readPlace, writePlace; } Ring;     // next: the item X51 writes or reads next
enum { RingCommands, RingRooms, RingAnswers, RingSent, RingCame, RingSends, RingCount };
static Ring rings[RingCount];
static Shared *shared;
static int isReached, placesAreInMemory, hasNewBells, notesByRing;
static uint32_t placeBytes, linkRevision, says, noteToIt, noteFromIt, memoryBytes;
static uint32_t common, commonRevision, processorControl, processorMemory, airControl[AIR_LIMIT], airCount, fuses;

static enum { FlowIsNone, FlowIsAsked, FlowIsOpen, FlowEnds } flow;
static int flowIsWanted;
static uint8_t isSending[SEND_COUNT], ownAddress[6];
static uint32_t nextSend;
static uint16_t commandTurn;
static int hasAnswer, answerStatus;
static uint32_t answerLength, answerPlace;
static const char *trouble;

// MARK: - The chip's inside

static PhysicalAddress insideAt(uint32_t address) {
    writeRadioHead(HEAD_WINDOW, address & ~(WINDOW_BYTES - 1));
    (void)readRadioHead(HEAD_WINDOW);
    return RADIO_REGISTERS + (address & (WINDOW_BYTES - 1));
}
static uint32_t readInside(uint32_t address) { return readDevice(insideAt(address)); }
static void writeInside(uint32_t address, uint32_t value) { writeDevice(insideAt(address), value); (void)readDevice(insideAt(address)); }

static uint32_t readMemory(uint32_t address) { return readDevice(RADIO_MEMORY + address); }
static void writeMemory(uint32_t address, uint32_t value) { writeDevice(RADIO_MEMORY + address, value); }
static uint32_t readShort(uint32_t address) { return readMemory(address & ~3u) >> 8 * (address & 2) & 0xFFFF; }
static void writeShort(uint32_t address, uint32_t value) {
    *(volatile uint16_t *)kernelAddress(RADIO_MEMORY + address) = (uint16_t)value;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void fillMemory(uint32_t address, const void *bytes, uint32_t count) {     // whole words; NULL: zeros
    volatile uint32_t *to = kernelAddress(RADIO_MEMORY + address);
    const uint32_t *from = bytes;
    for (uint32_t index = 0; index < count / 4; index++) to[index] = from ? from[index] : 0;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void writeSeen(uint32_t address, const void *memory) {
    writeMemory(address, RADIO_SEES_MEMORY_AT + (uint32_t)((const uint8_t *)memory - (const uint8_t *)shared));
    writeMemory(address + 4, 0);
}
static SeenAddress seen(const void *memory) { return (SeenAddress){ RADIO_SEES_MEMORY_AT + (uint32_t)((const uint8_t *)memory - (const uint8_t *)shared), 0 }; }

// While `during` is in its settings a part is put into reset, where it stays with `after`.
static void stopPart(uint32_t part, uint32_t during, uint32_t after) {
    if (!(readInside(part + PART_RESET) & 1)) {
        writeInside(part + PART_SETTINGS, 3 | during);
        writeInside(part + PART_RESET, 1);
        for (uint32_t waited = 0; waited < 20 && !(readInside(part + PART_RESET) & 1); waited++) sleepMilliseconds(1);
    }
    writeInside(part + PART_SETTINGS, 3 | after);
}
static void restartProcessor(uint32_t during, uint32_t after) {
    stopPart(processorControl, during, after);
    for (uint32_t waited = 0; waited < 20 && readInside(processorControl + PART_RESET) & 1; waited++) { writeInside(processorControl + PART_RESET, 0); sleepMilliseconds(1); }
    writeInside(processorControl + PART_SETTINGS, 1 | after);
}
static void haltChip(void) {
    restartProcessor(readInside(processorControl + PART_SETTINGS) & PROCESSOR_HALTS, PROCESSOR_HALTS);
    for (uint32_t index = 0; index < airCount; index++) stopPart(airControl[index], 12, 4);     // its program starts them
}

// The chip has a list of its parts: two words with each part's number and version, and then where its registers are.
static int findParts(void) {
    uint32_t list = readInside(PARTS_START + 0xFC), part = 0, revision = 0;
    common = processorControl = processorMemory = fuses = airCount = linkRevision = 0;
    for (uint32_t index = 0; index < 1024; index++) {
        uint32_t word = readInside(list + index * 4), address = word & 0xFFFFF000, isControl = word & 0xC0;
        if ((word & 15) == 15) break;
        if ((word & 15) == 1) {
            uint32_t second = readInside(list + ++index * 4);
            part = word >> 8 & 0xFFF;
            revision = second >> 24;
            if (part == PART_LINK) linkRevision = revision;
            continue;
        }
        if ((word & 7) != 5) continue;
        if (part == PART_COMMON && !isControl && !common) { common = address; commonRevision = revision; }
        if (part == PART_PROCESSOR && isControl && !processorControl) processorControl = address;
        if (part == PART_PROCESSOR && !isControl && !processorMemory) processorMemory = address;
        if (part == PART_FUSES && !isControl && !fuses) fuses = address;
        if (part == PART_AIR && (word & 0xC0) == 0xC0 && airCount < AIR_LIMIT && (!airCount || airControl[airCount - 1] != address)) airControl[airCount++] = address;
    }
    kernelPrint("Wi-Fi: parts %x %x %x %x, link %u, %u for the air\n", common, processorControl, processorMemory, fuses, (unsigned)linkRevision, (unsigned)airCount);
    return common && processorControl && processorMemory && fuses && linkRevision && airCount ? 0 : -X51ErrorNotFound;
}

// All of it but the link begins anew.
static void resetChip(void) {
    uint32_t link = readRadioHead(HEAD_LINK);
    writeRadioHead(HEAD_LINK, link & ~LINK_RESTS);
    if (commonRevision >= 65) {
        uint32_t kinds = WATCHDOG_THIS | (linkRevision < 66 ? WATCHDOG_EVERYBODY : 0), watchdog = (readInside(common + COMMON_WATCHDOG) & ~WATCHDOG_KINDS) | kinds;
        writeDevice(insideAt(common + COMMON_WATCHDOG), watchdog);
        writeDevice(insideAt(common + COMMON_WATCHDOG), kinds | 4);
        sleepMilliseconds(20);
        writeInside(common + COMMON_CAUSES, readInside(common + COMMON_CAUSES) | kinds);
    } else {
        writeDevice(insideAt(common + COMMON_WATCHDOG), 4);
        sleepMilliseconds(100);
    }
    writeRadioHead(HEAD_LINK, link & ~LINK_RESTS);      // it need not save power
}

static int prepareChip(void) {
    uint32_t identifier = readInside(PARTS_START);
    kernelPrint("Wi-Fi: chip %x\n", identifier);
    if ((identifier & 0xFFFF) != CHIP_4378) return -X51ErrorNotSupported;
    int status = findParts();
    if (status < 0) return status;
    haltChip();
    resetChip();
    haltChip();
    writeDevice(LINK_WANTED_CAUSES, 0);
    writeDevice(LINK_CAUSES, ~0u);
    uint32_t banks = readInside(processorMemory + 4);
    memoryBytes = 0;
    for (uint32_t bank = 0; bank < (banks >> 4 & 15) + (banks & 15); bank++) {
        writeInside(processorMemory + 0x40, bank);
        uint32_t size = readInside(processorMemory + 0x44);
        memoryBytes += (size & 0x200 ? 1024 : 8192) * ((size & 127) + 1);
    }
    writeDevice(LINK_HEAD_PLACE, 0x4E0);                // how much of its memory is seen: takes effect when written
    writeDevice(LINK_HEAD_VALUE, readDevice(LINK_HEAD_VALUE));
    return memoryBytes && memoryBytes <= 0x400000 ? 0 : -X51ErrorDamaged;
}

// MARK: - The chip's program

// Which of a board's kinds this is, is burnt into the chip, as "M=... V=... m=...": the name of the file with its settings.
static int nameSettings(char *name, uint32_t capacity, const char *board) {
    static uint8_t burnt[FUSES_BYTES + 1];
    char parts[3][16] = { "", "", "" };
    PhysicalAddress place = insideAt(fuses + FUSES_PLACE);
    for (uint32_t index = 0; index < FUSES_BYTES; index += 2) { uint16_t value = *(volatile uint16_t *)kernelAddress(place + index); memcpy(burnt + index, &value, 2); }
    for (uint32_t index = 0, length; index + 2 < FUSES_BYTES && burnt[index]; index += 2 + length) {
        length = burnt[index + 1];
        if (index + 2 + length > FUSES_BYTES) break;
        if (burnt[index] != 0x15 || length < 6 || burnt[index + 2] != 8) continue;
        const uint8_t *text = burnt + index + 6, *end = burnt + index + 2 + length;
        while (text < end && *text) text++;             // what is said of the chip; behind it, of the board
        for (text++; text + 2 < end && *text;) {
            const char *which = "MVm";
            uint32_t part = 0, count = 0;
            while (part < 3 && (uint8_t)which[part] != *text) part++;
            if (text[1] != '=') { text++; continue; }
            for (text += 2; text < end && *text && *text != ' '; text++) if (part < 3 && count < 15 && *text != '/') parts[part][count++] = (char)*text;
            while (text < end && *text == ' ') text++;
        }
    }
    if (!parts[0][0] || !parts[1][0] || !parts[2][0]) { kernelPrint("Wi-Fi: the chip does not say which it is\n"); return -X51ErrorNotFound; }
    formatText(name, capacity, "P-%s_M-%s_V-%s__m-%s.txt", board, parts[0], parts[1], parts[2]);
    return 0;
}

static void tellConsole(void) {     // the last its program has said
    uint32_t console = says ? readMemory(says + SAYS_CONSOLE) : 0, end = PROGRAM_START + memoryBytes;
    if (console < PROGRAM_START || console > end - 20) return;
    uint32_t start = readMemory(console + 8), size = readMemory(console + 12), next = readMemory(console + 16);
    if (start < PROGRAM_START || start >= end || !size || size > end - start || next >= size) return;
    char line[128];
    uint32_t length = 0;
    for (uint32_t left = size < 1500 ? size : 1500; left; left--) {
        uint32_t place = start + (next + size - left) % size;
        char letter = (char)(readMemory(place & ~3u) >> 8 * (place & 3));
        if (letter >= ' ' && letter <= '~') line[length++] = letter;
        if (length && (letter == '\n' || length == sizeof line - 1 || left == 1)) { line[length] = 0; kernelPrint("Wi-Fi's program: %s\n", line); length = 0; }
    }
}

static int loadProgram(void) {
    enum { Portion = 32768, SettingsLimit = 16384 };
    char name[64];
    Location location;
    uint32_t length = 0, firstWord = 0, end = PROGRAM_START + memoryBytes, programEnd = PROGRAM_START, boardLength;
    const char *board = readDeviceTree("arm-io/wlan", "module-instance", &boardLength);
    if (!board || !boardLength || boardLength > 16 || board[boardLength - 1]) return -X51ErrorNotFound;
    uint8_t *buffer = allocatePageRow(Portion / PAGE_SIZE);
    if (!buffer) return -X51ErrorOutOfMemory;
    formatText(name, sizeof name, "%s.trx", board);
    int status = openRadioFile(name, &location, &length);
    if (status == 0) {
        if (length > memoryBytes - 65536) status = -X51ErrorFileTooLarge;
        for (uint32_t offset = 0; offset < length && status >= 0; offset += Portion) {
            uint32_t count = length - offset < Portion ? length - offset : Portion;
            memset(buffer, 0, Portion);
            status = readVolumeNode(location, offset, buffer, count);
            if (offset == 0) memcpy(&firstWord, buffer, 4);
            if (status >= 0) fillMemory(PROGRAM_START + offset, buffer, (count + 3) & ~3u);
            sleepMilliseconds(1);
        }
        programEnd += (length + 3) & ~3u;
        releaseNode(location);
    }
    if (status >= 0) status = nameSettings(name, sizeof name, board);
    if (status >= 0) status = openRadioFile(name, &location, &length);
    if (status == 0) {
        kernelPrint("Wi-Fi: settings %s\n", name);
        memset(buffer, 0, Portion);
        status = length > SettingsLimit ? -X51ErrorFileTooLarge : readVolumeNode(location, 0, buffer, length);
        releaseNode(location);
    }
    if (status >= 0) {
        // At the very end of its memory the settings, and before them numbers nobody can guess.
        uint32_t count = prepareRadioSettings(buffer, length, ownAddress), seed[SEED_BYTES / 4 + 2] = { 0 };
        end -= count;
        fillMemory(end, buffer, count);
        for (uint32_t index = 0; index < SEED_BYTES / 4 && status >= 0; index++) if (!readRandomWord(&seed[index])) status = -X51ErrorDevice;
        seed[SEED_BYTES / 4] = SEED_BYTES;
        seed[SEED_BYTES / 4 + 1] = SEED_MARK;
        end -= sizeof seed;
        fillMemory(end, seed, sizeof seed);
        fillMemory(programEnd, NULL, end - programEnd);
        memset(seed, 0, sizeof seed);
    }
    releasePageRow(buffer, Portion / PAGE_SIZE);
    if (status < 0) return status;
    uint32_t lastWord = PROGRAM_START + memoryBytes - 4, before = readMemory(lastWord);
    writeMemory(0, firstWord);          // where its processor begins
    restartProcessor(PROCESSOR_HALTS, 0);
    for (uint32_t waited = 0; waited < 5000; waited += 10) {
        sleepMilliseconds(10);
        says = readMemory(lastWord);
        if (says == before) continue;
        if (says >= PROGRAM_START && says < lastWord && !(says & 3)) return 0;
        break;
    }
    kernelPrint("Wi-Fi: the chip's program does not start: %x\n", says);
    says = 0;
    return -X51ErrorTimedOut;
}

// MARK: - Rings

static uint32_t readPlace(uint32_t place) {
    if (!placesAreInMemory) return readShort(place);
    uint32_t value = *(volatile uint16_t *)((uint8_t *)shared->places + place);
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
}
static void writePlace(uint32_t place, uint32_t value) {
    __asm__ volatile("dsb sy" ::: "memory");
    if (placesAreInMemory) { *(volatile uint16_t *)((uint8_t *)shared->places + place) = (uint16_t)value; __asm__ volatile("dsb sy" ::: "memory"); }
    else writeShort(place, value);
}

static uint32_t roomIn(const Ring *ring) { return (readPlace(ring->readPlace) + ring->count - ring->next - 1) % ring->count; }
static void *nextItem(Ring *ring) {         // cleared; NULL: it is full
    if (!roomIn(ring)) return NULL;
    void *item = ring->items + ring->next * ring->itemBytes;
    memset(item, 0, ring->itemBytes);
    return item;
}
static void addItem(Ring *ring) { if (++ring->next == ring->count) ring->next = 0; }
static void tellRing(const Ring *ring) { writePlace(ring->writePlace, ring->next); writeDevice(LINK_BELL, 1); }

static void giveRoom(uint32_t kind, uint32_t number, void *bytes) {     // for an answer or an event
    RoomItem *item = nextItem(&rings[RingCommands]);
    if (!item) { trouble = "it takes no commands"; return; }
    *item = (RoomItem){ .head = { .kind = (uint8_t)kind, .number = number }, .length = SMALL_BYTES, .bytes = seen(bytes) };
    addItem(&rings[RingCommands]);
    tellRing(&rings[RingCommands]);
}
static void giveFrameRoom(uint32_t index) {
    FrameRoomItem *item = nextItem(&rings[RingRooms]);
    if (!item) { trouble = "it takes no room for frames"; return; }
    *item = (FrameRoomItem){ .head = { .kind = KindFrameRoom, .number = index + 1 }, .length = FRAME_BYTES, .bytes = seen(shared->frames[index]) };
    addItem(&rings[RingRooms]);
}

static int openRings(void) {
    static const struct { uint16_t count, itemBytes, oldItemBytes; } shapes[RingSends] = { { COMMAND_COUNT, 40, 40 }, { ROOM_COUNT, 32, 32 }, { COMMAND_COUNT, 24, 24 }, { ROOM_COUNT, 24, 16 }, { ROOM_COUNT, 40, 32 } };
    uint8_t *const items[RingSends] = { shared->commands[0], shared->rooms[0], shared->answers[0], shared->sent[0], shared->came[0] };
    uint32_t flags = readMemory(says + SAYS_FLAGS), version = flags & 0xFF;
    kernelPrint("Wi-Fi: its program speaks version %u, flags %x\n", (unsigned)version, flags);
    if (version < 5 || version > 7) return -X51ErrorNotSupported;
    placesAreInMemory = (flags & FLAG_PLACES_IN_MEMORY) != 0;
    hasNewBells = (flags & FLAG_NEW_BELLS) != 0;
    notesByRing = version >= 6 && !(flags & FLAG_NOTES_BY_MAILBOX);
    noteToIt = readMemory(says + SAYS_NOTE_TO_IT);
    noteFromIt = readMemory(says + SAYS_NOTE_FROM_IT);
    uint32_t description = readMemory(says + SAYS_RINGS), most = readShort(says + SAYS_MOST_POSTED), toCount, fromCount = 3;
    if (version >= 6) {
        writeMemory(says + SAYS_OUR_ABILITIES, version | ABILITY_NO_SLEEP_WIRE | (flags & FLAG_READY_BELL ? ABILITY_READY_BELL : 0) | (hasNewBells ? ABILITY_NEW_BELLS : 0));
        writeMemory(says + SAYS_OUR_ABILITIES_2, 0);
        toCount = readShort(description + 54);
        fromCount = readShort(description + 56);
    } else toCount = readShort(description + 52);
    if (toCount < 3 || toCount > MOST_RINGS || fromCount < 3 || fromCount > MOST_RINGS) { kernelPrint("Wi-Fi: its program has %u and %u rings\n", (unsigned)toCount, (unsigned)fromCount); return -X51ErrorNotSupported; }

    // Four rows of places: where the rings to the chip are written and read, and then those from it.
    uint32_t rows[4], counts[4] = { toCount, toCount, fromCount, fromCount };
    placeBytes = placesAreInMemory && flags & FLAG_PLACES_ARE_SHORT ? 2 : 4;
    for (uint32_t row = 0, start = 0; row < 4; start += counts[row++] * placeBytes) {
        rows[row] = placesAreInMemory ? start : readMemory(description + 4 + row * 4);
        if (placesAreInMemory) writeSeen(description + 20 + row * 8, (uint8_t *)shared->places + start);
    }
    for (uint32_t index = 0; index < RingSends; index++) {
        uint32_t isFrom = index >= RingAnswers, number = isFrom ? index - RingAnswers : index, itemBytes = version < 7 ? shapes[index].oldItemBytes : shapes[index].itemBytes;
        uint32_t entry = readMemory(description) + index * 16;
        rings[index] = (Ring){ items[index], itemBytes, shapes[index].count, 0, rows[isFrom ? 3 : 1] + number * placeBytes, rows[isFrom ? 2 : 0] + number * placeBytes };
        writeSeen(entry + 8, items[index]);
        writeShort(entry + 4, shapes[index].count);
        writeShort(entry + 6, itemBytes);
    }
    rings[RingSends] = (Ring){ (uint8_t *)shared->sends, sizeof(SendItem), SEND_COUNT, 0, rows[1] + 2 * placeBytes, rows[0] + 2 * placeBytes };
    writeSeen(says + SAYS_SCRATCH, shared->scratch);
    writeMemory(says + SAYS_SCRATCH_BYTES, 8);
    writeSeen(says + SAYS_UPDATES, shared->updates);
    writeMemory(says + SAYS_UPDATES_BYTES, sizeof shared->updates);
    if (flags & FLAG_READY_BELL) writeDevice(LINK_READY_BELL, 1);

    if (!most) most = 255;
    for (uint32_t index = 0; index < FRAME_COUNT && index < most; index++) giveFrameRoom(index);
    tellRing(&rings[RingRooms]);
    for (uint32_t index = 0; index < SMALL_COUNT; index++) { giveRoom(KindEventRoom, FIRST_EVENT + index, shared->eventBytes[index]); giveRoom(KindAnswerRoom, FIRST_ANSWER + index, shared->answerBytes[index]); }
    return trouble ? -X51ErrorDevice : 0;
}

int startRadioRings(const uint8_t address[6]) {
    if (!shared && !(shared = allocatePages(SHARED_ORDER))) return -X51ErrorOutOfMemory;
    memcpy(ownAddress, address, 6);
    trouble = NULL;
    says = 0;
    if (isReached && readRadioHead(0) == ~0u) isReached = 0;
    if (isReached) { int status = prepareChip(); if (status < 0) { isReached = 0; return status; } }       // it stops using the memory
    else {
        if (!reachRadio(physicalAddress(shared), PAGE_SIZE << SHARED_ORDER)) return -X51ErrorDevice;
        int status = prepareChip();
        if (status < 0) return status;
        isReached = 1;
    }
    memset(shared, 0, sizeof *shared);
    memset(isSending, 0, sizeof isSending);
    flow = FlowIsNone;
    flowIsWanted = hasAnswer = 0;
    nextSend = 0;
    int status = loadProgram();
    if (status == 0) status = openRings();
    if (status < 0) { isReached = 0; tellConsole(); tellRadioTranslation(); }
    return status;
}

// MARK: - What comes from the chip

static void takeNote(uint32_t note) {
    if (note & NOTE_HALTED) trouble = "its program has stopped";
    if (!(note & NOTE_WANTS_SLEEP)) return;
    if (notesByRing) {
        NoteItem *item = nextItem(&rings[RingCommands]);
        if (!item) return;
        *item = (NoteItem){ .head = { .kind = KindNoteToIt }, .note = NOTE_MAY_SLEEP };
        addItem(&rings[RingCommands]);
        tellRing(&rings[RingCommands]);
    } else {
        writeMemory(noteToIt, NOTE_MAY_SLEEP);
        writeRadioHead(0x98, 1);
    }
}

static void endFlow(void) {
    FlowEndItem *item = nextItem(&rings[RingCommands]);
    if (!item) { trouble = "it takes no commands"; return; }
    *item = (FlowEndItem){ .head = { .kind = KindFlowEnd }, .ring = 2 };
    addItem(&rings[RingCommands]);
    tellRing(&rings[RingCommands]);
    flow = FlowEnds;
}

static void takeItem(const BackItem *item) {
    uint32_t number = item->head.number;
    switch (item->head.kind) {
    case KindFrame: {
        uint32_t index = number - 1, start = item->frame.start, length = item->frame.length;
        if (index >= FRAME_COUNT) break;
        if (start <= FRAME_BYTES && length <= FRAME_BYTES - start && (item->frame.flags & 7) != FRAME_IS_OF_THE_AIR) takeRadioFrame(shared->frames[index] + start, length);
        giveFrameRoom(index);
        break;
    }
    case KindSent: if (number - 1 < SEND_COUNT) isSending[number - 1] = 0; break;
    case KindAnswer:
        answerPlace = number - FIRST_ANSWER;
        if (answerPlace >= SMALL_COUNT) break;
        if (item->answer.turn != commandTurn) { giveRoom(KindAnswerRoom, number, shared->answerBytes[answerPlace]); break; }     // nobody waits for it any more
        answerStatus = item->status;
        answerLength = item->answer.length;
        hasAnswer = 1;
        break;
    case KindEvent: {
        uint32_t index = number - FIRST_EVENT;
        if (index >= SMALL_COUNT) break;
        if (item->event.length <= SMALL_BYTES) takeRadioEvent(shared->eventBytes[index], item->event.length);
        giveRoom(KindEventRoom, number, shared->eventBytes[index]);
        break;
    }
    case KindFlowIsOpen:
        if (item->status) { kernelPrint("Wi-Fi: no way for frames: %d\n", item->status); flow = FlowIsNone; trouble = "it opens no way for frames"; break; }
        flow = FlowIsOpen;
        if (!flowIsWanted) endFlow();
        break;
    case KindFlowHasEnded: flow = FlowIsNone; memset(isSending, 0, sizeof isSending); break;
    case KindNoteFromIt: takeNote(item->note); break;
    default: break;                     // that it has heard a command, and what goes wrong with a ring
    }
}

int takeRadioPackets(void) {
    static const uint8_t order[] = { RingCame, RingSent, RingAnswers };
    int count = 0;
    for (uint32_t index = 0; index < sizeof order; index++) {
        Ring *ring = &rings[order[index]];
        uint32_t written = readPlace(ring->writePlace), first = ring->next;
        if (written >= ring->count) { trouble = "its rings are damaged"; return count; }
        while (ring->next != written && (order[index] != RingCame || hasRoomForRadioFrame())) {
            takeItem((const BackItem *)(ring->items + ring->next * ring->itemBytes));
            addItem(ring);
            count++;
        }
        if (ring->next == first) continue;
        writePlace(ring->readPlace, ring->next);
        if (order[index] == RingCame) tellRing(&rings[RingRooms]);
    }
    if (!notesByRing) {
        uint32_t note = readMemory(noteFromIt);
        if (note == ~0u) trouble = "it is not there any more";
        else if (note) { writeMemory(noteFromIt, 0); takeNote(note); }
    }
    return count;
}

const char *radioTrouble(void) {
    const char *is = trouble;
    trouble = NULL;
    if (is) { tellConsole(); tellRadioTranslation(); }
    return is;
}

// MARK: - What it is told

int beginRadioCommand(uint32_t command, const void *bytes, uint32_t length) {
    CommandItem *item = nextItem(&rings[RingCommands]);
    if (length > COMMAND_BYTES) return -X51ErrorMessageTooLong;
    if (!item) return -X51ErrorBusy;
    if (hasAnswer) endRadioCommand(NULL, 0);
    memcpy(shared->command, bytes, length);
    *item = (CommandItem){ .head = { .kind = KindCommand, .number = 0xFFFE }, .command = command, .turn = ++commandTurn, .length = (uint16_t)length, .answerLength = (uint16_t)length, .bytes = seen(shared->command) };
    addItem(&rings[RingCommands]);
    tellRing(&rings[RingCommands]);
    return 0;
}
int radioHasAnswered(void) { return hasAnswer; }
int endRadioCommand(void *result, uint32_t length) {        // what the chip says of it: 0, or an error of its own
    memset(result, 0, length);
    if (answerLength > SMALL_BYTES) answerLength = 0;
    if (length) memcpy(result, shared->answerBytes[answerPlace], length < answerLength ? length : answerLength);
    hasAnswer = 0;
    giveRoom(KindAnswerRoom, FIRST_ANSWER + answerPlace, shared->answerBytes[answerPlace]);
    return answerStatus;
}

// Whether a frame can go out now. The first opens the way for all of them.
int radioTakesFrames(const uint8_t *frame) {
    if (flow == FlowIsOpen) return !isSending[nextSend] && roomIn(&rings[RingSends]);
    if (flow != FlowIsNone) return 0;
    FlowItem *item = nextItem(&rings[RingCommands]);
    if (!item) return 0;
    rings[RingSends].next = 0;
    writePlace(rings[RingSends].writePlace, 0);
    writePlace(rings[RingSends].readPlace, 0);
    *item = (FlowItem){ .head = { .kind = KindFlowOpen }, .ring = 2, .itemCount = SEND_COUNT, .itemBytes = sizeof(SendItem), .items = seen(shared->sends) };
    memcpy(item->to, frame, 6);
    memcpy(item->from, ownAddress, 6);
    addItem(&rings[RingCommands]);
    tellRing(&rings[RingCommands]);
    flow = FlowIsAsked;
    flowIsWanted = 1;
    return 0;
}
void sendFrameToRadio(const uint8_t *frame, uint32_t length) {      // only when it takes some
    SendItem *item = nextItem(&rings[RingSends]);
    if (!item || length <= FRAME_HEAD_BYTES || length > FRAME_BYTES) return;
    uint8_t *bytes = shared->sendFrames[nextSend];
    memcpy(bytes, frame + FRAME_HEAD_BYTES, length - FRAME_HEAD_BYTES);
    *item = (SendItem){ .head = { .kind = KindSend, .number = nextSend + 1 }, .flags = SEND_IS_ETHERNET, .pieces = 1, .bytes = seen(bytes), .length = (uint16_t)(length - FRAME_HEAD_BYTES) };
    memcpy(item->frameHead, frame, FRAME_HEAD_BYTES);
    isSending[nextSend] = 1;
    nextSend = (nextSend + 1) % SEND_COUNT;
    addItem(&rings[RingSends]);
    tellRing(&rings[RingSends]);
}
void closeRadioWay(void) {              // the network is gone, and with it whom the frames were for
    flowIsWanted = 0;
    if (flow == FlowIsOpen) endFlow();
}
