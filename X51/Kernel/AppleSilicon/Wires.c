// The fast wires of a Mac mini's back left USB-C socket, given to Thunderbolt. The part of the M1 behind them can also make
// them USB 3 or a monitor's; X51 only does this one. The other socket is left alone, and so are the slow USB wires in both.
// Nothing here is touched before something in the socket has agreed to Thunderbolt or USB4.
//
// What the registers are, and in which order they are set, is known from Asahi Linux's work (drivers/phy/apple/atc.c, under
// the BSD licence, and m1n1's kboot_atc.c, under the MIT licence; The Asahi Linux Contributors). The settings that differ
// from Mac to Mac are Apple's: in the device tree, and burnt into the chip.
#include "Peripherals.h"

#define POWER_COMMON            0x23B700420
#define POWER_USB_ALWAYS        0x23D280088
#define POWER_USB               0x23D280098
#define BURNT                   0x23D2BC430         // three words of what was measured when the chip was made

#define WIRES                   0x383000000
#define BUS_SIDE                0x380000000         // where the wires' part reaches the M1's own bus
#define CONTROL                 0x20000u
#define CONTROL_STATE           0x20004u
#define CONTROL_SMALL           (1u << 0)           // the two supplies
#define CONTROL_BIG             (1u << 1)
#define CONTROL_CLAMPED         (1u << 2)
#define CONTROL_REGISTERS_RUN   (1u << 3)
#define CONTROL_WIRES_RUN       (1u << 4)
#define SWITCHES                0x20008u
#define SWITCHES_RUN            (1u << 0)
#define SWITCHES_TURNED         (1u << 2)           // not for Thunderbolt: its wires are turned by CROSSING

#define SUPPLIES                0x0008u
#define LANE_USE                0x0048u             // three bits each: in and out of the first pair, and of the second. 0: Thunderbolt
#define CROSSING                0x004Cu
#define CROSSING_BITS           0x3FFFFu            // the protocol, and what belongs to a monitor
#define CROSSING_THUNDERBOLT    0u
#define CROSSING_TURNED         1u
#define CROSSING_ONE_LANE       (1u << 5)       // of a monitor's: Apple's driver sets it for Thunderbolt too
#define SEND_SUPPLIES           0x01B0u
#define CLOCK_COMMANDS          0x2000u
#define FAST_CLOCK              0x2A00u
#define FIRST_RECEIVER          0x9010u
#define SECOND_RECEIVER         0x10010u
#define RECEIVER_IS_MONITORS    1u
#define PATIENCE_MILLISECONDS   100u

typedef struct { const char *name; PhysicalAddress place; uint32_t byteCount; } Group;
static const Group groups[] = {
    { "tunable_ATC0AXI2AF",             BUS_SIDE,           0x4000 },
    { "tunable_ATC_FABRIC",             WIRES + 0x45000,    0x4000 },
    { "tunable_USB_ACIOPHY_TOP",        WIRES,              0x800 },
    { "tunable_AUS_CMN_SHM",            WIRES + 0xA00,      0x200 },
    { "tunable_AUS_CMN_TOP",            WIRES + 0x800,      0x200 },
    { "tunable_AUSPLL_CORE",            WIRES + 0x2200,     0x200 },
    { "tunable_AUSPLL_TOP",             WIRES + 0x2000,     0x200 },
    { "tunable_CIO3PLL_CORE",           WIRES + 0x2A00,     0x200 },
    { "tunable_CIO3PLL_TOP",            WIRES + 0x2800,     0x200 },
    { "tunable_CIO_LN0_AUSPMA_TX_TOP",  WIRES + 0xC000,     0x1000 },
    { "tunable_CIO_LN0_AUSPMA_RX_TOP",  WIRES + 0x9000,     0x1000 },
    { "tunable_CIO_LN0_AUSPMA_RX_SHM",  WIRES + 0xB000,     0x1000 },
    { "tunable_CIO_LN0_AUSPMA_RX_EQ",   WIRES + 0xA000,     0x1000 },
    { "tunable_CIO_LN1_AUSPMA_TX_TOP",  WIRES + 0x13000,    0x1000 },
    { "tunable_CIO_LN1_AUSPMA_RX_TOP",  WIRES + 0x10000,    0x1000 },
    { "tunable_CIO_LN1_AUSPMA_RX_SHM",  WIRES + 0x12000,    0x1000 },
    { "tunable_CIO_LN1_AUSPMA_RX_EQ",   WIRES + 0x11000,    0x1000 },
};
#define GROUP_COUNT             (sizeof groups / sizeof *groups)
typedef struct { uint32_t place, mask, value; } Setting;        // place: the upper 8 bits are how wide it is
#define PLACE_BITS              0xFFFFFFu
#define PLACE_WIDTH             32u

