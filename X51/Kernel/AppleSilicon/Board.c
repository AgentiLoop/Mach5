// An M1 Mac as the kernel's board: the serial console, time, and a restart. The volume is in Volume.c.
// There are no drivers yet for the Mac's own keyboard. Of USB
// there are a Mac mini's USB-A sockets (PciExpress.c).
#include "Radio.h"

const char boardName[] = BOARD_NAME, boardHostName[] = "mac";


// MARK: - The clock: a fast processor begins at its slowest step

#define CLOCK_CHANGES           (1ull << 31)
#define CLOCK_SET               (1ull << 25)
#define CLOCK_STEP              0x1Full
#define CLOCK_STEP_AGAIN        (15ull << 12)
#define STEP_FAST               12u             // those above it are for one processor alone, and not for long
#define STEP_SLOW               5u              // their fastest
static const uint16_t slowSteps[] = { 0, 600, 972, 1332, 1704, 2064, 0, 0 };
static const uint16_t fastSteps[] = { 0, 600, 828, 1056, 1284, 1500, 1728, 1956, 2184, 2388, 2592, 2772, 2988, 3096, 3144, 3204 };

static int isFastProcessor(void) {
    uint64_t place;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(place));
    return (place >> 8 & 0xFF) == 1;
}
uint32_t processorMegahertz(void) {
    return isFastProcessor() ? fastSteps[*(volatile uint64_t *)kernelAddress(FAST_CLOCK_ADDRESS) & 15] : slowSteps[*(volatile uint64_t *)kernelAddress(SLOW_CLOCK_ADDRESS) & 7];
}
static void setClock(PhysicalAddress address, uint32_t step) {
    volatile uint64_t *clock = kernelAddress(address);
    *clock = (*clock & ~(CLOCK_STEP | CLOCK_STEP_AGAIN)) | CLOCK_SET | step << 12 | step;
    uint64_t limit = readTimeBase() + timeBaseFrequency() / 1000;
    while (*clock & CLOCK_CHANGES && readTimeBase() < limit) {}
}
void startOtherProcessors(int isAsked) {
    extern uint8_t otherStart[];                // Start.S
    static int areStarted;
    if (areStarted || !isFastProcessor()) return;
    if (!isAsked && startFlags & START_IS_STARTER) return;      // another kernel may come, and can only start those that sleep
    areStarted = 1;
    PhysicalAddress start = physicalAddress(otherStart);
    setClock(SLOW_CLOCK_ADDRESS, STEP_SLOW);
    for (uint32_t number = 1; number < PROCESSOR_LIMIT; number++) {
        int isSlow = processorIsSlow(number);
        uint32_t nth = isSlow ? number - FAST_PROCESSORS : number;       // among its like
        if (isSlow && nth == 0) { // the Mac began on it, and it sleeps in Start.S, without a cache
            writeDevice(PROCESSORS_ADDRESS + 4, 1);
            volatile uint64_t *mailbox = kernelAddress(slowPlace);
            *mailbox = start;
            __asm__ volatile("dc civac, %0; dsb sy; sev" :: "r"(mailbox) : "memory");
            continue;
        }
        volatile uint64_t *place = kernelAddress((isSlow ? SLOW_START_ADDRESS : FAST_START_ADDRESS) + nth * FAST_START_STEP);
        *place = start;
        __asm__ volatile("dsb sy" ::: "memory");
        if ((*place & START_BITS) != start) { kernelPrint("Processor %u is kept by somebody else\n", (unsigned)number); continue; }
        writeDevice(PROCESSORS_ADDRESS + 4, 1u << (isSlow ? nth : FIRST_FAST + nth));
        writeDevice(PROCESSORS_ADDRESS + (isSlow ? 8 : 12), 1u << nth);
    }
}

uint32_t startHoldMilliseconds(void) { return 3000; }
void timerWasSet(void) {}           // its line falls by itself
void readSerialNumber(uint32_t serial[2]) {     // the chip's
    uint32_t length = 0;
    const void *own = readDeviceTree("chosen", "unique-chip-id", &length);
    serial[0] = serial[1] = 0;
    if (own && length == 8) memcpy(serial, own, 8);
}

