// Each program's view of memory. The kernel keeps a two-level table for every address space;
// what the processor itself looks at (Translation.c) is filled from them as addresses miss.
#include "Kernel.h"

// Entries of the kernel's tables: a physical page and these.
#define ENTRY_PRESENT       ((uintptr_t)1)
#define ENTRY_WRITABLE      ((uintptr_t)2)
#define ENTRY_COPY_ON_WRITE ((uintptr_t)4)
#define ENTRY_SHARED        ((uintptr_t)8)  // the page belongs to a Share

static Share *allShares;
static uint32_t nextShareIdentifier = 1;

AddressSpace *createAddressSpace(void) {
    AddressSpace *space = kernelAllocate(sizeof *space);
    if (space) space->identifier = takeSpaceIdentifier();
    return space;
}

static PhysicalAddress *entryFor(AddressSpace *space, UserAddress address, int makesTable) {
    uintptr_t page = address / PAGE_SIZE;
    PhysicalAddress **table = &space->tables[page / ENTRIES_PER_TABLE];
    if (!*table) {
        if (!makesTable || !(*table = allocatePage())) return NULL;
    }
    return &(*table)[page % ENTRIES_PER_TABLE];
}

static Region *regionFor(AddressSpace *space, UserAddress address) {
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        Region *region = &space->regions[index];
        if (region->kind != RegionFree && address >= region->start && address < region->end) return region;
    }
    return NULL;
}

int addRegion(AddressSpace *space, RegionKind kind, UserAddress start, UserAddress end, Share *share) {
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        if (space->regions[index].kind != RegionFree) continue;
        space->regions[index] = (Region){ kind, start, end, share };
        return 0;
    }
    return -X51ErrorOutOfMemory;
}

// Sees to it that there is a page at the address; its entry, or NULL.
static PhysicalAddress *preparePage(AddressSpace *space, UserAddress address, int forWriting) {
    if (address >= USER_ADDRESS_LIMIT) return NULL;
    PhysicalAddress *entry = entryFor(space, address, 0);
    if (!entry || !(*entry & ENTRY_PRESENT)) {
        Region *region = regionFor(space, address);
        if (!region) return NULL;
        entry = entryFor(space, address, 1);
        if (!entry) return NULL;
        if (region->kind == RegionShared) {
            uintptr_t offset = (address & ~PAGE_MASK) - region->start;
            *entry = (region->share->physicalStart + offset) | ENTRY_PRESENT | ENTRY_WRITABLE | ENTRY_SHARED;
        } else {
            void *page = allocatePage();
            if (!page) return NULL;
            space->privatePageCount++;
            *entry = physicalAddress(page) | ENTRY_PRESENT | ENTRY_WRITABLE;
        }
    } else if (forWriting && !(*entry & ENTRY_WRITABLE)) {
        if (!(*entry & ENTRY_COPY_ON_WRITE)) return NULL;
        void *page = kernelAddress(*entry & ~PAGE_MASK);
        if (pageHoldCount(page) > 1) {
            void *copy = allocatePage();
            if (!copy) return NULL;
            memcpy(copy, page, PAGE_SIZE);
            releasePage(page);
            page = copy;
        }
        *entry = physicalAddress(page) | ENTRY_PRESENT | ENTRY_WRITABLE;
        forgetTranslation(space, address);
    }
    return entry;
}

void *pageForAddress(AddressSpace *space, UserAddress address, int forWriting) {
    PhysicalAddress *entry = preparePage(space, address, forWriting);
    return entry && !(*entry & ENTRY_SHARED) ? kernelAddress(*entry & ~PAGE_MASK) : NULL;
}

int handlePageFault(AddressSpace *space, UserAddress address, int isWrite) {
    PhysicalAddress *entry = preparePage(space, address, isWrite);
    if (!entry) return -X51ErrorBadAddress;
    installTranslation(space, address, *entry & ~PAGE_MASK, (*entry & ENTRY_WRITABLE) != 0);
    return 0;
}

