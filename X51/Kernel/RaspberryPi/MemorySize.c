// How much memory this Raspberry Pi has, 1 to 32 GB, and where in it programs are first and where pictures.
//
// The first gigabyte is on every model: the kernel has what is below SHARED_MEMORY_ADDRESS, pictures are first in the
// second half, up to the firmware's own (Display.c), and in a quarter of the rest. Programs begin with all that follows.
// Whoever has filled that goes on in the other's (Memory.c), but pictures only below 4 GB, since draw commands have
// addresses of 32 bits.
#include "Peripherals.h"
#include "Translation.h"

#define TREE_MARK           0xD00DFEEDu
#define TREE_NODE           1u
#define TREE_NODE_END       2u
#define TREE_PROPERTY       3u
#define TREE_NOTHING        4u
#define GIGABYTE            0x40000000u
#define LARGE_PAGE          0x200000u
#define GIGABYTE_LIMIT      (RASPBERRY_PI == 5 ? 32u : 3u)      // a Pi 4 has devices from there on
extern uint64_t kernelLevel1[512], kernelLevel2Memory[512], deviceTreeAddress;     // Start.S

static uint32_t gigabyteCount = 1;
static const char *toldBy = "nobody says more";

uint32_t mainMemorySize(void) { return SHARED_MEMORY_ADDRESS; }     // what is behind belongs to the devices too

// Said by tryboot.txt, which ./update.sh writes, or by the firmware itself.
static int saysTrial(const char *name, const uint32_t *value, uint32_t length, int isLoader) {
    static const char word[] = "x51.trial";
    if (isLoader) return strcmp(name, "tryboot") == 0 && length == 4 && *value;
    if (strcmp(name, "bootargs") != 0) return 0;
    const char *text = (const char *)value;
    for (uint32_t at = 0; at + sizeof word - 1 <= length; at++) if (memcmp(text + at, word, sizeof word - 1) == 0) return 1;
    return 0;
}

static uint32_t treeWord(const uint32_t *word) { return __builtin_bswap32(*word); }

// The firmware's device tree is a list of words with the highest byte first. How many gigabytes in a row, from address 0,
// it says are memory; the end of the first may be missing, which the firmware keeps. 0: it does not say.
static uint32_t readGigabytes(const uint32_t *tree) {
    uint32_t bytes = treeWord(tree + 1);
    if (treeWord(tree) != TREE_MARK || bytes > LARGE_PAGE) return 0;
    const uint32_t *word = tree + treeWord(tree + 2) / 4, *end = tree + bytes / 4;
    const char *names = (const char *)tree + treeWord(tree + 3);
    uint32_t depth = 0, addressWords = 2, sizeWords = 1, isMemory = 0, isChosen = 0, isLoader = 0, isTrial = 0;
    uint64_t gigabytes = 0;     // a bit for each that is memory
    while (word < end) {
        uint32_t kind = treeWord(word++);
        if (kind == TREE_NODE) {
            const char *name = (const char *)word;
            depth++;
            if (depth == 2) isMemory = memcmp(name, "memory", 6) == 0 && (name[6] == 0 || name[6] == '@');
            if (depth == 2) isChosen = strcmp(name, "chosen") == 0;
            if (depth == 3) isLoader = isChosen && strcmp(name, "bootloader") == 0;
            word += strlen(name) / 4 + 1;
        } else if (kind == TREE_NODE_END) { if (depth == 2) isMemory = isChosen = 0; if (depth-- == 3) isLoader = 0; }
        else if (kind == TREE_PROPERTY) {
            uint32_t length = treeWord(word), count = length / 4;
            const char *name = names + treeWord(word + 1);
            const uint32_t *value = word + 2;
            word = value + (length + 3) / 4;
            if (depth == 1 && strcmp(name, "#address-cells") == 0) addressWords = treeWord(value);
            if (depth == 1 && strcmp(name, "#size-cells") == 0) sizeWords = treeWord(value);
            if ((depth == 2 && isChosen) || (depth == 3 && isLoader)) isTrial |= (uint32_t)saysTrial(name, value, length, (int)isLoader);
            if (depth != 2 || !isMemory || strcmp(name, "reg") != 0 || addressWords < 1 || addressWords > 2 || sizeWords < 1 || sizeWords > 2) continue;
            for (; count >= addressWords + sizeWords; count -= addressWords + sizeWords) {
                uint64_t from = 0, size = 0;
                for (uint32_t index = 0; index < addressWords; index++) from = from << 32 | treeWord(value++);
                for (uint32_t index = 0; index < sizeWords; index++) size = size << 32 | treeWord(value++);
                if (from == 0 && size) gigabytes |= 1;
                for (uint64_t one = 1; one < 64; one++) if (from <= one * GIGABYTE && from + size >= (one + 1) * GIGABYTE) gigabytes |= (uint64_t)1 << one;
            }
        } else if (kind != TREE_NOTHING) break;
    }
    if (isTrial) beginTrial();
    uint32_t count = 0;
    while (count < 64 && gigabytes >> count & 1) count++;
    return count;
}

