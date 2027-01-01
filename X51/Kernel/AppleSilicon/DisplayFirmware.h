// What a display processor's firmware can be asked, whichever of the two it is: Monitor.c's wakes, shows a picture and sleeps
// before there are processes, and SecondMonitor.c and FirstMonitor.c stay awake with this.
//
// From m1n1 (src/afk, dcp and dcp_iboot; MIT licence, The Asahi Linux Contributors). The sound's part is from Asahi Linux's
// drivers/gpu/drm/apple/av.c and parser.c (GPL 2 or MIT; here MIT. Copyright 2023 Martin Povišer).
#ifndef X51_DISPLAY_FIRMWARE_H
#define X51_DISPLAY_FIRMWARE_H
#include "Firmware.h"

enum { PostDisplay = 0x23, PostControllers = 0x24, PostSound = 0x29, PostPorts = 0x2A };
enum { RingHello = 0x80, RingStarted = 0x86, RingWantsMemory = 0x89, RingToIt = 0x8A, RingFromIt = 0x8B, RingHasMemory = 0xA1, RingWritten = 0xA2, RingStart = 0xA3 };
#define RING_LETTER(kind)       ((uint64_t)(kind) << 48)

static int openTable(PhysicalAddress translation, uint64_t *own, uint32_t number) {      // each reaches on where the one before ends
    uint32_t told = readDevice(translation + TRANSLATE_TABLE);
    if (!(told & TABLE_IS_THERE)) return 0;
    PhysicalAddress address = (uint64_t)(told & ~TABLE_IS_THERE) << 12;
    mapGlass(address, address + DEVICE_PAGE);
    uint64_t *entry = (uint64_t *)kernelAddress(address) + SEEN_FROM / TABLE_REACHES + number, wanted = physicalAddress(own) | ENTRY_IS_THERE;
    if (*entry & ENTRY_IS_THERE && *entry != wanted) return 0;
    *entry = wanted;
    return 1;
}

// MARK: - Talks: each is a post of the firmware with two rings, in memory that is shared: a head, and then what was said,
// in steps of 64 bytes. One of the services behind a post is asked, and it may ask back

#define RING_STEP               64u
#define ITEM_MARK               0x20504F49u     // " POI"
#define TALK_BYTES              0x8000u
typedef struct { volatile uint32_t byteCount, unused[15], read, unused2[15], written, unused3[15]; uint8_t bytes[]; } Ring;
typedef struct { uint32_t mark, byteCount, channel, kind; uint8_t bytes[]; } Item;
enum { ItemNotice = 0, ItemCommand = 3, ItemReply = 4, ItemNoticeReply = 8 };
typedef struct __attribute__((packed)) {
    uint8_t version; uint16_t number; uint8_t unused; uint32_t unused2; uint64_t time;
    uint32_t byteCount; uint8_t ownVersion, category; uint16_t type; uint64_t ownTime; uint16_t ownNumber; uint8_t unused3, flags; uint32_t inlineCount;
} Envelope;
_Static_assert(sizeof(Envelope) == 40, "as the firmware has it");
enum { CategoryReport = 0x00, CategoryNotice = 0x10, CategoryReply = 0x20, CategoryCommand = 0x30, TypeAnnounce = 0x30, TypeGone = 0x32, TypeService = 0xC0 };
typedef struct __attribute__((packed)) { uint32_t status; uint64_t answer, question; uint32_t answerBytes, questionBytes; uint16_t cookies; } Command;
typedef struct Talk {
    uint32_t post;
    const char *service;                // what the one that is asked is called. NULL: none is
    uint8_t *memory, *question, *answer;
    uint32_t byteCount, channel, status;
    uint64_t questionSeen, answerSeen;
    Ring *toIt, *fromIt;
    uint16_t tag, number;
    int isOpen, isFound, hasAnswer;
    int comesLater;                     // the service is only there with a screen, and goes with it
    uint32_t otherChannel;              // of a second service with the same name
    void (*answerCall)(struct Talk *talk, uint32_t channel, const Envelope *asked, const uint8_t *bytes, uint32_t byteCount);      // what it asks
} Talk;
static Talk display = { .post = PostDisplay, .service = "disp0-service" };
static Talk *const *talks;              // the driver's
static uint32_t talkCount;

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
                if (talk->isFound) talk->otherChannel = item->channel; else { talk->isFound = 1; talk->channel = item->channel; }
            }
        }
        else if (envelope->category == CategoryReport && envelope->type == TypeGone) { if (item->channel == talk->channel) talk->isFound = 0; }
        else if (envelope->category == CategoryNotice && envelope->type == TypeService) { if (talk->answerCall) talk->answerCall(talk, item->channel, envelope, bytes, count); }
        else if (envelope->category == CategoryReply && count >= sizeof talk->status) { memcpy(&talk->status, bytes, sizeof talk->status); talk->hasAnswer = 1; }
        __asm__ volatile("dsb sy" ::: "memory");
        ring->read = afterItem(ring, place, item->byteCount);
    }
}


