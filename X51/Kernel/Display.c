// The display: who may use it, what is on it, and that programs draw only in what is theirs. The
// board does the showing and the drawing.
#include "Kernel.h"

static Process *displayOwner;
static Share *partsShare, *leavingParts;    // what is shown above it, likewise
static Share *shownShare, *leavingShare;     // leaving: shown until the monitor has begun with the other
typedef struct { Share *destination, *source; } UsedShares;
// Of each processor, which draws one at a time. commands: where the board reads them; shares: those of each command, or NULL.
static struct { struct X51DrawCommand *commands; UsedShares *shares; } drawLists[PROCESSOR_LIMIT];
static const char drawing;                  // whoever waits for a list to be done
static struct X51PointerImage *pointerImage;
#define DRAW_LIST_ORDER 6u
_Static_assert(X51_LONGEST_DRAW_LIST * sizeof(struct X51DrawCommand) <= PAGE_SIZE << DRAW_LIST_ORDER, "the list has room");

static void keepShown(Share *share) {           // which is held
    if (shownShare) releaseShare(shownShare);
    if (leavingShare) releaseShare(leavingShare);
    shownShare = share;
    leavingShare = NULL;
    if (partsShare) releaseShare(partsShare);
    if (leavingParts) releaseShare(leavingParts);
    partsShare = leavingParts = NULL;
}
static void showShare(Share *share, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t sizeNumber) {
    if (share) {
        holdShare(share);       // what is on the glass stays in memory
        showPicture(share->physicalStart + byteOffset, bytesPerRow, sizeNumber);
    } else {
        hidePicture();
    }
    keepShown(share);
}

#define FLIP_PATIENCE 40u       // milliseconds: a monitor that is just sent another size takes none
static void awaitFlip(void) {
    for (uint32_t tries = 0; (leavingShare || leavingParts) && pictureIsLeaving() && tries < FLIP_PATIENCE; tries++) sleepOn(&displayOwner, 1, readTimeBase() + ticksFromMilliseconds(1));
    if (leavingShare) releaseShare(leavingShare);
    if (leavingParts) releaseShare(leavingParts);
    leavingShare = leavingParts = NULL;
}

// What is on the glass is not changed while a list is drawn in it, which brings that there too.
static void waitForGlass(void) { while (shownShare && shownShare->isDrawnIn) sleepOn(&drawing, 0, 0); }

void releaseDisplay(Process *process) {
    if (displayOwner != process) return;
    waitForGlass();
    showShare(NULL, 0, 0, 0);
    hidePointer();
    displayOwner = NULL;
}

