// The board: time, the storage controller, input, the display and the power switch.
#include "Kernel.h"

uint32_t timeBaseHertz;
static uint32_t ticksPerTimerInterrupt;
static uint64_t nextTimerInterrupt;
static uint32_t timerInterruptCount;

#define TIMER_HERTZ 100u
#define TIMER_INTERRUPTS_PER_TURN 2u

uint64_t readTimeBase(void) {
    uint32_t upper, lower, upperAgain;
    // Spelled out: LLVM assembles mftb as an mfspr the 750 does not have.
    do __asm__ volatile(".long 0x7C0D42E6 | %0 << 21; .long 0x7C0C42E6 | %1 << 21; .long 0x7C0D42E6 | %2 << 21" : "=r"(upper), "=r"(lower), "=r"(upperAgain)); while (upper != upperAgain);
    return (uint64_t)upper << 32 | lower;
}

uint64_t ticksFromMilliseconds(uint32_t milliseconds) { return (uint64_t)milliseconds * (timeBaseHertz / 1000); }
uint32_t uptimeMilliseconds(void) { return (uint32_t)(readTimeBase() / (timeBaseHertz / 1000)); }

static void startNextTimerPeriod(void) {
    uint64_t now = readTimeBase();
    nextTimerInterrupt += ticksPerTimerInterrupt;
    if (nextTimerInterrupt <= now) nextTimerInterrupt = now + ticksPerTimerInterrupt;
    __asm__ volatile("mtdec %0" :: "r"((uint32_t)(nextTimerInterrupt - now)));
}

void handleTimerInterrupt(void) {
    startNextTimerPeriod();
    wakeExpiredSleepers(readTimeBase());
    if (++timerInterruptCount % TIMER_INTERRUPTS_PER_TURN == 0) requestReschedule();
}

uint32_t nextRandomNumber(void) {
    static uint32_t state;
    state = (state ^ (uint32_t)readTimeBase()) * 0x9E3779B1u + 0x7F4A7C15u;
    uint32_t mixed = state ^ state >> 15;
    mixed *= 0x85EBCA6Bu;
    return mixed ^ mixed >> 13;
}

// MARK: - Storage

static int vaultIsBusy;
static volatile uint32_t vaultResult;

