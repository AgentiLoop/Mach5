// The Thunderbolt controller behind a Mac mini's back left USB-C socket. A small processor in it runs firmware of Apple's; when
// that runs, a router can be asked, and through it the routers in whatever is plugged in, by packets in two rings in memory.
// This starts it, brings the link up, and finds out what is at its other end. Only after Wires.c has given it the wires: nothing
// of it is there before, and touching it then stops the Mac.
//
// What the registers are and in which order things are done is known from Asahi Linux's work (m1n1, MIT licence, and facts from
// the Linux drivers, no code of them). The packets and the routers' registers are as in the USB4 specification.
#include "Peripherals.h"

#define POWER_ROUTER            0x23B700430     // each needs the one before
#define POWER_ROUTER_PCI        0x23B700438
#define POWER_ROUTER_USB        0x23B700440
#define RESET                   0x23B784000
#define RESET_ENDS              1u
#define RESET_ENDED             4u
#define SLOW_WIRE_PIN           0x24A82009C     // pin 39 of the controller that is always on: what both ends say before the fast wires work
#define PIN_USE_BITS            (3u << 5 | 1u << 9)
#define PIN_IS_SLOW_WIRE        (1u << 5 | 1u << 9)

#define FIRMWARE                0x381100000
#define LETTERS_OUT_STATE       (FIRMWARE + 0x50)       // for the firmware
#define LETTERS_OUT             (FIRMWARE + 0x60)
#define LETTERS_IN_STATE        (FIRMWARE + 0x80)       // from it
#define LETTERS_IN              (FIRMWARE + 0xA0)
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define FIRMWARE_MEMORY         0x381080000             // which it has at FIRMWARE_MEMORY_AT
#define FIRMWARE_MEMORY_AT      0x10000000u
#define FIRMWARE_MEMORY_BYTES   0x20000u
#define ROOT                    0x381AC0000
#define ROOT_CONTROL            (ROOT + 0x0C)
#define ROOT_STARTS             2u
#define ROOT_STATE              (ROOT + 0xA8)
#define ROOT_STATE_BITS         0x7F000000u
#define RINGS                   0x381F00000
#define RING_COUNT_BITS         0x3FFu
#define RING_OUT                (RINGS + 0x10000)
#define RING_IN                 (RINGS + 0x80000)
#define RING_IN_KINDS           0x381DB0000
#define RING_AT                 0x08            // how far each side is: X51 writes its own
#define RING_LENGTH             0x0C
#define RING_SWITCH             0x10
#define RING_KINDS              0x14
#define RING_RUNS               (3u << 30)      // and gives packets as they are, with their checksum

#define TRANSLATION             0x381A80000
#define STREAM                  1u
#define TRANSLATE_COMMAND       (TRANSLATION + 0x20)
#define TRANSLATE_WHICH         (TRANSLATION + 0x34)
#define TRANSLATE_ERROR         (TRANSLATION + 0x40)
#define TRANSLATE_ERROR_ADDRESS (TRANSLATION + 0x50)
#define TRANSLATE_STREAMS       (TRANSLATION + 0xFC)
#define TRANSLATE_CONTROL       (TRANSLATION + 0x100 + 4 * STREAM)
#define TRANSLATE_TABLES        (TRANSLATION + 0x200 + 16 * STREAM)
#define COMMAND_FORGET          (1u << 20)
#define COMMAND_IS_BUSY         4u
#define CONTROL_TRANSLATES      0x80u
#define TABLE_IS_THERE          (1u << 31)
#define DEVICE_PAGE             0x4000ull
#define DEVICE_ENTRIES          (DEVICE_PAGE / 8)
#define ENTRY_IS_THERE          1ull
#define ENTRY_WHOLE_PAGE        (0xFFFull << 40 | 2)
#define SEEN_AT                 0x20000000ull   // where the controller finds `shared`

#define PATIENCE_MILLISECONDS   500u
#define LINK_MILLISECONDS       5000u

