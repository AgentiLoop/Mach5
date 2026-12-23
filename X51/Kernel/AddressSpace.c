// Each program's view of memory. The kernel keeps a two-level table for every address space;
// the processor's hashed page table is only a cache of them, filled as addresses miss.
#include "Kernel.h"

// Entries of the kernel's tables: a physical page and these.
#define ENTRY_PRESENT       1u
#define ENTRY_WRITABLE      2u
#define ENTRY_COPY_ON_WRITE 4u
#define ENTRY_SHARED        8u  // the page belongs to a Share

typedef struct { uint32_t upper, lower; } HashedEntry;
#define HASHED_TABLE_ORDER 8u   // 1 MiB: 16384 groups of eight
#define HASHED_GROUP_COUNT 16384u
#define HASHED_VALID 0x80000000u

static HashedEntry *hashedTable;
static uint32_t nextIdentifier = 1, nextVictim;
static Share *allShares;
static uint32_t nextShareIdentifier = 1;

static uint32_t segmentIdentifier(uint32_t spaceIdentifier, uint32_t address) {
    return ((spaceIdentifier << 4 | address >> 28) * 0x111u) & 0xFFFFFFu;
}

static void dropTranslation(uint32_t address) { __asm__ volatile("tlbie %0; sync" :: "r"(address) : "memory"); }

void initializeTranslation(void) {
    hashedTable = allocatePages(HASHED_TABLE_ORDER);
    __asm__ volatile("sync; mtsdr1 %0; isync" :: "r"(physicalAddress(hashedTable) | 0xF));
}

static uint32_t takeIdentifier(void) {
    if (nextIdentifier == 1u << 20) {
        // They have all been used: forget every translation and number the living again.
        memset(hashedTable, 0, PAGE_SIZE << HASHED_TABLE_ORDER);
        for (uint32_t page = 0; page < 64; page++) dropTranslation(page * PAGE_SIZE);
        nextIdentifier = 1;
        for (Process *process = allProcesses; process; process = process->nextProcess) {
            if (process->addressSpace) process->addressSpace->identifier = nextIdentifier++;
        }
        if (currentProcess && currentProcess->addressSpace) useAddressSpace(currentProcess->addressSpace);
    }
    return nextIdentifier++;
}

static HashedEntry *groupFor(uint32_t segment, uint32_t address, int isSecondary) {
    uint32_t hash = (segment & 0x7FFFF) ^ (address >> 12 & 0xFFFF);
    if (isSecondary) hash = ~hash;
    return &hashedTable[(hash & (HASHED_GROUP_COUNT - 1)) * 8];
}

static uint32_t upperWord(uint32_t segment, uint32_t address, int isSecondary) {
    return HASHED_VALID | segment << 7 | (uint32_t)isSecondary << 6 | (address >> 22 & 0x3F);
}

static void forgetTranslation(AddressSpace *space, uint32_t address) {
    uint32_t segment = segmentIdentifier(space->identifier, address);
    for (int isSecondary = 0; isSecondary < 2; isSecondary++) {
        HashedEntry *group = groupFor(segment, address, isSecondary);
        uint32_t expected = upperWord(segment, address, isSecondary);
        for (int slot = 0; slot < 8; slot++) if (group[slot].upper == expected) group[slot].upper = 0;
    }
    dropTranslation(address);
}

// Tells the processor about one table entry.
static void installTranslation(AddressSpace *space, uint32_t address, uint32_t entry) {
    uint32_t segment = segmentIdentifier(space->identifier, address);
    uint32_t protection = entry & ENTRY_WRITABLE ? 2 : 3;
    HashedEntry *chosen = NULL;
    int chosenIsSecondary = 0;
    for (int isSecondary = 0; isSecondary < 2 && !chosen; isSecondary++) {
        HashedEntry *group = groupFor(segment, address, isSecondary);
        for (int slot = 0; slot < 8; slot++) {
            if (!(group[slot].upper & HASHED_VALID)) { chosen = &group[slot]; chosenIsSecondary = isSecondary; break; }
        }
    }
    if (!chosen) chosen = &groupFor(segment, address, 0)[nextVictim++ & 7];
    chosen->upper = 0;
    chosen->lower = (entry & ~PAGE_MASK) | 0x180 | 0x10 | protection; // referenced, changed, coherent
    chosen->upper = upperWord(segment, address, chosenIsSecondary);
    __asm__ volatile("sync" ::: "memory");
}

