// The way to the chips on PCI Express: the Wi-Fi's behind the first of three links, and in a Mac mini the controller of the USB-A
// sockets behind the second and Ethernet's behind the third. iBoot leaves them off. So this switches a link on and starts it,
// gives the chip addresses, and lets it reach the memory its driver (RadioRings.c, UsbXhci.c, Ethernet.c) shares with it, and
// nothing else, through Apple's address translation for devices.
//
// Where registers are and what their bits do is known from Asahi Linux; which values this Mac needs its device tree says.
#include "Radio.h"

typedef struct {
    uint32_t number;            // of 0 to 2: Wi-Fi, USB, Ethernet
    const char *path;
    uint32_t clockPin, resetPin;
    int (*givePower)(void);     // while the chip is held in reset; NULL: it has some
    uint32_t firstAddress, lastAddress;     // what is behind it, as seen there: whole megabytes
} Link;
#define LINK_BUS(link)          ((link)->number + 1)    // the number the bus behind it gets
#define ALL_PATH                "arm-io/apcie"

#define CONFIGURATION(bus, device) (0x690000000 + ((bus) << 20 | (device) << 15))
#define ALL_LINKS               0x680000000
#define WIRES                   0x680080000     // what drives them
#define WIRES_INSIDE            0x6800C0000
#define LINK_WIRES(link)        (0x680084000 + (link)->number * 0x4000)
#define TO_FABRIC               0x68C000000
#define LINK_REGISTERS(link)    (0x681000000 + (link)->number * 0x1000000)
#define TRANSLATION(link)       (LINK_REGISTERS(link) + 0x8000)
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

#define LINK_START(link)        (LINK_REGISTERS(link) + 0x080)
#define LINK_STATUS(link)       (LINK_REGISTERS(link) + 0x208)
#define LINK_IS_UP              1u
#define LINK_IS_BUSY            4u
#define LINK_CLOCK(link)        (LINK_REGISTERS(link) + 0x800)
#define LINK_READY(link)        (LINK_REGISTERS(link) + 0x804)
#define LINK_CLOCK_OUT(link)    (LINK_REGISTERS(link) + 0x810)    // what the chip runs by
#define LINK_NO_RESET(link)     (LINK_REGISTERS(link) + 0x814)
#define LINK_STREAMS(link)      (LINK_REGISTERS(link) + 0x828)    // whose requests are which stream of the translation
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
#define CLASS_ETHERNET          0x020000u
#define ADDRESS_IS_WIDE         4u
#define SEEN_BEHIND(address)    ((uint32_t)((address) - PCI_CHIPS_START) + 0xC0000000u)     // what this processor has there

#define POWER_OF(offset)        (0x23B700000 + (offset))
#define POWER_FULL              0xFu
#define POWER_IS(state)         ((state) >> 4 & 15)
#define POWER_KEPT              0xEFFFFCF0u     // but for the target, what it once was, and that it may choose by itself
#define PIN(number)             (0x23C100000 + (number) * 4)
#define PIN_WHAT_FOR            0x26Eu          // a line, its direction, and whether it is listened to
#define PIN_LISTENS             0x200u
#define PIN_IS_THE_LINKS        0x20u
#define PIN_SAYS                2u              // its lowest bit

static uint32_t readHead(uint32_t bus, uint32_t device, uint32_t offset) { return readDevice(CONFIGURATION(bus, device) + offset); }
static void writeHead(uint32_t bus, uint32_t device, uint32_t offset, uint32_t value) { writeDevice(CONFIGURATION(bus, device) + offset, value); }
static void changeRegister(PhysicalAddress address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }
static void changeHead(const Link *link, uint32_t offset, uint32_t cleared, uint32_t set) { changeRegister(CONFIGURATION(0, link->number) + offset, cleared, set); }

