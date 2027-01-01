// The way to the Bluetooth half of an M1 Mac's BCM4378. X51 puts Apple's program for it into memory, from where the chip takes
// it, and then they talk over rings in memory both see: commands and data to the chip, each of which it acknowledges in another
// ring, and a ring with what comes from it.
//
// Where registers are and what the rings have in them is known from Asahi Linux's driver (hci_bcm4377; GPL-2.0 or MIT).
#include "Bluetooth.h"

// In the head every PCI device has, the maker's own: what of the chip's inside is seen where.
#define HEAD_WINDOW_1           0x80u
#define HEAD_WINDOW_2           0x70u
#define HEAD_SECOND_WINDOW_1    0x74u
#define HEAD_SECOND_WINDOW_2    0x78u
#define HEAD_MEMORY_WINDOW      0x84u
#define HEAD_SUBSYSTEM          0x88u

#define PROGRAM_BELL            (BLUETOOTH_REGISTERS + 0x140)
#define STATE_WANTED            (BLUETOOTH_REGISTERS + 0x144)
#define SLEEP                   (BLUETOOTH_REGISTERS + 0x150)
#define SLEEP_NOT               2u
#define BELL                    (BLUETOOTH_REGISTERS + 0x174)
#define BELL_RINGS              0x20u
#define SEEN_FROM               (BLUETOOTH_REGISTERS + 0x590)       // the memory the chip may use: two words, and the size
#define SEEN_SIZE               (BLUETOOTH_REGISTERS + 0x598)
#define FUSES                   (BLUETOOTH_REGISTERS + 0x4120)
#define FUSES_BYTES             0xE0u
#define CONTEXT_HIGH            (BLUETOOTH_MEMORY + 0x200450)
#define STAGE                   (BLUETOOTH_MEMORY + 0x200454)
#define STAGE_RUNS              2u
#define STATE                   (BLUETOOTH_MEMORY + 0x20045C)
#define PROGRAM_LOW             (BLUETOOTH_MEMORY + 0x200478)
#define PROGRAM_HIGH            (BLUETOOTH_MEMORY + 0x20047C)
#define PROGRAM_SIZE            (BLUETOOTH_MEMORY + 0x200480)
#define CONTEXT_LOW             (BLUETOOTH_MEMORY + 0x20048C)
#define LATER_SEEN_FROM         (BLUETOOTH_MEMORY + 0x200494)
#define LATER_SEEN_SIZE         (BLUETOOTH_MEMORY + 0x20049C)
#define ALL_MEMORY              0xFFFFFE00u

// An item to the chip: flags, two bytes of length, one unused, eight of an address, two of a number, two unused; then what it
// brings, if that is in the ring. One from the chip: flags, one unused, two of the ring it is about, two of the number, four of
// length, six unused; then the same.
#define ITEM_BYTES              16u
#define BYTES_ARE_ELSEWHERE     1u
#define BYTES_FOLLOW            2u
#define CONTROL_BYTES           52u
#define EVENT_BYTES             264u
#define SOUND_BYTES             260u
#define DATA_ROOM               1032u
#define ITEM_COUNT              128u
#define CONTROL_ACK_COUNT       32u
#define FIRST_ROOM              15u         // how many a ring from the chip begins with
#define PROGRAM_LIMIT           0x78000u

enum { ToControl, ToCommands, FromEvents, ToSound, FromSound, ToData, FromData, ToCount };     // as the chip numbers them
enum { AckControl, AckCommands, CameEvents, AckSound, CameSound, CameCount };
#define CHIP_TO_COUNT           9u          // and how many it insists on
#define CHIP_CAME_COUNT         6u