// MARK: - Numbers nobody can guess. iBoot gives 64 bytes of them with each start; ChaCha20 (RFC 8439) makes more. The first half
// of each block is the key of the next, so that what was given out cannot be found again from what is here

static uint32_t turnLeft(uint32_t value, uint32_t bits) { return value << bits | value >> (32 - bits); }
static void mixQuarter(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    *a += *b; *d = turnLeft(*d ^ *a, 16); *c += *d; *b = turnLeft(*b ^ *c, 12);
    *a += *b; *d = turnLeft(*d ^ *a, 8); *c += *d; *b = turnLeft(*b ^ *c, 7);
}
static void makeRandomBlock(uint32_t key[8], const uint32_t extra[4], uint32_t block[16]) {
    static const uint32_t words[4] = { 0x61707865, 0x3320646E, 0x79622D32, 0x6B206574 };
    uint32_t start[16];
    memcpy(start, words, 16);
    memcpy(start + 4, key, 32);
    memcpy(start + 12, extra, 16);
    memcpy(block, start, 64);
    for (int round = 0; round < 10; round++) {
        for (int column = 0; column < 4; column++) mixQuarter(&block[column], &block[4 + column], &block[8 + column], &block[12 + column]);
        for (int column = 0; column < 4; column++) mixQuarter(&block[column], &block[4 + (column + 1) % 4], &block[8 + (column + 2) % 4], &block[12 + (column + 3) % 4]);
    }
    for (int index = 0; index < 16; index++) block[index] += start[index];
    memcpy(key, block, 32);
    memset(block, 0, 32);
    memset(start, 0, sizeof start);
}
int readRandomWord(uint32_t *word) {
    static uint32_t key[8], block[16], left;
    static int isReady;
    if (!isReady) {
        uint32_t length = 0, seed[16];
        const void *given = readDeviceTree("chosen", "random-seed", &length);
        if (!given || length < sizeof seed) return 0;
        memcpy(seed, given, sizeof seed);
        memcpy(key, seed, 32);
        makeRandomBlock(key, seed + 8, block);
        makeRandomBlock(key, seed + 12, block);
        memset(seed, 0, sizeof seed);
        isReady = 1;
    }
    if (!left) {
        uint64_t now = readTimeBase();
        const uint32_t extra[4] = { 0, 0, (uint32_t)now, (uint32_t)(now >> 32) };
        makeRandomBlock(key, extra, block);
        left = 8;
    }
    *word = block[16 - left];
    block[16 - left--] = 0;
    return 1;
}

// MARK: - The serial console: a UART as in Samsung's chips. iBoot has set its speed

#define UART_CONTROL            (CONSOLE_ADDRESS + 0x04)
#define UART_STATUS             (CONSOLE_ADDRESS + 0x10)
#define UART_SEND               (CONSOLE_ADDRESS + 0x20)
#define UART_RECEIVED           (CONSOLE_ADDRESS + 0x24)
#define CONTROL_LISTEN          0x1205u     // sends when it is told to, and interrupts for what comes, also for a single letter
#define STATUS_RECEIVED         0x001u
#define STATUS_CAN_SEND         0x002u
#define STATUS_INTERRUPTS       0x210u      // its causes, taken away by writing them

static void sendByte(uint8_t byte) {
    static int isSilent;
    // If nothing moves, X51 goes on without the console. Few Macs have a cable there.
    uint64_t limit = readTimeBase() + timeBaseFrequency() / 100;
    while (!isSilent && !(readDevice(UART_STATUS) & STATUS_CAN_SEND)) if (readTimeBase() > limit) isSilent = 1;
    if (!isSilent) writeDevice(UART_SEND, byte);
}

void printByte(uint8_t byte) {
    showMessage(byte);
    if (byte == '\n') sendByte('\r');
    sendByte(byte);
}

