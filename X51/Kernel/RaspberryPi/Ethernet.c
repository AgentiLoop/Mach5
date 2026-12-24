// Ethernet: a Cadence GEM, on the Pi 5 in RP1, and the chip that has the cable (the "PHY").
//
// As with the USB, a kernel process looks after it and not interrupts: once a millisecond while
// there is traffic. The rings and frames are in the memory that is not cached.
#include "UsbController.h"

#ifdef ETHERNET_ADDRESS

#define NETWORK_CONTROL         (ETHERNET_ADDRESS + 0x000)
#define NETWORK_SETTINGS        (ETHERNET_ADDRESS + 0x004)
#define NETWORK_STATUS          (ETHERNET_ADDRESS + 0x008)
#define MEMORY_SETTINGS         (ETHERNET_ADDRESS + 0x010)
#define SEND_STATUS             (ETHERNET_ADDRESS + 0x014)
#define RECEIVE_RING            (ETHERNET_ADDRESS + 0x018)
#define SEND_RING               (ETHERNET_ADDRESS + 0x01C)
#define RECEIVE_STATUS          (ETHERNET_ADDRESS + 0x020)
#define INTERRUPTS_OFF          (ETHERNET_ADDRESS + 0x02C)
#define CABLE_CHIP              (ETHERNET_ADDRESS + 0x034)
#define RECEIVE_EARLY           (ETHERNET_ADDRESS + 0x044)
#define BUS_PIPES               (ETHERNET_ADDRESS + 0x054)
#define OWN_ADDRESS_LOW         (ETHERNET_ADDRESS + 0x088)
#define OWN_ADDRESS_HIGH        (ETHERNET_ADDRESS + 0x08C)
#define DESIGN_1                (ETHERNET_ADDRESS + 0x280)
#define DESIGN_6                (ETHERNET_ADDRESS + 0x294)
#define MORE_SEND_RING(queue)   (ETHERNET_ADDRESS + 0x440 + ((queue) - 1) * 4)
#define MORE_RECEIVE_RING(queue) (ETHERNET_ADDRESS + 0x480 + ((queue) - 1) * 4)
#define SEND_RINGS_HIGH         (ETHERNET_ADDRESS + 0x4C8)
#define RECEIVE_RINGS_HIGH      (ETHERNET_ADDRESS + 0x4D4)
#define MORE_INTERRUPTS_OFF(queue) (ETHERNET_ADDRESS + 0x620 + ((queue) - 1) * 4)
#define QUEUE_LIMIT             8u

#define CONTROL_RECEIVES        0x004u
#define CONTROL_SENDS           0x008u
#define CONTROL_CABLE_CHIP      0x010u
#define CONTROL_CLEAR_COUNTS    0x020u
#define CONTROL_SEND_NOW        0x200u
#define SETTING_100_MEGABITS    (1u << 0)
#define SETTING_BOTH_WAYS       (1u << 1)   // at once
#define SETTING_1536_BYTES      (1u << 8)
#define SETTING_GIGABIT         (1u << 10)
#define SETTING_NO_CHECKSUM     (1u << 17)  // it is not part of what is received
#define SETTING_CHIP_CLOCK      (5u << 18)  // to the cable's chip: a 96th of the bus clock
#define SETTING_BUS_WIDTH(code) ((code) << 21)
#define STATUS_CHIP_IDLE        4u
#define MEMORY_BURSTS           16u
#define MEMORY_ALL_BUFFERS      (7u << 8)
#define MEMORY_DROP_WHEN_FULL   (1u << 24)
#define MEMORY_WIDE_ADDRESSES   (1u << 30)
#define SENDING                 0x08u
#define SENDING_FAILED          0x154u      // too many collisions, the bus, an underrun, or the reply of the bus

// A frame's place in a ring.
typedef struct { uint32_t low, control, high, unused; } Place;
#define RECEIVED                1u          // in `low`
#define RECEIVE_RING_ENDS       2u
#define RECEIVED_WHOLE          0xC000u     // it begins and ends here
#define SENT                    0x80000000u // in `control`
#define SEND_RING_ENDS          0x40000000u
#define SEND_LAST_PART          0x8000u