static int runVaultCommand(uint32_t command, uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    while (vaultIsBusy) sleepOn(&vaultIsBusy, 0, 0);
    vaultIsBusy = 1;
    vaultResult = 0;
    writeBoardRegister(VAULT_BASE, VAULT_BLOCK_NUMBER, firstBlock);
    writeBoardRegister(VAULT_BASE, VAULT_TRANSFER_COUNT, blockCount);
    writeBoardRegister(VAULT_BASE, VAULT_MEMORY_ADDRESS, memory ? physicalAddress(memory) : 0);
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

static int readVaultBlocks(void *context, uint32_t firstBlock, uint32_t blockCount, void *memory) {
    (void)context;
    return runVaultCommand(VAULT_COMMAND_READ, firstBlock, blockCount, memory);
}
static int writeVaultBlocks(void *context, uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    (void)context;
    return runVaultCommand(VAULT_COMMAND_WRITE, firstBlock, blockCount, memory);
}
static int flushVault(void *context) { (void)context; return runVaultCommand(VAULT_COMMAND_FLUSH, 0, 0, NULL); }
static uint32_t wallClockSeconds(void *context) { (void)context; return readBoardRegister(KEYSTONE_BASE, KEYSTONE_WALL_CLOCK); }
static void *allocateForVolume(void *context, size_t byteCount) {
    (void)context;
    return kernelAllocate(byteCount < PAGE_SIZE ? PAGE_SIZE : byteCount); // whole pages lie on block boundaries
}
static void releaseForVolume(void *context, void *memory, size_t byteCount) {
    (void)context;
    kernelRelease(memory, byteCount < PAGE_SIZE ? PAGE_SIZE : byteCount);
}

StrataDevice vaultDevice = { NULL, 0, readVaultBlocks, writeVaultBlocks, flushVault, wallClockSeconds, allocateForVolume, releaseForVolume };

// MARK: - Input

#define INPUT_QUEUE_LENGTH 512u
static struct X51InputEvent inputEvents[INPUT_QUEUE_LENGTH];
static uint32_t inputStart, inputCount;

static void handleTouchInterrupt(void) {
    uint32_t now = uptimeMilliseconds();
    while (readBoardRegister(TOUCH_BASE, TOUCH_EVENT_COUNT)) {
        uint32_t kindAndCode = readBoardRegister(TOUCH_BASE, TOUCH_EVENT_KIND_AND_CODE);
        struct X51InputEvent event = { kindAndCode >> 16, kindAndCode & 0xFFFF, readBoardRegister(TOUCH_BASE, TOUCH_EVENT_VALUE), now };
        writeBoardRegister(TOUCH_BASE, TOUCH_NEXT_EVENT, 1);
        if (inputCount < INPUT_QUEUE_LENGTH) inputEvents[(inputStart + inputCount++) % INPUT_QUEUE_LENGTH] = event;
    }
    notifyStream(inputEvents);
}

int inputIsWaiting(void) { return inputCount != 0; }

int readInputEvents(uint32_t address, uint32_t byteCount, int isNonblocking) {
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

// MARK: - Display

static Process *displayOwner;
static Share *shownShare;
static struct X51DrawCommand *drawList;     // where Prism reads commands
static struct X51PointerImage *pointerImage;
#define DRAW_LIST_ORDER 6u
_Static_assert(X51_LONGEST_DRAW_LIST * sizeof(struct X51DrawCommand) <= PAGE_SIZE << DRAW_LIST_ORDER, "the list has room");

static void readDisplaySizes(struct X51DisplaySizes *result) {
    memset(result, 0, sizeof *result);
    result->count = readBoardRegister(PRISM_BASE, PRISM_SIZE_COUNT);
    if (result->count > X51_DISPLAY_SIZE_LIMIT) result->count = X51_DISPLAY_SIZE_LIMIT;
    for (uint32_t number = 0; number < result->count; number++) {
        uint32_t size = readBoardRegister(PRISM_BASE, PRISM_SIZES + number * 4);
        result->sizes[number].width = size >> 16 & 0x7FFF;
        result->sizes[number].scale = 1 + (size >> 31);
        result->sizes[number].height = size & 0xFFFF;
    }
}

static void showShare(Share *share, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t sizeNumber) {
    if (share) {
        holdShare(share);       // what is on the glass stays in memory
        // Off while the parts change: a frame may start between any two of them.
        if (sizeNumber != readBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER)) writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 0);
        writeBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER, sizeNumber);
        writeBoardRegister(PRISM_BASE, PRISM_BYTES_PER_ROW, bytesPerRow);
        writeBoardRegister(PRISM_BASE, PRISM_FRAME_ADDRESS, share->physicalStart + byteOffset);
    }
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, share != NULL);
    if (shownShare) releaseShare(shownShare);
    shownShare = share;
}

void releaseDisplay(Process *process) {
    if (displayOwner != process) return;
    showShare(NULL, 0, 0, 0);
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 0);
    displayOwner = NULL;
}

int controlDisplay(uint32_t operation, uint32_t argument) {
    int status;
    switch (operation) {
    case X51DisplayGetInformation: {
        struct X51DisplayInformation information = { readBoardRegister(PRISM_BASE, PRISM_WIDTH), readBoardRegister(PRISM_BASE, PRISM_HEIGHT), 60,
                                                      1 + (readBoardRegister(PRISM_BASE, PRISM_SIZES + readBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER) * 4) >> 31) };
        return copyToUser(argument, &information, sizeof information);
    }
    case X51DisplayGetSizes: {
        struct X51DisplaySizes sizes;
        readDisplaySizes(&sizes);
        return copyToUser(argument, &sizes, sizeof sizes);
    }
    case X51DisplayWaitForFrame:
        status = sleepOn(&displayOwner, 1, 0);
        return status < 0 ? status : (int)(readBoardRegister(PRISM_BASE, PRISM_FRAME_COUNT) & 0x7FFFFFFF);
    case X51DisplayClaim:
        if (displayOwner && displayOwner != currentProcess) return -X51ErrorNotPermitted;
        displayOwner = currentProcess;
        return 0;
    default: break;
    }
    if (displayOwner != currentProcess) return -X51ErrorNotPermitted;
    switch (operation) {
    case X51DisplayShow: {
        struct X51DisplaySurface surface;
        status = copyFromUser(&surface, argument, sizeof surface);
        if (status < 0) return status;
        Share *share = findShare(surface.share);
        struct X51DisplaySizes sizes;
        uint32_t number = 0;
        readDisplaySizes(&sizes);
        while (number < sizes.count && (sizes.sizes[number].width != surface.width || sizes.sizes[number].height != surface.height)) number++;
        if (number == sizes.count || !share || share->kind != X51ShareVideo || surface.bytesPerRow < surface.width * 4 || surface.bytesPerRow > 65536 || surface.byteOffset > share->byteCount
            || surface.bytesPerRow * surface.height > share->byteCount - surface.byteOffset) return -X51ErrorInvalid;
        showShare(share, surface.byteOffset, surface.bytesPerRow, number);
        return 0;
    }
    case X51DisplaySetPointerImage:
        status = copyFromUser(pointerImage, argument, sizeof *pointerImage);
        if (status < 0) return status;
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_HOT_SPOT, (pointerImage->hotSpotX & 63) << 16 | (pointerImage->hotSpotY & 63));
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_SIZE, pointerImage->size);
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_IMAGE, physicalAddress(pointerImage->pixels));
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 1);
        return 0;
    case X51DisplayMovePointer:
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_X, argument >> 16);
        writeBoardRegister(PRISM_BASE, PRISM_POINTER_Y, argument & 0xFFFF);
        return 0;
    default: return -X51ErrorInvalid;
    }
}