int controlDisplay(uint32_t operation, UserAddress argument) {
    int status;
    struct X51DisplaySizes sizes;
    memset(&sizes, 0, sizeof sizes);
    uint32_t shown = readDisplaySizes(&sizes);
    if (sizes.count == 0) return -X51ErrorDevice;
    switch (operation) {
    case X51DisplayGetInformation: {
        struct X51DisplayInformation information = { sizes.sizes[shown].width, sizes.sizes[shown].height, 60, sizes.sizes[shown].scale };
#ifdef APPLE_SILICON
        uint32_t left, top;
        readMainPart(&information, &left, &top);
#endif
        return copyToUser(argument, &information, sizeof information);
    }
    case X51DisplayIsStretched: return pictureIsStretched();
#ifdef APPLE_SILICON
    case X51DisplayHasSecond: return canShowWide();
    case X51DisplaySecondState: return secondMonitorState();
    case X51DisplayGetBrightness: return readBrightness();
#endif
    case X51DisplayGetSizes: return copyToUser(argument, &sizes, sizeof sizes);
    case X51DisplayWaitForFrame:
        if (argument & X51_DISPLAY_SINCE && (frameCount() & 0x7FFFFFFF) != (argument & 0x7FFFFFFF)) return (int)(frameCount() & 0x7FFFFFFF);
        status = sleepOn(&displayOwner, 1, nextFrameTime());
        return status < 0 ? status : (int)(frameCount() & 0x7FFFFFFF);
    case X51DisplayClaim:
        if (displayOwner && displayOwner != currentProcess) return -X51ErrorNotPermitted;
        displayOwner = currentProcess;
        return 0;
    default: break;
    }
    waitForGlass();
    if (displayOwner != currentProcess) return -X51ErrorNotPermitted;
    switch (operation) {
    case X51DisplayAwaitFlip:
        awaitFlip();
        return pictureCanFlip();
    case X51DisplayFlipLayers:
    case X51DisplayFlip:
    case X51DisplayShow: {
        struct X51DisplayLayers layers = { .count = 0 };
        status = copyFromUser(&layers, argument, operation == X51DisplayFlipLayers ? sizeof layers : sizeof layers.ground);
        if (status < 0) return status;
        const struct X51DisplaySurface surface = layers.ground;
        Share *share = findShare(surface.share);
        uint32_t number = 0;
        while (number < sizes.count && (sizes.sizes[number].width != surface.width || sizes.sizes[number].height != surface.height || sizes.sizes[number].scale != surface.scale)) number++;
        if (number == sizes.count || !share || share->kind != X51ShareVideo || surface.bytesPerRow < surface.width * 4 || surface.bytesPerRow > 65536 || surface.byteOffset > share->byteCount
            || surface.bytesPerRow * surface.height > share->byteCount - surface.byteOffset) return -X51ErrorInvalid;
        if (share->isDrawnIn) { sleepOn(&drawing, 0, 0); return controlDisplay(operation, argument); }
        DisplayPart parts[X51_DISPLAY_PARTS];
        Share *above = layers.count ? findShare(layers.share) : NULL;
        if (layers.count > X51_DISPLAY_PARTS || (layers.count && (!above || above->kind != X51ShareVideo || layers.bytesPerRow > 65536))) return -X51ErrorInvalid;
        for (uint32_t index = 0; index < layers.count; index++) {
            uint32_t offset = layers.parts[index].byteOffset, wide = layers.parts[index].width, high = layers.parts[index].height, x = layers.parts[index].x, y = layers.parts[index].y;
            if (!wide || !high || x >= surface.width || wide > surface.width - x || y >= surface.height || high > surface.height - y || offset & 3 || wide * 4 > layers.bytesPerRow || offset > above->byteCount
                || (uint64_t)layers.bytesPerRow * (high - 1) + wide * 4 > above->byteCount - offset) return -X51ErrorInvalid;
            parts[index] = (DisplayPart){ x, y, wide, high, (uint32_t)above->physicalStart + offset, layers.bytesPerRow };
        }
        if (operation != X51DisplayShow) {
            if (number != shown || !shownShare || !pictureCanFlip()) return -X51ErrorNotSupported;
            holdShare(share);
            if (above) holdShare(above);
            awaitFlip();
            if (!flipPicture(share->physicalStart + surface.byteOffset, surface.bytesPerRow, parts, layers.count)) {
                releaseShare(share);
                if (above) releaseShare(above);
                return -X51ErrorNotSupported;
            }
            leavingShare = shownShare;
            shownShare = share;
            leavingParts = partsShare;
            partsShare = above;
            return 0;
        }
        showShare(share, surface.byteOffset, surface.bytesPerRow, number);
        return 0;
    }
#ifdef APPLE_SILICON
    case X51DisplaySetBrightness: return argument > 100 ? -X51ErrorInvalid : setBrightness((uint32_t)argument);
    case X51DisplayShowWide: {
        struct X51DisplayWide wide;
        status = copyFromUser(&wide, argument, sizeof wide);
        if (status < 0) return status;
        const struct X51DisplaySurface ground = wide.ground;
        Share *share = findShare(ground.share);
        if (!share || share->kind != X51ShareVideo || wide.mainPart > 1 || ground.scale < 1 || ground.scale > 2 || ground.width > 16384 || ground.height > 16384 || ground.bytesPerRow < ground.width * 4 || ground.bytesPerRow > 65536 || ground.byteOffset > share->byteCount
            || (uint64_t)ground.bytesPerRow * ground.height > share->byteCount - ground.byteOffset) return -X51ErrorInvalid;
        for (int index = 0; index < 2; index++) {
            uint32_t width = wide.parts[index].width, height = wide.parts[index].height;
            if (!width || !height || width > ground.width || wide.parts[index].x > ground.width - width || height > ground.height || wide.parts[index].y > ground.height - height) return -X51ErrorInvalid;
        }
        if (share->isDrawnIn) { sleepOn(&drawing, 0, 0); return controlDisplay(operation, argument); }
        holdShare(share);
        if (!showWidePicture(share->physicalStart + ground.byteOffset, ground.bytesPerRow, &wide)) { releaseShare(share); return -X51ErrorNotSupported; }
        keepShown(share);
        return 0;
    }
#endif
    case X51DisplaySetPointerImage:
        status = copyFromUser(pointerImage, argument, sizeof *pointerImage);
        if (status < 0) return status;
        if (pointerImage->size != 32 && pointerImage->size != 64) return -X51ErrorInvalid;
        pointerImage->hotSpotX &= 63;
        pointerImage->hotSpotY &= 63;
        showPointer(pointerImage);
        return 0;
    case X51DisplayMovePointer:
        movePointer((uint32_t)argument >> 16, (uint32_t)argument & 0xFFFF);
        return 0;
    default: return -X51ErrorInvalid;
    }
}

