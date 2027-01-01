// Each program's view of memory. The kernel keeps a two-level table for every address space,
// of entries the processor's Processor.h defines; Translation.c lets the processor see them.
#include "Kernel.h"

static Share *allShares;
static uint32_t nextShareIdentifier = 1;

AddressSpace *createAddressSpace(void) {
    AddressSpace *space = kernelAllocate(sizeof *space);
    if (space && prepareTranslation(space) < 0) { kernelRelease(space, sizeof *space); return NULL; }
    return space;
}

static PhysicalAddress *entryFor(AddressSpace *space, UserAddress address, int makesTable) {
    uintptr_t page = address / PAGE_SIZE;
    PhysicalAddress **table = &space->tables[page / ENTRIES_PER_TABLE];
    if (!*table) {
        if (!makesTable || !(*table = allocatePage())) return NULL;
        tableAdded(space, page / ENTRIES_PER_TABLE);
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
            *entry = tableEntry(region->share->physicalStart + offset, ENTRY_PRESENT | ENTRY_WRITABLE | ENTRY_SHARED);
        } else {
            void *page = allocateProgramPage();
            if (!page) return NULL;
            space->privatePageCount++;
            *entry = tableEntry(physicalAddress(page), ENTRY_PRESENT | ENTRY_WRITABLE);
        }
    } else if (forWriting && !(*entry & ENTRY_WRITABLE)) {
        if (!(*entry & ENTRY_COPY_ON_WRITE)) return NULL;
        void *page = kernelAddress(entryPage(*entry));
        if (pageHoldCount(page) > 1) {
            void *copy = allocateProgramPage();
            if (!copy) return NULL;
            memcpy(copy, page, PAGE_SIZE);
            releasePage(page);
            page = copy;
        }
        *entry = 0;     // forgotten before it leads elsewhere
        forgetTranslation(space, address);
        *entry = tableEntry(physicalAddress(page), ENTRY_PRESENT | ENTRY_WRITABLE);
    }
    return entry;
}

void *pageForAddress(AddressSpace *space, UserAddress address, int forWriting) {
    PhysicalAddress *entry = preparePage(space, address, forWriting);
    return entry && !(*entry & ENTRY_SHARED) ? kernelAddress(entryPage(*entry)) : NULL;
}

int handlePageFault(AddressSpace *space, UserAddress address, int isWrite) {
    PhysicalAddress *entry = preparePage(space, address, isWrite);
    if (!entry) return -X51ErrorBadAddress;
    installTranslation(space, address, *entry);
    return 0;
}

int replaceLostPage(AddressSpace *space, UserAddress address) {
    if (!space->losesPages || address < USER_IMAGE_START || address >= USER_ADDRESS_LIMIT) return 0;
    PhysicalAddress *entry = entryFor(space, address, 1);
    void *page = entry && !(*entry & ENTRY_PRESENT) ? allocateProgramPage() : NULL;
    if (!page) return 0;
    space->privatePageCount++;
    *entry = tableEntry(physicalAddress(page), ENTRY_PRESENT | ENTRY_WRITABLE);
    installTranslation(space, address, *entry);
    return 1;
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
        tableAdded(copy, tableIndex);
        for (uint32_t index = 0; index < ENTRIES_PER_TABLE; index++) {
            PhysicalAddress entry = table[index];
            if (!(entry & ENTRY_PRESENT)) continue;
            if (!(entry & ENTRY_SHARED)) {
                if (entry & ENTRY_WRITABLE) table[index] = entry = tableEntry(entryPage(entry), ENTRY_PRESENT | ENTRY_COPY_ON_WRITE);
                holdPage(kernelAddress(entryPage(entry)));
            }
            newTable[index] = entry;
        }
    }
    // Every page the original could write is read-only now: start its translations afresh.
    forgetTranslations(original);
    if (ranOut) { destroyAddressSpace(copy); return NULL; }
    return copy;
}

void holdShare(Share *share) { share->holdCount++; }

void releaseShare(Share *share) {
    if (--share->holdCount) return;
    Share **link = &allShares;
    while (*link != share) link = &(*link)->next;
    *link = share->next;
    if (share->kind == X51ShareMain || ONE_MEMORY) releasePageRow(kernelAddress(share->physicalStart), share->byteCount / PAGE_SIZE);
    kernelRelease(share, sizeof *share);
}

