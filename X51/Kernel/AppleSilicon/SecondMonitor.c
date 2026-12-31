// The monitor behind Thunderbolt. The M1 has a second display processor for it, with firmware of Apple's as the first one's
// (Monitor.c), which iBoot has loaded and started too. This wakes it, connects it to the way Thunderbolt.c has opened, has it
// switch the screen on, and lets it show the same memory as the first monitor: both have the same picture, and nothing is copied.
// Not all of it works yet: the screen is read, its link is right and it takes a size, but no picture comes through the crossbar.
//
// How it is talked to is from m1n1 (src/afk, dcp and dcp/dptx_port_ep; MIT licence, The Asahi Linux Contributors), and how the
// crossbar is set from Asahi Linux's apple-display-crossbar.c (MIT licence).
#include "Peripherals.h"

#define POWER_FRONT             0x23B700368
#define POWER_PROCESSOR         0x23B700378     // needs the one before
#define FIRMWARE                0x271C00000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)
#define PATIENCE_MILLISECONDS   1000u

enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8, PostDisplay = 0x23, PostControllers = 0x24, PostPorts = 0x2A };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, ReportsStart = 8, ReportsMore = 12 };
enum { RingHello = 0x80, RingStarted = 0x86, RingWantsMemory = 0x89, RingToIt = 0x8A, RingFromIt = 0x8B, RingHasMemory = 0xA1, RingWritten = 0xA2, RingStart = 0xA3 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define RING_LETTER(kind)       ((uint64_t)(kind) << 48)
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
static int givePower(PhysicalAddress address) { change(address, 0x1000030F, 0xF); return becomes(address, 0xF0, 0xF0); }

// MARK: - What the firmware sees, and what draws the picture: pages of 16 KB in two levels, begun by iBoot

#define FIRMWARE_TRANSLATION    0x27130C000
#define PICTURE_TRANSLATION     0x271304000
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
#define SEEN_BY_FIRMWARE        0xF00000000ull          // it has all of this memory from here on

static uint64_t ownTables[2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));      // the firmware's, the picture's
static uint64_t nextSeen;

static int openTable(PhysicalAddress translation, uint64_t *own) {
    uint32_t told = readDevice(translation + TRANSLATE_TABLE);
    if (!(told & TABLE_IS_THERE)) return 0;
    PhysicalAddress address = (uint64_t)(told & ~TABLE_IS_THERE) << 12;
    mapGlass(address, address + DEVICE_PAGE);
    uint64_t *entry = (uint64_t *)kernelAddress(address) + SEEN_FROM / TABLE_REACHES, wanted = physicalAddress(own) | ENTRY_IS_THERE;
    if (*entry & ENTRY_IS_THERE && *entry != wanted) return 0;
    *entry = wanted;
    return 1;
}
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
    for (uint64_t offset = 0; offset < all; offset += DEVICE_PAGE) ownTables[0][(nextSeen + offset) / DEVICE_PAGE % DEVICE_ENTRIES] = (physicalAddress(here) + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    if (!forgetTables(FIRMWARE_TRANSLATION)) { fail("its translation stays busy"); return NULL; }
    *seen = nextSeen | SEEN_BY_FIRMWARE;
    nextSeen += all;
    return here;
}

// MARK: - Talks: each is a post of the firmware with two rings, in memory that is shared: a head, and then what was said,
// in steps of 64 bytes. One of the services behind a post is asked, and it may ask back

