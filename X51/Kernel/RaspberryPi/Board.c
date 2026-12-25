// The Raspberry Pi as the kernel's board: the serial console, the volume on the card, time, and
// the power switch. There is no sound yet.
#include "Radio.h"
#include "Translation.h"

const char boardName[] = BOARD_NAME, boardHostName[] = "raspberry";

// The first gigabyte belongs to the processors on every model; the kernel uses what its mapping covers.
uint32_t mainMemorySize(void) { return SHARED_MEMORY_ADDRESS; }     // what is behind belongs to the devices too

// MARK: - How much memory there is: the firmware's device tree says it, a list of words with the highest byte first

#define TREE_MARK           0xD00DFEEDu
#define TREE_NODE           1u
#define TREE_NODE_END       2u
#define TREE_PROPERTY       3u
#define TREE_NOTHING        4u
#define GIGABYTE            0x40000000u
#define LAST_GIGABYTE       (RASPBERRY_PI == 5 ? 4u : 3u)       // from there on there are devices, or it is too far
extern uint64_t kernelLevel1[512], kernelLevel2Memory[512], deviceTreeAddress;     // Start.S

static uint32_t treeWord(const uint32_t *word) { return __builtin_bswap32(*word); }

// A bit for each gigabyte but the first that is all memory.
static uint32_t readGigabytes(PhysicalAddress address) {
    const uint32_t *tree = kernelAddress(address);
    uint32_t bytes = treeWord(tree + 1);
    if (treeWord(tree) != TREE_MARK || bytes > 0x200000u) return 0;
    const uint32_t *word = tree + treeWord(tree + 2) / 4, *end = tree + bytes / 4;
    const char *names = (const char *)tree + treeWord(tree + 3);
    uint32_t depth = 0, addressWords = 2, sizeWords = 1, isMemory = 0, gigabytes = 0;      // a bit for each that is all memory
    while (word < end) {
        uint32_t kind = treeWord(word++);
        if (kind == TREE_NODE) {
            const char *name = (const char *)word;
            depth++;
            if (depth == 2) isMemory = memcmp(name, "memory", 6) == 0 && (name[6] == 0 || name[6] == '@');
            word += strlen(name) / 4 + 1;
        } else if (kind == TREE_NODE_END) { if (depth-- == 2) isMemory = 0; }
        else if (kind == TREE_PROPERTY) {
            uint32_t length = treeWord(word), count = length / 4;
            const char *name = names + treeWord(word + 1);
            const uint32_t *value = word + 2;
            word = value + (length + 3) / 4;
            if (depth == 1 && strcmp(name, "#address-cells") == 0) addressWords = treeWord(value);
            if (depth == 1 && strcmp(name, "#size-cells") == 0) sizeWords = treeWord(value);
            if (depth != 2 || !isMemory || strcmp(name, "reg") != 0 || addressWords < 1 || addressWords > 2 || sizeWords < 1 || sizeWords > 2) continue;
            for (; count >= addressWords + sizeWords; count -= addressWords + sizeWords) {
                uint64_t from = 0, size = 0;
                for (uint32_t index = 0; index < addressWords; index++) from = from << 32 | treeWord(value++);
                for (uint32_t index = 0; index < sizeWords; index++) size = size << 32 | treeWord(value++);
                for (uint64_t one = 1; one < LAST_GIGABYTE; one++) if (from <= one * GIGABYTE && from + size >= (one + 1) * GIGABYTE) gigabytes |= 1u << one;
            }
        } else if (kind != TREE_NOTHING) break;
    }
    return gigabytes;
}

