// The Mach5's own devices: the storage controller, input, the display, web pages, sound,
// the clipboard, Ethernet and the power switch. The same for both of its processors.
#include "Kernel.h"
#include "Facet.h"
#include "Messages.h"

const char boardName[] = "Mach5 " PROCESSOR_NAME, boardHostName[] = "mach5";

uint32_t mainMemorySize(void) { return readBoardRegister(KEYSTONE_BASE, KEYSTONE_MEMORY_SIZE); }
#if UINTPTR_MAX > UINT32_MAX
uint64_t moreMemorySize(PhysicalAddress *start) { *start = KEYSTONE_MORE_MEMORY; return readBoardRegister(KEYSTONE_BASE, KEYSTONE_MORE_MEMORY_SIZE); }
uint32_t addressForBoard(PhysicalAddress address) {
    static uint32_t videoEnd;
    if (address < KEYSTONE_MORE_MEMORY) return (uint32_t)address;
    if (!videoEnd) videoEnd = readBoardRegister(PRISM_BASE, PRISM_MEMORY_ADDRESS) + readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE);
    return (uint32_t)(address - KEYSTONE_MORE_MEMORY) + videoEnd;
}
#else
uint64_t moreMemorySize(PhysicalAddress *start) { *start = 0; return 0; }
uint32_t addressForBoard(PhysicalAddress address) { return address; }
#endif
int videoMemoryPart(uint32_t index, PhysicalAddress *start, PhysicalAddress *end) {
    uint32_t size = index ? 0 : readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE);
    *start = readBoardRegister(PRISM_BASE, PRISM_MEMORY_ADDRESS);
    *end = *start + size;
    return size != 0;
}
uint32_t processorMegahertz(void) { return readBoardRegister(KEYSTONE_BASE, KEYSTONE_CORE_MEGAHERTZ); }
uint32_t wallClockSeconds(void) { return readBoardRegister(KEYSTONE_BASE, KEYSTONE_WALL_CLOCK); }
int32_t clockOffset(void) { return (int32_t)readBoardRegister(KEYSTONE_BASE, KEYSTONE_CLOCK_OFFSET); }
int setUniversalClock(uint32_t seconds, uint32_t milliseconds, int32_t offset) { (void)seconds; (void)milliseconds; (void)offset; return -X51ErrorNotSupported; }
int readRandomWord(uint32_t *word) { *word = readBoardRegister(KEYSTONE_BASE, KEYSTONE_RANDOM); return 1; }
void noteTime(uint32_t seconds) { (void)seconds; }
void readSerialNumber(uint32_t serial[2]) { serial[0] = serial[1] = 0; }
void setWallClock(uint32_t seconds) { (void)seconds; }
int handleBoardInterrupt(uint32_t number, void (*handler)(void *context), void *context) { (void)number; (void)handler; (void)context; return -X51ErrorNotSupported; }
int askBoardFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount) { (void)tag; (void)values; (void)valueCount; return -X51ErrorNotSupported; }
void printByte(uint8_t byte) {
    writeBoardRegister(CONSOLE_BASE, CONSOLE_TRANSMIT, byte);
    showMessage(byte);
}
void prepareToPanic(void) { startMessages(); }
void endPanic(void) { for (;;) {} }
void *memoryOverRestart(uint32_t byteCount) { (void)byteCount; return NULL; }       // it does not start again by itself
void settleMemoryOverRestart(uint32_t byteCount) { (void)byteCount; }
uint32_t startHoldMilliseconds(void) { return readBoardRegister(KEYSTONE_BASE, KEYSTONE_START_HOLD); }
void prepareProcessorInterrupts(void) {}        // the signal router gives each processor its own lines without being asked
#if PROCESSOR_LIMIT > 1
// An Arm64 Mach5 may have more than one processor. The others wait in the boot ROM until they are sent for.
extern uint8_t kernelOtherStart[];      // Entry.S
void startOtherProcessors(int isAsked) {
    static int areStarted;
    (void)isAsked;
    uint32_t count = readBoardRegister(KEYSTONE_BASE, KEYSTONE_PROCESSOR_COUNT);
    if (areStarted || count < 2 || count > PROCESSOR_LIMIT) return;
    areStarted = 1;
    writeBoardRegister(KEYSTONE_BASE, KEYSTONE_START_PROCESSORS, (uint32_t)physicalAddress(kernelOtherStart));
}
void interruptProcessor(uint32_t number) { writeBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_CALL, number); }
#else
void startOtherProcessors(int isAsked) { (void)isAsked; }      // the PowerPC Mach5 has one
void interruptProcessor(uint32_t number) { (void)number; }
#endif
void timerWasSet(void) { writeBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_TIMER_SET, 1); }

