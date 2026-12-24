// The Raspberry Pi 5's GPU, a VideoCore VII ("V3D 7.1"): the first step of a Facet for the Pi. Reading
// /dev/gpu switches it on, has it fill a picture of 1920 x 1080 with one color, three times, looks at every pixel, and
// tells how it went. ../../gpu.sh brings this driver to a Pi over the network.
//
//   driver load gpu.driver; cat /dev/gpu
//
// Commands and registers are those of Mesa's description of the hardware (src/broadcom, MIT licence).
#include "Driver.h"

#define HUB                     0x1002000000
#define CORE                    0x1002008000
#define SLEEP                   0x1002030800    // what lets it sleep, and wakes it
#define POWER                   0x107D200000
#define POWER_GRAPHICS          (POWER + 0x10C)
#define POWER_RESET             (POWER + 0x304)
#define POWER_PASSWORD          0x5A000000u
#define POWER_NOT_RESET         0x40u

#define HUB_IDENTITY(number)    (HUB + 0x08 + (number) * 4)
#define HUB_CAUSES              (HUB + 0x50)
#define HUB_CAUSES_CLEAR        (HUB + 0x58)
#define HUB_CAUSES_HIDE         (HUB + 0x60)
#define MAP_CACHE               (HUB + 0x1000)
#define MAP_CONTROL             (HUB + 0x1200)
#define MAP_TABLE               (HUB + 0x1204)
#define MAP_FAULT_PART          (HUB + 0x122C)
#define MAP_FAULT_PAGE          (HUB + 0x1230)
#define MAP_FAULT_ADDRESS       (HUB + 0x1234)
#define MAP_INFORMATION         (HUB + 0x1238)
#define MAP_SETTINGS            0x060D0C01u     // on; what is not in the table, or not to be written, is refused

#define CORE_IDENTITY(number)   (CORE + (number) * 4)
#define CORE_SLICE_CACHES       (CORE + 0x24)
#define CORE_CACHE              (CORE + 0x30)
#define CORE_CACHE_START        (CORE + 0x34)
#define CORE_CACHE_END          (CORE + 0x38)
#define CORE_CAUSES             (CORE + 0x50)
#define CORE_CAUSES_CLEAR       (CORE + 0x58)
#define CORE_CAUSES_HIDE        (CORE + 0x60)
#define CAUSE_PICTURE_DONE      1u
#define LIST_STATE              (CORE + 0x104)
#define LIST_PLACE              (CORE + 0x114)
#define LIST_START              (CORE + 0x164)
#define LIST_END                (CORE + 0x16C)  // writing it starts the drawing
#define BUS_STATE               (CORE + 0x600)
#define BUS_SETTINGS            (CORE + 0x604)
#define CORE_ERRORS             (CORE + 0xF20)

#define CLOCK_GPU 5u
#define TAG_CLOCK_ON            0x00038001u
#define TAG_CLOCK_STATE         0x00030001u
#define TAG_CLOCK_MOST          0x00030004u
#define TAG_CLOCK_SET           0x00038002u
#define TAG_CLOCK_MEASURED      0x00030047u

#define PAGE_BYTES              4096u
#define TABLE_BYTES             (4u << 20)      // an entry for each page of the GPU's 4 GB
#define ENTRY_USABLE            0x30000000u     // to be read and written
#define LIST_ADDRESS            0x00100000u     // where the GPU sees them; 0 means nothing to it
#define TILES_ADDRESS           0x00200000u
#define PICTURE_ADDRESS         0x01000000u

#define WIDTH 1920u
#define HEIGHT 1080u
#define PICTURE_BYTES           (WIDTH * HEIGHT * 4)
#define GUARD_BYTES             PAGE_BYTES      // behind the picture: nothing may be written there
#define TILES_BYTES             (64u << 10)
#define BEFORE                  0x13579BDFu
#define ROUNDS 3u

static char text[3000];
static uint32_t length;
// Also on the console, where it can still be read if X51 stops.
#define say(...) do { uint32_t before = length; length += (uint32_t)formatText(text + length, sizeof text - length, __VA_ARGS__); print("GPU: %s", text + before); } while (0)

static uint32_t *table, *picture;
static uint8_t *list, *tiles, *faultPage;
static uint32_t listLength;
static int isOn, isTesting;

// MARK: - Errors of the bus. What goes wrong with a write is told some time later, and stops X51 in whatever runs
// then. This processor (its RAS extension) can take such an error off right away, so it is asked after each access.