#define RING_STEP               64u
#define ITEM_MARK               0x20504F49u     // " POI"
#define TALK_BYTES              0x4000u
typedef struct { volatile uint32_t byteCount, unused[15], read, unused2[15], written, unused3[15]; uint8_t bytes[]; } Ring;
typedef struct { uint32_t mark, byteCount, channel, kind; uint8_t bytes[]; } Item;
enum { ItemNotice = 0, ItemCommand = 3, ItemReply = 4, ItemNoticeReply = 8 };
typedef struct __attribute__((packed)) {
    uint8_t version; uint16_t number; uint8_t unused; uint32_t unused2; uint64_t time;
    uint32_t byteCount; uint8_t ownVersion, category; uint16_t type; uint64_t ownTime; uint16_t ownNumber; uint8_t unused3, flags; uint32_t inlineCount;
} Envelope;
_Static_assert(sizeof(Envelope) == 40, "as the firmware has it");
enum { CategoryReport = 0x00, CategoryNotice = 0x10, CategoryReply = 0x20, CategoryCommand = 0x30, TypeAnnounce = 0x30, TypeService = 0xC0 };
typedef struct __attribute__((packed)) { uint32_t status; uint64_t answer, question; uint32_t answerBytes, questionBytes; uint16_t cookies; } Command;
typedef struct {
    uint32_t post;
    const char *service;                // what the one that is asked is called. NULL: none is
    uint8_t *memory, *question, *answer;
    uint32_t byteCount, channel, status;
    uint64_t questionSeen, answerSeen;
    Ring *toIt, *fromIt;
    uint16_t tag, number;
    int isOpen, isFound, hasAnswer;
} Talk;
static Talk display = { .post = PostDisplay, .service = "disp0-service" }, controllers = { .post = PostControllers }, port = { .post = PostPorts, .service = "dcpdptx-port-epic" };
static Talk *const talks[] = { &display, &controllers, &port };
#define TALK_COUNT              (sizeof talks / sizeof *talks)

static int sendLetter(uint32_t post, uint64_t letter) {
    if (!becomes(LETTERS_OUT_STATE, LETTERS_FULL, 0)) return fail("its firmware takes no letters");
    writeDeviceWide(LETTERS_OUT, letter);
    writeDeviceWide(LETTERS_OUT + 8, post);
    return 1;
}
static uint32_t afterItem(const Ring *ring, uint32_t place, uint32_t byteCount) {
    place = (place + (uint32_t)sizeof(Item) + byteCount + RING_STEP - 1) & ~(RING_STEP - 1);
    return place >= ring->byteCount ? 0 : place;
}
static int say(Talk *talk, uint32_t channel, uint32_t kind, const Envelope *envelope, const void *bytes, uint32_t byteCount) {
    uint32_t place = talk->toIt->written, room = talk->toIt->byteCount, all = (uint32_t)sizeof *envelope + byteCount;
    Item head = { ITEM_MARK, all, channel, kind };
    if (place >= room || all > room / 4) return fail("too much to say to its firmware");      // little is under way, so there is room
    memcpy(talk->toIt->bytes + place, &head, sizeof head);
    if (all > room - place - sizeof head) { place = 0; memcpy(talk->toIt->bytes, &head, sizeof head); }
    memcpy(talk->toIt->bytes + place + sizeof head, envelope, sizeof *envelope);
    memcpy(talk->toIt->bytes + place + sizeof head + sizeof *envelope, bytes, byteCount);
    __asm__ volatile("dsb sy" ::: "memory");
    talk->toIt->written = place = afterItem(talk->toIt, place, all);
    return sendLetter(talk->post, RING_LETTER(RingWritten) | place);
}

// MARK: - The way into Thunderbolt. How it is opened, and when, is what Apple's driver does: it was watched on a real mini

// Between the display processor and the socket's three ways: what each bit does is not known, only the order.
#define CROSSING                0x38304C000
enum { CrossingChoice = 0x60 };
static void setCrossing(uint32_t way) {
    enum { WriteClock = 0x00, WriteRest = 0x04, WriteOn = 0x08, ReadClock = 0x20, ReadRest = 0x28, ReadOn = 0x2C, OutClock = 0x40, OutRest = 0x48, OutOn = 0x4C, DisplayOn = 0x50, SocketOn = 0x70, Setting = 0xC00 };
    const uint32_t bit = 1u << way, readBit = 1u << 2 * way, outBit = 1u << 4 * way;       // of the display processor's port, and of the input
#define ON(place, bit)  change(CROSSING + (place), 0, bit)
#define OFF(place, bit) change(CROSSING + (place), bit, 0)
    writeDevice(CROSSING + Setting, 0);
    OFF(WriteRest, bit); OFF(ReadRest, bit); OFF(OutRest, outBit);
    ON(WriteOn, bit); ON(ReadOn, readBit); ON(OutOn, outBit);
    ON(WriteClock, bit); ON(ReadClock, bit); ON(OutClock, outBit);
    ON(SocketOn, outBit); ON(DisplayOn, bit);
    OFF(ReadClock, bit); sleepMilliseconds(1); ON(ReadClock, bit);     // else nothing comes through
#undef ON
#undef OFF
}