void destroyAddressSpace(AddressSpace *space) {
    discardTranslation(space);
    for (uint32_t tableIndex = 0; tableIndex < TABLE_COUNT; tableIndex++) {
        PhysicalAddress *table = space->tables[tableIndex];
        if (!table) continue;
        for (uint32_t index = 0; index < ENTRIES_PER_TABLE; index++) {
            if ((table[index] & (ENTRY_PRESENT | ENTRY_SHARED)) == ENTRY_PRESENT) releasePage(kernelAddress(entryPage(table[index])));
        }
        releasePage(table);
    }
    for (uint32_t index = 0; index < REGION_LIMIT; index++) if (space->regions[index].kind == RegionShared) releaseShare(space->regions[index].share);
    kernelRelease(space, sizeof *space);
}

static void releaseUserPages(AddressSpace *space, UserAddress address, UserAddress end) {
    for (; address < end; address += PAGE_SIZE) {
        PhysicalAddress *entry = entryFor(space, address, 0);
        if (!entry || !(*entry & ENTRY_PRESENT)) continue;
        void *page = kernelAddress(entryPage(*entry));
        *entry = 0;
        forgetTranslation(space, address);
        releasePage(page);
        space->privatePageCount--;
    }
}

// The pages that are wholly in there; the heap stays as long as it is.
int forgetMemory(AddressSpace *space, UserAddress address, uintptr_t byteCount) {
    if (address < space->heapStart || address > space->heapEnd || byteCount > space->heapEnd - address) return -X51ErrorBadAddress;
    releaseUserPages(space, ROUND_UP_TO_PAGE(address), (address + byteCount) & ~PAGE_MASK);
    return 0;
}

int growHeap(AddressSpace *space, intptr_t difference, UserAddress *oldEnd) {
    *oldEnd = space->heapEnd;
    UserAddress newEnd = space->heapEnd + (uintptr_t)difference;
    if (difference == 0) return 0;
    if (difference > 0 ? newEnd < space->heapEnd || newEnd > USER_SHARE_START : newEnd > space->heapEnd || newEnd < space->heapStart) return -X51ErrorOutOfMemory;
    if (difference > 0 && (uintptr_t)difference / PAGE_SIZE > freeProgramPageCount()) return -X51ErrorOutOfMemory;
    Region *heap = NULL;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        if (space->regions[index].kind == RegionPrivate && space->regions[index].start == space->heapStart) heap = &space->regions[index];
    }
    if (!heap) return -X51ErrorOutOfMemory;
    if (difference < 0 && currentProcess->threadCount > 1) space->losesPages = 1;
    releaseUserPages(space, ROUND_UP_TO_PAGE(newEnd), heap->end);
    heap->end = ROUND_UP_TO_PAGE(newEnd);
    if (heap->end == heap->start) heap->end = heap->start + PAGE_SIZE;
    space->heapEnd = newEnd;
    return 0;
}

// The first gap between what is above the heap that is long enough; 0: there is none.
static UserAddress findRoom(AddressSpace *space, uintptr_t byteCount) {
    UserAddress start = USER_SHARE_START;
    while (byteCount <= USER_SHARE_END - start) {
        UserAddress end = start + byteCount, blockedUntil = 0;
        for (uint32_t index = 0; index < REGION_LIMIT; index++) {
            Region *region = &space->regions[index];
            if (region->kind != RegionFree && region->start < end && start < region->end && region->end > blockedUntil) blockedUntil = region->end;
        }
        if (!blockedUntil) return start;
        start = blockedUntil;
    }
    return 0;
}

int mapMemory(AddressSpace *space, uintptr_t byteCount, UserAddress *result) {
    if (byteCount == 0 || byteCount > USER_SHARE_END - USER_SHARE_START) return -X51ErrorInvalid;
    byteCount = ROUND_UP_TO_PAGE(byteCount);
    UserAddress start = byteCount / PAGE_SIZE > freeProgramPageCount() ? 0 : findRoom(space, byteCount);
    if (!start) return -X51ErrorOutOfMemory;
    int status = addRegion(space, RegionPrivate, start, start + byteCount, NULL);
    if (status < 0) return status;
    if (space->losesPages) releaseUserPages(space, start, start + byteCount);       // what replaceLostPage put there
    *result = start;
    return 0;
}