AddressSpace *createAddressSpace(void) {
    AddressSpace *space = kernelAllocate(sizeof *space);
    if (space) space->identifier = takeIdentifier();
    return space;
}

void useAddressSpace(AddressSpace *space) {
    for (uint32_t segment = 0; segment < 12; segment++) {
        uint32_t value = 0x20000000u | segmentIdentifier(space->identifier, segment << 28); // the user key
        __asm__ volatile("mtsrin %0, %1" :: "r"(value), "r"(segment << 28));
    }
    __asm__ volatile("isync");
}

static uint32_t *entryFor(AddressSpace *space, uint32_t address, int makesTable) {
    uint32_t **table = &space->tables[address >> 22];
    if (!*table) {
        if (!makesTable || !(*table = allocatePage())) return NULL;
    }
    return &(*table)[address >> 12 & 1023];
}

static Region *regionFor(AddressSpace *space, uint32_t address) {
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        Region *region = &space->regions[index];
        if (region->kind != RegionFree && address >= region->start && address < region->end) return region;
    }
    return NULL;
}

int addRegion(AddressSpace *space, RegionKind kind, uint32_t start, uint32_t end, Share *share) {
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        if (space->regions[index].kind != RegionFree) continue;
        space->regions[index] = (Region){ kind, start, end, share };
        return 0;
    }
    return -X51ErrorOutOfMemory;
}

