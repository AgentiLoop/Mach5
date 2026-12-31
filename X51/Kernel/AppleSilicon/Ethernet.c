// The Ethernet socket of a Mac mini: Broadcom's BCM57762 on PCI Express (PciExpress.c), with the chip that has the cable (the
// "PHY") inside.
//
// As with the Raspberry Pi's, a kernel process looks after it and not interrupts: once a millisecond while there is traffic.
// Rings and frames are in memory that only this chip sees. Each ring has more places than there are buffers, and what a place
// says of its buffer never changes: so a buffer is given back by counting on.
//
// Where registers are, what their bits do, and which values the chip needs is known from the drivers of OpenBSD and FreeBSD.
#include "Peripherals.h"

#define REGISTER(offset)        (ETHERNET_ADDRESS + (offset))
#define CABLE_MODE              REGISTER(0x400)
#define CABLE_EVENTS            REGISTER(0x404)
#define OWN_ADDRESS_HIGH        REGISTER(0x410)     // its first two bytes
#define OWN_ADDRESS_LOW         REGISTER(0x414)
#define SEND_CHANCE             REGISTER(0x438)     // how long it waits after a collision
#define RECEIVE_LONGEST         REGISTER(0x43C)
#define CHIP_COMMAND            REGISTER(0x44C)
#define CHIP_MODE               REGISTER(0x454)
#define SEND_MODE               REGISTER(0x45C)
#define SEND_GAPS               REGISTER(0x464)
#define RECEIVE_MODE            REGISTER(0x468)
#define RECEIVE_GROUPS          REGISTER(0x470)     // four: which groups' frames are for this computer
#define RECEIVE_RULES           REGISTER(0x500)
#define RECEIVE_AT_LOW          REGISTER(0x504)
#define RECEIVE_LISTS_MODE      REGISTER(0x2000)
#define RECEIVE_LISTS           REGISTER(0x2010)
#define GIVEN_RING              REGISTER(0x2450)    // high and low address, size, and where the chip has its copy
#define GIVEN_AT_ONCE           REGISTER(0x2C18)
#define GIVEN_LOW               REGISTER(0x2D00)
#define PADS                    REGISTER(0x3668)
#define REPORT_MODE             REGISTER(0x3C00)
#define REPORT_RECEIVED_TIME    REGISTER(0x3C08)    // in microseconds
#define REPORT_SENT_TIME        REGISTER(0x3C0C)
#define REPORT_RECEIVED_COUNT   REGISTER(0x3C10)    // or after so many
#define REPORT_SENT_COUNT       REGISTER(0x3C14)
#define REPORT_RECEIVED_COUNT_2 REGISTER(0x3C20)    // the same while its interrupt is being handled, as here always
#define REPORT_SENT_COUNT_2     REGISTER(0x3C24)
#define REPORT_ADDRESS          REGISTER(0x3C38)    // high, low
#define ARBITER_MODE            REGISTER(0x4000)
#define BUFFERS_MODE            REGISTER(0x4400)
#define BUFFERS_FOR_READING     REGISTER(0x4410)
#define BUFFERS_FOR_CABLE       REGISTER(0x4414)
#define BUFFERS_ENOUGH          REGISTER(0x4418)
#define PLACES_LOW              REGISTER(0x4434)
#define PLACES_ENOUGH           REGISTER(0x4438)
#define READER_MODE             REGISTER(0x4800)
#define READER_LIMITS           REGISTER(0x4900)
#define WRITER_MODE             REGISTER(0x4C00)
#define QUEUES_RESET            REGISTER(0x5C00)
#define GENERAL_MODE            REGISTER(0x6800)
#define GENERAL_SETTINGS        REGISTER(0x6804)
#define FAST_START              REGISTER(0x6894)
#define STORE_LOCK              REGISTER(0x7020)
#define CHIP_MEMORY_WINDOW      REGISTER(0x8000)    // the first of its memory: what it knows of the rings
#define SEND_RING               (CHIP_MEMORY_WINDOW + 0x100)
#define RECEIVED_RING           (CHIP_MEMORY_WINDOW + 0x200)
#define RING_KNOWN_BYTES        16u