int unmapMemory(AddressSpace *space, UserAddress address) {
    Region *region = address >= USER_SHARE_START && address < USER_SHARE_END ? regionFor(space, address) : NULL;
    if (!region || region->kind != RegionPrivate || region->start != address) return -X51ErrorInvalid;
    if (currentProcess->threadCount > 1) space->losesPages = 1;
    region->kind = RegionFree;
    releaseUserPages(space, region->start, region->end);
    return 0;
}

// Where pictures have a memory of their own. Only shares are in it, so what they leave between them is what is free.

uint32_t usedVideoBytes(void) {
    uint32_t used = 0;
    for (Share *share = allShares; share; share = share->next) if (share->kind == X51ShareVideo) used += share->byteCount;
    return used;
}

uint32_t videoMemorySize(void) {
    PhysicalAddress start, end;
    uint32_t size = 0;
    for (uint32_t index = 0; videoMemoryPart(index, &start, &end); index++) size += (uint32_t)(end - start);
    return size;
}

// The first gap that is long enough; 0: there is none.
static PhysicalAddress findVideoMemoryIn(PhysicalAddress start, PhysicalAddress limit, uint32_t byteCount) {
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
static PhysicalAddress findVideoMemory(uint32_t byteCount) {
    PhysicalAddress start, end, found = 0;
    for (uint32_t index = 0; !found && videoMemoryPart(index, &start, &end); index++) found = findVideoMemoryIn(start, end, byteCount);
    return found;
}

#define LARGEST_SHARE (256u << 20)     // one picture for two displays of 3840 x 2160 points, two pixels to a point, is 253 MB
int createShare(uint32_t byteCount, uint32_t kind, Share **result) {
    if (byteCount == 0 || byteCount > LARGEST_SHARE || kind > X51ShareVideo) return -X51ErrorInvalid;
    Share *share = kernelAllocate(sizeof *share);
    if (!share) return -X51ErrorOutOfMemory;
    share->byteCount = (uint32_t)ROUND_UP_TO_PAGE(byteCount);
    share->creator = currentProcess->identifier;
    share->kind = kind;
#ifdef APPLE_SILICON
    share->byteCount = (share->byteCount + 0x3FFF) & ~0x3FFFu;      // whole pages of the graphics chip's, which may be shown any of them
#endif
    uint32_t pages = share->byteCount / PAGE_SIZE;
    if (kind == X51ShareVideo) {
        share->physicalStart = ONE_MEMORY ? allocatePictureMemory(pages) : findVideoMemory(share->byteCount);
    } else {
        void *memory = allocateProgramPageRow(pages);
        if (memory) share->physicalStart = physicalAddress(memory);
    }
    if (!share->physicalStart) { kernelRelease(share, sizeof *share); return -X51ErrorOutOfMemory; }
    share->next = allShares;
    allShares = share;
    // Others may be in the kernel while it is cleared: the memory is taken, but nobody finds the share before it has its number.
    if (kind == X51ShareVideo) clearVideoMemory(share->physicalStart, pages);
    share->identifier = nextShareIdentifier++;
    *result = share;
    return 0;
}

Share *findShare(uint32_t identifier) {
    Share *share = identifier ? allShares : NULL;
    while (share && share->identifier != identifier) share = share->next;
    return share;
}

void *holdShareAt(const void *memory, uint32_t byteCount) {
    Region *region = currentProcess->addressSpace ? regionFor(currentProcess->addressSpace, (UserAddress)memory) : NULL;
#ifdef APPLE_SILICON        // windows as well
    if (!region || region->kind != RegionShared || region->start != (UserAddress)memory || byteCount > region->share->byteCount) return NULL;
#else
    if (!region || region->kind != RegionShared || region->start != (UserAddress)memory || region->share->kind != X51ShareMain || byteCount > region->share->byteCount) return NULL;
#endif
    holdShare(region->share);
    return kernelAddress(region->share->physicalStart);
}
void releaseShareAt(void *held) {
    Share *share = allShares;
    while (share && share->physicalStart != physicalAddress(held)) share = share->next;
    if (share) releaseShare(share);
}

int mapShare(AddressSpace *space, Share *share, UserAddress *result) {
    UserAddress start = findRoom(space, share->byteCount);
    if (!start) return -X51ErrorOutOfMemory;
    int status = addRegion(space, RegionShared, start, start + share->byteCount, share);
    if (status < 0) return status;
    if (space->losesPages) releaseUserPages(space, start, start + share->byteCount);    // what replaceLostPage put there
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
    if (currentProcess->threadCount > 1) space->losesPages = 1;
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
