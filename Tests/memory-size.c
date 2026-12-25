// The Raspberry Pi 5's memory of every size, on the Mac: the kernel's own MemorySize.c reads a device tree, and Memory.c
// gives out every page there is. `memory-size GIGABYTES < tree`, by Tests/memory-size.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#define RASPBERRY_PI 5
#include "Processor.h"
#undef KERNEL_BASE
static uintptr_t hostBase;              // where physical 0 is here
#define KERNEL_BASE hostBase
#include "Kernel.h"
static uint8_t (*imageEnd)[];
#define kernelImageEnd (*imageEnd)
static uint64_t testMore, testStart;
uint64_t toldMemorySize(PhysicalAddress *start) { *start = testStart; return testMore; }
static void clearNothing(void *memory, size_t byteCount) { (void)memory; (void)byteCount; }     // the Mac would have to have it all
#define clearMemory clearNothing
#define moreMemorySize toldMemorySize   // what MemorySize.c's says, without the processor's tables
#include "../X51/Kernel/Memory.c"
#undef moreMemorySize
#include "../X51/Kernel/RaspberryPi/MemorySize.c"

uint64_t kernelLevel1[512], kernelLevel2Memory[512], deviceTreeAddress;
void panic(const char *format, ...) { printf("panic: %s\n", format); exit(1); }
void kernelPrint(const char *format, ...) { (void)format; }
int askFirmware(uint32_t *message) { (void)message; return -1; }      // as the Pi 5's does
uint32_t addTag(uint32_t *message, uint32_t tag, uint32_t count, uint32_t first, uint32_t second) { (void)message; (void)tag; (void)count; (void)first; (void)second; return 5; }

#define CHECK(what) do { if (!(what)) { printf("WRONG, line %d: %s\n", __LINE__, #what); return 1; } } while (0)

int main(int count, char **arguments) {
    uint64_t gigabytes = strtoull(arguments[1], NULL, 10), size = 40ull << 30;
    (void)count;
    static uint32_t tree[1 << 18];
    fread(tree, 1, sizeof tree, stdin);
    CHECK(readGigabytes(tree) == gigabytes);
    gigabyteCount = (uint32_t)gigabytes;
    uint64_t videoEnd = endOfMoreVideo(), more = gigabytes * GIGABYTE - videoEnd;
    CHECK(videoEnd >= GIGABYTE && videoEnd <= 4ull * GIGABYTE && videoEnd <= gigabytes * GIGABYTE);
    CHECK(gigabytesOfBoard(0xB04170) == 2 && gigabytesOfBoard(0xC04170) == 4 && gigabytesOfBoard(0xD04170) == 8 && gigabytesOfBoard(0xE04171) == 16);

    hostBase = (uintptr_t)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    imageEnd = (void *)(hostBase + 0x400000);
    testMore = more; testStart = videoEnd;
    initializeMemory();
    CHECK(memorySize == SHARED_MEMORY_ADDRESS + more);
    uint32_t all = freePageCount(), taken = 0;
    CHECK((uint64_t)all * PAGE_SIZE > memorySize - (64u << 20));
    // Every page once, none twice, none that is not for programs; then all of it back, in large pieces again.
    uint8_t *seen = calloc((size_t)(gigabytes << 18), 1);
    void **pages = malloc((size_t)all * sizeof *pages);
    for (void *page; (page = allocateProgramPage());) {
        uint64_t address = physicalAddress(page);
        CHECK(address < gigabytes * GIGABYTE && !(address & 4095) && !seen[address >> 12]);
        CHECK((address >= 0x400000 && address < SHARED_MEMORY_ADDRESS) || address >= videoEnd);
        seen[address >> 12] = 1;
        pages[taken++] = page;
    }
    CHECK(taken == all && freePageCount() == 0);
    if (more) CHECK(seen[gigabytes * GIGABYTE / 4096 - 1]);     // the very last one, too
    while (taken) releasePage(pages[--taken]);
    CHECK(freePageCount() == all);
    uint32_t large = 0;
    while (allocateProgramPageRow(4096)) large++;
    CHECK((uint64_t)large * 4096 > all - 16384);
    printf("%2llu GB: %llu MB for programs, %llu MB more for pictures\n", gigabytes, memorySize >> 20, (videoEnd - GIGABYTE) >> 20);
    return 0;
}