static void handleConsoleInterrupt(void) {
    writeDevice(UART_STATUS, STATUS_INTERRUPTS);
    while (readDevice(UART_STATUS) & STATUS_RECEIVED) {
        uint8_t byte = (uint8_t)readDevice(UART_RECEIVED);
        typeAtTerminal(&consoleTerminal, &byte, 1);
    }
}

// MARK: - Time: it is as late as the volume's last change, until somebody says more

static int64_t millisecondsAtStart;     // of universal time
static int32_t secondsAhead;

static int64_t millisecondsSinceStart(void) { return (int64_t)(readTimeBase() / (timeBaseFrequency() / 1000)); }
uint32_t wallClockSeconds(void) { return (uint32_t)((millisecondsAtStart + millisecondsSinceStart()) / 1000 + secondsAhead); }
int32_t clockOffset(void) { return secondsAhead; }
int setUniversalClock(uint32_t seconds, uint32_t milliseconds, int32_t offset) {
    if (seconds) millisecondsAtStart = (int64_t)seconds * 1000 + milliseconds - millisecondsSinceStart();
    secondsAhead = offset;
    return 0;
}
void setWallClock(uint32_t seconds) { millisecondsAtStart = ((int64_t)seconds - secondsAhead) * 1000 - millisecondsSinceStart(); }
void noteTime(uint32_t seconds) { if (seconds > wallClockSeconds()) setWallClock(seconds); }

// MARK: - Power: the watchdog, which is left to bark. Turning the Mac off is another chip's, for which there is no driver

#define WATCHDOG_COUNT          (WATCHDOG_ADDRESS + 0x10)
#define WATCHDOG_LIMIT          (WATCHDOG_ADDRESS + 0x14)
#define WATCHDOG_CONTROL        (WATCHDOG_ADDRESS + 0x1C)
#define CONTROL_RESTARTS        4u

static void __attribute__((noreturn)) stayStopped(void) { for (;;) __asm__ volatile("msr daifset, #15; wfi"); }

void switchPower(uint32_t action) {
    brightenForStart();
    stopDrive();
    if (action != X51PowerRestart) {
        prepareToPanic();       // so that this can be read
        kernelPrint("X51 has ended. Hold the power button to turn the Mac off.\n");
        stayStopped();
    }
    writeDevice(WATCHDOG_LIMIT, 0x100000);
    writeDevice(WATCHDOG_COUNT, 0);
    writeDevice(WATCHDOG_CONTROL, CONTROL_RESTARTS);
    for (;;) {}
}
void endPanic(void) { stayStopped(); }      // the display is all there is to read it from
void *memoryOverRestart(uint32_t byteCount) { (void)byteCount; return NULL; }
void settleMemoryOverRestart(uint32_t byteCount) { (void)byteCount; }

// MARK: - Another kernel, and a start on trial: the watchdog and the time end one that nobody keeps, and the next start is a usual one

#define TRIAL_SECONDS           180u
#define WATCHDOG_SECONDS        16u
static int isTrial;
static uint64_t trialEnd;

static void feedWatchdog(void) {
    writeDevice(WATCHDOG_LIMIT, WATCHDOG_SECONDS * (uint32_t)timeBaseFrequency());
    writeDevice(WATCHDOG_COUNT, 0);
    writeDevice(WATCHDOG_CONTROL, CONTROL_RESTARTS);
}
void tendTrial(void) {
    static uint64_t fedAt;
    if (!isTrial) return;
    uint64_t now = readTimeBase();
    if (now >= trialEnd || now - fedAt < timeBaseFrequency()) return;       // from its end on nobody feeds it
    fedAt = now;
    feedWatchdog();
}
int isTrialStart(uint32_t *secondsLeft) {
    uint64_t now = readTimeBase();
    *secondsLeft = isTrial && now < trialEnd ? (uint32_t)((trialEnd - now) / timeBaseFrequency()) : 0;
    return isTrial;
}
void keepTrial(void) {
    isTrial = 0;
    writeDevice(WATCHDOG_CONTROL, 0);
}
void beginTrial(void) {
    trialEnd = readTimeBase() + (uint64_t)TRIAL_SECONDS * timeBaseFrequency();
    isTrial = 1;
    feedWatchdog();
}

