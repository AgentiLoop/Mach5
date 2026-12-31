// The computer's part that draws in space, for a program of X51: Facet, or the GPU of the Raspberry Pi 5 or of Apple's M1.
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "CardHost.h"
#include "Facet.h"

CardHost facet;
uint32_t facetAim;
static int facetFile = -1;
static uint32_t facetShare;

int presentationFacet(void) {
    return cardHost == &facet && facet.memory && !facet.isDirect ? facetFile : -1;
}

static int openFacet(void) {
    facetFile = open("/dev/facet", O_RDWR | O_CLOEXEC);
    if (facetFile < 0) return openGpu(&facet) || openAgx(&facet);
    facet.memory = x51CreateShare(FACET_LONGEST_WORK, X51ShareMain, &facetShare);
    if (facet.memory) return 1;
    close(facetFile);
    return 0;
}

static void forgetHere(void *memory, size_t byteCount) { x51ForgetMemory(memory, byteCount); }

static uint32_t overShare;
static uint8_t *makeOver(size_t byteCount) {
    if (facet.over) x51UnmapShare(facet.over);
    overShare = 0;
    facet.over = byteCount <= UINT32_MAX ? x51CreateShare((uint32_t)byteCount, X51ShareVideo, &overShare) : NULL;
    if (!facet.over) overShare = 0;
    return facet.over;
}

static int runFacet(uint32_t byteCount, uint32_t commandBytes) {
    FacetWork work = { facetShare, byteCount, commandBytes, 0, facet.aim ? facetAim : 0, facet.showsLater != 0, overShare };
    return write(facetFile, &work, sizeof work) == sizeof work && !work.failed;
}
static int awaitFacet(void) { return runFacet(1, 0); }

// By way of other memory, as a copy over a part of itself is only right on some computers.
#define LEAST_MOVED 200000              // pixels; fewer are moved sooner here than somebody else is asked
static int moveRows(void *pixels, uint32_t bytesPerRow, int width, int height, int rows) {
    static uint32_t aside, asideBytes;
    static void *memory;
    int away = rows < 0 ? -rows : rows, count = height - away;
    uint32_t row = ((uint32_t)width * 4 + 127) & ~127u, byteCount = row * (uint32_t)(count > 0 ? count : 0);
    size_t offset = (size_t)((uint8_t *)pixels - facet.aim);
    if (!facet.aim || (uint8_t *)pixels < facet.aim || offset + (size_t)bytesPerRow * (size_t)height > facet.aimBytes) return 0;
    if (count <= 0 || (int64_t)width * count < LEAST_MOVED || width > INT16_MAX || height > INT16_MAX) return 0;
    if (byteCount > asideBytes) {
        if (memory) x51UnmapShare(memory);
        memory = x51CreateShare(byteCount, X51ShareVideo, &aside);
        asideBytes = memory ? byteCount : 0;
        if (!memory) return 0;
    }
    struct X51DrawCommand list[2];
    memset(list, 0, sizeof list);
    for (int index = 0; index < 2; index++) {
        struct X51DrawCommand *one = &list[index];
        one->operation = X51DrawCopy;
        one->destinationWidth = one->sourceWidth = one->clipWidth = (int16_t)width;
        one->destinationHeight = one->sourceHeight = (int16_t)count;
        one->clipHeight = (int16_t)height;
        one->opacity = 255;
    }
    list[0].sourceShare = list[1].destinationShare = facetAim;
    list[0].sourceByteOffset = list[1].destinationByteOffset = (uint32_t)offset;
    list[0].sourceBytesPerRow = list[1].destinationBytesPerRow = bytesPerRow;
    list[0].destinationShare = list[1].sourceShare = aside;
    list[0].destinationBytesPerRow = list[1].sourceBytesPerRow = row;
    list[0].sourceY = (int16_t)(rows > 0 ? away : 0);
    list[1].destinationY = (int16_t)(rows > 0 ? 0 : away);
    return x51Draw(list, 2) >= 0;
}

void useFacet(void) {
    facet = (CardHost){ .size = FACET_LONGEST_WORK, .open = openFacet, .run = runFacet, .forget = forgetHere, .canCount = 1, .awaitCanvas = awaitFacet, .makeOver = makeOver };
    DIR *devices = opendir("/dev");
    for (struct dirent *one; devices && (one = readdir(devices));) if (strcmp(one->d_name, "agx0") == 0) facet.moveRows = moveRows;       // there the kernel has the GPU draw such lists
    if (devices) closedir(devices);
    if (!getenv("X51_NO_FACET")) cardHost = &facet;
}
