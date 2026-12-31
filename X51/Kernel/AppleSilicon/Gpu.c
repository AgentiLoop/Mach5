// The M1's graphics chip. A processor of its own runs Apple's firmware for it, which iBoot has loaded; this starts that,
// and gives it tables of the memory it may see and what it wants to know of this Mac. What it is told, and how, is from m1n1's
// description of it (MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"
#include "GpuStart.h"

#define GPU_POWER               0x23B7003F8
#define GPU_REGISTERS           0x204000000
#define GPU_WAKES               (GPU_REGISTERS + 0xD14000)
#define FIRMWARE                0x206400000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)

// Whom a letter is for or from, and its kinds, in bits 52 to 59 for the first two.
enum { PostManager = 0, PostCrashes = 1, PostGpu = 0x20, PostBells = 0x21 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define POWER_ON                0x20u
#define GPU_LETTER_START        (0x81ull << 48)
#define GPU_LETTER_BELL         (0x83ull << 48)
#define BELL_COMMANDS           0x11u

#define DEVICE_PAGE             0x4000ull
#define DEVICE_PAGE_ORDER       2u
#define TABLE_ENTRIES           2048u
#define TABLE_IS_THERE          3ull
#define SEEN_BY_FIRMWARE(address) ((address) & 0xFFFFFFFFFFFull)

// What this processor and the firmware agree on before either changes the tables' roots.
#define MAGIC                   0x4B1D000000000002ull
typedef struct { volatile uint64_t magic, firmwareMagic; volatile uint8_t lock, firmwareLock; uint16_t unused; volatile uint32_t turn, context, unused2; volatile uint64_t flushes[65][3]; volatile uint64_t unknown; } Agreement;
_Static_assert(__builtin_offsetof(Agreement, flushes) == 0x20, "as the firmware has it");

static uint8_t *blocks[GPU_START_BLOCKS];
static uint64_t *lowTable, *highTable;      // roots for programs' and the firmware's addresses
static Agreement *agreement;
static volatile uint64_t *roots;            // two for each context
static int isRunning;

static uint64_t readWide(PhysicalAddress address) { uint64_t value = *(volatile uint64_t *)kernelAddress(address); __asm__ volatile("dsb sy" ::: "memory"); return value; }
static void writeWide(PhysicalAddress address, uint64_t value) { __asm__ volatile("dsb sy" ::: "memory"); *(volatile uint64_t *)kernelAddress(address) = value; }
static void settle(void) { __asm__ volatile("dsb sy; isb" ::: "memory"); }
static void forgetTables(void) { __asm__ volatile("dsb sy; .inst 0xD508811F; dsb sy; isb" ::: "memory"); }       // tlbi vmalle1os: the firmware listens too

static int waitForWide(volatile uint64_t *place, uint64_t wanted) {
    for (uint32_t waited = 0; waited < 1000; waited++) {
        if (*place == wanted) return 1;
        sleepMilliseconds(1);
    }
    return 0;
}

// MARK: - The tables: pages of 16 KB, three levels, as an Arm processor's

static uint64_t *tableIn(uint64_t *table, uint32_t index) {
    if (!(table[index] & 1)) {
        void *made = allocatePages(DEVICE_PAGE_ORDER);
        if (!made) return NULL;
        table[index] = physicalAddress(made) | TABLE_IS_THERE;
    }
    PhysicalAddress address = table[index] & 0xFFFFFFFFC000ull;
    return kernelAddress(address);
}

// `low`: a context's own root, for the lower half of the addresses; the upper is the same in all.
static uint64_t *entryOf(uint64_t *low, uint64_t seen) {
    uint64_t *table = tableIn(seen >> 39 & 1 ? highTable : low, seen >> 36 & 7);
    if (table) table = tableIn(table, seen >> 25 & (TABLE_ENTRIES - 1));
    return table ? table + (seen >> 14 & (TABLE_ENTRIES - 1)) : NULL;
}

static int showToGpu(uint64_t *low, uint64_t seen, PhysicalAddress address, uint32_t byteCount, uint64_t bits) {
    for (uint32_t offset = 0; offset < byteCount; offset += DEVICE_PAGE) {
        uint64_t *entry = entryOf(low, seen + offset);
        if (!entry) return 0;
        *entry = (address + offset) | bits;
    }
    return 1;
}

// Where this kernel has what the firmware sees there; it must be memory given to it.
static void *hereIn(uint64_t *low, uint64_t seen) {
    const uint64_t *entry = entryOf(low, seen);
    return entry && *entry ? (uint8_t *)kernelAddress(*entry & 0xFFFFFFFFC000ull) + (seen & (DEVICE_PAGE - 1)) : NULL;
}
static void *hereOf(uint64_t seen) { return hereIn(lowTable, seen); }

static int makeMemory(void) {
    for (uint32_t index = 0; index < sizeof gpuStartMaps / sizeof *gpuStartMaps; index++) {
        PhysicalAddress address = gpuStartMaps[index].what;
        uint32_t byteCount = gpuStartMaps[index].byteCount;
        if (address < GPU_START_BLOCKS) {
            uint8_t **block = &blocks[address];
            if (!*block) *block = allocatePages(orderForBytes(byteCount));
            if (!*block) return 0;
            address = physicalAddress(*block);
        }
        if (!showToGpu(lowTable, gpuStartMaps[index].seen, address, byteCount, gpuStartMaps[index].bits)) return 0;
    }
    for (const uint8_t *from = gpuStartBytes; from < gpuStartBytes + sizeof gpuStartBytes;) {
        uint64_t seen;
        uint16_t count;
        memcpy(&seen, from, sizeof seen);
        memcpy(&count, from + 8, sizeof count);
        for (uint32_t offset = 0; offset < count; offset++) {
            uint8_t *place = hereOf(seen + offset);
            if (!place) return 0;
            *place = from[10 + offset];
        }
        from += 10 + count;
    }
    return 1;
}

// One of the two at a time changes the roots (Dekker's way).
static void lockRoots(void) {
    agreement->lock = 1;
    settle();
    while (agreement->firmwareLock) {
        if (!agreement->turn) continue;
        agreement->lock = 0;
        while (agreement->turn) {}
        agreement->lock = 1;
        settle();
    }
    settle();
}
static void unlockRoots(void) { settle(); agreement->turn = 1; settle(); agreement->lock = 0; settle(); }

static int readRegion(const char *name, PhysicalAddress *address) {
    uint32_t length = 0;
    const void *told = readDeviceTree("arm-io/sgx", name, &length);
    if (!told || length != sizeof *address) return 0;
    memcpy(address, told, sizeof *address);
    return 1;
}

static int openTables(void) {
    PhysicalAddress rootsAddress, shared, agreed;
    if (!readRegion("gpu-region-base", &rootsAddress) || !readRegion("gfx-shared-region-base", &shared) || !readRegion("gfx-handoff-base", &agreed)) return 0;
    mapGlass(rootsAddress, rootsAddress + DEVICE_PAGE);
    mapGlass(agreed, agreed + DEVICE_PAGE);
    mapBesideMemory(shared, shared + DEVICE_PAGE);
    roots = kernelAddress(rootsAddress);
    agreement = kernelAddress(agreed);
    highTable = kernelAddress(shared);
    lowTable = allocatePages(DEVICE_PAGE_ORDER);
    return lowTable != NULL;
}

static int agreeWithFirmware(void) {
    memset(highTable + 2, 0, DEVICE_PAGE - 16);     // the first two are the firmware's own
    forgetTables();
    agreement->magic = MAGIC;
    agreement->unknown = 0;
    lockRoots();
    int isAgreed = waitForWide(&agreement->firmwareMagic, MAGIC);
    unlockRoots();
    if (!isAgreed) { kernelPrint("GPU: the firmware does not agree\n"); return 0; }
    for (uint32_t index = 0; index < 65; index++) agreement->flushes[index][0] = agreement->flushes[index][1] = agreement->flushes[index][2] = 0;
    if (!makeMemory()) { kernelPrint("GPU: no memory\n"); return 0; }
    lockRoots();
    roots[0] = physicalAddress(lowTable) | 1;
    roots[1] = physicalAddress(highTable) | 1;
    forgetTables();
    unlockRoots();
    return 1;
}

// MARK: - Letters

static int sendLetter(uint32_t post, uint64_t letter) {
    for (uint32_t waited = 0; readDevice(LETTERS_OUT_STATE) & LETTERS_FULL; waited++) {
        if (waited == 1000) return 0;
        sleepMilliseconds(1);
    }
    writeWide(LETTERS_OUT, letter);
    writeWide(LETTERS_OUT + 8, post);
    return 1;
}
static int takeLetter(uint32_t *post, uint64_t *letter) {
    if (readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY) return 0;
    *letter = readWide(LETTERS_IN);
    *post = (uint32_t)readWide(LETTERS_IN + 8) & 0xFF;
    return 1;
}
static void startPost(uint32_t post) { sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)post << 32 | 2); }