#define RECEIVE_COUNT 128u
#define SEND_COUNT 64u
#define BUFFER_BYTES 2048u
_Static_assert((RECEIVE_COUNT + SEND_COUNT + 2) * sizeof(Place) <= PAGE_SIZE, "the rings are one page");

static Place *receiveRing, *sendRing;
static uint8_t *receiveBuffers, *sendBuffers;
static uint32_t nextReceived, nextSent, oldestSent;
static uint32_t chipNumber, chipKind;
static int isPluggedIn, isListening;
static uint64_t lastTraffic;

// MARK: - The chip at the cable. Its first registers are the same in all of them.

enum { ChipControl = 0, ChipStatus = 1, ChipIdentifier = 2, ChipOffer = 4, ChipPartner = 5, ChipGigabitOffer = 9, ChipGigabitPartner = 10, ChipOtherPlace = 13, ChipOtherData = 14 };
#define CHIP_BROADCOM_54213     0x600D84A2u // the Pi's

static int waitForChip(void) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(20);
    while (!(readDevice(NETWORK_STATUS) & STATUS_CHIP_IDLE)) if (readTimeBase() > limit) return 0;
    return 1;
}

static uint32_t useChip(uint32_t number, uint32_t place, uint32_t operation, uint32_t value) {
    if (!waitForChip()) return 0xFFFF;
    writeDevice(CABLE_CHIP, 1u << 30 | operation << 28 | number << 23 | place << 18 | 2u << 16 | value);
    return waitForChip() ? readDevice(CABLE_CHIP) & 0xFFFF : 0xFFFF;
}
static uint32_t readChip(uint32_t place) { return useChip(chipNumber, place, 2, 0); }
static void writeChip(uint32_t place, uint32_t value) { useChip(chipNumber, place, 1, value); }

static int findChip(void) {
    for (uint32_t count = 1; count <= 32; count++) {
        chipNumber = count % 32;            // 0 last: some answer to that besides their own
        uint32_t high = readChip(ChipIdentifier), low = readChip(ChipIdentifier + 1);
        if (high == 0xFFFF || (high == 0 && low == 0)) continue;
        chipKind = high << 16 | low;
        return 1;
    }
    return 0;
}

// Broadcom's own registers are behind two of them.
static void setUpBroadcom(void) {
    enum { More = 0x18, MoreSettings = 7, Shadow = 0x1C, ShadowClock = 3 };
    writeChip(More, MoreSettings << 12 | 7);
    // The clock that comes with received bits is late enough to take them by, and a cable with only two good pairs still does 100 Mb/s.
    writeChip(More, readChip(More) | 0x8000 | 0x100 | 0x10 | MoreSettings);
    writeChip(Shadow, ShadowClock << 10);
    writeChip(Shadow, 0x8000 | ShadowClock << 10 | (readChip(Shadow) & 0x3FF) | 0x200);     // and so for those sent
    writeChip(ChipOtherPlace, 7);           // no saving of power between frames: it fails on the Pi
    writeChip(ChipOtherData, 60);
    writeChip(ChipOtherPlace, 0x4007);
    writeChip(ChipOtherData, 0);
}

static void startChip(void) {
    if (chipKind == CHIP_BROADCOM_54213) setUpBroadcom();
    writeChip(ChipOffer, 0x01E1);           // 10 and 100 Mb/s
    writeChip(ChipGigabitOffer, 0x0200);    // 1000, both ways at once
    writeChip(ChipControl, 0x1200);         // agree with the other end
}

// What the two ends have agreed on: megabits a second, 0 as long as there is no cable.
static uint32_t readSpeed(int *isBothWays) {
    readChip(ChipStatus);                   // the first reading tells of the past
    uint32_t status = readChip(ChipStatus);
    if (status == 0xFFFF || (status & 0x24) != 0x24) return 0;
    if (chipKind == CHIP_BROADCOM_54213) {  // it says so itself, also when a bad cable makes it slower
        uint32_t mode = readChip(0x19) >> 8 & 7;
        *isBothWays = mode == 7 || mode == 5 || mode == 2;
        return mode >= 6 ? 1000 : mode >= 3 ? 100 : mode ? 10 : 0;
    }
    uint32_t common = readChip(ChipOffer) & readChip(ChipPartner);
    *isBothWays = 1;
    if (readChip(ChipGigabitOffer) & 0x200 && readChip(ChipGigabitPartner) & 0x800) return 1000;
    if (common & 0x100) return 100;
    *isBothWays = !(common & 0x80) && common & 0x40;
    return common & 0x80 ? 100 : 10;
}