// Told by the processor: up to where.
#define TELL_INTERRUPT          REGISTER(0x204)
#define TELL_GIVEN              REGISTER(0x26C)
#define TELL_TAKEN              REGISTER(0x284)     // one every 8 bytes, for each of the rings
#define TELL_SENT               REGISTER(0x304)
#define TELL_SENT_INSIDE        REGISTER(0x384)     // a ring in the chip's own memory, which is not used

#define RUNS                    2u                  // of every ..._MODE
#define CABLE_ONE_WAY           2u                  // at a time
#define CABLE_SPEED             0xCu
#define CABLE_SLOW              4u                  // 10 and 100 Mb/s
#define CABLE_GIGABIT           8u
#define CABLE_COUNTS            0xD800u             // counts what goes by, from 0 on
#define CABLE_MOVES_FRAMES      0xE00000u
#define CABLE_ALL_EVENTS        0x401018u
#define CHIP_WRITES             (1u << 26)
#define CHIP_READS              (2u << 26)
#define CHIP_FAILED             (1u << 28)
#define CHIP_IS_BUSY            (1u << 29)
#define CHIP_NUMBER             1u
#define CHIP_CLOCK              0x8000u
#define SEND_DOES_NOT_HANG      0x100u
#define RECEIVE_LEAVES_TAGS     0x400u
#define REPORT_IS_SHORT         0x100u              // 32 bytes
#define REPORT_NOW              8u
#define ALL_ERRORS              0x3FCu
#define READER_LONG_BURSTS      0x30000u
#define READER_NOT_TOO_FAR      4u
#define WRITER_IN_ORDER         0x20000000u
#define GENERAL_ORDER           0x34u               // of bytes and words, for a processor like this one
#define GENERAL_RINGS_OUTSIDE   0x20000u
#define GENERAL_PLAIN_SUMS      0x100000u
#define GENERAL_DRIVER_RUNS     0x10000u
#define SETTING_RESET           1u
#define SETTING_CLOCK           0x82u
#define SETTING_KEEPS_LINK      (1u << 29)
#define PADS_HALF               0x40000u
#define STORE_ASKED             2u
#define STORE_GRANTED           0x200u

// In the head that every PCI device has.
#define HEAD_COMMAND            0x04u
#define HEAD_CACHE_LINE         0x0Cu
#define HEAD_LIST               0x34u               // of what more it has
#define HEAD_CONTROL            0x68u
#define HEAD_TRANSFERS          0x6Cu
#define HEAD_STATE              0x70u
#define HEAD_WINDOW             0x7Cu
#define HEAD_WINDOW_DATA        0x84u
#define HEAD_KIND               0xFCu
#define IS_EXPRESS              0x10u               // in the list
#define EXPRESS_CAN             4u
#define EXPRESS_CONTROL         8u
#define EXPRESS_REORDERS        0x810u              // or says that no cache has to be looked into
#define EXPRESS_SIZES           0x70E0u
#define EXPRESS_READS_4096      0x5000u
#define EXPRESS_ERRORS          0xF0000u
#define CONTROL_AT_RESET        0x9Au
#define CONTROL_QUIET           0x8Bu               // no interrupts
#define STATE_AT_RESET          0x60u
#define TRANSFERS               0x76000000u
#define TRANSFERS_SMALL         (3u << 19)          // where the chip starts writing: a part of 128 bytes, or 256
#define TRANSFERS_LARGE         (7u << 19)

#define KIND_57765              0x57785u
#define KIND_57765_FIRST        0x577850u
#define KIND_57766              0x57766u            // the BCM57762 too
#define START_PLACE             0xB50u              // in the chip's memory: its own program turns the letters around when it is done
#define START_LETTERS           0x4B657654u

// MARK: - What both see

typedef struct { uint32_t high, low; uint16_t length, number, marks, kind; uint32_t sums, tags, unused, own; } ReceivePlace;
typedef struct { uint32_t high, low; uint16_t marks, length; uint32_t tags; } SendPlace;
#define PLACE_IS_LAST           4u                  // of a frame. Here all are
#define PLACE_HAS_ERROR         0x400u
#define RING_IS_OFF             2u