static const char *trouble;             // the first thing that went wrong. NULL: nothing
static int fail(const char *why) { if (!trouble) trouble = why; return 0; }
static void change(PhysicalAddress address, uint32_t mask, uint32_t value) { writeDevice(address, (readDevice(address) & ~mask) | value); }
static int becomes(PhysicalAddress address, uint32_t mask, uint32_t value) {
    for (uint32_t waited = 0; (readDevice(address) & mask) != value; waited++) {
        if (waited == PATIENCE_MILLISECONDS) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}
static int setPower(PhysicalAddress address, uint32_t level) {
    change(address, 0x1000030F, level);
    return becomes(address, 0xF0, level << 4);
}

// MARK: - The firmware's letters

enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, LogStarts = 8, ReportsStart = 8, ReportsMore = 12 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define NEWEST_VERSION          12u
#define OLDEST_VERSION          11u
#define POWER_ON                0x20u
#define POWER_OFF               0u
#define POWER_UNKNOWN           ~0u

static uint32_t firmwarePower, ownPower, posts;
static int areAllPostsSaid, hasCrashMemory;
static uint32_t crashPlace, logPlace, logLineBytes;     // in the firmware's memory

static int sendLetter(uint32_t post, uint64_t letter) {
    if (!becomes(LETTERS_OUT_STATE, LETTERS_FULL, 0)) return fail("its firmware takes no letters");
    writeDeviceWide(LETTERS_OUT, letter);
    writeDeviceWide(LETTERS_OUT + 8, post);
    return 1;
}
static void answerManager(uint64_t letter) {
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello: {
        uint32_t version = low >> 16 < NEWEST_VERSION ? low >> 16 : NEWEST_VERSION;
        if ((low & 0xFFFF) > NEWEST_VERSION || version < OLDEST_VERSION) { fail("its firmware speaks another version"); return; }
        sendLetter(PostManager, LETTER(ManagerHelloToo) | version << 16 | version);
        break;
    }
    case ManagerPosts: {
        static const uint8_t wanted[] = { PostDebug, PostCrashes, PostLog, PostReports, PostSystemLog };
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0) posts = low;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        for (uint32_t index = 0; index < sizeof wanted; index++) if (posts >> wanted[index] & 1) sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)wanted[index] << 32 | 2);
        areAllPostsSaid = 1;
        break;
    }
    case ManagerPowerIs: firmwarePower = low & 0xFFFF; break;
    case ManagerOwnPower: ownPower = low & 0xFFFF; break;
    default: break;
    }
}
// What is text in the firmware's memory from there on. It can only be read in words.
static void tellText(uint32_t place, uint32_t byteCount) {
    char line[100];
    uint32_t length = 0;
    for (uint32_t end = place + byteCount; place < end && place < FIRMWARE_MEMORY_BYTES; place++) {
        char character = (char)(readDevice(FIRMWARE_MEMORY + (place & ~3u)) >> 8 * (place & 3));
        if (character >= ' ' && character < 127 && length < sizeof line - 1) { line[length++] = character; continue; }
        line[length] = 0;
        if (length > 3) kernelPrint("Thunderbolt's firmware: %s\n", line);
        length = 0;
    }
    line[length] = 0;
    if (length > 3) kernelPrint("Thunderbolt's firmware: %s\n", line);
}
#define LOG_LINE_HEAD           32u
#define CRASH_BYTES             0x1000u

