// An M1 Mac as the kernel's board: the serial console, the volume that came with the kernel, time, and a restart.
// There are no drivers yet for the Mac's own keyboard, its network or sound, and the four slow processors rest. Of USB
// there are a Mac mini's USB-A sockets (PciExpress.c).
#include "Peripherals.h"

const char boardName[] = BOARD_NAME, boardHostName[] = "mac";


// MARK: - The clock: a fast processor begins at its slowest step

#define CLOCK_CHANGES           (1ull << 31)
#define CLOCK_SET               (1ull << 25)
#define CLOCK_STEP              0x1Full
#define CLOCK_STEP_AGAIN        (15ull << 12)
#define STEP_FAST               12u             // those above it are for one processor alone, and not for long
static const uint16_t fastSteps[] = { 0, 600, 828, 1056, 1284, 1500, 1728, 1956, 2184, 2388, 2592, 2772, 2988, 3096, 3144, 3204 };

static int isFastProcessor(void) {
    uint64_t place;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(place));
    return (place >> 8 & 0xFF) == 1;
}
uint32_t processorMegahertz(void) {
    return isFastProcessor() ? fastSteps[*(volatile uint64_t *)kernelAddress(FAST_CLOCK_ADDRESS) & 15] : 0;
}
void startOtherProcessors(int isAsked) {
    extern uint8_t otherFastStart[];            // Start.S
    static int areStarted;
    (void)isAsked;
    if (areStarted || !isFastProcessor()) return;
    areStarted = 1;
    PhysicalAddress start = physicalAddress(otherFastStart);
    for (uint32_t number = 1; number < PROCESSOR_LIMIT; number++) {
        volatile uint64_t *place = kernelAddress(FAST_START_ADDRESS + number * FAST_START_STEP);
        *place = start;
        __asm__ volatile("dsb sy" ::: "memory");
        if ((*place & START_BITS) != start) { kernelPrint("Processor %u is kept by somebody else\n", (unsigned)number); continue; }
        writeDevice(PROCESSORS_ADDRESS + 4, 1u << (FIRST_FAST + number));
        writeDevice(PROCESSORS_ADDRESS + 12, 1u << number);
    }
}
static void raiseClock(void) {
    volatile uint64_t *clock = kernelAddress(FAST_CLOCK_ADDRESS);
    if (!isFastProcessor()) return;
    *clock = (*clock & ~(CLOCK_STEP | CLOCK_STEP_AGAIN)) | CLOCK_SET | STEP_FAST << 12 | STEP_FAST;
    uint64_t limit = readTimeBase() + timeBaseFrequency() / 1000;
    while (*clock & CLOCK_CHANGES && readTimeBase() < limit) {}
}

uint32_t startHoldMilliseconds(void) { return 3000; }
void timerWasSet(void) {}           // its line falls by itself
void readSerialNumber(uint32_t serial[2]) { serial[0] = serial[1] = 0; }
int readRandomWord(uint32_t *word) { (void)word; return 0; }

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

// MARK: - The volume: in memory, behind the kernel's image. What is written there is gone at the next start

static uint8_t *volumeBytes;
#define VOLUME_BYTES            (1u << 30)      // it grows to that: an image is only as large as what is in it

int prepareStorage(void) {
    const uint64_t *head = kernelAddress(volumeAddress);
    uint64_t end = bootArguments.endOfData;
    if (volumeAddress + VOLUME_ALIGNMENT > end || head[0] != VOLUME_MARK || head[1] > end - volumeAddress - VOLUME_ALIGNMENT) {
        kernelPrint("No volume came with this kernel.\n");
        return -X51ErrorNotFound;
    }
    volumeBytes = (uint8_t *)head + VOLUME_ALIGNMENT;
    uint64_t byteCount = head[1];
    uint8_t *larger = byteCount < VOLUME_BYTES ? allocateProgramPageRow(VOLUME_BYTES / PAGE_SIZE) : NULL;
    if (larger) {
        memcpy(larger, volumeBytes, byteCount);
        volumeBytes = larger;
        byteCount = VOLUME_BYTES;       // strataMount takes the rest
    }
    storageDevice.blockCount = (uint32_t)(byteCount / STRATA_BLOCK_SIZE);
    kernelPrint("The volume is in memory, %u MB: nothing written to it stays.\n", (unsigned)(byteCount >> 20));
    startUsb();
    if (openDeviceTree()) { startGpu(); startDrive(); }
    return 0;
}

