// The kernel's tables of entries are the lowest level of the processor's own; here are the two
// levels above them, and the word to forget.
#include "Kernel.h"

// A space's directory is four pages: the first level, whose first three entries lead to the
// other three pages, the second level.
#define DIRECTORY_ORDER 2u
#define ENTRIES_PER_PAGE 512u
#define LEVEL_TABLE 3u
#ifdef APPLE_SILICON
#define IDENTIFIER_LIMIT (1u << 8)      // Apple's processors look at eight bits of it
#else
#define IDENTIFIER_LIMIT (1u << 16)
#endif
_Static_assert(TABLE_COUNT == 3 * ENTRIES_PER_PAGE, "three gigabytes of tables");

static uint64_t *emptyDirectory;    // for when no program's is in use
static uint32_t lastIdentifier, usedIdentifiers[IDENTIFIER_LIMIT / 32];      // a bit each; 0 is nobody's

static inline void useDirectory(const uint64_t *directory, uint32_t identifier) {
    __asm__ volatile("msr ttbr0_el1, %0; isb" :: "r"(physicalAddress(directory) | (uint64_t)identifier << 48));
}
static inline void forgetIdentifier(uint32_t identifier) {
    __asm__ volatile("dsb ishst; tlbi aside1is, %0; dsb ish; isb" :: "r"((uint64_t)identifier << 48) : "memory");
}

void initializeTranslation(void) {
    emptyDirectory = allocatePage();
    if (!emptyDirectory) panic("no memory for translation");
    useDirectory(emptyDirectory, 0);    // the boot ROM's is not needed any more
    __asm__ volatile("tlbi vmalle1is; dsb ish; isb" ::: "memory");
}

int prepareTranslation(AddressSpace *space) {
#ifdef APPLE_SILICON
    uint32_t used = 0;
    for (uint32_t index = 0; index < IDENTIFIER_LIMIT / 32; index++) used += (uint32_t)__builtin_popcount(usedIdentifiers[index]);
    if (used == IDENTIFIER_LIMIT - 1) return -X51ErrorOutOfMemory;
#endif
    uint64_t *directory = allocatePages(DIRECTORY_ORDER);
    if (!directory) return -X51ErrorOutOfMemory;
    for (uint32_t index = 0; index < 3; index++) directory[index] = physicalAddress(directory + (index + 1) * ENTRIES_PER_PAGE) | LEVEL_TABLE;
    do lastIdentifier = lastIdentifier % (IDENTIFIER_LIMIT - 1) + 1; while (usedIdentifiers[lastIdentifier / 32] >> lastIdentifier % 32 & 1);
    usedIdentifiers[lastIdentifier / 32] |= 1u << lastIdentifier % 32;
    space->translation.directory = directory;
    space->translation.identifier = lastIdentifier;
    return 0;
}

void discardTranslation(AddressSpace *space) {
    uint64_t inUse;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(inUse));
    if (entryPage(inUse) == physicalAddress(space->translation.directory)) useDirectory(emptyDirectory, 0);
    forgetIdentifier(space->translation.identifier);
    usedIdentifiers[space->translation.identifier / 32] &= ~(1u << space->translation.identifier % 32);
    releasePages(space->translation.directory, DIRECTORY_ORDER);
}

void useAddressSpace(AddressSpace *space) { useDirectory(space->translation.directory, space->translation.identifier); }

void useNoAddressSpace(void) { useDirectory(emptyDirectory, 0); }

void tableAdded(AddressSpace *space, uintptr_t tableIndex) {
    __asm__ volatile("dsb ishst" ::: "memory");     // the table is empty before it can be found
    space->translation.directory[ENTRIES_PER_PAGE + tableIndex] = physicalAddress(space->tables[tableIndex]) | LEVEL_TABLE;
}

void installTranslation(AddressSpace *space, UserAddress address, PhysicalAddress entry) {
    (void)space; (void)address; (void)entry;        // it is in the table already
    __asm__ volatile("dsb ishst; isb" ::: "memory");
}

void forgetTranslation(AddressSpace *space, UserAddress address) {
    __asm__ volatile("dsb ishst; tlbi vae1is, %0; dsb ish; isb" :: "r"((uint64_t)space->translation.identifier << 48 | address >> 12) : "memory");
}

void forgetTranslations(AddressSpace *space) { forgetIdentifier(space->translation.identifier); }

void makeExecutable(void *memory, uint32_t byteCount) {
    uint64_t cacheType;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(cacheType));
    uintptr_t line = 4u << (cacheType >> 16 & 15), end = (uintptr_t)memory + byteCount;
    for (uintptr_t address = (uintptr_t)memory & ~(line - 1); address < end; address += line) __asm__ volatile("dc cvau, %0" :: "r"(address) : "memory");
    // All of them: programs find the page at another address than this one.
    __asm__ volatile("dsb ish; ic ialluis; dsb ish; isb" ::: "memory");
}