#define LARGE_PAGE 0x200000u
uint32_t moreMemorySize(PhysicalAddress *start) {
    PhysicalAddress address = deviceTreeAddress, first = address & ~(PhysicalAddress)(LARGE_PAGE - 1);
    *start = 0;
    if (!address || address & 7 || address >= GIGABYTE - 2 * LARGE_PAGE) return 0;
    // It may be where the kernel sees nothing: before itself, or where the display's memory will be.
    int isAdded[2];
    for (uint32_t part = 0; part < 2; part++) {
        uint64_t *entry = &kernelLevel2Memory[first / LARGE_PAGE + part];
        isAdded[part] = !*entry;
        if (isAdded[part]) *entry = (first + part * LARGE_PAGE) | BLOCK_MEMORY;
    }
    __asm__ volatile("dsb ishst; isb" ::: "memory");
    uint32_t gigabytes = readGigabytes(address), count = 0;
    for (uint32_t part = 0; part < 2; part++) if (isAdded[part]) kernelLevel2Memory[first / LARGE_PAGE + part] = 0;
    while (gigabytes >> (count + 1) & 1) { count++; kernelLevel1[count] = (uint64_t)count * GIGABYTE | BLOCK_MEMORY; }
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
    *start = count ? GIGABYTE : 0;
    return count * GIGABYTE - (count == 3 ? LARGE_PAGE : 0);     // all of it is counted in 32 bits
}
// As the firmware set it; X51 never changes it, so it is asked for once. 0 if the firmware does not say.
uint32_t processorMegahertz(void) {
    enum { GetClockRate = 0x00030002, ProcessorClock = 3 };
    static uint32_t megahertz;
    static int isAsked;
    if (!isAsked) {
        isAsked = 1;
        uint32_t values[2] = { ProcessorClock, 0 };     // which clock; its hertz
        if (askBoardFirmware(GetClockRate, values, 2) == 0) megahertz = values[1] / 1000000;
    }
    return megahertz;
}
#if RASPBERRY_PI == 5 || (RASPBERRY_PI == 4 && defined HAS_RADIO)     // the second for trying it on the Mac
uint32_t startHoldMilliseconds(void) { return 10000; }
#else
uint32_t startHoldMilliseconds(void) { return 0; }
#endif
int holdEndsInConsole(void) { return 1; }
void timerWasSet(void) {}           // its line falls by itself

// MARK: - The serial console: a PL011 UART, 115200 bits a second

#ifndef CONSOLE_IS_CADENCE
#define CONSOLE_DATA            (CONSOLE_ADDRESS + 0x00)
#define CONSOLE_FLAGS           (CONSOLE_ADDRESS + 0x18)
#define CONSOLE_RATE            (CONSOLE_ADDRESS + 0x24)
#define CONSOLE_RATE_FRACTION   (CONSOLE_ADDRESS + 0x28)
#define CONSOLE_LINE            (CONSOLE_ADDRESS + 0x2C)
#define CONSOLE_CONTROL         (CONSOLE_ADDRESS + 0x30)
#define CONSOLE_INTERRUPTS      (CONSOLE_ADDRESS + 0x38)
#define CONSOLE_CLEAR           (CONSOLE_ADDRESS + 0x44)
#define FLAG_NOTHING_RECEIVED   0x10u
#define FLAG_SENDING_IS_FULL    0x20u
#define CONTROL_ON              0x301u      // the UART, sending and receiving
#define LINE_EIGHT_BITS_QUEUED  0x70u
#define INTERRUPTS_RECEIVED     0x50u       // half full, or something has been waiting for a while

#define CONSOLE_BITS_PER_SECOND 115200u

static void startConsole(void) {
    static int isStarted;
    if (isStarted) return;
    isStarted = 1;
    if ((readDevice(CONSOLE_CONTROL) & CONTROL_ON) == CONTROL_ON) return;   // the firmware's setting is right for its clock
    uint32_t divisor = (CONSOLE_CLOCK * 4u + CONSOLE_BITS_PER_SECOND / 2) / CONSOLE_BITS_PER_SECOND;   // in 64ths
    writeDevice(CONSOLE_CONTROL, 0);
    writeDevice(CONSOLE_RATE, divisor >> 6);
    writeDevice(CONSOLE_RATE_FRACTION, divisor & 63);
    writeDevice(CONSOLE_LINE, LINE_EIGHT_BITS_QUEUED);
    writeDevice(CONSOLE_CONTROL, CONTROL_ON);
}

static void sendByte(uint8_t byte) {
    // A letter takes a tenth of a millisecond. If nothing moves, X51 starts without the console.
    uint64_t limit = readTimeBase() + timeBaseFrequency() / 100;
    while (readDevice(CONSOLE_FLAGS) & FLAG_SENDING_IS_FULL) if (readTimeBase() > limit) return;
    writeDevice(CONSOLE_DATA, byte);
}