#define RING_PLACES 512u        // in every ring
#define RECEIVE_BUFFERS 256u
#define SEND_BUFFERS 64u
#define BUFFER_BYTES 2048u
#define LONGEST_ON_CABLE 1522u  // with a tag and the checksum
#define CHECKSUM_BYTES 4u
#define MAC_PAGE 0x4000u

static struct {
    ReceivePlace given[RING_PLACES], received[RING_PLACES];
    SendPlace sent[RING_PLACES];
    struct { uint32_t state, tag, unused[2]; uint16_t received, sent; uint32_t more[3]; } report;   // where the chip is in the last two
    uint8_t receiveBuffers[RECEIVE_BUFFERS][BUFFER_BYTES] __attribute__((aligned(MAC_PAGE)));
    uint8_t sendBuffers[SEND_BUFFERS][BUFFER_BYTES];
} shared __attribute__((aligned(MAC_PAGE)));
_Static_assert(sizeof(ReceivePlace) == 32 && sizeof(SendPlace) == 16 && sizeof shared.report == 32, "the chip's layout");
_Static_assert(RING_PLACES % RECEIVE_BUFFERS == 0 && RING_PLACES % SEND_BUFFERS == 0 && sizeof shared % MAC_PAGE == 0, "places keep their buffers");

static uint32_t nextGiven, nextReceived, nextSent;
static int isRunning, isListening;
static uint32_t cable;          // megabits a second, and 1 more where both ways are used at once; 0: there is none
static uint64_t lastTraffic;

static uint32_t chipAddress(const void *memory) { return ETHERNET_SEES_MEMORY_AT + (uint32_t)((const uint8_t *)memory - (const uint8_t *)&shared); }
static void settleOrder(void) { __asm__ volatile("dsb sy" ::: "memory"); }
static void changeRegister(PhysicalAddress address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }
static uint32_t chipReceived(void) { return *(volatile uint16_t *)&shared.report.received % RING_PLACES; }
static uint32_t chipSent(void) { return *(volatile uint16_t *)&shared.report.sent % RING_PLACES; }