void startOtherKernel(uint8_t *image, uint32_t byteCount, int isOnTrial) {
    uint8_t *arguments = image - PAGE_SIZE;
    uint64_t flags = isOnTrial ? START_IS_TRIAL : 0;
    memcpy(image + START_FLAGS, &flags, sizeof flags);
    memcpy(image + START_SLOW_PLACE, &slowPlace, sizeof slowPlace);
    memcpy(arguments, &bootArguments, sizeof bootArguments);        // with what the display shows by now
    stopDrive();
    if (isOnTrial) feedWatchdog();
    for (uint8_t *line = arguments; line < image + byteCount; line += 64) __asm__ volatile("dc civac, %0" :: "r"(line) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    handOver(physicalAddress(image), physicalAddress(arguments));
}

// MARK: - The network: over the cable, or over the Wi-Fi if there is no cable

static int cableIsUp, radioIsUp;
static uint32_t link;               // the one in use

int readRadioOwnAddress(uint8_t address[6]) {
    uint32_t length = 0;
    const void *own = readDeviceTree("arm-io/wlan", "local-mac-address", &length);
    if (!own || length != 6) return 0;
    memcpy(address, own, 6);
    return 1;
}
int readEthernetAddress(uint8_t address[6]) {
    if (link == LinkRadio || !hasEthernet()) return readRadioOwnAddress(address);
    readCableAddress(address);
    return 1;
}
void sendFrame(const uint8_t *frame, uint32_t length) { if (link == LinkRadio) sendRadioFrame(frame, length); else sendEthernetFrame(frame, length); }
uint32_t receiveFrame(uint8_t *frame) { return link == LinkRadio ? receiveRadioFrame(frame) : receiveEthernetFrame(frame); }
void listenForFrames(void) { if (link == LinkRadio) listenForRadioFrames(); else listenForEthernetFrames(); }
void linkHasChanged(uint32_t changed, int isUp) {
    if (changed == LinkCable) cableIsUp = isUp; else radioIsUp = isUp;
    uint32_t best = cableIsUp ? LinkCable : radioIsUp ? LinkRadio : LinkNone;
    if (best == link) return;
    link = best;
    cableHasChanged(link != LinkNone, link == LinkRadio);
}
void prepareNetwork(void) { cableHasChanged(0, 0); }    // until a network is joined

// MARK: - What is not there yet

uint32_t startSectorCount(void) { return 0; }
int transferStartSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite) { (void)firstSector; (void)sectorCount; (void)memory; (void)isWrite; return -X51ErrorNotSupported; }
int askBoardFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount) { (void)tag; (void)values; (void)valueCount; return -X51ErrorNotSupported; }

int openFacet(void) { return -X51ErrorDevice; }
void closeFacet(uint32_t number) { (void)number; }
int writeFacet(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int openWebView(void) { return -X51ErrorDevice; }
void closeWebView(uint32_t number) { (void)number; }
int webViewIsWaiting(uint32_t number) { (void)number; return 0; }
int readWebView(uint32_t number, UserAddress address, uint32_t byteCount, int isNonblocking) { (void)number; (void)address; (void)byteCount; (void)isNonblocking; return -X51ErrorDevice; }
int writeWebView(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int readClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
int writeClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
void finishClipboard(void) {}

// MARK: - Start

void initializeBoard(void) {
    if (isFastProcessor()) setClock(FAST_CLOCK_ADDRESS, STEP_FAST);
    startDisplay();
    tellMemorySize();
    if (isFastProcessor()) kernelPrint("Processor: a fast one, at %u MHz\n", (unsigned)processorMegahertz());
    initializeInterrupts();
    if (startFlags & START_IS_TRIAL) beginTrial();
    handleInterrupt(CONSOLE_INTERRUPT, handleConsoleInterrupt);
    writeDevice(UART_CONTROL, CONTROL_LISTEN);
}

void sleepMilliseconds(uint32_t milliseconds) {
    static const char sleepers;
    sleepOn(&sleepers, 0, readTimeBase() + ticksFromMilliseconds(milliseconds));
}