static const uint32_t takeErrorCode[] = {
    0xD5033F9F,     // dsb sy
    0xD503221F,     // esb: an error that waits goes into disr_el1
    0xD538C120,     // mrs x0, disr_el1
    0xD518C13F,     // msr disr_el1, xzr
    0xD538C101,     // mrs x1, isr_el1: is one still waiting?
    0x92780021,     // and x1, x1, #0x100
    0xAA018000,     // orr x0, x0, x1, lsl #32
    0xD65F03C0      // ret
};
#define ERROR_LIMIT 4u
static uint32_t errorCount;

static void checkBus(const char *what, uint64_t address, uint32_t value) {
    uint64_t error = ((uint64_t (*)(void))(uintptr_t)takeErrorCode)();
    if (!(error >> 31)) return;
    errorCount++;
    say("BUS ERROR %u: %s %x%x, value %x: %x%s\n", errorCount, what, (uint32_t)(address >> 32), (uint32_t)address, value, (uint32_t)error, error >> 32 ? ", and it stays" : "");
}
static uint32_t readChecked(uint64_t address) {
    uint32_t value = readRegister(address);
    checkBus("reading", address, value);
    return value;
}
static void writeChecked(uint64_t address, uint32_t value) {
    writeRegister(address, value);
    waitMicroseconds(3);
    checkBus("writing", address, value);
}
#define readRegister readChecked
#define writeRegister writeChecked

// MARK: - The commands: a byte that says which, and then numbers of so many bits, one after another

static void beginCommand(uint32_t code, uint32_t byteCount) {
    memset(list + listLength, 0, byteCount);
    list[listLength] = (uint8_t)code;
    listLength += byteCount;
}
// In the last command, whose byteCount this is: `first` counts from behind the byte that says which it is.
static void put(uint32_t byteCount, uint32_t first, uint32_t width, uint32_t value) {
    uint8_t *command = list + listLength - byteCount + 1;
    for (uint32_t bit = 0; bit < width; bit++) if (value >> bit & 1) command[(first + bit) / 8] |= (uint8_t)(1u << (first + bit) % 8);
}

// Every tile of 64 x 64 pixels begins with this color and goes into the picture.
static void makeList(uint32_t color) {
    uint32_t across = (WIDTH + 63) / 64, down = (HEIGHT + 63) / 64, wide = 2, high = 2;    // tiles are given out in squares of four
    uint32_t acrossSquares = (across + wide - 1) / wide, downSquares = (down + high - 1) / high;
    listLength = 0;
    // What is done for each tile, called from the list below.
    beginCommand(125, 1);                       // the tile whose turn it is
    beginCommand(26, 1);                        // nothing to be loaded
    beginCommand(29, 13);                       // store
    put(13, 0, 4, 0);                           // the first color
    put(13, 4, 3, 0);                           // as rows
    put(13, 12, 6, 27);                         // 4 bytes: red, green, blue, alpha
    put(13, 28, 20, WIDTH * 4);
    put(13, 64, 32, PICTURE_ADDRESS);
    beginCommand(27, 1);                        // the tile is finished
    beginCommand(18, 1);                        // back
    uint32_t tileEnd = listLength;
    while (listLength % 64) list[listLength++] = 1;     // nothing

    beginCommand(121, 9);                       // what is common to all
    put(9, 0, 3, 0);
    put(9, 8, 16, WIDTH);
    put(9, 24, 16, HEIGHT);
    put(9, 46, 1, 1);                           // no early depth test
    put(9, 52, 3, 3);                           // tiles of 64
    put(9, 55, 3, 3);                           // by 64
    beginCommand(121, 9);                       // the first color
    put(9, 0, 3, 2);
    put(9, 18, 7, 64 / 2 - 1);                  // how far it is from two rows of a tile to the next two
    put(9, 27, 5, 8);                           // 8 bits each, from 0 to 1
    put(9, 32, 32, color);
    beginCommand(121, 9);                       // depth and stencil, which end the settings
    put(9, 0, 4, 1);
    put(9, 16, 32, 0x3F800000);
    beginCommand(126, 2);
    put(2, 2, 1, 1);
    beginCommand(123, 5);                       // the lists of what is in each tile, if there were any
    put(5, 6, 26, TILES_ADDRESS >> 6);
    beginCommand(122, 9);
    put(9, 0, 8, wide - 1);
    put(9, 8, 8, high - 1);
    put(9, 16, 8, acrossSquares);
    put(9, 24, 8, downSquares);
    put(9, 32, 12, across);
    put(9, 44, 12, down);
    // Twice a tile that is not stored: the memory of the tiles is cleared, and takes its new settings.
    for (uint32_t turn = 0; turn < 2; turn++) {
        beginCommand(124, 4);
        beginCommand(26, 1);
        beginCommand(29, 13);
        put(13, 0, 4, 8);
        if (turn == 0) beginCommand(25, 1);     // clear
        beginCommand(27, 1);
    }
    beginCommand(19, 1);
    beginCommand(20, 9);
    put(9, 0, 32, LIST_ADDRESS);
    put(9, 32, 32, LIST_ADDRESS + tileEnd);
    for (uint32_t y = 0; y < downSquares; y++) for (uint32_t x = 0; x < acrossSquares; x++) {
        beginCommand(23, 3);
        put(3, 0, 8, x);
        put(3, 8, 8, y);
    }
    beginCommand(13, 1);                        // the end
}
#define FIRST_COMMAND 64u                       // behind what is done for each tile