// MARK: - Rings

static void setAddress(Place *place, const void *buffer, uint32_t marks) {
    uint64_t address = controllerAddress(buffer);
    place->high = (uint32_t)(address >> 32);
    settleOrder();
    place->low = (uint32_t)address | marks;
}

static void startSending(void) {
    writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) & ~CONTROL_SENDS);
    for (uint32_t index = 0; index < SEND_COUNT; index++) {
        sendRing[index].control = SENT | (index == SEND_COUNT - 1 ? SEND_RING_ENDS : 0);
        setAddress(&sendRing[index], sendBuffers + index * BUFFER_BYTES, 0);
    }
    nextSent = oldestSent = 0;
    settleOrder();
    writeDevice(SEND_STATUS, ~0u);
    writeDevice(SEND_RING, (uint32_t)controllerAddress(sendRing));
    writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) | CONTROL_SENDS);
}

static int startRings(void) {
    receiveRing = takeUsbMemory(1);
    receiveBuffers = takeUsbMemory(RECEIVE_COUNT * BUFFER_BYTES / PAGE_SIZE);
    sendBuffers = takeUsbMemory(SEND_COUNT * BUFFER_BYTES / PAGE_SIZE);
    if (!receiveRing || !receiveBuffers || !sendBuffers) return 0;
    sendRing = receiveRing + RECEIVE_COUNT;
    for (uint32_t index = 0; index < RECEIVE_COUNT; index++) setAddress(&receiveRing[index], receiveBuffers + index * BUFFER_BYTES, index == RECEIVE_COUNT - 1 ? RECEIVE_RING_ENDS : 0);
    // It may have more rings than one each way; those are over before they begin.
    Place *noneToSend = sendRing + SEND_COUNT, *noneToReceive = noneToSend + 1;
    noneToSend->control = SENT | SEND_RING_ENDS;
    noneToReceive->low = RECEIVED | RECEIVE_RING_ENDS;
    settleOrder();
    writeDevice(SEND_RINGS_HIGH, (uint32_t)(controllerAddress(sendRing) >> 32));
    writeDevice(RECEIVE_RINGS_HIGH, (uint32_t)(controllerAddress(receiveRing) >> 32));
    writeDevice(RECEIVE_RING, (uint32_t)controllerAddress(receiveRing));
    uint32_t queues = readDevice(DESIGN_6);
    for (uint32_t queue = 1; queue < QUEUE_LIMIT; queue++) {
        if (!(queues >> queue & 1)) continue;
        writeDevice(MORE_INTERRUPTS_OFF(queue), ~0u);
        writeDevice(MORE_SEND_RING(queue), (uint32_t)controllerAddress(noneToSend));
        writeDevice(MORE_RECEIVE_RING(queue), (uint32_t)controllerAddress(noneToReceive));
    }
    startSending();
    return 1;
}

static int isFrameWaiting(void) { return receiveRing && *(volatile uint32_t *)&receiveRing[nextReceived].low & RECEIVED; }

void sendEthernetFrame(const uint8_t *frame, uint32_t length) {
    if (!isPluggedIn || length > BUFFER_BYTES) return;
    volatile Place *place = &sendRing[nextSent];
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(2);
    while (!(place->control & SENT)) if (readTimeBase() > limit) return;    // it is lost, as on a bad cable
    memcpy(sendBuffers + nextSent * BUFFER_BYTES, frame, length);
    settleOrder();
    place->control = length | SEND_LAST_PART | (nextSent == SEND_COUNT - 1 ? SEND_RING_ENDS : 0);
    settleOrder();
    writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) | CONTROL_SEND_NOW);
    nextSent = (nextSent + 1) % SEND_COUNT;
    lastTraffic = readTimeBase();
}