// The board's registers and lists hold 32-bit addresses.
static uint32_t boardAddress(const void *memory) { return addressForBoard(physicalAddress(memory)); }

// MARK: - Storage

static int vaultIsBusy;
static volatile uint32_t vaultResult;

static int runVaultCommand(uint32_t command, uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    while (vaultIsBusy) sleepOn(&vaultIsBusy, 0, 0);
    vaultIsBusy = 1;
    vaultResult = 0;
    writeBoardRegister(VAULT_BASE, VAULT_BLOCK_NUMBER, firstBlock);
    writeBoardRegister(VAULT_BASE, VAULT_TRANSFER_COUNT, blockCount);
    writeBoardRegister(VAULT_BASE, VAULT_MEMORY_ADDRESS, memory ? boardAddress(memory) : 0);
    writeBoardRegister(VAULT_BASE, VAULT_COMMAND, command);
    while (!vaultResult) sleepOn((const void *)&vaultResult, 0, 0);
    int status = vaultResult & VAULT_STATUS_FAILED ? -X51ErrorDevice : 0;
    vaultIsBusy = 0;
    wakeSleepers(&vaultIsBusy);
    return status;
}

static void handleVaultInterrupt(void) {
    // The line falls a moment after the answer is taken, so the same interrupt can come twice.
    // The second time there is no answer, or a new command is still running.
    uint32_t status = readBoardRegister(VAULT_BASE, VAULT_STATUS);
    if (!(status & (VAULT_STATUS_FINISHED | VAULT_STATUS_FAILED))) return;
    vaultResult = status;
    writeBoardRegister(VAULT_BASE, VAULT_STATUS, VAULT_STATUS_FINISHED | VAULT_STATUS_FAILED);
    wakeSleepers((const void *)&vaultResult);
}

int readBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory) { return runVaultCommand(VAULT_COMMAND_READ, firstBlock, blockCount, memory); }
int writeBlocks(uint32_t firstBlock, uint32_t blockCount, const void *memory) { return runVaultCommand(VAULT_COMMAND_WRITE, firstBlock, blockCount, memory); }
int flushBlocks(void) { return runVaultCommand(VAULT_COMMAND_FLUSH, 0, 0, NULL); }

uint32_t startSectorCount(void) { return 0; }
int transferStartSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite) { (void)firstSector; (void)sectorCount; (void)memory; (void)isWrite; return -X51ErrorNotSupported; }
int prepareTrial(void) { return -X51ErrorNotSupported; }
int isTrialStart(uint32_t *secondsLeft) { *secondsLeft = 0; return 0; }
void keepTrial(void) {}

int prepareStorage(void) {
    storageDevice.blockCount = readBoardRegister(VAULT_BASE, VAULT_BLOCK_COUNT);
    return 0;
}

// MARK: - Input

static void handleTouchInterrupt(void) {
    while (readBoardRegister(TOUCH_BASE, TOUCH_EVENT_COUNT)) {
        uint32_t kindAndCode = readBoardRegister(TOUCH_BASE, TOUCH_EVENT_KIND_AND_CODE);
        addInputEvent(kindAndCode >> 16, kindAndCode & 0xFFFF, readBoardRegister(TOUCH_BASE, TOUCH_EVENT_VALUE));
        writeBoardRegister(TOUCH_BASE, TOUCH_NEXT_EVENT, 1);
    }
    inputWasAdded();
}