static uint32_t firmwarePower, ownPower;
static int hasCrashBuffer, hasFailed;

static void answerManager(uint64_t letter) {
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello: sendLetter(PostManager, LETTER(ManagerHelloToo) | (low >> 16) << 16 | low >> 16); break;
    case ManagerPosts: {
        static int hasCrashes;
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0 && low >> PostCrashes & 1) hasCrashes = 1;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        if (hasCrashes) startPost(PostCrashes);
        sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
        break;
    }
    case ManagerPowerIs: firmwarePower = low & 0xFFFF; break;
    case ManagerOwnPower: ownPower = low & 0xFFFF; break;
    default: break;
    }
}

// Where the firmware writes why it stopped: the first of the maps.
static void answerCrashes(uint64_t letter) {
    if (hasCrashBuffer) { kernelPrint("GPU: the firmware has stopped: %x%x\n", (unsigned)(letter >> 32), (unsigned)letter); hasFailed = 1; return; }
    hasCrashBuffer = 1;
    if (!agreeWithFirmware()) { hasFailed = 1; return; }
    sendLetter(PostCrashes, letter | SEEN_BY_FIRMWARE(gpuStartMaps[0].seen));
}

static void takeLetters(void) {
    uint32_t post;
    uint64_t letter;
    while (!hasFailed && takeLetter(&post, &letter)) {
        if (post == PostManager) answerManager(letter);
        else if (post == PostCrashes) answerCrashes(letter);
    }
}