// Where Thunderbolt takes the picture. Its events are taken as heard, before anything can come.
#define INPUT(way)              (0x381E50000 + 0x8000 * (uint64_t)(way))
#define INPUT_EVENTS(way)       (INPUT(way) + 0x00)
#define INPUT_PLUG_EVENTS(way)  (INPUT(way) + 0x04)
#define INPUT_TELLS(way)        (INPUT(way) + 0x08)
#define INPUT_IS_HELD(way)      (INPUT(way) + 0x0C)  // 1 at first, and then nothing is said through it
#define INPUTS_TELL             0x381E45008     // of both, the same
static void clearInput(uint32_t way) {
    writeDevice(INPUTS_TELL, 6);
    writeDevice(INPUT_TELLS(way), 3);
    writeDevice(INPUT_PLUG_EVENTS(way), readDevice(INPUT_PLUG_EVENTS(way)));
    writeDevice(INPUT_EVENTS(way), readDevice(INPUT_EVENTS(way)));
}
static void openInput(uint32_t way) {   // it has the display processor's port with the same number
    if (way) change(CROSSING + CrossingChoice, 0xF00F0, 0x10010); else change(CROSSING + CrossingChoice, 0xF00F, 0);
    writeDevice(INPUT_IS_HELD(way), 0);
}

// MARK: - What the firmware asks of the port: what the wires can, and to set them. Behind Thunderbolt there is nothing to set

enum { PortActivates = 0, PortMostSettings = 2, PortSettings = 4, PortHasChanged = 6, PortMostSpeed = 7, PortSpeed = 8, PortSetSpeed = 9, PortMostLanes = 10, PortLanes = 11, PortSetLanes = 12, PortCanSpread = 13, PortCanTellPlug = 18, PortTiles = 21 };
#define CALL_HEAD               68u
#define CALL_KIND               8u
#define CALL_BYTES              12u
#define CALL_VALUE              16u             // where the first number is, behind the status
#define SPEED_HBR3              0x1Eu
#define LANES                   4u
static uint32_t speeds[2], laneCounts[2], portChannels[2];      // of both ports
static int isClockReady;
static volatile int isLost;             // the screen was unplugged: what belongs to Thunderbolt may be at rest, and is not touched

static void answerCall(Talk *talk, uint32_t channel, const Envelope *asked, const uint8_t *bytes, uint32_t byteCount) {
    uint8_t reply[512];
    uint32_t kind, count, values[8] = { 0 };
    if (byteCount < CALL_HEAD || byteCount > sizeof reply) return;
    memcpy(&kind, bytes + CALL_KIND, 4);
    memcpy(&count, bytes + CALL_BYTES, 4);
    if (count > byteCount - CALL_HEAD) return;
    const uint32_t way = channel == portChannels[1];
    uint32_t *speed = &speeds[way], *lanes = &laneCounts[way];
    memcpy(reply, bytes, byteCount);
    uint32_t known = count < sizeof values ? count : (uint32_t)sizeof values;
    memcpy(values, bytes + CALL_HEAD, known);
    uint32_t *value = values + CALL_VALUE / 4, wanted = *value, first = values[0];
    if (kind == PortMostSettings || kind == PortMostSpeed || kind == PortSpeed || kind == PortMostLanes || kind == PortLanes || kind == PortCanSpread || kind == PortCanTellPlug) memset(values, 0, sizeof values);
    values[0] = 0;
    switch (kind) {
    case PortActivates: if (!isLost) openInput(way); break;
    case PortSettings: values[0] = LANES; break;
    case PortMostSpeed: *value = SPEED_HBR3; break;         // the screen takes less
    case PortSpeed: *value = *speed; break;
    case PortSetSpeed:
        *speed = wanted;
        if (wanted && !isLost && !isClockReady && !(isClockReady = preparePictureClock())) fail("its clock does not run");
        break;
    case PortHasChanged: if (*speed && !isLost) setCrossing(way); break;
    case PortMostLanes: *value = LANES; break;
    case PortLanes: *value = *lanes; break;
    case PortSetLanes: *lanes = wanted; break;
    case PortTiles: values[0] = first; break;       // yes: it waits for the other half of a screen in two
    case PortCanTellPlug: *value = 1; break;
    default: break;
    }
    memcpy(reply + CALL_HEAD, values, known);
    const Envelope envelope = { .version = 2, .number = talk->number++, .byteCount = byteCount, .ownVersion = 4, .category = CategoryReply, .type = TypeService, .ownNumber = asked->ownNumber, .flags = 8, .inlineCount = byteCount - 4 };
    say(talk, channel, ItemNoticeReply, &envelope, reply, byteCount);
}