// It may be where the kernel sees nothing yet: before itself, where the display's memory will be, or beyond the first gigabyte.
static uint32_t askDeviceTree(void) {
    PhysicalAddress address = deviceTreeAddress, first = address & ~(PhysicalAddress)(LARGE_PAGE - 1);
    if (!address || address & 7 || first + 2 * LARGE_PAGE > (uint64_t)GIGABYTE_LIMIT * GIGABYTE) return 0;
    uint64_t *added[2] = { NULL, NULL };
    for (uint32_t part = 0; part < 2; part++) {
        PhysicalAddress place = first + part * LARGE_PAGE;
        uint64_t *entry = place < GIGABYTE ? &kernelLevel2Memory[place / LARGE_PAGE] : &kernelLevel1[place / GIGABYTE];
        if (*entry) continue;
        *entry = (place < GIGABYTE ? place : place & ~(PhysicalAddress)(GIGABYTE - 1)) | BLOCK_MEMORY;
        added[part] = entry;
    }
    __asm__ volatile("dsb ishst; isb" ::: "memory");
    uint32_t count = readGigabytes(kernelAddress(address));
    for (uint32_t part = 0; part < 2; part++) if (added[part]) *added[part] = 0;
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
    return count;
}

// The board's number has it, too; the Pi 5's firmware does not tell that, others do.
static uint32_t gigabytesOfBoard(uint32_t revision) { return revision & 1u << 23 ? (256u << (revision >> 20 & 7)) / 1024 : 0; }
static uint32_t askForBoard(void) {
    static uint32_t message[PAGE_SIZE / 4] __attribute__((aligned(PAGE_SIZE)));     // there are no pages to be had yet
    uint32_t place = addTag(message, 0x00010002, 1, 0, 0);
    return askFirmware(message) == 0 ? gigabytesOfBoard(message[place]) : 0;
}

// Where the memory for pictures first ends, beyond the first gigabyte, and that for programs first begins.
static uint64_t endOfVideo(uint32_t gigabytes) {
    uint64_t end = (uint64_t)GIGABYTE + (gigabytes > 1 ? gigabytes * (uint64_t)(GIGABYTE / 4) : 0), most = 4ull * GIGABYTE;
    return end < most ? end : most;
}

uint64_t moreMemorySize(PhysicalAddress *start) {
    uint32_t count = askDeviceTree(), ofBoard = askForBoard();
    if (count) toldBy = "the device tree says";
    if (ofBoard > count) { count = ofBoard; toldBy = "the board's number says"; }       // QEMU's tree has only the first gigabyte
    gigabyteCount = count < 1 ? 1 : count > GIGABYTE_LIMIT ? GIGABYTE_LIMIT : count;
    for (uint32_t index = 1; index < gigabyteCount; index++) kernelLevel1[index] = (uint64_t)index * GIGABYTE | BLOCK_MEMORY;
    __asm__ volatile("dsb ishst; isb" ::: "memory");
    *start = endOfVideo(gigabyteCount);
    return (uint64_t)gigabyteCount * GIGABYTE - *start;
}

uint32_t addressForBoard(PhysicalAddress address) { return (uint32_t)address; }

PhysicalAddress endOfMoreVideo(void) { return endOfVideo(gigabyteCount); }
PhysicalAddress endOfPictures(void) { return (uint64_t)(gigabyteCount < 4 ? gigabyteCount : 4) * GIGABYTE; }

void tellMemorySize(void) { kernelPrint("Memory: %u GB, as %s\n", (unsigned)gigabyteCount, toldBy); }
