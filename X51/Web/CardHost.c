// The computer's part that draws in space, for a program of X51: Facet, or the GPU of the Raspberry Pi 5 or of Apple's M1.
#include <fcntl.h>
#include <stdlib.h>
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

void useFacet(void) {
    facet = (CardHost){ .size = FACET_LONGEST_WORK, .open = openFacet, .run = runFacet, .forget = forgetHere, .canCount = 1, .awaitCanvas = awaitFacet, .makeOver = makeOver };
    if (!getenv("X51_NO_FACET")) cardHost = &facet;
}
