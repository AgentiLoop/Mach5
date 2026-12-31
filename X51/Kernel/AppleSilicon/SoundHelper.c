// The way of sound to monitors. Its samples are not brought to the display processors by the DMA the loudspeaker has, but by a
// small processor of its own (Apple calls it SIO), whose firmware iBoot has loaded and not started. This gives it memory and what
// the device tree has for it, starts it, and hands it one piece of samples after the other.
//
// How it is talked to is from Asahi Linux's drivers/dma/apple-sio.c (GPL 2 or MIT; here MIT) and m1n1's src/sio.c (MIT licence),
// The Asahi Linux Contributors.
#define FIRMWARE                0x236400000
#define FIRMWARE_TRANSLATION    0x235004000             // the loudspeaker's DMA has another stream of it
#define SEEN_BY_FIRMWARE        0ull
#include "Firmware.h"

#define PostHelper              0x20u
#define TRANSLATE_STREAMS       (FIRMWARE_TRANSLATION + 0xFC)
#define TRANSLATE_CONTROL       (FIRMWARE_TRANSLATION + 0x100)
#define CONTROL_TRANSLATES      0x80u
#define PATH                    "arm-io/sio"

enum { HelperStarts = 0x02, HelperTakes = 0x03, HelperPrepares = 0x05, HelperPlays = 0x06, HelperEnds = 0x08, HelperYes = 0x65, HelperNo = 0x66, HelperStarted = 0x67, HelperHasPlayed = 0x68 };
#define TAG_COUNT               16u             // 0 is not for questions
#define CHANNEL_LIMIT           128u
#define SHARED_BYTES            0x1000u
#define PIECES_AT               56u             // in what is shared: before them is how a channel is to be
#define DEEP                    4u              // so many pieces it has at once
typedef struct __attribute__((packed)) { uint32_t unused, flag; uint64_t unused2, address, byteCount, unused3[2]; } Piece;
typedef struct { uint32_t shape, patience, room, threshold, most; } Shape;
_Static_assert(sizeof(Piece) == 48 && sizeof(Shape) == 20, "as the firmware has them");

static uint8_t *shared;
static uint8_t answers[TAG_COUNT];
static uint32_t lastTag, waiting, playedChannel;
static int hasStarted;

static void takeRest(void) {}
static void takeLetter(uint32_t post, uint64_t letter) {
    uint32_t kind = letter >> 16 & 0xFF, tag = letter >> 8 & 63, channel = letter & 0xFF;
    if (post != PostHelper) return;
    if (kind == HelperHasPlayed) { if (channel == playedChannel && waiting) waiting--; }
    else if ((kind == HelperYes || kind == HelperNo || kind == HelperStarted) && tag < TAG_COUNT) answers[tag] = kind == HelperNo ? HelperNo : HelperYes;
}
static uint32_t say(uint32_t kind, uint32_t channel, uint32_t parameter, uint32_t value) {       // the question's tag
    lastTag = lastTag % (TAG_COUNT - 1) + 1;
    answers[lastTag] = 0;
    sendLetter(PostHelper, (uint64_t)value << 32 | parameter << 24 | kind << 16 | lastTag << 8 | channel);
    return lastTag;
}
static int ask(uint32_t kind, uint32_t channel, uint32_t parameter, uint32_t value) {
    uint32_t tag = say(kind, channel, parameter, value);
    for (uint32_t waited = 0; !answers[tag]; waited++) {
        listen();
        if (trouble) return 0;
        if (waited == PATIENCE_MILLISECONDS) return fail("it does not answer");
        if (!answers[tag]) sleepMilliseconds(1);
    }
    return answers[tag] == HelperYes;
}

// MARK: - What it needs before anything else