typedef struct {
    uint8_t context[128], peripheral[128];
    struct { uint16_t cameHeads[CHIP_CAME_COUNT], cameTails[CHIP_CAME_COUNT], toHeads[CHIP_TO_COUNT], toTails[CHIP_TO_COUNT]; } places;
    uint8_t controls[ITEM_COUNT][ITEM_BYTES + CONTROL_BYTES] __attribute__((aligned(256))), controlAcks[CONTROL_ACK_COUNT][ITEM_BYTES] __attribute__((aligned(256)));
    uint8_t commands[ITEM_COUNT][ITEM_BYTES + EVENT_BYTES] __attribute__((aligned(256))), acks[2 * ITEM_COUNT][ITEM_BYTES] __attribute__((aligned(256)));
    uint8_t events[2 * ITEM_COUNT][ITEM_BYTES + EVENT_BYTES] __attribute__((aligned(256)));
    uint8_t sounds[ITEM_COUNT][ITEM_BYTES + SOUND_BYTES] __attribute__((aligned(256))), soundAcks[ITEM_COUNT][ITEM_BYTES] __attribute__((aligned(256)));
    uint8_t soundsCame[ITEM_COUNT][ITEM_BYTES + SOUND_BYTES] __attribute__((aligned(256)));
    uint8_t data[ITEM_COUNT][ITEM_BYTES] __attribute__((aligned(256))), rooms[ITEM_COUNT][ITEM_BYTES] __attribute__((aligned(256)));
    uint8_t dataBytes[ITEM_COUNT][DATA_ROOM] __attribute__((aligned(256))), roomBytes[ITEM_COUNT][DATA_ROOM] __attribute__((aligned(256)));
    uint8_t program[PROGRAM_LIMIT] __attribute__((aligned(4096)));
} Shared;
#define SHARED_ORDER            8u
_Static_assert(sizeof(Shared) <= PAGE_SIZE << SHARED_ORDER, "it is allocated so");

static Shared *shared;
static uint8_t isUnderWay[ToCount][ITEM_COUNT];     // not acknowledged yet
static int isRunning;
static uint32_t linkAge;
static char maker[8];
static const char *trouble;

typedef struct { uint8_t *items; uint32_t itemBytes, count; } Came;
static Came cameRing(uint32_t ring) {
    switch (ring) {
    case AckControl: return (Came){ shared->controlAcks[0], ITEM_BYTES, CONTROL_ACK_COUNT };
    case AckCommands: return (Came){ shared->acks[0], ITEM_BYTES, 2 * ITEM_COUNT };
    case CameEvents: return (Came){ shared->events[0], ITEM_BYTES + EVENT_BYTES, 2 * ITEM_COUNT };
    case AckSound: return (Came){ shared->soundAcks[0], ITEM_BYTES, ITEM_COUNT };
    default: return (Came){ shared->soundsCame[0], ITEM_BYTES + SOUND_BYTES, ITEM_COUNT };
    }
}
static const struct { uint8_t came, bell, isFromChip, isOnTime; } toRings[ToCount] = {
    { AckControl, 0, 0, 0 }, { AckCommands, 1, 0, 0 }, { CameEvents, 2, 1, 0 }, { AckSound, 6, 0, 1 }, { CameSound, 6, 1, 1 }, { AckCommands, 3, 0, 0 }, { CameEvents, 4, 1, 0 }
};

static uint32_t seen(const void *memory) { return BLUETOOTH_SEES_MEMORY_AT + (uint32_t)((const uint8_t *)memory - (const uint8_t *)shared); }
static uint32_t readPlace(const uint16_t *place) {
    uint32_t value = *(const volatile uint16_t *)place;
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
}
static void writePlace(uint16_t *place, uint32_t value) {
    __asm__ volatile("dsb sy" ::: "memory");
    *(volatile uint16_t *)place = (uint16_t)value;
    __asm__ volatile("dsb sy" ::: "memory");
}
static int linkIsThere(void) { return linkAge && radioLinkAge() == linkAge; }
static void setHead(uint32_t ring, uint32_t head) {
    writePlace(&shared->places.toHeads[ring], head);
    writeDevice(BELL, head << 16 | (uint32_t)toRings[ring].bell << 8 | BELL_RINGS);
}

static int send(uint32_t ring, const uint8_t *bytes, uint32_t length) {
    uint32_t head = readPlace(&shared->places.toHeads[ring]), next = (head + 1) % ITEM_COUNT;
    if (!linkIsThere()) return -X51ErrorDevice;
    if (next == readPlace(&shared->places.toTails[ring]) || isUnderWay[ring][head]) return -X51ErrorBusy;
    uint8_t *item = ring == ToControl ? shared->controls[head] : ring == ToCommands ? shared->commands[head] : shared->data[head], *to = item + ITEM_BYTES;
    if (length > (ring == ToControl ? CONTROL_BYTES : ring == ToCommands ? EVENT_BYTES : DATA_ROOM)) return -X51ErrorMessageTooLong;
    memset(item, 0, ITEM_BYTES);
    item[0] = BYTES_FOLLOW;
    if (ring == ToData) {
        to = shared->dataBytes[head];
        item[0] = BYTES_ARE_ELSEWHERE;
        writeNumber(item + 4, 4, seen(to));
    }
    writeNumber(item + 1, 2, length);
    writeNumber(item + 12, 2, head | (ring != ToControl) << 8);
    memcpy(to, bytes, length);
    isUnderWay[ring][head] = 1;
    writeDevice(SLEEP, SLEEP_NOT);
    setHead(ring, next);
    return 0;
}
int sendToBluetooth(int isData, const uint8_t *bytes, uint32_t length) { return send(isData ? ToData : ToCommands, bytes, length); }