void printByte(uint8_t byte) {
    showMessage(byte);
    startConsole();
    if (byte == '\n') sendByte('\r');       // whoever is at the other end is a terminal
    sendByte(byte);
}

static void handleConsoleInterrupt(void) {
    writeDevice(CONSOLE_CLEAR, INTERRUPTS_RECEIVED);
    while (!(readDevice(CONSOLE_FLAGS) & FLAG_NOTHING_RECEIVED)) {
        uint8_t byte = (uint8_t)readDevice(CONSOLE_DATA);
        typeAtTerminal(&consoleTerminal, &byte, 1);
    }
}
static void listenToConsole(void) { writeDevice(CONSOLE_INTERRUPTS, INTERRUPTS_RECEIVED); }

#else   // the test bench's UART

#define CONSOLE_CONTROL         (CONSOLE_ADDRESS + 0x00)
#define CONSOLE_INTERRUPTS_ON   (CONSOLE_ADDRESS + 0x08)
#define CONSOLE_INTERRUPTS      (CONSOLE_ADDRESS + 0x14)
#define CONSOLE_TRIGGER         (CONSOLE_ADDRESS + 0x20)
#define CONSOLE_FLAGS           (CONSOLE_ADDRESS + 0x2C)
#define CONSOLE_DATA            (CONSOLE_ADDRESS + 0x30)

void printByte(uint8_t byte) {
    showMessage(byte);
    writeDevice(CONSOLE_CONTROL, 0x14);     // sending and receiving
    while (readDevice(CONSOLE_FLAGS) & 0x10) {}
    writeDevice(CONSOLE_DATA, byte);
}
static void handleConsoleInterrupt(void) {
    while (!(readDevice(CONSOLE_FLAGS) & 2)) {
        uint8_t byte = (uint8_t)readDevice(CONSOLE_DATA);
        typeAtTerminal(&consoleTerminal, &byte, 1);
    }
    writeDevice(CONSOLE_INTERRUPTS, 1);
}
static void listenToConsole(void) {
    writeDevice(CONSOLE_TRIGGER, 1);
    writeDevice(CONSOLE_INTERRUPTS_ON, 1);
}
#endif

// MARK: - The volume: a partition of the card

#define SECTORS_PER_BLOCK (STRATA_BLOCK_SIZE / 512)
#define PARTITION_KIND 0x51         // X51's (CardImage.swift)

static uint32_t volumeStart;        // in sectors
static int cardIsBusy;

static uint32_t littleEndianAt(const uint8_t *bytes) { return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }

int prepareStorage(void) {
    int status = startCard();
    if (status < 0) { kernelPrint("The card does not answer.\n"); return status; }
    uint8_t *sector = kernelAllocate(512);
    if (!sector) return -X51ErrorOutOfMemory;
    status = transferSectors(0, 1, sector, 0);
    if (status == 0) {
        status = -X51ErrorNotFound;
        for (const uint8_t *entry = sector + 446; sector[510] == 0x55 && sector[511] == 0xAA && entry < sector + 510; entry += 16) {
            if (entry[4] != PARTITION_KIND) continue;
            volumeStart = littleEndianAt(entry + 8);
            storageDevice.blockCount = littleEndianAt(entry + 12) / SECTORS_PER_BLOCK;
            status = 0;
            break;
        }
        if (status < 0) kernelPrint("The card has no X51 partition.\n");
    }
    kernelRelease(sector, 512);
    if (status == 0) startUsb();
#ifdef PCI_EXPRESS_ADDRESS
    if (status == 0 && rp1Answers) startEthernet();
#elif defined ETHERNET_ADDRESS
    if (status == 0) startEthernet();
#elif defined HAS_RADIO
    if (status == 0) linkHasChanged(LinkCable, 0);
#endif
    return status;
}

static int transferBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory, int isWrite) {
    if (firstBlock > storageDevice.blockCount || blockCount > storageDevice.blockCount - firstBlock) return -X51ErrorInvalid;
    while (cardIsBusy) sleepOn(&cardIsBusy, 0, 0);
    cardIsBusy = 1;
    int status = transferSectors(volumeStart + firstBlock * SECTORS_PER_BLOCK, blockCount * SECTORS_PER_BLOCK, memory, isWrite);
    cardIsBusy = 0;
    wakeSleepers(&cardIsBusy);
    return status;
}

int readBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory) { return transferBlocks(firstBlock, blockCount, memory, 0); }
int writeBlocks(uint32_t firstBlock, uint32_t blockCount, const void *memory) { return transferBlocks(firstBlock, blockCount, (void *)memory, 1); }
int flushBlocks(void) { return 0; }     // a write is over when the card has it

// MARK: - Time. Nothing here goes on without power: it is as late as the volume's last change.

static uint32_t secondsAtStart;

uint32_t wallClockSeconds(void) { return secondsAtStart + uptimeMilliseconds() / 1000; }
int32_t clockOffset(void) { return 0; }
void noteTime(uint32_t seconds) { if (seconds > wallClockSeconds()) secondsAtStart = seconds - uptimeMilliseconds() / 1000; }

void setWallClock(uint32_t seconds) { secondsAtStart = seconds - uptimeMilliseconds() / 1000; }

void readSerialNumber(uint32_t serial[2]) {
    static uint32_t known[2];
    static int isAsked;
    if (!isAsked) {
        isAsked = 1;
        if (askBoardFirmware(0x00010004, known, 2) < 0) known[0] = known[1] = 0;
    }
    memcpy(serial, known, sizeof known);
}

// MARK: - Random numbers

#ifdef RANDOM_ADDRESS
#define RANDOM_CONTROL          (RANDOM_ADDRESS + 0x00)
#define RANDOM_BITS_TO_DROP     (RANDOM_ADDRESS + 0x10)
#define RANDOM_NUMBER           (RANDOM_ADDRESS + 0x20)
#define RANDOM_COUNT            (RANDOM_ADDRESS + 0x24)
#define RANDOM_ON               0x1FFFu
#define RANDOM_SLOWLY           (3u << 13)
#define FIRST_BITS              0x40000u    // the first that are made are not good yet

static void startRandomNumbers(void) {
    uint32_t control;
    if (!readDeviceSafely(RANDOM_CONTROL, &control) || control & RANDOM_ON) return;
    writeDevice(RANDOM_BITS_TO_DROP, FIRST_BITS);
    writeDevice(RANDOM_COUNT, 2u << 8);
    writeDevice(RANDOM_CONTROL, RANDOM_SLOWLY | RANDOM_ON);
}

int readRandomWord(uint32_t *word) {
    uint32_t count;
    if (!readDeviceSafely(RANDOM_COUNT, &count) || !(count & 0xFF)) return 0;
    *word = readDevice(RANDOM_NUMBER);
    return 1;
}
#else
static void startRandomNumbers(void) {}
int readRandomWord(uint32_t *word) { (void)word; return 0; }
#endif

// MARK: - Power: the watchdog, which is left to bark

#ifdef POWER_ADDRESS
#define POWER_RESTART           (POWER_ADDRESS + 0x1C)
#define POWER_RESTART_KIND      (POWER_ADDRESS + 0x20)
#define POWER_WATCHDOG          (POWER_ADDRESS + 0x24)
#define POWER_PASSWORD          0x5A000000u
#define KIND_STAY_OFF           0x555u      // the firmware sees this and does not start again

void switchPower(uint32_t action) {
    if (action != X51PowerRestart) writeDevice(POWER_RESTART_KIND, POWER_PASSWORD | readDevice(POWER_RESTART_KIND) | KIND_STAY_OFF);
    writeDevice(POWER_WATCHDOG, POWER_PASSWORD | 10);
    writeDevice(POWER_RESTART, POWER_PASSWORD | (readDevice(POWER_RESTART) & ~0x30u) | 0x20);
    for (;;) {}
}
#else   // the test bench asks QEMU
void switchPower(uint32_t action) {
    register uint64_t request __asm__("x0") = action == X51PowerRestart ? 0x84000009 : 0x84000008;
    __asm__ volatile("smc #0" : "+r"(request) :: "x1", "x2", "x3", "memory");
    for (;;) {}
}
#endif

// Whoever is far away cannot press a button: X51 starts again by itself, when there was time to read why it stopped.
#define PANIC_SECONDS 60u

