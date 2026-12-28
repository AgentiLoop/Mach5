// The Raspberry Pi 5's GPU, a VideoCore VII ("V3D 7.1"): the first steps of a Facet for the Pi. Reading
// /dev/gpu switches it on, has it fill a picture of 1920 x 1080 with one color, three times, and draw a triangle
// with a color at each corner, looks at every pixel, and tells how it went. ../../gpu.sh brings this driver to a Pi over the network.
//
//   driver load gpu.driver; cat /dev/gpu
//
// /dev/gpujob draws what Tools/gpushaders.c on the Mac has prepared: all of it is written there, and then its first
// page and the results are read. The GPU can only reach what was written, wherever its commands point.
//
// /dev/gpu0 to /dev/gpu7 are what programs draw with (Shared/Gpu.h): WebGL, by Web/GpuCard.c.
//
// Commands and registers are those of Mesa's description of the hardware (src/broadcom, MIT licence).
#include "Driver.h"
#include "Gpu.h"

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
#define CORE_CAUSES_SHOW        (CORE + 0x64)
#define CAUSE_PICTURE_DONE      1u
#define CAUSE_SORTING_DONE      2u
#define CAUSE_GROUPS_DONE       (1u << 6)
#define CAUSE_MORE_WANTED       4u              // to sort shapes into
#define CORE_INTERRUPT          (32u + 249)
#define SORT_STATE              (CORE + 0x100)
#define SORT_PLACE              (CORE + 0x110)
#define SORT_STATES             (CORE + 0x15C)
#define SORT_START              (CORE + 0x160)
#define SORT_END                (CORE + 0x168)  // writing it starts the sorting of shapes into tiles
#define SORT_TILES              (CORE + 0x170)
#define SORT_TILES_BYTES        (CORE + 0x174)
#define SORT_MORE               (CORE + 0x308)
#define SORT_MORE_BYTES         (CORE + 0x30C)
#define LIST_STATE              (CORE + 0x104)
#define LIST_PLACE              (CORE + 0x114)
#define LIST_PICTURES           (CORE + 0x138)  // in the low 8 bits how many it has finished
#define LIST_START              (CORE + 0x164)
#define LIST_END                (CORE + 0x16C)  // writing it starts the drawing
// Never read CORE + 0x600, which should tell whether its bus rests: on a real Pi 5 that is an error of the bus.
#define CORE_ERRORS             (CORE + 0xF20)
#define GROUPS_STATE            (CORE + 0x900)
#define GROUPS(word)            (CORE + 0x930 + (word) * 4)     // how a VideoCore VII is given groups that calculate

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
#define SHAPES_ADDRESS          0x00180000u     // programs, their numbers and the corners
#define TILES_ADDRESS           0x00200000u     // which shapes are in which tile
#define STATES_ADDRESS          0x00400000u     // what it notes about the tiles while it finds that out
#define PICTURE_ADDRESS         0x01000000u

#define WIDTH 1920u
#define HEIGHT 1080u
#define PICTURE_BYTES           (WIDTH * HEIGHT * 4)
#define GUARD_BYTES             PAGE_BYTES      // behind the picture: nothing may be written there
#define LIST_BYTES              (2 * PAGE_BYTES)
#define TILES_BYTES             (1u << 20)
#define STATES_BYTES            (256u << 10)
#define BEFORE                  0x13579BDFu
#define ROUNDS 3u

static char text[6000];
static uint32_t length;
// Also on the console, where it can still be read if X51 stops.
#define say(...) do { uint32_t before = length; length += (uint32_t)formatText(text + length, sizeof text - length, __VA_ARGS__); print("GPU: %s", text + before); } while (0)

