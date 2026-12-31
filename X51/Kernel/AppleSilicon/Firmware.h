// How one of Apple's firmwares is talked to: each runs on a processor of its own, which iBoot has loaded it for. A driver that
// includes this has said before where that is (FIRMWARE), what the firmware sees memory through (FIRMWARE_TRANSLATION), and what
// it adds to an address there (SEEN_BY_FIRMWARE). All of it is the driver's own: two drivers have nothing in common here.
//
// From m1n1 (src/rtkit, asc and dart; MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"

#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)
#define PATIENCE_MILLISECONDS   1000u

enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8, PostFirstOwn = 0x20 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, ReportsStart = 8, ReportsMore = 12 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define VERSION                 12u
#define POWER_ON                0x20u
#define POWER_WAKES             0x220u


static const char *trouble;
static int fail(const char *why) { if (!trouble) trouble = why; return 0; }
static void change(PhysicalAddress address, uint32_t mask, uint32_t value) { writeDevice(address, (readDevice(address) & ~mask) | value); }
static int becomes(PhysicalAddress address, uint32_t mask, uint32_t value) {
    for (uint32_t waited = 0; (readDevice(address) & mask) != value; waited++) {
        if (waited == PATIENCE_MILLISECONDS) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}
static int __attribute__((unused)) givePower(PhysicalAddress address) { change(address, 0x1000030F, 0xF); return becomes(address, 0xF0, 0xF0); }

// MARK: - What the firmware sees: pages of 16 KB in two levels

#define TRANSLATE_COMMAND       0x20
#define TRANSLATE_WHICH         0x34
#define TRANSLATE_TABLE         0x200
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_ENTRIES          2048u
#define TABLE_REACHES           (DEVICE_PAGE * DEVICE_ENTRIES)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)
#define SEEN_FROM               0x10000000ull           // iBoot has nothing there

static uint64_t ownTable[DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
static uint64_t nextSeen = SEEN_FROM;

static int forgetTables(PhysicalAddress translation) {
    __asm__ volatile("dsb sy" ::: "memory");
    writeDevice(translation + TRANSLATE_WHICH, 1);
    writeDevice(translation + TRANSLATE_COMMAND, COMMAND_FORGET);
    return becomes(translation + TRANSLATE_COMMAND, COMMAND_IS_BUSY, 0);
}
static void *shareMemory(uint32_t byteCount, uint64_t *seen) {
    uint32_t order = orderForBytes(byteCount < DEVICE_PAGE ? (uint32_t)DEVICE_PAGE : byteCount);
    uint64_t all = (uint64_t)PAGE_SIZE << order;
    void *here = nextSeen + all <= SEEN_FROM + TABLE_REACHES ? allocatePages(order) : NULL;
    if (!here) { fail("no memory for its firmware"); return NULL; }
    memset(here, 0, all);
    for (uint64_t offset = 0; offset < all; offset += DEVICE_PAGE) ownTable[(nextSeen + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (physicalAddress(here) + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    if (!forgetTables(FIRMWARE_TRANSLATION)) { fail("its translation stays busy"); return NULL; }
    *seen = nextSeen | SEEN_BY_FIRMWARE;
    nextSeen += all;
    return here;
}

// MARK: - Letters. Those of posts from PostFirstOwn on are for whoever includes this

static int sendLetter(uint32_t post, uint64_t letter) {
    if (!becomes(LETTERS_OUT_STATE, LETTERS_FULL, 0)) return fail("its firmware takes no letters");
    writeDeviceWide(LETTERS_OUT, letter);
    writeDeviceWide(LETTERS_OUT + 8, post);
    return 1;
}

static void takeLetter(uint32_t post, uint64_t letter);
static void takeRest(void);             // after all letters

static uint32_t firmwarePower, ownPower, posts;
static int areAllPostsSaid, hasCrashMemory;

static void startPost(uint32_t post) { sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)post << 32 | 2); }
static void answerManager(uint64_t letter) {
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello:
        if ((low & 0xFFFF) > VERSION || low >> 16 < VERSION) { fail("its firmware speaks another version"); return; }
        sendLetter(PostManager, LETTER(ManagerHelloToo) | VERSION << 16 | VERSION);
        break;
    case ManagerPosts: {
        static const uint8_t wanted[] = { PostDebug, PostCrashes, PostLog, PostReports, PostSystemLog };
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0) posts = low;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        for (uint32_t index = 0; index < sizeof wanted; index++) if (posts >> wanted[index] & 1) startPost(wanted[index]);
        areAllPostsSaid = 1;
        break;
    }
    case ManagerPowerIs: firmwarePower = low & 0xFFFF; break;
    case ManagerOwnPower: ownPower = low & 0xFFFF; break;
    default: break;
    }
}
static void giveMemory(uint32_t post, uint64_t letter) {
    uint64_t pages = letter >> 44 & 0xFF, seen;
    if (letter & 0x3FFFFFFFFFFull) return;          // it has some already
    void *memory = shareMemory((uint32_t)pages << 12, &seen);
    if (!memory) return;
    sendLetter(post, LETTER(WantsMemory) | pages << 44 | seen);
}
static void listen(void) {              // to all that is there
    while (!trouble && !(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = readDeviceWide(LETTERS_IN);
        uint32_t post = (uint32_t)readDeviceWide(LETTERS_IN + 8) & 0xFF, kind = letter >> 52 & 0xFF;
        if (post >= PostFirstOwn) takeLetter(post, letter);
        else if (post == PostManager) answerManager(letter);
        else if (post == PostCrashes && kind == WantsMemory) {
            if (hasCrashMemory) { fail("its firmware has stopped"); return; }
            hasCrashMemory = 1;
            giveMemory(post, letter);
        }
        else if ((post == PostLog || post == PostReports) && kind == WantsMemory) giveMemory(post, letter);
        else if (post == PostLog && kind == LogLine) sendLetter(post, letter);      // read
        else if (post == PostReports && (kind == ReportsStart || kind == ReportsMore)) sendLetter(post, letter);
    }
    takeRest();
}
static void __attribute__((unused)) listenFor(uint32_t milliseconds) { for (uint32_t waited = 0; waited < milliseconds && !trouble; waited += 5) { listen(); sleepMilliseconds(5); } }


static int startFirmware(void) {        // which can see its memory by now
    change(FIRMWARE_CONTROL, 0, FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_WAKES);
    for (uint32_t waited = 0; firmwarePower != POWER_ON || !areAllPostsSaid; waited++) {
        listen();
        if (trouble) return 0;
        if (waited == 3 * PATIENCE_MILLISECONDS) return fail("its firmware does not start");
        sleepMilliseconds(1);
    }
    return sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
}
