// The way to the USB-A sockets of a Mac mini: their controller is a chip of its own on PCI Express, behind the second of
// three links. iBoot leaves that off. So this switches it on, starts the link, gives the chip addresses, and lets it reach
// the memory UsbXhci.c shares with it, and nothing else, through Apple's address translation for devices.
//
// Where registers are and what their bits do is known from Asahi Linux; which values this Mac needs its device tree says.
#include "Peripherals.h"

#define LINK                    1u              // of 0 to 2: Wi-Fi, USB, Ethernet
#define LINK_BUS                2u              // the number the bus behind it gets
#define LINK_PATH               "arm-io/apcie/pci-bridge1"
#define ALL_PATH                "arm-io/apcie"

#define CONFIGURATION(bus, device) (0x690000000 + ((bus) << 20 | (device) << 15))
#define ALL_LINKS               0x680000000
#define WIRES                   0x680080000     // what drives them
#define WIRES_INSIDE            0x6800C0000
#define LINK_WIRES              (0x680084000 + LINK * 0x4000)
#define TO_FABRIC               0x68C000000
#define LINK_REGISTERS          (0x681000000 + LINK * 0x1000000)
#define TRANSLATION             (LINK_REGISTERS + 0x8000)
#define FUSES                   0x23D2BC000

#define ALL_WIRES_RUN           (ALL_LINKS + 0x24)
#define CLOCK_ASK_0             1u              // both in WIRES and LINK_WIRES
#define CLOCK_ASK_1             2u
#define CLOCK_THERE_0           4u
#define CLOCK_THERE_1           8u
#define WIRES_RESET             0x80u
#define CLOCK_ON                (3u << 9)
#define CLOCK_NEVER_RESTS       0x100u          // in LINK_CLOCK and LINK_CLOCK_OUT
#define WIRES_MAY_CHANGE        (1u << 15)      // in the register after

#define LINK_START              (LINK_REGISTERS + 0x080)
#define LINK_STATUS             (LINK_REGISTERS + 0x208)
#define LINK_IS_UP              1u
#define LINK_IS_BUSY            4u
#define LINK_CLOCK              (LINK_REGISTERS + 0x800)
#define LINK_READY              (LINK_REGISTERS + 0x804)
#define LINK_CLOCK_OUT          (LINK_REGISTERS + 0x810)    // what the chip runs by
#define LINK_NO_RESET           (LINK_REGISTERS + 0x814)
#define LINK_STREAMS            (LINK_REGISTERS + 0x828)    // whose requests are which stream of the translation
#define STREAM                  1u

// In the link's own head (a DesignWare core's), beside the usual.
#define CORE_LINK_MODE          0x710u
#define CORE_LINK_WIDTH         0x80Cu
#define CORE_CHANGES_SPEED      (1u << 17)
#define CORE_MAY_CHANGE         0x8BCu
#define LINK_CAPABILITIES       (0x70u + 0x0C)
#define LINK_CAPABILITIES_2     (0x70u + 0x2C)
#define LINK_CONTROL_2          (0x70u + 0x30)

// In the head every PCI device has.
#define HEAD_COMMAND            0x04u
#define HEAD_CLASS              0x08u
#define HEAD_ADDRESSES          0x10u
#define HEAD_BUSES              0x18u
#define HEAD_MEMORY             0x20u
#define HEAD_FAST_MEMORY        0x24u
#define MAY_ANSWER              2u              // for memory
#define MAY_ASK                 4u
#define NO_LINE_INTERRUPTS      0x400u
#define CLASS_XHCI              0x0C0330u
#define ADDRESS_IS_WIDE         4u
#define PCI_ADDRESS             0xC0000000u     // as USB_ADDRESS is seen behind the link

#define POWER_OF(offset)        (0x23B700000 + (offset))
#define POWER_FULL              0xFu
#define POWER_IS(state)         ((state) >> 4 & 15)
#define POWER_KEPT              0xEFFFFCF0u     // but for the target, what it once was, and that it may choose by itself
#define PIN(number)             (0x23C100000 + (number) * 4)
#define PIN_CLOCK_WANTED        151u
#define PIN_NO_RESET            153u
#define PIN_WHAT_FOR            0x26Eu          // a line, its direction, and whether it is listened to
#define PIN_LISTENS             0x200u
#define PIN_IS_THE_LINKS        0x20u
#define PIN_SAYS                2u              // its lowest bit