AddressSpace *copyAddressSpace(AddressSpace *original) {
    AddressSpace *copy = createAddressSpace();
    if (!copy) return NULL;
    memcpy(copy->regions, original->regions, sizeof copy->regions);
    copy->heapStart = original->heapStart; copy->heapEnd = original->heapEnd;
    copy->privatePageCount = original->privatePageCount;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) if (copy->regions[index].kind == RegionShared) holdShare(copy->regions[index].share);
    int ranOut = 0;
    for (uint32_t tableIndex = 0; tableIndex < TABLE_COUNT && !ranOut; tableIndex++) {
        PhysicalAddress *table = original->tables[tableIndex];
        if (!table) continue;
        PhysicalAddress *newTable = copy->tables[tableIndex] = allocatePage();
        if (!newTable) { ranOut = 1; break; }
        for (uint32_t index = 0; index < ENTRIES_PER_TABLE; index++) {
            PhysicalAddress entry = table[index];
            if (!(entry & ENTRY_PRESENT)) continue;
            if (!(entry & ENTRY_SHARED)) {
                if (entry & ENTRY_WRITABLE) table[index] = entry = (entry & ~ENTRY_WRITABLE) | ENTRY_COPY_ON_WRITE;
                holdPage(kernelAddress(entry & ~PAGE_MASK));
            }
            newTable[index] = entry;
        }
    }
    // Every page the original could write is read-only now: start its translations afresh.
    original->identifier = takeSpaceIdentifier();
    if (currentProcess && currentProcess->addressSpace == original) useAddressSpace(original);
    if (ranOut) { destroyAddressSpace(copy); return NULL; }
    return copy;
}

void holdShare(Share *share) { share->holdCount++; }

void releaseShare(Share *share) {
    if (--share->holdCount) return;
    Share **link = &allShares;
    while (*link != share) link = &(*link)->next;
    *link = share->next;
    if (share->kind == X51ShareMain) releasePageRow(kernelAddress(share->physicalStart), share->byteCount / PAGE_SIZE);
    kernelRelease(share, sizeof *share);
}

void destroyAddressSpace(AddressSpace *space) {
    for (uint32_t tableIndex = 0; tableIndex < TABLE_COUNT; tableIndex++) {
        PhysicalAddress *table = space->tables[tableIndex];
        if (!table) continue;
        for (uint32_t index = 0; index < ENTRIES_PER_TABLE; index++) {
            if ((table[index] & (ENTRY_PRESENT | ENTRY_SHARED)) == ENTRY_PRESENT) releasePage(kernelAddress(table[index] & ~PAGE_MASK));
        }
        releasePage(table);
    }
    for (uint32_t index = 0; index < REGION_LIMIT; index++) if (space->regions[index].kind == RegionShared) releaseShare(space->regions[index].share);
    kernelRelease(space, sizeof *space);
}

int growHeap(AddressSpace *space, intptr_t difference, UserAddress *oldEnd) {
    *oldEnd = space->heapEnd;
    UserAddress newEnd = space->heapEnd + (uintptr_t)difference;
    if (difference == 0) return 0;
    if (difference > 0 ? newEnd < space->heapEnd || newEnd > USER_SHARE_START : newEnd > space->heapEnd || newEnd < space->heapStart) return -X51ErrorOutOfMemory;
    if (difference > 0 && (uintptr_t)difference / PAGE_SIZE > freePageCount()) return -X51ErrorOutOfMemory;
    Region *heap = NULL;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        if (space->regions[index].kind == RegionPrivate && space->regions[index].start == space->heapStart) heap = &space->regions[index];
    }
    if (!heap) return -X51ErrorOutOfMemory;
    for (UserAddress address = ROUND_UP_TO_PAGE(newEnd); address < heap->end; address += PAGE_SIZE) {
        PhysicalAddress *entry = entryFor(space, address, 0);
        if (!entry || !(*entry & ENTRY_PRESENT)) continue;
        releasePage(kernelAddress(*entry & ~PAGE_MASK));
        *entry = 0;
        space->privatePageCount--;
        forgetTranslation(space, address);
    }
    heap->end = ROUND_UP_TO_PAGE(newEnd);
    if (heap->end == heap->start) heap->end = heap->start + PAGE_SIZE;
    space->heapEnd = newEnd;
    return 0;
}

// Only shares are in video memory, so what they leave between them is what is free.

uint32_t usedVideoBytes(void) {
    uint32_t used = 0;
    for (Share *share = allShares; share; share = share->next) if (share->kind == X51ShareVideo) used += share->byteCount;
    return used;
}

// The first gap that is long enough; 0: there is none.
static PhysicalAddress findVideoMemory(uint32_t byteCount) {
    PhysicalAddress start = readBoardRegister(PRISM_BASE, PRISM_MEMORY_ADDRESS), limit = start + readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE);
    while (byteCount <= limit - start) {
        PhysicalAddress blockedUntil = 0;
        for (Share *share = allShares; share; share = share->next) {
            PhysicalAddress end = share->physicalStart + share->byteCount;
            if (share->kind == X51ShareVideo && share->physicalStart < start + byteCount && start < end && end > blockedUntil) blockedUntil = end;
        }
        if (!blockedUntil) return start;
        start = blockedUntil;
    }
    return 0;
}

