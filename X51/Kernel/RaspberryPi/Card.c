// The microSD card, through a standard SD host controller. The processor moves the data itself,
// 512 bytes at a time, so nothing depends on what the cache and the controller know of each other.
#include "Peripherals.h"

// The controller's registers. Those the standard has at half words are used two at a time.
#define BLOCK_SIZE_AND_COUNT    (CARD_ADDRESS + 0x04)
#define ARGUMENT                (CARD_ADDRESS + 0x08)
#define MODE_AND_COMMAND        (CARD_ADDRESS + 0x0C)   // writing starts the command
#define RESPONSE                (CARD_ADDRESS + 0x10)
#define DATA                    (CARD_ADDRESS + 0x20)
#define PRESENT_STATE           (CARD_ADDRESS + 0x24)
#define BUS_AND_POWER           (CARD_ADDRESS + 0x28)
#define CLOCK_AND_RESET         (CARD_ADDRESS + 0x2C)
#define STATUS                  (CARD_ADDRESS + 0x30)   // writing 1 clears
#define STATUS_ENABLED          (CARD_ADDRESS + 0x34)
#define STATUS_INTERRUPTS       (CARD_ADDRESS + 0x38)

#define STATE_COMMAND_BUSY      0x1u
#define STATE_DATA_BUSY         0x2u
#define BUS_FOUR_WIRES          0x2u
#define BUS_HIGH_SPEED          0x4u
#define POWER_ON_3_3_VOLTS      0xF00u
#define CLOCK_INSIDE            0x1u
#define CLOCK_STABLE            0x2u
#define CLOCK_TO_CARD           0x4u
#define LONGEST_TIMEOUT         (0xEu << 16)
#define RESET_ALL               (1u << 24)
#define RESET_COMMAND_AND_DATA  (6u << 24)

#define STATUS_COMMAND_DONE     0x01u
#define STATUS_TRANSFER_DONE    0x02u
#define STATUS_CAN_WRITE        0x10u
#define STATUS_CAN_READ         0x20u
#define STATUS_FAILED           0xFFFF8000u
#define STATUS_WANTED           (0x03FF0000u | STATUS_COMMAND_DONE | STATUS_TRANSFER_DONE | STATUS_CAN_WRITE | STATUS_CAN_READ)

// A command: its number, what comes back, and how data goes with it.
#define COMMAND(number)         ((uint32_t)(number) << 24)
#define ANSWER_NONE             0u
#define ANSWER_LONG             (0x09u << 16)
#define ANSWER_SHORT            (0x1Au << 16)
#define ANSWER_SHORT_UNCHECKED  (0x02u << 16)
#define ANSWER_THEN_BUSY        (0x1Bu << 16)
#define WITH_DATA               (0x20u << 16)
#define MODE_COUNTED            0x02u
#define MODE_STOPS_BY_ITSELF    0x04u
#define MODE_READ               0x10u
#define MODE_SEVERAL            0x20u

#define SECTOR_SIZE 512u
#define LONGEST_TRANSFER 1024u      // sectors
#define ATTEMPTS 3

static uint32_t cardStatus;         // what the controller has reported and nobody has used yet
static uint32_t cardAddress;        // as the card wants it in commands
static int countsSectors;           // it is told sectors, not bytes: every card above 2 GB
static uint32_t cardClockSetting;
uint32_t cardSectorCount;

void sleepMilliseconds(uint32_t milliseconds) {
    static const char sleepers;
    sleepOn(&sleepers, 0, readTimeBase() + ticksFromMilliseconds(milliseconds));
}

static void takeStatus(void) {
    uint32_t status = readDevice(STATUS);
    if (!status) return;
    writeDevice(STATUS, status);
    cardStatus |= status;
}

static void handleCardInterrupt(void) {
    takeStatus();
    wakeSleepers(&cardStatus);
}

// Until one of these has been reported. Most come within microseconds: those are waited for, the
// others slept for.
static int waitForStatus(uint32_t wanted, uint32_t milliseconds) {
    uint64_t start = readTimeBase(), patience = start + timeBaseHertz / 20000, limit = start + ticksFromMilliseconds(milliseconds);
    for (;;) {
        takeStatus();
        if (cardStatus & STATUS_FAILED) return -X51ErrorDevice;
        if (cardStatus & wanted) { cardStatus &= ~wanted; return 0; }
        uint64_t now = readTimeBase();
        if (now >= limit) return -X51ErrorDevice;
        if (now >= patience) sleepOn(&cardStatus, 0, limit);
    }
}

// Until none of these bits is set in a register.
static int waitUntilClear(PhysicalAddress address, uint32_t bits, uint32_t milliseconds) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(milliseconds);
    while (readDevice(address) & bits) if (readTimeBase() >= limit) return -X51ErrorDevice;
    return 0;
}

