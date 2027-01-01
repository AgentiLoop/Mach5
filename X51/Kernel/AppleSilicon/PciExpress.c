// The way to the chips on PCI Express: the Wi-Fi's behind the first of three links, with Bluetooth in the same chip, and in a Mac mini the controller of the USB-A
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

#define TRANSLATE_COMMAND       0x20u
#define TRANSLATE_WHICH         0x34u
#define TRANSLATE_ERROR         0x40u
#define TRANSLATE_ERROR_ADDRESS 0x50u
#define TRANSLATE_STREAMS       0xFCu
#define TRANSLATE_CONTROL       (0x100u + 4 * STREAM)
#define TRANSLATE_TABLES        (0x200u + 16 * STREAM)      // four; the first is for the lowest addresses
#define TRANSLATE_FAR_TABLES    (0x400u + 16 * STREAM)      // where there are 64 streams
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define CONTROL_TRANSLATES      0x80u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_ENTRIES          (DEVICE_PAGE / 8)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)

// A chip finds `size` bytes of memory from `start` on at `seenAt`; all of them within one of the lower tables.
static int openMemoryThrough(PhysicalAddress translation, uint32_t tablesPlace, uint64_t (*tables)[DEVICE_ENTRIES], PhysicalAddress start, uint32_t size, uint32_t seenAt) {
    for (uint32_t offset = 0; offset < size; offset += DEVICE_PAGE) {
        tables[1][(seenAt + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (start + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    }
    tables[0][seenAt / DEVICE_PAGE / DEVICE_ENTRIES] = physicalAddress(tables[1]) | ENTRY_IS_THERE;
    changeRegister(translation + TRANSLATE_STREAMS, 0, 1u << STREAM);
    writeDevice(translation + tablesPlace, (uint32_t)(physicalAddress(tables[0]) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(translation + tablesPlace + other * 4, 0);
    writeDevice(translation + TRANSLATE_CONTROL, CONTROL_TRANSLATES);
    writeDevice(translation + TRANSLATE_WHICH, 1u << STREAM);
    writeDevice(translation + TRANSLATE_COMMAND, COMMAND_FORGET);
    if (!waitForRegister(translation + TRANSLATE_COMMAND, COMMAND_IS_BUSY, 0, "the translation stays busy")) return 0;
    writeDevice(translation + TRANSLATE_ERROR, readDevice(translation + TRANSLATE_ERROR));
    return 1;
}
static int openMemoryForChip(const Link *link, PhysicalAddress start, uint32_t size, uint32_t seenAt) {
    static uint64_t allTables[3][2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
    if (!openMemoryThrough(TRANSLATION(link), TRANSLATE_TABLES, allTables[link->number], start, size, seenAt)) return 0;
    writeDevice(LINK_STREAMS(link), 1u << 31 | STREAM << 16 | LINK_BUS(link) << 8);
    return 1;
}

static void tellTranslation(const Link *link, const char *whose) {
    uint32_t error = readDevice(TRANSLATION(link) + TRANSLATE_ERROR);
    if (error >> 31) kernelPrint("%s asked for memory it may not have: %x at %x\n", whose, error, readDevice(TRANSLATION(link) + TRANSLATE_ERROR_ADDRESS));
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

static const Link radioLink = { 0, "arm-io/apcie/pci-bridge0", 150, 152, giveRadioPower, SEEN_BEHIND(RADIO_MEMORY), SEEN_BEHIND(BLUETOOTH_MEMORY + 0xF00000) };
static uint32_t radioLinkCount;
static int radioLinkIsOpen, radioLinkIsBusy;

uint32_t readRadioHead(uint32_t offset) { return readHead(LINK_BUS(&radioLink), 0, offset); }
void writeRadioHead(uint32_t offset, uint32_t value) { writeHead(LINK_BUS(&radioLink), 0, offset, value); }
void tellRadioTranslation(void) { tellTranslation(&radioLink, "Wi-Fi: the chip"); }

uint32_t radioLinkAge(void) { return radioLinkIsOpen && !radioLinkIsBusy ? radioLinkCount : 0; }

// Wi-Fi and Bluetooth are one chip behind one link: whoever comes first opens it.
static int openRadioLink(int isAnew) {
    while (radioLinkIsBusy) sleepMilliseconds(5);
    if (radioLinkIsOpen && !isAnew) return 1;
    radioLinkIsBusy = 1;
    radioLinkIsOpen = 0;
    radioLinkCount++;
    changeRegister(LINK_START(&radioLink), 1, 0);       // it may have been in use
    if (startWires() && startLink(&radioLink)) {
        uint32_t identifier = openBehindLink(&radioLink);
        kernelPrint("Wi-Fi: link %x, chip %x\n", readDevice(LINK_STATUS(&radioLink)), identifier);
        radioLinkIsOpen = identifier != ~0u;
    }
    radioLinkIsBusy = 0;
    return radioLinkIsOpen;
}

int reachRadio(PhysicalAddress memory, uint32_t byteCount) {
    static int wasReached;      // once more means that something went wrong
    if (!openRadioLink(wasReached)) return 0;
    wasReached = 1;
    if (!openMemoryForChip(&radioLink, memory, byteCount, RADIO_SEES_MEMORY_AT)) return 0;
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

// MARK: - The chips in a Thunderbolt device: behind the back left socket's own controller, whose link goes through Thunderbolt.
// The device has a switch, with its chips behind some of that's ports; here only USB controllers are of use. Which values the
// controller begins with was seen of macOS.

#define TUNNEL_PATH             "arm-io/apciec0"
#define TUNNEL_POWER            0x428u
#define TUNNEL_HEADS            0x3B0000000
#define TUNNEL_FABRIC           0x3A0004000
#define TUNNEL_INSIDE           0x3A0200000
#define TUNNEL                  0x3A1000000             // as LINK_REGISTERS
#define TUNNEL_TRANSLATION      (TUNNEL + 0x8000)
#define TUNNEL_START            (TUNNEL + 0x080)
#define TUNNEL_EVENTS           (TUNNEL + 0x100)
#define EVENT_LINK_UP           (1u << 12)
#define EVENT_LINK_DOWN         (1u << 14)
#define EVENT_TUNNEL_LOST       (1u << 31)
#define TUNNEL_CLOCK            (TUNNEL + 0x800)
#define TUNNEL_READY            (TUNNEL + 0x804)
#define TUNNEL_NO_RESET         (TUNNEL + 0x814)
#define TUNNEL_STREAMS          (TUNNEL + 0x828)
#define TUNNEL_STREAM_COUNT     64u
#define TUNNEL_HELD             (TUNNEL + 0x988)        // in reset
#define TUNNEL_IS_HELD          (TUNNEL + 0x98C)        // the same, or there is no way through Thunderbolt
#define TRAINING_MILLISECONDS   1500u
#define SWITCHES_DEEP           6u
#define EXPRESS_PART            0x10u
#define ROLE_UP_STREAM          5u              // the switch's own end: behind it all of its ports are on one bus
#define HEAD_KIND               0x0Cu
#define HEAD_PARTS              0x34u
#define FAR_ADDRESS             0x80000000u     // as seen there: FAR_CHIPS_START
#define MEGABYTE                0x100000u

static PhysicalAddress farUsb[FAR_USB_LIMIT];
static volatile uint32_t farUsbCount;
static volatile int farUsbIsHeld;
static uint32_t lastFarBus, nextFarAddress, foundCount;
static int isTunnelOpen;

static PhysicalAddress farHead(uint32_t bus, uint32_t device) { return TUNNEL_HEADS + (bus << 20 | device << 15); }

const char *openTunnel(void) {
    static const struct { uint16_t place; uint32_t value; } first[] = {
        { 0x08C, 0x110 }, { 0x100, ~0u }, { 0x148, ~0u }, { 0x210, ~0u }, { 0x080, 0 }, { 0x084, 0 }, { 0x104, ~0u }, { 0x124, 0 }, { 0x128, 0 }, { 0x168, 0 }, { 0x13C, 0x10 },
        { 0x800, 0x100100 }, { 0x808, 0x100045 }, { 0x810, 0x100 }, { 0x814, 0 }, { 0x130, 0x208 }, { 0x140, 0x10 }, { 0x144, 0x253770 }, { 0x21C, 0 }, { 0x81C, 0 }, { 0x824, 0 },
    };
    static uint64_t tables[2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
    uint32_t length = 0;
    if (!readDeviceTree(TUNNEL_PATH, "name", &length)) return "this Mac has no controller for them";
    writeDevice(POWER_OF(TUNNEL_POWER), readDevice(POWER_OF(TUNNEL_POWER)) & POWER_KEPT);       // so that it begins anew
    if (!waitForRegister(POWER_OF(TUNNEL_POWER), POWER_FULL << 4, 0, "the tunnel's power stays on") || !switchOn(TUNNEL_POWER)) return "no power";
    isTunnelOpen = 1;
    for (uint32_t index = 0; index < sizeof first / sizeof *first; index++) writeDevice(TUNNEL + first[index].place, first[index].value);
    for (uint32_t index = 0; index < TUNNEL_STREAM_COUNT; index++) writeDevice(TUNNEL_STREAMS + index * 4, 0);
    if (!applySettings(TUNNEL_PATH, "atc-apcie-debug-tunables", TUNNEL_INSIDE) || !applySettings(TUNNEL_PATH, "atc-apcie-fabric-tunables", TUNNEL_FABRIC) || !applySettings(TUNNEL_PATH, "apcie-config-tunables", TUNNEL)) return "its settings are missing";
    changeRegister(TUNNEL_NO_RESET, 0, 1);
    changeRegister(TUNNEL_CLOCK, 0, 1);
    if (!waitForRegister(TUNNEL_READY, 1, 1, "the tunnel is not ready")) return "its controller does not start";
    changeRegister(TUNNEL_CLOCK, CLOCK_NEVER_RESTS, 0);
    if (readDevice(TUNNEL_HEADS + HEAD_CLASS) >> 16 != 0x0604) return "its controller is not as it should be";
    applySettings(TUNNEL_PATH, "atc-apcie-rc-tunables", TUNNEL_HEADS);
    return openMemoryThrough(TUNNEL_TRANSLATION, TRANSLATE_FAR_TABLES, tables, SHARED_MEMORY_ADDRESS, SHARED_MEMORY_SIZE, USB_SEES_MEMORY_AT) ? NULL : "they cannot reach memory";
}

static uint32_t findExpressPart(PhysicalAddress head) {        // 0: none
    uint32_t place = readDevice(head + HEAD_PARTS) & 0xFC;
    for (uint32_t count = 0; place && count < 48; count++) {
        uint32_t word = readDevice(head + place);
        if ((word & 0xFF) == EXPRESS_PART) return place;
        place = word >> 8 & 0xFC;
    }
    return 0;
}
static uint32_t askWho(PhysicalAddress head, uint32_t patience) {      // ~0: nobody
    uint32_t identifier = readDevice(head);
    for (uint32_t waited = 0; waited < patience && (identifier == ~0u || (identifier & 0xFFFF) == 1); waited += 20) { sleepMilliseconds(20); identifier = readDevice(head); }
    return (identifier & 0xFFFF) == 1 ? ~0u : identifier;
}
static void openFarBus(uint32_t bus, uint32_t deviceCount, uint32_t patience, uint32_t depth) {
    for (uint32_t device = 0; device < deviceCount; device++) {
        PhysicalAddress head = farHead(bus, device);
        uint32_t identifier = askWho(head, patience);
        if (identifier == ~0u) continue;
        uint32_t class = readDevice(head + HEAD_CLASS) >> 8, kind = readDevice(head + HEAD_KIND) >> 16 & 0x7F, express = findExpressPart(head);
        if (express) writeDevice(head + express + 0x10, readDevice(head + express + 0x10) & 0xFFFC);       // a link that rests is lost through Thunderbolt
        kernelPrint("PCI Express: through Thunderbolt: bus %u, %u: %04x:%04x, class %06x\n", (unsigned)bus, (unsigned)device, (unsigned)(identifier & 0xFFFF), (unsigned)(identifier >> 16), (unsigned)class);
        if (kind == 1 && depth < SWITCHES_DEEP) {
            uint32_t behind = ++lastFarBus, start = nextFarAddress, role = express ? readDevice(head + express) >> 20 & 15 : 0;
            writeDevice(head + HEAD_BUSES, 0xFFu << 16 | behind << 8 | bus);
            openFarBus(behind, role == ROLE_UP_STREAM ? 32 : 1, role == ROLE_UP_STREAM ? 0 : bus ? 300 : 1000, depth + 1);
            writeDevice(head + HEAD_BUSES, lastFarBus << 16 | behind << 8 | bus);
            writeDevice(head + HEAD_MEMORY, nextFarAddress > start ? ((nextFarAddress - 1) & 0xFFF00000) | start >> 16 : 0x0000FFF0);
            writeDevice(head + HEAD_FAST_MEMORY, 0x0000FFF0);
            changeRegister(head + HEAD_COMMAND, 0xFFFF0000, MAY_ANSWER | MAY_ASK);
        } else if (kind == 0 && class == CLASS_XHCI && foundCount < FAR_USB_LIMIT) {
            writeDevice(head + HEAD_COMMAND, 0);
            writeDevice(head + HEAD_ADDRESSES, nextFarAddress);
            if (readDevice(head + HEAD_ADDRESSES) & ADDRESS_IS_WIDE) writeDevice(head + HEAD_ADDRESSES + 4, 0);
            writeDevice(head + HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
            writeDevice(TUNNEL_STREAMS + foundCount * 4, 1u << 31 | STREAM << 16 | bus << 8 | device << 3);
            farUsb[foundCount++] = FAR_CHIPS_START + (nextFarAddress - FAR_ADDRESS);
            nextFarAddress += MEGABYTE;
        }
    }
}

const char *reachFarChips(void) {
    farUsbCount = 0;
    for (uint32_t waited = 0; farUsbIsHeld; waited += 10) { if (waited > 3000) return "USB does not let go of them"; sleepMilliseconds(10); }
    writeDevice(TUNNEL_HELD, 0);
    if (!waitForRegister(TUNNEL_IS_HELD, 1, 0, "the tunnel does not come")) return "nothing comes through Thunderbolt";
    writeDevice(TUNNEL_EVENTS, EVENT_LINK_UP | EVENT_LINK_DOWN | EVENT_TUNNEL_LOST);
    changeRegister(TUNNEL_START, 0, 1);
    uint32_t again = 0, waited = 0;
    for (uint32_t events; !((events = readDevice(TUNNEL_EVENTS)) & EVENT_LINK_UP); waited += 2) {
        if (waited >= TRAINING_MILLISECONDS) { changeRegister(TUNNEL_START, 1, 0); return "their link does not come up"; }
        if (events & EVENT_LINK_DOWN) {         // the first one often goes down at once
            writeDevice(TUNNEL_EVENTS, EVENT_LINK_DOWN);
            changeRegister(TUNNEL_START, 1, 0);
            sleepMilliseconds(2);
            changeRegister(TUNNEL_START, 0, 1);
            again++;
        }
        sleepMilliseconds(2);
    }
    writeDevice(TUNNEL_EVENTS, EVENT_LINK_UP | EVENT_LINK_DOWN | EVENT_TUNNEL_LOST);
    kernelPrint("PCI Express: through Thunderbolt: the link is up after %u ms, begun again %u times\n", (unsigned)waited, (unsigned)again);
    sleepMilliseconds(100);
    lastFarBus = foundCount = 0;
    nextFarAddress = FAR_ADDRESS;
    openFarBus(0, 1, 0, 0);
    if (!foundCount) return "there is no USB controller among them";
    farUsbCount = foundCount;
    return NULL;
}

uint64_t farUsbController(uint32_t index) {
    if (index >= farUsbCount) return 0;
    if (readDevice(TUNNEL_EVENTS) & (EVENT_LINK_DOWN | EVENT_TUNNEL_LOST)) { farUsbCount = 0; kernelPrint("PCI Express: through Thunderbolt: the link is lost\n"); return 0; }
    return farUsb[index];
}
void holdFarUsb(int isHeld) { farUsbIsHeld = isHeld; }

void closeTunnel(void) {
    farUsbCount = 0;
    if (!isTunnelOpen) return;
    for (uint32_t waited = 0; farUsbIsHeld && waited < 3000; waited += 10) sleepMilliseconds(10);
    isTunnelOpen = 0;
    if (farUsbIsHeld) kernelPrint("PCI Express: USB has not let go of the Thunderbolt device\n");
    uint32_t error = readDevice(TUNNEL_TRANSLATION + TRANSLATE_ERROR);
    if (error >> 31) kernelPrint("PCI Express: through Thunderbolt: memory was asked for that may not be: %x at %x\n", (unsigned)error, (unsigned)readDevice(TUNNEL_TRANSLATION + TRANSLATE_ERROR_ADDRESS));
    writeDevice(TUNNEL_START, 0);
    writeDevice(TUNNEL_HELD, 1);
    changeRegister(TUNNEL_NO_RESET, 1, 0);
    writeDevice(POWER_OF(TUNNEL_POWER), readDevice(POWER_OF(TUNNEL_POWER)) & POWER_KEPT);
}

// MARK: - Bluetooth: the second function of the Wi-Fi's chip

#define BLUETOOTH_HEAD          (CONFIGURATION(LINK_BUS(&radioLink), 0) + 0x1000)
#define BLUETOOTH_CHIP          0x5F6914E4u
#define EXPRESS_CONTROL         0x08u
#define EXPRESS_BEGIN_ANEW      (1u << 15)
#define HEAD_SUBSYSTEM          0x88u
#define SUBSYSTEM_IS_HELD       (1u << 11)      // what is behind the chip's half is in reset, and to read from it is an error that stops X51

uint32_t readBluetoothHead(uint32_t offset) { return readDevice(BLUETOOTH_HEAD + offset); }
void writeBluetoothHead(uint32_t offset, uint32_t value) { writeDevice(BLUETOOTH_HEAD + offset, value); }

int reachBluetooth(PhysicalAddress memory, uint32_t byteCount) {
    if (!openRadioLink(0) || !openMemoryForChip(&radioLink, memory, byteCount, BLUETOOTH_SEES_MEMORY_AT)) return 0;
    writeDevice(LINK_STREAMS(&radioLink) + 4, 1u << 31 | STREAM << 16 | LINK_BUS(&radioLink) << 8 | 1);
    uint32_t identifier = askWho(BLUETOOTH_HEAD, 1000);
    kernelPrint("Bluetooth: chip %x\n", identifier);
    if (identifier != BLUETOOTH_CHIP) return 0;
    uint32_t express = findExpressPart(BLUETOOTH_HEAD), age = radioLinkAge();
    writeBluetoothHead(HEAD_COMMAND, 0);
    uint32_t control = express ? readBluetoothHead(express + EXPRESS_CONTROL) & 0xFFFF & ~EXPRESS_BEGIN_ANEW : 0;
    if (express) writeBluetoothHead(express + EXPRESS_CONTROL, control | EXPRESS_BEGIN_ANEW);
    sleepMilliseconds(100);             // touched earlier it stops for good
    if (!age || radioLinkAge() != age || askWho(BLUETOOTH_HEAD, 1000) != BLUETOOTH_CHIP || radioLinkAge() != age) return 0;
    if (express) writeBluetoothHead(express + EXPRESS_CONTROL, control);      // the bit reads as 0 by now, but only this lets go of the chip's half
    sleepMilliseconds(100);
    if (radioLinkAge() != age || !waitForRegister(BLUETOOTH_HEAD + HEAD_SUBSYSTEM, SUBSYSTEM_IS_HELD, 0, "Bluetooth stays in reset")) return 0;
    static const struct { uint32_t place, address; } parts[] = { { HEAD_ADDRESSES, SEEN_BEHIND(BLUETOOTH_REGISTERS) }, { HEAD_ADDRESSES + 8, SEEN_BEHIND(BLUETOOTH_MEMORY) } };
    for (uint32_t index = 0; index < 2; index++) {
        writeBluetoothHead(parts[index].place, ~0u);
        uint32_t size = ~(readBluetoothHead(parts[index].place) & ~15u) + 1;
        writeBluetoothHead(parts[index].place, parts[index].address);
        if (readBluetoothHead(parts[index].place) & ADDRESS_IS_WIDE) writeBluetoothHead(parts[index].place + 4, 0);
        if (!size || size > 0x1000000) { kernelPrint("Bluetooth: the chip wants %x bytes\n", size); return 0; }
    }
    writeBluetoothHead(HEAD_COMMAND, MAY_ANSWER | MAY_ASK | NO_LINE_INTERRUPTS);
    return 1;
}