static void takeItem(const uint8_t *item, uint32_t room) {
    uint32_t ring = readNumber(item + 2, 2), number = readNumber(item + 4, 2) & 0xFF, length = readNumber(item + 6, 4);
    if (ring >= ToCount) return;
    if (!toRings[ring].isFromChip) { if (number < ITEM_COUNT) isUnderWay[ring][number] = 0; return; }
    const uint8_t *bytes = item + ITEM_BYTES;
    if (ring == FromData && item[0] & BYTES_ARE_ELSEWHERE) {
        bytes = number < ITEM_COUNT ? shared->roomBytes[number] : NULL;
        room = DATA_ROOM;
    }
    if (bytes && length <= room) {
        if (ring == FromEvents) takeBluetoothEvent(bytes, length);
        if (ring == FromData) takeBluetoothData(bytes, length);
    }
    setHead(ring, (readPlace(&shared->places.toHeads[ring]) + 1) % ITEM_COUNT);
}

int takeFromBluetooth(void) {
    int count = 0;
    if (!linkIsThere()) { trouble = "the way to the chip was opened anew"; return 0; }
    for (uint32_t ring = 0; ring < (isRunning ? CameCount : AckCommands); ring++) {
        Came came = cameRing(ring);
        for (uint32_t tail; (tail = readPlace(&shared->places.cameTails[ring])) != readPlace(&shared->places.cameHeads[ring]); count++) {
            if (tail >= came.count || readPlace(&shared->places.cameHeads[ring]) >= came.count) { trouble = "its rings are damaged"; return count; }
            takeItem(came.items + tail * came.itemBytes, came.itemBytes - ITEM_BYTES);
            writePlace(&shared->places.cameTails[ring], (tail + 1) % came.count);
        }
    }
    return count;
}

const char *bluetoothTrouble(void) {
    static uint32_t lookTime;
    if (!trouble && uptimeMilliseconds() - lookTime >= 1000) {
        lookTime = uptimeMilliseconds();
        if (!linkIsThere()) trouble = "the way to the chip was opened anew";
        else if (readDevice(STAGE) != STAGE_RUNS || readDevice(STATE) != 2) trouble = "its program has stopped";
    }
    const char *is = trouble;
    trouble = NULL;
    return is;
}

// MARK: - The start

// Whose the board's antenna part is, is burnt into the chip, as "V=m" or "V=u".
static int readMaker(void) {
    uint8_t burnt[FUSES_BYTES];
    for (uint32_t index = 0; index < FUSES_BYTES; index++) burnt[index] = *(volatile uint8_t *)kernelAddress(FUSES + index);
    maker[0] = 0;
    for (uint32_t index = 0, length; index + 2 < FUSES_BYTES && burnt[index]; index += 2 + length) {
        length = burnt[index + 1];
        if (index + 2 + length > FUSES_BYTES) break;
        if (burnt[index] != 0x15 || length < 6 || burnt[index + 2] != 8) continue;
        const uint8_t *text = burnt + index + 6, *end = burnt + index + 2 + length;
        while (text < end && *text) text++;             // what is said of the chip; behind it, of the board
        for (text++; text + 2 < end && *text; text++) {
            if (text[0] != 'V' || text[1] != '=') continue;
            uint32_t count = 0;
            for (text += 2; text < end && *text && *text != ' ' && *text != '/' && count < sizeof maker - 1; text++) maker[count++] = (char)*text;
            maker[count] = 0;
            return 1;
        }
    }
    kernelPrint("Bluetooth: the chip does not say which it is\n");
    return 0;
}

