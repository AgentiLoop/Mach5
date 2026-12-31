// How much memory this Mac has, 8 or 16 GB, and what of it is whose. iBoot keeps some at both ends for the Mac's other
// processors: that must not even be mapped, since this one reads ahead of what it is told to.
//
// Before MEMORY_START is what iBoot has loaded, with the volume. From there on 512 MB are the kernel's and programs', then come
// pictures, a quarter of all, and what follows is for programs. Whichever side is full goes on in the other's (Memory.c).
#include "Peripherals.h"
#include "Translation.h"

#define LARGE_PAGE          0x200000ull
#define GIGABYTE            0x40000000ull
#define FIRST_GIGABYTE      (MEMORY_BEGIN / GIGABYTE)
#define GIGABYTE_LIMIT      17u                 // 16 of memory; the glass is at their end
#define PICTURE_ALIGNMENT   (16ull << 20)       // Memory.c's largest run
#define ENTRIES             512u
#define PAGE_OF_GLASS       (BLOCK_GLASS | 2)   // the same in the lowest level
#define PAGE_OF_MEMORY      (BLOCK_MEMORY | 2)

extern uint64_t kernelLevel1[ENTRIES], kernelLevel2First[ENTRIES];     // Start.S
static uint64_t level2[GIGABYTE_LIMIT - 1][ENTRIES] __attribute__((aligned(4096)));

static PhysicalAddress endOfMemory(void) { return (bootArguments.memoryBase + bootArguments.memorySize) & ~(LARGE_PAGE - 1); }

static uint64_t *entryFor(PhysicalAddress address) {
    uint64_t gigabyte = address / GIGABYTE;
    if (gigabyte < FIRST_GIGABYTE || gigabyte >= FIRST_GIGABYTE + GIGABYTE_LIMIT) return NULL;
    uint64_t *table = gigabyte == FIRST_GIGABYTE ? kernelLevel2First : level2[gigabyte - FIRST_GIGABYTE - 1];
    if (!kernelLevel1[gigabyte]) kernelLevel1[gigabyte] = physicalAddress(table) | DESCRIPTOR_TABLE;
    return table + address / LARGE_PAGE % ENTRIES;
}

static void mapMemoryOfMac(PhysicalAddress start, PhysicalAddress end) {
    for (PhysicalAddress address = (start + LARGE_PAGE - 1) & ~(LARGE_PAGE - 1); address + LARGE_PAGE <= end; address += LARGE_PAGE) {
        uint64_t *entry = entryFor(address);
        if (entry && !*entry) *entry = address | BLOCK_MEMORY;
    }
    __asm__ volatile("dsb ishst; isb" ::: "memory");
}

uint32_t mainMemorySize(void) { return KERNEL_REACHES - SHARED_MEMORY_SIZE; }      // what is behind is the USB controller's too

static PhysicalAddress startOfPictures(void) { return MEMORY_START + KERNEL_REACHES; }
PhysicalAddress endOfMoreVideo(void) {
    uint64_t quarter = (endOfMemory() - MEMORY_START) / 4, most = PICTURES_END - KERNEL_REACHES;
    return startOfPictures() + ((quarter < most ? quarter : most) & ~(PICTURE_ALIGNMENT - 1));
}
PhysicalAddress endOfPictures(void) {       // counted from MEMORY_START, as in draw commands
    uint64_t all = endOfMemory() - MEMORY_START;
    return all < PICTURES_END ? all : PICTURES_END;
}

uint64_t moreMemorySize(PhysicalAddress *start) {
    PhysicalAddress end = endOfMemory(), most = (FIRST_GIGABYTE + GIGABYTE_LIMIT) * GIGABYTE;
    if (end > most) bootArguments.memorySize = most - bootArguments.memoryBase;
    mapMemoryOfMac(bootArguments.memoryBase, endOfMemory());
    *start = endOfMoreVideo();
    return endOfMemory() - *start;
}

uint32_t addressForBoard(PhysicalAddress address) { return (uint32_t)(address - MEMORY_START); }

// In small pages, since what is beside it is not for this processor.
static void mapSmallPages(PhysicalAddress start, PhysicalAddress end, uint64_t kind) {
    for (PhysicalAddress address = start & ~PAGE_MASK; address < end; address += PAGE_SIZE) {
        uint64_t *entry = entryFor(address);
        if (!entry) panic("%p is where X51 does not reach", (void *)address);
        if (!*entry) {
            void *table = allocatePage();
            if (!table) panic("no memory for tables");
            *entry = physicalAddress(table) | DESCRIPTOR_TABLE;
        }
        if ((*entry & 3) == DESCRIPTOR_TABLE) ((uint64_t *)kernelAddress(entryPage(*entry)))[address / PAGE_SIZE % ENTRIES] = address | kind;
        else if (kind == PAGE_OF_GLASS) panic("the display is in the memory of programs, at %p", (void *)start);
    }
    __asm__ volatile("dsb ishst; isb" ::: "memory");
}
void mapGlass(PhysicalAddress start, PhysicalAddress end) { mapSmallPages(start, end, PAGE_OF_GLASS); }
void mapBesideMemory(PhysicalAddress start, PhysicalAddress end) { mapSmallPages(start, end, PAGE_OF_MEMORY); }

void tellMemorySize(void) {
    kernelPrint("Memory: %u MB for X51, from %p to %p\n", (unsigned)((endOfMemory() - MEMORY_START) >> 20), (void *)MEMORY_START, (void *)endOfMemory());
}