static uint8_t *blocksAt(uint32_t firstBlock, uint32_t blockCount) {
    if (firstBlock > storageDevice.blockCount || blockCount > storageDevice.blockCount - firstBlock) return NULL;
    return volumeBytes + (size_t)firstBlock * STRATA_BLOCK_SIZE;
}
int readBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory) {
    const uint8_t *blocks = blocksAt(firstBlock, blockCount);
    if (!blocks) return -X51ErrorInvalid;
    memcpy(memory, blocks, (size_t)blockCount * STRATA_BLOCK_SIZE);
    return 0;
}
int writeBlocks(uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    uint8_t *blocks = blocksAt(firstBlock, blockCount);
    if (!blocks) return -X51ErrorInvalid;
    memcpy(blocks, memory, (size_t)blockCount * STRATA_BLOCK_SIZE);
    return 0;
}
int flushBlocks(void) { return 0; }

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

// MARK: - What is not there yet

uint32_t startSectorCount(void) { return 0; }
int transferStartSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite) { (void)firstSector; (void)sectorCount; (void)memory; (void)isWrite; return -X51ErrorNotSupported; }
int prepareTrial(void) { return -X51ErrorNotSupported; }
int isTrialStart(uint32_t *secondsLeft) { *secondsLeft = 0; return 0; }
void keepTrial(void) {}
int askBoardFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount) { (void)tag; (void)values; (void)valueCount; return -X51ErrorNotSupported; }

int readEthernetAddress(uint8_t address[6]) { (void)address; return 0; }
void sendFrame(const uint8_t *frame, uint32_t length) { (void)frame; (void)length; }
uint32_t receiveFrame(uint8_t *frame) { (void)frame; return 0; }
void listenForFrames(void) {}
int controlRadio(uint32_t operation, uintptr_t address) { (void)operation; (void)address; return -X51ErrorNotSupported; }

int openFacet(void) { return -X51ErrorDevice; }
void closeFacet(uint32_t number) { (void)number; }
int writeFacet(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int openWebView(void) { return -X51ErrorDevice; }
void closeWebView(uint32_t number) { (void)number; }
int webViewIsWaiting(uint32_t number) { (void)number; return 0; }
int readWebView(uint32_t number, UserAddress address, uint32_t byteCount, int isNonblocking) { (void)number; (void)address; (void)byteCount; (void)isNonblocking; return -X51ErrorDevice; }
int writeWebView(uint32_t number, UserAddress address, uint32_t byteCount) { (void)number; (void)address; (void)byteCount; return -X51ErrorDevice; }
int playSound(UserAddress address, uint32_t byteCount, int goesOn) { (void)address; (void)byteCount; (void)goesOn; return -X51ErrorDevice; }
int readClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
int writeClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) { (void)address; (void)byteCount; (void)offset; return -X51ErrorDevice; }
void finishClipboard(void) {}

// MARK: - Start

void initializeBoard(void) {
    raiseClock();
    startDisplay();
    tellMemorySize();
    if (processorMegahertz()) kernelPrint("Processor: a fast one, at %u MHz\n", (unsigned)processorMegahertz());
    initializeInterrupts();
    handleInterrupt(CONSOLE_INTERRUPT, handleConsoleInterrupt);
    writeDevice(UART_CONTROL, CONTROL_LISTEN);
}

void sleepMilliseconds(uint32_t milliseconds) {
    static const char sleepers;
    sleepOn(&sleepers, 0, readTimeBase() + ticksFromMilliseconds(milliseconds));
}
