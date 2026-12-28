// The Raspberry Pi 5's memory of every size, on the Mac: the kernel's own MemorySize.c reads a device tree, and Memory.c
// gives out every page there is, to programs and to pictures. `memory-size GIGABYTES < tree`, by Tests/memory-size.sh.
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
void beginTrial(void) { }
int askFirmware(uint32_t *message) { (void)message; return -1; }      // as the Pi 5's does
uint32_t addTag(uint32_t *message, uint32_t tag, uint32_t count, uint32_t first, uint32_t second) { (void)message; (void)tag; (void)count; (void)first; (void)second; return 5; }

#define CHECK(what) do { if (!(what)) { printf("WRONG, line %d: %s\n", __LINE__, #what); return 1; } } while (0)

// Pages, rows and pictures of any size come and go. Every page belongs to one at most, and at the end all is as it was.
static int mix(uint64_t gigabytes, uint64_t firmwareStart) {
    static struct { uint64_t start; uint32_t count, isPicture; } held[3000];
    uint8_t *owned = calloc((size_t)(gigabytes << 18), 1);
    uint32_t all = freePageCount(), used = 0, pictures = 0, refused = 0;
    srand(7);
    for (int turn = 0; turn < 100000; turn++) {
        uint32_t index = (uint32_t)rand() % 3000;
        if (held[index].count) {
            for (uint32_t page = 0; page < held[index].count; page++) owned[held[index].start + page] = 0;
            releasePageRow(kernelAddress(held[index].start * PAGE_SIZE), held[index].count);
            used -= held[index].count;
            held[index].count = 0;
        } else {
            uint32_t isPicture = rand() % 3 == 0, count = 1 + (uint32_t)rand() % (isPicture ? rand() % 8 ? 2000 : 24576 : rand() % 8 ? 16 : 4096);
            void *row = isPicture ? NULL : allocateProgramPageRow(count);
            uint64_t start = isPicture ? allocatePictureMemory(count) : row ? physicalAddress(row) : 0;
            if (!start) { refused++; continue; }
            CHECK(start + (uint64_t)count * PAGE_SIZE <= gigabytes * GIGABYTE);
            CHECK(start + (uint64_t)count * PAGE_SIZE <= firmwareStart || start >= GIGABYTE);
            if (isPicture) CHECK(start >= KERNEL_REACHES && start + (uint64_t)count * PAGE_SIZE <= 4ull * GIGABYTE);
            else CHECK(start + (uint64_t)count * PAGE_SIZE <= SHARED_MEMORY_ADDRESS || start >= KERNEL_REACHES);
            for (uint32_t page = 0; page < count; page++) { CHECK(!owned[start / PAGE_SIZE + page]); owned[start / PAGE_SIZE + page] = 1; }
            held[index].start = start / PAGE_SIZE; held[index].count = count; held[index].isPicture = isPicture;
            used += count; pictures += isPicture;
        }
        CHECK(freePageCount() == all - used);
    }
    CHECK(pictures > 1000);
    for (uint32_t index = 0; index < 3000; index++) if (held[index].count) releasePageRow(kernelAddress(held[index].start * PAGE_SIZE), held[index].count);
    CHECK(freePageCount() == all);
    free(owned);
    return 0;
}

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
    uint64_t firmwareStart = GIGABYTE - (40u << 20);        // the glass and the firmware's own
    addPictureMemory(KERNEL_REACHES, firmwareStart);
    if (videoEnd > GIGABYTE) addPictureMemory(GIGABYTE, videoEnd);
    CHECK(memorySize == gigabytes * GIGABYTE - (42u << 20));
    uint32_t all = freePageCount(), taken = 0;
    CHECK((uint64_t)all * PAGE_SIZE > memorySize - (64u << 20));
    // Every page once, none twice, and what is left for a picture; then all of it back, in large pieces again.
    uint8_t *seen = calloc((size_t)(gigabytes << 18), 1);
    void **pages = malloc((size_t)all * sizeof *pages);
    for (void *page; (page = allocateProgramPage());) {
        uint64_t address = physicalAddress(page);
        CHECK(address < gigabytes * GIGABYTE && !(address & 4095) && !seen[address >> 12]);
        CHECK((address >= 0x400000 && address < SHARED_MEMORY_ADDRESS) || (address >= KERNEL_REACHES && address < firmwareStart) || address >= GIGABYTE);
        seen[address >> 12] = 1;
        pages[taken++] = page;
    }
    CHECK(taken + PICTURE_RESERVE == all && freePageCount() == PICTURE_RESERVE);
    PhysicalAddress picture = allocatePictureMemory(8100);  // 3840 x 2160: they still get one
    CHECK(picture && !seen[picture >> 12]);
    releasePageRow(kernelAddress(picture), 8100);
    if (more) CHECK(seen[gigabytes * GIGABYTE / 4096 - 1]);     // the very last one, too
    while (taken) releasePage(pages[--taken]);
    CHECK(freePageCount() == all);
    uint32_t large = 0;
    while (allocateProgramPageRow(4096)) large++;
    CHECK((uint64_t)large * 4096 > all - PICTURE_RESERVE - 16384);
    initializeMemory();
    addPictureMemory(KERNEL_REACHES, firmwareStart);
    if (videoEnd > GIGABYTE) addPictureMemory(GIGABYTE, videoEnd);
    // Pictures begin at the lowest, side by side, and may have all below 4 GB but what the kernel has.
    CHECK(allocatePictureMemory(3) == KERNEL_REACHES && allocatePictureMemory(24576) == KERNEL_REACHES + 3 * PAGE_SIZE);
    uint64_t pictures = 24579, below = (gigabytes < 4 ? gigabytes : 4) * GIGABYTE;
    while (allocatePictureMemory(2048)) pictures += 2048;
    CHECK(pictures * PAGE_SIZE + (16u << 20) >= below - KERNEL_REACHES - (40u << 20));
    initializeMemory();
    addPictureMemory(KERNEL_REACHES, firmwareStart);
    if (videoEnd > GIGABYTE) addPictureMemory(GIGABYTE, videoEnd);
    if (mix(gigabytes, firmwareStart)) return 1;
    printf("%2llu GB: %llu MB for programs and pictures, of which pictures may have %llu MB\n", gigabytes, memorySize >> 20, pictures * PAGE_SIZE >> 20);
    return 0;
}
