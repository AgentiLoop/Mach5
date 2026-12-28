// Physical memory: a buddy allocator over pages, and small pieces cut from pages. A computer may have more memory far
// behind the first: those pages are for programs, and are in lists of their own.
#include "Kernel.h"

#define LARGEST_ORDER 12u
#define NOT_FREE 0xFF

typedef struct FreeRun { struct FreeRun *next, *previous; } FreeRun;
typedef struct { uint16_t holdCount; uint8_t freeOrder; } PageRecord;

extern uint8_t kernelImageEnd[];
uint64_t memorySize;
static PageRecord *pageRecords;
static uint32_t pageCount, freePages, firstMorePage;        // pages from firstMorePage on are of the second kind
static FreeRun freeRuns[2][LARGEST_ORDER + 1];

static uint32_t pageNumber(const void *page) { return (uint32_t)(physicalAddress(page) / PAGE_SIZE); }
static void *pageAt(uint32_t number) { return kernelAddress((PhysicalAddress)number * PAGE_SIZE); }

static void addFreeRun(uint32_t number, uint32_t order) {
    FreeRun *run = pageAt(number), *list = &freeRuns[number >= firstMorePage][order];
    run->next = list->next; run->previous = list;
    list->next->previous = run; list->next = run;
    pageRecords[number].freeOrder = (uint8_t)order;
}

static void removeFreeRun(uint32_t number) {
    FreeRun *run = pageAt(number);
    run->previous->next = run->next; run->next->previous = run->previous;
    pageRecords[number].freeOrder = NOT_FREE;
}

static void freeRun(uint32_t number, uint32_t order) {
    freePages += 1u << order;
    while (order < LARGEST_ORDER) {
        uint32_t buddy = number ^ (1u << order);
        if (buddy >= pageCount || pageRecords[buddy].freeOrder != order) break;
        removeFreeRun(buddy);
        number &= ~(1u << order);
        order++;
    }
    addFreeRun(number, order);
}

// Gives back pages in a row as the largest runs they are made of.
static void freePagesInRow(uint32_t number, uint32_t count) {
    while (count) {
        uint32_t order = 0;
        while (order < LARGEST_ORDER && !(number & 1u << order) && 2u << order <= count) order++;
        freeRun(number, order);
        number += 1u << order;
        count -= 1u << order;
    }
}

void initializeMemory(void) {
    memorySize = mainMemorySize();
    if (memorySize > KERNEL_REACHES) memorySize = KERNEL_REACHES;
    PhysicalAddress more;
    uint64_t moreBytes = moreMemorySize(&more);
    uint32_t firstCount = (uint32_t)(memorySize / PAGE_SIZE);
    firstMorePage = moreBytes ? (uint32_t)(more / PAGE_SIZE) : firstCount;
    pageCount = moreBytes ? firstMorePage + (uint32_t)(moreBytes / PAGE_SIZE) : firstCount;
    pageRecords = (PageRecord *)kernelImageEnd;
    size_t recordBytes = ROUND_UP_TO_PAGE(pageCount * sizeof(PageRecord));
    for (uint32_t number = 0; number < pageCount; number++) { pageRecords[number].holdCount = 1; pageRecords[number].freeOrder = NOT_FREE; }
    for (uint32_t order = 0; order <= LARGEST_ORDER; order++) for (int kind = 0; kind < 2; kind++) freeRuns[kind][order].next = freeRuns[kind][order].previous = &freeRuns[kind][order];
    // In large runs: a free page that is not the first of one is never written to.
    uint32_t firstFree = pageNumber(kernelImageEnd + recordBytes);
    for (uint32_t number = firstFree; number < firstCount; number++) pageRecords[number].holdCount = 0;
    freePagesInRow(firstFree, firstCount - firstFree);
    for (uint32_t number = firstMorePage; number < pageCount; number++) pageRecords[number].holdCount = 0;
    freePagesInRow(firstMorePage, pageCount - firstMorePage);
    memorySize += moreBytes;
}

uint32_t freePageCount(void) { return freePages; }