static uint32_t readHead(uint32_t bus, uint32_t device, uint32_t offset) { return readDevice(CONFIGURATION(bus, device) + offset); }
static void writeHead(uint32_t bus, uint32_t device, uint32_t offset, uint32_t value) { writeDevice(CONFIGURATION(bus, device) + offset, value); }
static void changeRegister(PhysicalAddress address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }
static void changeHead(uint32_t offset, uint32_t cleared, uint32_t set) { changeRegister(CONFIGURATION(0, LINK) + offset, cleared, set); }

static int waitForRegister(PhysicalAddress address, uint32_t bits, uint32_t wanted, const char *what) {
    for (uint32_t waited = 0; waited < 250; waited++) {
        if ((readDevice(address) & bits) == wanted) return 1;
        sleepMilliseconds(1);
    }
    kernelPrint("USB: %s: %x\n", what, readDevice(address));
    return 0;
}

static int switchOn(uint32_t offset) {
    PhysicalAddress address = POWER_OF(offset);
    if (POWER_IS(readDevice(address)) == POWER_FULL) return 1;
    writeDevice(address, (readDevice(address) & POWER_KEPT) | POWER_FULL);
    return waitForRegister(address, POWER_FULL << 4, POWER_FULL << 4, "no power for PCI Express");
}

