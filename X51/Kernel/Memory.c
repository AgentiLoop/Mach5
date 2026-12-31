// Physical memory: a buddy allocator over pages, and small pieces cut from pages. A computer may have more memory far
// behind the first: those pages are for programs, and are in lists of their own.
//
// With ONE_MEMORY pictures are between the two, from the lowest page on. The border to the programs' pages is where the
// board says until one side is full: then programs move it down, and pictures go on above it.
#include "Kernel.h"

#define LARGEST_ORDER 12u
#define NOT_FREE 0xFF
#define BLOCK_PAGES (1u << LARGEST_ORDER)
#define BLOCKS_LEFT 6u          // of 16 MB, that programs leave for pictures: one of the largest, so that the desktop can still be used
#define PICTURE_LIMIT ((uint32_t)(PICTURES_END / PAGE_SIZE))

typedef struct FreeRun { struct FreeRun *next, *previous; } FreeRun;
typedef struct { uint16_t holdCount; uint8_t freeOrder; } PageRecord;
enum { KernelPages, PicturePages, ProgramPages, PAGE_KINDS };

extern uint8_t kernelImageEnd[];
uint64_t memorySize;
static PageRecord *pageRecords;
static uint32_t pageCount, freePages[PAGE_KINDS], firstPicturePage, firstMorePage;     // where the second and the third kind begin
static uint32_t endPicturePage;     // where the second ends: there may be a gap before the third
static FreeRun freeRuns[PAGE_KINDS][LARGEST_ORDER + 1];

static uint32_t pageNumber(const void *page) { return (uint32_t)((physicalAddress(page) - MEMORY_START) / PAGE_SIZE); }
static void *pageAt(uint32_t number) { return kernelAddress(MEMORY_START + (PhysicalAddress)number * PAGE_SIZE); }

static int kindOf(uint32_t number) { return number >= firstMorePage ? ProgramPages : number >= firstPicturePage ? PicturePages : KernelPages; }

static void addFreeRun(uint32_t number, uint32_t order) {
    FreeRun *run = pageAt(number), *list = &freeRuns[kindOf(number)][order];
    freePages[kindOf(number)] += 1u << order;
    run->next = list->next; run->previous = list;
    list->next->previous = run; list->next = run;
    pageRecords[number].freeOrder = (uint8_t)order;
}

static void removeFreeRun(uint32_t number) {
    FreeRun *run = pageAt(number);
    freePages[kindOf(number)] -= 1u << pageRecords[number].freeOrder;
    run->previous->next = run->next; run->next->previous = run->previous;
    pageRecords[number].freeOrder = NOT_FREE;
}

static void freeRun(uint32_t number, uint32_t order) {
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
    firstMorePage = moreBytes || ONE_MEMORY ? (uint32_t)((more - MEMORY_START) / PAGE_SIZE) : firstCount;
    firstPicturePage = ONE_MEMORY ? firstCount : firstMorePage;
    pageCount = firstMorePage + (uint32_t)(moreBytes / PAGE_SIZE);
    pageRecords = (PageRecord *)kernelImageEnd;
    size_t recordBytes = ROUND_UP_TO_PAGE(pageCount * sizeof(PageRecord));
    for (uint32_t number = 0; number < pageCount; number++) { pageRecords[number].holdCount = 1; pageRecords[number].freeOrder = NOT_FREE; }
    for (uint32_t order = 0; order <= LARGEST_ORDER; order++) for (int kind = 0; kind < PAGE_KINDS; kind++) freeRuns[kind][order].next = freeRuns[kind][order].previous = &freeRuns[kind][order];
    // In large runs: a free page that is not the first of one is never written to.
    uint32_t firstFree = pageNumber(kernelImageEnd + recordBytes);
    for (uint32_t number = firstFree; number < firstCount; number++) pageRecords[number].holdCount = 0;
    freePagesInRow(firstFree, firstCount - firstFree);
    for (uint32_t number = firstMorePage; number < pageCount; number++) pageRecords[number].holdCount = 0;
    freePagesInRow(firstMorePage, pageCount - firstMorePage);
    memorySize += moreBytes;
}