// 2^order pages in a row with whatever is in them.
static void *takePagesOf(uint32_t order, int kind) {
    FreeRun *runs = freeRuns[kind];
    uint32_t available = order;
    while (available <= LARGEST_ORDER && runs[available].next == &runs[available]) available++;
    if (available > LARGEST_ORDER) return NULL;
    uint32_t number = pageNumber(runs[available].next);
    removeFreeRun(number);
    while (available > order) { available--; addFreeRun(number + (1u << available), available); }
    freePages -= 1u << order;
    pageRecords[number].holdCount = 1;
    return pageAt(number);
}

static void *takePages(uint32_t order) { return takePagesOf(order, 0); }
// For programs: from what only they have, as long as there is some.
static void *takeProgramPages(uint32_t order) {
    void *pages = takePagesOf(order, 1);
    return pages ? pages : takePagesOf(order, 0);
}

static void *clearPages(void *pages, uint32_t count) {
    if (pages) clearMemory(pages, count * PAGE_SIZE);
    return pages;
}

void *allocatePages(uint32_t order) { return clearPages(takePages(order), 1u << order); }

static void *takePageRow(uint32_t count, void *(*take)(uint32_t order)) {
    uint32_t order = orderForBytes(count * PAGE_SIZE);
    void *pages = take(order);
    if (pages) freePagesInRow(pageNumber(pages) + count, (1u << order) - count); // what was not asked for
    return clearPages(pages, count);
}

void *allocatePageRow(uint32_t count) { return takePageRow(count, takePages); }
void *allocateProgramPageRow(uint32_t count) { return takePageRow(count, takeProgramPages); }
void *allocateProgramPage(void) { return clearPages(takeProgramPages(0), 1); }

void releasePageRow(void *pages, uint32_t count) {
    uint32_t number = pageNumber(pages);
    if (pageRecords[number].holdCount != 1) panic("pages %p released twice", (void *)physicalAddress(pages));
    pageRecords[number].holdCount = 0;
    freePagesInRow(number, count);
}

void *allocatePage(void) { return allocatePages(0); }
void holdPage(void *page) { pageRecords[pageNumber(page)].holdCount++; }
uint32_t pageHoldCount(void *page) { return pageRecords[pageNumber(page)].holdCount; }

void releasePages(void *pages, uint32_t order) {
    uint32_t number = pageNumber(pages);
    if (pageRecords[number].holdCount == 0) panic("page %p released twice", (void *)physicalAddress(pages));
    if (--pageRecords[number].holdCount == 0) freeRun(number, order);
}
void releasePage(void *page) { releasePages(page, 0); }

uint32_t orderForBytes(uint32_t byteCount) {
    uint32_t order = 0;
    while ((PAGE_SIZE << order) < byteCount) order++;
    return order;
}

// Pieces of 32 ... 2048 bytes; each size keeps a list of free ones.
typedef struct FreePiece { struct FreePiece *next; } FreePiece;
static FreePiece *freePieces[7];

static uint32_t sizeClass(size_t byteCount) {
    uint32_t class = 0;
    while ((32u << class) < byteCount) class++;
    return class;
}

void *kernelAllocate(size_t byteCount) {
    if (byteCount > 2048) return allocatePageRow((uint32_t)(ROUND_UP_TO_PAGE(byteCount) / PAGE_SIZE));
    uint32_t class = sizeClass(byteCount), pieceSize = 32u << class;
    if (!freePieces[class]) {
        uint8_t *page = allocatePage();
        if (!page) return NULL;
        for (uint32_t offset = 0; offset < PAGE_SIZE; offset += pieceSize) {
            FreePiece *piece = (FreePiece *)(page + offset);
            piece->next = freePieces[class];
            freePieces[class] = piece;
        }
    }
    FreePiece *piece = freePieces[class];
    freePieces[class] = piece->next;
    return memset(piece, 0, pieceSize);
}

void kernelRelease(void *memory, size_t byteCount) {
    if (byteCount > 2048) { releasePageRow(memory, (uint32_t)(ROUND_UP_TO_PAGE(byteCount) / PAGE_SIZE)); return; }
    uint32_t class = sizeClass(byteCount);
    FreePiece *piece = memory;
    piece->next = freePieces[class];
    freePieces[class] = piece;
}