static void takeRest(void) { for (uint32_t index = 0; index < talkCount; index++) takeItems(talks[index]); }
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
static void takeLetter(uint32_t post, uint64_t letter) { for (uint32_t index = 0; index < talkCount; index++) if (talks[index]->post == post) answerRings(talks[index], letter); }

static int openTalks(Talk *const *wanted, uint32_t count) {
    talks = wanted;
    talkCount = count;
    for (uint32_t index = 0; index < count; index++) {
        Talk *talk = talks[index];
        startPost(talk->post);
        sendLetter(talk->post, RING_LETTER(RingHello));
        for (uint32_t waited = 0; !talk->isOpen || (talk->service && !talk->comesLater && !talk->isFound); waited++) {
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
    if (!isRight) kernelPrint(DISPLAY_NAME ": %u was answered with %x\n", (unsigned)what, (unsigned)display.status);
    return isRight;
}
static const uint8_t *displaySaid(void) { return ((const Answer *)(const void *)display.answer)->bytes; }

// The other form a question has: a group and a number, and behind them `byteCount` bytes, of which the first `given` are not 0.
typedef struct __attribute__((packed)) { uint16_t unused, group; uint32_t what, byteCount, mark, unused2[12]; } CallHead;
_Static_assert(sizeof(CallHead) == 64, "as the firmware has it");
#define CALL_MARK               0x69706378u
static int call(Talk *talk, uint32_t group, uint32_t what, const void *values, uint32_t given, uint32_t byteCount, uint32_t milliseconds) {
    CallHead *question = (CallHead *)(void *)talk->question;
    *question = (CallHead){ .group = (uint16_t)group, .what = what, .byteCount = byteCount, .mark = CALL_MARK };
    memset(talk->question + sizeof *question, 0, byteCount);
    if (values) memcpy(talk->question + sizeof *question, values, given);
    return ask(talk, (uint32_t)sizeof *question + byteCount, milliseconds);
}

typedef struct { Size size; Color color; } Mode;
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

// The size there must be, and of the colors the plainest. Unusable ones: it has none. 0: it does not say
static int chooseMode(Mode *mode, uint32_t width, uint32_t height) {
    uint32_t count;
    *mode = (Mode){ .size = { .isUsable = 0 } };
    if (!askDisplay(AskSizes, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
    memcpy(&count, displaySaid(), 4);
    for (uint32_t index = 0; index < count && index < (TALK_BYTES - 12) / sizeof(Size); index++) {
        Size size;
        memcpy(&size, displaySaid() + 4 + index * sizeof size, sizeof size);
        if (size.isUsable && size.width == width && size.height == height && (!mode->size.isUsable || isNearer(&size, &mode->size))) mode->size = size;
    }
    if (!askDisplay(AskColors, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
    memcpy(&count, displaySaid(), 4);
    for (uint32_t index = 0; index < count && index < (TALK_BYTES - 12) / sizeof(Color); index++) {
        Color color;
        memcpy(&color, displaySaid() + 4 + index * sizeof color, sizeof color);
        if (color.isUsable && color.bits <= 32 && (!mode->color.isUsable || isPlainer(&color, &mode->color))) mode->color = color;
    }
    return 1;
}
static int showSurface(uint64_t seen, uint32_t width, uint32_t height, uint32_t bytesPerRow) {
    const Surface surface = { .planes = { { .address = seen, .bytesPerRow = bytesPerRow, .format = FORMAT_ROWS } }, .planeCount = 1, .width = width, .height = height, .format = FORMAT_TEN_BITS, .colors = COLORS_USUAL, .curve = CURVE_USUAL };
    return askDisplay(AskSurface, &surface, sizeof surface, PATIENCE_MILLISECONDS);
}
#endif