int openBluetoothFile(const char *kind, Location *location, uint32_t *length) {
    char path[80];
    StrataNodeInformation information;
    uint32_t boardLength = 0;
    const char *board = readDeviceTree("arm-io/wlan", "module-instance", &boardLength);
    if (!board || !boardLength || boardLength > 16 || board[boardLength - 1]) return -X51ErrorNotFound;
    formatText(path, sizeof path, "/System/Firmware/%s-bluetooth-%s.%s", board, maker, kind);
    int status = openVolumeNode(path, location, &information);
    if (status < 0) { kernelPrint("Bluetooth: %s is missing\n", path); return status; }
    *length = information.size;
    return 0;
}

static int waitForChip(PhysicalAddress place, uint32_t wanted, uint32_t patience, const char *what) {
    for (uint32_t waited = 0; waited < patience; waited += 2) {
        if (!linkIsThere()) return -X51ErrorDevice;
        if (readDevice(place) == wanted) return 0;
        sleepMilliseconds(2);
    }
    kernelPrint("Bluetooth: %s: stage %x, state %x\n", what, readDevice(STAGE), readDevice(STATE));
    return -X51ErrorTimedOut;
}

static int loadProgram(void) {
    Location location;
    uint32_t length = 0;
    int status = openBluetoothFile("bin", &location, &length);
    if (status < 0) return status;
    if (length > PROGRAM_LIMIT) status = -X51ErrorFileTooLarge;
    for (uint32_t offset = 0, count; offset < length && status >= 0; offset += count) {
        count = length - offset < 32768 ? length - offset : 32768;
        status = readVolumeNode(location, offset, shared->program + offset, count);
    }
    releaseNode(location);
    if (status < 0) return status;
    if (!linkIsThere()) return -X51ErrorDevice;
    if (readDevice(STAGE) || readDevice(STATE)) { kernelPrint("Bluetooth: the chip did not begin anew: stage %x, state %x\n", readDevice(STAGE), readDevice(STATE)); return -X51ErrorDevice; }
    writeDevice(SEEN_FROM, 0);
    writeDevice(SEEN_FROM + 4, 0);
    writeDevice(SEEN_SIZE, ALL_MEMORY);
    writeDevice(PROGRAM_LOW, seen(shared->program));
    writeDevice(PROGRAM_HIGH, 0);
    writeDevice(PROGRAM_SIZE, length);
    writeDevice(PROGRAM_BELL, 0);
    return waitForChip(STAGE, STAGE_RUNS, 5000, "the chip's program does not start");
}

// Where everything is that the program has to know before the first ring can tell it more.
static int openControl(void) {
    uint8_t *context = shared->context;
    writeNumber(context, 2, 1);
    writeNumber(context + 2, 2, 0x68);
    writeNumber(context + 4, 4, 2);
    writeNumber(context + 8, 4, seen(shared->peripheral));
    writeNumber(context + 16, 4, seen(shared->places.cameHeads));
    writeNumber(context + 24, 4, seen(shared->places.toTails));
    writeNumber(context + 32, 4, seen(shared->places.cameTails));
    writeNumber(context + 40, 4, seen(shared->places.toHeads));
    writeNumber(context + 48, 2, CHIP_CAME_COUNT);
    writeNumber(context + 50, 2, CHIP_TO_COUNT);
    writeNumber(context + 52, 4, seen(shared->controlAcks));
    writeNumber(context + 60, 4, seen(shared->controls));
    writeNumber(context + 68, 2, ITEM_COUNT);
    writeNumber(context + 70, 2, CONTROL_ACK_COUNT);
    writeNumber(context + 72, 2, toRings[ToControl].bell);
    writeNumber(context + 74, 2, 0xFFFF);
    context[81] = CONTROL_BYTES / 4;        // in words, as follow each control
    writeDevice(STATE_WANTED, 1);
    int status = waitForChip(STATE, 1, 1000, "its program does not listen");
    if (status < 0) return status;
    writeDevice(LATER_SEEN_FROM, 0);
    writeDevice(LATER_SEEN_FROM + 4, 0);
    writeDevice(LATER_SEEN_SIZE, ALL_MEMORY);
    writeDevice(CONTEXT_LOW, seen(context));
    writeDevice(CONTEXT_HIGH, 0);
    writeDevice(STATE_WANTED, 2);
    return waitForChip(STATE, 2, 1000, "its program does not take the rings");
}

