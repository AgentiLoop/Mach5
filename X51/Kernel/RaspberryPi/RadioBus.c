// The way to the Pi 5's Wi-Fi chip: a controller like the card's (Card.c), with the chip in place of a
// card. The processor moves the data itself; the longest part takes some hundred microseconds.
#include "Radio.h"

#ifdef RADIO_ADDRESS

#define BLOCK_SIZE_AND_COUNT    (RADIO_ADDRESS + 0x04)
#define ARGUMENT                (RADIO_ADDRESS + 0x08)
#define MODE_AND_COMMAND        (RADIO_ADDRESS + 0x0C)
#define RESPONSE                (RADIO_ADDRESS + 0x10)
#define DATA                    (RADIO_ADDRESS + 0x20)
#define PRESENT_STATE           (RADIO_ADDRESS + 0x24)
#define BUS_AND_POWER           (RADIO_ADDRESS + 0x28)
#define CLOCK_AND_RESET         (RADIO_ADDRESS + 0x2C)
#define STATUS                  (RADIO_ADDRESS + 0x30)
#define STATUS_ENABLED          (RADIO_ADDRESS + 0x34)
#define STATUS_INTERRUPTS       (RADIO_ADDRESS + 0x38)
#define BUS_FOUR_WIRES          0x2u
#define POWER_ON_3_3_VOLTS      0xF00u
#define CLOCK_INSIDE            0x1u
#define CLOCK_STABLE            0x2u
#define CLOCK_TO_CHIP           0x4u
#define LONGEST_TIMEOUT         (0xEu << 16)
#define RESET_ALL               (1u << 24)
#define RESET_COMMAND_AND_DATA  (6u << 24)
#define STATUS_COMMAND_DONE     0x01u
#define STATUS_TRANSFER_DONE    0x02u
#define STATUS_CAN_WRITE        0x10u
#define STATUS_CAN_READ         0x20u
#define STATUS_FAILED           0xFFFF8000u
#define STATUS_WANTED           0x03FF0033u

#define COMMAND(number)         ((uint32_t)(number) << 24)
#define ANSWER_SHORT            (0x1Au << 16)
#define ANSWER_SHORT_UNCHECKED  (0x02u << 16)
#define ANSWER_THEN_BUSY        (0x1Bu << 16)
#define WITH_DATA               (0x20u << 16)
#define MODE_COUNTED            0x02u
#define MODE_READ               0x10u
#define MODE_SEVERAL            0x20u

// The chip's switch is pin 28, its bus pins 30 to 35. The main chip was made in two ways, whose pins
// are described in different places.
#define PIN_SETTINGS            0x107D504100
#define PIN_DATA                (0x107D508500 + 4)
#define PIN_IS_INPUT            (0x107D508500 + 8)
#define SWITCH_PIN              28u
#define FIRST_BUS_PIN           30u
#define BUS_PIN_COUNT           6u
typedef struct { uint16_t place, pull; uint8_t purpose; } Pin;      // places count bits, four or two for each pin
#define PIN(register, field, pullRegister, pullField, purpose) { (register) * 32 + (field) * 4, (pullRegister) * 32 + (pullField) * 2, purpose }
static const struct { Pin control, bus[BUS_PIN_COUNT]; } pinLayouts[2] = {
    { PIN(3, 4, 9, 5, 0), { PIN(3, 6, 9, 7, 4), PIN(3, 7, 9, 8, 4), PIN(4, 0, 9, 9, 4), PIN(4, 1, 9, 10, 3), PIN(4, 2, 9, 11, 4), PIN(4, 3, 9, 12, 3) } },
    { PIN(2, 4, 5, 10, 0), { PIN(2, 6, 5, 12, 1), PIN(2, 7, 5, 13, 1), PIN(3, 0, 5, 14, 1), PIN(3, 1, 6, 0, 1), PIN(3, 2, 6, 1, 1), PIN(3, 3, 6, 2, 1) } }
};

static void setBits(uint32_t place, uint32_t width, uint32_t value) {
    PhysicalAddress address = PIN_SETTINGS + place / 32 * 4;
    writeDevice(address, (readDevice(address) & ~(((1u << width) - 1) << place % 32)) | value << place % 32);
}

static void setPin(const Pin *pin, int isPulledUp) {
    setBits(pin->place, 4, pin->purpose);
    setBits(pin->pull, 2, isPulledUp ? 2 : 0);
}

static int waitUntilClear(PhysicalAddress address, uint32_t bits) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(100);
    while (readDevice(address) & bits) if (readTimeBase() >= limit) return -X51ErrorDevice;
    return 0;
}