void readBoardControllers(struct X51Controller *controllers) {
    static struct { uint32_t number; char name[sizeof controllers->name]; } known[X51_CONTROLLER_LIMIT];       // names do not change
    uint32_t present = readBoardRegister(TOUCH_BASE, TOUCH_CONTROLLERS);
    for (uint32_t place = 0; place < X51_CONTROLLER_LIMIT; place++) {
        struct X51Controller *one = &controllers[place];
        uint32_t *words = (uint32_t *)one, plain = __builtin_offsetof(struct X51Controller, name) / 4;
        if (!(present >> place & 1)) continue;
        writeBoardRegister(TOUCH_BASE, TOUCH_CONTROLLER, place);
        for (uint32_t word = 0; word < plain; word++) words[word] = readBoardRegister(TOUCH_BASE, TOUCH_CONTROLLER_WORDS + word * 4);
        if (known[place].number != one->number) {
            for (uint32_t letter = 0; letter < sizeof one->name; letter++) known[place].name[letter] = (char)(readBoardRegister(TOUCH_BASE, TOUCH_CONTROLLER_WORDS + plain * 4 + (letter & ~3u)) >> letter % 4 * 8);
            known[place].name[sizeof one->name - 1] = 0;
            known[place].number = one->number;
        }
        memcpy(one->name, known[place].name, sizeof one->name);
    }
}

void rumbleBoardController(const struct X51Rumble *rumble) {
    writeBoardRegister(TOUCH_BASE, TOUCH_RUMBLE_NUMBER, rumble->number);
    writeBoardRegister(TOUCH_BASE, TOUCH_RUMBLE_STRENGTH, rumble->low | rumble->high << 16);
    writeBoardRegister(TOUCH_BASE, TOUCH_RUMBLE_TIME, rumble->milliseconds);
}

// MARK: - Display: Prism

// The sizes a display has do not change while the computer runs, and which one it shows only here: the board is asked once.
static struct X51DisplaySizes displaySizes;
static uint32_t shownSize;
static int hasDisplaySizes;

uint32_t readDisplaySizes(struct X51DisplaySizes *result) {
    if (!hasDisplaySizes) {
        displaySizes.count = readBoardRegister(PRISM_BASE, PRISM_SIZE_COUNT);
        if (displaySizes.count > X51_DISPLAY_SIZE_LIMIT) displaySizes.count = X51_DISPLAY_SIZE_LIMIT;
        for (uint32_t number = 0; number < displaySizes.count; number++) {
            uint32_t size = readBoardRegister(PRISM_BASE, PRISM_SIZES + number * 4);
            displaySizes.sizes[number].width = size >> 16 & 0x7FFF;
            displaySizes.sizes[number].scale = 1 + (size >> 31);
            displaySizes.sizes[number].height = size & 0xFFFF;
        }
        shownSize = readBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER);
        hasDisplaySizes = 1;
    }
    *result = displaySizes;
    return shownSize;
}

void showPicture(uintptr_t address, uint32_t bytesPerRow, uint32_t sizeNumber) {
    stopMessages();
    // Off while the parts change: a frame may start between any two of them.
    struct X51DisplaySizes sizes;
    if (sizeNumber != readDisplaySizes(&sizes)) writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 0);
    writeBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER, sizeNumber);
    shownSize = sizeNumber;
    writeBoardRegister(PRISM_BASE, PRISM_BYTES_PER_ROW, bytesPerRow);
    writeBoardRegister(PRISM_BASE, PRISM_FRAME_ADDRESS, addressForBoard(address));
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 1);
}
void hidePicture(void) { writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 0); }
int pictureIsStretched(void) { return 0; }
int pictureCanFlip(void) { return 0; }
int flipPicture(uintptr_t address, uint32_t bytesPerRow, const DisplayPart *parts, uint32_t partCount) { (void)address; (void)bytesPerRow; (void)parts; (void)partCount; return 0; }
int pictureIsLeaving(void) { return 0; }

void showPointer(const struct X51PointerImage *image) {
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_HOT_SPOT, image->hotSpotX << 16 | image->hotSpotY);
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_SIZE, image->size);
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_IMAGE, boardAddress(image->pixels));
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 1);
}
void hidePointer(void) { writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 0); }
void movePointer(uint32_t x, uint32_t y) {
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_X, x);
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_Y, y);
}