static int waitForRegister(PhysicalAddress address, uint32_t bits, uint32_t wanted, const char *what) {
    for (uint32_t waited = 0; waited < 250; waited++) {
        if ((readDevice(address) & bits) == wanted) return 1;
        sleepMilliseconds(1);
    }
    kernelPrint("PCI Express: %s: %x\n", what, readDevice(address));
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
    if (!setting) { kernelPrint("PCI Express: the device tree has no %s\n", name); return 0; }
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

static int startLink(const Link *link) {
    PhysicalAddress head = CONFIGURATION(0, link->number);
    changeRegister(PIN(link->clockPin), PIN_WHAT_FOR, PIN_IS_THE_LINKS | PIN_LISTENS);
    changeRegister(PIN(link->resetPin), PIN_WHAT_FOR | 1, PIN_SAYS);       // the chip is held in reset
    if (link->givePower) {
        if (!link->givePower()) return 0;
        sleepMilliseconds(100);
    }
    applySettings(link->path, "apcie-config-tunables", LINK_REGISTERS(link));
    changeRegister(LINK_CLOCK(link), 0, 1);
    changeRegister(LINK_WIRES(link) + 4, 0, WIRES_MAY_CHANGE);
    if (!askForClocks(LINK_WIRES(link))) return 0;
    changeRegister(LINK_WIRES(link) + 4, WIRES_MAY_CHANGE, 0);
    changeRegister(LINK_WIRES(link), 0, CLOCK_ON);
    changeRegister(LINK_CLOCK_OUT(link), 0, 1);
    sleepMilliseconds(1);
    changeRegister(LINK_NO_RESET(link), 0, 1);
    changeRegister(PIN(link->resetPin), 0, 1);
    sleepMilliseconds(100);
    if (!waitForRegister(LINK_READY(link), 1, 1, "the link is not ready") || !waitForRegister(LINK_STATUS(link), LINK_IS_BUSY, 0, "the link stays busy")) return 0;

    // The link's head can be written for a moment: how fast and how wide it may become.
    changeHead(link, CORE_MAY_CHANGE, 0, 1);
    applySettings(link->path, "pcie-rc-tunables", head);
    applySettings(link->path, "pcie-rc-gen3-shadow-tunables", head);
    applySettings(link->path, "pcie-rc-gen4-shadow-tunables", head);
    uint32_t length = 0;
    const uint32_t *told = readDeviceTree(link->path, "maximum-link-speed", &length);
    uint32_t speed = told && length >= 4 && *told >= 1 && *told <= 4 ? *told : 1;
    changeHead(link, LINK_CAPABILITIES, 0x3FF, 1u << 4 | speed);
    changeHead(link, LINK_CAPABILITIES_2, 0x7E, ((1u << speed) - 1) << 1);
    changeHead(link, LINK_CONTROL_2, 0xF, speed);
    changeHead(link, CORE_LINK_MODE, 0x3F0000, 0x10000);
    changeHead(link, CORE_LINK_WIDTH, 0x1F00, 0x100 | CORE_CHANGES_SPEED);
    changeHead(link, CORE_MAY_CHANGE, 1, 0);

    changeRegister(LINK_CLOCK_OUT(link), CLOCK_NEVER_RESTS, 0);
    changeRegister(LINK_CLOCK(link), CLOCK_NEVER_RESTS, 0);
    writeDevice(LINK_START(link), 1);
    return waitForRegister(LINK_STATUS(link), LINK_IS_UP, LINK_IS_UP, "nothing answers on the link");
}

// MARK: - What the chip can reach

#define TRANSLATE_COMMAND(link) (TRANSLATION(link) + 0x20)
#define TRANSLATE_WHICH(link)   (TRANSLATION(link) + 0x34)
#define TRANSLATE_ERROR(link)   (TRANSLATION(link) + 0x40)
#define TRANSLATE_ERROR_ADDRESS(link) (TRANSLATION(link) + 0x50)
#define TRANSLATE_STREAMS(link) (TRANSLATION(link) + 0xFC)
#define TRANSLATE_CONTROL(link) (TRANSLATION(link) + 0x100 + 4 * STREAM)
#define TRANSLATE_TABLES(link)  (TRANSLATION(link) + 0x200 + 16 * STREAM)     // four; the first is for the lowest addresses
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define CONTROL_TRANSLATES      0x80u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_ENTRIES          (DEVICE_PAGE / 8)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)