static int waitForStatus(uint32_t wanted) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(200);
    for (;;) {
        uint32_t status = readDevice(STATUS);
        if (status & STATUS_FAILED) return -X51ErrorDevice;
        if (status & wanted) { writeDevice(STATUS, wanted); return 0; }
        if (readTimeBase() >= limit) return -X51ErrorDevice;
    }
}

static void resetLines(void) {
    writeDevice(CLOCK_AND_RESET, readDevice(CLOCK_AND_RESET) | RESET_COMMAND_AND_DATA);
    waitUntilClear(CLOCK_AND_RESET, RESET_COMMAND_AND_DATA);
    writeDevice(STATUS, ~0u);
}

static int sendCommand(uint32_t command, uint32_t argument) {
    int isBusyAfter = (command & ANSWER_THEN_BUSY) == ANSWER_THEN_BUSY && !(command & WITH_DATA);
    int status = waitUntilClear(PRESENT_STATE, command & WITH_DATA || isBusyAfter ? 3 : 1);
    if (status == 0) {
        writeDevice(STATUS, ~0u);
        writeDevice(ARGUMENT, argument);
        writeDevice(MODE_AND_COMMAND, command);
        status = waitForStatus(STATUS_COMMAND_DONE);
    }
    if (status == 0 && isBusyAfter) status = waitForStatus(STATUS_TRANSFER_DONE);
    if (status < 0) resetLines();
    return status;
}

static int setClock(uint32_t hertz) {
    uint32_t divider = (RADIO_CLOCK + 2 * hertz - 1) / (2 * hertz), setting = LONGEST_TIMEOUT | (divider & 0xFF) << 8 | (divider >> 8 & 3) << 6 | CLOCK_INSIDE;
    writeDevice(CLOCK_AND_RESET, LONGEST_TIMEOUT);
    writeDevice(CLOCK_AND_RESET, setting);
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(100);
    while (!(readDevice(CLOCK_AND_RESET) & CLOCK_STABLE)) if (readTimeBase() >= limit) return -X51ErrorDevice;
    writeDevice(CLOCK_AND_RESET, setting | CLOCK_TO_CHIP);
    sleepMilliseconds(1);
    return 0;
}

// The chip's word on a byte or on a transfer: the low 8 bits are the byte, those above tell what went wrong.
static int takeAnswer(void) {
    uint32_t answer = readDevice(RESPONSE);
    return answer & 0xCB00 ? -X51ErrorDevice : (int)(answer & 0xFF);
}

int readRadioByte(uint32_t function, uint32_t address) {
    int status = sendCommand(COMMAND(52) | ANSWER_SHORT, function << 28 | (address & 0x1FFFF) << 9);
    return status < 0 ? status : takeAnswer();
}

int writeRadioByte(uint32_t function, uint32_t address, uint32_t value) {
    int status = sendCommand(COMMAND(52) | ANSWER_SHORT, 1u << 31 | function << 28 | (address & 0x1FFFF) << 9 | (value & 0xFF));
    if (status == 0) status = takeAnswer();
    return status < 0 ? status : 0;
}

int moveRadioBytes(uint32_t function, int isWrite, uint32_t address, int goesOn, void *bytes, uint32_t count) {
    uint32_t blockSize = function == RadioFrames ? RADIO_FRAMES_BLOCK : RADIO_INSIDE_BLOCK, *words = bytes;
    while (count) {
        uint32_t blocks = count > blockSize ? count / blockSize : 0, size = blocks ? blockSize : count;
        if (blocks > 511) blocks = 511;
        uint32_t steps = blocks ? blocks : 1, moved = steps * size;
        writeDevice(BLOCK_SIZE_AND_COUNT, size | steps << 16);
        int status = sendCommand(COMMAND(53) | ANSWER_SHORT | WITH_DATA | MODE_COUNTED | (isWrite ? 0 : MODE_READ) | (steps > 1 ? MODE_SEVERAL : 0),
                                 (uint32_t)(isWrite != 0) << 31 | function << 28 | (uint32_t)(blocks != 0) << 27 | (uint32_t)(goesOn != 0) << 26 | (address & 0x1FFFF) << 9 | ((blocks ? blocks : count) & 0x1FF));
        if (status == 0) status = takeAnswer();
        for (uint32_t step = 0; step < steps && status >= 0; step++) {
            status = waitForStatus(isWrite ? STATUS_CAN_WRITE : STATUS_CAN_READ);
            for (uint32_t end = size / 4; end && status >= 0; end--, words++) {
                if (isWrite) *(volatile uint32_t *)kernelAddress(DATA) = *words;
                else *words = *(volatile uint32_t *)kernelAddress(DATA);
            }
        }
        if (status >= 0) status = waitForStatus(STATUS_TRANSFER_DONE);
        if (status < 0) {
            resetLines();
            writeRadioByte(RadioBus, 6, function);      // the chip too gives it up
            return status;
        }
        count -= moved;
        if (goesOn) address += moved;
    }
    return 0;
}