void runDrawList(const struct X51DrawCommand *list, uint32_t commandCount) {
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_LIST, boardAddress(list));
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_COUNT, commandCount);
}

static uint32_t apartCount;         // lists that were ever given to be drawn apart
void runDrawListAsleep(const struct X51DrawCommand *list, uint32_t commandCount) { // a large one takes Prism longer than anybody else should wait
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_LIST, boardAddress(list));
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_APART, commandCount);
    for (uint32_t number = ++apartCount; (int32_t)(readBoardRegister(PRISM_BASE, PRISM_DRAW_APART) - number) < 0;) sleepOn(&apartCount, 0, 0);
}

int helpWithDrawing(void) { return 0; }         // Prism draws
uint64_t nextFrameTime(void) { return 0; }      // Prism says so itself
uint32_t frameCount(void) { return readBoardRegister(PRISM_BASE, PRISM_FRAME_COUNT); }

static void handlePrismInterrupt(void) {
    uint32_t causes = readBoardRegister(PRISM_BASE, PRISM_INTERRUPT_CAUSES);
    writeBoardRegister(PRISM_BASE, PRISM_INTERRUPT_CAUSES, causes);
    if (causes & PRISM_CAUSE_APART_DONE) wakeSleepers(&apartCount);
    if (causes & PRISM_CAUSE_FRAME_START) frameHasStarted();
}

// MARK: - Web pages

static struct X51WebMessage *webMessage;    // the block messages go through; nothing sleeps while it is in use
static uint32_t openWebViews;               // a bit for each

int openWebView(void) {
    if (!readBoardRegister(PORTHOLE_BASE, PORTHOLE_PRESENT)) return -X51ErrorDevice;
    for (uint32_t number = 0; number < PORTHOLE_VIEW_COUNT; number++) {
        if (openWebViews & 1u << number) continue;
        openWebViews |= 1u << number;
        writeBoardRegister(PORTHOLE_BASE, PORTHOLE_OPEN, number);
        return (int)number;
    }
    return -X51ErrorTooManyFiles;
}

void closeWebView(uint32_t number) {
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_CLOSE, number);
    openWebViews &= ~(1u << number);
}

int webViewIsWaiting(uint32_t number) { return (readBoardRegister(PORTHOLE_BASE, PORTHOLE_WAITING) >> number & 1) != 0; }

int readWebView(uint32_t number, UserAddress address, uint32_t byteCount, int isNonblocking) {
    if (byteCount < sizeof *webMessage) return -X51ErrorInvalid;
    for (;;) {
        writeBoardRegister(PORTHOLE_BASE, PORTHOLE_RECEIVE, number);
        if (readBoardRegister(PORTHOLE_BASE, PORTHOLE_RECEIVED)) break;
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(&openWebViews, 1, 0);
        if (status < 0) return status;
    }
    memcpy((void *)address, webMessage, sizeof *webMessage);
    return sizeof *webMessage;
}

int writeWebView(uint32_t number, UserAddress address, uint32_t byteCount) {
    if (byteCount != sizeof *webMessage) return -X51ErrorInvalid;
    memcpy(webMessage, (const void *)address, sizeof *webMessage);
    if (webMessage->kind == X51WebTakePicture) {
        uint32_t picture = 0;
        int32_t rows = surfaceRows(webMessage->share, webMessage->byteOffset, webMessage->bytesPerRow, &picture);
        if (webMessage->width <= 0 || webMessage->height <= 0 || webMessage->height > rows || (uint32_t)webMessage->width > webMessage->bytesPerRow / 4) return -X51ErrorInvalid;
        webMessage->byteOffset = picture;       // the board wants the place in memory
    }
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_SEND, number);
    return sizeof *webMessage;
}

static void handlePortholeInterrupt(void) {
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_INTERRUPT_CAUSES, 1);
    notifyStream(&openWebViews);
}

// MARK: - Drawing in space: Facet

static uint32_t openFacets;         // a bit for each context
static int facetIsBusy;
static struct FacetRun *facetRun;
static const char facetWork;        // whoever waits for it sleeps on this

static void handleFacetInterrupt(void) {
    writeBoardRegister(FACET_BASE, FACET_DONE, 0);
    wakeSleepers(&facetWork);
}