static int sendCommand(uint32_t command, uint32_t argument) {
    uint32_t busy = STATE_COMMAND_BUSY | (command & WITH_DATA || (command & ANSWER_THEN_BUSY) == ANSWER_THEN_BUSY ? STATE_DATA_BUSY : 0);
    int status = waitUntilClear(PRESENT_STATE, busy, 1000);
    if (status < 0) return status;
    takeStatus();
    cardStatus = 0;
    writeDevice(ARGUMENT, argument);
    writeDevice(MODE_AND_COMMAND, command);
    status = waitForStatus(STATUS_COMMAND_DONE, 1000);
    if (status == 0 && (command & ANSWER_THEN_BUSY) == ANSWER_THEN_BUSY && !(command & WITH_DATA)) status = waitForStatus(STATUS_TRANSFER_DONE, 1000);
    return status;
}

// One of the commands that belong to SD cards alone.
static int sendCardCommand(uint32_t command, uint32_t argument) {
    int status = sendCommand(COMMAND(55) | ANSWER_SHORT, cardAddress);
    return status < 0 ? status : sendCommand(command, argument);
}

static void resetLines(void) {
    writeDevice(CLOCK_AND_RESET, cardClockSetting | RESET_COMMAND_AND_DATA);
    waitUntilClear(CLOCK_AND_RESET, RESET_COMMAND_AND_DATA, 100);
    takeStatus();
    cardStatus = 0;
}

static int setClock(uint32_t hertz) {
    uint32_t divider = (CARD_CLOCK + 2 * hertz - 1) / (2 * hertz);      // by twice this; never faster than asked for
    writeDevice(CLOCK_AND_RESET, LONGEST_TIMEOUT);
    cardClockSetting = LONGEST_TIMEOUT | (divider & 0xFF) << 8 | (divider >> 8 & 3) << 6 | CLOCK_INSIDE;
    writeDevice(CLOCK_AND_RESET, cardClockSetting);
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(100);
    while (!(readDevice(CLOCK_AND_RESET) & CLOCK_STABLE)) if (readTimeBase() >= limit) return -X51ErrorDevice;
    cardClockSetting |= CLOCK_TO_CARD;
    writeDevice(CLOCK_AND_RESET, cardClockSetting);
    sleepMilliseconds(1);
    return 0;
}

// One block after another between memory and the controller.
static int moveData(uint32_t *words, uint32_t blockCount, uint32_t blockSize, int isWrite) {
    for (; blockCount; blockCount--) {
        int status = waitForStatus(isWrite ? STATUS_CAN_WRITE : STATUS_CAN_READ, 1000);
        if (status < 0) return status;
        for (uint32_t end = blockSize / 4; end; end--, words++) {
            if (isWrite) *(volatile uint32_t *)kernelAddress(DATA) = *words;
            else *words = *(volatile uint32_t *)kernelAddress(DATA);
        }
    }
    return waitForStatus(STATUS_TRANSFER_DONE, 5000);
}

// Asks the card to go twice as fast, which every one has been able to since 2006.
static void speedUp(uint32_t *answer) {
    writeDevice(BLOCK_SIZE_AND_COUNT, 64 | 1u << 16);
    int status = sendCommand(COMMAND(6) | ANSWER_SHORT | WITH_DATA | MODE_READ, 0x80FFFFF1);
    if (status == 0) status = moveData(answer, 1, 64, 0);
    if (status < 0) { resetLines(); return; }
    if ((((const uint8_t *)answer)[16] & 15) != 1) return;      // it stays as it was
    writeDevice(BUS_AND_POWER, POWER_ON_3_3_VOLTS | BUS_FOUR_WIRES | BUS_HIGH_SPEED);
    setClock(50000000);
}

#ifdef CARD_PINS_ADDRESS
// The firmware may have left the card at 1.8 volts, which only taking its power away ends.
static void restartCardPower(void) {
    const uint32_t lowVoltage = 1u << 3, power = 1u << 4;
    const PhysicalAddress data = CARD_PINS_ADDRESS + 4, isInput = CARD_PINS_ADDRESS + 8;
    writeDevice(data, readDevice(data) & ~(lowVoltage | power));
    writeDevice(isInput, readDevice(isInput) & ~(lowVoltage | power));
    sleepMilliseconds(50);
    writeDevice(data, readDevice(data) | power);
    sleepMilliseconds(20);
}
#endif

// The card's size, from its description. It only answers this before it is chosen.
static void readCardSize(void) {
    if (sendCommand(COMMAND(9) | ANSWER_LONG, cardAddress) < 0) { resetLines(); return; }
    uint32_t low = readDevice(RESPONSE + 4), middle = readDevice(RESPONSE + 8), kind = readDevice(RESPONSE + 12) >> 22 & 3;     // without its last 8 bits
    uint64_t sectors = 0;
    if (kind == 0) sectors = ((uint64_t)((middle & 3) << 10 | low >> 22) + 1) << ((low >> 7 & 7) + 2 + (middle >> 8 & 15)) >> 9;
    else if (kind == 1) sectors = (uint64_t)((low >> 8 & 0x3FFFFF) + 1) << 10;
    cardSectorCount = sectors > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t)sectors;
}