static int isIn(const char *name, const uint8_t *bytes, uint32_t byteCount) {
    uint32_t length = 0;
    while (name[length]) length++;
    for (uint32_t place = 0; place + length <= byteCount; place++) if (memcmp(bytes + place, name, length) == 0) return 1;
    return 0;
}
static void takeItems(Talk *talk) {
    Ring *ring = talk->fromIt;
    while (!trouble && ring && ring->read != ring->written) {
        __asm__ volatile("dsb sy" ::: "memory");
        uint32_t place = ring->read, room = ring->byteCount;
        const Item *item = (const Item *)(const void *)(ring->bytes + place);
        if (place > room - sizeof *item) { fail("its firmware's ring is broken"); return; }
        if (item->mark == ITEM_MARK && item->byteCount > room - place - sizeof *item) { place = 0; item = (const Item *)(const void *)ring->bytes; }
        if (item->mark != ITEM_MARK || item->byteCount < sizeof(Envelope) || item->byteCount > room - sizeof *item) { fail("its firmware's ring is broken"); return; }
        const Envelope *envelope = (const Envelope *)(const void *)item->bytes;
        const uint8_t *bytes = item->bytes + sizeof *envelope;
        uint32_t count = item->byteCount - (uint32_t)sizeof *envelope;
        if (envelope->category == CategoryReport && envelope->type == TypeAnnounce) {
            if (talk->service && isIn(talk->service, bytes, count)) {
                if (talk == &port && talk->isFound) portChannels[1] = item->channel;       // there are two
                else { talk->isFound = 1; talk->channel = item->channel; if (talk == &port) portChannels[0] = item->channel; }
            }
        }
        else if (envelope->category == CategoryNotice && envelope->type == TypeService) answerCall(talk, item->channel, envelope, bytes, count);
        else if (envelope->category == CategoryReply && count >= sizeof talk->status) { memcpy(&talk->status, bytes, sizeof talk->status); talk->hasAnswer = 1; }
        __asm__ volatile("dsb sy" ::: "memory");
        ring->read = afterItem(ring, place, item->byteCount);
    }
}

// MARK: - Letters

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
static void answerRings(Talk *talk, uint64_t letter) {
    uint32_t start = (uint32_t)(letter >> 32 & 0xFFFF) * RING_STEP, size = (uint32_t)(letter >> 16 & 0xFFFF) * RING_STEP;
    uint64_t seen;
    switch (letter >> 48) {
    case RingWantsMemory:
        if (talk->memory || !(talk->memory = shareMemory(size, &seen))) { fail("its firmware wants more memory"); return; }
        talk->byteCount = size;
        talk->tag = (uint16_t)letter;
        sendLetter(talk->post, RING_LETTER(RingHasMemory) | seen);
        break;
    case RingToIt: case RingFromIt: {
        Ring *ring = (Ring *)(void *)(talk->memory + start);
        if (!talk->memory || (uint16_t)letter != talk->tag || start > talk->byteCount || size > talk->byteCount - start || size < sizeof(Ring) || ring->byteCount != size - sizeof(Ring)) { fail("its firmware's ring is broken"); return; }
        if (letter >> 48 == RingToIt) talk->toIt = ring; else talk->fromIt = ring;
        if (talk->toIt && talk->fromIt) sendLetter(talk->post, RING_LETTER(RingStart));
        break;
    }
    case RingStarted: talk->isOpen = 1; break;
    default: break;                     // that something was written is seen in the ring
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
        for (uint32_t index = 0; index < TALK_COUNT; index++) if (talks[index]->post == post) answerRings(talks[index], letter);
        if (post == PostManager) answerManager(letter);
        else if (post == PostCrashes && kind == WantsMemory) {
            if (hasCrashMemory) { fail("its firmware has stopped"); return; }
            hasCrashMemory = 1;
            giveMemory(post, letter);
        }
        else if ((post == PostLog || post == PostReports) && kind == WantsMemory) giveMemory(post, letter);
        else if (post == PostLog && kind == LogLine) sendLetter(post, letter);      // read
        else if (post == PostReports && (kind == ReportsStart || kind == ReportsMore)) sendLetter(post, letter);
    }
    for (uint32_t index = 0; index < TALK_COUNT; index++) takeItems(talks[index]);
}
static void listenFor(uint32_t milliseconds) { for (uint32_t waited = 0; waited < milliseconds && !trouble; waited += 5) { listen(); sleepMilliseconds(5); } }

