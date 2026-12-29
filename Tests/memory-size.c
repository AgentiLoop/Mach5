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
    static struct { uint64_t start; uint32_t count; } held[3000];
    uint8_t *owned = calloc((size_t)(gigabytes << 18), 1);
    uint32_t all = freePageCount(), used = 0, pictures = 0;
    srand(7);
    for (int turn = 0; turn < 100000; turn++) {
        uint32_t index = (uint32_t)rand() % 3000;
        if (held[index].count) {
            memset(owned + held[index].start, 0, held[index].count);
            releasePageRow(kernelAddress(held[index].start * PAGE_SIZE), held[index].count);
            used -= held[index].count;
            held[index].count = 0;
        } else {
            int isPicture = rand() % 3 == 0;
            uint32_t count = 1 + (uint32_t)rand() % (isPicture ? rand() % 8 ? 2000 : 24576 : rand() % 8 ? 16 : 4096);
            void *row = isPicture ? NULL : allocateProgramPageRow(count);
            uint64_t start = isPicture ? allocatePictureMemory(count) : row ? physicalAddress(row) : 0, end = start + (uint64_t)count * PAGE_SIZE;
            if (!start) continue;
            CHECK(end <= gigabytes * GIGABYTE && (end <= firmwareStart || start >= GIGABYTE));
            CHECK(isPicture ? start >= KERNEL_REACHES && end <= 4ull * GIGABYTE : end <= KEPT_MEMORY_ADDRESS || start >= KERNEL_REACHES);
            held[index].start = start / PAGE_SIZE; held[index].count = count;
            for (uint32_t page = 0; page < count; page++) CHECK(!owned[held[index].start + page]++);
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

static void startAgain(uint64_t firmwareStart, uint64_t videoEnd) {
    memset(freePages, 0, sizeof freePages);
    initializeMemory();
    addPictureMemory(KERNEL_REACHES, firmwareStart);
    if (videoEnd > GIGABYTE) addPictureMemory(GIGABYTE, videoEnd);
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
    uint64_t firmwareStart = GIGABYTE - (40u << 20);        // the glass and the firmware's own
    startAgain(firmwareStart, videoEnd);
    CHECK(memorySize == gigabytes * GIGABYTE - (42u << 20) - KEPT_MEMORY_SIZE);
    uint32_t all = freePageCount(), taken = 0;
    CHECK((uint64_t)all * PAGE_SIZE > memorySize - (64u << 20));
    // Each side begins where it always did, and stays there as long as it has room.
    void *first = allocateProgramPage();
    CHECK(physicalAddress(first) >= (more ? videoEnd : KERNEL_REACHES));
    CHECK(allocatePictureMemory(3) == KERNEL_REACHES && allocatePictureMemory(24576) == KERNEL_REACHES + 3 * PAGE_SIZE);
    for (uint64_t taken = 2; taken < more / PAGE_SIZE; taken++) CHECK(physicalAddress(allocateProgramPage()) >= videoEnd);
    startAgain(firmwareStart, videoEnd);
    // Every page once, none twice, and what is left for a picture; then all of it back, in large pieces again.
    uint8_t *seen = calloc((size_t)(gigabytes << 18), 1);
    void **pages = malloc((size_t)all * sizeof *pages);
    for (void *page; (page = allocateProgramPage());) {
        uint64_t address = physicalAddress(page);
        CHECK(address < gigabytes * GIGABYTE && !(address & 4095) && !seen[address >> 12]);
        CHECK((address >= 0x400000 && address < KEPT_MEMORY_ADDRESS) || (address >= KERNEL_REACHES && address < firmwareStart) || address >= GIGABYTE);
        seen[address >> 12] = 1;
        pages[taken++] = page;
    }
    CHECK(taken + 24576 == all && freePageCount() == 24576 && freeProgramPageCount() == 0);
    PhysicalAddress picture = allocatePictureMemory(24576);     // the largest there is
    CHECK(picture && !seen[picture >> 12]);
    releasePageRow(kernelAddress(picture), 24576);
    if (more) CHECK(seen[gigabytes * GIGABYTE / 4096 - 1]);     // the very last one, too
    while (taken) releasePage(pages[--taken]);
    CHECK(freePageCount() == all);
    uint32_t large = 0;
    while (allocateProgramPageRow(4096)) large++;
    CHECK((uint64_t)large * 4096 > all - 24576 - 16384);
    // Pictures may have all below 4 GB but what the kernel has, side by side.
    startAgain(firmwareStart, videoEnd);
    uint64_t pictures = 0, below = (gigabytes < 4 ? gigabytes : 4) * GIGABYTE;
    while (allocatePictureMemory(2048)) pictures += 2048;
    CHECK(pictures * PAGE_SIZE + (16u << 20) >= below - KERNEL_REACHES - (40u << 20));
    startAgain(firmwareStart, videoEnd);
    if (mix(gigabytes, firmwareStart)) return 1;
    printf("%2llu GB: %llu MB for programs and pictures, of which pictures may have %llu MB\n", gigabytes, memorySize >> 20, pictures * PAGE_SIZE >> 20);
    return 0;
}
