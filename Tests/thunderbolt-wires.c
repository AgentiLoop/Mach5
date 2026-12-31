// Wires.c with made-up registers, on the Mac:
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi Tests/thunderbolt-wires.c -o /tmp/thunderbolt-wires && /tmp/thunderbolt-wires
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
typedef uint64_t PhysicalAddress;
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static uint32_t slept;
static void sleepMilliseconds(uint32_t milliseconds) { slept += milliseconds; }
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length);
const char *giveWiresToThunderbolt(int isTurned);
void takeWiresBack(void);
int startPictureClock(void);
#include "../X51/Kernel/AppleSilicon/Wires.c"

static struct { PhysicalAddress address; uint32_t value; } registers[256];
static uint32_t registerCount, writeCount;
static int isStuck, hasNoPower, mayChangeClock, isUnlocked;
static uint32_t *at(PhysicalAddress address) {
    assert(!(address & 3));
    for (uint32_t index = 0; index < registerCount; index++) if (registers[index].address == address) return &registers[index].value;
    assert(registerCount < 256);
    registers[registerCount].address = address;
    return &registers[registerCount++].value;
}
static uint32_t readDevice(PhysicalAddress address) { return *at(address); }
static void writeDevice(PhysicalAddress address, uint32_t value) {
    int isPower = address == POWER_COMMON || address == POWER_USB_ALWAYS || address == POWER_USB;
    int isWires = address >= WIRES && address < WIRES + 0x4C000, isBus = address >= BUS_SIDE && address < BUS_SIDE + 0x4000;
    assert(isPower || isWires || isBus);            // nothing else, above all not the other socket's or the slow wires
    writeCount++;
    if (isPower) { *at(address) = value | (hasNoPower ? 0 : (value & 0xF) << 4); return; }
    uint32_t control = *at(WIRES + CONTROL);
    if (mayChangeClock) {                           // the wires run: only the other clock's
        uint64_t place = address - WIRES;
        assert((place >= 0x2000 && place < 0x2400) || place == PICTURE_CLOCKS);
        *at(address) = value | (place == CLOCK_COMMANDS && value & COMMAND_REQUEST ? COMMAND_TAKEN : 0);
        if (place == CLOCK_COMMANDS && value & COMMAND_REQUEST && !isUnlocked) *at(WIRES + PICTURE_CLOCK_STATE) = PICTURE_CLOCK_IS_LOCKED;
        return;
    }
    if (isBus || address < WIRES + CONTROL) {       // only awake, and before the wires run
        assert((control & 0x1F) == (CONTROL_SMALL | CONTROL_BIG | CONTROL_REGISTERS_RUN));
        assert(*at(WIRES + SWITCHES) & SWITCHES_RUN);
    }
    *at(address) = value;
    if (address == WIRES + CONTROL && !isStuck) *at(WIRES + CONTROL_STATE) = value & 3;
}

static uint32_t treeWords[6], treeLength;       // the same for each group
static const char *missing;
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length) {
    assert(!strcmp(path, "arm-io/atc-phy0"));
    if (missing && !strcmp(missing, name)) return NULL;
    *length = treeLength;
    return treeWords;
}

static void begin(void) {
    memset(registers, 0, sizeof registers);
    registerCount = writeCount = slept = 0;
    isStuck = hasNoPower = isAwake = mayChangeClock = isUnlocked = 0;
    missing = NULL;
    memcpy(treeWords, (uint32_t[]){ 0x20000100, 0xFF00, 0x1200, 0x20000100, 0x00F0, 0x0030 }, treeLength = 24);
    *at(POWER_COMMON) = *at(POWER_USB_ALWAYS) = *at(POWER_USB) = 0x300;
}
static void refuses(const char *why) {
    const char *said = giveWiresToThunderbolt(0);
    assert(said && !strcmp(said, why));
}

