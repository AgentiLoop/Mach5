// The 750's hashed page table: a cache of the kernel's own tables (AddressSpace.c), filled as
// addresses miss. The kernel's own memory is not in it, that is what the four BATs are for; but the
// board's registers are, as there is no BAT left for them. Their entries are never given up.
#include "Kernel.h"

typedef struct { uint32_t upper, lower; } HashedEntry;
#define HASHED_GROUP_COUNT 16384u
#define HASHED_VALID 0x80000000u
#define BOARD_START 0xF0000000u // Mach5Board.h: a page for each device
#define BOARD_PAGE_COUNT 16u

static HashedEntry hashedTable[HASHED_GROUP_COUNT * 8] __attribute__((aligned(1 << 20)));       // it has to begin at a multiple of its size
static uint32_t nextIdentifier = 1, nextVictim;

static uint32_t segmentIdentifier(uint32_t spaceIdentifier, uint32_t address) {
    return ((spaceIdentifier << 4 | address >> 28) * 0x111u) & 0xFFFFFFu;
}

static void dropTranslation(uint32_t address) { __asm__ volatile("tlbie %0; sync" :: "r"(address) : "memory"); }

static HashedEntry *groupFor(uint32_t segment, uint32_t address, int isSecondary) {
    uint32_t hash = (segment & 0x7FFFF) ^ (address >> 12 & 0xFFFF);
    if (isSecondary) hash = ~hash;
    return &hashedTable[(hash & (HASHED_GROUP_COUNT - 1)) * 8];
}

static uint32_t upperWord(uint32_t segment, uint32_t address, int isSecondary) {
    return HASHED_VALID | segment << 7 | (uint32_t)isSecondary << 6 | (address >> 22 & 0x3F);
}

// No program has identifier 0. Only the kernel may use these pages; they are neither cached nor read ahead of time.
static uint32_t boardSegment(void) { return segmentIdentifier(0, BOARD_START); }
static void addBoard(void) {
    for (uint32_t page = 0; page < BOARD_PAGE_COUNT; page++) {
        uint32_t address = BOARD_START + page * PAGE_SIZE;
        HashedEntry *entry = groupFor(boardSegment(), address, 0);      // of an empty table, and each page has a group of its own
        entry->lower = address | 0x180 | 0x28;
        entry->upper = upperWord(boardSegment(), address, 0);
    }
    __asm__ volatile("sync" ::: "memory");
}

// Entry.S comes here first: before this the board cannot be reached.
void kernelMain(void);
void __attribute__((noreturn)) startTranslation(void) {
    addBoard();
    __asm__ volatile("sync; mtsdr1 %0; mtsrin %1, %2; isync" :: "r"(physicalAddress(hashedTable) | 0xF), "r"(0x20000000u | boardSegment()), "r"(BOARD_START));
    kernelMain();
    __builtin_unreachable();
}
void initializeTranslation(void) {}

static uint32_t takeSpaceIdentifier(void) {
    if (nextIdentifier == 1u << 20) {
        // They have all been used: forget every translation and number the living again.
        memset(hashedTable, 0, sizeof hashedTable);
        addBoard();
        for (uint32_t page = 0; page < 64; page++) dropTranslation(page * PAGE_SIZE);
        nextIdentifier = 1;
        for (Process *process = allProcesses; process; process = process->nextProcess) {
            if (process->addressSpace) process->addressSpace->translation.identifier = nextIdentifier++;
        }
        if (currentProcess && currentProcess->addressSpace) useAddressSpace(currentProcess->addressSpace);
    }
    return nextIdentifier++;
}

int prepareTranslation(AddressSpace *space) { space->translation.identifier = takeSpaceIdentifier(); return 0; }
void discardTranslation(AddressSpace *space) { (void)space; }
void tableAdded(AddressSpace *space, uintptr_t tableIndex) { (void)space; (void)tableIndex; }

void forgetTranslations(AddressSpace *space) {
    space->translation.identifier = takeSpaceIdentifier();
    if (currentProcess && currentProcess->addressSpace == space) useAddressSpace(space);
}

void forgetTranslation(AddressSpace *space, UserAddress address) {
    uint32_t segment = segmentIdentifier(space->translation.identifier, address);
    for (int isSecondary = 0; isSecondary < 2; isSecondary++) {
        HashedEntry *group = groupFor(segment, address, isSecondary);
        uint32_t expected = upperWord(segment, address, isSecondary);
        for (int slot = 0; slot < 8; slot++) if (group[slot].upper == expected) group[slot].upper = 0;
    }
    dropTranslation(address);
}

void installTranslation(AddressSpace *space, UserAddress address, PhysicalAddress entry) {
    uint32_t segment = segmentIdentifier(space->translation.identifier, address);
    uint32_t protection = entry & ENTRY_WRITABLE ? 2 : 3;
    HashedEntry *chosen = NULL;
    int chosenIsSecondary = 0;
    for (int isSecondary = 0; isSecondary < 2 && !chosen; isSecondary++) {
        HashedEntry *group = groupFor(segment, address, isSecondary);
        for (int slot = 0; slot < 8; slot++) {
            if (!(group[slot].upper & HASHED_VALID)) { chosen = &group[slot]; chosenIsSecondary = isSecondary; break; }
        }
    }
    while (!chosen || chosen->upper == upperWord(boardSegment(), entryPage(chosen->lower), 0)) chosen = &groupFor(segment, address, 0)[nextVictim++ & 7];
    chosen->upper = 0;
    chosen->lower = entryPage(entry) | 0x180 | 0x10 | protection; // referenced, changed, coherent
    chosen->upper = upperWord(segment, address, chosenIsSecondary);
    __asm__ volatile("sync" ::: "memory");
}

void useNoAddressSpace(void) {}      // the last one stays: nobody else could be using it
void useAddressSpace(AddressSpace *space) {
    for (uint32_t segment = 0; segment < 12; segment++) {
        uint32_t value = 0x20000000u | segmentIdentifier(space->translation.identifier, segment << 28); // the user key
        __asm__ volatile("mtsrin %0, %1" :: "r"(value), "r"(segment << 28));
    }
    __asm__ volatile("isync");
}