// How many whole rows of a surface lie inside a share this program has mapped; -1: not its.
static int32_t surfaceRows(uint32_t shareIdentifier, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t *address) {
    const AddressSpace *space = currentProcess->addressSpace;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        const Region *region = &space->regions[index];
        if (region->kind != RegionShared || region->share->identifier != shareIdentifier) continue;
        if (bytesPerRow == 0 || (byteOffset & 3) || byteOffset > region->share->byteCount) return -1;
        *address = region->share->physicalStart + byteOffset;
        uint32_t rows = (region->share->byteCount - byteOffset) / bytesPerRow;
        return rows > 32767 ? 32767 : (int32_t)rows;
    }
    return -1;
}

static int prepareDrawCommand(struct X51DrawCommand *command) {
    uint32_t address = 0, rowPixels = command->destinationBytesPerRow / 4;
    int32_t rows = surfaceRows(command->destinationShare, command->destinationByteOffset, command->destinationBytesPerRow, &address);
    if (rows < 0 || (command->destinationBytesPerRow & 3)) return -X51ErrorInvalid;
    command->destinationShare = address;
    // The clip never reaches outside the surface.
    int32_t left = command->clipX, top = command->clipY, right = left + command->clipWidth, bottom = top + command->clipHeight;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int32_t)rowPixels) right = (int32_t)rowPixels;
    if (bottom > rows) bottom = rows;
    if (left >= right || top >= bottom) { left = top = right = bottom = 0; }
    command->clipX = (int16_t)left; command->clipY = (int16_t)top;
    command->clipWidth = (int16_t)(right - left); command->clipHeight = (int16_t)(bottom - top);

    uint32_t operation = command->operation;
    if (operation < X51DrawFill || operation > X51DrawShadow) return -X51ErrorInvalid;
    if (operation == X51DrawFill || operation == X51DrawGradient || operation == X51DrawShadow) return 0;
    rows = surfaceRows(command->sourceShare, command->sourceByteOffset, command->sourceBytesPerRow, &address);
    if (rows < 0) return -X51ErrorInvalid;
    command->sourceShare = address;
    if (operation != X51DrawScaleBlend) { command->sourceWidth = command->destinationWidth; command->sourceHeight = command->destinationHeight; }
    uint32_t pixelBytes = operation == X51DrawTintCoverage ? 1 : 4;
    if (command->sourceX < 0 || command->sourceY < 0 || command->sourceWidth < 0 || command->sourceHeight < 0
        || (uint32_t)(command->sourceX + command->sourceWidth) * pixelBytes > command->sourceBytesPerRow
        || command->sourceY + command->sourceHeight > rows) return -X51ErrorInvalid;
    return 0;
}

int drawCommands(uint32_t address, uint32_t commandCount) {
    if (commandCount == 0) return 0;
    if (commandCount > X51_LONGEST_DRAW_LIST) return -X51ErrorInvalid;
    int status = copyFromUser(drawList, address, commandCount * sizeof *drawList);
    for (uint32_t index = 0; index < commandCount && status == 0; index++) status = prepareDrawCommand(&drawList[index]);
    if (status < 0) return status;
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_LIST, physicalAddress(drawList));
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_COUNT, commandCount);
    return 0;
}