// Settings from the device tree: each an offset, how many bytes, which bits, and what they become.
static int applySettings(const char *path, const char *name, PhysicalAddress base) {
    typedef struct { uint32_t offset, size, bits[2], value[2]; } Setting;
    uint32_t length = 0;
    const Setting *setting = readDeviceTree(path, name, &length);
    if (!setting) { kernelPrint("USB: the device tree has no %s\n", name); return 0; }
    for (; length >= sizeof *setting; length -= sizeof *setting, setting++) {
        PhysicalAddress address = base + setting->offset;
        if (setting->size == 1) {
            volatile uint8_t *place = kernelAddress(address);
            *place = (uint8_t)((*place & ~setting->bits[0]) | setting->value[0]);
        } else if (setting->size == 2) {
            volatile uint16_t *place = kernelAddress(address);
            *place = (uint16_t)((*place & ~setting->bits[0]) | setting->value[0]);
        } else if (setting->size == 4) {
            changeRegister(address, setting->bits[0], setting->value[0]);
        } else if (setting->size == 8) {
            volatile uint64_t *place = kernelAddress(address);
            uint64_t bits, value;
            memcpy(&bits, setting->bits, 8);
            memcpy(&value, setting->value, 8);
            *place = (*place & ~bits) | value;
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    return 1;
}

// What was measured of this chip when it was made, burnt into it: bits of a word go to bits of a register.
static void applyFuses(void) {
    static const struct { uint16_t from, to; uint8_t fromBit, toBit, count; } fuses[] = {
        { 0x084, 0x6238, 4, 0, 6 }, { 0x084, 0x6220, 10, 14, 3 }, { 0x084, 0x62A4, 13, 17, 2 }, { 0x418, 0x522C, 27, 9, 2 },
        { 0x418, 0x522C, 13, 12, 3 }, { 0x418, 0x5220, 18, 14, 3 }, { 0x418, 0x52A4, 21, 17, 2 }, { 0x418, 0x522C, 23, 16, 5 },
        { 0x418, 0x5278, 23, 20, 3 }, { 0x418, 0x5018, 31, 2, 1 }, { 0x41C, 0x1204, 0, 2, 5 }
    };
    for (uint32_t index = 0; index < sizeof fuses / sizeof *fuses; index++) {
        uint32_t bits = (1u << fuses[index].count) - 1;
        changeRegister(WIRES_INSIDE + fuses[index].to, bits << fuses[index].toBit, (readDevice(FUSES + fuses[index].from) >> fuses[index].fromBit & bits) << fuses[index].toBit);
    }
}

static int askForClocks(PhysicalAddress wires) {
    changeRegister(wires, 0, CLOCK_ASK_0);
    if (!waitForRegister(wires, CLOCK_THERE_0, CLOCK_THERE_0, "the first clock does not come")) return 0;
    changeRegister(wires, 0, CLOCK_ASK_1);
    return waitForRegister(wires, CLOCK_THERE_1, CLOCK_THERE_1, "the second clock does not come");
}

static int startWires(void) {
    if (!switchOn(0x1A0) || !switchOn(0x348) || !switchOn(0x3E8)) return 0;
    if (readDevice(WIRES) & CLOCK_THERE_1 && !(readDevice(WIRES) & WIRES_RESET)) return 1;      // they run already
    applySettings(ALL_PATH, "apcie-axi2af-tunables", TO_FABRIC);
    writeDevice(ALL_LINKS + 4, 0);
    applySettings(ALL_PATH, "apcie-common-tunables", ALL_LINKS);
    applySettings(ALL_PATH, "apcie-phy-tunables", WIRES);
    if (!askForClocks(WIRES)) return 0;
    changeRegister(WIRES, WIRES_RESET, 0);
    sleepMilliseconds(1);
    changeRegister(ALL_WIRES_RUN, 0, 1);
    sleepMilliseconds(1);
    applyFuses();
    return applySettings(ALL_PATH, "apcie-phy-ip-pll-tunables", WIRES_INSIDE) && applySettings(ALL_PATH, "apcie-phy-ip-auspma-tunables", WIRES_INSIDE);
}

static int startLink(void) {
    PhysicalAddress head = CONFIGURATION(0, LINK);
    changeRegister(PIN(PIN_CLOCK_WANTED), PIN_WHAT_FOR, PIN_IS_THE_LINKS | PIN_LISTENS);
    changeRegister(PIN(PIN_NO_RESET), PIN_WHAT_FOR | 1, PIN_SAYS);       // the chip is held in reset
    applySettings(LINK_PATH, "apcie-config-tunables", LINK_REGISTERS);
    changeRegister(LINK_CLOCK, 0, 1);
    changeRegister(LINK_WIRES + 4, 0, WIRES_MAY_CHANGE);
    if (!askForClocks(LINK_WIRES)) return 0;
    changeRegister(LINK_WIRES + 4, WIRES_MAY_CHANGE, 0);
    changeRegister(LINK_WIRES, 0, CLOCK_ON);
    changeRegister(LINK_CLOCK_OUT, 0, 1);
    sleepMilliseconds(1);
    changeRegister(LINK_NO_RESET, 0, 1);
    changeRegister(PIN(PIN_NO_RESET), 0, 1);
    sleepMilliseconds(100);
    if (!waitForRegister(LINK_READY, 1, 1, "the link is not ready") || !waitForRegister(LINK_STATUS, LINK_IS_BUSY, 0, "the link stays busy")) return 0;

    // The link's head can be written for a moment: how fast and how wide it may become.
    changeHead(CORE_MAY_CHANGE, 0, 1);
    applySettings(LINK_PATH, "pcie-rc-tunables", head);
    applySettings(LINK_PATH, "pcie-rc-gen3-shadow-tunables", head);
    applySettings(LINK_PATH, "pcie-rc-gen4-shadow-tunables", head);
    uint32_t length = 0;
    const uint32_t *told = readDeviceTree(LINK_PATH, "maximum-link-speed", &length);
    uint32_t speed = told && length >= 4 && *told >= 1 && *told <= 4 ? *told : 1;
    changeHead(LINK_CAPABILITIES, 0x3FF, 1u << 4 | speed);
    changeHead(LINK_CAPABILITIES_2, 0x7E, ((1u << speed) - 1) << 1);
    changeHead(LINK_CONTROL_2, 0xF, speed);
    changeHead(CORE_LINK_MODE, 0x3F0000, 0x10000);
    changeHead(CORE_LINK_WIDTH, 0x1F00, 0x100 | CORE_CHANGES_SPEED);
    changeHead(CORE_MAY_CHANGE, 1, 0);

    changeRegister(LINK_CLOCK_OUT, CLOCK_NEVER_RESTS, 0);
    changeRegister(LINK_CLOCK, CLOCK_NEVER_RESTS, 0);
    writeDevice(LINK_START, 1);
    return waitForRegister(LINK_STATUS, LINK_IS_UP, LINK_IS_UP, "nothing answers on the link");
}

// MARK: - What the chip can reach

#define TRANSLATE_COMMAND       (TRANSLATION + 0x20)
#define TRANSLATE_WHICH         (TRANSLATION + 0x34)
#define TRANSLATE_ERROR         (TRANSLATION + 0x40)
#define TRANSLATE_ERROR_ADDRESS (TRANSLATION + 0x50)
#define TRANSLATE_STREAMS       (TRANSLATION + 0xFC)
#define TRANSLATE_CONTROL       (TRANSLATION + 0x100 + 4 * STREAM)
#define TRANSLATE_TABLES        (TRANSLATION + 0x200 + 16 * STREAM)     // four; the first is for the lowest addresses
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define CONTROL_TRANSLATES      0x80u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_ENTRIES          (DEVICE_PAGE / 8)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)

static int openMemoryForChip(void) {
    static uint64_t tables[2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
    for (uint64_t offset = 0; offset < SHARED_MEMORY_SIZE; offset += DEVICE_PAGE) {
        tables[1][(USB_SEES_MEMORY_AT + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (SHARED_MEMORY_ADDRESS + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    }
    tables[0][USB_SEES_MEMORY_AT / DEVICE_PAGE / DEVICE_ENTRIES] = physicalAddress(tables[1]) | ENTRY_IS_THERE;
    changeRegister(TRANSLATE_STREAMS, 0, 1u << STREAM);
    writeDevice(TRANSLATE_TABLES, (uint32_t)(physicalAddress(tables[0]) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(TRANSLATE_TABLES + other * 4, 0);
    writeDevice(TRANSLATE_CONTROL, CONTROL_TRANSLATES);
    writeDevice(TRANSLATE_WHICH, 1u << STREAM);
    writeDevice(TRANSLATE_COMMAND, COMMAND_FORGET);
    if (!waitForRegister(TRANSLATE_COMMAND, COMMAND_IS_BUSY, 0, "the translation stays busy")) return 0;
    writeDevice(TRANSLATE_ERROR, readDevice(TRANSLATE_ERROR));
    writeDevice(LINK_STREAMS, 1u << 31 | STREAM << 16 | LINK_BUS << 8);
    return 1;
}

void tellUsbTranslation(void) {
    uint32_t error = readDevice(TRANSLATE_ERROR);
    if (error >> 31) kernelPrint("USB: the controller asked for memory it may not have: %x at %x\n", error, readDevice(TRANSLATE_ERROR_ADDRESS));
}

int reachUsbControllers(void) {
    if (!openDeviceTree()) { kernelPrint("USB: there is no device tree\n"); return 0; }
    uint32_t length;
    if (!readDeviceTree(LINK_PATH, "name", &length)) { kernelPrint("USB: this Mac has no USB-A sockets\n"); return 0; }
    if (!startWires() || !startLink() || !openMemoryForChip()) return 0;

    writeHead(0, LINK, HEAD_BUSES, LINK_BUS << 16 | LINK_BUS << 8);
    writeHead(0, LINK, HEAD_MEMORY, (PCI_ADDRESS & 0xFFF00000) | PCI_ADDRESS >> 16);    // one megabyte is behind the link
    writeHead(0, LINK, HEAD_FAST_MEMORY, 0x0000FFF0);                                   // and nothing else
    changeHead(HEAD_COMMAND, 0xFFFF0000, MAY_ANSWER | MAY_ASK);
    uint32_t identifier = ~0u;
    for (uint32_t waited = 0; waited < 50 && (identifier == ~0u || (identifier & 0xFFFF) == 1); waited++) {    // it may ask for more time
        if (waited) sleepMilliseconds(20);
        identifier = readHead(LINK_BUS, 0, 0);
    }
    uint32_t class = readHead(LINK_BUS, 0, HEAD_CLASS) >> 8;
    kernelPrint("USB: link %x, chip %x of class %x\n", readDevice(LINK_STATUS), identifier, class);
    if (identifier == ~0u || class != CLASS_XHCI) return 0;
    writeHead(LINK_BUS, 0, HEAD_COMMAND, 0);
    writeHead(LINK_BUS, 0, HEAD_ADDRESSES, PCI_ADDRESS);
    if (readHead(LINK_BUS, 0, HEAD_ADDRESSES) & ADDRESS_IS_WIDE) writeHead(LINK_BUS, 0, HEAD_ADDRESSES + 4, 0);
    writeHead(LINK_BUS, 0, HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
    return 1;
}