static int waitForRegister(PhysicalAddress address, uint32_t bits, uint32_t wanted, uint32_t milliseconds) {
    for (uint32_t waited = 0; (readDevice(address) & bits) != wanted; waited++) {
        if (waited == milliseconds) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}

static uint32_t readChipMemory(uint32_t place) {
    writeEthernetHead(HEAD_WINDOW, place);
    uint32_t value = readEthernetHead(HEAD_WINDOW_DATA);
    writeEthernetHead(HEAD_WINDOW, 0);
    return value;
}
static void writeChipMemory(uint32_t place, uint32_t value) {
    writeEthernetHead(HEAD_WINDOW, place);
    writeEthernetHead(HEAD_WINDOW_DATA, value);
    writeEthernetHead(HEAD_WINDOW, 0);
}

// MARK: - The chip at the cable

enum { ChipControl = 0, ChipStatus = 1, ChipIdentifier = 2, ChipOffer = 4, ChipGigabitOffer = 9, ChipMore = 0x18, ChipResult = 0x19, ChipInterruptsOff = 0x1B };

static uint32_t useChip(uint32_t place, uint32_t operation, uint32_t value) {
    writeDevice(CHIP_COMMAND, CHIP_IS_BUSY | operation | CHIP_NUMBER << 21 | place << 16 | value);
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(5);
    uint32_t answer;
    while ((answer = readDevice(CHIP_COMMAND)) & CHIP_IS_BUSY) if (readTimeBase() > limit) return 0xFFFF;
    return answer & CHIP_FAILED ? 0xFFFF : answer & 0xFFFF;
}
static uint32_t readChip(uint32_t place) { return useChip(place, CHIP_READS, 0); }
static void writeChip(uint32_t place, uint32_t value) { useChip(place, CHIP_WRITES, value); }

static int startChip(void) {
    uint32_t high = readChip(ChipIdentifier), low = readChip(ChipIdentifier + 1);
    if (high == 0xFFFF || (high == 0 && low == 0)) { kernelPrint("Ethernet: nothing answers at the cable\n"); return 0; }
    writeChip(ChipControl, 0x8000);
    for (uint32_t waited = 0; readChip(ChipControl) & 0x8000; waited++) {
        if (waited == 500) { kernelPrint("Ethernet: the cable's chip stays in reset\n"); return 0; }
        sleepMilliseconds(1);
    }
    writeChip(ChipMore, 0x7007);            // a cable with only two good pairs still does 100 Mb/s
    writeChip(ChipMore, 0x8007 | (readChip(ChipMore) & 0x7FF8) | 0x10);
    writeChip(ChipInterruptsOff, 0xFF00);
    writeChip(ChipOffer, 0x01E1);           // 10 and 100 Mb/s
    writeChip(ChipGigabitOffer, 0x0200);    // 1000, both ways at once
    writeChip(ChipControl, 0x1200);         // agree with the other end
    kernelPrint("Ethernet: cable's chip %x\n", high << 16 | low);
    return 1;
}

static uint32_t readCable(void) {
    readChip(ChipStatus);                   // the first reading tells of the past
    uint32_t status = readChip(ChipStatus);
    if (status == 0xFFFF || (status & 0x24) != 0x24) return 0;
    uint32_t result = readChip(ChipResult) >> 8 & 7;
    if (!result) return 0;
    return (result >= 6 ? 1000 : result >= 3 ? 100 : 10) + (result == 7 || result == 5 || result == 2);
}

// MARK: - The start

// Everything in it begins anew.
static int resetController(uint32_t express) {
    uint32_t command = readEthernetHead(HEAD_COMMAND) & 0xFFFF, cacheLine = readEthernetHead(HEAD_CACHE_LINE);
    writeEthernetHead(HEAD_CONTROL, CONTROL_AT_RESET);
    writeDevice(STORE_LOCK, STORE_ASKED);   // so that its own program is not reading there. A Mac's has no such store, and it may not answer
    waitForRegister(STORE_LOCK, STORE_GRANTED, STORE_GRANTED, 160);
    writeDevice(FAST_START, 0);
    writeChipMemory(START_PLACE, START_LETTERS);
    writeDevice(GENERAL_SETTINGS, SETTING_KEEPS_LINK);
    writeDevice(GENERAL_SETTINGS, SETTING_KEEPS_LINK | SETTING_CLOCK | SETTING_RESET);
    sleepMilliseconds(100);                 // until then it must not be asked for anything

    uint32_t control = readEthernetHead(express + EXPRESS_CONTROL);
    if (control == ~0u) { kernelPrint("Ethernet: the controller is gone after its reset\n"); return 0; }
    writeEthernetHead(express + EXPRESS_CONTROL, (control & ~(EXPRESS_REORDERS | EXPRESS_SIZES)) | EXPRESS_READS_4096 | EXPRESS_ERRORS);
    writeEthernetHead(HEAD_CONTROL, CONTROL_AT_RESET);
    writeEthernetHead(HEAD_STATE, STATE_AT_RESET);
    writeEthernetHead(HEAD_CACHE_LINE, cacheLine);
    writeEthernetHead(HEAD_COMMAND, command);
    writeDevice(ARBITER_MODE, RUNS);
    writeDevice(GENERAL_MODE, GENERAL_ORDER);
    // Without a program of its own nobody turns the letters around; then this is only time for it to settle.
    for (uint32_t waited = 0; waited < 1000 && readChipMemory(START_PLACE) != ~START_LETTERS; waited++) sleepMilliseconds(1);
    return 1;
}

static void tellRing(PhysicalAddress ring, const void *places, uint32_t size, uint32_t inside) {
    writeDevice(ring, 0);
    writeDevice(ring + 4, places ? chipAddress(places) : 0);
    writeDevice(ring + 12, inside);
    writeDevice(ring + 8, size);
}

static void fillRings(void) {
    memset(&shared, 0, sizeof shared);
    for (uint32_t index = 0; index < RING_PLACES; index++) {
        shared.given[index] = (ReceivePlace){ .low = chipAddress(shared.receiveBuffers[index % RECEIVE_BUFFERS]), .length = LONGEST_ON_CABLE, .number = (uint16_t)index, .marks = PLACE_IS_LAST };
        shared.sent[index] = (SendPlace){ .low = chipAddress(shared.sendBuffers[index % SEND_BUFFERS]), .marks = PLACE_IS_LAST };
    }
    nextGiven = nextReceived = nextSent = 0;
    settleOrder();
}

static int startController(void) {
    uint32_t kind = readEthernetHead(HEAD_CONTROL) >> 16, express = readEthernetHead(HEAD_LIST) & 0xFC;
    if (kind >> 12 == 15) kind = readEthernetHead(HEAD_KIND);
    else kind = 0;
    kernelPrint("Ethernet: controller %x\n", kind);
    if (kind >> 12 != KIND_57766 && kind >> 12 != KIND_57765) { kernelPrint("Ethernet: there is no driver for it\n"); return 0; }
    for (uint32_t count = 0; express && (readEthernetHead(express) & 0xFF) != IS_EXPRESS; count++) express = count < 48 ? readEthernetHead(express) >> 8 & 0xFC : 0;
    if (!express) { kernelPrint("Ethernet: the controller does not know PCI Express\n"); return 0; }
    if (!resetController(express)) return 0;
    fillRings();                            // it no longer writes there

    writeEthernetHead(HEAD_CONTROL, CONTROL_QUIET);
    for (uint32_t place = 0x300; place < 0xB50; place += 4) writeChipMemory(place, 0);     // its counts and its report
    if (kind >> 8 != KIND_57765_FIRST >> 4) changeRegister(PADS, 0, PADS_HALF);     // else sending may hang
    writeEthernetHead(HEAD_TRANSFERS, TRANSFERS | (readEthernetHead(express + EXPRESS_CAN) & 7 ? TRANSFERS_LARGE : TRANSFERS_SMALL));
    writeDevice(GENERAL_MODE, GENERAL_ORDER | GENERAL_RINGS_OUTSIDE | GENERAL_PLAIN_SUMS);
    writeDevice(GENERAL_SETTINGS, SETTING_CLOCK);

    writeDevice(BUFFERS_FOR_READING, 0);
    writeDevice(BUFFERS_FOR_CABLE, 0x2A);
    writeDevice(BUFFERS_ENOUGH, 0xA0);
    writeDevice(PLACES_LOW, 5);
    writeDevice(PLACES_ENOUGH, 10);
    writeDevice(BUFFERS_MODE, RUNS);
    if (!waitForRegister(BUFFERS_MODE, RUNS, RUNS, 20)) { kernelPrint("Ethernet: the controller has no buffers\n"); return 0; }
    writeDevice(QUEUES_RESET, ~0u);
    writeDevice(QUEUES_RESET, 0);
    if (!waitForRegister(QUEUES_RESET, ~0u, 0, 20)) { kernelPrint("Ethernet: the controller's queues stay in reset\n"); return 0; }

    tellRing(GIVEN_RING, shared.given, RING_PLACES << 16 | 1536 << 2, 0x6000);
    writeDevice(TELL_GIVEN, 0);
    writeDevice(GIVEN_AT_ONCE, 8);
    writeDevice(GIVEN_LOW, 4);
    for (uint32_t ring = 0; ring < 2; ring++) tellRing(SEND_RING + ring * RING_KNOWN_BYTES, NULL, RING_IS_OFF, 0);
    tellRing(SEND_RING, shared.sent, RING_PLACES << 16, 0x4000);
    for (uint32_t ring = 0; ring < 4; ring++) {
        tellRing(RECEIVED_RING + ring * RING_KNOWN_BYTES, NULL, RING_PLACES << 16 | RING_IS_OFF, 0);
        writeDevice(TELL_TAKEN + ring * 8, 0);
    }
    tellRing(RECEIVED_RING, shared.received, RING_PLACES << 16, 0);

    uint8_t own[6];
    readCableAddress(own);
    writeDevice(SEND_CHANCE, (uint32_t)(own[0] + own[1] + own[2] + own[3] + own[4] + own[5]) & 0x3FF);
    writeDevice(SEND_GAPS, 0x2620);
    writeDevice(RECEIVE_RULES, 8);          // no rules: all to the first ring
    writeDevice(RECEIVE_LISTS, 0x181);

    writeDevice(REPORT_MODE, 0);
    if (!waitForRegister(REPORT_MODE, RUNS, 0, 20)) { kernelPrint("Ethernet: the controller does not stop its reports\n"); return 0; }
    writeDevice(REPORT_RECEIVED_TIME, 20);
    writeDevice(REPORT_SENT_TIME, 20);
    writeDevice(REPORT_RECEIVED_COUNT, 1);
    writeDevice(REPORT_SENT_COUNT, 1);
    writeDevice(REPORT_RECEIVED_COUNT_2, 1);
    writeDevice(REPORT_SENT_COUNT_2, 1);
    writeDevice(REPORT_ADDRESS, 0);
    writeDevice(REPORT_ADDRESS + 4, chipAddress(&shared.report));
    writeDevice(REPORT_MODE, RUNS | REPORT_IS_SHORT);

    writeDevice(REGISTER(0x3000), RUNS | 4);        // places for received frames are complete, and errors are told
    writeDevice(RECEIVE_LISTS_MODE, RUNS);
    writeDevice(CABLE_MODE, CABLE_MOVES_FRAMES | CABLE_COUNTS | CABLE_SLOW);
    sleepMilliseconds(1);
    writeDevice(WRITER_MODE, RUNS | ALL_ERRORS | WRITER_IN_ORDER);
    sleepMilliseconds(1);
    changeRegister(READER_LIMITS, 0, READER_NOT_TOO_FAR);
    writeDevice(READER_MODE, RUNS | ALL_ERRORS | READER_LONG_BURSTS);
    sleepMilliseconds(1);
    // Received frames, places for them, and both; then sent places are done, sent frames are, frames and places begin, and which ring.
    static const uint16_t parts[] = { 0x2800, 0x2C00, 0x2400, 0x1C00, 0x1000, 0x0C00, 0x1800, 0x1400 };
    for (uint32_t index = 0; index < sizeof parts / sizeof *parts; index++) writeDevice(REGISTER(parts[index]), RUNS);
    writeDevice(CABLE_EVENTS, CABLE_ALL_EVENTS);
    writeDevice(CHIP_MODE, CHIP_CLOCK | CHIP_NUMBER << 5);
    sleepMilliseconds(1);

    writeDevice(RECEIVE_LONGEST, LONGEST_ON_CABLE);
    writeDevice(OWN_ADDRESS_HIGH, (uint32_t)own[0] << 8 | own[1]);
    writeDevice(OWN_ADDRESS_LOW, (uint32_t)own[2] << 24 | (uint32_t)own[3] << 16 | (uint32_t)own[4] << 8 | own[5]);
    for (uint32_t index = 0; index < 4; index++) writeDevice(RECEIVE_GROUPS + index * 4, 0);
    writeDevice(TELL_SENT, 0);
    writeDevice(TELL_SENT_INSIDE, 0);
    nextGiven = RECEIVE_BUFFERS;
    writeDevice(TELL_GIVEN, nextGiven);
    writeDevice(SEND_MODE, RUNS | SEND_DOES_NOT_HANG);
    sleepMilliseconds(1);
    writeDevice(RECEIVE_MODE, RUNS | RECEIVE_LEAVES_TAGS);
    writeDevice(RECEIVE_AT_LOW, 1);
    changeRegister(GENERAL_MODE, 0, GENERAL_DRIVER_RUNS);
    writeDevice(TELL_INTERRUPT, 1);         // being handled, for good
    isRunning = startChip();
    return isRunning;
}

// MARK: - For Board.c

static uint8_t ownAddress[6];

int hasEthernet(void) {
    static int isKnown;
    if (!isKnown && openDeviceTree()) {
        uint32_t length = 0;
        const uint8_t *told = readDeviceTree("arm-io/apcie/pci-bridge2/lan-1gb", "local-mac-address", &length);
        if (told && length == sizeof ownAddress) { memcpy(ownAddress, told, sizeof ownAddress); isKnown = 1; }
    }
    return isKnown;
}
void readCableAddress(uint8_t address[6]) { hasEthernet(); memcpy(address, ownAddress, sizeof ownAddress); }

static int isFrameWaiting(void) { return isRunning && chipReceived() != nextReceived; }

void sendEthernetFrame(const uint8_t *frame, uint32_t length) {
    if (!isRunning || !cable || length > LONGEST_ON_CABLE - CHECKSUM_BYTES) return;
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(2);
    while ((nextSent - chipSent()) % RING_PLACES >= SEND_BUFFERS) if (readTimeBase() > limit) return;      // it is lost, as on a bad cable
    memcpy(shared.sendBuffers[nextSent % SEND_BUFFERS], frame, length);
    shared.sent[nextSent].length = (uint16_t)length;
    nextSent = (nextSent + 1) % RING_PLACES;
    settleOrder();
    writeDevice(TELL_SENT, nextSent);
    lastTraffic = readTimeBase();
}

uint32_t receiveEthernetFrame(uint8_t *frame) {
    while (isFrameWaiting()) {
        settleOrder();
        const ReceivePlace *place = &shared.received[nextReceived];
        uint32_t length = place->length;    // with the checksum
        int isWhole = (place->marks & (PLACE_IS_LAST | PLACE_HAS_ERROR)) == PLACE_IS_LAST && length > CHECKSUM_BYTES && length <= LONGEST_ON_CABLE;
        if (isWhole) memcpy(frame, shared.receiveBuffers[place->number % RECEIVE_BUFFERS], length - CHECKSUM_BYTES);
        nextReceived = (nextReceived + 1) % RING_PLACES;
        nextGiven = (nextGiven + 1) % RING_PLACES;
        lastTraffic = readTimeBase();
        if (nextReceived % 32 == 0 || !isFrameWaiting()) {
            settleOrder();
            writeDevice(TELL_TAKEN, nextReceived);
            writeDevice(TELL_GIVEN, nextGiven);
        }
        if (isWhole) return length - CHECKSUM_BYTES;
    }
    return 0;
}

void listenForEthernetFrames(void) {
    isListening = 1;
    if (isFrameWaiting()) { isListening = 0; framesHaveArrived(); }
}

// MARK: - The process

#define LOOKS_AT_CABLE_MILLISECONDS 250u
#define IDLE_MILLISECONDS 4u
#define STUCK_MILLISECONDS 2000u

static void takeCable(uint32_t now) {
    if (now == cable) return;
    int wasThere = cable != 0;
    if (now) {
        changeRegister(CABLE_MODE, CABLE_SPEED | CABLE_ONE_WAY, (now >= 1000 ? CABLE_GIGABIT : CABLE_SLOW) | (now & 1 ? 0 : CABLE_ONE_WAY));
        kernelPrint("Ethernet: %u megabits a second%s\n", (unsigned)(now & ~1u), now & 1 ? "" : ", one way at a time");
    } else kernelPrint("Ethernet: the cable is unplugged\n");
    cable = now;
    if (wasThere != (now != 0)) linkHasChanged(LinkCable, now != 0);
}

static int sendingIsStuck(uint64_t now) {
    static uint32_t before;
    static uint64_t since;
    uint32_t sent = chipSent();
    if (sent != before || sent == nextSent || !cable) { before = sent; since = now; }
    return now - since > ticksFromMilliseconds(STUCK_MILLISECONDS);
}

static void runEthernet(void) {
    uint64_t nextLook = 0;
    linkHasChanged(LinkCable, 0);
    if (!reachEthernet(physicalAddress(&shared), sizeof shared) || !startController()) { tellEthernetTranslation(); endKernelProcess(); }
    for (;;) {
        uint64_t now = readTimeBase();
        if (now >= nextLook) { takeCable(readCable()); nextLook = now + ticksFromMilliseconds(LOOKS_AT_CABLE_MILLISECONDS); }
        if (cable) writeDevice(REPORT_MODE, RUNS | REPORT_IS_SHORT | REPORT_NOW);
        if (isListening && isFrameWaiting()) { isListening = 0; framesHaveArrived(); }
        if (sendingIsStuck(now)) {
            kernelPrint("Ethernet: nothing is sent any more; the controller starts again\n");
            tellEthernetTranslation();
            isRunning = 0;
            takeCable(0);
            if (!startController()) endKernelProcess();
        }
        sleepMilliseconds(cable && now - lastTraffic < ticksFromMilliseconds(200) ? 1 : IDLE_MILLISECONDS);
    }
}

void startEthernet(void) { if (hasEthernet()) startKernelProcess("Ethernet", runEthernet); }