static const struct { uint8_t bit, bitCount; uint16_t place; uint8_t shift; } burnt[] = {      // counted from BURNT's first bit
    { 41, 6, 0x2A38, 0 }, { 47, 6, 0x2A38, 17 }, { 53, 2, 0x2AA4, 17 }, { 55, 3, 0x2A20, 14 }, { 36, 5, 0x0A04, 2 },
    { 29, 2, 0x222C, 9 }, { 26, 3, 0x222C, 12 }, { 34, 2, 0x22A4, 17 }, { 31, 3, 0x2220, 14 },
};

static void change(PhysicalAddress address, uint32_t mask, uint32_t value) { writeDevice(address, (readDevice(address) & ~mask) | value); }
static void turnOn(uint32_t place, uint32_t bits) { change(WIRES + place, 0, bits); }
static void turnOff(uint32_t place, uint32_t bits) { change(WIRES + place, bits, 0); }
static int becomes(PhysicalAddress address, uint32_t mask, uint32_t value) {
    for (uint32_t waited = 0; (readDevice(address) & mask) != value; waited++) {
        if (waited == PATIENCE_MILLISECONDS) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}
static int givePower(PhysicalAddress address) {
    change(address, 0x1000030F, 0xF);
    return becomes(address, 0xF0, 0xF0);
}

static const Setting *settingsOf(const Group *group, uint32_t *count) {      // NULL: missing, or not as they should be
    uint32_t length;
    const Setting *settings = readDeviceTree("arm-io/atc-phy0", group->name, &length);
    if (!settings || !length || length % sizeof *settings) return NULL;
    *count = length / sizeof *settings;
    for (uint32_t index = 0; index < *count; index++) {
        uint32_t place = settings[index].place & PLACE_BITS;
        if (settings[index].place >> 24 != PLACE_WIDTH || place & 3 || place >= group->byteCount) return NULL;
    }
    return settings;
}

static int rest(void) {
    turnOff(CONTROL, CONTROL_WIRES_RUN);
    turnOn(CONTROL, CONTROL_CLAMPED);
    turnOff(SWITCHES, SWITCHES_RUN | SWITCHES_TURNED);
    turnOff(CONTROL, CONTROL_REGISTERS_RUN);
    turnOff(CONTROL, CONTROL_BIG);
    if (!becomes(WIRES + CONTROL_STATE, CONTROL_BIG, 0)) return 0;
    turnOff(CONTROL, CONTROL_SMALL);
    return becomes(WIRES + CONTROL_STATE, CONTROL_SMALL, 0);
}
static int wake(void) {
    turnOn(SWITCHES, SWITCHES_RUN);
    turnOn(CONTROL, CONTROL_SMALL);
    if (!becomes(WIRES + CONTROL_STATE, CONTROL_SMALL, CONTROL_SMALL)) return 0;
    turnOn(CONTROL, CONTROL_BIG);
    if (!becomes(WIRES + CONTROL_STATE, CONTROL_BIG, CONTROL_BIG)) return 0;
    turnOff(CONTROL, CONTROL_CLAMPED);
    turnOn(CONTROL, CONTROL_REGISTERS_RUN);
    return 1;
}

static void setBurnt(void) {
    uint32_t words[3];
    for (uint32_t index = 0; index < 3; index++) words[index] = readDevice(BURNT + 4 * index);      // they can only be read so
    for (uint32_t index = 0; index < sizeof burnt / sizeof *burnt; index++) {
        uint32_t word = burnt[index].bit / 32, mask = (1u << burnt[index].bitCount) - 1;
        uint64_t two = words[word] | (uint64_t)words[word + 1] << 32;
        change(WIRES + burnt[index].place, mask << burnt[index].shift, ((uint32_t)(two >> burnt[index].bit % 32) & mask) << burnt[index].shift);
    }
}

static int isAwake;
const char *giveWiresToThunderbolt(int isTurned) {
    const Setting *settings[GROUP_COUNT];
    uint32_t counts[GROUP_COUNT];
    for (uint32_t index = 0; index < GROUP_COUNT; index++) if (!(settings[index] = settingsOf(&groups[index], &counts[index]))) return groups[index].name;
    if (!givePower(POWER_COMMON) || !givePower(POWER_USB_ALWAYS) || !givePower(POWER_USB)) return "no power";
    isAwake = 1;
    if (!rest()) return "they do not rest";
    if (!wake()) return "they do not wake";

    setBurnt();
    for (uint32_t index = 0; index < GROUP_COUNT; index++) for (const Setting *setting = settings[index]; setting < settings[index] + counts[index]; setting++)
        change(groups[index].place + (setting->place & PLACE_BITS), setting->mask, setting->value);

    turnOn(CLOCK_COMMANDS, 1u << 28);
    static const struct { uint16_t place; uint16_t bits; } supplies[] = {      // each needs a moment before the next
        { SUPPLIES, 1u << 3 }, { SUPPLIES, 1u << 1 }, { SUPPLIES, 1u << 5 },
        { SEND_SUPPLIES, 3u << 6 }, { SEND_SUPPLIES, 3u << 2 }, { SEND_SUPPLIES, 3u << 10 },
        { SUPPLIES, 3u << 12 }, { SUPPLIES, 3u << 8 },
    };
    for (uint32_t index = 0; index < sizeof supplies / sizeof *supplies; index++) { turnOn(supplies[index].place, supplies[index].bits); sleepMilliseconds(1); }
    turnOn(SUPPLIES, 3u << 16);
    sleepMilliseconds(1);

    turnOn(FAST_CLOCK, 1u << 1);
    turnOn(FAST_CLOCK, 1u << 5);
    change(WIRES + LANE_USE, 0xFFF, 0);
    change(WIRES + CROSSING, CROSSING_BITS, CROSSING_ONE_LANE | (isTurned ? CROSSING_TURNED : CROSSING_THUNDERBOLT));
    turnOff(SWITCHES, SWITCHES_TURNED);
    turnOff(FIRST_RECEIVER, RECEIVER_IS_MONITORS);
    turnOff(SECOND_RECEIVER, RECEIVER_IS_MONITORS);
    sleepMilliseconds(1);
    turnOn(CONTROL, CONTROL_WIRES_RUN);
    return NULL;
}
void takeWiresBack(void) {
    if (isAwake) rest();
    isAwake = 0;
}

// What a picture needs of the wires' part before it can go through Thunderbolt: the clock that they themselves only need without
// Thunderbolt runs for the crossbar. This is what Apple's own driver does, as was seen by running it on
// a real mini with m1n1 below it: which registers it wrote, and in which order.
#define CLOCK_IS_READY          0x0A74u         // bit 0
#define PICTURE_CLOCKS          0x7000u         // which of the clocks go to the crossbar
#define PICTURE_CLOCK_STATE     0x7044u
#define PICTURE_CLOCK_IS_LOCKED (1u << 3)
#define CLOCK_OUTPUTS           0x2200u
#define COMMAND_REQUEST         (1u << 0)
#define COMMAND_TAKEN           (1u << 1)
#define COMMAND_KEEPS           (1u << 28)
#define COMMAND_BITS            (0x1FFFFFFu << 3)
static int commandClock(uint32_t command) {
    change(WIRES + CLOCK_COMMANDS, COMMAND_BITS, command << 3 | COMMAND_REQUEST | COMMAND_KEEPS);
    int isRight = becomes(WIRES + CLOCK_COMMANDS, COMMAND_TAKEN, COMMAND_TAKEN);
    turnOff(CLOCK_COMMANDS, COMMAND_REQUEST);
    return isRight;
}
int preparePictureClock(void) {
    if (!isAwake || !becomes(WIRES + CLOCK_IS_READY, 1, 1)) return 0;
    turnOn(PICTURE_CLOCKS, 1u << 2);
    turnOn(PICTURE_CLOCKS, 1u << 3);
    change(WIRES + PICTURE_CLOCKS, 0x1FF0, 1u << 4);
    turnOn(PICTURE_CLOCKS, 7u << 13);
    turnOff(0x2224, 3);
    writeDevice(WIRES + 0x2080, 0x21C | 8u << 14 | 3u << 18 | 8u << 22 | 7u << 26);
    change(WIRES + 0x2084, 0x0FFFFFFF, 0);
    change(WIRES + 0x2088, 0x7FFFFF, 5u << 9 | 1u << 14 | 5u << 16 | 2u << 20 | 1u << 22);
    change(WIRES + 0x2208, 0x1Fu << 16, 1u << 16);
    turnOn(0x2220, 1u << 7);
    turnOn(0x2214, 1);
    turnOn(CLOCK_OUTPUTS, 1u << 2 | 1u << 4 | 1u << 6);
    if (!commandClock(0) || !becomes(WIRES + PICTURE_CLOCK_STATE, PICTURE_CLOCK_IS_LOCKED, PICTURE_CLOCK_IS_LOCKED) || !commandClock(0x2000)) return 0;
    return 1;
}
