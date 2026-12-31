// The monitor of a Mac without a display of its own. iBoot leaves it dark, and gives a small picture nobody sees. A processor
// of its own runs Apple's firmware for the display, which iBoot has loaded and started; this wakes it, has it switch the monitor
// on in a size the desktop has room in, shows it the picture's memory, and lets it sleep again: the picture stays.
//
// How it is talked to is from m1n1 (src/dcp_iboot, afk, rtkit, dart and display; MIT licence, The Asahi Linux Contributors).
// This runs before there are interrupts and other processes, so it waits by looking.
#include "Peripherals.h"

#define DISPLAY_POWER           0x23B710018
#define POWER_IS_RESET          (1u << 31)
#define POWER_IS_CUT_OFF        (1u << 10)
#define FIRMWARE                0x231C00000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)

// Whom a letter is for or from. Kinds are in bits 52 to 59, those of the display's post in 48 to 63.
enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8, PostDisplay = 0x23 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, ReportsStart = 8, ReportsMore = 12 };
enum { RingHello = 0x80, RingStarted = 0x86, RingWantsMemory = 0x89, RingToIt = 0x8A, RingFromIt = 0x8B, RingHasMemory = 0xA1, RingWritten = 0xA2, RingStart = 0xA3, RingEnd = 0xC0, RingEnded = 0xC1 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define RING_LETTER(kind)       ((uint64_t)(kind) << 48)
#define VERSION                 12u
#define POWER_ON                0x20u
#define POWER_WAKES             0x220u
#define POWER_QUIET             0x10u
#define POWER_SLEEPS            0x01u

static uint64_t deadline;
static void allow(uint32_t milliseconds) { deadline = readTimeBase() + ticksFromMilliseconds(milliseconds); }
static int isLate(void) { return readTimeBase() > deadline; }
static void pauseFor(uint32_t milliseconds) { uint64_t end = readTimeBase() + ticksFromMilliseconds(milliseconds); while (readTimeBase() < end) {} }
static void settle(void) { __asm__ volatile("dsb sy" ::: "memory"); }

// MARK: - What the firmware sees: pages of 16 KB in two levels, for it and for what draws the glass

#define FIRMWARE_TRANSLATION    0x23130C000
#define GLASS_TRANSLATION       0x231304000
#define TRANSLATE_COMMAND       0x20
#define TRANSLATE_WHICH         0x34
#define TRANSLATE_TABLE         0x200
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_PAGE_ORDER       2u
#define DEVICE_ENTRIES          2048u
#define TABLE_REACHES           (DEVICE_PAGE * DEVICE_ENTRIES)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)
#define ENTRY_ADDRESS           0xFFFFFFC000ull
#define SEEN_FROM               0x10000000ull           // iBoot has nothing there
#define SEEN_BY_FIRMWARE        0xF00000000ull          // it has all of this memory from here on

static struct { void *here; uint32_t order; } blocks[8];
static uint32_t blockCount;
static uint64_t *firmwareTables, *ownTable, nextSeen;
static int hasFailed;

static uint64_t *tablesOf(PhysicalAddress translation) {
    uint32_t told = readDevice(translation + TRANSLATE_TABLE);
    if (!(told & TABLE_IS_THERE)) return NULL;
    PhysicalAddress address = (uint64_t)(told & ~TABLE_IS_THERE) << 12;
    mapGlass(address, address + DEVICE_PAGE);
    return kernelAddress(address);
}
static uint64_t *tableIn(const uint64_t *tables, uint32_t index) {
    if (!(tables[index] & ENTRY_IS_THERE)) return NULL;
    PhysicalAddress address = tables[index] & ENTRY_ADDRESS;
    mapGlass(address, address + DEVICE_PAGE);
    return kernelAddress(address);
}
static void forgetTables(void) {
    settle();
    writeDevice(FIRMWARE_TRANSLATION + TRANSLATE_WHICH, 1);
    writeDevice(FIRMWARE_TRANSLATION + TRANSLATE_COMMAND, COMMAND_FORGET);
    while (readDevice(FIRMWARE_TRANSLATION + TRANSLATE_COMMAND) & COMMAND_IS_BUSY && !isLate()) {}
}

// Where iBoot shows the glass, and how much of it lies there without a gap. 0: nowhere.
static uint64_t findGlassSeen(PhysicalAddress glass, uint64_t *byteCount) {
    const uint64_t *tables = tablesOf(GLASS_TRANSLATION);
    uint64_t start = 0;
    *byteCount = 0;
    for (uint32_t index = 0; tables && index < DEVICE_ENTRIES; index++) {
        const uint64_t *table = tableIn(tables, index);
        for (uint32_t page = 0; page < DEVICE_ENTRIES; page++) {
            int isIt = table && table[page] & ENTRY_IS_THERE && (table[page] & ENTRY_ADDRESS) == glass + *byteCount;
            if (isIt) { if (!*byteCount) start = index * TABLE_REACHES + page * DEVICE_PAGE; *byteCount += DEVICE_PAGE; }
            else if (*byteCount) return start;
        }
    }
    return start;
}

static void *shareMemory(uint32_t byteCount, uint64_t *seen) {
    uint32_t order = orderForBytes(byteCount < DEVICE_PAGE ? (uint32_t)DEVICE_PAGE : byteCount);
    uint64_t all = (uint64_t)PAGE_SIZE << order;
    if (blockCount == sizeof blocks / sizeof *blocks || nextSeen + all > SEEN_FROM + TABLE_REACHES) return NULL;
    void *here = allocatePages(order);
    if (!here) return NULL;
    memset(here, 0, all);
    blocks[blockCount].here = here;
    blocks[blockCount++].order = order;
    for (uint64_t offset = 0; offset < all; offset += DEVICE_PAGE) ownTable[(nextSeen + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (physicalAddress(here) + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    forgetTables();
    *seen = nextSeen | SEEN_BY_FIRMWARE;
    nextSeen += all;
    return here;
}
static int openMemory(void) {
    firmwareTables = tablesOf(FIRMWARE_TRANSLATION);
    if (!firmwareTables || firmwareTables[SEEN_FROM / TABLE_REACHES] & ENTRY_IS_THERE) return 0;
    ownTable = allocatePages(DEVICE_PAGE_ORDER);
    if (!ownTable) return 0;
    memset(ownTable, 0, DEVICE_PAGE);
    settle();
    firmwareTables[SEEN_FROM / TABLE_REACHES] = physicalAddress(ownTable) | ENTRY_IS_THERE;
    nextSeen = SEEN_FROM;
    return 1;
}
static void closeMemory(void) {         // only when the firmware sleeps
    firmwareTables[SEEN_FROM / TABLE_REACHES] = 0;
    forgetTables();
    while (blockCount) { blockCount--; releasePages(blocks[blockCount].here, blocks[blockCount].order); }
    releasePages(ownTable, DEVICE_PAGE_ORDER);
}

// MARK: - Letters

static uint32_t firmwarePower, ownPower;
static int isSaid;                      // all posts there are

static void sendLetter(uint32_t post, uint64_t letter) {
    while (readDevice(LETTERS_OUT_STATE) & LETTERS_FULL) if (isLate()) { hasFailed = 1; return; }
    settle();
    *(volatile uint64_t *)kernelAddress(LETTERS_OUT) = letter;
    *(volatile uint64_t *)kernelAddress(LETTERS_OUT + 8) = post;
    settle();
}
static void startPost(uint32_t post) { sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)post << 32 | 2); }

static void answerManager(uint64_t letter) {
    static uint32_t posts;
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello:
        if ((low & 0xFFFF) > VERSION || low >> 16 < VERSION) { kernelPrint("Monitor: its firmware speaks versions %u to %u\n", (unsigned)(low & 0xFFFF), (unsigned)(low >> 16)); hasFailed = 1; return; }
        sendLetter(PostManager, LETTER(ManagerHelloToo) | VERSION << 16 | VERSION);
        break;
    case ManagerPosts: {
        static const uint8_t wanted[] = { PostDebug, PostCrashes, PostLog, PostReports, PostSystemLog };
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0) posts = low;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        for (uint32_t index = 0; index < sizeof wanted; index++) if (posts >> wanted[index] & 1) startPost(wanted[index]);
        isSaid = 1;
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
    if (!shareMemory((uint32_t)pages << 12, &seen)) { hasFailed = 1; return; }
    sendLetter(post, LETTER(WantsMemory) | pages << 44 | seen);
}

// MARK: - The two rings, in memory that is shared: each a head, and then what was said, in steps of 64 bytes

#define RING_STEP               64u
#define ITEM_MARK               0x20504F49u     // " POI"
typedef struct { volatile uint32_t byteCount, unused[15], read, unused2[15], written, unused3[15]; uint8_t bytes[]; } Ring;
typedef struct { uint32_t mark, byteCount, channel, kind; uint8_t bytes[]; } Item;
enum { ItemNotice = 0, ItemCommand = 3, ItemReply = 4 };
typedef struct __attribute__((packed)) {
    uint8_t version; uint16_t number; uint8_t unused; uint32_t unused2; uint64_t time;
    uint32_t byteCount; uint8_t ownVersion, category; uint16_t type; uint64_t ownTime; uint16_t ownNumber; uint8_t unused3, flags; uint32_t inlineCount;
} Envelope;
_Static_assert(sizeof(Envelope) == 40, "as the firmware has it");
enum { CategoryReport = 0x00, CategoryReply = 0x20, CategoryCommand = 0x30, TypeAnnounce = 0x30, TypeService = 0xC0 };
typedef struct __attribute__((packed)) { uint32_t status; uint64_t answer, question; uint32_t answerBytes, questionBytes; uint16_t cookies; } Command;

static uint8_t *ringMemory;
static uint32_t ringBytes;
static uint16_t ringTag;
static Ring *toIt, *fromIt;
static int isOpen;

static void answerRings(uint64_t letter) {
    uint32_t start = (uint32_t)(letter >> 32 & 0xFFFF) * RING_STEP, size = (uint32_t)(letter >> 16 & 0xFFFF) * RING_STEP;
    uint64_t seen;
    switch (letter >> 48) {
    case RingWantsMemory:
        if (ringMemory || !(ringMemory = shareMemory(size, &seen))) { hasFailed = 1; return; }
        ringBytes = size;
        ringTag = (uint16_t)letter;
        sendLetter(PostDisplay, RING_LETTER(RingHasMemory) | seen);
        break;
    case RingToIt: case RingFromIt: {
        Ring *ring = (Ring *)(void *)(ringMemory + start);
        if (!ringMemory || (uint16_t)letter != ringTag || start > ringBytes || size > ringBytes - start || size < sizeof(Ring) || ring->byteCount != size - sizeof(Ring)) { hasFailed = 1; return; }
        if (letter >> 48 == RingToIt) toIt = ring; else fromIt = ring;
        if (toIt && fromIt) sendLetter(PostDisplay, RING_LETTER(RingStart));
        break;
    }
    case RingStarted: isOpen = 1; break;
    case RingEnded: isOpen = 0; break;
    default: break;                     // that something was written is seen in the ring
    }
}

static void takeLetters(void) {
    static int hasCrashMemory;
    while (!hasFailed && !(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = *(volatile uint64_t *)kernelAddress(LETTERS_IN);
        uint32_t post = (uint32_t)*(volatile uint64_t *)kernelAddress(LETTERS_IN + 8) & 0xFF, kind = letter >> 52 & 0xFF;
        settle();
        if (post == PostManager) answerManager(letter);
        else if (post == PostDisplay) answerRings(letter);
        else if (post == PostCrashes && kind == WantsMemory) {
            if (hasCrashMemory) { kernelPrint("Monitor: its firmware has stopped\n"); hasFailed = 1; return; }
            hasCrashMemory = 1;
            giveMemory(post, letter);
        }
        else if ((post == PostLog || post == PostReports) && kind == WantsMemory) giveMemory(post, letter);
        else if ((post == PostLog && kind == LogLine) || (post == PostReports && (kind == ReportsStart || kind == ReportsMore))) sendLetter(post, letter);      // read
    }
}
static int waitForPower(const uint32_t *power, uint32_t wanted) {
    while (*power != wanted) { takeLetters(); if (hasFailed || isLate()) return 0; }
    return 1;
}

static uint32_t afterItem(const Ring *ring, uint32_t place, uint32_t byteCount) {
    place = (place + (uint32_t)sizeof(Item) + byteCount + RING_STEP - 1) & ~(RING_STEP - 1);
    return place >= ring->byteCount ? 0 : place;
}
static int say(uint32_t channel, const void *bytes, uint32_t byteCount) { // nothing else is under way, so there is room
    uint32_t place = toIt->written, room = toIt->byteCount;
    Item head = { ITEM_MARK, byteCount, channel, ItemCommand };
    if (place >= room || byteCount > room / 4) return 0;
    memcpy(toIt->bytes + place, &head, sizeof head);
    if (byteCount > room - place - sizeof head) { place = 0; memcpy(toIt->bytes, &head, sizeof head); }
    memcpy(toIt->bytes + place + sizeof head, bytes, byteCount);
    settle();
    toIt->written = place = afterItem(toIt, place, byteCount);
    sendLetter(PostDisplay, RING_LETTER(RingWritten) | place);
    return !hasFailed;
}
// The next one it has said, or NULL if it takes too long. Behind its envelope are `byteCount` bytes. It is there until passItem.
static const Item *hear(const Envelope **envelope, const uint8_t **bytes, uint32_t *byteCount) {
    while (fromIt->read == fromIt->written) { takeLetters(); if (hasFailed || isLate()) return NULL; }
    settle();
    uint32_t place = fromIt->read, room = fromIt->byteCount;
    if (place > room - sizeof(Item)) return NULL;
    const Item *item = (const Item *)(const void *)(fromIt->bytes + place);
    if (item->mark == ITEM_MARK && item->byteCount > room - place - sizeof(Item)) { fromIt->read = 0; item = (const Item *)(const void *)fromIt->bytes; }
    if (item->mark != ITEM_MARK || item->byteCount < sizeof(Envelope) || item->byteCount > room - sizeof(Item)) { hasFailed = 1; return NULL; }
    *envelope = (const Envelope *)(const void *)item->bytes;
    *bytes = item->bytes + sizeof(Envelope);
    *byteCount = item->byteCount - (uint32_t)sizeof(Envelope);
    return item;
}
static void passItem(const Item *item) { settle(); fromIt->read = afterItem(fromIt, (uint32_t)((const uint8_t *)item - fromIt->bytes), item->byteCount); }

// MARK: - What can be asked

enum { AskSurface = 1, AskPower = 2, AskMonitor = 3, AskSizes = 4, AskColors = 5, AskMode = 6 };
#define TALK_BYTES              0x4000u
typedef struct { uint32_t what, byteCount, unused[2]; uint8_t bytes[]; } Question;
typedef struct { uint32_t what, byteCount; uint8_t bytes[]; } Answer;
typedef struct { uint32_t isUsable, width, height, rate, unused[2]; } Size;     // rate: 65536ths of pictures a second
typedef struct { uint32_t isUsable, colorimetry, curve, encoding, bits, unused; } Color;
typedef struct __attribute__((packed)) { uint32_t unused; uint64_t address; uint32_t tileBytes, bytesPerRow, unused2[4], format, unused3; } Plane;
typedef struct __attribute__((packed)) { Plane planes[3]; uint32_t unused, planeCount, width, height, format, colors, curve; uint8_t turn, unused2[3]; } Surface;
_Static_assert(sizeof(Surface) == 164 && sizeof(Size) == 24 && sizeof(Color) == 24, "as the firmware has them");
#define FORMAT_ROWS             1u
#define FORMAT_TEN_BITS         9u
#define COLORS_USUAL            2u
#define CURVE_USUAL             1u

static Question *question;
static Answer *answer;
static uint64_t questionSeen, answerSeen;
static uint32_t channel;

static int findChannel(void) { // the firmware says what there is: one is the display's
    static const char wanted[] = "disp0-service";
    const Envelope *envelope;
    const uint8_t *bytes;
    uint32_t byteCount;
    for (const Item *item; (item = hear(&envelope, &bytes, &byteCount)); passItem(item)) {
        if (envelope->category != CategoryReport || envelope->type != TypeAnnounce) continue;
        for (uint32_t place = 0; place + sizeof wanted - 1 <= byteCount; place++) if (memcmp(bytes + place, wanted, sizeof wanted - 1) == 0) { channel = item->channel; passItem(item); return 1; }
    }
    return 0;
}

static int ask(uint32_t what, uint32_t byteCount, uint32_t milliseconds) { // what is asked with is in question->bytes. 0: no
    static uint16_t number;
    struct __attribute__((packed)) { Envelope envelope; Command command; } letter = {
        .envelope = { .version = 2, .number = number++, .byteCount = sizeof(Command), .ownVersion = 4, .category = CategoryCommand, .type = TypeService },
        .command = { .question = questionSeen, .questionBytes = (uint32_t)sizeof(Question) + byteCount, .answer = answerSeen, .answerBytes = TALK_BYTES } };
    const Envelope *envelope;
    const uint8_t *bytes;
    uint32_t count, status = ~0u;
    allow(milliseconds);
    question->what = what;
    question->byteCount = (uint32_t)sizeof(Question) + byteCount;
    if (!say(channel, &letter, sizeof letter)) return 0;
    for (const Item *item; (item = hear(&envelope, &bytes, &count));) {
        int isIt = envelope->category == CategoryReply && envelope->type == TypeService && count >= sizeof status;
        if (isIt) memcpy(&status, bytes, sizeof status);
        passItem(item);
        if (!isIt) continue;
        if (status) kernelPrint("Monitor: %u was answered with %x\n", (unsigned)what, (unsigned)status);
        return status == 0;
    }
    if (!hasFailed) kernelPrint("Monitor: %u was not answered\n", (unsigned)what);
    hasFailed = 1;
    return 0;
}

// MARK: - All of it

// The one with more pixels, up to 1920 x 1200; larger ones only if there is no other; then the one with more pictures a second, up to 60.
static int isBetter(const Size *one, const Size *other) {
    int isUsual = one->width <= 1920 && one->height <= 1200, isOtherUsual = other->width <= 1920 && other->height <= 1200;
    if (isUsual != isOtherUsual) return isUsual;
    int isCalm = one->rate <= 60u << 16, isOtherCalm = other->rate <= 60u << 16;
    if (isCalm != isOtherCalm) return isCalm;
    if (one->width != other->width) return one->width > other->width;
    if (one->height != other->height) return one->height > other->height;
    return one->rate > other->rate;
}
static int isPlainer(const Color *one, const Color *other) {
    if (one->bits != other->bits) return one->bits > other->bits;
    if (one->colorimetry != other->colorimetry) return one->colorimetry < other->colorimetry;
    if (one->encoding != other->encoding) return one->encoding < other->encoding;
    return one->curve < other->curve;
}

static int wakeFirmware(void) {
    allow(3000);
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) | FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_WAKES);
    if (!waitForPower(&firmwarePower, POWER_ON) || !isSaid) return 0;
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
    startPost(PostDisplay);
    sendLetter(PostDisplay, RING_LETTER(RingHello));
    while (!isOpen) { takeLetters(); if (hasFailed || isLate()) return 0; }
    if (!findChannel()) return 0;
    question = shareMemory(TALK_BYTES, &questionSeen);
    answer = shareMemory(TALK_BYTES, &answerSeen);
    return question && answer;
}

static int letFirmwareSleep(void) {     // else a monitor that comes and goes would lose the picture
    allow(2000);
    sendLetter(PostDisplay, RING_LETTER(RingEnd));
    while (isOpen) { takeLetters(); if (hasFailed || isLate()) return 0; }
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_QUIET);
    if (!waitForPower(&ownPower, POWER_QUIET)) return 0;
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_SLEEPS);
    if (!waitForPower(&firmwarePower, POWER_SLEEPS)) return 0;
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) & ~FIRMWARE_RUNS);
    writeDevice(DISPLAY_POWER, readDevice(DISPLAY_POWER) | POWER_IS_CUT_OFF);
    writeDevice(DISPLAY_POWER, readDevice(DISPLAY_POWER) | POWER_IS_RESET);
    pauseFor(1);
    writeDevice(DISPLAY_POWER, readDevice(DISPLAY_POWER) & ~POWER_IS_RESET);
    writeDevice(DISPLAY_POWER, readDevice(DISPLAY_POWER) & ~POWER_IS_CUT_OFF);
    return 1;
}

