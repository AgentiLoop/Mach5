// Physical memory: a buddy allocator over pages, and small pieces cut from pages.
#include "Kernel.h"

#define LARGEST_ORDER 12u
#define NOT_FREE 0xFF

typedef struct FreeRun { struct FreeRun *next, *previous; } FreeRun;
typedef struct { uint16_t holdCount; uint8_t freeOrder; } PageRecord;

extern uint8_t kernelImageEnd[];
uint32_t memorySize;
static PageRecord *pageRecords;
static uint32_t pageCount, freePages;
static FreeRun freeRuns[LARGEST_ORDER + 1];

static uint32_t pageNumber(const void *page) { return physicalAddress(page) / PAGE_SIZE; }
static void *pageAt(uint32_t number) { return kernelAddress(number * PAGE_SIZE); }

static void addFreeRun(uint32_t number, uint32_t order) {
    FreeRun *run = pageAt(number), *list = &freeRuns[order];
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

void initializeMemory(void) {
    memorySize = readBoardRegister(KEYSTONE_BASE, KEYSTONE_MEMORY_SIZE);
    if (memorySize > 256u << 20) memorySize = 256u << 20; // what the kernel's mapping reaches
    pageCount = memorySize / PAGE_SIZE;
    pageRecords = (PageRecord *)kernelImageEnd;
    uint32_t recordBytes = ROUND_UP_TO_PAGE(pageCount * sizeof(PageRecord));
    for (uint32_t number = 0; number < pageCount; number++) { pageRecords[number].holdCount = 1; pageRecords[number].freeOrder = NOT_FREE; }
    for (uint32_t order = 0; order <= LARGEST_ORDER; order++) freeRuns[order].next = freeRuns[order].previous = &freeRuns[order];
    for (uint32_t number = pageNumber(kernelImageEnd + recordBytes); number < pageCount; number++) {
        pageRecords[number].holdCount = 0;
        freeRun(number, 0);
    }
}

uint32_t freePageCount(void) { return freePages; }

void *allocatePages(uint32_t order) {
    uint32_t available = order;
    while (available <= LARGEST_ORDER && freeRuns[available].next == &freeRuns[available]) available++;
    if (available > LARGEST_ORDER) return NULL;
    uint32_t number = pageNumber(freeRuns[available].next);
    removeFreeRun(number);
    while (available > order) { available--; addFreeRun(number + (1u << available), available); }
    freePages -= 1u << order;
    pageRecords[number].holdCount = 1;
    uint8_t *memory = pageAt(number);
    for (uint32_t offset = 0; offset < PAGE_SIZE << order; offset += 32) __asm__ volatile("dcbz 0, %0" :: "r"(memory + offset) : "memory");
    return memory;
}

void *allocatePage(void) { return allocatePages(0); }
void holdPage(void *page) { pageRecords[pageNumber(page)].holdCount++; }
uint32_t pageHoldCount(void *page) { return pageRecords[pageNumber(page)].holdCount; }

void releasePages(void *pages, uint32_t order) {
    uint32_t number = pageNumber(pages);
    if (pageRecords[number].holdCount == 0) panic("page %x released twice", physicalAddress(pages));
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
    if (byteCount > 2048) return allocatePages(orderForBytes(byteCount));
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
    if (byteCount > 2048) { releasePages(memory, orderForBytes(byteCount)); return; }
    uint32_t class = sizeClass(byteCount);
    FreePiece *piece = memory;
    piece->next = freePieces[class];
    freePieces[class] = piece;
}
