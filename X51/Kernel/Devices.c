// What every board has: time, storage as the volume sees it, and input.
#include "Kernel.h"

uint32_t timeBaseHertz;
static uint32_t ticksPerTimerInterrupt;
// Each processor's own. Whichever comes first wakes whoever wants it.
static uint64_t nextTimerInterrupt[PROCESSOR_LIMIT], timerIsSetFor[PROCESSOR_LIMIT];
static uint32_t timerInterruptCount[PROCESSOR_LIMIT];

#define TIMER_HERTZ 100u
#define TIMER_INTERRUPTS_PER_TURN 2u

uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return (uint64_t)milliseconds * (timeBaseHertz / 1000); }
uint32_t uptimeMilliseconds(void) { return (uint32_t)(readTimeBase() / (timeBaseHertz / 1000)); }

// For the next turn, or for whoever wants to be woken before that.
static void setTimer(uint64_t now) {
    uint32_t number = processorNumber();
    uint64_t wakeTime = nextWakeTime(), time = nextTimerInterrupt[number];
    if (wakeTime && wakeTime < time) time = wakeTime;
    timerIsSetFor[number] = time;
    startTimer(time > now ? (uint32_t)(time - now) : 1);
}

void wakeAt(uint64_t time) {
    uint64_t isSetFor = timerIsSetFor[processorNumber()];
    if (isSetFor && time < isSetFor) setTimer(readTimeBase());
}

static void startNextTimerPeriod(uint64_t now) {
    uint64_t *next = &nextTimerInterrupt[processorNumber()];
    *next += ticksPerTimerInterrupt;
    if (*next <= now) *next = now + ticksPerTimerInterrupt;
}

void handleTimerInterrupt(void) {
    uint64_t now = readTimeBase();
    wakeExpiredSleepers(now);
    if (now >= nextTimerInterrupt[processorNumber()]) {
        startNextTimerPeriod(now);
        if (++timerInterruptCount[processorNumber()] % TIMER_INTERRUPTS_PER_TURN == 0) endTurn();
    }
    setTimer(now);
}

// Fit for keys, or an error: then the computer has nothing to make them with.
int readRandomBytes(uint8_t *bytes, uint32_t byteCount) {
    static const char waiting;
    int tries = 0;
    for (uint32_t index = 0; index < byteCount;) {
        uint32_t word;
        if (!readRandomWord(&word)) {
            if (++tries > 100) return -X51ErrorDevice;
            int status = sleepOn(&waiting, 1, readTimeBase() + ticksFromMilliseconds(10));
            if (status < 0) return status;
            continue;
        }
        tries = 0;
        for (int part = 0; part < 4 && index < byteCount; part++, word >>= 8) bytes[index++] = (uint8_t)word;
    }
    return (int)byteCount;
}

// Good enough for port numbers; for keys only where the board has a source.
uint32_t nextRandomNumber(void) {
    static uint32_t state;
    uint32_t word;
    if (readRandomWord(&word)) return word;
    state = (state ^ (uint32_t)readTimeBase()) * 0x9E3779B1u + 0x7F4A7C15u;
    uint32_t mixed = state ^ state >> 15;
    mixed *= 0x85EBCA6Bu;
    return mixed ^ mixed >> 13;
}

// MARK: - Storage

static uint32_t timeForVolume(void *context) { (void)context; return wallClockSeconds(); }
static int readStorage(void *context, uint32_t firstBlock, uint32_t blockCount, void *memory) { (void)context; return readBlocks(firstBlock, blockCount, memory); }
static int writeStorage(void *context, uint32_t firstBlock, uint32_t blockCount, const void *memory) { (void)context; return writeBlocks(firstBlock, blockCount, memory); }
static int flushStorage(void *context) { (void)context; return flushBlocks(); }
static void *allocateForVolume(void *context, size_t byteCount) {
    (void)context;
    return kernelAllocate(byteCount < PAGE_SIZE ? PAGE_SIZE : byteCount); // whole pages lie on block boundaries
}
static void releaseForVolume(void *context, void *memory, size_t byteCount) {
    (void)context;
    kernelRelease(memory, byteCount < PAGE_SIZE ? PAGE_SIZE : byteCount);
}

StrataDevice storageDevice = { NULL, 0, readStorage, writeStorage, flushStorage, timeForVolume, allocateForVolume, releaseForVolume };

// MARK: - Input

#define INPUT_QUEUE_LENGTH 512u
static struct X51InputEvent inputEvents[INPUT_QUEUE_LENGTH];
static uint32_t inputStart, inputCount;

void addInputEvent(uint32_t kind, uint32_t code, uint32_t value) {
    if (consoleHasKeyboard && (kind == X51InputKeyDown || kind == X51InputKeyUp)) {     // no program is there for them
        if (kind == X51InputKeyDown) typeKeyAtConsole(code, value);
        return;
    }
    if (inputCount < INPUT_QUEUE_LENGTH) inputEvents[(inputStart + inputCount++) % INPUT_QUEUE_LENGTH] = (struct X51InputEvent){ kind, code, value, uptimeMilliseconds() };
}
void inputWasAdded(void) { notifyStream(inputEvents); }

int inputIsWaiting(void) { return inputCount != 0; }

int readInputEvents(UserAddress address, uint32_t byteCount, int isNonblocking) {
    uint32_t capacity = byteCount / sizeof(struct X51InputEvent), copied = 0;
    if (capacity == 0) return -X51ErrorInvalid;
    while (inputCount == 0) {
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(inputEvents, 1, 0);
        if (status < 0) return status;
    }
    while (copied < capacity && inputCount) {
        int status = copyToUser(address + copied * sizeof(struct X51InputEvent), &inputEvents[inputStart], sizeof(struct X51InputEvent));
        if (status < 0) return status;
        inputStart = (inputStart + 1) % INPUT_QUEUE_LENGTH;
        inputCount--;
        copied++;
    }
    return (int)(copied * sizeof(struct X51InputEvent));
}

int readControllers(UserAddress address, uint32_t byteCount) {
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    memset(controllers, 0, sizeof controllers);
    readBoardControllers(controllers);
    if (byteCount > sizeof controllers) byteCount = sizeof controllers;
    int status = copyToUser(address, controllers, byteCount);
    return status < 0 ? status : (int)byteCount;
}
int writeControllers(UserAddress address, uint32_t byteCount) {
    struct X51Rumble rumble;
    if (byteCount != sizeof rumble) return -X51ErrorInvalid;
    int status = copyFromUser(&rumble, address, sizeof rumble);
    if (status < 0) return status;
    if (rumble.low > 65535 || rumble.high > 65535) return -X51ErrorInvalid;
    if (rumble.milliseconds > X51_LONGEST_RUMBLE) rumble.milliseconds = X51_LONGEST_RUMBLE;
    rumbleBoardController(&rumble);
    return (int)byteCount;
}
void stopRumbling(void) { rumbleBoardController(&(struct X51Rumble){ 0 }); }

// MARK: - Start

void startProcessorTimer(void) {
    uint64_t now = readTimeBase();
    startNextTimerPeriod(now);
    setTimer(now);
}

void initializeDevices(void) {
    timeBaseHertz = timeBaseFrequency();
    ticksPerTimerInterrupt = timeBaseHertz / TIMER_HERTZ;
    initializeDisplay();
    initializeBoard();
    startProcessorTimer();
}