static uint32_t *table, *picture;
static uint8_t *list, *shapes, *tiles, *states, *faultPage;
static uint32_t listLength;
static int isOn, isTesting, isHanging;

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
static void writeChecked(uint64_t address, uint32_t value) { // an error may come later: something has to be read before anyone else runs, which waits for it
    writeRegister(address, value);
    checkBus("writing", address, value);
}
static void writeAndWait(uint64_t address, uint32_t value) {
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
static void makeList(uint32_t color, int hasShapes) {
    uint32_t across = (WIDTH + 63) / 64, down = (HEIGHT + 63) / 64, wide = 2, high = 2;    // tiles are given out in squares of four
    uint32_t acrossSquares = (across + wide - 1) / wide, downSquares = (down + high - 1) / high;
    listLength = 0;
    // What is done for each tile, called from the list below.
    beginCommand(125, 1);                       // the tile whose turn it is
    beginCommand(26, 1);                        // nothing to be loaded
    if (hasShapes) {
        beginCommand(56, 2);                    // the sorted lists begin with triangles
        put(2, 0, 6, 2);
        beginCommand(54, 5);
        beginCommand(21, 2);                    // and here is what is in this tile
    }
    beginCommand(29, 13);                       // store
    put(13, 0, 4, 0);                           // the first color
    put(13, 4, 3, 0);                           // as rows
    put(13, 12, 6, 27);                         // 4 bytes: red, green, blue, alpha
    put(13, 28, 20, WIDTH * 4);
    put(13, 64, 32, PICTURE_ADDRESS);
    beginCommand(25, 1);                        // clear it for the next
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

// MARK: - A triangle: its corners, and three programs. What they do was written in GLSL (the place and the color of a
// corner go on as they are, a pixel gets what is between the corners) and made by Mesa's compiler for this GPU.

static const uint64_t pixelProgram[] = {
    0x39013186BB03F000,     // nop ; nop ; ldvary.rf4
    0x5501D146BB103000,     // nop ; fmul rf5, rf4, rf3 ; ldvary.rf7
    0x55228206051C3005,     // fadd rf6, rf0, rf5 ; fmul rf8, rf7, rf3 ; thrsw; ldvary.rf10
    0x552342C905283008,     // fadd rf9, rf0, rf8 ; fmul rf11, rf10, rf3 ; thrsw; ldvary.rf13
    0x5400038C0534300B,     // fadd rf12, rf0, rf11 ; fmul rf14, rf13, rf3
    0x3800218F0503F00E,     // fadd rf15, rf0, rf14 ; nop
    0x382031873503F189,     // vfpack tlb, rf6, rf9 ; nop ; thrsw
    0x380031873503F30F,     // vfpack tlb, rf12, rf15 ; nop
    0x38003186BB03F000,     // nop ; nop
};
static const uint64_t cornerProgram[] = {
    0x39813186BB03F000,     // nop ; nop ; ldunifrf.rf4 (vp_x_scale)
    0x38403186BB03F000,     // nop ; nop ; ldunif (0x00000000 / 0.000000)
    0x38402185BC03F000,     // ldvpmv_in rf5, rf0 ; nop ; ldunif (0x00000001 / 0.000000)
    0x54400446BC144000,     // ldvpmv_in rf6, rf0 ; fmul rf17, rf5, rf4 ; ldunif (0x00000002 / 0.000000)
    0x38402187BC03F000,     // ldvpmv_in rf7, rf0 ; nop ; ldunif (0x00000003 / 0.000000)
    0x39826188BC03F000,     // ldvpmv_in rf8, rf0 ; nop ; ldunifrf.rf9 (0x00000004 / 0.000000)
    0x3982E18ABC03F240,     // ldvpmv_in rf10, rf9 ; nop ; ldunifrf.rf11 (0x00000005 / 0.000000)
    0x3983618CBC03F2C0,     // ldvpmv_in rf12, rf11 ; nop ; ldunifrf.rf13 (0x00000006 / 0.000000)
    0x3983E18EBC03F340,     // ldvpmv_in rf14, rf13 ; nop ; ldunifrf.rf15 (0x00000007 / 0.000000)
    0x38402190BC03F3C0,     // ldvpmv_in rf16, rf15 ; nop ; ldunif (vp_y_scale)
    0x544004D2BC180220,     // recip rf18, rf8 ; fmul rf19, rf6, rf0 ; ldunif (vp_z_scale)
    0x55860580BE1C024A,     // stvpmv rf9, rf10 ; fmul rf22, rf7, rf0 ; ldunifrf.rf24 (vp_z_offset)
    0x54400500BE4522CC,     // stvpmv rf11, rf12 ; fmul rf20, rf17, rf18 ; ldunif (0x00000000 / 0.000000)
    0x54000540BE4D234E,     // stvpmv rf13, rf14 ; fmul rf21, rf19, rf18
    0x54000657F5592507,     // ftoin rf23, rf20 ; fmul rf25, rf22, rf18
    0x38002180BE03F3D0,     // stvpmv rf15, rf16 ; nop
    0x38402180BE03F017,     // stvpmv rf0, rf23 ; nop ; ldunif (0x00000001 / 0.000000)
    0x3800219AF503F547,     // ftoin rf26, rf21 ; nop
    0x38402180BE03F01A,     // stvpmv rf0, rf26 ; nop ; ldunif (0x00000002 / 0.000000)
    0x3800219B0503F619,     // fadd rf27, rf24, rf25 ; nop
    0x38602180BE03F01B,     // stvpmv rf0, rf27 ; nop ; thrsw; ldunif (0x00000003 / 0.000000)
    0x38002180BE03F012,     // stvpmv rf0, rf18 ; nop
    0x38003186BB03F000,     // nop ; nop
};
static const uint64_t sortProgram[] = {
    0x39813186BB03F000,     // nop ; nop ; ldunifrf.rf4 (vp_x_scale)
    0x39817186BB03F000,     // nop ; nop ; ldunifrf.rf5 (0x00000000 / 0.000000)
    0x3981E186BC03F140,     // ldvpmv_in rf6, rf5 ; nop ; ldunifrf.rf7 (0x00000001 / 0.000000)
    0x55824348BC1841C0,     // ldvpmv_in rf8, rf7 ; fmul rf13, rf6, rf4 ; ldunifrf.rf9 (0x00000002 / 0.000000)
    0x3982E18ABC03F240,     // ldvpmv_in rf10, rf9 ; nop ; ldunifrf.rf11 (0x00000003 / 0.000000)
    0x3840218CBC03F2C0,     // ldvpmv_in rf12, rf11 ; nop ; ldunif (vp_y_scale)
    0x544003CEBC200320,     // recip rf14, rf12 ; fmul rf15, rf8, rf0 ; ldunif (0x00000004 / 0.000000)
    0x38002180BE03F146,     // stvpmv rf5, rf6 ; nop
    0x54000400BE34E1C8,     // stvpmv rf7, rf8 ; fmul rf16, rf13, rf14
    0x54000440BE3CE24A,     // stvpmv rf9, rf10 ; fmul rf17, rf15, rf14
    0x38002192F503F407,     // ftoin rf18, rf16 ; nop
    0x38002180BE03F2CC,     // stvpmv rf11, rf12 ; nop
    0x38602180BE03F012,     // stvpmv rf0, rf18 ; nop ; thrsw; ldunif (0x00000005 / 0.000000)
    0x38002193F503F447,     // ftoin rf19, rf17 ; nop
    0x38002180BE03F013,     // stvpmv rf0, rf19 ; nop
};

#define ONE 0x3F800000u
#define HALF 0x3F000000u
#define MINUS_HALF 0xBF000000u
#define HALF_WIDTH 0x47700000u      // 1920 / 2 in 64ths of a pixel
#define HALF_HEIGHT 0x47070000u
static const uint32_t cornerNumbers[] = { HALF_WIDTH, 0, 1, 2, 3, 4, 5, 6, 7, HALF_HEIGHT, HALF, HALF, 0, 1, 2, 3 };
static const uint32_t sortNumbers[] = { HALF_WIDTH, 0, 1, 2, 3, HALF_HEIGHT, 4, 5 };
static const uint32_t corners[3][8] = {     // x, y, z, w; red, green, blue, alpha
    { MINUS_HALF, MINUS_HALF, 0, ONE, ONE, 0, 0, ONE }, { HALF, MINUS_HALF, 0, ONE, 0, ONE, 0, ONE }, { 0, HALF, 0, ONE, 0, 0, ONE, ONE }
};
enum { PixelPlace = 0, CornerPlace = 0x80, SortPlace = 0x180, CornerNumbersPlace = 0x400, SortNumbersPlace = 0x480, RecordPlace = 0x500, CornersPlace = 0x600 };

static void makeShapes(void) {
    const uint32_t record[] = {
        0x04041002, 0x00010001,             // clipped; 4 numbers go from corners to pixels; how much room they take
        SHAPES_ADDRESS + PixelPlace + 1, SHAPES_ADDRESS + CornerNumbersPlace, SHAPES_ADDRESS + CornerPlace + 3, SHAPES_ADDRESS + CornerNumbersPlace,
        SHAPES_ADDRESS + SortPlace + 3, SHAPES_ADDRESS + SortNumbersPlace,
        SHAPES_ADDRESS + CornersPlace, 0x4408, 32, 0xFFFFFF,        // the places: 4 floats, for both programs
        SHAPES_ADDRESS + CornersPlace + 16, 0x4008, 32, 0xFFFFFF    // the colors, not for sorting
    };
    memset(shapes, 0, PAGE_BYTES);
    memcpy(shapes + PixelPlace, pixelProgram, sizeof pixelProgram);
    memcpy(shapes + CornerPlace, cornerProgram, sizeof cornerProgram);
    memcpy(shapes + SortPlace, sortProgram, sizeof sortProgram);
    memcpy(shapes + CornerNumbersPlace, cornerNumbers, sizeof cornerNumbers);
    memcpy(shapes + SortNumbersPlace, sortNumbers, sizeof sortNumbers);
    memcpy(shapes + RecordPlace, record, sizeof record);
    memcpy(shapes + CornersPlace, corners, sizeof corners);
}

static void put32(uint32_t byteCount, uint32_t first, uint32_t second) { put(byteCount, 0, 32, first); if (byteCount == 9) put(9, 32, 32, second); }

#define FIRST_SORT_COMMAND PAGE_BYTES
// What sorts the shapes into the tiles. Its end.
static uint32_t makeSortList(void) {
    listLength = FIRST_SORT_COMMAND;
    beginCommand(119, 2);                       // one picture
    beginCommand(120, 9);                       // tiles of 64 x 64
    put(9, 8, 3, 3);
    put(9, 11, 3, 3);
    put(9, 32, 16, WIDTH - 1);
    put(9, 48, 16, HEIGHT - 1);
    beginCommand(19, 1);
    beginCommand(92, 5);                        // nothing is counted
    beginCommand(6, 1);                         // begin
    beginCommand(107, 9);                       // nothing is drawn outside of
    put(9, 32, 16, WIDTH);
    put(9, 48, 16, HEIGHT);
    beginCommand(96, 4);                        // both sides are seen, always, and depth goes from -1 to 1
    put(4, 0, 2, 3);
    put(4, 12, 3, 7);
    put(4, 22, 2, 1);
    beginCommand(104, 5); put32(5, ONE, 0);     // the size of points
    beginCommand(105, 5); put32(5, ONE, 0);     // and lines
    beginCommand(110, 9); put32(9, HALF_WIDTH, HALF_HEIGHT);
    beginCommand(111, 9); put32(9, HALF, HALF);
    beginCommand(109, 9); put32(9, 0, ONE);
    beginCommand(108, 9);                       // the middle, in 256ths of a pixel
    put(9, 0, 22, WIDTH / 2 * 256);
    put(9, 32, 22, HEIGHT / 2 * 256);
    beginCommand(83, 2);                        // nothing is mixed
    beginCommand(87, 5);                        // all channels are written
    beginCommand(86, 9);
    beginCommand(97, 1);                        // all goes over from corner to corner, in perspective
    beginCommand(99, 1);
    beginCommand(88, 1);
    beginCommand(74, 2);
    beginCommand(91, 5);                        // all samples
    put(5, 0, 4, 15);
    put(5, 16, 16, ONE >> 16);
    beginCommand(71, 2);
    put(2, 0, 8, 0x44);
    beginCommand(64, 5); put32(5, SHAPES_ADDRESS + RecordPlace + 2, 0);    // with two attributes
    beginCommand(36, 10);                       // triangles, of three corners
    put(10, 0, 8, 4);
    put(10, 8, 32, 3);
    beginCommand(4, 1);                         // the end
    return listLength;
}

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
    writeAndWait(address, POWER_PASSWORD | (((readRegister(address) & 0xFFFFFF) & ~cleared) | set));
}

// What lets it sleep has to be ready with its own part first: in the middle of that a reset leaves it isolated for good.
static int isResetting(void) { uint32_t state = readRegister(SLEEP) & 15; return state == 10 || state == 11; }
static int reset(void) {
    uint32_t slept = 0;
    int isAwake = 1;
    if (!tryRegister(SLEEP + 0x400, &slept)) { say("it does not answer\n"); return 0; }
    for (int turn = 0; turn < 3; turn++) {
        writeAndWait(SLEEP, 4);                // begins anew
        for (uint64_t start = uptimeMicroseconds(); isResetting() && uptimeMicroseconds() - start < 100000;) waitMicroseconds(5);
        changePower(POWER_RESET, POWER_NOT_RESET, 0);
        waitMicroseconds(10);
        changePower(POWER_RESET, 0, POWER_NOT_RESET);
        waitMicroseconds(10);
        writeAndWait(SLEEP + 0x400, 1u << 29); // awake
        isAwake = waitFor(SLEEP + 0x400, 15, 0, 100);
        if (isAwake && !isResetting() && (readRegister(HUB_IDENTITY(1)) & 0xFF) == 0x17) break;
        say("reset %u: %x %x\n", turn, readRegister(SLEEP + 0x400), readRegister(SLEEP));
    }
    say("sleep: was %x, awake %d, now %x %x, power %x %x\n", slept, isAwake, readRegister(SLEEP + 0x400), readRegister(SLEEP), readRegister(POWER_GRAPHICS), readRegister(POWER_RESET));
    return isAwake && !errorCount;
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
    // Once held in reset for long it does not wake up again (seen on a real one), so it is left on after its first start.
    if (!(readRegister(POWER_RESET) & POWER_NOT_RESET)) { say("it is held in reset, from which it does not wake: restart the Pi\n"); return 0; }
    uint32_t mapped = 0;
    if ((readRegister(SLEEP) & 15) == 0 && tryRegister(MAP_CONTROL, &mapped) && mapped & 1 && !errorCount && (readRegister(HUB_IDENTITY(1)) & 0xFF) == 0x17) {
        say("it is still on from the last time\n");
        isOn = 1;
        return !errorCount;
    }
    errorCount = 0;                             // it was only a question
    uint32_t identity = 0;
    if (!reset()) return 0;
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

// It stays on, and rests. One that hangs is reset, since the memory it may still write to is given back; right after
// that it wakes up again.
static void leave(int hangs) {
    if (!isOn) return;
    writeAndWait(CORE_CAUSES_HIDE, ~0u);
    if (hangs) {
        writeAndWait(MAP_CONTROL, 0);
        int isBack = reset();
        say("it hung and was reset: %d, version %x\n", isBack, readRegister(HUB_IDENTITY(1)));
    }
    isOn = 0;
}

static void map(uint32_t address, const void *memory, uint32_t byteCount) {
    uint32_t page = (uint32_t)(physicalAddress(memory) / PAGE_BYTES);
    for (uint32_t index = 0; index < (byteCount + PAGE_BYTES - 1) / PAGE_BYTES; index++) table[address / PAGE_BYTES + index] = ENTRY_USABLE | (page + index);
}

// It keeps what it has read of its map.
static int forgetMap(void) {
    writeRegister(MAP_CACHE, 3);
    int isEmpty = waitFor(MAP_CACHE, 4, 0, 100);
    writeRegister(MAP_CONTROL, readRegister(MAP_CONTROL) | 4);
    return isEmpty && waitFor(MAP_CONTROL, 0x80, 0, 100);
}

static int startMap(void) {
    settleMemory(table, TABLE_BYTES);
    writeAndWait(MAP_TABLE, (uint32_t)(physicalAddress(table) / PAGE_BYTES));
    writeAndWait(MAP_CONTROL, MAP_SETTINGS);
    writeAndWait(MAP_FAULT_PAGE, (uint32_t)(physicalAddress(faultPage) / PAGE_BYTES) | 1u << 31);
    if (forgetMap()) { say("its map is taken\n"); return !errorCount; }
    say("its map is not taken: %x %x\n", readRegister(MAP_CACHE), readRegister(MAP_CONTROL));
    return 0;
}

static void tellTrouble(void) {
    say("sorting: state %x at %x\n", readRegister(SORT_STATE), readRegister(SORT_PLACE));
    say("list: state %x at %x of %x, causes %x, errors %x\n", readRegister(LIST_STATE), readRegister(LIST_PLACE), LIST_ADDRESS + listLength, readRegister(CORE_CAUSES), readRegister(CORE_ERRORS));
    say("map: %x, fault at %x by %x, hub causes %x\n", readRegister(MAP_CONTROL), readRegister(MAP_FAULT_ADDRESS), readRegister(MAP_FAULT_PART), readRegister(HUB_CAUSES));
}

static void forgetCaches(void) {
    writeRegister(CORE_CACHE_START, 0);
    writeRegister(CORE_CACHE_END, ~0u);
    writeRegister(CORE_CACHE, 1);               // forget what was read before
    writeRegister(CORE_SLICE_CACHES, 0x0F0F0F0F);
}

// What programs have written to memory waits in a cache; later it would come over what is there by then. 0: it does not end.
static int settleCaches(void) {
    writeRegister(CORE_CACHE, 1u << 8);         // what the units for textures still hold together
    if (!waitFor(CORE_CACHE, 1u << 8, 0, 100)) return 0;
    writeRegister(CORE_CACHE, 2u << 1 | 1);     // and all that is not in memory yet
    return waitFor(CORE_CACHE, 1, 0, 100);
}

static void prepare(void) {
    for (uint32_t index = 0; index < (PICTURE_BYTES + GUARD_BYTES) / 4; index++) picture[index] = BEFORE;
    settleMemory(list, LIST_BYTES);
    settleMemory(shapes, PAGE_BYTES);
    settleMemory(picture, PICTURE_BYTES + GUARD_BYTES);
    writeRegister(CORE_CAUSES_HIDE, ~0u);       // it is asked, and does not interrupt
    writeRegister(HUB_CAUSES_HIDE, ~0u);
    writeRegister(CORE_CAUSES_CLEAR, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);
    forgetCaches();
}

static int fill(uint32_t color) {
    makeList(color, 0);
    prepare();
    uint64_t start = uptimeMicroseconds();
    writeRegister(LIST_START, LIST_ADDRESS + FIRST_COMMAND);
    writeRegister(LIST_END, LIST_ADDRESS + listLength);
    int isDone = waitFor(CORE_CAUSES, CAUSE_PICTURE_DONE, CAUSE_PICTURE_DONE, 500);
    isHanging = !isDone;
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

#define BEHIND 0xFF996633u          // the triangle
#define AREA (2 * 960 * 540)

static uint32_t difference(uint32_t one, uint32_t other) {
    uint32_t most = 0;
    for (uint32_t shift = 0; shift < 32; shift += 8) {
        int by = (int)(one >> shift & 255) - (int)(other >> shift & 255);
        if (by < 0) by = -by;
        if ((uint32_t)by > most) most = (uint32_t)by;
    }
    return most;
}

// The corners are at 480, 270 and 1440, 270 and 960, 810. How much of each there is in the middle of a pixel, in parts of AREA.
static void findShares(int x, int y, int shares[3]) {
    int right = 2 * x + 1 - 2 * 480, up = 2 * y + 1 - 2 * 270;     // in half pixels
    shares[2] = up * 960;
    shares[1] = (right * 540 - up * 480);
    shares[0] = AREA - shares[1] - shares[2];
}

static int drawTriangle(void) {
    makeShapes();
    uint32_t sortEnd = makeSortList();
    makeList(BEHIND, 1);
    prepare();
    writeRegister(SORT_MORE_BYTES, 0);
    uint64_t start = uptimeMicroseconds();
    writeRegister(SORT_TILES, TILES_ADDRESS);
    writeRegister(SORT_TILES_BYTES, TILES_BYTES);
    writeRegister(SORT_STATES, STATES_ADDRESS | 2);
    writeRegister(SORT_START, LIST_ADDRESS + FIRST_SORT_COMMAND);
    writeRegister(SORT_END, LIST_ADDRESS + sortEnd);
    if (!waitFor(CORE_CAUSES, CAUSE_SORTING_DONE, CAUSE_SORTING_DONE, 500)) { isHanging = 1; say("triangle: the shapes are NOT sorted into the tiles\n"); tellTrouble(); return 0; }
    uint32_t sorted = (uint32_t)(uptimeMicroseconds() - start);
    forgetCaches();
    writeRegister(LIST_START, LIST_ADDRESS + FIRST_COMMAND);
    writeRegister(LIST_END, LIST_ADDRESS + listLength);
    int isDone = waitFor(CORE_CAUSES, CAUSE_PICTURE_DONE, CAUSE_PICTURE_DONE, 500);
    isHanging = !isDone;
    uint32_t taken = (uint32_t)(uptimeMicroseconds() - start);
    settleMemory(picture, PICTURE_BYTES + GUARD_BYTES);

    uint32_t inside = 0, insideWrong = 0, outsideWrong = 0, edge = 0, most = 0, beyond = 0, firstWrong = ~0u;
    for (int y = 0; y < (int)HEIGHT; y++) for (int x = 0; x < (int)WIDTH; x++) {
        int shares[3], least = AREA;
        uint32_t pixel = picture[y * (int)WIDTH + x], wanted = 0xFF000000u, isWrong = 0;
        findShares(x, y, shares);
        for (int corner = 0; corner < 3; corner++) if (shares[corner] < least) least = shares[corner];
        if (least > -2000 && least < 2000) { edge++; continue; }     // about a pixel from an edge: either is right
        if (least < 0) { if (pixel != BEHIND) { outsideWrong++; isWrong = 1; } }
        else {
            for (int corner = 0; corner < 3; corner++) wanted |= (uint32_t)(((uint64_t)shares[corner] * 255 + AREA / 2) / AREA) << corner * 8;
            uint32_t by = difference(pixel, wanted);
            inside++;
            if (by > most) most = by;
            if (by > 2) { insideWrong++; isWrong = 1; }
        }
        if (isWrong && firstWrong == ~0u) firstWrong = (uint32_t)(y * (int)WIDTH + x);
    }
    for (uint32_t index = 0; index < GUARD_BYTES / 4; index++) if (picture[WIDTH * HEIGHT + index] != BEFORE) beyond++;
    int isRight = isDone && !insideWrong && !outsideWrong && !beyond && !errorCount;
    say("triangle: %s after %u microseconds, sorted after %u; inside %u, of them wrong %u, colors differ by at most %u; outside wrong %u, at the edges %u, beyond %u\n",
        isDone ? "done" : "NOT done", taken, sorted, inside, insideWrong, most, outsideWrong, edge, beyond);
    if (firstWrong != ~0u) say("the first that is not right: x %u, y %u, %x\n", firstWrong % WIDTH, firstWrong / WIDTH, picture[firstWrong]);
    // What it looks like: the strongest color, from the top.
    for (int row = 13; row >= 0; row--) {
        char line[50];
        for (int column = 0; column < 48; column++) {
            uint32_t pixel = picture[(row * 77 + 38) * (int)WIDTH + column * 40 + 20], red = pixel & 255, green = pixel >> 8 & 255, blue = pixel >> 16 & 255;
            line[column] = pixel == BEHIND ? '.' : pixel == BEFORE ? '?' : red >= green && red >= blue ? 'R' : green >= blue ? 'G' : 'B';
        }
        line[48] = 0;
        say("%s\n", line);
    }
    if (!isRight) tellTrouble();
    return isRight;
}

static void test(void) {
    static const uint32_t colors[ROUNDS] = { 0xFF3366CC, 0xFF10E080, 0x80FF0102 };
    length = errorCount = 0;
    isHanging = 0;
    if (!isBoard("Raspberry Pi 5")) { say("This is a %s, not a Raspberry Pi 5.\n", driverKernel->boardName); return; }
    table = allocate(TABLE_BYTES);
    picture = allocate(PICTURE_BYTES + GUARD_BYTES);
    list = allocate(LIST_BYTES);
    shapes = allocate(PAGE_BYTES);
    states = allocate(STATES_BYTES);
    tiles = allocate(TILES_BYTES);
    faultPage = allocate(PAGE_BYTES);
    uint32_t right = 0;
    int isTriangleRight = 0;
    if (!table || !picture || !list || !shapes || !tiles || !states || !faultPage) say("there is not enough memory\n");
    else {
        settleMemory(tiles, TILES_BYTES);
        settleMemory(states, STATES_BYTES);
        settleMemory(faultPage, PAGE_BYTES);
        memset(table, 0, TABLE_BYTES);
        map(LIST_ADDRESS, list, LIST_BYTES);
        map(SHAPES_ADDRESS, shapes, PAGE_BYTES);
        map(STATES_ADDRESS, states, STATES_BYTES);
        map(TILES_ADDRESS, tiles, TILES_BYTES);
        map(PICTURE_ADDRESS, picture, PICTURE_BYTES);
        if (switchOn() && startMap()) {
            while (right < ROUNDS && fill(colors[right])) right++;
            if (right == ROUNDS) isTriangleRight = drawTriangle();
        }
        leave(isHanging);
    }
    if (table) release(table, TABLE_BYTES);
    if (picture) release(picture, PICTURE_BYTES + GUARD_BYTES);
    if (list) release(list, LIST_BYTES);
    if (shapes) release(shapes, PAGE_BYTES);
    if (states) release(states, STATES_BYTES);
    if (tiles) release(tiles, TILES_BYTES);
    if (faultPage) release(faultPage, PAGE_BYTES);
    say(isTriangleRight ? "The GPU draws triangles with programs.\n" : right == ROUNDS ? "The GPU fills, but the triangle is not right yet.\n" : "The GPU does not draw yet.\n");
}

static void *seenContext;           // whose memory the GPU's map has; NULL: nobody's
static int isShowing;           // the GPU is on for one of them
static void endTest(void) { seenContext = NULL; isShowing = 0; isTesting = 0; wake(&isTesting); }

static int readGpu(void *context, DeviceRequest *request) {
    if (*request->position == 0) {
        int status;
        while (isTesting) if ((status = sleepOn(&isTesting, 0)) < 0) return status;     // another one's turn
        isTesting = 1;
        test();
        endTest();
    }
    return answerText(request, text);
}

static const DeviceCalls calls = { .read = readGpu };

// MARK: - Jobs. The first page says what is to be drawn, and how it went is written there.

#define ARENA_BYTES             (16u << 20)
#define ARENA_ADDRESS           0x00100000u     // the page is there, and what was written behind it
#define JOB_MARK                0x4A555047u
#define JOB_LIMIT               100u

typedef struct { uint32_t sortStart, sortEnd, tiles, tilesBytes, states, listStart, listEnd, status, microseconds, unused[1]; } Drawing;     // status: 1 done, 2 not sorted, 3 not drawn
typedef struct { uint32_t mark, count, results, resultBytes, version, errors, unused[2]; Drawing drawings[JOB_LIMIT]; } Job;

static uint8_t *arena;
static uint32_t arenaBytes;

static void draw(Drawing *drawing) {
    uint64_t start = uptimeMicroseconds();
    writeRegister(CORE_CAUSES_HIDE, ~0u);
    writeRegister(CORE_CAUSES_CLEAR, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);
    forgetCaches();
    if (drawing->sortEnd > drawing->sortStart) {
        writeRegister(SORT_MORE_BYTES, 0);
        writeRegister(SORT_TILES, drawing->tiles);
        writeRegister(SORT_TILES_BYTES, drawing->tilesBytes);
        writeRegister(SORT_STATES, drawing->states | 2);
        writeRegister(SORT_START, drawing->sortStart);
        writeRegister(SORT_END, drawing->sortEnd);
        if (!waitFor(CORE_CAUSES, CAUSE_SORTING_DONE, CAUSE_SORTING_DONE, 500)) { drawing->status = 2; return; }
        forgetCaches();
    }
    writeRegister(LIST_START, drawing->listStart);
    writeRegister(LIST_END, drawing->listEnd);
    drawing->status = waitFor(CORE_CAUSES, CAUSE_PICTURE_DONE, CAUSE_PICTURE_DONE, 1000) && settleCaches() ? 1 : 3;
    drawing->microseconds = (uint32_t)(uptimeMicroseconds() - start);
}

static void runJob(void) {
    Job *job = (Job *)arena;
    length = errorCount = 0;
    isHanging = 0;
    if (job->mark != JOB_MARK || job->count > JOB_LIMIT || !isBoard("Raspberry Pi 5")) return;
    table = allocate(TABLE_BYTES);
    faultPage = allocate(PAGE_BYTES);
    if (table && faultPage) {
        settleMemory(faultPage, PAGE_BYTES);
        settleMemory(arena, ARENA_BYTES);
        map(ARENA_ADDRESS + PAGE_BYTES, arena + PAGE_BYTES, ARENA_BYTES - PAGE_BYTES);
        if (switchOn() && startMap()) for (uint32_t index = 0; index < job->count && !isHanging; index++) {
            Drawing drawing = job->drawings[index];
            draw(&drawing);
            job->drawings[index] = drawing;
            if (drawing.status != 1) { isHanging = 1; say("drawing %u: status %u\n", index, drawing.status); listLength = 0; tellTrouble(); say("sorting: at %x of %x\n", readRegister(SORT_PLACE), drawing.sortEnd); }
        }
        job->version = readRegister(HUB_IDENTITY(1));
        leave(isHanging);
        settleMemory(arena + PAGE_BYTES, ARENA_BYTES - PAGE_BYTES);
        job->errors = errorCount;
    }
    if (table) release(table, TABLE_BYTES);
    if (faultPage) release(faultPage, PAGE_BYTES);
    table = NULL;
}

static int writeJob(void *context, DeviceRequest *request) {
    int status;
    while (isTesting) if ((status = sleepOn(&isTesting, 0)) < 0) return status;
    if (!arena && !(arena = allocate(ARENA_BYTES))) return -X51ErrorOutOfMemory;
    if (*request->position == 0) memset(arena, 0, ARENA_BYTES);
    if (request->byteCount > ARENA_BYTES - *request->position) return -X51ErrorNoSpace;
    memcpy(arena + *request->position, request->bytes, request->byteCount);
    *request->position += request->byteCount;
    arenaBytes = *request->position;
    return (int)request->byteCount;
}

static int readJob(void *context, DeviceRequest *request) {
    const Job *job = (const Job *)arena;
    if (!arena || arenaBytes < PAGE_BYTES) return -X51ErrorInvalid;
    if (*request->position == 0) {
        int status;
        while (isTesting) if ((status = sleepOn(&isTesting, 0)) < 0) return status;     // another one's turn
        isTesting = 1;
        runJob();
        endTest();
    }
    if (job->results < ARENA_ADDRESS || job->results - ARENA_ADDRESS > ARENA_BYTES || job->resultBytes > ARENA_BYTES - (job->results - ARENA_ADDRESS)) return -X51ErrorInvalid;
    uint32_t at = *request->position, isResult = at >= PAGE_BYTES, end = isResult ? PAGE_BYTES + job->resultBytes : PAGE_BYTES, count = end - at;
    if (count > request->byteCount) count = request->byteCount;
    memcpy(request->bytes, isResult ? arena + (job->results - ARENA_ADDRESS) + (at - PAGE_BYTES) : arena + at, count);
    *request->position += count;
    return (int)count;
}

static const DeviceCalls jobCalls = { .read = readJob, .write = writeJob };

// MARK: - Programs that draw

#define PIECE_COUNT             (GPU_AIM / GPU_PIECE)
#define MORE_BYTES              (4 * GPU_PIECE) // that are added at a time
#define LONGEST_RUN             3000u           // milliseconds, of each of its two halves

#define SHOWN_LIMIT             160u
typedef struct { uint8_t *memory; uint32_t address, byteCount, here; int isHeld; } Shown;       // here: in the program; byteCount 0: free
typedef struct {
    uint32_t *table;                            // its map: that of another is taken by one register
    uint32_t movesAt, movesLeft;                // of a GpuPut or GpuTake
    int isTaken;
    uint8_t *pieces[PIECE_COUNT];
    uint8_t isShown[PIECE_COUNT];               // it is the program's own
    Shown shown[SHOWN_LIMIT];
    GpuOrder queue[GPU_QUEUE];                  // a ring of what is to be done still; the first is in work
    uint32_t queueStart, queueCount, given, finished;        // how many there were
    int queueError;
    int isAiming;                               // one with memory of the program itself is in the queue
    int isSorted;                               // the first one's shapes are, ahead of time
    int side;                                   // where the memory of the first one is that was added: from below or from above;
    uint32_t added[2];                          // how much there is on each side
} Context;
static Context *contexts[GPU_CONTEXTS];
static uint8_t *ownFaultPage;
static const char runSignal;

static int isGlassWanted;                       // the window server waits for its turn: it is the next
static int isChasing;                           // a part of a window is on the glass: nobody may draw into windows until the rest is

static void enterPiece(Context *context, uint32_t index, const uint8_t *piece) {
    uint32_t page = piece ? ENTRY_USABLE | (uint32_t)(physicalAddress(piece) / PAGE_BYTES) : 0, *entries = context->table + index * (GPU_PIECE / PAGE_BYTES);
    for (uint32_t one = 0; one < GPU_PIECE / PAGE_BYTES; one++) entries[one] = page ? page + one : 0;
    settleMemory(entries, GPU_PIECE / PAGE_BYTES * 4);
}

static int keepPieces(Context *context, uint32_t address, uint32_t byteCount) {
    for (uint32_t index = address / GPU_PIECE; index < (address + byteCount) / GPU_PIECE; index++) {
        if (context->pieces[index]) continue;
        context->pieces[index] = allocateLarge(GPU_PIECE);
        if (!context->pieces[index]) return -X51ErrorOutOfMemory;
        settleMemory(context->pieces[index], GPU_PIECE);
        enterPiece(context, index, context->pieces[index]);
    }
    return seenContext == context && !forgetMap() ? -X51ErrorDevice : 0;
}
static int giveBackPieces(Context *context, uint32_t address, uint32_t byteCount) {
    for (uint32_t index = address / GPU_PIECE; index < (address + byteCount) / GPU_PIECE; index++) if (context->pieces[index]) enterPiece(context, index, NULL);
    if (seenContext == context && !forgetMap()) return -X51ErrorDevice;
    for (uint32_t index = address / GPU_PIECE; index < (address + byteCount) / GPU_PIECE; index++) {
        if (context->pieces[index] && !context->isShown[index]) release(context->pieces[index], GPU_PIECE);
        context->pieces[index] = NULL;
        context->isShown[index] = 0;
    }
    for (uint32_t index = 0; index < SHOWN_LIMIT; index++) {
        Shown *shown = &context->shown[index];
        if (!shown->byteCount || shown->address < address || shown->address >= address + byteCount) continue;
        if (shown->isHeld) releaseShared(shown->memory);
        shown->byteCount = 0;
    }
    return 0;
}

// The physical address of a page of the running program, if that may write to it itself; or else bit 0 is set.
static const uint32_t findPageCode[] = {
    0xD5087860,     // at s1e0w, x0
    0xD5033FDF,     // isb
    0xD5387400,     // mrs x0, par_el1
    0xD65F03C0      // ret
};
static uint64_t findPage(uint32_t address) {
    uint64_t found = ((uint64_t (*)(uint64_t))(uintptr_t)findPageCode)(address);
    return found & 1 ? 1 : found & 0x0000FFFFFFFFF000ull;
}
static int isInRow(uint32_t here, uint32_t byteCount, uint64_t first) {
    for (uint32_t offset = 0; offset < byteCount; offset += PAGE_BYTES) if (findPage(here + offset) != first + offset) return 0;
    return 1;
}
#define CAN_HOLD (driverKernel->version >= 3)   // an older kernel cannot: then all is looked at again before each run

static int showMemory(Context *context, const GpuOrder *order) {
    uint32_t first = order->address / GPU_PIECE, count = order->byteCount / GPU_PIECE, slot = 0;
    if (!count || order->aim % PAGE_BYTES || order->aim + order->byteCount < order->aim) return -X51ErrorInvalid;
    for (uint32_t index = first; index < first + count; index++) if (context->pieces[index]) return -X51ErrorExists;
    while (slot < SHOWN_LIMIT && context->shown[slot].byteCount) slot++;
    if (slot == SHOWN_LIMIT) return -X51ErrorOutOfMemory;
    uint8_t *memory = NULL;
    if (CAN_HOLD) memory = holdShared((const void *)(uintptr_t)order->aim, order->byteCount);
    else {
        uint64_t start = findPage(order->aim);
        if (start != 1 && isInRow(order->aim, order->byteCount, start)) memory = (uint8_t *)deviceMemory(start);
    }
    if (!memory) return -X51ErrorBadAddress;
    settleMemory(memory, order->byteCount);
    context->shown[slot] = (Shown){ memory, order->address, order->byteCount, order->aim, CAN_HOLD };
    for (uint32_t index = 0; index < count; index++) {
        context->pieces[first + index] = memory + index * GPU_PIECE;
        context->isShown[first + index] = 1;
        enterPiece(context, first + index, context->pieces[first + index]);
    }
    return seenContext == context && !forgetMap() ? -X51ErrorDevice : 0;
}
// Whether the program still has all it has shown.
static int hasShown(const Context *context) {
    for (uint32_t index = 0; index < SHOWN_LIMIT; index++) {
        const Shown *shown = &context->shown[index];
        if (shown->byteCount && !shown->isHeld && !isInRow(shown->here, shown->byteCount, physicalAddress(shown->memory))) return 0;
    }
    return 1;
}
// A part of what was shown at once cannot go.
static int isWholeShown(const Context *context, uint32_t address, uint32_t byteCount) {
    for (uint32_t index = 0; index < SHOWN_LIMIT; index++) {
        const Shown *shown = &context->shown[index];
        if (shown->byteCount && shown->address < address + byteCount && address < shown->address + shown->byteCount && (shown->address < address || shown->address + shown->byteCount > address + byteCount)) return 0;
    }
    return 1;
}

static void settleParts(const Context *context, const GpuOrder *order) {
    for (uint32_t which = 0; which < GPU_SETTLES; which++) {
        uint32_t address = order->settles[which][0], left = order->settles[which][1];
        if (address >= GPU_MEMORY_END || left > GPU_MEMORY_END - address) continue;
        for (uint32_t part; left; left -= part, address += part) {
            part = GPU_PIECE - address % GPU_PIECE;
            if (part > left) part = left;
            if (context->pieces[address / GPU_PIECE]) settleMemory(context->pieces[address / GPU_PIECE] + address % GPU_PIECE, part);
        }
    }
}

// Makes the GPU see this program's memory and no other.
static int showContext(Context *context) {
    if (seenContext == context) return 1;
    length = errorCount = 0;
    if (isShowing) {
        writeRegister(MAP_TABLE, (uint32_t)(physicalAddress(context->table) / PAGE_BYTES));
        seenContext = context;
        return forgetMap();
    }
    if (!ownFaultPage) ownFaultPage = allocate(PAGE_BYTES);
    if (!ownFaultPage) return 0;
    settleMemory(ownFaultPage, PAGE_BYTES);
    table = context->table;
    faultPage = ownFaultPage;
    isShowing = switchOn() && startMap();
    table = NULL;
    faultPage = NULL;
    if (isShowing) seenContext = context;
    return isShowing;
}

static void handleCoreInterrupt(void *context) {
    writeAndWait(CORE_CAUSES_HIDE, ~0u);
    wake(&runSignal);
}

static int waitForCause(Context *context, uint32_t wanted, uint32_t *moreBytes) {
    uint64_t start = uptimeMicroseconds();
    for (;;) {
        uint32_t causes = readRegister(CORE_CAUSES);
        if (causes & wanted) return 1;
        if (causes & CAUSE_MORE_WANTED) {
            uint32_t more = GPU_MEMORY_END + *moreBytes;
            if (more + MORE_BYTES > GPU_AIM || keepPieces(context, more, MORE_BYTES) < 0) return 0;
            *moreBytes += MORE_BYTES;
            writeRegister(CORE_CAUSES_CLEAR, CAUSE_MORE_WANTED);
            writeRegister(SORT_MORE, more);
            writeRegister(SORT_MORE_BYTES, MORE_BYTES);
            continue;
        }
        if (errorCount >= ERROR_LIMIT || uptimeMicroseconds() - start > LONGEST_RUN * 1000ull) return 0;
        writeAndWait(CORE_CAUSES_SHOW, wanted | CAUSE_MORE_WANTED);
        // Its memory may not go while it draws, even if the program is to end.
        if (sleepOn(&runSignal, 20) < 0) sleepMilliseconds(10);
    }
}

#define AIM_LIMIT               (64u << 20)

// Only for as long as it is drawn with: the program waits meanwhile, so the memory stays its own.
static void hideAim(const Context *context, uint32_t pageCount) {
    uint32_t *entries = context->table + GPU_AIM / PAGE_BYTES;
    memset(entries, 0, pageCount * 4);
    settleMemory(entries, pageCount * 4);
}
static int showAim(const Context *context, uint32_t aim, uint32_t pageCount) {
    uint32_t *entries = context->table + GPU_AIM / PAGE_BYTES;
    for (uint32_t page = 0; page < pageCount; page++) {
        uint64_t found = findPage((aim / PAGE_BYTES + page) * PAGE_BYTES);
        if (found == 1) { hideAim(context, page); return 0; }
        entries[page] = ENTRY_USABLE | (uint32_t)(found / PAGE_BYTES);
    }
    settleMemory(entries, pageCount * 4);
    return 1;
}

// Groups that only calculate: seven words, of which the first starts it.
static int runGroups(Context *context, const GpuOrder *order) {
    const uint32_t words[7] = { order->sortStart, order->sortEnd, order->tiles, order->tilesBytes, order->states, order->listStart, order->listEnd };
    uint32_t moreBytes = 0;
    if (!hasShown(context)) return -X51ErrorBadAddress;
    if (!showContext(context)) return -X51ErrorDevice;
    settleParts(context, order);
    length = errorCount = 0;
    writeRegister(CORE_CAUSES_HIDE, ~0u);
    writeRegister(HUB_CAUSES_HIDE, ~0u);
    writeRegister(CORE_CAUSES_CLEAR, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);
    forgetCaches();
    for (uint32_t index = 1; index < 7; index++) writeRegister(GROUPS(index), words[index]);
    writeRegister(GROUPS(7), 0);
    writeRegister(GROUPS(0), words[0]);
    if (waitForCause(context, CAUSE_GROUPS_DONE, &moreBytes) && settleCaches() && !errorCount) return sizeof *order;
    say("a program's groups: state %x of %x\n", readRegister(GROUPS_STATE), words[4]);
    listLength = 0;
    tellTrouble();
    leave(1);
    seenContext = NULL;
    isShowing = 0;
    return -X51ErrorDevice;
}

// More memory to sort into, where the GPU asks for it. 0: there is none as long as the other side is in use.
static int addMemory(Context *context, int side) {
    if (context->added[0] + context->added[1] + MORE_BYTES > GPU_AIM - GPU_MEMORY_END) return 0;
    uint32_t more = side ? GPU_AIM - context->added[1] - MORE_BYTES : GPU_MEMORY_END + context->added[0];
    if (keepPieces(context, more, MORE_BYTES) < 0) return 0;
    context->added[side] += MORE_BYTES;
    writeRegister(CORE_CAUSES_CLEAR, CAUSE_MORE_WANTED);
    writeRegister(SORT_MORE, more);
    writeRegister(SORT_MORE_BYTES, MORE_BYTES);
    return 1;
}

static void beginSorting(Context *context, const GpuOrder *order, int side) {
    context->added[side] = 0;
    writeRegister(CORE_CAUSES_CLEAR, CAUSE_SORTING_DONE | CAUSE_MORE_WANTED);
    forgetCaches();
    writeRegister(SORT_MORE_BYTES, 0);
    writeRegister(SORT_TILES, order->tiles);
    writeRegister(SORT_TILES_BYTES, order->tilesBytes);
    writeRegister(SORT_STATES, order->states | 2);
    writeRegister(SORT_START, order->sortStart);
    writeRegister(SORT_END, order->sortEnd);
}

// The order after the first one, if its shapes can be sorted while that is drawn.
static const GpuOrder *orderAhead(const Context *context) {
    const GpuOrder *order = &context->queue[context->queueStart], *next = &context->queue[(context->queueStart + 1) % GPU_QUEUE];
    return context->queueCount > 1 && next->isApart && next->sortEnd != next->sortStart && next->tiles != order->tiles && next->states != order->states ? next : NULL;
}

// Waits for the shapes or the picture; *isAhead: whether the next one's shapes may be sorted meanwhile (0), or are (1); NULL: they may not.
static int waitForRun(Context *context, uint32_t wanted, int side, int *isAhead) {
    uint64_t start = uptimeMicroseconds();
    int isShort = 0;                            // the memory waits for the picture
    for (;;) {
        uint32_t causes = readRegister(CORE_CAUSES);
        if (causes & wanted) return 1;
        if (causes & CAUSE_MORE_WANTED && !isShort && !addMemory(context, side)) {
            if (wanted == CAUSE_SORTING_DONE) return 0;
            isShort = 1;
        }
        const GpuOrder *next = isAhead && !*isAhead ? orderAhead(context) : NULL;
        if (next) { beginSorting(context, next, side); *isAhead = 1; }
        if (errorCount >= ERROR_LIMIT || uptimeMicroseconds() - start > LONGEST_RUN * 1000ull) return 0;
        writeAndWait(CORE_CAUSES_SHOW, wanted | (isShort ? 0 : CAUSE_MORE_WANTED));
        if (sleepOn(&runSignal, 20) < 0) sleepMilliseconds(10);
    }
}

// Does the first order of the queue.
static int runLists(Context *context) {
    const GpuOrder *order = &context->queue[context->queueStart];
    uint32_t aimPages = order->aimBytes ? (order->aim % PAGE_BYTES + order->aimBytes + PAGE_BYTES - 1) / PAGE_BYTES : 0;
    int isAhead = 0, isSorted = context->isSorted, isDone = 0;
    context->isSorted = 0;
    if (!hasShown(context)) return -X51ErrorBadAddress;
    if (!showContext(context) || (aimPages && !forgetMap())) return -X51ErrorDevice;
    length = errorCount = 0;
    writeRegister(CORE_CAUSES_HIDE, ~0u);
    writeRegister(HUB_CAUSES_HIDE, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);
    if (!isSorted) {
        context->side = 0;
        isSorted = order->sortEnd == order->sortStart;
        if (!isSorted) { beginSorting(context, order, 0); isSorted = waitForRun(context, CAUSE_SORTING_DONE, 0, NULL); }
    }
    if (isSorted) {
        writeRegister(CORE_CAUSES_CLEAR, CAUSE_PICTURE_DONE);
        forgetCaches();
        writeRegister(LIST_START, order->listStart);
        writeRegister(LIST_END, order->listEnd);
        isDone = waitForRun(context, CAUSE_PICTURE_DONE, !context->side, &isAhead) && settleCaches();
        context->added[context->side] = 0;
        context->side = !context->side;
        if (isDone && isAhead) { // others may use the GPU after this: so that has to be finished
            isDone = waitForRun(context, CAUSE_SORTING_DONE, context->side, NULL);
            context->isSorted = isDone;
        }
    }
    if (aimPages) {
        hideAim(context, aimPages);
        if (!forgetMap()) isDone = 0;
    }
    if (isDone && !errorCount) return 0;
    say("a program's drawing: sorted %d, drawn %d; sorting at %x of %x, list at %x of %x\n", isSorted, isDone, readRegister(SORT_PLACE), order->sortEnd, readRegister(LIST_PLACE), order->listEnd);
    listLength = 0;
    tellTrouble();
    leave(1);
    seenContext = NULL;
    isShowing = 0;
    context->isSorted = 0;
    return -X51ErrorDevice;
}

// The memory of a program from there on, as far as it goes without a gap here.
static uint8_t *memoryAt(const Context *context, uint32_t address, uint32_t *byteCount) {
    uint8_t *piece = address < GPU_MEMORY_END ? context->pieces[address / GPU_PIECE] : NULL;
    uint32_t left = GPU_PIECE - address % GPU_PIECE;
    if (*byteCount > left) *byteCount = left;
    return piece ? piece + address % GPU_PIECE : NULL;
}
static int isKept(const Context *context, uint32_t address, uint32_t byteCount) {
    if (address > GPU_MEMORY_END || byteCount > GPU_MEMORY_END - address) return 0;
    for (uint32_t index = address / GPU_PIECE; byteCount && index <= (address + byteCount - 1) / GPU_PIECE; index++) if (!context->pieces[index] || context->isShown[index]) return 0;
    return 1;
}

// Does what programs have left here, one of each in turn.
static uint32_t queued;                         // in all contexts
static int isWorkerEnding, isWorkerRunning;
static void runQueues(void *unused) {
    uint32_t turn = 0;
    while (!isWorkerEnding) {
        if (!queued) { sleepOn(&queued, 0); continue; }
        while (isTesting || isGlassWanted) sleepOn(&isTesting, 0);
        if (!queued) continue;
        do turn = (turn + 1) % GPU_CONTEXTS; while (!contexts[turn] || !contexts[turn]->queueCount);
        Context *context = contexts[turn];
        if (isChasing && context->queue[context->queueStart].aimBytes) { // nobody draws into windows now
            sleepOn(&isTesting, 1);
            continue;
        }
        isTesting = 1;
        int isAimed = context->queue[context->queueStart].aimBytes != 0, status = context->queueError ? context->queueError : runLists(context);
        if (isAimed) context->isAiming = 0;
        if (status < 0) context->queueError = status;
        context->queueStart = (context->queueStart + 1) % GPU_QUEUE;
        context->queueCount--;
        context->finished++;
        queued--;
        isTesting = 0;
        wake(&isTesting);
        wake(&context->queueCount);
    }
    isWorkerRunning = 0;
    wake(&isWorkerRunning);
}

static int moveMemory(Context *context, DeviceRequest *request) {
    uint32_t count = request->byteCount < context->movesLeft ? request->byteCount : context->movesLeft;
    for (uint32_t done = 0, part; done < count; done += part) {
        part = count - done;
        uint8_t *memory = memoryAt(context, context->movesAt, &part);
        if (!memory) return -X51ErrorInvalid;
        if (context->isTaken) { settleMemory(memory, part); memcpy(request->bytes + done, memory, part); }
        else { memcpy(memory, request->bytes + done, part); settleMemory(memory, part); }
        context->movesAt += part;
        context->movesLeft -= part;
    }
    return (int)count;
}

static int queueRun(Context *context, GpuOrder *order) {
    uint32_t aimPages = order->aimBytes ? (order->aim % PAGE_BYTES + order->aimBytes + PAGE_BYTES - 1) / PAGE_BYTES : 0;
    if (!isWorkerRunning || order->aimBytes > AIM_LIMIT || order->aim + order->aimBytes < order->aim) return -X51ErrorInvalid;
    if (aimPages) { // the program waits before it gives that memory away, and its end waits in closeContext
        while (context->isAiming) if (sleepOn(&context->queueCount, 0) < 0) sleepMilliseconds(1);
        if (!showAim(context, order->aim, aimPages)) return -X51ErrorBadAddress;
        settleMemory((const void *)(uintptr_t)order->aim, order->aimBytes);
    }
    settleParts(context, order);                // while the GPU may still be at another
    memset(order->settles, 0, sizeof order->settles);
    context->queue[(context->queueStart + context->queueCount++) % GPU_QUEUE] = *order;
    if (aimPages) context->isAiming = 1;
    queued++;
    uint32_t number = ++context->given;
    wake(&queued);
    wake(&runSignal);                           // its shapes may be sorted at once
    if (order->kind == GpuRunLater) return sizeof *order;
    while ((int32_t)(context->finished - number) < 0) if (sleepOn(&context->queueCount, 0) < 0) sleepMilliseconds(1);
    if (aimPages) settleMemory((const void *)(uintptr_t)order->aim, order->aimBytes);       // what the processor has read ahead of it
    return context->queueError ? context->queueError : (int)sizeof *order;
}

static int writeContext(void *place, DeviceRequest *request) {
    Context *context = *(Context **)place;
    GpuOrder order;
    if (context->movesLeft && !context->isTaken) return moveMemory(context, request);
    if (request->byteCount != sizeof order) return -X51ErrorInvalid;
    memcpy(&order, request->bytes, sizeof order);
    context->movesLeft = 0;
    int isRun = order.kind == GpuRun || order.kind == GpuRunLater, waits;
    if (order.kind == GpuAwait) {
        while (context->isAiming) if (sleepOn(&context->queueCount, 0) < 0) sleepMilliseconds(1);
        if (order.aimBytes > AIM_LIMIT || order.aim + order.aimBytes < order.aim) return -X51ErrorInvalid;
        for (uint32_t byte = 0; byte < order.aimBytes; byte += PAGE_BYTES) if (findPage((order.aim + byte) / PAGE_BYTES * PAGE_BYTES) == 1) return -X51ErrorBadAddress;
        if (order.aimBytes && findPage((order.aim + order.aimBytes - 1) / PAGE_BYTES * PAGE_BYTES) == 1) return -X51ErrorBadAddress;
        settleMemory((const void *)(uintptr_t)order.aim, order.aimBytes);       // what the processor has read ahead of it
        return context->queueError ? context->queueError : (int)sizeof order;
    }
    while (context->queueCount > (isRun ? GPU_QUEUE - 1 : 0)) if ((waits = sleepOn(&context->queueCount, 0)) < 0) return waits;
    if (context->queueError) return context->queueError;
    if (isRun) return queueRun(context, &order);
    if (order.kind == GpuPut || order.kind == GpuTake) {
        if (!isKept(context, order.address, order.byteCount)) return -X51ErrorInvalid;
        context->movesAt = order.address;
        context->movesLeft = order.byteCount;
        context->isTaken = order.kind == GpuTake;
        return sizeof order;
    }
    if (order.kind == GpuSettle) { settleParts(context, &order); return sizeof order; }
    int isPieces = order.kind == GpuKeep || order.kind == GpuGiveBack || order.kind == GpuShow, status;
    if (!isPieces && order.kind != GpuCompute) return -X51ErrorInvalid;
    if (isPieces && (order.address % GPU_PIECE || order.byteCount % GPU_PIECE || order.address > GPU_MEMORY_END || order.byteCount > GPU_MEMORY_END - order.address)) return -X51ErrorInvalid;
    if (order.kind == GpuGiveBack && !isWholeShown(context, order.address, order.byteCount)) return -X51ErrorInvalid;
    while (isTesting || isGlassWanted) if ((status = sleepOn(&isTesting, 0)) < 0) return status;     // another one's turn
    isTesting = 1;
    status = order.kind == GpuCompute ? runGroups(context, &order) : order.kind == GpuKeep ? keepPieces(context, order.address, order.byteCount) : order.kind == GpuShow ? showMemory(context, &order) : giveBackPieces(context, order.address, order.byteCount);
    isTesting = 0;
    wake(&isTesting);
    return status < 0 ? status : (int)sizeof order;
}
static int readContext(void *place, DeviceRequest *request) {
    Context *context = *(Context **)place;
    return context->isTaken ? moveMemory(context, request) : 0;
}

static int openContext(void *place) {
    Context **context = place;
    if (*context) return -X51ErrorBusy;
    Context *made = allocate(sizeof *made);
    if (made) made->table = allocateLarge(TABLE_BYTES);
    if (!made || !made->table) { if (made) release(made, sizeof *made); return -X51ErrorOutOfMemory; }
    settleMemory(made->table, TABLE_BYTES);
    *context = made;
    return 0;
}
static void closeContext(void *place) {
    Context *context = *(Context **)place;
    if (context->queueCount) context->queueError = -X51ErrorDevice;       // what has not begun is not done
    while (context->queueCount) sleepMilliseconds(1);
    giveBackPieces(context, 0, GPU_AIM);
    if (seenContext == context) seenContext = NULL;     // it does nothing until it gets another one's table
    release(context->table, TABLE_BYTES);
    release(context, sizeof *context);
    *(Context **)place = NULL;
}
static const DeviceCalls contextCalls = { .read = readContext, .write = writeContext, .open = openContext, .close = closeContext };

// MARK: - From a window to the glass

#define TAG_GLASS               0x00040001u     // the firmware gives the same one again
#define TAG_GLASS_SIZE          0x00040003u
#define TAG_GLASS_PITCH         0x00040008u
#define TAG_GLASS_ORDER         0x00040006u     // 0: a pixel is the number 0xRRGGBB
#define FIRMWARE_REACHES        0x3FFFFFFFu
#define PART_LISTS              0x00001000u     // where the GPU sees them: what is done for each tile of a part, and behind that one list that draws all parts
#define PART_BYTES              64u
#define SOURCE_ADDRESS          0x10000000u     // all rows that any part needs
#define SHOWN_ADDRESS           0x20000000u
#define GLASS_ADDRESS           0x30000000u
#define TILE                    64u

static Context *glassContext;
static uint8_t *partLists;
static struct { uint32_t address, bytesPerRow, width, height; } glass;       // address 0: there is none that can be used

#define GLASS_SHAPE             0x107C580030    // the display chip's own word for the size it shows
static uint32_t glassShape;                     // when the glass was found: another one means another glass

static int findGlass(void) {
    glassShape = readRegister(GLASS_SHAPE);
    uint32_t size[2] = { 0, 0 }, pitch[1] = { 0 }, order[1] = { 1 }, place[2] = { PAGE_BYTES, 0 };
    if (askFirmware(TAG_GLASS_SIZE, size, 2) < 0 || askFirmware(TAG_GLASS_PITCH, pitch, 1) < 0 || askFirmware(TAG_GLASS_ORDER, order, 1) < 0 || askFirmware(TAG_GLASS, place, 2) < 0) return 0;
    if (order[0] || pitch[0] < size[0] * 4 || !size[0] || !size[1] || place[1] < pitch[0] * size[1]) return 0;
    glass.address = place[0] & FIRMWARE_REACHES;
    glass.bytesPerRow = pitch[0]; glass.width = size[0]; glass.height = size[1];
    return glass.address % PAGE_BYTES == 0;
}

// Shows the GPU the pages of the program from there on, and behind them some that are nobody's, which tiles may reach.
static int enterPages(uint32_t at, uint32_t here, uint32_t byteCount, uint32_t beyond) {
    uint32_t *entries = glassContext->table + at / PAGE_BYTES, count = (here % PAGE_BYTES + byteCount + PAGE_BYTES - 1) / PAGE_BYTES, nobody = ENTRY_USABLE | (uint32_t)(physicalAddress(ownFaultPage) / PAGE_BYTES);
    for (uint32_t page = 0; page < count; page++) {
        uint64_t found = findPage((here / PAGE_BYTES + page) * PAGE_BYTES);
        if (found == 1) return 0;
        entries[page] = ENTRY_USABLE | (uint32_t)(found / PAGE_BYTES);
    }
    beyond = beyond / PAGE_BYTES + 1;
    for (uint32_t page = count; page < count + beyond; page++) entries[page] = nobody;
    settleMemory(entries, (count + beyond) * 4);
    return 1;
}

static void moveRows(uint32_t code, uint32_t address, uint32_t bytesPerRow, int isTurned) { // between a tile and rows of pixels
    beginCommand(code, 13);
    put(13, 12, 6, 27);
    put(13, 19, 1, (uint32_t)isTurned);         // the bytes of a pixel the other way round
    put(13, 28, 20, bytesPerRow);
    put(13, 64, 32, address);
}

// MARK: The monitor's beam

#define BEAM                    0x107C580044    // in the low bits the row the display chip fetches for the monitor
#define BEAM_ROW                0x1FFFu
#define FRAME_MICROSECONDS      16667u
#define ROWS_BETWEEN            45u             // that pass between two pictures
#define ROWS_AHEAD              24u             // that the chip has fetched already, and then some

static uint32_t copyMicroseconds = 2000;        // that a copy of all takes at least, by the last ones
#define LEAST_ROWS              96u             // that are worth a job of their own

// A copy goes down behind the beam, so that nobody sees a part of the old picture with one of the new one: what the beam has passed gets the new
// one, and has to have it before the beam comes again. That leaves nearly all of the time between two pictures, and others may draw in between.
typedef struct { uint32_t next, bottom, rowsPassed; uint64_t start; } Chase;     // next: the row it goes on with. rowsPassed: by the beam at `start`, counted from the top of the picture that is passed

static uint32_t beamRow(void) { return readRegister(BEAM) & BEAM_ROW; }
static void beginChase(Chase *chase) {
    uint32_t row = beamRow();
    chase->start = uptimeMicroseconds();
    chase->rowsPassed = row + ROWS_AHEAD < chase->next ? row + glass.height + ROWS_BETWEEN : row;      // it has not come to the first row yet: the last time it has passed all
}
// Up to which row the copy may go now, or how long it has to wait for the next ones.
static uint32_t chaseEnd(const Chase *chase, uint32_t *wait) {
    uint32_t all = glass.height + ROWS_BETWEEN, passed = chase->rowsPassed + (uint32_t)((uptimeMicroseconds() - chase->start) * all / FRAME_MICROSECONDS), row = beamRow();
    int32_t off = (int32_t)(row - passed % all);           // the clock says which picture it is, the beam where in it
    if (off > (int32_t)all / 2) off -= (int32_t)all;
    if (off < -(int32_t)all / 2) off += (int32_t)all;
    passed += (uint32_t)off;
    uint32_t gains = copyMicroseconds / 2 * all / FRAME_MICROSECONDS, enough = chase->bottom + ROWS_AHEAD - gains, end = passed > ROWS_AHEAD ? (passed - ROWS_AHEAD) / 16 * 16 : 0;     // gains: how far the beam goes while all is copied
    if (enough < chase->next + ROWS_AHEAD) enough = chase->next + ROWS_AHEAD;
    if (passed >= enough || end >= chase->bottom) return chase->bottom;
    if (end >= chase->next + LEAST_ROWS) return end;
    uint32_t wanted = chase->next + LEAST_ROWS + ROWS_AHEAD + 16;
    if (wanted > enough) wanted = enough;
    *wait = wanted > passed ? (wanted - passed) * FRAME_MICROSECONDS / all + 1 : 1;
    return 0;
}

// Every tile is taken from the window and goes to both. The part is a picture of its own in the list for all.
static void addPart(const GpuGlassOrder *order, const GpuGlassPart *part, uint32_t which, uint32_t from, uint32_t shown, uint32_t onGlass) {
    uint32_t base = PART_LISTS + which * PART_BYTES, across = (part->width + TILE - 1) / TILE, down = (part->height + TILE - 1) / TILE, wide = 1, high = 1;
    list = partLists + which * PART_BYTES;
    uint32_t place = listLength;
    listLength = 0;
    beginCommand(125, 1);
    moveRows(30, from, order->sourceBytesPerRow, 0);
    beginCommand(26, 1);
    moveRows(29, shown, order->shownBytesPerRow, 0);
    if (!order->isUnseen) moveRows(29, onGlass, glass.bytesPerRow, 1);
    beginCommand(27, 1);
    beginCommand(18, 1);
    uint32_t tileEnd = base + listLength;
    list = partLists;
    listLength = place;
    beginCommand(121, 9); put(9, 8, 16, part->width); put(9, 24, 16, part->height); put(9, 46, 1, 1); put(9, 52, 3, 3); put(9, 55, 3, 3);
    beginCommand(121, 9); put(9, 0, 3, 2); put(9, 18, 7, TILE / 2 - 1); put(9, 27, 5, 8);
    beginCommand(121, 9); put(9, 0, 4, 1); put(9, 16, 32, 0x3F800000);
    beginCommand(126, 2); put(2, 2, 1, 1);
    beginCommand(123, 5); put(5, 0, 32, PART_LISTS);
    while ((across + wide - 1) / wide * ((down + high - 1) / high) > 256) { if (wide < high) wide++; else high++; }
    uint32_t wideCount = (across + wide - 1) / wide, highCount = (down + high - 1) / high;
    beginCommand(122, 9); put(9, 0, 8, wide - 1); put(9, 8, 8, high - 1); put(9, 16, 8, wideCount); put(9, 24, 8, highCount); put(9, 32, 12, across); put(9, 44, 12, down);
    for (int turn = 0; turn < 2; turn++) { // tiles that are not stored: they take their settings
        beginCommand(124, 4);
        beginCommand(26, 1);
        beginCommand(29, 13); put(13, 0, 4, 8);
        if (!turn) beginCommand(25, 1);
        beginCommand(27, 1);
    }
    beginCommand(19, 1);
    beginCommand(20, 9); put(9, 0, 32, base); put(9, 32, 32, tileEnd);
    for (uint32_t y = 0; y < highCount; y++) for (uint32_t x = 0; x < wideCount; x++) { beginCommand(23, 3); put(3, 0, 8, x); put(3, 8, 8, y); }
    beginCommand(13, 1);
}

static void settleRows(uint32_t first, uint32_t bytesPerRow, const GpuGlassPart *part) { for (uint32_t row = 0; row < part->height; row++) settleMemory((const void *)(uintptr_t)(first + row * bytesPerRow), part->width * 4); }

static int isInGlass(const GpuGlassOrder *order, const GpuGlassPart *part) {
    return part->height && part->width <= glass.width && part->x <= glass.width - part->width && part->height <= glass.height && part->y <= glass.height - part->height
        && order->sourceBytesPerRow <= 65536 && order->shownBytesPerRow <= 65536 && !((order->sourceBytesPerRow | order->shownBytesPerRow | order->source | order->shown) & 3) && part->fromX <= 16384 && part->fromY <= 16384
        && (part->fromX + part->width) * 4 <= order->sourceBytesPerRow && (part->x + part->width) * 4 <= order->shownBytesPerRow;
}

// What all parts together reach over: rows of the glass and of the source, and where those are for the GPU.
typedef struct { uint32_t top, bottom, fromTop, fromBottom, from, shown, place; } Reach;

static int showParts(const GpuGlassOrder *order, Reach *reach) {
    *reach = (Reach){ .top = ~0u, .fromTop = ~0u };
    for (uint32_t which = 0; which < GPU_GLASS_PARTS; which++) {
        const GpuGlassPart *part = &order->parts[which];
        if (!part->width) continue;
        if (!isInGlass(order, part)) return -X51ErrorInvalid;
        if (part->y < reach->top) reach->top = part->y;
        if (part->y + part->height > reach->bottom) reach->bottom = part->y + part->height;
        if (part->fromY < reach->fromTop) reach->fromTop = part->fromY;
        if (part->fromY + part->height > reach->fromBottom) reach->fromBottom = part->fromY + part->height;
    }
    if (!reach->bottom) return 0;
    reach->from = order->source + reach->fromTop * order->sourceBytesPerRow; reach->shown = order->shown + reach->top * order->shownBytesPerRow; reach->place = glass.address + reach->top * glass.bytesPerRow;
    uint32_t rows = reach->bottom - reach->top, *entries = glassContext->table + GLASS_ADDRESS / PAGE_BYTES, pages = (reach->place % PAGE_BYTES + rows * glass.bytesPerRow + PAGE_BYTES - 1) / PAGE_BYTES;
    if (!enterPages(SOURCE_ADDRESS, reach->from, (reach->fromBottom - reach->fromTop) * order->sourceBytesPerRow, TILE * order->sourceBytesPerRow) || !enterPages(SHOWN_ADDRESS, reach->shown, rows * order->shownBytesPerRow, 0)) return -X51ErrorBadAddress;
    for (uint32_t page = 0; page < pages; page++) entries[page] = ENTRY_USABLE | (reach->place / PAGE_BYTES + page);
    settleMemory(entries, pages * 4);
    for (uint32_t which = 0; which < GPU_GLASS_PARTS; which++) if (order->parts[which].width) {
        const GpuGlassPart *part = &order->parts[which];
        settleRows(order->source + part->fromY * order->sourceBytesPerRow + part->fromX * 4, order->sourceBytesPerRow, part);
        settleRows(order->shown + part->y * order->shownBytesPerRow + part->x * 4, order->shownBytesPerRow, part);
    }
    return 0;
}

// The rows of all parts from `first` to `end`.
static int bringRows(const GpuGlassOrder *order, const Reach *reach, uint32_t first, uint32_t end) {
    uint32_t moreBytes = 0, wanted = 0, begin = GPU_GLASS_PARTS * PART_BYTES;
    length = errorCount = 0;
    listLength = begin;
    for (uint32_t which = 0; which < GPU_GLASS_PARTS; which++) {
        GpuGlassPart part = order->parts[which];
        uint32_t cut = part.y < first ? first - part.y : 0, bottom = part.y + part.height < end ? part.y + part.height : end;
        if (!part.width || part.y + cut >= bottom) continue;
        wanted++;
        part.y += cut; part.fromY += cut; part.height = bottom - part.y;
        addPart(order, &part, which, SOURCE_ADDRESS + reach->from % PAGE_BYTES + (part.fromY - reach->fromTop) * order->sourceBytesPerRow + part.fromX * 4, SHOWN_ADDRESS + reach->shown % PAGE_BYTES + (part.y - reach->top) * order->shownBytesPerRow + part.x * 4,
            GLASS_ADDRESS + reach->place % PAGE_BYTES + (part.y - reach->top) * glass.bytesPerRow + part.x * 4);
    }
    uint32_t listEnd = listLength;
    settleMemory(partLists, listEnd);
    list = NULL;
    listLength = 0;
    if (!wanted) return 0;
    if (!showContext(glassContext) || !forgetMap()) return -X51ErrorDevice;
    writeRegister(CORE_CAUSES_HIDE, ~0u);
    writeRegister(HUB_CAUSES_HIDE, ~0u);
    writeRegister(HUB_CAUSES_CLEAR, ~0u);
    uint64_t start = uptimeMicroseconds();
    int isDone = 1;
    writeRegister(CORE_CAUSES_CLEAR, ~0u);
    forgetCaches();
    uint32_t before = readRegister(LIST_PICTURES), done = 0;
    writeRegister(LIST_START, PART_LISTS + begin);
    writeRegister(LIST_END, PART_LISTS + listEnd);
    while (isDone && done < wanted) { // several may end between two looks
        isDone = waitForCause(glassContext, CAUSE_PICTURE_DONE, &moreBytes);
        writeRegister(CORE_CAUSES_CLEAR, CAUSE_PICTURE_DONE);
        done = (readRegister(LIST_PICTURES) - before) & 255;
    }
    isDone = isDone && settleCaches();
    if (first == reach->top && end == reach->bottom) {
        uint32_t took = (uint32_t)(uptimeMicroseconds() - start);
        copyMicroseconds = took < copyMicroseconds ? took : copyMicroseconds + (took - copyMicroseconds) / 64;      // faster at once, slower by and by
        if (copyMicroseconds > FRAME_MICROSECONDS / 4) copyMicroseconds = FRAME_MICROSECONDS / 4;
    }
    if (isDone && !errorCount) return 0;
    say("a window for the glass: list at %x\n", readRegister(LIST_PLACE));
    tellTrouble();
    leave(1);
    seenContext = NULL;
    isShowing = 0;
    return -X51ErrorDevice;
}

static int writeGlass(void *place, DeviceRequest *request) {
    static GpuGlassOrder order;
    Reach reach;
    if (request->byteCount != sizeof order) return -X51ErrorInvalid;
    if (readRegister(GLASS_SHAPE) != glassShape && !findGlass()) { glassShape = 0; return -X51ErrorNotSupported; }
    memcpy(&order, request->bytes, sizeof order);
    int status = showParts(&order, &reach);
    if (status < 0 || !reach.bottom) return status < 0 ? status : (int)sizeof order;
    Chase chase = { .next = reach.top, .bottom = reach.bottom };
    while (chase.next < chase.bottom && status >= 0) {
        uint32_t wait = 0;
        if (chase.next == reach.top) beginChase(&chase);
        if (!order.isUnseen && !chaseEnd(&chase, &wait)) { // others may use the GPU until then
            if ((status = sleepOn(&isGlassWanted, (wait + 999) / 1000)) < 0) break;
            continue;
        }
        while (isTesting) {
            isGlassWanted = 1;
            if ((status = sleepOn(&isTesting, 0)) < 0) break;
        }
        isGlassWanted = 0;
        if (status < 0) { wake(&isTesting); break; }
        if (chase.next == reach.top) beginChase(&chase);
        uint32_t end = order.isUnseen ? chase.bottom : chaseEnd(&chase, &wait);
        if (!end) { wake(&isTesting); continue; }       // it was not free in time: the next one's turn
        isTesting = 1;
        status = bringRows(&order, &reach, chase.next, end);
        chase.next = end;
        isChasing = end < chase.bottom;     // its source stays as it is until all is there
        isTesting = 0;
        wake(&isTesting);
    }
    if (isChasing) { isChasing = 0; wake(&isTesting); }
    for (uint32_t which = 0; which < GPU_GLASS_PARTS && status >= 0; which++) if (order.parts[which].width) settleRows(order.shown + order.parts[which].y * order.shownBytesPerRow + order.parts[which].x * 4, order.shownBytesPerRow, &order.parts[which]);       // what the processor has read ahead of it
    return status < 0 ? status : (int)sizeof order;
}

static void closeGlass(void *place) {
    while (isTesting) sleepMilliseconds(10);
    if (seenContext == glassContext) seenContext = NULL;
    if (partLists) release(partLists, GPU_GLASS_PARTS * PAGE_BYTES);
    if (glassContext->table) release(glassContext->table, TABLE_BYTES);
    release(glassContext, sizeof *glassContext);
    glassContext = NULL;
    partLists = NULL;
}
static int openGlass(void *place) {
    if (glassContext) return -X51ErrorBusy;
    if (!findGlass()) return -X51ErrorNotSupported;
    if (!ownFaultPage && !(ownFaultPage = allocate(PAGE_BYTES))) return -X51ErrorOutOfMemory;
    glassContext = allocate(sizeof *glassContext);
    if (!glassContext) return -X51ErrorOutOfMemory;
    glassContext->table = allocateLarge(TABLE_BYTES);
    partLists = allocate(GPU_GLASS_PARTS * PAGE_BYTES);
    if (!glassContext->table || !partLists) { closeGlass(place); return -X51ErrorOutOfMemory; }
    settleMemory(ownFaultPage, PAGE_BYTES);
    for (uint32_t which = 0; which < GPU_GLASS_PARTS; which++) glassContext->table[PART_LISTS / PAGE_BYTES + which] = ENTRY_USABLE | (uint32_t)(physicalAddress(partLists + which * PAGE_BYTES) / PAGE_BYTES);
    settleMemory(glassContext->table, TABLE_BYTES);
    return 0;
}
static const DeviceCalls glassCalls = { .write = writeGlass, .open = openGlass, .close = closeGlass };

int startDriver(void) {
    int status = publishDevice("gpu", 0666, &calls, NULL);
    if (status == 0) status = publishDevice("gpujob", 0600, &jobCalls, NULL);
    if (status < 0 || !isBoard("Raspberry Pi 5")) return status;
    status = handleInterrupt(CORE_INTERRUPT, handleCoreInterrupt, NULL);
    if (status == 0) status = publishDevice("gpuglass", 0666, &glassCalls, NULL);
    for (uint32_t index = 0; index < GPU_CONTEXTS && status == 0; index++) {
        char name[8];
        formatText(name, sizeof name, "gpu%u", index);
        status = publishDevice(name, 0666, &contextCalls, &contexts[index]);
    }
    if (status == 0) {
        isWorkerRunning = 1;
        if ((status = startTask("gpu", runQueues, NULL)) < 0) isWorkerRunning = 0; else status = 0;
    }
    return status;
}
int stopDriver(void) {
    if (isTesting) return -X51ErrorBusy;
    isWorkerEnding = 1;
    wake(&queued);
    while (isWorkerRunning) sleepOn(&isWorkerRunning, 100);
    if (isBoard("Raspberry Pi 5") && isOn) writeAndWait(CORE_CAUSES_HIDE, ~0u);
    if (arena) release(arena, ARENA_BYTES);
    if (ownFaultPage) release(ownFaultPage, PAGE_BYTES);
    arena = NULL;
    return 0;
}