static int32_t rowsOfSurface(uint32_t shareIdentifier, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t *address, Share **share) {
    const AddressSpace *space = currentProcess->addressSpace;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        const Region *region = &space->regions[index];
        if (region->kind != RegionShared || region->share->identifier != shareIdentifier) continue;
        if (bytesPerRow == 0 || (byteOffset & 3) || byteOffset > region->share->byteCount) return -1;
        *share = region->share;
        *address = addressForBoard(region->share->physicalStart) + byteOffset;
        uint32_t rows = (region->share->byteCount - byteOffset) / bytesPerRow;
        return rows > 32767 ? 32767 : (int32_t)rows;
    }
    return -1;
}

int32_t surfaceRows(uint32_t shareIdentifier, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t *address) {
    Share *share;
    return rowsOfSurface(shareIdentifier, byteOffset, bytesPerRow, address, &share);
}

static int prepareDrawCommand(struct X51DrawCommand *command, UsedShares *shares) {
    uint32_t address = 0, rowPixels = command->destinationBytesPerRow / 4;
    int32_t rows = rowsOfSurface(command->destinationShare, command->destinationByteOffset, command->destinationBytesPerRow, &address, &shares->destination);
    shares->source = NULL;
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
    rows = rowsOfSurface(command->sourceShare, command->sourceByteOffset, command->sourceBytesPerRow, &address, &shares->source);
    if (rows < 0) return -X51ErrorInvalid;
    command->sourceShare = address;
    if (operation != X51DrawScaleBlend) { command->sourceWidth = command->destinationWidth; command->sourceHeight = command->destinationHeight; }
    uint32_t pixelBytes = operation == X51DrawTintCoverage ? 1 : 4;
    if (command->sourceX < 0 || command->sourceY < 0 || command->sourceWidth < 0 || command->sourceHeight < 0
        || (uint32_t)(command->sourceX + command->sourceWidth) * pixelBytes > command->sourceBytesPerRow
        || command->sourceY + command->sourceHeight > rows) return -X51ErrorInvalid;
    return 0;
}

// A list is drawn at once: nobody else draws in what it draws in or takes from, or takes from what it draws in. So it begins when
// it can have all its shares. Those that have to wait keep their number, and later ones let them go first: where both want
// the same share, and everywhere once one has waited for long, as it may want others too.
typedef struct Waiter { uint32_t number; const Share *share; uint64_t patienceEnds; struct Waiter *next; } Waiter;
static Waiter *firstWaiter;
static uint32_t nextWaiterNumber = 1;
#define PATIENCE_MILLISECONDS 10u

static int isWantedBefore(const Share *share, uint32_t number, uint64_t now) {
    for (const Waiter *waiter = firstWaiter; waiter; waiter = waiter->next) if (waiter->number < number && (waiter->share == share || waiter->patienceEnds < now)) return 1;
    return 0;
}

// One of them that the list has to wait for, or NULL.
static Share *findBusyShare(const UsedShares *shares, uint32_t commandCount, uint32_t number) {
    uint64_t now = readTimeBase();
    for (uint32_t index = 0; index < commandCount; index++) {
        Share *destination = shares[index].destination, *source = shares[index].source;
        if (destination->isDrawnIn || destination->readerCount || (firstWaiter && isWantedBefore(destination, number, now))) return destination;
        if (source && (source->isDrawnIn || (firstWaiter && isWantedBefore(source, number, now)))) return source;
    }
    return NULL;
}

// They stay as long, even if another thread of the program gives them up.
static void useShares(const UsedShares *shares, uint32_t commandCount) {
    for (uint32_t index = 0; index < commandCount; index++) {
        Share *destination = shares[index].destination, *source = shares[index].source;
        holdShare(destination);
        destination->isDrawnIn = 1;
        if (source) { holdShare(source); source->readerCount++; }
    }
}

static void leaveShares(const UsedShares *shares, uint32_t commandCount) {
    for (uint32_t index = 0; index < commandCount; index++) {
        Share *destination = shares[index].destination, *source = shares[index].source;
        destination->isDrawnIn = 0;
        releaseShare(destination);
        if (source) { source->readerCount--; releaseShare(source); }
    }
    wakeSleepers(&drawing);
}