static void takeLetters(void) {
    while (!trouble && !(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = readDeviceWide(LETTERS_IN);
        uint32_t post = (uint32_t)readDeviceWide(LETTERS_IN + 8) & 0xFF, kind = letter >> 52 & 0xFF;
        if (post == PostManager) answerManager(letter);
        else if (post == PostCrashes && kind == WantsMemory && hasCrashMemory) { tellText(crashPlace, CRASH_BYTES); fail("its firmware has stopped"); }
        else if ((post == PostCrashes || post == PostLog || post == PostReports) && kind == WantsMemory) {
            if (!(letter & 0x3FFFFFFFFFFull)) fail("its firmware wants memory");       // it has its own, and says where
            if (post == PostCrashes) { hasCrashMemory = 1; crashPlace = (uint32_t)letter - FIRMWARE_MEMORY_AT; }
            if (post == PostLog) logPlace = (uint32_t)letter - FIRMWARE_MEMORY_AT;
        }
        else if (post == PostLog && kind == LogStarts) logLineBytes = letter >> 24 & 0xFF;
        else if (post == PostLog && kind == LogLine) {
            tellText(logPlace + (letter & 0xFF) * (LOG_LINE_HEAD + logLineBytes) + LOG_LINE_HEAD, logLineBytes);
            sendLetter(post, letter);           // read
        }
        else if (post == PostReports && (kind == ReportsStart || kind == ReportsMore)) sendLetter(post, letter);
    }
}
static int awaitPower(const uint32_t *power, uint32_t wanted, const char *why) {
    for (uint32_t waited = 0; *power != wanted || (wanted == POWER_ON && !areAllPostsSaid); waited++) {
        takeLetters();
        if (trouble) return 0;
        if (waited == PATIENCE_MILLISECONDS) return fail(why);
        sleepMilliseconds(1);
    }
    return 1;
}

// MARK: - Apple's settings for the controller, from the device tree

typedef struct { uint32_t place, byteCount; uint64_t mask, value; } Setting;
static const struct { const char *name; PhysicalAddress place; } groups[] = {
    { "top_tunables",                   ROOT },
    { "hbw_fabric_tunables",            ROOT + 0x4000 },
    { "lbw_fabric_tunables",            ROOT + 0x8000 },
    { "hi_up_tx_desc_fabric_tunables",  RINGS + 0xF0000 },
    { "hi_up_tx_data_fabric_tunables",  RINGS + 0xEC000 },
    { "hi_up_rx_desc_fabric_tunables",  RINGS + 0xE8000 },
    { "hi_up_wr_fabric_tunables",       RINGS + 0xF4000 },
    { "hi_up_merge_fabric_tunables",    RINGS + 0xF8000 },
    { "hi_dn_merge_fabric_tunables",    RINGS + 0xFC000 },
    { "fw_int_ctl_management_tunables", RINGS + 0x4000 },
};
#define GROUP_COUNT             (sizeof groups / sizeof *groups)
#define GROUP_BYTES             0x4000u

static const Setting *settingsOf(uint32_t group, uint32_t *count) {     // NULL: missing, or not as they should be
    uint32_t length;
    const Setting *settings = readDeviceTree("arm-io/acio0", groups[group].name, &length);
    if (!settings || !length || length % sizeof *settings) return NULL;
    *count = length / sizeof *settings;
    for (uint32_t index = 0; index < *count; index++) if (settings[index].byteCount != 4 || settings[index].place & 3 || settings[index].place >= GROUP_BYTES) return NULL;
    return settings;
}

// MARK: - The two rings, and the memory they are in

#define RING_ENTRIES            16u
#define PACKET_BYTES            256u
#define PACKET_WORDS            (PACKET_BYTES / 4)
#define ENTRY_LENGTH            0xFFFu
#define ENTRY_KIND(entry)       ((entry)->state >> 12 & 15)
#define ENTRY_IS_DONE           (2u << 20)
#define ENTRY_IS_OURS           (12u << 20)     // the controller's now, and it says when it is done
typedef struct { uint64_t memory; volatile uint32_t state; uint32_t unused; } Entry;
typedef struct {
    Entry out[RING_ENTRIES], in[RING_ENTRIES];
    uint32_t outPackets[RING_ENTRIES][PACKET_WORDS], inPackets[RING_ENTRIES][PACKET_WORDS];
} Shared;
_Static_assert(sizeof(Entry) == 16 && sizeof(Shared) <= DEVICE_PAGE, "one page");
static Shared shared __attribute__((aligned(0x4000)));
static uint64_t tables[2][DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
#define SEEN(what)              (SEEN_AT + (uint64_t)((const uint8_t *)(what) - (const uint8_t *)&shared))
static uint32_t outNext, inNext, inGiven;

static int openMemoryForRings(void) {
    tables[1][SEEN_AT / DEVICE_PAGE % DEVICE_ENTRIES] = physicalAddress(&shared) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    tables[0][SEEN_AT / DEVICE_PAGE / DEVICE_ENTRIES] = physicalAddress(tables[1]) | ENTRY_IS_THERE;
    change(TRANSLATE_STREAMS, 0, 1u << STREAM);
    writeDevice(TRANSLATE_TABLES, (uint32_t)(physicalAddress(tables[0]) >> 12) | TABLE_IS_THERE);
    for (uint32_t other = 1; other < 4; other++) writeDevice(TRANSLATE_TABLES + other * 4, 0);
    writeDevice(TRANSLATE_CONTROL, CONTROL_TRANSLATES);
    writeDevice(TRANSLATE_WHICH, 1u << STREAM);
    writeDevice(TRANSLATE_COMMAND, COMMAND_FORGET);
    if (!becomes(TRANSLATE_COMMAND, COMMAND_IS_BUSY, 0)) return fail("its translation stays busy");
    writeDevice(TRANSLATE_ERROR, readDevice(TRANSLATE_ERROR));
    return 1;
}
static void giveEntry(void) {
    Entry *entry = &shared.in[inGiven];
    entry->memory = SEEN(shared.inPackets[inGiven]);
    entry->state = ENTRY_IS_OURS;
    inGiven = (inGiven + 1) % RING_ENTRIES;
}
static void startRing(PhysicalAddress ring, const Entry *entries, uint32_t length, uint32_t kinds) {
    writeDevice(ring, (uint32_t)SEEN(entries));
    writeDevice(ring + 4, (uint32_t)(SEEN(entries) >> 32));
    writeDevice(ring + RING_LENGTH, length);
    writeDevice(ring + RING_KINDS, kinds);
    if (ring == RING_IN) writeDevice(RING_IN_KINDS, kinds);
    writeDevice(ring + RING_SWITCH, RING_RUNS);
}
static int startRings(void) {
    if (!(readDevice(RINGS) & RING_COUNT_BITS)) return fail("it has no rings");
    memset(&shared, 0, sizeof shared);
    outNext = inNext = inGiven = 0;
    startRing(RING_IN, shared.in, PACKET_BYTES << 16 | RING_ENTRIES, ~0u);
    startRing(RING_OUT, shared.out, RING_ENTRIES, 2);       // of 232 places all rings that send have together
    while (inGiven < RING_ENTRIES - 1) giveEntry();
    writeDevice(RING_IN + RING_AT, inGiven);
    return 1;
}
static void stopRings(void) {
    writeDevice(RING_OUT + RING_SWITCH, 0);
    writeDevice(RING_IN + RING_SWITCH, 0);
}

// MARK: - Packets: read or write up to 16 words of a router, which is found by the ports on the way to it, 8 bits each

enum { PacketRead = 1, PacketWrite = 2, PacketError = 3, PacketEvent = 5 };
enum { SpacePort = 1, SpaceRouter = 2 };
#define ERROR_IS_THANKS         7u              // "error": it was heard that something was plugged in
#define MOST_WORDS              16u
#define WORD_IN_NETWORK(value)  __builtin_bswap32(value)

static uint32_t checksum(const void *memory, uint32_t byteCount) {      // CRC-32C
    const uint8_t *bytes = memory;
    uint32_t sum = ~0u;
    while (byteCount--) {
        sum ^= *bytes++;
        for (int bit = 0; bit < 8; bit++) sum = sum >> 1 ^ (sum & 1 ? 0x82F63B78 : 0);
    }
    return ~sum;
}
static void sendPacket(uint32_t kind, const uint32_t *words, uint32_t count) {
    uint32_t *packet = shared.outPackets[outNext];
    for (uint32_t index = 0; index < count; index++) packet[index] = WORD_IN_NETWORK(words[index]);
    packet[count] = WORD_IN_NETWORK(checksum(packet, count * 4));
    shared.out[outNext].memory = SEEN(packet);
    shared.out[outNext].state = ENTRY_IS_OURS | kind << 16 | kind << 12 | (count + 1) * 4;
    outNext = (outNext + 1) % RING_ENTRIES;
    writeDevice(RING_OUT + RING_AT, outNext << 16);
}
static uint32_t takePacket(uint32_t words[PACKET_WORDS], uint32_t *count) {        // its kind; 0: there is none
    Entry *entry = &shared.in[inNext];
    if (!(entry->state & ENTRY_IS_DONE)) return 0;
    __asm__ volatile("dsb sy" ::: "memory");
    const uint32_t *packet = shared.inPackets[inNext];
    uint32_t kind = ENTRY_KIND(entry), length = entry->state & ENTRY_LENGTH;
    *count = 0;
    if (length >= 8 && length <= PACKET_BYTES && !(length & 3) && WORD_IN_NETWORK(checksum(packet, length - 4)) == packet[length / 4 - 1]) *count = length / 4 - 1;
    for (uint32_t index = 0; index < *count; index++) words[index] = WORD_IN_NETWORK(packet[index]);
    inNext = (inNext + 1) % RING_ENTRIES;
    giveEntry();
    writeDevice(RING_IN + RING_AT, inGiven);
    return kind;
}
static void hearEvent(const uint32_t *words, uint32_t count) {
    if (count < 3) return;
    const uint32_t thanks[] = { words[0] & 0x3FFFFF, words[1], ERROR_IS_THANKS | (words[2] & 0x3F) << 8 | (words[2] >> 31 ? 3u : 2u) << 30 };
    sendPacket(PacketError, thanks, 3);
}

static uint32_t answeredBy, refusal;    // the port that a router has answered with, and why it did not
static int ask(uint32_t kind, uint32_t route, uint32_t space, uint32_t port, uint32_t place, uint32_t *values, uint32_t count) {
    static uint32_t turn;
    uint32_t words[PACKET_WORDS] = { 0, route, place | count << 13 | port << 19 | space << 25 | (turn = (turn + 1) & 3) << 27 }, length;
    if (kind == PacketWrite) memcpy(words + 3, values, count * 4);
    uint32_t wanted = words[2];
    refusal = ~0u;
    sendPacket(kind, words, kind == PacketWrite ? 3 + count : 3);
    uint64_t begun = readTimeBase(), late = begun + ticksFromMilliseconds(PATIENCE_MILLISECONDS), patient = begun + ticksFromMilliseconds(1);
    while (readTimeBase() < late) {
        uint32_t heard = takePacket(words, &length);
        if (!heard) {
            if (readTimeBase() < patient) continue;
            takeLetters();
            sleepMilliseconds(1);
            continue;
        }
        if (heard == PacketEvent) { hearEvent(words, length); continue; }
        if (length < 3 || words[1] != route || words[0] & 0x3FFFFF) continue;
        if (heard == PacketError) { refusal = words[2] & 0xFF; return 0; }
        if (heard != kind || (words[2] ^ wanted) & ~(0x3Fu << 19)) continue;        // of an earlier question
        answeredBy = words[2] >> 19 & 0x3F;
        if (kind == PacketWrite) return 1;
        if (length != 3 + count) continue;
        memcpy(values, words + 3, count * 4);
        return 1;
    }
    return 0;
}
static int readRouter(uint32_t route, uint32_t place, uint32_t *values, uint32_t count) { return ask(PacketRead, route, SpaceRouter, 0, place, values, count); }
static int writeRouter(uint32_t route, uint32_t place, uint32_t value) { return ask(PacketWrite, route, SpaceRouter, 0, place, &value, 1); }
static int readPort(uint32_t route, uint32_t port, uint32_t place, uint32_t *value) { return ask(PacketRead, route, SpacePort, port, place, value, 1); }

// MARK: - Routers

#define ROUTER_WORDS            5u
#define ROUTER_FIRST_PART(router) ((router)[1] & 0xFF)
#define ROUTER_PORTS(router)    ((router)[1] >> 14 & 0x3F)
#define ROUTER_IS_USB4(router)  ((router)[4] >> 29 != 0)
#define PART_IS_MAKERS          5u
#define PARTS_MOST              32u
#define MAKERS_CABLE            0u              // Apple's: what the cable is. Writing it starts the link
#define MAKERS_EVENTS           1u              // Intel's: with the wires to the memory that has its name
#define PORT_KIND_LANE          1u
#define PORT_IS_LOCKED          (1u << 31)
#define LANE_PART               1u
#define LANE_STATE(value)       ((value) >> 26 & 15)
#define LANE_IS_UP              2u

typedef struct { uint32_t words[ROUTER_WORDS]; char maker[32], name[32]; } Router;
static Router far;
static uint32_t lanePort, laneState;
static int isLinked;

// Where a router keeps a part that its maker has added. 0: it has none
static uint32_t findMakersPart(uint32_t route, const uint32_t *router, uint32_t wanted) {
    uint32_t place = ROUTER_FIRST_PART(router), head[2];
    for (uint32_t count = 0; place && count < PARTS_MOST; count++) {
        if (!readRouter(route, place, head, 2)) return 0;
        int isMakers = (head[0] >> 8 & 0xFF) == PART_IS_MAKERS;
        if (isMakers && (head[0] >> 16 & 0xFF) == wanted) return place;
        place = isMakers && !(head[0] >> 24) ? head[1] & 0xFFFF : head[0] & 0xFF;
    }
    return 0;
}
static uint32_t findLanePart(uint32_t route, uint32_t port) {
    uint32_t place, head;
    if (!readPort(route, port, 1, &place)) return 0;
    place &= 0xFF;
    for (uint32_t count = 0; place && count < PARTS_MOST; count++) {
        if (!readPort(route, port, place, &head)) return 0;
        if ((head >> 8 & 0xFF) == LANE_PART) return place;
        place = head & 0xFF;
    }
    return 0;
}

// A router answers for others only when it knows where it is.
static int placeRouter(uint32_t route, uint32_t depth, uint32_t *router) {
    if (!readRouter(route, 0, router, ROUTER_WORDS)) return 0;
    router[1] = (router[1] & ~(0x3Fu << 8 | 7u << 20)) | answeredBy << 8 | depth << 20;
    router[2] = route;
    router[3] = 1u << 31;
    router[4] |= 0xFF;                  // so many milliseconds between two events
    if (ROUTER_IS_USB4(router)) router[4] = (router[4] & ~0xFF00u) | 0x1000;      // X51 knows USB4
    return ask(PacketWrite, route, SpaceRouter, 0, 1, router + 1, 4);
}

static int startLink(uint32_t cable) {
    uint32_t router[ROUTER_WORDS], value;
    if (!placeRouter(0, 0, router)) return fail("its router does not answer");
    uint32_t cablePart = findMakersPart(0, router, MAKERS_CABLE);
    if (!cablePart) return fail("its router takes no cable");
    lanePort = 0;
    laneState = ~0u;
    for (uint32_t port = 1; port <= ROUTER_PORTS(router); port++) {
        if (!readPort(0, port, 2, &value) || (value & 0xFFFFFF) != PORT_KIND_LANE) continue;
        if (!lanePort) lanePort = port;
        if (readPort(0, port, 4, &value) && value & PORT_IS_LOCKED) { value &= ~PORT_IS_LOCKED; ask(PacketWrite, 0, SpacePort, port, 4, &value, 1); }
    }
    uint32_t lanePart = lanePort ? findLanePart(0, lanePort) : 0;
    if (!lanePart) return fail("its router has no socket");
    kernelPrint("Thunderbolt: router %04x:%04x, %u ports, cable %x\n", (unsigned)(router[0] & 0xFFFF), (unsigned)(router[0] >> 16), (unsigned)ROUTER_PORTS(router), (unsigned)cable);
    if (!writeRouter(0, cablePart + 1, cable)) return fail("its router refuses the cable");
    for (uint32_t waited = 0; waited < LINK_MILLISECONDS; waited += 10) {
        if (!readPort(0, lanePort, lanePart + 1, &value)) return fail("its router has stopped answering");
        if (LANE_STATE(value) != laneState) kernelPrint("Thunderbolt: lane %x after %u ms\n", (unsigned)value, (unsigned)waited);
        laneState = LANE_STATE(value);
        if (laneState == LANE_IS_UP) return 1;
        takeLetters();
        if (trouble) return 0;
        sleepMilliseconds(10);
    }
    return fail("no link");
}

// MARK: - What the device calls itself. It is in a small memory in it: a USB4 one reads that itself; an older one gives X51 the
// memory's four wires

#define MEMORY_CLOCK            1u
#define MEMORY_IS_NOT_CHOSEN    2u
#define MEMORY_TO               4u
#define MEMORY_FROM             8u
#define MEMORY_BY_WIRE          16u
#define MEMORY_IS_MISSING       32u
#define MEMORY_IS_THERE         128u
#define NAMES_START             13u             // the length counts from here
#define NAMES_MOST              512u
#define OPERATION_READS_NAMES   0x24u
#define OPERATION_RUNS          (1u << 31)
#define OPERATION_FAILED        (0x7Fu << 24)   // or is not known

static uint32_t wiresPlace, wires;      // the word with the four wires, and what it was last set to
static int setWires(uint32_t value) { wires = value; return writeRouter(lanePort, wiresPlace, value); }
static int sendByte(uint8_t byte) {
    for (int bit = 7; bit >= 0; bit--) {
        uint32_t value = (wires & ~(MEMORY_CLOCK | MEMORY_TO)) | (byte >> bit & 1 ? MEMORY_TO : 0);
        if (!setWires(value) || !setWires(value | MEMORY_CLOCK) || !setWires(value)) return 0;
    }
    return 1;
}
static int receiveByte(uint8_t *byte) {
    uint32_t value;
    for (int bit = 7; bit >= 0; bit--) {
        if (!setWires(wires | MEMORY_CLOCK) || !readRouter(lanePort, wiresPlace, &value, 1)) return 0;
        *byte = (uint8_t)(*byte << 1 | (value & MEMORY_FROM ? 1 : 0));
        if (!setWires(wires & ~MEMORY_CLOCK)) return 0;
    }
    return 1;
}
static int readByWire(uint32_t start, uint8_t *bytes, uint32_t count) {
    int isRight = setWires((wires & ~MEMORY_CLOCK) | MEMORY_BY_WIRE) && setWires(wires & ~MEMORY_IS_NOT_CHOSEN);
    isRight = isRight && sendByte(3) && sendByte((uint8_t)(start >> 8)) && sendByte((uint8_t)start);
    for (uint32_t index = 0; isRight && index < count; index++) isRight = receiveByte(&bytes[index]);
    return setWires(wires | MEMORY_IS_NOT_CHOSEN) && setWires(wires & ~MEMORY_BY_WIRE) && isRight;     // always: it does not start again otherwise
}
static int readByRouter(uint8_t *bytes, uint32_t count) {
    uint32_t words[MOST_WORDS], state;
    for (uint32_t start = 0; start < count; start += sizeof words) {
        uint32_t portion = count - start < sizeof words ? count - start : (uint32_t)sizeof words;
        if (!writeRouter(lanePort, 25, start | (portion + 3) / 4 << 15) || !writeRouter(lanePort, 26, OPERATION_RUNS | OPERATION_READS_NAMES)) return 0;
        for (uint32_t waited = 0;; waited++) {
            if (!readRouter(lanePort, 26, &state, 1) || waited == PATIENCE_MILLISECONDS) return 0;
            if (!(state & OPERATION_RUNS)) break;
            sleepMilliseconds(1);
        }
        if (state & OPERATION_FAILED || !readRouter(lanePort, 9, words, MOST_WORDS)) return 0;
        memcpy(bytes + start, words, portion);
    }
    return 1;
}
static void takeNames(const uint8_t *bytes, uint32_t count) {
    uint32_t place = bytes[NAMES_START] >= 3 ? 16 : 22;
    while (place + 2 <= count && bytes[place] >= 2 && place + bytes[place] <= count) {
        uint32_t length = bytes[place] - 2, which = bytes[place + 1];
        char *into = which == 1 ? far.maker : which == 2 ? far.name : NULL;
        if (into) {
            if (length > sizeof far.name - 1) length = sizeof far.name - 1;
            for (uint32_t index = 0; index < length; index++) into[index] = bytes[place + 2 + index] >= ' ' && bytes[place + 2 + index] < 127 ? (char)bytes[place + 2 + index] : 0;
        }
        place += bytes[place];
    }
}
static int readNames(void) {
    uint8_t bytes[NAMES_MOST];
    uint32_t start = 0;
    int isUsb4 = ROUTER_IS_USB4(far.words);
    if (!isUsb4) {
        uint32_t eventsPart = findMakersPart(lanePort, far.words, MAKERS_EVENTS);
        wiresPlace = eventsPart + 4;
        if (!eventsPart || !readRouter(lanePort, wiresPlace, &wires, 1) || !readRouter(lanePort, eventsPart + 12, &start, 1)) return 0;
        if (!(wires & MEMORY_IS_THERE) || wires & MEMORY_IS_MISSING || start > 0xFFFF) return 0;
    }
    uint32_t count = 16;
    if (!(isUsb4 ? readByRouter(bytes, count) : readByWire(start, bytes, count))) return 0;
    count = ((bytes[14] | (uint32_t)bytes[15] << 8) & 0xFFF) + NAMES_START;
    if (count <= 22 || count > NAMES_MOST || !(isUsb4 ? readByRouter(bytes, count) : readByWire(start, bytes, count))) return 0;
    uint32_t sum;
    memcpy(&sum, bytes + 9, 4);
    if (checksum(bytes + NAMES_START, count - NAMES_START) != sum) return 0;
    takeNames(bytes, count);
    return 1;
}

static void meetDevice(void) {
    memset(&far, 0, sizeof far);
    if (!placeRouter(lanePort, 1, far.words)) {
        kernelPrint("Thunderbolt: the link is up, but no router answers there (%x)\n", (unsigned)refusal);     // another computer has none
        return;
    }
    isLinked = 1;
    int hasNames = readNames();
    kernelPrint("Thunderbolt: %s%s%s, router %04x:%04x, %u ports, Thunderbolt %s\n", hasNames ? far.maker : "a device that does not say its name", hasNames ? " " : "", far.name,
                (unsigned)(far.words[0] & 0xFFFF), (unsigned)(far.words[0] >> 16), (unsigned)ROUTER_PORTS(far.words), ROUTER_IS_USB4(far.words) ? "4 or USB4" : "3 or older");
}

// MARK: - Start and end

static int hasPower, firmwareRuns, ringsRun;

const char *startThunderbolt(uint32_t cable) {
    const Setting *settings[GROUP_COUNT];
    uint32_t counts[GROUP_COUNT];
    trouble = NULL;
    firmwarePower = ownPower = POWER_UNKNOWN;
    posts = 0;
    areAllPostsSaid = hasCrashMemory = isLinked = 0;
    crashPlace = logPlace = logLineBytes = 0;
    for (uint32_t index = 0; index < GROUP_COUNT; index++) if (!(settings[index] = settingsOf(index, &counts[index]))) return groups[index].name;
    change(SLOW_WIRE_PIN, PIN_USE_BITS, PIN_IS_SLOW_WIRE);
    hasPower = 1;
    if (!setPower(POWER_ROUTER, 0xF) || !setPower(POWER_ROUTER_PCI, 0xF) || !setPower(POWER_ROUTER_USB, 0xF)) return "no power";
    writeDevice(RESET, RESET_ENDS);
    if (!becomes(RESET, ~0u, RESET_ENDED)) return "it stays in its reset";
    writeDevice(ROOT_CONTROL, ROOT_STARTS);
    if (!awaitPower(&firmwarePower, POWER_ON, "its firmware does not start")) return trouble;
    firmwareRuns = 1;
    if (!sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON) || !awaitPower(&ownPower, POWER_ON, "its firmware does not go on")) return trouble;
    for (uint32_t waited = 0; !(readDevice(ROOT_STATE) & ROOT_STATE_BITS); waited++) {
        takeLetters();
        if (trouble) return trouble;
        if (waited == PATIENCE_MILLISECONDS) return "its firmware is not ready";
        sleepMilliseconds(1);
    }
    for (uint32_t index = 0; index < GROUP_COUNT; index++) for (const Setting *setting = settings[index]; setting < settings[index] + counts[index]; setting++)
        change(groups[index].place + setting->place, (uint32_t)setting->mask, (uint32_t)setting->value);
    if (!openMemoryForRings() || !startRings()) return trouble;
    ringsRun = 1;
    if (!startLink(cable)) {
        uint32_t error = readDevice(TRANSLATE_ERROR);
        if (error >> 31) kernelPrint("Thunderbolt: it asked for memory it may not have: %x at %x\n", (unsigned)error, (unsigned)readDevice(TRANSLATE_ERROR_ADDRESS));
        if (lanePort) kernelPrint("Thunderbolt: the lane's state is %u, the slow wire's pin %x\n", (unsigned)laneState, (unsigned)readDevice(SLOW_WIRE_PIN));
        return trouble;
    }
    meetDevice();
    return trouble;
}

// Whatever has happened: afterwards the wires may be taken back.
void stopThunderbolt(void) {
    if (!hasPower) return;
    if (ringsRun) stopRings();
    if (firmwareRuns) {
        trouble = NULL;
        if (sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_OFF) && awaitPower(&ownPower, POWER_OFF, "") && sendLetter(PostManager, LETTER(ManagerPower) | POWER_OFF)) awaitPower(&firmwarePower, POWER_OFF, "");
        if (trouble) kernelPrint("Thunderbolt: its firmware does not end\n");
    }
    setPower(POWER_ROUTER_USB, 0);
    setPower(POWER_ROUTER_PCI, 0);
    setPower(POWER_ROUTER, 0);
    hasPower = firmwareRuns = ringsRun = isLinked = 0;
}

// Now and then, while it runs: what the firmware and the routers say must be taken. NULL, or what went wrong
const char *tendThunderbolt(void) {
    uint32_t words[PACKET_WORDS], length, kind;
    if (!ringsRun) return NULL;
    takeLetters();
    while ((kind = takePacket(words, &length))) if (kind == PacketEvent) hearEvent(words, length);
    return trouble;
}

const char *thunderboltName(void) { return !isLinked ? NULL : far.name[0] ? far.name : "a device without a name"; }