// The chip finds `size` bytes of memory from `start` on at `seenAt`; all of them within one of the lower tables.
static int openMemoryForChip(const Link *link, PhysicalAddress start, uint32_t size, uint32_t seenAt) {
    static uint64_t allTables[3][2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
    uint64_t (*tables)[DEVICE_ENTRIES] = allTables[link->number];
    for (uint32_t offset = 0; offset < size; offset += DEVICE_PAGE) {
        tables[1][(seenAt + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (start + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    }
    tables[0][seenAt / DEVICE_PAGE / DEVICE_ENTRIES] = physicalAddress(tables[1]) | ENTRY_IS_THERE;
    changeRegister(TRANSLATE_STREAMS(link), 0, 1u << STREAM);
    writeDevice(TRANSLATE_TABLES(link), (uint32_t)(physicalAddress(tables[0]) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(TRANSLATE_TABLES(link) + other * 4, 0);
    writeDevice(TRANSLATE_CONTROL(link), CONTROL_TRANSLATES);
    writeDevice(TRANSLATE_WHICH(link), 1u << STREAM);
    writeDevice(TRANSLATE_COMMAND(link), COMMAND_FORGET);
    if (!waitForRegister(TRANSLATE_COMMAND(link), COMMAND_IS_BUSY, 0, "the translation stays busy")) return 0;
    writeDevice(TRANSLATE_ERROR(link), readDevice(TRANSLATE_ERROR(link)));
    writeDevice(LINK_STREAMS(link), 1u << 31 | STREAM << 16 | LINK_BUS(link) << 8);
    return 1;
}

static void tellTranslation(const Link *link, const char *whose) {
    uint32_t error = readDevice(TRANSLATE_ERROR(link));
    if (error >> 31) kernelPrint("%s asked for memory it may not have: %x at %x\n", whose, error, readDevice(TRANSLATE_ERROR_ADDRESS(link)));
}

// Lets what is behind the link be reached, and asks the chip there who it is. ~0: nobody answers.
static uint32_t openBehindLink(const Link *link) {
    writeHead(0, link->number, HEAD_BUSES, LINK_BUS(link) << 16 | LINK_BUS(link) << 8);
    writeHead(0, link->number, HEAD_MEMORY, (link->lastAddress & 0xFFF00000) | link->firstAddress >> 16);
    writeHead(0, link->number, HEAD_FAST_MEMORY, 0x0000FFF0);                           // and nothing else
    changeHead(link, HEAD_COMMAND, 0xFFFF0000, MAY_ANSWER | MAY_ASK);
    uint32_t identifier = ~0u;
    for (uint32_t waited = 0; waited < 50 && (identifier == ~0u || (identifier & 0xFFFF) == 1); waited++) {    // it may ask for more time
        if (waited) sleepMilliseconds(20);
        identifier = readHead(LINK_BUS(link), 0, 0);
    }
    return identifier;
}
static void giveAddress(const Link *link, uint32_t place, uint32_t address) {
    writeHead(LINK_BUS(link), 0, place, address);
    if (readHead(LINK_BUS(link), 0, place) & ADDRESS_IS_WIDE) writeHead(LINK_BUS(link), 0, place + 4, 0);
}

// MARK: - The USB-A sockets' controller

static const Link usbLink = { 1, "arm-io/apcie/pci-bridge1", 151, 153, NULL, SEEN_BEHIND(PCI_CHIPS_START), SEEN_BEHIND(PCI_CHIPS_START) };

void tellUsbTranslation(void) { tellTranslation(&usbLink, "USB: the controller"); }

int reachUsbControllers(void) {
    if (!openDeviceTree()) { kernelPrint("USB: there is no device tree\n"); return 0; }
    uint32_t length;
    if (!readDeviceTree(usbLink.path, "name", &length)) { kernelPrint("USB: this Mac has no USB-A sockets\n"); return 0; }
    if (!startWires() || !startLink(&usbLink) || !openMemoryForChip(&usbLink, SHARED_MEMORY_ADDRESS, SHARED_MEMORY_SIZE, USB_SEES_MEMORY_AT)) return 0;
    uint32_t identifier = openBehindLink(&usbLink), class = readHead(LINK_BUS(&usbLink), 0, HEAD_CLASS) >> 8;
    kernelPrint("USB: link %x, chip %x of class %x\n", readDevice(LINK_STATUS(&usbLink)), identifier, class);
    if (identifier == ~0u || class != CLASS_XHCI) return 0;
    writeHead(LINK_BUS(&usbLink), 0, HEAD_COMMAND, 0);
    giveAddress(&usbLink, HEAD_ADDRESSES, usbLink.firstAddress);
    writeHead(LINK_BUS(&usbLink), 0, HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
    return 1;
}

// MARK: - The Wi-Fi's chip

static const Link radioLink = { 0, "arm-io/apcie/pci-bridge0", 150, 152, giveRadioPower, SEEN_BEHIND(RADIO_MEMORY), SEEN_BEHIND(RADIO_REGISTERS) };

uint32_t readRadioHead(uint32_t offset) { return readHead(LINK_BUS(&radioLink), 0, offset); }
void writeRadioHead(uint32_t offset, uint32_t value) { writeHead(LINK_BUS(&radioLink), 0, offset, value); }
void tellRadioTranslation(void) { tellTranslation(&radioLink, "Wi-Fi: the chip"); }

int reachRadio(PhysicalAddress memory, uint32_t byteCount) {
    changeRegister(LINK_START(&radioLink), 1, 0);       // it may have been in use
    if (!startWires() || !startLink(&radioLink) || !openMemoryForChip(&radioLink, memory, byteCount, RADIO_SEES_MEMORY_AT)) return 0;
    uint32_t identifier = openBehindLink(&radioLink);
    kernelPrint("Wi-Fi: link %x, chip %x\n", readDevice(LINK_STATUS(&radioLink)), identifier);
    if (identifier == ~0u) return 0;
    writeRadioHead(HEAD_COMMAND, 0);
    giveAddress(&radioLink, HEAD_ADDRESSES, SEEN_BEHIND(RADIO_REGISTERS));
    giveAddress(&radioLink, HEAD_ADDRESSES + 8, SEEN_BEHIND(RADIO_MEMORY));
    writeRadioHead(HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
    return 1;
}

// MARK: - Ethernet's chip

static const Link ethernetLink = { 2, "arm-io/apcie/pci-bridge2", 32, 33, NULL, SEEN_BEHIND(ETHERNET_ADDRESS), SEEN_BEHIND(ETHERNET_ADDRESS) };

uint32_t readEthernetHead(uint32_t offset) { return readHead(LINK_BUS(&ethernetLink), 0, offset); }
void writeEthernetHead(uint32_t offset, uint32_t value) { writeHead(LINK_BUS(&ethernetLink), 0, offset, value); }
void tellEthernetTranslation(void) { tellTranslation(&ethernetLink, "Ethernet: the controller"); }

int reachEthernet(PhysicalAddress memory, uint32_t byteCount) {
    if (!startWires() || !startLink(&ethernetLink) || !openMemoryForChip(&ethernetLink, memory, byteCount, ETHERNET_SEES_MEMORY_AT)) return 0;
    uint32_t identifier = openBehindLink(&ethernetLink), class = readEthernetHead(HEAD_CLASS) >> 8;
    kernelPrint("Ethernet: link %x, chip %x of class %x\n", readDevice(LINK_STATUS(&ethernetLink)), identifier, class);
    if (identifier == ~0u || class != CLASS_ETHERNET) return 0;
    writeEthernetHead(HEAD_COMMAND, 0);
    giveAddress(&ethernetLink, HEAD_ADDRESSES, ethernetLink.firstAddress);
    writeEthernetHead(HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
    return 1;
}
