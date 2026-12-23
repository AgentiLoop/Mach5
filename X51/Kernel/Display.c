// The display: who may use it, what is on it, and that programs draw only in what is theirs. The
// board does the showing and the drawing.
#include "Kernel.h"

static Process *displayOwner;
static Share *shownShare;
static struct X51DrawCommand *drawList;     // where the board reads commands
static struct X51PointerImage *pointerImage;
#define DRAW_LIST_ORDER 6u
_Static_assert(X51_LONGEST_DRAW_LIST * sizeof(struct X51DrawCommand) <= PAGE_SIZE << DRAW_LIST_ORDER, "the list has room");

static void showShare(Share *share, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t sizeNumber) {
    if (share) {
        holdShare(share);       // what is on the glass stays in memory
        showPicture(share->physicalStart + byteOffset, bytesPerRow, sizeNumber);
    } else {
        hidePicture();
    }
    if (shownShare) releaseShare(shownShare);
    shownShare = share;
}

void releaseDisplay(Process *process) {
    if (displayOwner != process) return;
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
        return copyToUser(argument, &information, sizeof information);
    }
    case X51DisplayGetSizes: return copyToUser(argument, &sizes, sizeof sizes);
    case X51DisplayWaitForFrame:
        status = sleepOn(&displayOwner, 1, nextFrameTime());
        return status < 0 ? status : (int)(frameCount() & 0x7FFFFFFF);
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
        uint32_t number = 0;
        while (number < sizes.count && (sizes.sizes[number].width != surface.width || sizes.sizes[number].height != surface.height)) number++;
        if (number == sizes.count || !share || share->kind != X51ShareVideo || surface.bytesPerRow < surface.width * 4 || surface.bytesPerRow > 65536 || surface.byteOffset > share->byteCount
            || surface.bytesPerRow * surface.height > share->byteCount - surface.byteOffset) return -X51ErrorInvalid;
        showShare(share, surface.byteOffset, surface.bytesPerRow, number);
        return 0;
    }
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

int32_t surfaceRows(uint32_t shareIdentifier, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t *address) {
    const AddressSpace *space = currentProcess->addressSpace;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        const Region *region = &space->regions[index];
        if (region->kind != RegionShared || region->share->identifier != shareIdentifier) continue;
        if (bytesPerRow == 0 || (byteOffset & 3) || byteOffset > region->share->byteCount) return -1;
        *address = (uint32_t)region->share->physicalStart + byteOffset;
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

int drawCommands(UserAddress address, uint32_t commandCount) {
    if (commandCount == 0) return 0;
    if (commandCount > X51_LONGEST_DRAW_LIST) return -X51ErrorInvalid;
    int status = copyFromUser(drawList, address, commandCount * sizeof *drawList);
    for (uint32_t index = 0; index < commandCount && status == 0; index++) status = prepareDrawCommand(&drawList[index]);
    if (status < 0) return status;
    runDrawList(drawList, commandCount);
    return 0;
}

// A surface with a page to a row, filled with nothing.
void clearVideoMemory(PhysicalAddress physical, uint32_t pages) {
    memset(drawList, 0, sizeof *drawList);
    drawList->operation = X51DrawFill;
    drawList->destinationShare = (uint32_t)physical;
    drawList->destinationBytesPerRow = PAGE_SIZE;
    drawList->destinationWidth = drawList->clipWidth = PAGE_SIZE / 4;
    drawList->destinationHeight = drawList->clipHeight = (int16_t)pages;    // at most 96 MB: 24576
    drawList->opacity = 255;
    runDrawList(drawList, 1);
}

void frameHasStarted(void) { wakeSleepers(&displayOwner); }

void initializeDisplay(void) {
    drawList = allocatePages(DRAW_LIST_ORDER);
    pointerImage = allocatePages(orderForBytes(sizeof *pointerImage));
    if (!drawList || !pointerImage) panic("no memory for the display");
}