// MARK: - The GPU

// Until these bits of a register are as wanted: 1, or 0 after so many milliseconds.
static int waitFor(uint64_t address, uint32_t bits, uint32_t wanted, uint32_t milliseconds) {
    uint64_t start = uptimeMicroseconds();
    while ((readRegister(address) & bits) != wanted) {
        if (errorCount >= ERROR_LIMIT) return 0;
        uint64_t passed = uptimeMicroseconds() - start;
        if (passed > (uint64_t)milliseconds * 1000) return 0;
        if (passed > 20000) sleepMilliseconds(10); else waitMicroseconds(2);
    }
    return 1;
}

static void changePower(uint64_t address, uint32_t cleared, uint32_t set) {
    writeRegister(address, POWER_PASSWORD | (((readRegister(address) & 0xFFFFFF) & ~cleared) | set));
}

static int switchOn(void) {
    uint32_t clock[3] = { CLOCK_GPU, 1, 0 }, most[2] = { CLOCK_GPU, 0 }, found[2] = { CLOCK_GPU, 0 };
    checkBus("before", 0, 0);
    askFirmware(TAG_CLOCK_STATE, found, 2);
    int status = askFirmware(TAG_CLOCK_ON, clock, 2);
    if (status == 0) status = askFirmware(TAG_CLOCK_MOST, most, 2);
    if (status < 0) { say("clock: error %d\n", -status); return 0; }
    clock[0] = CLOCK_GPU; clock[1] = most[1]; clock[2] = 0;
    status = askFirmware(TAG_CLOCK_SET, clock, 3);
    uint32_t measured[2] = { CLOCK_GPU, 0 }, state[2] = { CLOCK_GPU, 0 };
    askFirmware(TAG_CLOCK_STATE, state, 2);
    askFirmware(TAG_CLOCK_MEASURED, measured, 2);
    say("clock: was %x, now %x, at most %u MHz, set to %u, measured %u, error %d\n", found[1], state[1], most[1] / 1000000, clock[1] / 1000000, measured[1] / 1000000, -status);

    say("power: found %x, reset %x\n", readRegister(POWER_GRAPHICS), readRegister(POWER_RESET));
    if (!(readRegister(POWER_GRAPHICS) & 1)) {
        int isUp = 0;
        for (uint32_t strength = 0; strength < 4 && !isUp; strength++) {    // not too much at once
            changePower(POWER_GRAPHICS, 3u << 13, strength << 13 | 1);
            isUp = waitFor(POWER_GRAPHICS, 2, 2, 1);
        }
        if (!isUp) { say("power: it does not come: %x\n", readRegister(POWER_GRAPHICS)); changePower(POWER_GRAPHICS, 3u << 13 | 1, 0); return 0; }
        changePower(POWER_GRAPHICS, 0, 4);
        changePower(POWER_GRAPHICS, 0, 8);
        if (!waitFor(POWER_GRAPHICS, 16, 16, 1)) { say("power: its memory is not ready: %x\n", readRegister(POWER_GRAPHICS)); return 0; }
        changePower(POWER_GRAPHICS, 0, 32);
    }
    changePower(POWER_RESET, POWER_NOT_RESET, 0);
    waitMicroseconds(10);
    changePower(POWER_RESET, 0, POWER_NOT_RESET);
    waitMicroseconds(10);
    say("power: now %x, reset %x\n", readRegister(POWER_GRAPHICS), readRegister(POWER_RESET));

    uint32_t slept = 0, identity = 0;
    if (errorCount) return 0;
    say("asking it\n");
    if (!tryRegister(SLEEP + 0x400, &slept)) { say("it does not answer\n"); return 0; }
    writeRegister(SLEEP + 0x400, 1u << 29);     // awake
    int isAwake = waitFor(SLEEP + 0x400, 15, 0, 100);
    writeRegister(SLEEP, 4);                    // and begins anew
    uint64_t start = uptimeMicroseconds();
    while ((readRegister(SLEEP) & 15) == 10 || (readRegister(SLEEP) & 15) == 11) if (uptimeMicroseconds() - start > 100000) break;
    say("sleep: was %x, awake %d, now %x %x\n", slept, isAwake, readRegister(SLEEP + 0x400), readRegister(SLEEP));
    isOn = 1;
    if (errorCount) return 0;
    if (!tryRegister(HUB_IDENTITY(0), &identity)) { say("its hub does not answer\n"); return 0; }
    uint32_t second = readRegister(HUB_IDENTITY(1));
    say("identity: %x %x %x %x, core %x %x %x, map %x\n", identity, second, readRegister(HUB_IDENTITY(2)), readRegister(HUB_IDENTITY(3)),
        readRegister(CORE_IDENTITY(0)), readRegister(CORE_IDENTITY(1)), readRegister(CORE_IDENTITY(2)), readRegister(MAP_INFORMATION));
    say("version %u.%u, %u core\n", second & 15, second >> 4 & 15, second >> 8 & 15);
    if ((second & 0xFF) != 0x17) { say("that is not the one this driver is for\n"); return 0; }
    return !errorCount;
}