// MARK: - The firmware's rings

#define COMMAND_BYTES           0x30u
#define RING_ITEMS              256u
#define STATE_WRITTEN           (0x20 / 4)      // in words; the first is what has been read
enum { CommandStart = 0x1A, CommandIsBusy = 0x23 };

static void giveCommand(uint32_t kind) {
    volatile uint32_t *state = hereOf(GPU_COMMANDS_STATE);
    uint32_t place = state[STATE_WRITTEN];
    uint32_t *item = hereOf(GPU_COMMANDS_RING + place * COMMAND_BYTES);
    memset(item, 0, COMMAND_BYTES);
    item[0] = kind;
    settle();
    state[STATE_WRITTEN] = (place + 1) % RING_ITEMS;
    settle();
    sendLetter(PostBells, GPU_LETTER_BELL | BELL_COMMANDS);
}

static int startFirmware(void) {
    uint32_t length = 0;
    const void *clocks = readDeviceTree("arm-io/sgx", "perf-states", &length);
    if (!clocks) { kernelPrint("GPU: this Mac's is not known\n"); return 0; }
    if (length != sizeof gpuStartClocks || memcmp(clocks, gpuStartClocks, length) != 0) { kernelPrint("GPU: its clocks and voltages are others than those X51 knows: it stays off\n"); return 0; }
    writeDevice(GPU_POWER, (readDevice(GPU_POWER) & 0xEFFFFCF0u) | 0xF);
    for (uint32_t waited = 0; (readDevice(GPU_POWER) >> 4 & 15) != 15; waited++) {
        if (waited == 100) { kernelPrint("GPU: no power: %x\n", readDevice(GPU_POWER)); return 0; }
        sleepMilliseconds(1);
    }
    readDevice(GPU_WAKES);
    writeDevice(GPU_WAKES, 0x70001);
    if (!openTables()) { kernelPrint("GPU: the device tree does not say where its memory is\n"); return 0; }
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) | FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | 0x200 | POWER_ON);
    for (uint32_t waited = 0; firmwarePower != POWER_ON || ownPower != POWER_ON; waited++) {
        takeLetters();
        if (hasFailed || waited == 3000) { kernelPrint("GPU: the firmware does not start: power %x %x\n", (unsigned)firmwarePower, (unsigned)ownPower); return 0; }
        sleepMilliseconds(1);
    }
    startPost(PostGpu);
    startPost(PostBells);
    sendLetter(PostGpu, GPU_LETTER_START | SEEN_BY_FIRMWARE(GPU_START_DATA));
    giveCommand(CommandStart);
    giveCommand(CommandIsBusy);
    const volatile uint32_t *state = hereOf(GPU_COMMANDS_STATE);
    for (uint32_t waited = 0; state[0] != state[STATE_WRITTEN]; waited++) {
        takeLetters();
        if (hasFailed || waited == 1000) { kernelPrint("GPU: the firmware takes no commands: %u of %u\n", (unsigned)state[0], (unsigned)state[STATE_WRITTEN]); return 0; }
        sleepMilliseconds(1);
    }
    return 1;
}

