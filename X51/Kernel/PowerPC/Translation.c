// The 750's hashed page table: a cache of the kernel's own tables (AddressSpace.c), filled as
// addresses miss.
#include "Kernel.h"

typedef struct { uint32_t upper, lower; } HashedEntry;
#define HASHED_TABLE_ORDER 8u   // 1 MiB: 16384 groups of eight
#define HASHED_GROUP_COUNT 16384u
#define HASHED_VALID 0x80000000u

static HashedEntry *hashedTable;
static uint32_t nextIdentifier = 1, nextVictim;

static uint32_t segmentIdentifier(uint32_t spaceIdentifier, uint32_t address) {
    return ((spaceIdentifier << 4 | address >> 28) * 0x111u) & 0xFFFFFFu;
}

static void dropTranslation(uint32_t address) { __asm__ volatile("tlbie %0; sync" :: "r"(address) : "memory"); }

void initializeTranslation(void) {
    hashedTable = allocatePages(HASHED_TABLE_ORDER);
    __asm__ volatile("sync; mtsdr1 %0; isync" :: "r"(physicalAddress(hashedTable) | 0xF));
}

static uint32_t takeSpaceIdentifier(void) {
    if (nextIdentifier == 1u << 20) {
        // They have all been used: forget every translation and number the living again.
        memset(hashedTable, 0, PAGE_SIZE << HASHED_TABLE_ORDER);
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

static HashedEntry *groupFor(uint32_t segment, uint32_t address, int isSecondary) {
    uint32_t hash = (segment & 0x7FFFF) ^ (address >> 12 & 0xFFFF);
    if (isSecondary) hash = ~hash;
    return &hashedTable[(hash & (HASHED_GROUP_COUNT - 1)) * 8];
}

static uint32_t upperWord(uint32_t segment, uint32_t address, int isSecondary) {
    return HASHED_VALID | segment << 7 | (uint32_t)isSecondary << 6 | (address >> 22 & 0x3F);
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
    if (!chosen) chosen = &groupFor(segment, address, 0)[nextVictim++ & 7];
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
