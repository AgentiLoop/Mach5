// The M1's graphics chip. A processor of its own runs Apple's firmware for it, which iBoot has loaded; this starts that,
// and gives it tables of the memory it may see and what it wants to know of this Mac. What it is told, and how, is from m1n1's
// description of it (MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"
#include "GpuStart.h"
#include "GpuJob.h"
#include "DriverKernel.h"

int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context);      // Drivers.c
int volumeIsMounted(void);                                                                                 // Files.c

#define GPU_POWER               0x23B7003F8
#define GPU_REGISTERS           0x204000000
#define GPU_WAKES               (GPU_REGISTERS + 0xD14000)
#define FIRMWARE                0x206400000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_INTERRUPT       578u                    // there is one from it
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
// The interrupt lasts until all are fetched. They are answered later, by whoever waits.
#define KEPT_LETTERS 64u
static struct { uint64_t letter; uint32_t post; } keptLetters[KEPT_LETTERS];
static uint32_t firstLetter, nextLetter, timesHeard, timesTimed;
static const char hearing;                  // those that wait for the chip
static void fetchLetters(void) {
    while (!(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = readWide(LETTERS_IN);
        uint32_t post = (uint32_t)readWide(LETTERS_IN + 8) & 0xFF;
        if (post == PostGpu || nextLetter - firstLetter == KEPT_LETTERS) continue;       // only that something is in the rings
        keptLetters[nextLetter % KEPT_LETTERS].letter = letter;
        keptLetters[nextLetter++ % KEPT_LETTERS].post = post;
    }
}
static void hearChip(void) { fetchLetters(); timesHeard++; wakeSleepers(&hearing); }
static int takeLetter(uint32_t *post, uint64_t *letter) {
    fetchLetters();
    if (firstLetter == nextLetter) return 0;
    *letter = keptLetters[firstLetter % KEPT_LETTERS].letter;
    *post = keptLetters[firstLetter++ % KEPT_LETTERS].post;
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

static void giveCommandWith(uint32_t kind, const uint32_t *words, uint32_t count) {
    volatile uint32_t *state = hereOf(GPU_COMMANDS_STATE);
    uint32_t place = state[STATE_WRITTEN];
    uint32_t *item = hereOf(GPU_COMMANDS_RING + place * COMMAND_BYTES);
    memset(item, 0, COMMAND_BYTES);
    item[0] = kind;
    for (uint32_t index = 0; index < count; index++) item[1 + index] = words[index];
    settle();
    state[STATE_WRITTEN] = (place + 1) % RING_ITEMS;
    settle();
    sendLetter(PostBells, GPU_LETTER_BELL | BELL_COMMANDS);
}

static void giveCommand(uint32_t kind) { giveCommandWith(kind, NULL, 0); }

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
    handleInterrupt(LETTERS_INTERRUPT, hearChip);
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

// MARK: - What the firmware says

#define EVENT_BYTES             0x38u
enum { EventFault = 0, EventDone = 1, EventTimeout = 4, EventWantsMemory = 7, EventBadRing = 8 };
enum { CommandHasMemory = 0x0D };

static void giveCommandWith(uint32_t kind, const uint32_t *words, uint32_t count);

// Nobody reads its log, traces and statistics, but rings must not get full.
static void emptyRing(uint64_t seen) {
    volatile uint32_t *state = hereOf(seen);
    if (state[0] != state[STATE_WRITTEN]) state[0] = state[STATE_WRITTEN];
}

static void takeEvents(void) {
    volatile uint32_t *state = hereOf(GPU_EVENTS_STATE);
    while (state[0] != state[STATE_WRITTEN]) {
        settle();
        const uint32_t *event = hereOf(GPU_EVENTS_RING + state[0] * EVENT_BYTES);
        if (event[0] == EventWantsMemory) giveCommandWith(CommandHasMemory, (uint32_t[]){ 1, event[2], event[1], event[3] }, 4);    // there is no more: it draws in parts
        else if (event[0] != EventDone) {
            kernelPrint("GPU: a drawing failed: event %u, %x %x %x\n", (unsigned)event[0], (unsigned)event[1], (unsigned)event[2], (unsigned)event[3]);
            hasFailed = 1;
        }
        state[0] = (state[0] + 1) % RING_ITEMS;
    }
    for (uint32_t index = 0; index < 6; index++) emptyRing(GPU_LOG_STATE + index * COMMAND_BYTES);
    emptyRing(GPU_TRACE_STATE);
    emptyRing(GPU_COUNTS_STATE);
}

// MARK: - Contexts: each has addresses of its own, and draws one picture after the other

#define ENTRY_USUAL             (1ull << 55 | 1ull << 54 | 1u << 10 | 2u << 2 | 3)
#define SEEN_WRITABLE           (ENTRY_USUAL | 1u << 6)                         // by the firmware
#define SEEN_WORK               (ENTRY_USUAL | 1ull << 53 | 1u << 6)
#define OWN_WRITABLE            (ENTRY_USUAL | 1ull << 53 | 1u << 11)           // by the graphics chip, in this context
#define OWN_PROGRAMS            (OWN_WRITABLE | 1u << 6)

#define KERNEL_PLACE(slot)      (0xFFFFFFA001000000ull + (slot) * 0x100000ull)
#define WORK_PLACE(slot)        (0xFFFFFFA020000000ull + (slot) * 0x100000ull)
#define TIMES_PLACE(slot)       (0xFFFFFFA071000000ull + (slot) * DEVICE_PAGE)
#define OWN_PLACE               0x6000000000ull         // of what a drawing needs besides what the program has
#define PIECES_PLACE            0x6100000000ull
#define EMPTY_PLACE             0x6FFFFF8000ull
#define PROGRAMS_PLACE          0x1100000000ull
#define BLOCKS                  16u
#define LISTS_BYTES             0x18000u
#define JOB_PLACE               0xC000u         // in the first piece, after GpuRendererMemory
#define JOB_BYTES               0x8000u
_Static_assert(sizeof(GpuRendererMemory) <= JOB_PLACE, "there is room");
#define PIECE_ALIGNMENT         0x8000u

typedef struct {
    uint64_t *low;
    GpuRenderer renderer;
    GpuRendererMemory *here;
    uint8_t *kernel, *work, *times, *pieces;
    uint32_t piecesOrder, clustersBytes, jobCount;
    int hasPieces;
} GpuContext;

static int showBlock(GpuContext *context, uint64_t seen, const void *memory, uint32_t byteCount, uint64_t bits) { return showToGpu(context->low, seen, physicalAddress(memory), byteCount, bits); }

static int openContext(GpuContext *context, uint32_t slot) {
    uint32_t kernelBytes = JOB_PLACE + JOB_BYTES, ownBytes = LISTS_BYTES + BLOCKS * GPU_BLOCK_BYTES;
    uint8_t *own = allocatePages(orderForBytes(ownBytes)), *empty = allocatePages(DEVICE_PAGE_ORDER);
    *context = (GpuContext){ .low = allocatePages(DEVICE_PAGE_ORDER), .kernel = allocatePages(orderForBytes(kernelBytes)), .work = allocatePages(DEVICE_PAGE_ORDER), .times = allocatePages(DEVICE_PAGE_ORDER) };
    if (!own || !empty || !context->low || !context->kernel || !context->work || !context->times) return 0;
    context->here = (GpuRendererMemory *)context->kernel;
    context->renderer = (GpuRenderer){ .context = 1 + slot, .slot = slot, .eventShapes = slot * 2, .eventPixels = slot * 2 + 1, .programs = PROGRAMS_PLACE,
        .shapesStatistics = GPU_SHAPES_STATISTICS, .pixelsStatistics = GPU_PIXELS_STATISTICS };
    if (!showBlock(context, KERNEL_PLACE(slot), context->kernel, kernelBytes, SEEN_WRITABLE) || !showBlock(context, WORK_PLACE(slot), context->work, DEVICE_PAGE, SEEN_WORK)
        || !showBlock(context, TIMES_PLACE(slot), context->times, DEVICE_PAGE, SEEN_WRITABLE) || !showBlock(context, OWN_PLACE, own, ownBytes, OWN_WRITABLE)
        || !showBlock(context, EMPTY_PLACE, empty, DEVICE_PAGE, OWN_WRITABLE)) return 0;
    makeGpuRenderer(&context->renderer, context->here, KERNEL_PLACE(slot), (uint32_t *)own, OWN_PLACE, (uint32_t *)(own + GPU_PAGE_LIST_BYTES), OWN_PLACE + GPU_PAGE_LIST_BYTES, OWN_PLACE + LISTS_BYTES, BLOCKS);
    lockRoots();
    uint64_t identifier = (uint64_t)context->renderer.context << 48;
    roots[2 * context->renderer.context] = physicalAddress(context->low) | identifier | 1;
    roots[2 * context->renderer.context + 1] = physicalAddress(highTable) | identifier | 1;
    forgetTables();
    unlockRoots();
    return 1;
}

// Memory for the parts of a drawing whose size depends on the picture's. It stays for the next.
static int placePieces(GpuContext *context, const GpuPicture *picture, GpuJob *job) {
    uint32_t place = 0, clusters = gpuClustersBytes(picture);
    for (uint32_t piece = GpuPieceTiles; piece <= GPU_PIECES; piece++) {
        uint32_t byteCount = piece == GPU_PIECES ? clusters : gpuPieceBytes(picture, piece);
        uint64_t seen = byteCount ? PIECES_PLACE + place : 0;
        if (piece == GPU_PIECES) context->renderer.clusters = seen; else job->seen[piece] = seen;
        place = (place + byteCount + PIECE_ALIGNMENT - 1) & ~(PIECE_ALIGNMENT - 1);
    }
    uint32_t order = orderForBytes(place), isNew = !context->hasPieces || order > context->piecesOrder;
    if (isNew) {
        uint8_t *pieces = allocatePages(order);
        if (!pieces || !showBlock(context, PIECES_PLACE, pieces, PAGE_SIZE << order, OWN_WRITABLE)) return 0;
        forgetTables();
        if (context->hasPieces) releasePages(context->pieces, context->piecesOrder);
        context->pieces = pieces;
        context->piecesOrder = order;
        context->hasPieces = 1;
    }
    if (isNew || clusters != context->clustersBytes) memset(context->pieces + (context->renderer.clusters - PIECES_PLACE), 0, clusters);
    context->clustersBytes = clusters;
    job->here[GpuPieceSamplers] = context->pieces + (job->seen[GpuPieceSamplers] - PIECES_PLACE);
    memset(job->here[GpuPieceSamplers], 0, gpuPieceBytes(picture, GpuPieceSamplers));
    memset(context->pieces + (job->seen[GpuPieceTiles] - PIECES_PLACE), 0, gpuPieceBytes(picture, GpuPieceTiles));
    memset(context->pieces + (job->seen[GpuPieceHeap] - PIECES_PLACE), 0, gpuPieceBytes(picture, GpuPieceHeap));
    return 1;
}

static void addWork(GpuContext *context, uint32_t which, uint64_t work) {
    volatile uint32_t *written = which == GpuShapes ? &context->here->shapesPointers.cpu_wptr : &context->here->pixelsPointers.cpu_wptr;
    uint32_t place = *written;
    context->here->rings[which][place] = work;
    settle();
    *written = (place + 1) % GPU_QUEUE_LENGTH;
}

static void runQueue(GpuContext *context, uint32_t which, int isNew) {
    volatile uint32_t *state = hereOf(which == GpuShapes ? GPU_SHAPES_STATE : GPU_PIXELS_STATE);
    uint32_t place = state[STATE_WRITTEN];
    GpuRunCmdQueueMsg *message = hereOf((which == GpuShapes ? GPU_SHAPES_RING : GPU_PIXELS_RING) + place * COMMAND_BYTES);
    *message = (GpuRunCmdQueueMsg){ .queue_type = which, .cmdqueue_addr = which == GpuShapes ? context->renderer.shapesQueue : context->renderer.pixelsQueue,
        .head = which == GpuShapes ? context->here->shapesPointers.cpu_wptr : context->here->pixelsPointers.cpu_wptr,
        .event_number = which == GpuShapes ? context->renderer.eventShapes : context->renderer.eventPixels, .new_queue = (uint32_t)isNew };
    settle();
    state[STATE_WRITTEN] = (place + 1) % RING_ITEMS;
    settle();
    sendLetter(PostBells, GPU_LETTER_BELL | (1u << 2 | which));
}

// Draws a picture and waits until it is there. 0 or an error; after an error the graphics chip is not used any more.
#define DRAWING_MILLISECONDS 2000u
static uint64_t ticksAtWork;
static uint32_t drawingCount;
static int drawPicture(GpuContext *context, const GpuPicture *picture) {
    static const uint16_t places[] = { [GpuPieceDescription] = 0, [GpuPieceDescriptionMore] = 0x80, [GpuPieceWait] = 0x100, [GpuPieceBegin] = 0x180, [GpuPieceTimes] = 0x200, [GpuPiecePixelsSteps] = 0x1000, [GpuPieceShapesSteps] = 0x2000 };
    uint32_t slot = context->renderer.slot;
    GpuJob job = { .isFirst = context->jobCount == 0 };
    if (!isRunning || hasFailed) return -X51ErrorDevice;
    if (!placePieces(context, picture, &job)) return -X51ErrorOutOfMemory;
    memset(context->kernel + JOB_PLACE, 0, JOB_BYTES);
    memset(context->work, 0, DEVICE_PAGE);
    for (uint32_t piece = 0; piece <= GpuPieceTimes; piece++) {
        int isWork = piece == GpuPiecePixels || piece == GpuPieceShapes;
        uint32_t offset = isWork ? (piece == GpuPieceShapes) * 0x1000u : places[piece];
        job.here[piece] = isWork ? context->work + offset : context->kernel + JOB_PLACE + offset;
        job.seen[piece] = isWork ? WORK_PLACE(slot) + offset : KERNEL_PLACE(slot) + JOB_PLACE + offset;
    }
    // This the graphics chip itself uses.
    job.seen[GpuPieceDescriptionMore] = job.seen[GpuPieceHeap] + 0x400;
    job.seen[GpuPieceUserTimes] = TIMES_PLACE(slot);
    context->jobCount++;
    job.shapesStamp = (GPU_SHAPES_STAMP | slot << 16) + context->jobCount * 0x100;
    job.pixelsStamp = (GPU_PIXELS_STAMP | slot << 16) + context->jobCount * 0x100;
    job.pixelsStampBefore = job.pixelsStamp - 0x100;
    context->here->counter.count++;
    context->here->eventCount += 2;
    makeGpuJob(&job, &context->renderer, picture);
    addWork(context, GpuPixels, job.seen[GpuPieceWait]);
    addWork(context, GpuPixels, job.seen[GpuPiecePixels]);
    if (job.isFirst) addWork(context, GpuShapes, job.seen[GpuPieceBegin]);
    addWork(context, GpuShapes, job.seen[GpuPieceShapes]);
    runQueue(context, GpuPixels, job.isFirst);
    runQueue(context, GpuShapes, job.isFirst);

    const volatile uint32_t *shapes = &context->here->shapesStamp, *pixels = &context->here->pixelsStamp;
    uint64_t now = readTimeBase(), limit = now + ticksFromMilliseconds(DRAWING_MILLISECONDS);
    while (*shapes != job.shapesStamp || *pixels != job.pixelsStamp) {
        takeLetters();
        takeEvents();
        now = readTimeBase();
        if (hasFailed || now > limit) {
            kernelPrint("GPU: a drawing is not done: %x of %x, %x of %x\n", (unsigned)*shapes, (unsigned)job.shapesStamp, (unsigned)*pixels, (unsigned)job.pixelsStamp);
            hasFailed = 1;
            return -X51ErrorDevice;
        }
        if (*shapes == job.shapesStamp && *pixels == job.pixelsStamp) break;
        uint32_t heard = timesHeard;
        sleepOn(&hearing, 0, now + ticksFromMilliseconds(1));
        timesTimed += heard == timesHeard;
    }
    settle();
    takeEvents();
    const volatile uint64_t *times = job.here[GpuPieceTimes];      // when it began and ended with the pixels, and with the shapes
    if (times[2] && times[1] > times[2]) ticksAtWork += times[1] - times[2];
    drawingCount++;
    return 0;
}

// MARK: - A test (-DGPU_TEST): pictures whose programs and commands were made elsewhere, and what they have to look like

#ifdef GPU_TEST
#include "GpuTest.h"

// Pixels lie in squares of 64, and in those in the order of their coordinates' bits by turns.
static uint32_t placeOfPixel(uint32_t x, uint32_t y, uint32_t width) {
    uint32_t place = 0;
    for (uint32_t bit = 0; bit < 6; bit++) place |= (x >> bit & 1) << 2 * bit | (y >> bit & 1) << (2 * bit + 1);
    return (y / 64 * ((width + 63) / 64) + x / 64) * 4096 + place;
}

static void testDrawing(void) {
    static GpuContext contexts[sizeof tests / sizeof *tests];
    for (uint32_t number = 0; number < sizeof tests / sizeof *tests; number++) {
        const GpuPicture *picture = &tests[number].picture;
        GpuContext *context = &contexts[number];
        uint8_t *color = NULL;
        if (!openContext(context, AGX_CONTEXTS + number)) { kernelPrint("GPU test %u: no memory\n", (unsigned)number); return; }
        for (uint32_t index = 0; index < tests[number].bindCount; index++) {
            uint64_t seen = tests[number].binds[index].seen;
            uint32_t byteCount = tests[number].binds[index].byteCount;
            uint8_t *memory = allocatePages(orderForBytes(byteCount));
            if (!memory || !showBlock(context, seen, memory, byteCount, seen >> 32 == PROGRAMS_PLACE >> 32 ? OWN_PROGRAMS : OWN_WRITABLE)) { kernelPrint("GPU test %u: no memory\n", (unsigned)number); return; }
            if (seen == picture->color) color = memory;
        }
        for (const uint8_t *from = tests[number].bytes; from < tests[number].bytes + tests[number].byteCount;) {
            uint64_t seen;
            uint16_t count;
            memcpy(&seen, from, 8);
            memcpy(&count, from + 8, 2);
            for (uint32_t offset = 0; offset < count; offset++) *(uint8_t *)hereIn(context->low, seen + offset) = from[10 + offset];
            from += 10 + count;
        }
        forgetTables();
        for (uint32_t round = 1; round <= 3; round++) {
            memset(color, 0xEE, (uint32_t)picture->colorBytes);
            uint64_t started = readTimeBase();
            int status = drawPicture(context, picture);
            uint32_t microseconds = (uint32_t)((readTimeBase() - started) / (timeBaseHertz / 1000000));
            uint64_t sum = 0xCBF29CE484222325ull;
            for (uint32_t y = 0; y < picture->height; y++) for (uint32_t x = 0; x < picture->width; x++) sum = (sum ^ ((const uint32_t *)color)[placeOfPixel(x, y, picture->width)]) * 0x100000001B3ull;
            kernelPrint("GPU test %u, drawing %u: %u x %u, %s, %u us\n", (unsigned)number, (unsigned)round, (unsigned)picture->width, (unsigned)picture->height,
                        status < 0 ? "FAILED" : sum == tests[number].wanted ? "every pixel right" : "WRONG", (unsigned)microseconds);
            if (status < 0) return;
        }
    }
}
#else
static void testDrawing(void) {}
#endif

// MARK: - What programs see: /dev/agx0 and so on (Shared/AgxGpu.h)

#define SHOWN_LIMIT 128u
typedef struct { uint8_t *memory; uint64_t address; uint32_t byteCount; } Shown;        // byteCount 0: free
typedef struct { GpuContext context; int isMade, isOpen; Shown shown[SHOWN_LIMIT]; } Client;
static Client clients[AGX_CONTEXTS];    // a context stays when its program goes: the firmware knows it, and the next gets it
static int isDrawing;                   // for one of them; others wait

static int beginTurn(void) {
    while (isDrawing) { int status = sleepOn(&isDrawing, 1, 0); if (status < 0) return status; }
    isDrawing = 1;
    return 0;
}
static void endTurnOfClient(void) { isDrawing = 0; wakeSleepers(&isDrawing); }

static int showShare(Client *client, const AgxOrder *order) {
    if (!order->byteCount || order->byteCount % DEVICE_PAGE || order->address % DEVICE_PAGE || order->address < AGX_START || order->address >= AGX_END || order->byteCount > AGX_END - order->address) return -X51ErrorInvalid;
    Shown *free = NULL;
    for (Shown *shown = client->shown; shown < client->shown + SHOWN_LIMIT; shown++) {
        if (!shown->byteCount) { if (!free) free = shown; continue; }
        if (order->address < shown->address + shown->byteCount && shown->address < order->address + order->byteCount) return -X51ErrorExists;
    }
    if (!free) return -X51ErrorOutOfMemory;
    uint8_t *memory = holdShareAt((const void *)(uintptr_t)order->memory, order->byteCount);
    if (!memory) return -X51ErrorBadAddress;
    if (physicalAddress(memory) % DEVICE_PAGE) { releaseShareAt(memory); return -X51ErrorInvalid; }
    int isPrograms = order->address >> 32 == AGX_PROGRAMS >> 32;
    if (!showBlock(&client->context, order->address, memory, order->byteCount, isPrograms ? OWN_PROGRAMS : OWN_WRITABLE)) {
        for (uint32_t offset = 0; offset < order->byteCount; offset += DEVICE_PAGE) { uint64_t *entry = entryOf(client->context.low, order->address + offset); if (entry) *entry = 0; }
        forgetTables();
        releaseShareAt(memory);
        return -X51ErrorOutOfMemory;
    }
    forgetTables();
    *free = (Shown){ memory, order->address, order->byteCount };
    return 0;
}

static void hideShare(Client *client, Shown *shown) {
    for (uint32_t offset = 0; offset < shown->byteCount; offset += DEVICE_PAGE) *entryOf(client->context.low, shown->address + offset) = 0;
    forgetTables();
    if (!hasFailed) releaseShareAt(shown->memory);      // else the chip may still be at it: nobody else gets that memory
    shown->byteCount = 0;
}

static int obey(Client *client, const AgxOrder *order) {
    if (hasFailed) return -X51ErrorDevice;
    if (order->kind == AgxShow) return showShare(client, order);
    if (order->kind == AgxHide) {
        for (Shown *shown = client->shown; shown < client->shown + SHOWN_LIMIT; shown++) if (shown->byteCount && shown->address == order->address) { hideShare(client, shown); return 0; }
        return -X51ErrorNotFound;
    }
    const GpuPicture *picture = &order->picture;
    if (order->kind != AgxDraw || !picture->width || !picture->height || picture->width > AGX_LARGEST || picture->height > AGX_LARGEST) return -X51ErrorInvalid;
    if (!order->byteCount) return drawPicture(&client->context, picture);
    if (order->byteCount % DEVICE_PAGE) return -X51ErrorInvalid;
    uint8_t *window = holdShareAt((const void *)(uintptr_t)order->memory, order->byteCount);
    if (!window) return -X51ErrorBadAddress;
    int status = physicalAddress(window) % DEVICE_PAGE ? -X51ErrorInvalid : showBlock(&client->context, AGX_AIM, window, order->byteCount, OWN_WRITABLE) ? 0 : -X51ErrorOutOfMemory;
    if (status == 0) {
        forgetTables();
        status = drawPicture(&client->context, picture);
    }
    if (hasFailed) return status;                   // the chip may still be at it: nobody else gets that memory
    for (uint32_t offset = 0; offset < order->byteCount; offset += DEVICE_PAGE) { uint64_t *entry = entryOf(client->context.low, AGX_AIM + offset); if (entry) *entry = 0; }
    forgetTables();
    releaseShareAt(window);
    return status;
}

static int readTimes(void *place, DeviceRequest *request) {
    char text[120];
    (void)place;
    uint32_t each = timeBaseHertz / 1000000;
    formatText(text, sizeof text, "busy %u of %u us, %u drawings, heard %u, timed %u\n", (unsigned)(ticksAtWork / each), (unsigned)(readTimeBase() / each), (unsigned)drawingCount, (unsigned)timesHeard, (unsigned)timesTimed);
    uint32_t length = (uint32_t)strlen(text), start = *request->position < length ? *request->position : length, count = length - start < request->byteCount ? length - start : request->byteCount;
    memcpy(request->bytes, text + start, count);
    *request->position += count;
    return (int)count;
}

static int writeClient(void *place, DeviceRequest *request) {
    AgxOrder order;
    if (request->byteCount != sizeof order) return -X51ErrorInvalid;
    memcpy(&order, request->bytes, sizeof order);
    int status = beginTurn();
    if (status < 0) return status;
    status = obey(place, &order);
    endTurnOfClient();
    return status < 0 ? status : (int)sizeof order;
}

static int openClient(void *place) {
    Client *client = place;
    if (client->isOpen) return -X51ErrorBusy;
    if (hasFailed) return -X51ErrorDevice;
    client->isOpen = 1;
    int status = beginTurn();
    if (status == 0) {
        if (!client->isMade) client->isMade = openContext(&client->context, (uint32_t)(client - clients));
        if (!client->isMade) status = -X51ErrorOutOfMemory;
        endTurnOfClient();
    }
    if (status < 0) client->isOpen = 0;
    return status;
}

static void closeClient(void *place) {
    Client *client = place;
    while (isDrawing) sleepOn(&isDrawing, 0, 0);
    isDrawing = 1;
    for (Shown *shown = client->shown; shown < client->shown + SHOWN_LIMIT; shown++) if (shown->byteCount) hideShare(client, shown);
    endTurnOfClient();
    client->isOpen = 0;
}

static void publishClients(void) {
    static const DeviceCalls calls = { .write = writeClient, .open = openClient, .close = closeClient };
    static const DeviceCalls timesCalls = { .read = readTimes };
    while (!volumeIsMounted()) sleepMilliseconds(10);
    publishOwnDevice("agxtimes", 0444, &timesCalls, NULL);
    for (uint32_t index = 0; index < AGX_CONTEXTS; index++) {
        char name[] = "agx0";
        name[3] = (char)('0' + index);
        int status = publishOwnDevice(name, 0666, &calls, &clients[index]);
        if (status < 0) kernelPrint("GPU: no /dev/%s: error %d\n", name, -status);
    }
}

static void runGpu(void) {
    uint32_t started = uptimeMilliseconds();
    isRunning = startFirmware();
    if (isRunning) kernelPrint("GPU: its firmware runs, started in %u ms\n", (unsigned)(uptimeMilliseconds() - started));
    if (isRunning) testDrawing();
    if (isRunning && !hasFailed) publishClients();
    while (isRunning && !hasFailed) { takeLetters(); takeEvents(); sleepMilliseconds(10); }
    endKernelProcess();
}

void startGpu(void) { startKernelProcess("GPU", runGpu); }