static UsedShares *sleepersShares;      // of the thread that sleeps until its list is drawn; there is one at a time
static int isAsleep;

#ifdef APPLE_SILICON
static Share *takenShare;
void takeDisplay(void) {
    while (isAsleep || (shownShare && shownShare->isDrawnIn)) sleepOn(&drawing, 0, 0);
    isAsleep = 1;
    takenShare = shownShare;
    if (takenShare) { holdShare(takenShare); takenShare->isDrawnIn = 1; }
}
void leaveDisplay(void) {
    isAsleep = 0;
    if (takenShare) { takenShare->isDrawnIn = 0; releaseShare(takenShare); }
    wakeSleepers(&drawing);
}
#endif

int drawCommands(UserAddress address, uint32_t commandCount) {
    if (commandCount == 0) return 0;
    if (commandCount > X51_LONGEST_DRAW_LIST) return -X51ErrorInvalid;
    Waiter waiter = { .number = 0 };
    for (;;) {
        // From the start after every wait: it may go on another processor, and shares may have come and gone.
        struct X51DrawCommand *commands = drawLists[processorNumber()].commands;
        UsedShares *shares = drawLists[processorNumber()].shares;
        int status = copyFromUser(commands, address, commandCount * sizeof *commands);
        for (uint32_t index = 0; index < commandCount && status == 0; index++) status = prepareDrawCommand(&commands[index], &shares[index]);
        if (status < 0) {
            if (waiter.number) wakeSleepers(&drawing);      // others may have let it go first
            return status;
        }
        Share *busy = findBusyShare(shares, commandCount, waiter.number ? waiter.number : nextWaiterNumber);
        if (busy) {
            holdShare(busy);
            if (!waiter.number) { waiter.number = nextWaiterNumber++; waiter.patienceEnds = readTimeBase() + ticksFromMilliseconds(PATIENCE_MILLISECONDS); }
            waiter.share = busy;
            waiter.next = firstWaiter;
            firstWaiter = &waiter;
            sleepOn(&drawing, 0, 0);
            Waiter **link = &firstWaiter;
            while (*link != &waiter) link = &(*link)->next;
            *link = waiter.next;
            releaseShare(busy);
            continue;
        }
#ifdef APPLE_SILICON
        if (isAsleep) { sleepOn(&drawing, 0, 0); continue; }        // the graphics chip draws one list after the other, and all of them
#endif
        useShares(shares, commandCount);
        if (!isAsleep) { // meanwhile others may use this processor's list
            isAsleep = 1;
            memcpy(sleepersShares, shares, commandCount * sizeof *shares);
            runDrawListAsleep(commands, commandCount);
#ifdef APPLE_SILICON
            isAsleep = 0;               // before the others are woken
#endif
            leaveShares(sleepersShares, commandCount);
#ifndef APPLE_SILICON
            isAsleep = 0;
#endif
            return 0;
        }
        runDrawList(commands, commandCount);
        leaveShares(shares, commandCount);
        return 0;
    }
}

// A surface with a page to a row, filled with nothing.
void clearVideoMemory(PhysicalAddress physical, uint32_t pages) {
    struct X51DrawCommand *drawList = drawLists[processorNumber()].commands;
    memset(drawList, 0, sizeof *drawList);
    drawList->operation = X51DrawFill;
    drawList->destinationBytesPerRow = PAGE_SIZE;
    drawList->destinationWidth = drawList->clipWidth = PAGE_SIZE / 4;
    drawList->opacity = 255;
    for (uint32_t done = 0, count; done < pages; done += count) {
        count = pages - done < 16384 ? pages - done : 16384;        // a height has 16 bits
        drawList->destinationShare = addressForBoard(physical + (PhysicalAddress)done * PAGE_SIZE);
        drawList->destinationHeight = drawList->clipHeight = (int16_t)count;
        runDrawList(drawList, 1);
    }
}

void frameHasStarted(void) { wakeSleepers(&displayOwner); }

void initializeDisplay(void) {
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) {
        drawLists[number].commands = allocatePages(DRAW_LIST_ORDER);
        drawLists[number].shares = allocatePages(orderForBytes(X51_LONGEST_DRAW_LIST * sizeof(UsedShares)));
        if (!drawLists[number].commands || !drawLists[number].shares) panic("no memory for the display");
    }
    pointerImage = allocatePages(orderForBytes(sizeof *pointerImage));
    sleepersShares = allocatePages(orderForBytes(X51_LONGEST_DRAW_LIST * sizeof(UsedShares)));
    if (!pointerImage || !sleepersShares) panic("no memory for the display");
}