static void switchOff(void) {
    if (!isOn) return;
    writeRegister(CORE_CAUSES_HIDE, ~0u);
    writeRegister(BUS_SETTINGS, 2);             // nothing more goes to memory
    if (!waitFor(BUS_STATE, 0x7F7F0008, 0, 100)) say("the bus does not rest: %x\n", readRegister(BUS_STATE));
    changePower(POWER_RESET, POWER_NOT_RESET, 0);
    isOn = 0;
}

static void map(uint32_t address, const void *memory, uint32_t byteCount) {
    uint32_t page = (uint32_t)(physicalAddress(memory) / PAGE_BYTES);
    for (uint32_t index = 0; index < (byteCount + PAGE_BYTES - 1) / PAGE_BYTES; index++) table[address / PAGE_BYTES + index] = ENTRY_USABLE | (page + index);
}

static int startMap(void) {
    memset(table, 0, TABLE_BYTES);
    map(LIST_ADDRESS, list, PAGE_BYTES);
    map(TILES_ADDRESS, tiles, TILES_BYTES);
    map(PICTURE_ADDRESS, picture, PICTURE_BYTES);
    settleMemory(table, TABLE_BYTES);
    writeRegister(MAP_TABLE, (uint32_t)(physicalAddress(table) / PAGE_BYTES));
    writeRegister(MAP_CONTROL, MAP_SETTINGS);
    writeRegister(MAP_FAULT_PAGE, (uint32_t)(physicalAddress(faultPage) / PAGE_BYTES) | 1u << 31);
    writeRegister(MAP_CACHE, 3);
    int isEmpty = waitFor(MAP_CACHE, 4, 0, 100);
    writeRegister(MAP_CONTROL, readRegister(MAP_CONTROL) | 4);
    if (isEmpty && waitFor(MAP_CONTROL, 0x80, 0, 100)) { say("its map is taken\n"); return !errorCount; }
    say("its map is not taken: %x %x\n", readRegister(MAP_CACHE), readRegister(MAP_CONTROL));
    return 0;
}

static void tellTrouble(void) {
    say("list: state %x at %x of %x, causes %x, errors %x\n", readRegister(LIST_STATE), readRegister(LIST_PLACE), LIST_ADDRESS + listLength, readRegister(CORE_CAUSES), readRegister(CORE_ERRORS));
    say("map: %x, fault at %x by %x, hub causes %x, bus %x\n", readRegister(MAP_CONTROL), readRegister(MAP_FAULT_ADDRESS), readRegister(MAP_FAULT_PART), readRegister(HUB_CAUSES), readRegister(BUS_STATE));
}