// What is asked with is in talk->question. 0: it was not answered, or refused.
static int ask(Talk *talk, uint32_t byteCount, uint32_t milliseconds) {
    const Envelope envelope = { .version = 2, .number = talk->number++, .byteCount = sizeof(Command), .ownVersion = 4, .category = CategoryCommand, .type = TypeService };
    const Command command = { .question = talk->questionSeen, .questionBytes = byteCount, .answer = talk->answerSeen, .answerBytes = TALK_BYTES };
    talk->hasAnswer = 0;
    if (!say(talk, talk->channel, ItemCommand, &envelope, &command, sizeof command)) return 0;
    for (uint32_t waited = 0; !talk->hasAnswer; waited++) {
        listen();
        if (trouble) return 0;
        if (waited == milliseconds) return fail("its firmware does not answer");
        if (!talk->hasAnswer) sleepMilliseconds(1);
    }
    return talk->status == 0;
}

// MARK: - What the display's service can be asked

enum { AskSurface = 1, AskPower = 2, AskMonitor = 3, AskSizes = 4, AskColors = 5, AskMode = 6 };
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

static int askDisplay(uint32_t what, const void *bytes, uint32_t byteCount, uint32_t milliseconds) {
    Question *question = (Question *)(void *)display.question;
    *question = (Question){ .what = what, .byteCount = (uint32_t)sizeof *question + byteCount };
    if (byteCount) memcpy(question->bytes, bytes, byteCount);
    int isRight = ask(&display, (uint32_t)sizeof *question + byteCount, milliseconds);
    if (!isRight) kernelPrint("Second monitor: %u was answered with %x\n", (unsigned)what, (unsigned)display.status);
    return isRight;
}
static const uint8_t *displaySaid(void) { return ((const Answer *)(const void *)display.answer)->bytes; }

// MARK: - The port, which the way through Thunderbolt begins at

typedef struct __attribute__((packed)) { uint16_t unused, group; uint32_t what, byteCount, mark, unused2[12]; } PortQuestion;
_Static_assert(sizeof(PortQuestion) == 64, "as the firmware has it");
#define PORT_MILLISECONDS       20000u          // it answers a plug only when it has read the screen
#define PORT_MARK               0x69706378u
#define PORT_CAN_CONNECT        0, 12
#define PORT_CONNECTS           0, 11
#define PORT_TAKES_SCREEN       0, 6
#define PORT_GIVES_SCREEN       0, 7
#define PORT_IS_PLUGGED         8, 8
#define TARGET_IS_THERE         (1u << 15)
#define CONNECTS_THROUGH        0x101u          // Thunderbolt; above it is the port of the device. Without it the screen is read, and gets no picture
#define TARGET_FIRST_WAY        1u              // of a socket: 0 its own wires, 1 and 2 through Thunderbolt
static int askPort(uint32_t way, uint32_t group, uint32_t what, const uint32_t *values, uint32_t byteCount) {
    PortQuestion *question = (PortQuestion *)(void *)port.question;
    *question = (PortQuestion){ .group = (uint16_t)group, .what = what, .byteCount = byteCount, .mark = PORT_MARK };
    memset(port.question + sizeof *question, 0, byteCount);
    if (values) memcpy(port.question + sizeof *question, values, byteCount);
    port.channel = portChannels[way];
    return ask(&port, (uint32_t)sizeof *question + byteCount, PORT_MILLISECONDS);
}

// MARK: - All of it

static int wakeFirmware(void) {
    if (!givePower(POWER_FRONT) || !givePower(POWER_PROCESSOR)) return fail("no power");
    nextSeen = SEEN_FROM;
    if (!openTable(FIRMWARE_TRANSLATION, ownTables[0]) || !openTable(PICTURE_TRANSLATION, ownTables[1])) return fail("it is not known how its firmware sees memory");
    change(FIRMWARE_CONTROL, 0, FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_WAKES);
    for (uint32_t waited = 0; firmwarePower != POWER_ON || !areAllPostsSaid; waited++) {
        listen();
        if (trouble) return 0;
        if (waited == 3 * PATIENCE_MILLISECONDS) return fail("its firmware does not start");
        sleepMilliseconds(1);
    }
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
    for (uint32_t index = 0; index < TALK_COUNT; index++) {
        Talk *talk = talks[index];
        startPost(talk->post);
        sendLetter(talk->post, RING_LETTER(RingHello));
        for (uint32_t waited = 0; !talk->isOpen || (talk->service && !talk->isFound); waited++) {
            listen();
            if (trouble) return 0;
            if (waited == PATIENCE_MILLISECONDS) return fail("its firmware does not say what it has");
            sleepMilliseconds(1);
        }
        if (!talk->service) continue;
        talk->question = shareMemory(TALK_BYTES, &talk->questionSeen);
        talk->answer = shareMemory(TALK_BYTES, &talk->answerSeen);
        if (trouble) return 0;
    }
    return 1;
}