static int findChip(uint32_t layout) {
    const Pin *control = &pinLayouts[layout].control, *bus = pinLayouts[layout].bus;
    uint32_t power = 1u << SWITCH_PIN, conditions = 0;
    setBits(control->place, 4, control->purpose);
    writeDevice(PIN_DATA, readDevice(PIN_DATA) & ~power);
    writeDevice(PIN_IS_INPUT, readDevice(PIN_IS_INPUT) & ~power);
    for (uint32_t pin = 0; pin < BUS_PIN_COUNT; pin++) setPin(&bus[pin], pin != 0);     // all but the clock
    sleepMilliseconds(20);
    writeDevice(PIN_DATA, readDevice(PIN_DATA) | power);
    sleepMilliseconds(200);

    writeDevice(CLOCK_AND_RESET, RESET_ALL);
    int status = waitUntilClear(CLOCK_AND_RESET, RESET_ALL);
    if (status < 0) return status;
    writeDevice(RADIO_SETUP_ADDRESS, (readDevice(RADIO_SETUP_ADDRESS) & ~(1u << 30)) | 1u << 31);     // there is a "card"
    writeDevice(RADIO_SETUP_ADDRESS + 0x44, (readDevice(RADIO_SETUP_ADDRESS + 0x44) & ~3u) | 2);
    writeDevice(BUS_AND_POWER, POWER_ON_3_3_VOLTS);
    writeDevice(STATUS_ENABLED, STATUS_WANTED);
    writeDevice(STATUS_INTERRUPTS, 0);
    status = setClock(400000);
    if (status < 0) return status;
    sleepMilliseconds(2);
    sendCommand(COMMAND(0), 0);
    status = sendCommand(COMMAND(5) | ANSWER_SHORT_UNCHECKED, 0);
    for (uint32_t attempt = 0; attempt < 20 && !(conditions >> 31); attempt++) {
        status = sendCommand(COMMAND(5) | ANSWER_SHORT_UNCHECKED, 3u << 20);        // 3.2 to 3.4 volts
        if (status == 0) conditions = readDevice(RESPONSE);
        sleepMilliseconds(10);
    }
    kernelPrint("Wi-Fi: pins as in kind %u: conditions %x, error %d\n", (unsigned)layout + 1, conditions, -status);
    if (!(conditions >> 31)) return -X51ErrorNotFound;
    status = sendCommand(COMMAND(3) | ANSWER_SHORT, 0);
    if (status == 0) status = sendCommand(COMMAND(7) | ANSWER_THEN_BUSY, readDevice(RESPONSE) & 0xFFFF0000);
    return status;
}

int startRadioBus(void) {
    enum { Functions = 2, Ready = 3, Interrupts = 4, Wires = 7 };
    static const struct { uint16_t address; uint8_t value; } blockSizes[] = { { 0x110, RADIO_INSIDE_BLOCK & 0xFF }, { 0x111, RADIO_INSIDE_BLOCK >> 8 }, { 0x210, RADIO_FRAMES_BLOCK & 0xFF }, { 0x211, RADIO_FRAMES_BLOCK >> 8 } };
    // The board's number says which main chip it has: all of version 1.1, and those with 2 GB, the newer.
    uint32_t revision[1] = { 0 };
    askBoardFirmware(0x00010002, revision, 1);
    uint32_t layout = (revision[0] & 15) >= 1 || (revision[0] >> 20 & 7) == 3;
    kernelPrint("Wi-Fi: board %x\n", revision[0]);
    int status = findChip(layout);
    if (status < 0) status = findChip(!layout);
    if (status < 0) return status;
    status = writeRadioByte(RadioBus, Wires, (uint32_t)readRadioByte(RadioBus, Wires) | 2);
    if (status < 0) return status;
    writeDevice(BUS_AND_POWER, POWER_ON_3_3_VOLTS | BUS_FOUR_WIRES);
    status = setClock(25000000);
    for (uint32_t index = 0; index < 4 && status == 0; index++) status = writeRadioByte(RadioBus, blockSizes[index].address, blockSizes[index].value);
    if (status == 0) status = writeRadioByte(RadioBus, Functions, 1u << RadioInside);
    if (status == 0) status = writeRadioByte(RadioBus, Interrupts, 0);
    for (uint32_t waited = 0; status == 0 && waited < 100; waited++) {
        int ready = readRadioByte(RadioBus, Ready);
        if (ready >= 0 && ready & 1 << RadioInside) return 0;
        sleepMilliseconds(10);
    }
    return status < 0 ? status : -X51ErrorTimedOut;
}

#endif