static int control(const uint8_t message[CONTROL_BYTES]) {
    uint32_t number = readPlace(&shared->places.toHeads[ToControl]);
    int status = send(ToControl, message, CONTROL_BYTES);
    for (uint32_t waited = 0; status == 0 && waited < 1000; waited++) {
        takeFromBluetooth();
        if (!isUnderWay[ToControl][number]) return 0;
        sleepMilliseconds(1);
        if (!linkIsThere()) return -X51ErrorDevice;
    }
    kernelPrint("Bluetooth: its program does not open ring %u\n", message[4]);
    return status < 0 ? status : -X51ErrorTimedOut;
}

static int openRings(void) {
    for (uint32_t ring = AckCommands; ring < CameCount; ring++) {
        Came came = cameRing(ring);
        uint8_t message[CONTROL_BYTES] = { 2, 0, (uint8_t)((came.itemBytes - ITEM_BYTES) / 4), 0, (uint8_t)ring, 0, (uint8_t)ring, 0 };
        writeNumber(message + 8, 4, seen(came.items));
        writeNumber(message + 16, 2, came.count);
        writeNumber(message + 18, 4, ~0u);
        writeNumber(message + 30, 2, ring == AckCommands || ring == CameEvents ? 1000 : 0);
        writeNumber(message + 32, 4, ~0u);
        int status = control(message);
        if (status < 0) return status;
    }
    for (uint32_t ring = ToCommands; ring < ToCount; ring++) {
        const uint8_t *items[ToCount] = { NULL, shared->commands[0], NULL, shared->sounds[0], NULL, shared->data[0], shared->rooms[0] };
        uint32_t follow = ring == ToCommands ? EVENT_BYTES : ring == ToSound ? SOUND_BYTES : 0;
        uint8_t message[CONTROL_BYTES] = { 1, 0, (uint8_t)(follow / 4), 0, (uint8_t)ring, 0, (uint8_t)ring, 0 };
        if (items[ring]) writeNumber(message + 8, 4, seen(items[ring]));
        writeNumber(message + 24, 2, ITEM_COUNT);
        writeNumber(message + 26, 2, toRings[ring].came);
        writeNumber(message + 28, 2, toRings[ring].bell);
        writeNumber(message + 30, 2, (items[ring] ? 0 : 0x80u) | (toRings[ring].isOnTime ? 0x100u : 0));
        int status = control(message);
        if (status < 0) return status;
        if (ring == FromData) for (uint32_t index = 0; index < ITEM_COUNT; index++) {
            uint8_t *item = shared->rooms[index];
            item[0] = BYTES_ARE_ELSEWHERE;
            writeNumber(item + 1, 2, DATA_ROOM);
            writeNumber(item + 4, 4, seen(shared->roomBytes[index]));
            writeNumber(item + 12, 2, index | 1 << 8);
        }
        if (toRings[ring].isFromChip) setHead(ring, FIRST_ROOM);
    }
    isRunning = 1;
    return 0;
}

int startBluetoothRings(void) {
    if (!shared && !(shared = allocatePages(SHARED_ORDER))) return -X51ErrorOutOfMemory;
    isRunning = 0;
    trouble = NULL;
    if (!reachBluetooth(physicalAddress(shared), PAGE_SIZE << SHARED_ORDER)) return -X51ErrorDevice;
    linkAge = radioLinkAge();
    if (!linkIsThere()) return -X51ErrorDevice;
    memset(shared, 0, sizeof *shared);
    memset(isUnderWay, 0, sizeof isUnderWay);
    writeBluetoothHead(HEAD_WINDOW_1, 0x18002000);
    writeBluetoothHead(HEAD_WINDOW_2, 0x1810A000);
    writeBluetoothHead(HEAD_SECOND_WINDOW_1, 0x18011000);
    writeBluetoothHead(HEAD_SECOND_WINDOW_2, 0x18107000);
    writeBluetoothHead(HEAD_MEMORY_WINDOW, 0x19000000);
    writeBluetoothHead(HEAD_SUBSYSTEM, readBluetoothHead(HEAD_SUBSYSTEM) | 1u << 16);
    if (!readMaker()) return -X51ErrorNotFound;
    int status = loadProgram();
    if (status == 0) status = openControl();
    if (status == 0) status = openRings();
    if (status < 0 && linkIsThere()) tellRadioTranslation();
    return status;
}