// The first monitor's picture, or its own, where what draws this one sees it. 0: it does not fit
static PhysicalAddress ownGlass;        // 0: it shows the first one's
static uint64_t shareGlass(uint64_t byteCount) {
    PhysicalAddress glass = ownGlass ? ownGlass : bootArguments.glassAddress;
    if (!glass || glass % DEVICE_PAGE || byteCount > TABLE_REACHES) return 0;
    for (uint64_t offset = 0; offset < byteCount; offset += DEVICE_PAGE) ownTables[1][offset / DEVICE_PAGE] = (glass + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    return forgetTables(PICTURE_TRANSLATION) ? SEEN_FROM : 0;
}
static int isPlainer(const Color *one, const Color *other) {
    if (one->bits != other->bits) return one->bits > other->bits;
    if (one->colorimetry != other->colorimetry) return one->colorimetry < other->colorimetry;
    if (one->encoding != other->encoding) return one->encoding < other->encoding;
    return one->curve < other->curve;
}
static int isNearer(const Size *one, const Size *other) {       // to 60 pictures a second
    uint32_t wanted = 60u << 16, far = one->rate > wanted ? one->rate - wanted : wanted - one->rate, otherFar = other->rate > wanted ? other->rate - wanted : wanted - other->rate;
    return far < otherFar;
}

static int connectHalf(uint32_t way);
static int lacks(const char *what) { if (!trouble && !isLost) kernelPrint("Second monitor: %s\n", what); return 0; }       // another may be plugged in
static int showOnSecond(void) {
    uint32_t width = (uint32_t)bootArguments.glassWidth, height = (uint32_t)bootArguments.glassHeight, bytesPerRow = (uint32_t)bootArguments.glassBytesPerRow, told[3] = { 0 }, count;
    struct { Size size; Color color; } mode = { .size = { .isUsable = 0 } };
    for (uint32_t turn = 0; turn < 150 && !((told[0] & 0xFF) && told[1] && told[2]); turn++) {     // it does not know at once, and only when both halves are there
        if (turn) listenFor(100);
        if (isLost || !connectHalf(1)) return 0;
        if (!askDisplay(AskMonitor, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
        memcpy(told, displaySaid(), sizeof told);
    }
    if (!(told[0] & 0xFF) || !told[1] || !told[2]) return lacks("it finds no screen");
    const uint8_t on = 1;
    if (!askDisplay(AskPower, &on, 1, 5000)) return lacks("the screen does not go on");
    listenFor(100);
    if (!askDisplay(AskSizes, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
    memcpy(&count, displaySaid(), 4);
    for (uint32_t index = 0; index < count && index < (TALK_BYTES - 12) / sizeof(Size); index++) {
        Size size;
        memcpy(&size, displaySaid() + 4 + index * sizeof size, sizeof size);
        if (size.isUsable && size.width == width && size.height == height && (!mode.size.isUsable || isNearer(&size, &mode.size))) mode.size = size;
    }
    if (!askDisplay(AskColors, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
    memcpy(&count, displaySaid(), 4);
    for (uint32_t index = 0; index < count && index < (TALK_BYTES - 12) / sizeof(Color); index++) {
        Color color;
        memcpy(&color, displaySaid() + 4 + index * sizeof color, sizeof color);
        if (color.isUsable && color.bits <= 32 && (!mode.color.isUsable || isPlainer(&color, &mode.color))) mode.color = color;
    }
    if (!mode.size.isUsable || !mode.color.isUsable) return lacks("the screen has not the size of the first monitor");
    uint64_t seen = shareGlass((uint64_t)bytesPerRow * height);
    if (!seen) return lacks("the first monitor's picture does not fit");
    if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) { listenFor(500); if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) return lacks("the screen does not take the size"); }
    const Surface surface = { .planes = { { .address = seen, .bytesPerRow = bytesPerRow, .format = FORMAT_ROWS } }, .planeCount = 1, .width = width, .height = height, .format = FORMAT_TEN_BITS, .colors = COLORS_USUAL, .curve = CURVE_USUAL };
    if (!askDisplay(AskSurface, &surface, sizeof surface, PATIENCE_MILLISECONDS)) return lacks("the screen does not take the picture");
    kernelPrint("Second monitor: its screen has %u x %u, %u pictures a second\n", (unsigned)width, (unsigned)height, (unsigned)((mode.size.rate + 0x8000) >> 16));
    return 1;
}

static volatile int farPorts[2], listens[2], isTold[2], hasEnded;
static int hasPlugged[2];
int secondMonitorListens(uint32_t way, uint32_t farPort) {
    if (hasEnded) return 1;             // the way may be opened without it too
    if (isLost) return 0;
    farPorts[way] = (int)farPort;
    return listens[way];
}
void tellSecondMonitor(uint32_t way) { isTold[way] = 1; }
static volatile int hasPicture;
int secondMonitorShows(void) { return hasPicture && !isLost; }
void giveSecondMonitor(uint64_t glass) {
    if (glass == ownGlass) return;
    ownGlass = glass;
    if (hasPicture) shareGlass(bootArguments.glassBytesPerRow * bootArguments.glassHeight);     // it reads on where it was, and finds the other one there
}
void loseSecondMonitor(void) {
    isLost = 1;
    for (uint32_t waited = 0; isLost && !hasEnded && waited < 3 * PATIENCE_MILLISECONDS; waited++) sleepMilliseconds(1);
}

// As far as it can be now: a screen may have another half, which says so only when the first is in use. 0: something went wrong
static int connectHalf(uint32_t way) {
    const uint32_t target = (TARGET_FIRST_WAY + way) | TARGET_IS_THERE, asked[12] = { CONNECTS_THROUGH, target }, wanted[8] = { CONNECTS_THROUGH | (uint32_t)farPorts[way] << 16, target }, plugged[8] = { 0, 0, 0, 0, 1 };
    if (farPorts[way] && !listens[way]) {
        clearInput(way);
        int isRight = askPort(way, PORT_CAN_CONNECT, asked, 48) && askPort(way, PORT_CONNECTS, wanted, 32) && askPort(way, PORT_TAKES_SCREEN, NULL, 16);
        listens[way] = 1;
        if (!isRight) return lacks("its port does not connect");
    }
    if (!isTold[way] || hasPlugged[way]) return 1;
    hasPlugged[way] = 1;
    return askPort(way, PORT_IS_PLUGGED, plugged, 32) || lacks("it does not take the screen");
}
static void letGo(void) {               // so that all begins anew with the next one
    static const uint32_t unplugged[8];
    const uint8_t off = 0;
    for (uint32_t way = 0; way < 2 && !trouble; way++) if (hasPlugged[way]) askPort(way, PORT_IS_PLUGGED, unplugged, 32);
    if (!trouble && hasPlugged[0]) askDisplay(AskPower, &off, 1, 5000);
    for (uint32_t way = 0; way < 2 && !trouble; way++) if (listens[way]) askPort(way, PORT_GIVES_SCREEN, NULL, 16);
    for (uint32_t way = 0; way < 2; way++) farPorts[way] = listens[way] = isTold[way] = hasPlugged[way] = 0, speeds[way] = laneCounts[way] = 0;
    isClockReady = 0;                   // it goes with the wires
    isLost = 0;
}

static void runSecondMonitor(void) {
    int isShown = 0;
    if (wakeFirmware()) while (!trouble) {      // its firmware waits for its letters to be read
        if (isLost) { hasPicture = 0; letGo(); isShown = 0; addInputEvent(X51InputMonitorsChanged, 0, 0); inputWasAdded(); }
        if (!isShown && connectHalf(0) && hasPlugged[0]) { isShown = 1; hasPicture = showOnSecond(); addInputEvent(X51InputMonitorsChanged, 0, 0); inputWasAdded(); }
        listenFor(isShown ? 100 : 10);
    }
    kernelPrint("Second monitor: %s\n", trouble);
    hasEnded = 1;
    endKernelProcess();
}
void startSecondMonitor(void) { startKernelProcess("monitor 2", runSecondMonitor); }