// Its program and data are where iBoot put them, and it finds them where the device tree says.
static int mapProgram(void) {
    typedef struct { uint64_t start, first, seen; uint32_t byteCount, unused; } Part;
    static uint64_t tables[DEVICE_ENTRIES] __attribute__((aligned(0x4000))), lowest[DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
    uint32_t length = 0;
    const uint8_t *parts = readDeviceTree(PATH, "segment-ranges", &length);
    if (!parts || !length || length % sizeof(Part)) return 0;
    for (uint32_t place = 0; place < length; place += sizeof(Part)) {
        Part part;
        memcpy(&part, parts + place, sizeof part);
        if (part.start % DEVICE_PAGE || part.seen % DEVICE_PAGE || part.seen + part.byteCount > TABLE_REACHES) return 0;
        for (uint32_t offset = 0; offset < part.byteCount; offset += DEVICE_PAGE) lowest[(part.seen + offset) / DEVICE_PAGE] = (part.start + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    }
    tables[0] = physicalAddress(lowest) | ENTRY_IS_THERE;
    tables[SEEN_FROM / TABLE_REACHES] = physicalAddress(ownTable) | ENTRY_IS_THERE;
    change(TRANSLATE_STREAMS, 0, 1);
    writeDevice(FIRMWARE_TRANSLATION + TRANSLATE_TABLE, (uint32_t)(physicalAddress(tables) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(FIRMWARE_TRANSLATION + TRANSLATE_TABLE + other * 4, 0);
    writeDevice(TRANSLATE_CONTROL, CONTROL_TRANSLATES);
    return forgetTables(FIRMWARE_TRANSLATION);
}

// Memory it wants, some of it with what the device tree has. That is a list of names of four letters with so many bytes each,
// and the firmware wants them in an order of its own; a name that is not in the tree stays empty.
static const struct { uint16_t number, byteCount; const char *name; const char *order; } things[] = {
    { 0x01E, 0, "asio-ascwrap-tunables", NULL },
    { 0x00B, 0x1B80, NULL, NULL },
    { 0x00F, 0xF000, NULL, NULL },              // twice as much; for what it says when it stops
    { 0x30D, 0x4000, NULL, NULL },
    { 0x01A, 16, "map-range", "            MISC" },
    { 0x022, 32, "dmashim", "SSPISUARSAUDADMAAAUD" },
    { 0x01C, 8, "device-type", "dSPIdUARdMCAdDPAdPDMdALEdAMCdAPD" },
};
#define CRASH_THING             0x00Fu
static int giveThings(void) {
    for (uint32_t index = 0; index < sizeof things / sizeof *things; index++) {
        uint32_t length = 0, each = things[index].byteCount, all = things[index].number == CRASH_THING ? 2 * each : each, letters = 0;
        const char *order = things[index].order;
        const uint8_t *told = things[index].name ? readDeviceTree(PATH, things[index].name, &length) : NULL;
        if (things[index].name && !told) return fail(things[index].name);
        if (order) { while (order[letters]) letters++; all = letters / 4 * each; } else if (told) all = length;
        uint64_t seen;
        uint8_t *memory = shareMemory(all, &seen);
        if (!memory) return 0;
        if (told && !order) memcpy(memory, told, length);
        for (uint32_t place = 0; order && place + 4 + each <= length; place += 4 + each) {
            for (uint32_t letter = 0; letter < letters; letter += 4) if (told[place] == (uint8_t)order[letter + 3] && told[place + 1] == (uint8_t)order[letter + 2] && told[place + 2] == (uint8_t)order[letter + 1] && told[place + 3] == (uint8_t)order[letter])
                memcpy(memory + letter / 4 * each, told + place + 4, each);
        }
        uint32_t number = things[index].number & 0xFF, group = things[index].number >> 8;
        if (!ask(HelperTakes, group, number, (uint32_t)(seen >> 12)) || !ask(HelperTakes, group, number + 1, all)) return fail("it does not take its memory");
    }
    return 1;
}

static int startHelper(void) {
    static int isTried;
    if (isTried) return hasStarted && !trouble;
    isTried = 1;
    uint64_t seen;
    if (!mapProgram()) fail("its program is not where the device tree says");
    if (trouble || !startFirmware()) return 0;
    startPost(PostHelper);
    if (!ask(HelperStarts, 0, 0, 0)) return fail("it does not start");
    if (!giveThings() || !(shared = shareMemory(SHARED_BYTES, &seen))) return 0;
    if (!ask(HelperTakes, 0, 1, (uint32_t)(seen >> 12)) || !ask(HelperTakes, 0, 2, SHARED_BYTES)) return fail("it does not take what is shared");
    hasStarted = 1;
    return 1;
}

// MARK: - For Sound.c: one channel at a time

static uint8_t *room;
static uint64_t roomSeen;
static uint32_t nextPiece;

const char *openHelper(uint32_t channel) {
    static uint8_t isPrepared[CHANNEL_LIMIT];
    if (!startHelper()) return trouble ? trouble : "it does not start";
    if (!room && !(room = shareMemory(HELPER_PIECES * HELPER_PIECE_BYTES, &roomSeen))) return trouble;
    if (!isPrepared[channel]) {
        const Shape shape = { .shape = 2, .room = 0x800, .threshold = 0x800, .most = 0x800 };       // words of 32 bits, whatever the samples are
        memcpy(shared, &shape, sizeof shape);
        if (!ask(HelperPrepares, channel, 0, 0)) return trouble ? trouble : "it does not prepare the way";
        isPrepared[channel] = 1;
    }
    playedChannel = channel;
    waiting = nextPiece = 0;
    return NULL;
}
void *helperTakes(void) {               // where the next piece goes, if it can take one now
    if (!hasStarted || trouble) return NULL;
    listen();
    return waiting < DEEP ? room + nextPiece * HELPER_PIECE_BYTES : NULL;
}
void givePiece(uint32_t byteCount) {
    const Piece piece = { .flag = 1, .address = roomSeen + nextPiece * HELPER_PIECE_BYTES, .byteCount = byteCount };
    memcpy(shared + PIECES_AT + nextPiece * sizeof piece, &piece, sizeof piece);
    waiting++;
    say(HelperPlays, playedChannel, 0, nextPiece * (uint32_t)(sizeof piece / 12));
    nextPiece = (nextPiece + 1) % HELPER_PIECES;
}
const char *helperTrouble(void) { return trouble; }
void closeHelper(void) {                // no piece is read after it
    if (!hasStarted || trouble) return;
    ask(HelperEnds, playedChannel, 0, 0);
    for (uint32_t waited = 0; waiting && waited < 500 && !trouble; waited += 5) { listen(); sleepMilliseconds(5); }
    waiting = 0;
}