int openFacet(void) {
    if (!readBoardRegister(FACET_BASE, FACET_PRESENT)) return -X51ErrorDevice;
    for (uint32_t number = 0; number < FACET_CONTEXT_COUNT; number++) {
        if (openFacets & 1u << number) continue;
        openFacets |= 1u << number;
        return (int)number;
    }
    return -X51ErrorTooManyFiles;
}

void closeFacet(uint32_t number) {
    writeBoardRegister(FACET_BASE, FACET_CLOSE, number);
    openFacets &= ~(1u << number);
}

int writeFacet(uint32_t number, UserAddress address, uint32_t byteCount) {
    FacetWork work;
    uint32_t place = 0;
    if (byteCount != sizeof work) return -X51ErrorInvalid;
    while (facetIsBusy) sleepOn(&facetIsBusy, 0, 0);
    int status = copyFromUser(&work, address, sizeof work);
    if (status < 0) return status;
    const Share *share = findShare(work.share);
    if (!share || share->kind != X51ShareMain || surfaceRows(work.share, 0, 4, &place) < 0) return -X51ErrorInvalid;      // only what the program has itself
    if (work.byteCount > share->byteCount || work.byteCount > FACET_LONGEST_WORK || work.commandBytes > work.byteCount) return -X51ErrorInvalid;
    uint32_t aimPlace = 0;
    const Share *aim = work.aim ? findShare(work.aim) : NULL;
    if (work.aim && (!aim || aim->kind != X51ShareVideo || surfaceRows(work.aim, 0, 4, &aimPlace) < 0)) return -X51ErrorInvalid;
    uint32_t overPlace = 0;
    const Share *over = work.over ? findShare(work.over) : NULL;
    if (work.over && (!over || over->kind != X51ShareVideo || surfaceRows(work.over, 0, 4, &overPlace) < 0)) return -X51ErrorInvalid;
    // No signal ends this: the results come straight into the program's memory.
    facetIsBusy = 1;
    *facetRun = (struct FacetRun){ place, work.byteCount, work.commandBytes, aimPlace, aim ? aim->byteCount : 0, number, 1, 0, work.isLater, overPlace, over ? over->byteCount : 0 };
    writeBoardRegister(FACET_BASE, FACET_RUN, boardAddress(facetRun));
    while (facetRun->isBusy) sleepOn(&facetWork, 0, 0);
    work.failed = facetRun->failed;
    facetIsBusy = 0;
    wakeSleepers(&facetIsBusy);
    status = copyToUser(address, &work, sizeof work);
    return status < 0 ? status : (int)byteCount;
}

// MARK: - Sound

static void *soundSamples;      // where Chime takes them from, at once

int playSound(UserAddress address, uint32_t byteCount, int goesOn) {
    if (byteCount > X51_LONGEST_SOUND || byteCount % 2) return -X51ErrorInvalid;
    memcpy(soundSamples, (const void *)address, byteCount);
    writeBoardRegister(CHIME_BASE, goesOn ? CHIME_MORE_SAMPLES : CHIME_SAMPLE_COUNT, byteCount / 2);
    return (int)byteCount;
}

// MARK: - The Mac's clipboard: Satchel

static uint8_t *clipboardBlock;     // the text goes through it; nothing sleeps while it is in use

int readClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) {
    if (!readBoardRegister(SATCHEL_BASE, SATCHEL_PRESENT)) return -X51ErrorDevice;
    writeBoardRegister(SATCHEL_BASE, SATCHEL_OFFSET, offset);
    writeBoardRegister(SATCHEL_BASE, SATCHEL_RECEIVE, byteCount < SATCHEL_BLOCK_BYTES ? byteCount : SATCHEL_BLOCK_BYTES);
    uint32_t count = readBoardRegister(SATCHEL_BASE, SATCHEL_RECEIVE);
    memcpy((void *)address, clipboardBlock, count);
    return (int)count;
}