int createShare(uint32_t byteCount, uint32_t kind, Share **result) {
    if (byteCount == 0 || byteCount > 96u << 20 || kind > X51ShareVideo) return -X51ErrorInvalid;
    Share *share = kernelAllocate(sizeof *share);
    if (!share) return -X51ErrorOutOfMemory;
    share->byteCount = (uint32_t)ROUND_UP_TO_PAGE(byteCount);
    share->creator = currentProcess->identifier;
    share->kind = kind;
    uint32_t pages = share->byteCount / PAGE_SIZE;
    if (kind == X51ShareVideo) {
        share->physicalStart = findVideoMemory(share->byteCount);
        if (share->physicalStart) clearVideoMemory(share->physicalStart, pages);
    } else {
        void *memory = allocatePageRow(pages);
        if (memory) share->physicalStart = physicalAddress(memory);
    }
    if (!share->physicalStart) { kernelRelease(share, sizeof *share); return -X51ErrorOutOfMemory; }
    share->identifier = nextShareIdentifier++;
    share->next = allShares;
    allShares = share;
    *result = share;
    return 0;
}

Share *findShare(uint32_t identifier) {
    Share *share = allShares;
    while (share && share->identifier != identifier) share = share->next;
    return share;
}

int mapShare(AddressSpace *space, Share *share, UserAddress *result) {
    UserAddress start = USER_SHARE_START;
    for (;;) { // the first gap that is long enough
        UserAddress end = start + share->byteCount, blockedUntil = 0;
        if (end > USER_SHARE_END) return -X51ErrorOutOfMemory;
        for (uint32_t index = 0; index < REGION_LIMIT; index++) {
            Region *region = &space->regions[index];
            if (region->kind == RegionShared && region->start < end && start < region->end && region->end > blockedUntil) blockedUntil = region->end;
        }
        if (!blockedUntil) break;
        start = blockedUntil;
    }
    int status = addRegion(space, RegionShared, start, start + share->byteCount, share);
    if (status < 0) return status;
    holdShare(share);
    *result = start;
    return 0;
}

int unmapShare(AddressSpace *space, UserAddress address) {
    Region *region = regionFor(space, address);
    if (!region || region->kind != RegionShared || region->start != address) return -X51ErrorInvalid;
    for (UserAddress page = region->start; page < region->end; page += PAGE_SIZE) {
        PhysicalAddress *entry = entryFor(space, page, 0);
        if (!entry || !(*entry & ENTRY_PRESENT)) continue;
        *entry = 0;
        forgetTranslation(space, page);
    }
    Share *share = region->share;
    region->kind = RegionFree;
    releaseShare(share);
    return 0;
}

// MARK: - Programs' memory, from the kernel

int prepareUserMemory(UserAddress address, uint32_t byteCount, int forWriting) {
    if (byteCount == 0) return 0;
    if (address + byteCount < address || address + byteCount > USER_ADDRESS_LIMIT) return -X51ErrorBadAddress;
    for (UserAddress page = address & ~PAGE_MASK; page < address + byteCount; page += PAGE_SIZE) {
        if (!preparePage(currentProcess->addressSpace, page, forWriting)) return -X51ErrorBadAddress;
    }
    return 0;
}

int copyToUser(UserAddress address, const void *source, uint32_t byteCount) {
    int status = prepareUserMemory(address, byteCount, 1);
    if (status == 0) memcpy((void *)address, source, byteCount);
    return status;
}

int copyFromUser(void *destination, UserAddress address, uint32_t byteCount) {
    int status = prepareUserMemory(address, byteCount, 0);
    if (status == 0) memcpy(destination, (const void *)address, byteCount);
    return status;
}

int copyTextFromUser(char *destination, UserAddress address, uint32_t capacity) {
    for (uint32_t length = 0; length < capacity; length++) {
        UserAddress position = address + length;
        if (length == 0 || (position & PAGE_MASK) == 0) {
            int status = prepareUserMemory(position, 1, 0);
            if (status < 0) return status;
        }
        if (!(destination[length] = *(const char *)position)) return (int)length;
    }
    return -X51ErrorNameTooLong;
}