// Sees to it that there is a page at the address; its entry, or NULL.
static uint32_t *preparePage(AddressSpace *space, uint32_t address, int forWriting) {
    if (address >= USER_ADDRESS_LIMIT) return NULL;
    uint32_t *entry = entryFor(space, address, 0);
    if (!entry || !(*entry & ENTRY_PRESENT)) {
        Region *region = regionFor(space, address);
        if (!region) return NULL;
        entry = entryFor(space, address, 1);
        if (!entry) return NULL;
        if (region->kind == RegionShared) {
            uint32_t offset = (address & ~PAGE_MASK) - region->start;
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

void *pageForAddress(AddressSpace *space, uint32_t address, int forWriting) {
    uint32_t *entry = preparePage(space, address, forWriting);
    return entry && !(*entry & ENTRY_SHARED) ? kernelAddress(*entry & ~PAGE_MASK) : NULL;
}

int handlePageFault(AddressSpace *space, uint32_t address, int isWrite) {
    uint32_t *entry = preparePage(space, address, isWrite);
    if (!entry) return -X51ErrorBadAddress;
    installTranslation(space, address, *entry);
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
    for (uint32_t tableIndex = 0; tableIndex < 768 && !ranOut; tableIndex++) {
        uint32_t *table = original->tables[tableIndex];
        if (!table) continue;
        uint32_t *newTable = copy->tables[tableIndex] = allocatePage();
        if (!newTable) { ranOut = 1; break; }
        for (uint32_t index = 0; index < 1024; index++) {
            uint32_t entry = table[index];
            if (!(entry & ENTRY_PRESENT)) continue;
            if (!(entry & ENTRY_SHARED)) {
                if (entry & ENTRY_WRITABLE) table[index] = entry = (entry & ~ENTRY_WRITABLE) | ENTRY_COPY_ON_WRITE;
                holdPage(kernelAddress(entry & ~PAGE_MASK));
            }
            newTable[index] = entry;
        }
    }
    // Every page the original could write is read-only now: start its translations afresh.
    original->identifier = takeIdentifier();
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
    for (uint32_t tableIndex = 0; tableIndex < 768; tableIndex++) {
        uint32_t *table = space->tables[tableIndex];
        if (!table) continue;
        for (uint32_t index = 0; index < 1024; index++) {
            if ((table[index] & (ENTRY_PRESENT | ENTRY_SHARED)) == ENTRY_PRESENT) releasePage(kernelAddress(table[index] & ~PAGE_MASK));
        }
        releasePage(table);
    }
    for (uint32_t index = 0; index < REGION_LIMIT; index++) if (space->regions[index].kind == RegionShared) releaseShare(space->regions[index].share);
    kernelRelease(space, sizeof *space);
}

int growHeap(AddressSpace *space, int32_t difference, uint32_t *oldEnd) {
    *oldEnd = space->heapEnd;
    uint32_t newEnd = space->heapEnd + (uint32_t)difference;
    if (difference == 0) return 0;
    if (difference > 0 ? newEnd < space->heapEnd || newEnd > USER_SHARE_START : newEnd > space->heapEnd || newEnd < space->heapStart) return -X51ErrorOutOfMemory;
    if (difference > 0 && (uint32_t)difference / PAGE_SIZE > freePageCount()) return -X51ErrorOutOfMemory;
    Region *heap = NULL;
    for (uint32_t index = 0; index < REGION_LIMIT; index++) {
        if (space->regions[index].kind == RegionPrivate && space->regions[index].start == space->heapStart) heap = &space->regions[index];
    }
    if (!heap) return -X51ErrorOutOfMemory;
    for (uint32_t address = ROUND_UP_TO_PAGE(newEnd); address < heap->end; address += PAGE_SIZE) {
        uint32_t *entry = entryFor(space, address, 0);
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
static uint32_t findVideoMemory(uint32_t byteCount) {
    uint32_t start = readBoardRegister(PRISM_BASE, PRISM_MEMORY_ADDRESS), limit = start + readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE);
    while (byteCount <= limit - start) {
        uint32_t blockedUntil = 0;
        for (Share *share = allShares; share; share = share->next) {
            uint32_t end = share->physicalStart + share->byteCount;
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
    share->byteCount = ROUND_UP_TO_PAGE(byteCount);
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

int mapShare(AddressSpace *space, Share *share, uint32_t *result) {
    uint32_t start = USER_SHARE_START;
    for (;;) { // the first gap that is long enough
        uint32_t end = start + share->byteCount, blockedUntil = 0;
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

int unmapShare(AddressSpace *space, uint32_t address) {
    Region *region = regionFor(space, address);
    if (!region || region->kind != RegionShared || region->start != address) return -X51ErrorInvalid;
    for (uint32_t page = region->start; page < region->end; page += PAGE_SIZE) {
        uint32_t *entry = entryFor(space, page, 0);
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

int prepareUserMemory(uint32_t address, uint32_t byteCount, int forWriting) {
    if (byteCount == 0) return 0;
    if (address + byteCount < address || address + byteCount > USER_ADDRESS_LIMIT) return -X51ErrorBadAddress;
    for (uint32_t page = address & ~PAGE_MASK; page < address + byteCount; page += PAGE_SIZE) {
        if (!preparePage(currentProcess->addressSpace, page, forWriting)) return -X51ErrorBadAddress;
    }
    return 0;
}

int copyToUser(uint32_t address, const void *source, uint32_t byteCount) {
    int status = prepareUserMemory(address, byteCount, 1);
    if (status == 0) memcpy((void *)address, source, byteCount);
    return status;
}

int copyFromUser(void *destination, uint32_t address, uint32_t byteCount) {
    int status = prepareUserMemory(address, byteCount, 0);
    if (status == 0) memcpy(destination, (const void *)address, byteCount);
    return status;
}

int copyTextFromUser(char *destination, uint32_t address, uint32_t capacity) {
    for (uint32_t length = 0; length < capacity; length++) {
        uint32_t position = address + length;
        if (length == 0 || (position & PAGE_MASK) == 0) {
            int status = prepareUserMemory(position, 1, 0);
            if (status < 0) return status;
        }
        if (!(destination[length] = *(const char *)position)) return (int)length;
    }
    return -X51ErrorNameTooLong;
}