int main(void) {
    begin();
    for (uint32_t index = 0; index < GROUP_COUNT; index++) *at(groups[index].place + 0x100) = 0xAAAAAAAA;
    *at(BURNT) = 3u << 29 | 5u << 26;                                       // and 1 in bit 31, below: 0b110 over two words
    *at(BURNT) = (*at(BURNT) & 0x7FFFFFFF);
    *at(BURNT + 4) = 3u | 2u << 2 | 21u << 4 | 37u << 9 | 42u << 15 | 2u << 21 | 6u << 23;
    *at(WIRES + CROSSING) = 0xFFFFFFFF; *at(WIRES + LANE_USE) = 0xFFFFFFFF;
    *at(WIRES + FIRST_RECEIVER) = *at(WIRES + SECOND_RECEIVER) = 0x201;
    *at(WIRES + SWITCHES) = SWITCHES_TURNED;
    assert(!giveWiresToThunderbolt(1));

    for (uint32_t index = 0; index < GROUP_COUNT; index++) assert(*at(groups[index].place + 0x100) == 0xAAAA123A);
    assert(*at(WIRES + 0x2A38) == (37u | 42u << 17) && *at(WIRES + 0x2AA4) == 2u << 17 && *at(WIRES + 0x2A20) == 6u << 14);
    assert(*at(WIRES + 0x0A04) == 21u << 2 && *at(WIRES + 0x222C) == (3u << 9 | 5u << 12));
    assert(*at(WIRES + 0x22A4) == 2u << 17 && *at(WIRES + 0x2220) == 6u << 14);
    assert(*at(WIRES + CROSSING) == 0xFFFC0001 && *at(WIRES + LANE_USE) == 0xFFFFF000);
    assert(*at(WIRES + FIRST_RECEIVER) == 0x200 && *at(WIRES + SECOND_RECEIVER) == 0x200);
    assert(*at(WIRES + SWITCHES) == SWITCHES_RUN && *at(WIRES + SUPPLIES) == 0x3332A);
    assert(*at(WIRES + SEND_SUPPLIES) == 0xCCC && *at(WIRES + FAST_CLOCK) == 0x22);
    assert(*at(WIRES + CLOCK_STATES) == 0x1FE000 && *at(WIRES + CLOCK_COMMANDS) == 1u << 28);
    assert(*at(WIRES + CONTROL) == (CONTROL_SMALL | CONTROL_BIG | CONTROL_REGISTERS_RUN | CONTROL_WIRES_RUN));
    assert(*at(POWER_USB) == 0xFF);

    assert(!giveWiresToThunderbolt(0) && *at(WIRES + CROSSING) == 0xFFFC0000);      // again, the other way round
    takeWiresBack();
    assert(*at(WIRES + CONTROL) == CONTROL_CLAMPED && !*at(WIRES + CONTROL_STATE) && !*at(WIRES + SWITCHES));
    writeCount = 0; takeWiresBack(); assert(!writeCount);

    for (uint32_t index = 0; index < GROUP_COUNT; index++) { begin(); missing = groups[index].name; refuses(missing); assert(!writeCount); }
    begin(); treeLength = 20; refuses(groups[0].name); assert(!writeCount);
    begin(); treeLength = 0; refuses(groups[0].name); assert(!writeCount);
    begin(); treeWords[3] = 0x20004000; refuses(groups[0].name); assert(!writeCount);      // outside
    begin(); treeWords[3] = 0x20000102; refuses(groups[0].name); assert(!writeCount);
    begin(); treeWords[3] = 0x10000100; refuses(groups[0].name); assert(!writeCount);
    begin(); hasNoPower = 1; refuses("no power"); assert(writeCount == 1 && slept <= 101);
    begin(); isStuck = 1; *at(WIRES + CONTROL_STATE) = 3; refuses("they do not rest"); assert(slept <= 101);
    begin(); isStuck = 1; refuses("they do not wake"); assert(slept <= 101);

    begin(); assert(!startPictureClock() && !writeCount);           // the wires rest
    begin(); assert(!giveWiresToThunderbolt(0)); mayChangeClock = 1; writeCount = 0;
    assert(!startPictureClock() && !writeCount);                    // not ready
    *at(WIRES + CLOCK_IS_READY) = 1; *at(WIRES + PICTURE_CLOCKS) = 0xE003;      // as the real mini has it
    assert(startPictureClock() && *at(WIRES + PICTURE_CLOCKS) == 0xE49C && (*at(WIRES + CLOCK_COMMANDS) >> 3 & 0x1FFFFFF) == 0x2800 && !(*at(WIRES + CLOCK_COMMANDS) & COMMAND_REQUEST));
    assert(*at(WIRES + 0x2088) == (1u << 22 | 5u << 16 | 1u << 14 | 4u << 9));
    *at(WIRES + PICTURE_CLOCK_STATE) = 0; isUnlocked = 1; assert(!startPictureClock());
    puts("right");
}