// MARK: - A test: one triangle, prepared elsewhere, that the GPU has to draw as another driver had it (-DGPU_TRIANGLE)

#ifdef GPU_TRIANGLE
#include "GpuTriangle.h"
#define JOB_CONTEXT 63u

static void drawTriangle(void) {
    static uint8_t *memory[JOB_BLOCKS];
    uint64_t *low = allocatePages(DEVICE_PAGE_ORDER);
    if (!low) return;
    for (uint32_t index = 0; index < sizeof jobMaps / sizeof *jobMaps; index++) {
        uint8_t **block = &memory[jobMaps[index].block];
        if (!*block) *block = allocatePages(orderForBytes(jobMaps[index].byteCount));
        if (!*block || !showToGpu(jobMaps[index].context ? low : lowTable, jobMaps[index].seen, physicalAddress(*block), jobMaps[index].byteCount, jobMaps[index].bits)) { kernelPrint("GPU test: no memory\n"); return; }
    }
    for (const uint8_t *from = jobBytes; from < jobBytes + sizeof jobBytes;) {
        uint16_t context, count;
        uint64_t seen;
        memcpy(&context, from, 2);
        memcpy(&seen, from + 2, 8);
        memcpy(&count, from + 10, 2);
        for (uint32_t offset = 0; offset < count; offset++) {
            uint8_t *place = hereIn(context ? low : lowTable, seen + offset);
            if (!place) { kernelPrint("GPU test: nothing at %p\n", (void *)seen); return; }
            *place = from[12 + offset];
        }
        from += 12 + count;
    }
    lockRoots();
    roots[2 * JOB_CONTEXT] = physicalAddress(low) | (uint64_t)JOB_CONTEXT << 48 | 1;
    roots[2 * JOB_CONTEXT + 1] = physicalAddress(highTable) | (uint64_t)JOB_CONTEXT << 48 | 1;
    forgetTables();
    unlockRoots();
    uint64_t started = readTimeBase();
    for (uint32_t index = 0; index < sizeof jobSent / sizeof *jobSent; index++) {
        volatile uint32_t *state = hereOf(jobSent[index].state);
        uint32_t place = state[STATE_WRITTEN];
        memcpy(hereOf(jobSent[index].ring + place * COMMAND_BYTES), jobSent[index].bytes, COMMAND_BYTES);
        settle();
        state[STATE_WRITTEN] = (place + 1) % RING_ITEMS;
        settle();
        sendLetter(PostBells, GPU_LETTER_BELL | jobSent[index].bell);
    }
    const volatile uint32_t *shapes = hereOf(jobStamps[0][0]), *pixels = hereOf(jobStamps[1][0]);
    uint64_t limit = started + timeBaseFrequency();
    while ((*shapes != jobStamps[0][1] || *pixels != jobStamps[1][1]) && readTimeBase() < limit && !hasFailed) takeLetters();
    uint32_t microseconds = (uint32_t)((readTimeBase() - started) / (timeBaseFrequency() / 1000000));
    uint64_t sum = 0xCBF29CE484222325ull;
    for (uint32_t offset = 0; offset < JOB_COLOR_BYTES; offset += 4) sum = (sum ^ *(const uint32_t *)hereIn(low, JOB_COLOR + offset)) * 0x100000001B3ull;
    kernelPrint("GPU test: stamps %x of %x and %x of %x after %u us\n", *shapes, (unsigned)jobStamps[0][1], *pixels, (unsigned)jobStamps[1][1], (unsigned)microseconds);
    kernelPrint("GPU test: the triangle is %s\n", sum == JOB_WANTED ? "RIGHT, every pixel of it" : "WRONG");
}
#else
static void drawTriangle(void) {}
#endif

static void runGpu(void) {
    uint32_t started = uptimeMilliseconds();
    isRunning = startFirmware();
    if (isRunning) kernelPrint("GPU: its firmware runs, started in %u ms\n", (unsigned)(uptimeMilliseconds() - started));
    if (isRunning) drawTriangle();
    while (isRunning && !hasFailed) { takeLetters(); sleepMilliseconds(10); }
    endKernelProcess();
}

void startGpu(void) { startKernelProcess("GPU", runGpu); }