uint32_t receiveEthernetFrame(uint8_t *frame) {
    while (isFrameWaiting()) {
        settleOrder();
        uint32_t index = nextReceived, control = receiveRing[index].control, length = control & 0xFFF;
        int isWhole = (control & RECEIVED_WHOLE) == RECEIVED_WHOLE && length <= BUFFER_BYTES;
        if (isWhole) memcpy(frame, receiveBuffers + index * BUFFER_BYTES, length);
        setAddress(&receiveRing[index], receiveBuffers + index * BUFFER_BYTES, index == RECEIVE_COUNT - 1 ? RECEIVE_RING_ENDS : 0);
        nextReceived = (index + 1) % RECEIVE_COUNT;
        lastTraffic = readTimeBase();
        if (isWhole && length) return length;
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

static void lookAtCable(void) {
    int isBothWays = 0;
    uint32_t speed = readSpeed(&isBothWays);
    if ((speed != 0) == isPluggedIn) return;
    if (speed) {
        uint32_t settings = readDevice(NETWORK_SETTINGS) & ~(SETTING_100_MEGABITS | SETTING_BOTH_WAYS | SETTING_GIGABIT);
        writeDevice(NETWORK_SETTINGS, settings | (speed == 1000 ? SETTING_GIGABIT : speed == 100 ? SETTING_100_MEGABITS : 0) | (isBothWays ? SETTING_BOTH_WAYS : 0));
        startSending();
        writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) | CONTROL_RECEIVES);
        kernelPrint("Ethernet: %u megabits a second%s\n", (unsigned)speed, isBothWays ? "" : ", one way at a time");
    } else {
        writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) & ~(CONTROL_RECEIVES | CONTROL_SENDS));
        kernelPrint("Ethernet: the cable is unplugged\n");
    }
    isPluggedIn = speed != 0;
    linkHasChanged(LinkCable, isPluggedIn);
}

// Sending stops at a frame that failed, and may miss being told of one more just as it ends.
static void tendSending(void) {
    if (readDevice(SEND_STATUS) & SENDING_FAILED) { startSending(); return; }
    while (oldestSent != nextSent && *(volatile uint32_t *)&sendRing[oldestSent].control & SENT) oldestSent = (oldestSent + 1) % SEND_COUNT;
    if (oldestSent != nextSent && !(readDevice(SEND_STATUS) & SENDING)) writeDevice(NETWORK_CONTROL, readDevice(NETWORK_CONTROL) | CONTROL_SEND_NOW);
}

#ifdef RP1_ADDRESS
#define RP1_CLOCK(offset)       (RP1_ADDRESS + 0x18000 + (offset))
#define CLOCK_ETHERNET          RP1_CLOCK(0x64)     // its control; the divisor follows
#define CLOCK_ETHERNET_TIME     RP1_CLOCK(0x134)
#define CLOCK_SOURCE            RP1_CLOCK(0x8014)   // the 1 GHz of the system's, divided
#define CLOCK_ON                0x800u
#define CLOCK_SOURCES           0x3E0u
#define SOURCE_RESET            0x10000u
#define CHIP_RESET_PIN          32u                 // the fifth of the second bank; low resets it
#define PIN_CONTROL             (RP1_ADDRESS + 0xD4000 + (CHIP_RESET_PIN - 28) * 8 + 4)
#define PIN_PAD                 (RP1_ADDRESS + 0xF4000 + (CHIP_RESET_PIN - 28) * 4 + 4)
#define PINS                    (RP1_ADDRESS + 0xE4000)
#define PINS_SET                0x2000u
#define PINS_CLEAR              0x3000u
#define PINS_ARE_OUTPUTS        4u

static void startClock(PhysicalAddress clock) {
    writeDevice(clock + 4, 1);
    writeDevice(clock, (readDevice(clock) & ~CLOCK_SOURCES) | CLOCK_ON);
}