// Prism does it: a surface with a page to a row, filled with nothing.
void clearVideoMemory(uint32_t physical, uint32_t pages) {
    memset(drawList, 0, sizeof *drawList);
    drawList->operation = X51DrawFill;
    drawList->destinationShare = physical;
    drawList->destinationBytesPerRow = PAGE_SIZE;
    drawList->destinationWidth = drawList->clipWidth = PAGE_SIZE / 4;
    drawList->destinationHeight = drawList->clipHeight = (int16_t)pages;    // at most 96 MB: 24576
    drawList->opacity = 255;
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_LIST, physicalAddress(drawList));
    writeBoardRegister(PRISM_BASE, PRISM_DRAW_COUNT, 1);
}

static void handlePrismInterrupt(void) {
    writeBoardRegister(PRISM_BASE, PRISM_INTERRUPT_CAUSES, PRISM_CAUSE_FRAME_START | PRISM_CAUSE_DRAWING_DONE);
    wakeSleepers(&displayOwner);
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

int readWebView(uint32_t number, uint32_t address, uint32_t byteCount, int isNonblocking) {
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

int writeWebView(uint32_t number, uint32_t address, uint32_t byteCount) {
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

// MARK: - Sound

static void *soundSamples;      // where Chime takes them from, at once

int playSound(uint32_t address, uint32_t byteCount) {
    if (byteCount > X51_LONGEST_SOUND || byteCount % 2) return -X51ErrorInvalid;
    memcpy(soundSamples, (const void *)address, byteCount);
    writeBoardRegister(CHIME_BASE, CHIME_SAMPLE_COUNT, byteCount / 2);
    return (int)byteCount;
}

// MARK: - Interrupts, power, start

void handleDeviceInterrupt(void) {
    uint32_t active = readBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_ACTIVE);
    if (active & SIGNAL_STORAGE) handleVaultInterrupt();
    if (active & SIGNAL_DISPLAY) handlePrismInterrupt();
    if (active & SIGNAL_INPUT) handleTouchInterrupt();
    if (active & SIGNAL_PORTHOLE) handlePortholeInterrupt();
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

void initializeDevices(void) {
    timeBaseHertz = readBoardRegister(KEYSTONE_BASE, KEYSTONE_TIME_BASE_HERTZ);
    ticksPerTimerInterrupt = timeBaseHertz / TIMER_HERTZ;
    nextTimerInterrupt = readTimeBase();
    startNextTimerPeriod();
    vaultDevice.blockCount = readBoardRegister(VAULT_BASE, VAULT_BLOCK_COUNT);
    drawList = allocatePages(DRAW_LIST_ORDER);
    pointerImage = allocatePages(orderForBytes(sizeof *pointerImage));
    webMessage = allocatePage();
    soundSamples = allocatePages(orderForBytes(X51_LONGEST_SOUND));
    if (!drawList || !pointerImage || !webMessage || !soundSamples) panic("no memory for the devices");
    writeBoardRegister(CHIME_BASE, CHIME_SAMPLES_ADDRESS, physicalAddress(soundSamples));
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_MESSAGE_ADDRESS, physicalAddress(webMessage));
    writeBoardRegister(PORTHOLE_BASE, PORTHOLE_INTERRUPT_ENABLE, 1);
    writeBoardRegister(VAULT_BASE, VAULT_STATUS, VAULT_STATUS_FINISHED | VAULT_STATUS_FAILED);
    writeBoardRegister(VAULT_BASE, VAULT_INTERRUPT_ENABLE, 1);
    writeBoardRegister(CONSOLE_BASE, CONSOLE_INTERRUPT_ENABLE, 1);
    writeBoardRegister(TOUCH_BASE, TOUCH_INTERRUPT_ENABLE, 1);
    writeBoardRegister(PRISM_BASE, PRISM_INTERRUPT_ENABLE, PRISM_CAUSE_FRAME_START);
    writeBoardRegister(SIGNAL_ROUTER_BASE, SIGNAL_ENABLED, SIGNAL_CONSOLE | SIGNAL_STORAGE | SIGNAL_DISPLAY | SIGNAL_INPUT | SIGNAL_PORTHOLE);
}