static int fill(uint32_t color) {
    makeList(color);
    for (uint32_t index = 0; index < (PICTURE_BYTES + GUARD_BYTES) / 4; index++) picture[index] = BEFORE;
    settleMemory(list, PAGE_BYTES);
    settleMemory(picture, PICTURE_BYTES + GUARD_BYTES);
    writeRegister(CORE_CACHE_START, 0);
    writeRegister(CORE_CACHE_END, ~0u);
    writeRegister(CORE_CACHE, 1);               // forget what was read before
    writeRegister(CORE_SLICE_CACHES, 0x0F0F0F0F);
    writeRegister(CORE_CAUSES_HIDE, ~0u);       // it is asked, and does not interrupt
    writeRegister(HUB_CAUSES_HIDE, ~0u);
    writeRegister(CORE_CAUSES_CLEAR, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);

    uint64_t start = uptimeMicroseconds();
    writeRegister(LIST_START, LIST_ADDRESS + FIRST_COMMAND);
    writeRegister(LIST_END, LIST_ADDRESS + listLength);
    int isDone = waitFor(CORE_CAUSES, CAUSE_PICTURE_DONE, CAUSE_PICTURE_DONE, 500);
    uint32_t taken = (uint32_t)(uptimeMicroseconds() - start);
    settleMemory(picture, PICTURE_BYTES + GUARD_BYTES);

    uint32_t right = 0, untouched = 0, beyond = 0, wrong = 0, firstWrong = ~0u;
    for (uint32_t index = 0; index < WIDTH * HEIGHT; index++) {
        if (picture[index] == color) right++;
        else { if (picture[index] == BEFORE) untouched++; else wrong++; if (firstWrong == ~0u) firstWrong = index; }
    }
    for (uint32_t index = 0; index < GUARD_BYTES / 4; index++) if (picture[WIDTH * HEIGHT + index] != BEFORE) beyond++;
    int isRight = isDone && right == WIDTH * HEIGHT && !beyond && !errorCount;
    say("%x: %s after %u microseconds; %u of %u pixels right, %u untouched, %u wrong, %u beyond\n", color, isDone ? "done" : "NOT done", taken, right, WIDTH * HEIGHT, untouched, wrong, beyond);
    if (firstWrong != ~0u) say("the first that is not right: x %u, y %u, %x\n", firstWrong % WIDTH, firstWrong / WIDTH, picture[firstWrong]);
    if (!isRight) tellTrouble();
    return isRight;
}

static void test(void) {
    static const uint32_t colors[ROUNDS] = { 0xFF3366CC, 0xFF10E080, 0x80FF0102 };
    length = errorCount = 0;
    if (!isBoard("Raspberry Pi 5")) { say("This is a %s, not a Raspberry Pi 5.\n", driverKernel->boardName); return; }
    table = allocate(TABLE_BYTES);
    picture = allocate(PICTURE_BYTES + GUARD_BYTES);
    list = allocate(PAGE_BYTES);
    tiles = allocate(TILES_BYTES);
    faultPage = allocate(PAGE_BYTES);
    uint32_t right = 0;
    if (!table || !picture || !list || !tiles || !faultPage) say("there is not enough memory\n");
    else {
        settleMemory(tiles, TILES_BYTES);
        settleMemory(faultPage, PAGE_BYTES);
        if (switchOn() && startMap()) while (right < ROUNDS && fill(colors[right])) right++;
        switchOff();
    }
    if (table) release(table, TABLE_BYTES);
    if (picture) release(picture, PICTURE_BYTES + GUARD_BYTES);
    if (list) release(list, PAGE_BYTES);
    if (tiles) release(tiles, TILES_BYTES);
    if (faultPage) release(faultPage, PAGE_BYTES);
    say(right == ROUNDS ? "The GPU draws.\n" : "The GPU does not draw yet.\n");
}

static int readGpu(void *context, DeviceRequest *request) {
    if (*request->position == 0) {
        if (isTesting) return -X51ErrorBusy;
        isTesting = 1;
        test();
        isTesting = 0;
    }
    return answerText(request, text);
}

static const DeviceCalls calls = { .read = readGpu };

int startDriver(void) { return publishDevice("gpu", 0666, &calls, NULL); }
int stopDriver(void) { return isTesting ? -X51ErrorBusy : 0; }