int writeClipboard(UserAddress address, uint32_t byteCount, uint32_t offset) {
    if (!readBoardRegister(SATCHEL_BASE, SATCHEL_PRESENT)) return -X51ErrorDevice;
    if (byteCount > X51_LONGEST_CLIPBOARD - offset) return -X51ErrorNoSpace;
    for (uint32_t done = 0; done < byteCount;) {
        uint32_t part = byteCount - done < SATCHEL_BLOCK_BYTES ? byteCount - done : SATCHEL_BLOCK_BYTES;
        memcpy(clipboardBlock, (const uint8_t *)address + done, part);
        writeBoardRegister(SATCHEL_BASE, SATCHEL_OFFSET, offset + done);
        writeBoardRegister(SATCHEL_BASE, SATCHEL_SEND, part);
        done += part;
    }
    return (int)byteCount;
}

void finishClipboard(void) { writeBoardRegister(SATCHEL_BASE, SATCHEL_FINISH, 1); }

// MARK: - Ethernet: Causeway

#define FRAME_BYTES 2048u
static uint8_t *frameBuffers;   // one to send from, one to receive in

int readEthernetAddress(uint8_t address[6]) {
    if (!readBoardRegister(CAUSEWAY_BASE, CAUSEWAY_PRESENT)) return 0;
    uint32_t high = readBoardRegister(CAUSEWAY_BASE, CAUSEWAY_ADDRESS_HIGH), low = readBoardRegister(CAUSEWAY_BASE, CAUSEWAY_ADDRESS_LOW);
    for (int index = 0; index < 6; index++) address[index] = (uint8_t)(index < 2 ? high >> (8 - 8 * index) : low >> (40 - 8 * index));
    return 1;
}

void sendFrame(const uint8_t *frame, uint32_t length) {
    memcpy(frameBuffers, frame, length);
    writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_TRANSMIT_LENGTH, length);
}

uint32_t receiveFrame(uint8_t *frame) {
    writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_RECEIVE, 1);
    uint32_t length = readBoardRegister(CAUSEWAY_BASE, CAUSEWAY_RECEIVE);
    memcpy(frame, frameBuffers + FRAME_BYTES, length);
    return length;
}

void listenForFrames(void) { writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_INTERRUPT_ENABLE, 1); }

static void handleCausewayInterrupt(void) {
    writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_INTERRUPT_ENABLE, 0);    // until they have been taken
    framesHaveArrived();
}

// MARK: - The Mac's Wi-Fi: Antenna

static uint8_t *radioBlock;     // what is told and asked goes through it; nothing sleeps while it is in use
_Static_assert(sizeof(struct X51Radio) <= PAGE_SIZE, "one page");

int controlRadio(uint32_t operation, uintptr_t address) {
    static const char channel;
    if (!readBoardRegister(ANTENNA_BASE, ANTENNA_PRESENT)) return -X51ErrorNotSupported;
    if (operation == X51NetworkGetRadio) {
        writeBoardRegister(ANTENNA_BASE, ANTENNA_READ, 1);
        return copyToUser(address, radioBlock, sizeof(struct X51Radio));
    }
    if (operation == X51NetworkJoinRadio) {
        struct X51RadioNetwork wanted;
        int status = copyFromUser(&wanted, address, sizeof wanted);
        if (status < 0) return status;
        wanted.name[X51_LONGEST_RADIO_NAME] = wanted.password[X51_LONGEST_RADIO_PASSWORD] = 0;
        uint32_t length = (uint32_t)strlen(wanted.password);
        if (!wanted.name[0] || (length && length < 8)) return -X51ErrorInvalid;
        memcpy(radioBlock, &wanted, sizeof wanted);
        writeBoardRegister(ANTENNA_BASE, ANTENNA_COMMAND, ANTENNA_COMMAND_JOIN);
        memset(radioBlock, 0, sizeof wanted);
        memset(&wanted, 0, sizeof wanted);
        return 0;
    }
    // The Mac may first ask its user whether X51 may know the networks.
    uint64_t limit = readTimeBase() + (uint64_t)60 * timeBaseHertz;
    writeBoardRegister(ANTENNA_BASE, ANTENNA_COMMAND, operation == X51NetworkScanRadio ? ANTENNA_COMMAND_LOOK : ANTENNA_COMMAND_LEAVE);
    while (readBoardRegister(ANTENNA_BASE, ANTENNA_BUSY)) {
        int status = sleepOn(&channel, 1, readTimeBase() + ticksFromMilliseconds(50));
        if (status < 0) return status;
        if (readTimeBase() > limit) return -X51ErrorTimedOut;
    }
    return -(int)readBoardRegister(ANTENNA_BASE, ANTENNA_ERROR);
}