void endPanic(void) {
    kernelPrint("X51 starts again in a minute.\n");
    uint64_t limit = readTimeBase() + (uint64_t)PANIC_SECONDS * timeBaseFrequency();
    while (readTimeBase() < limit) {}
    switchPower(X51PowerRestart);
}

// MARK: - What is not there yet

int openFacet(void) { return -X51ErrorDevice; }
void closeFacet(uint32_t number) { (void)number; }
int writeFacet(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int openWebView(void) { return -X51ErrorDevice; }
void closeWebView(uint32_t number) { (void)number; }
int webViewIsWaiting(uint32_t number) { (void)number; return 0; }
int readWebView(uint32_t number, UserAddress address, uint32_t byteCount, int isNonblocking) { (void)number; (void)address; (void)byteCount; (void)isNonblocking; return -X51ErrorDevice; }
int writeWebView(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int playSound(UserAddress address, uint32_t byteCount) { (void)address; (void)byteCount; return -X51ErrorDevice; }
int readClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
int writeClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
void finishClipboard(void) {}

// MARK: - The network

#if defined ETHERNET_ADDRESS || defined HAS_RADIO
static int cableIsUp, radioIsUp;
static uint32_t link;               // the one in use
static int isLinkTold;

void readCableAddress(uint8_t address[6]) {
    static const uint8_t ofNobody[6] = { 0x02, 'X', '5', '1', 0, 1 };   // where there is no firmware to know one
    static uint8_t own[8];
    if (!own[0] && !own[5]) {
        uint32_t values[2] = { 0, 0 };
        if (askBoardFirmware(0x00010003, values, 2) == 0) memcpy(own, values, 6);
        // The Pi 5's firmware does not tell. Then it is one that is given out locally (02), made of the serial number;
        // the last is even, since the Wi-Fi's is the next.
        if (!own[0] && !own[5]) {
            readSerialNumber(values);
            uint64_t mixed = ((uint64_t)values[1] << 32 | values[0]) * 0x9E3779B97F4A7C15u;
            if (values[0] | values[1]) { own[0] = 2; for (int index = 1; index < 6; index++) own[index] = (uint8_t)(mixed >> (64 - 8 * index)); own[5] &= 0xFE; }
            else memcpy(own, ofNobody, 6);
        }
    }
    memcpy(address, own, 6);
}

void linkHasChanged(uint32_t changed, int isUp) {
    if (changed == LinkCable) cableIsUp = isUp; else radioIsUp = isUp;
#ifdef RADIO_ADDRESS
    uint32_t best = cableIsUp ? LinkCable : radioIsUp ? LinkRadio : LinkNone;
#else   // what the bench's radio sends goes over its cable
    uint32_t best = radioIsUp ? LinkRadio : cableIsUp ? LinkCable : LinkNone;
#endif
    if (isLinkTold && best == link) return;
    isLinkTold = 1;
    link = best;
    cableHasChanged(link != LinkNone, link == LinkRadio);
}

int readEthernetAddress(uint8_t address[6]) {
    if (link == LinkRadio) readRadioAddress(address); else readCableAddress(address);
    return 1;
}
void sendFrame(const uint8_t *frame, uint32_t length) { if (link == LinkRadio) sendRadioFrame(frame, length); else sendEthernetFrame(frame, length); }
uint32_t receiveFrame(uint8_t *frame) { return link == LinkRadio ? receiveRadioFrame(frame) : receiveEthernetFrame(frame); }
void listenForFrames(void) { if (link == LinkRadio) listenForRadioFrames(); else listenForEthernetFrames(); }
#else
int readEthernetAddress(uint8_t address[6]) { (void)address; return 0; }
void sendFrame(const uint8_t *frame, uint32_t length) { (void)frame; (void)length; }
uint32_t receiveFrame(uint8_t *frame) { (void)frame; return 0; }
void listenForFrames(void) {}
int controlRadio(uint32_t operation, uintptr_t address) { (void)operation; (void)address; return -X51ErrorNotSupported; }
#endif

// MARK: - Start

void initializeBoard(void) {
    initializeInterrupts();
    handleInterrupt(CONSOLE_INTERRUPT, handleConsoleInterrupt);
    listenToConsole();
    startRandomNumbers();
    startDisplay();
}