static int switchOn(uint64_t seen, uint64_t room, uint32_t leastWidth, uint32_t leastHeight, Size *size) {
    uint32_t sizeCount = 0, colorCount = 0;
    for (uint32_t turn = 0; turn < 20 && (!sizeCount || !colorCount); turn++) {     // it does not know at once
        if (turn) pauseFor(100);
        if (!ask(AskMonitor, 0, 1000)) return 0;
        const uint32_t *told = (const uint32_t *)(const void *)answer->bytes;
        if (told[0] & 0xFF) { sizeCount = told[1]; colorCount = told[2]; }
    }
    if (!sizeCount || !colorCount) { kernelPrint("There is no monitor.\n"); return 0; }
    *(uint32_t *)(void *)question->bytes = 1;
    if (!ask(AskPower, 1, 5000)) return 0;
    pauseFor(100);

    Color color = { .isUsable = 0 };
    *size = (Size){ .isUsable = 0 };
    if (!ask(AskSizes, 0, 1000)) return 0;
    const Size *sizes = (const Size *)(const void *)(answer->bytes + 4);
    sizeCount = *(const uint32_t *)(const void *)answer->bytes;
    for (uint32_t index = 0; index < sizeCount && index < (TALK_BYTES - 12) / sizeof *sizes; index++) {
        const Size *one = &sizes[index];
        if (!one->isUsable || one->width < leastWidth || one->height < leastHeight || one->width > 16384 || (uint64_t)one->width * 4 * one->height > room) continue;
        if (!size->isUsable || isBetter(one, size)) *size = *one;
    }
    if (!ask(AskColors, 0, 1000)) return 0;
    const Color *colors = (const Color *)(const void *)(answer->bytes + 4);
    colorCount = *(const uint32_t *)(const void *)answer->bytes;
    for (uint32_t index = 0; index < colorCount && index < (TALK_BYTES - 12) / sizeof *colors; index++) if (colors[index].isUsable && colors[index].bits <= 32 && (!color.isUsable || isPlainer(&colors[index], &color))) color = colors[index];
    if (!size->isUsable || !color.isUsable) { kernelPrint("The monitor has no size the desktop has room in.\n"); return 0; }

    for (int turn = 0;; turn++) {
        memcpy(question->bytes, size, sizeof *size);
        memcpy(question->bytes + sizeof *size, &color, sizeof color);
        if (ask(AskMode, sizeof *size + sizeof color, 5000)) break;
        if (hasFailed || turn) return 0;
        pauseFor(500);
    }
    const Surface surface = { .planes = { { .address = seen, .bytesPerRow = size->width * 4, .format = FORMAT_ROWS } }, .planeCount = 1, .width = size->width, .height = size->height, .format = FORMAT_TEN_BITS, .colors = COLORS_USUAL, .curve = CURVE_USUAL };
    memcpy(question->bytes, &surface, sizeof surface);
    if (!ask(AskSurface, sizeof surface, 1000)) return 0;
    pauseFor(150);                      // until it is on the glass
    return 1;
}

int startMonitor(uint32_t leastWidth, uint32_t leastHeight) {
    uint64_t start = readTimeBase(), room;
    uint64_t seen = findGlassSeen(bootArguments.glassAddress, &room);
    Size size;
    allow(1000);
    if (!room || !openMemory()) { kernelPrint("Monitor: it is not known how its firmware sees memory\n"); return 0; }
    if (!wakeFirmware()) { kernelPrint("Monitor: its firmware does not start: power %x\n", (unsigned)firmwarePower); return 0; }
    int isOn = switchOn(seen, room, leastWidth, leastHeight, &size);
    if (!hasFailed && letFirmwareSleep()) closeMemory(); else kernelPrint("Monitor: its firmware does not go to sleep\n");
    if (!isOn) return 0;
    bootArguments.glassWidth = size.width;
    bootArguments.glassHeight = size.height;
    bootArguments.glassBytesPerRow = size.width * 4;
    bootArguments.glassDepth = 30;
    kernelPrint("Monitor: on, %u x %u, %u pictures a second, after %u ms\n", (unsigned)size.width, (unsigned)size.height, (unsigned)((size.rate + 0x8000) >> 16), (unsigned)((readTimeBase() - start) / (timeBaseFrequency() / 1000)));
    return 1;
}