// MARK: - Interrupts, power, start

void handleDeviceInterrupt(void) {
    uint32_t active = readBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_ACTIVE);    // this processor's
    if (active & SIGNAL_CALLED) writeBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_CALL_TAKEN, 1);       // by another: that it comes here is all there is to it
    if (active & SIGNAL_TIMER) handleTimerInterrupt();      // the PowerPC's never comes this way
    if (active & SIGNAL_STORAGE) handleVaultInterrupt();
    if (active & SIGNAL_DISPLAY) handlePrismInterrupt();
    if (active & SIGNAL_INPUT) handleTouchInterrupt();
    if (active & SIGNAL_PORTHOLE) handlePortholeInterrupt();
    if (active & SIGNAL_ETHERNET) handleCausewayInterrupt();
    if (active & SIGNAL_FACET) handleFacetInterrupt();
    if (active & SIGNAL_CONSOLE) {
        while (readBoardRegister(CONSOLE_BASE, CONSOLE_STATUS) & 1) {
            uint8_t byte = (uint8_t)readBoardRegister(CONSOLE_BASE, CONSOLE_RECEIVE);
            typeAtTerminal(&consoleTerminal, &byte, 1);
        }
    }
}

void switchPower(uint32_t action) {
    writeBoardRegister(KEYSTONE_BASE, KEYSTONE_POWER, action == X51PowerRestart ? KEYSTONE_RESTART : KEYSTONE_POWER_OFF);
    for (;;) {}
}

void initializeBoard(void) {
    PhysicalAddress start, end;
    if (ONE_MEMORY && videoMemoryPart(0, &start, &end)) addPictureMemory(start, end);
    webMessage = allocatePage();
    soundSamples = allocatePages(orderForBytes(X51_LONGEST_SOUND));
    frameBuffers = allocatePage();
    clipboardBlock = allocatePages(orderForBytes(SATCHEL_BLOCK_BYTES));
    facetRun = allocatePage();
    radioBlock = allocatePage();
    if (!webMessage || !soundSamples || !frameBuffers || !clipboardBlock || !facetRun || !radioBlock) panic("no memory for the devices");
    writeBoardRegister(CHIME_BASE, CHIME_SAMPLES_ADDRESS, boardAddress(soundSamples));
    writeBoardRegister(SATCHEL_BASE, SATCHEL_BLOCK_ADDRESS, boardAddress(clipboardBlock));
    writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_TRANSMIT_ADDRESS, boardAddress(frameBuffers));
    writeBoardRegister(ANTENNA_BASE, ANTENNA_BLOCK_ADDRESS, boardAddress(radioBlock));
    writeBoardRegister(CAUSEWAY_BASE, CAUSEWAY_RECEIVE_ADDRESS, boardAddress(frameBuffers + FRAME_BYTES));
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_MESSAGE_ADDRESS, boardAddress(webMessage));
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_INTERRUPT_ENABLE, 1);
    writeBoardRegister(VAULT_BASE, VAULT_STATUS, VAULT_STATUS_FINISHED | VAULT_STATUS_FAILED);
    writeBoardRegister(VAULT_BASE, VAULT_INTERRUPT_ENABLE, 1);
    writeBoardRegister(CONSOLE_BASE, CONSOLE_INTERRUPT_ENABLE, 1);
    writeBoardRegister(TOUCH_BASE, TOUCH_INTERRUPT_ENABLE, 1);
    writeBoardRegister(PRISM_BASE, PRISM_INTERRUPT_ENABLE, PRISM_CAUSE_FRAME_START | PRISM_CAUSE_APART_DONE);
    writeBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_ENABLED, SIGNAL_CONSOLE | SIGNAL_STORAGE | SIGNAL_DISPLAY | SIGNAL_INPUT | SIGNAL_PORTHOLE | SIGNAL_ETHERNET | SIGNAL_FACET);
    prepareMessages();
    startMessages();
}