int startCard(void) {
    handleInterrupt(CARD_INTERRUPT, handleCardInterrupt);
#ifdef CARD_PINS_ADDRESS
    restartCardPower();
#endif
    writeDevice(CLOCK_AND_RESET, RESET_ALL);
    int status = waitUntilClear(CLOCK_AND_RESET, RESET_ALL, 100);
    if (status < 0) return status;
#ifdef CARD_SETUP_ADDRESS
    // The slot's switch is wired elsewhere: the controller is told that there is a card.
    writeDevice(CARD_SETUP_ADDRESS, (readDevice(CARD_SETUP_ADDRESS) & ~(1u << 30)) | 1u << 31);
    writeDevice(CARD_SETUP_ADDRESS + 0x44, (readDevice(CARD_SETUP_ADDRESS + 0x44) & ~3u) | 2);     // its pins are an SD card's
#endif
    writeDevice(BUS_AND_POWER, POWER_ON_3_3_VOLTS);
    writeDevice(STATUS_ENABLED, STATUS_WANTED);
    writeDevice(STATUS_INTERRUPTS, STATUS_WANTED);
    status = setClock(400000);
    if (status < 0) return status;
    sleepMilliseconds(2);

    cardAddress = 0;
    sendCommand(COMMAND(0) | ANSWER_NONE, 0);
    int isModern = sendCommand(COMMAND(8) | ANSWER_SHORT, 0x1AA) == 0 && (readDevice(RESPONSE) & 0xFFF) == 0x1AA;
    if (!isModern) resetLines();
    uint32_t conditions = 0;
    for (int attempt = 0; attempt < 100 && !(conditions >> 31); attempt++) {
        if (attempt) sleepMilliseconds(10);
        status = sendCardCommand(COMMAND(41) | ANSWER_SHORT_UNCHECKED, 0x00FF8000 | (isModern ? 1u << 30 : 0));
        if (status < 0) return status;
        conditions = readDevice(RESPONSE);
    }
    if (!(conditions >> 31)) return -X51ErrorDevice;
    countsSectors = conditions >> 30 & 1;

    uint32_t *answer = kernelAllocate(64);
    if (!answer) return -X51ErrorOutOfMemory;
    status = sendCommand(COMMAND(2) | ANSWER_LONG, 0);
    if (status == 0) status = sendCommand(COMMAND(3) | ANSWER_SHORT, 0);
    if (status == 0) {
        cardAddress = readDevice(RESPONSE) & 0xFFFF0000;
        readCardSize();
        status = setClock(25000000);
    }
    if (status == 0) status = sendCommand(COMMAND(7) | ANSWER_THEN_BUSY, cardAddress);
    if (status == 0) status = sendCommand(COMMAND(16) | ANSWER_SHORT, SECTOR_SIZE);
    if (status == 0) status = sendCardCommand(COMMAND(6) | ANSWER_SHORT, 2);
    if (status == 0) {
        writeDevice(BUS_AND_POWER, POWER_ON_3_3_VOLTS | BUS_FOUR_WIRES);
        speedUp(answer);
    }
    kernelRelease(answer, 64);
    return status;
}

static int transferOnce(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite) {
    uint32_t mode = MODE_COUNTED | (isWrite ? 0 : MODE_READ) | (sectorCount > 1 ? MODE_SEVERAL | MODE_STOPS_BY_ITSELF : 0);
    uint32_t number = (isWrite ? 24 : 17) + (sectorCount > 1);
    writeDevice(BLOCK_SIZE_AND_COUNT, SECTOR_SIZE | sectorCount << 16);
    int status = sendCommand(COMMAND(number) | ANSWER_SHORT | WITH_DATA | mode, countsSectors ? firstSector : firstSector * SECTOR_SIZE);
    if (status == 0) status = moveData(memory, sectorCount, SECTOR_SIZE, isWrite);
    if (status == 0) return 0;
    resetLines();
    sendCommand(COMMAND(12) | ANSWER_THEN_BUSY, 0);     // whatever it was doing
    resetLines();
    return status;
}

int transferSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite) {
    uint8_t *place = memory;
    while (sectorCount) {
        uint32_t portion = sectorCount > LONGEST_TRANSFER ? LONGEST_TRANSFER : sectorCount;
        int status = -X51ErrorDevice;
        for (int attempt = 0; attempt < ATTEMPTS && status < 0; attempt++) status = transferOnce(firstSector, portion, place, isWrite);
        if (status < 0) return status;
        firstSector += portion;
        sectorCount -= portion;
        place += portion * SECTOR_SIZE;
    }
    return 0;
}