void addPictureMemory(PhysicalAddress start, PhysicalAddress end) {
    uint32_t first = (uint32_t)((start - MEMORY_START) / PAGE_SIZE), count = (uint32_t)((end - start) / PAGE_SIZE);
    for (uint32_t number = first; number < first + count; number++) pageRecords[number].holdCount = 0;
    freePagesInRow(first, count);
    endPicturePage = first + count;
    memorySize += end - start;
}

uint32_t freePageCount(void) { return freePages[KernelPages] + freePages[PicturePages] + freePages[ProgramPages]; }
uint32_t freeProgramPageCount(void) {
    uint32_t left = BLOCKS_LEFT * BLOCK_PAGES;
    return freePageCount() - (freePages[PicturePages] < left ? freePages[PicturePages] : left);
}

// The first of the lowest that are free in a row from `start` on, or 0.
static uint32_t takeLowestRow(uint32_t start, uint32_t limit, uint32_t count) {
    uint32_t end = start;
    while (end < limit && end - start < count) {
        if (pageRecords[end].freeOrder == NOT_FREE) start = ++end;
        else end += 1u << pageRecords[end].freeOrder;
    }
    if (end - start < count) return 0;
    for (uint32_t run = start, pages; run < end; run += pages) { pages = 1u << pageRecords[run].freeOrder; removeFreeRun(run); }
    freePagesInRow(start + count, end - start - count);
    pageRecords[start].holdCount = 1;
    return start;
}

// Whoever's side they are on.
PhysicalAddress allocatePictureMemory(uint32_t count) {
    PhysicalAddress first = takeLowestRow(firstPicturePage, pageCount < PICTURE_LIMIT ? pageCount : PICTURE_LIMIT, count);
    return first ? MEMORY_START + first * PAGE_SIZE : 0;
}

// Programs' own pages are used up: puts the highest block pictures have not used first in its list, on the programs' side
// if it is next to the border. 0: there are only those that are left for pictures.
static int lendBlock(void) {
    const FreeRun *list = &freeRuns[PicturePages][LARGEST_ORDER];
    uint32_t highest = 0, count = 0;
    for (const FreeRun *run = list->next; run != list; run = run->next, count++) if (pageNumber(run) > highest) highest = pageNumber(run);
    if (count <= BLOCKS_LEFT) return 0;
    removeFreeRun(highest);
    if (highest + BLOCK_PAGES == endPicturePage) firstMorePage = endPicturePage = highest;
    addFreeRun(highest, LARGEST_ORDER);
    return 1;
}

// 2^order pages in a row with whatever is in them, out of a run of at most 2^largest.
static void *takePagesOf(uint32_t order, int kind, uint32_t largest) {
    FreeRun *runs = freeRuns[kind];
    uint32_t available = order;
    while (available <= largest && runs[available].next == &runs[available]) available++;
    if (available > largest) return NULL;
    uint32_t number = pageNumber(runs[available].next);
    removeFreeRun(number);
    while (available > order) { available--; addFreeRun(number + (1u << available), available); }
    pageRecords[number].holdCount = 1;
    return pageAt(number);
}

static void *takePages(uint32_t order) { return takePagesOf(order, KernelPages, LARGEST_ORDER); }
// For programs: from what only they have, as long as there is some.
static void *takeProgramPages(uint32_t order) {
    void *pages = takePagesOf(order, ProgramPages, LARGEST_ORDER);
    if (!pages && freePages[PicturePages]) {
        int isLent = lendBlock();
        if (isLent) pages = takePagesOf(order, ProgramPages, LARGEST_ORDER);
        if (!pages) pages = takePagesOf(order, PicturePages, isLent ? LARGEST_ORDER : LARGEST_ORDER - 1);
    }
    return pages ? pages : takePages(order);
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
void *allocateProgramPageRow(uint32_t count) {
    if (count <= BLOCK_PAGES) return takePageRow(count, takeProgramPages);
    uint32_t first = takeLowestRow(firstMorePage, pageCount, count);        // more than the largest block: several beside each other
    if (!first && freePages[PicturePages] >= count + BLOCKS_LEFT * BLOCK_PAGES) first = takeLowestRow(firstPicturePage, endPicturePage, count);
    return first ? clearPages(pageAt(first), count) : NULL;
}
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