// The firmware does this only when it starts from the network itself.
static void wakeEthernet(void) {
    uint32_t source = readDevice(CLOCK_SOURCE), pin = 1u << (CHIP_RESET_PIN - 28);
    kernelPrint("Ethernet: clocks %x %x %x, pin %x, part %x\n", source, readDevice(CLOCK_ETHERNET), readDevice(CLOCK_ETHERNET_TIME), readDevice(PIN_CONTROL), readDevice(ETHERNET_ADDRESS + 0xFC));
    if ((source & 0x1F00) != 0x800 || source & SOURCE_RESET) {      // 125 MHz
        source = (source & ~0x1F00u) | 0x800;
        writeDevice(CLOCK_SOURCE, source | SOURCE_RESET);
        sleepMilliseconds(1);
        writeDevice(CLOCK_SOURCE, source & ~SOURCE_RESET);
    }
    startClock(CLOCK_ETHERNET);
    startClock(CLOCK_ETHERNET_TIME);
    writeDevice(PINS + PINS_CLEAR, pin);
    writeDevice(PINS + PINS_SET + PINS_ARE_OUTPUTS, pin);
    writeDevice(PIN_PAD, (readDevice(PIN_PAD) & ~0x80u) | 0x40);
    writeDevice(PIN_CONTROL, (readDevice(PIN_CONTROL) & ~0xF01Fu) | 5);
    sleepMilliseconds(10);
    writeDevice(PINS + PINS_SET, pin);
    sleepMilliseconds(100);
}
#else
static void wakeEthernet(void) {}
#endif

static int startController(void) {
    uint8_t own[6];
    wakeEthernet();
    writeDevice(NETWORK_CONTROL, CONTROL_CLEAR_COUNTS);
    writeDevice(INTERRUPTS_OFF, ~0u);
    writeDevice(RECEIVE_STATUS, ~0u);
    writeDevice(RECEIVE_EARLY, 0);
    uint32_t width = readDevice(DESIGN_1) >> 25 & 7;
#if defined HAS_RADIO && !defined RADIO_ADDRESS
    uint32_t all = 1u << 4;                 // the made-up Wi-Fi is behind it too, with an address of its own
#else
    uint32_t all = 0;
#endif
    writeDevice(NETWORK_SETTINGS, all | SETTING_1536_BYTES | SETTING_NO_CHECKSUM | SETTING_CHIP_CLOCK | SETTING_BUS_WIDTH(width == 4 ? 2u : width == 2 ? 1u : 0u));
    writeDevice(MEMORY_SETTINGS, MEMORY_BURSTS | MEMORY_ALL_BUFFERS | BUFFER_BYTES / 64 << 16 | MEMORY_DROP_WHEN_FULL | MEMORY_WIDE_ADDRESSES);
#ifdef RP1_ADDRESS
    writeDevice(BUS_PIPES, 0x10808);        // the device tree's: 8 reads and 8 writes under way
#endif
    readCableAddress(own);
    writeDevice(OWN_ADDRESS_LOW, own[0] | (uint32_t)own[1] << 8 | (uint32_t)own[2] << 16 | (uint32_t)own[3] << 24);
    writeDevice(OWN_ADDRESS_HIGH, own[4] | (uint32_t)own[5] << 8);
    writeDevice(NETWORK_CONTROL, CONTROL_CABLE_CHIP);
    if (!findChip()) { kernelPrint("Ethernet: nothing answers at the cable\n"); return 0; }
    kernelPrint("Ethernet: chip %x at %u\n", chipKind, (unsigned)chipNumber);
    if (!startRings()) { kernelPrint("Ethernet: no memory\n"); return 0; }
    startChip();
    return 1;
}

static void runEthernet(void) {
    uint64_t nextLook = 0;
    linkHasChanged(LinkCable, 0);
    if (!startController()) endKernelProcess();
    for (;;) {
        uint64_t now = readTimeBase();
        if (now >= nextLook) { lookAtCable(); nextLook = now + ticksFromMilliseconds(LOOKS_AT_CABLE_MILLISECONDS); }
        if (isPluggedIn) tendSending();
        if (isListening && isFrameWaiting()) { isListening = 0; framesHaveArrived(); }
        sleepMilliseconds(isPluggedIn && now - lastTraffic < ticksFromMilliseconds(200) ? 1 : IDLE_MILLISECONDS);
    }
}

void startEthernet(void) { startKernelProcess("Ethernet", runEthernet); }

#elif defined HAS_RADIO     // RaspberryPi4Radio: the made-up Wi-Fi, with nothing behind it
void sendEthernetFrame(const uint8_t *frame, uint32_t length) { (void)frame; (void)length; }
uint32_t receiveEthernetFrame(uint8_t *frame) { (void)frame; return 0; }
void listenForEthernetFrames(void) {}
#endif
