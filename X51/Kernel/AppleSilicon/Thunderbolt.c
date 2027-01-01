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
    { "pcie_adapter_regs_tunables",     0x381E44000 },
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
enum { SpaceHops = 0, SpacePort = 1, SpaceRouter = 2 };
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
#define MAKERS_LINKS            6u              // Intel's: a small processor for each socket
#define MAKERS_EVENTS           1u              // Intel's: with the wires to the memory that has its name
#define EVENTS_ARE_OFF          0x7Cu           // in its second word: one bit for each kind
#define LINKS_USE               0x96u
#define LINK_FIRST_IS_USED      (1u << 16)
#define LINK_SECOND_IS_USED     (1u << 20)
#define LINK_IS_UP_STREAM       (1u << 30)
#define PORT_KIND_LANE          1u
#define PORT_IS_LOCKED          (1u << 31)
#define LANE_PART               1u
#define LANE_STATE(value)       ((value) >> 26 & 15)
#define LANE_IS_UP              2u

typedef struct { uint32_t words[ROUTER_WORDS]; char maker[32], name[32]; } Router;
static Router far;
static uint32_t lanePort, laneState;
static int isLinked;

// Where a router keeps a part; of those its maker has added, a certain one. 0: it has none
static uint32_t findRouterPart(uint32_t route, const uint32_t *router, uint32_t kind, uint32_t wanted) {
    uint32_t place = ROUTER_FIRST_PART(router), head[2];
    for (uint32_t count = 0; place && count < PARTS_MOST; count++) {
        if (!readRouter(route, place, head, 2)) return 0;
        int isMakers = (head[0] >> 8 & 0xFF) == PART_IS_MAKERS;
        if ((head[0] >> 8 & 0xFF) == kind && (!isMakers || (head[0] >> 16 & 0xFF) == wanted)) return place;
        place = isMakers && !(head[0] >> 24) ? head[1] & 0xFFFF : head[0] & 0xFF;
    }
    return 0;
}
static uint32_t findMakersPart(uint32_t route, const uint32_t *router, uint32_t wanted) { return findRouterPart(route, router, PART_IS_MAKERS, wanted); }
static uint32_t findPortPart(uint32_t route, uint32_t port, uint32_t wanted) {
    uint32_t place, head;
    if (!readPort(route, port, 1, &place)) return 0;
    place &= 0xFF;
    for (uint32_t count = 0; place && count < PARTS_MOST; count++) {
        if (!readPort(route, port, place, &head)) return 0;
        if ((head >> 8 & 0xFF) == wanted) return place;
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
    uint32_t lanePart = lanePort ? findPortPart(0, lanePort, LANE_PART) : 0;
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
#define OPERATION_IS_UNKNOWN    (1u << 30)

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
// Has a USB4 router do something. 0: it does not answer; else *state says whether it went well
static int operate(uint32_t route, uint32_t what, uint32_t with, uint32_t *state) {
    if (!writeRouter(route, 25, with) || !writeRouter(route, 26, OPERATION_RUNS | what)) return 0;
    for (uint32_t waited = 0; waited < PATIENCE_MILLISECONDS; waited++) {
        if (!readRouter(route, 26, state, 1)) return 0;
        if (!(*state & OPERATION_RUNS)) return 1;
        sleepMilliseconds(1);
    }
    return 0;
}
static int readByRouter(uint8_t *bytes, uint32_t count) {
    uint32_t words[MOST_WORDS], state;
    for (uint32_t start = 0; start < count; start += sizeof words) {
        uint32_t portion = count - start < sizeof words ? count - start : (uint32_t)sizeof words;
        if (!operate(lanePort, OPERATION_READS_NAMES, start | (portion + 3) / 4 << 15, &state) || state & OPERATION_FAILED || !readRouter(lanePort, 9, words, MOST_WORDS)) return 0;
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
// An older router says nothing of what is plugged into it, or of its screens, before this.
static void letItTell(void) {
    uint32_t part = findMakersPart(lanePort, far.words, MAKERS_EVENTS), value;
    if (part && readRouter(lanePort, part + 1, &value, 1)) writeRouter(lanePort, part + 1, value & ~EVENTS_ARE_OFF);
}
// An older router is told that its link is in use, or it may let go of it.
static void tellLinkIsUsed(void) {
    uint32_t part = findMakersPart(lanePort, far.words, MAKERS_LINKS), port = far.words[1] >> 8 & 0x3F, value;
    if (!part || !port || !readRouter(lanePort, part + 2, &value, 1)) return;
    uint32_t place = part + (value >> 8 & 0xFF) + (port - 1) / 2 * (value >> 16 & 0xFFF) + LINKS_USE;
    if (readRouter(lanePort, place, &value, 1)) writeRouter(lanePort, place, value | LINK_IS_UP_STREAM | (port & 1 ? LINK_FIRST_IS_USED : LINK_SECOND_IS_USED));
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

// MARK: - One clock for both routers: a picture is taken apart into packets, and must be put together again in time. The M1's
// tells the time every so many microseconds, and the other one asks back

#define PART_IS_CLOCK           3u              // a router's, and a lane's
#define MAKERS_CLOCK            3u
#define CLOCK_INTERVAL          3u              // words in a router's
#define INTERVAL_MICROSECONDS   16u
#define CLOCK_ONE_WAY           3u              // in a lane's
#define IS_ONE_WAY              (1u << 29)
#define CLOCK_SWITCH            6u
#define CLOCK_IS_OFF            (1u << 1)
#define CLOCK_CHANGES           0x1Au           // in the maker's part of an older one
#define IS_CHANGING             (1u << 22)
static int changeRouter(uint32_t route, uint32_t place, uint32_t mask, uint32_t bits) {
    uint32_t value;
    return readRouter(route, place, &value, 1) && writeRouter(route, place, (value & ~mask) | bits);
}
static int changePort(uint32_t route, uint32_t port, uint32_t place, uint32_t mask, uint32_t bits) {
    uint32_t value;
    if (!readPort(route, port, place, &value)) return 0;
    value = (value & ~mask) | bits;
    return ask(PacketWrite, route, SpacePort, port, place, &value, 1);
}
static int shareClock(void) {
    uint32_t near[ROUTER_WORDS], farPort = far.words[1] >> 8 & 0x3F;
    if (!readRouter(0, 0, near, ROUTER_WORDS)) return 0;
    uint32_t nearClock = findRouterPart(0, near, PART_IS_CLOCK, 0), farClock = findRouterPart(lanePort, far.words, PART_IS_CLOCK, 0), nearLane = findPortPart(0, lanePort, PART_IS_CLOCK), farLane = findPortPart(lanePort, farPort, PART_IS_CLOCK);
    if (!nearClock || !farClock || !nearLane || !farLane) return 0;
    uint32_t makers = ROUTER_IS_USB4(far.words) ? 0 : findMakersPart(lanePort, far.words, MAKERS_CLOCK);
    if (makers) changeRouter(lanePort, makers + CLOCK_CHANGES, 0, IS_CHANGING);
    int isRight = changeRouter(0, nearClock + CLOCK_INTERVAL, 0xFFFF0000, INTERVAL_MICROSECONDS << 16)
        && changePort(lanePort, farPort, farLane + CLOCK_ONE_WAY, IS_ONE_WAY, 0) && changePort(0, lanePort, nearLane + CLOCK_ONE_WAY, IS_ONE_WAY, 0)
        && changeRouter(lanePort, farClock + CLOCK_INTERVAL, 0xFFFF0000, INTERVAL_MICROSECONDS << 16)
        && changePort(lanePort, farPort, farLane + CLOCK_SWITCH, CLOCK_IS_OFF, 0) && changePort(0, lanePort, nearLane + CLOCK_SWITCH, CLOCK_IS_OFF, 0);
    if (makers) changeRouter(lanePort, makers + CLOCK_CHANGES, IS_CHANGING, 0);
    return isRight;
}

// MARK: - Both lanes of the link as one: twice as fast, and what Apple's driver does before it lets a picture through

#define LANE_WIDTH_WANTED       (3u << 4)       // in the lane's second word: two of them
#define LANE_JOINS              (1u << 15)
#define LANE_WIDTH(value)       ((value) >> 20 & 0x3F)
#define LANES_JOINED            2u
#define OTHER_LANE(port)        ((port) & 1 ? (port) + 1 : (port) - 1)
static int joinLanes(void) {
    uint32_t farPort = far.words[1] >> 8 & 0x3F, value;
    const struct { uint32_t route, port; } lanes[] = { { lanePort, farPort }, { lanePort, OTHER_LANE(farPort) }, { 0, lanePort }, { 0, OTHER_LANE(lanePort) } };
    uint32_t parts[4];
    for (uint32_t index = 0; index < 4; index++) if (!(parts[index] = findPortPart(lanes[index].route, lanes[index].port, LANE_PART))) return 0;
    for (uint32_t waited = 0;; waited++) {      // the second one may come later
        if (!readPort(0, lanes[3].port, parts[3] + 1, &value) || waited == PATIENCE_MILLISECONDS) return 0;
        if (LANE_STATE(value) == LANE_IS_UP) break;
        sleepMilliseconds(1);
    }
    for (uint32_t index = 0; index < 4; index++) if (!changePort(lanes[index].route, lanes[index].port, parts[index] + 1, LANE_WIDTH_WANTED, LANE_WIDTH_WANTED)) return 0;
    if (!changePort(0, lanePort, parts[2] + 1, 0, LANE_JOINS)) return 0;
    for (uint32_t waited = 0; waited < PATIENCE_MILLISECONDS; waited++) {
        if (readPort(0, lanePort, parts[2] + 1, &value) && LANE_WIDTH(value) == LANES_JOINED) return 1;
        sleepMilliseconds(1);
    }
    return 0;
}

// MARK: - The way for a picture: from the M1's router, which takes it from a display processor (DisplayPort in), over the link
// to the port of the device that has the screen behind it (DisplayPort out). It is three ways: the picture's, and what is said
// beside it in each direction. On each, a port that something comes in by knows under a number where it goes on, and under which number.

#define PORT_KIND_PICTURE_IN    0x0E0101u
#define PORT_KIND_PICTURE_OUT   0x0E0102u
#define PICTURE_PART            4u
#define PICTURE_RUNS            (3u << 30)
#define PICTURE_NUMBER          9u              // at both ends, as the USB4 specification has them
#define SAID_NUMBER             8u
#define LINK_PICTURE_NUMBER(way) (8 + 2 * (way)) // on the link, to the device
#define LINK_SAID_NUMBER(way)   (9 + 2 * (way))
#define LINK_ANSWER_NUMBER(way) (8 + (way))     // and from it
#define WAYS                    2u              // a 5K screen is two halves, each with a way of its own
#define PICTURE_IS_THERE        (1u << 6)       // in the second word: there is a screen
#define PICTURE_CAN             4u              // the words with what this end can, what the other can, and what both can
#define PICTURE_OTHER_CAN       5u
#define PICTURE_BOTH_CAN        7u
#define CAN_SPEED(can)          ((can) >> 8 & 15)
#define CAN_SPEED_BITS          (15u << 8)
#define SPEED_HBR2              2u              // four lanes of it are 17.3 Gbit/s; the next would be more than one lane of the link
#define CAN_LANES(can)          (1u << ((can) >> 12 & 7))
#define HOP_IS_ON               (1u << 31)      // in the first word
#define HOP_IS_BUSY             (1u << 28)      // in the second
#define HOP_WAITS_IN            (1u << 24)      // nothing is sent before there is room for it
#define HOP_WAITS_OUT           (1u << 25)
#define HOP_RANK(rank)          ((rank) << 8)
#define OPERATION_TAKES_PICTURE 0x11u
#define OPERATION_TELLS_ROOM    0x33u
#define ROOM_FOR_SAID           2u
#define ROOM_FOR_CHIPS          4u

typedef struct { uint32_t in, inPart, out, outPart, state; int isTried; } Way;       // ports, and where their part for a picture is. in is 0: no way
static Way ways[WAYS];
static int hasMonitor;

static uint32_t findPort(uint32_t route, const uint32_t *router, uint32_t wanted, uint32_t after) {     // the next of a kind. 0: none
    uint32_t kind;
    for (uint32_t port = after + 1; port <= ROUTER_PORTS(router); port++) if (readPort(route, port, 2, &kind) && (kind & 0xFFFFFF) == wanted) return port;
    return 0;
}
static uint32_t roomFor(uint32_t what, uint32_t otherwise) {
    uint32_t state, length, words[MOST_WORDS];
    if (!operate(0, OPERATION_TELLS_ROOM, 0, &state) || state & OPERATION_FAILED || !readRouter(0, 25, &length, 1) || !readRouter(0, 9, words, MOST_WORDS)) return otherwise;
    for (uint32_t index = 0; index < (length & 0x3F) && index < MOST_WORDS; index++) if ((words[index] & 0xFFFF) == what && words[index] >> 16) return words[index] >> 16 & 0x7F;
    return otherwise;
}
typedef struct { uint32_t route, port, number, outPort, outNumber, second, room; int isMakersOwn; } Hop;
static int setHop(const Hop *hop) {
    uint32_t words[2];
    if (!ask(PacketRead, hop->route, SpaceHops, hop->port, 2 * hop->number, words, 2)) return 0;
    if (words[0] & HOP_IS_ON) {                 // from before: it must be empty
        words[0] &= ~HOP_IS_ON;
        if (!ask(PacketWrite, hop->route, SpaceHops, hop->port, 2 * hop->number, words, 2)) return 0;
        for (uint32_t waited = 0; words[1] & HOP_IS_BUSY || !waited; waited++) {
            if (waited == PATIENCE_MILLISECONDS) return 0;
            sleepMilliseconds(1);
            if (!ask(PacketRead, hop->route, SpaceHops, hop->port, 2 * hop->number, words, 2)) return 0;
        }
    }
    // what a USB4 router's own ports have for room, and whether they wait, is their maker's affair
    uint32_t kept = hop->isMakersOwn ? 0x7Fu << 17 : 0, keptToo = hop->isMakersOwn ? 5u << 24 : 0;
    words[0] = (words[0] & (kept | 1u << 24)) | hop->outNumber | hop->outPort << 11 | (hop->isMakersOwn ? 0 : hop->room << 17) | HOP_IS_ON;
    words[1] = (words[1] & keptToo) | (hop->isMakersOwn ? hop->second & ~HOP_WAITS_IN : hop->second) | 1;
    return ask(PacketWrite, hop->route, SpaceHops, hop->port, 2 * hop->number, words, 2);
}

// Before its screen is awake a device does not say what that can.
static uint32_t findScreen(uint32_t after, uint32_t *part) {
    uint32_t can;
    for (uint32_t port = after; (port = findPort(lanePort, far.words, PORT_KIND_PICTURE_OUT, port));) if ((*part = findPortPart(lanePort, port, PICTURE_PART)) && readPort(lanePort, port, *part + PICTURE_CAN, &can) && can) return port;
    return 0;
}
static const char *openPictureWay(uint32_t which) {
    Way *way = &ways[which];
    const uint32_t out = way->out;
    uint32_t near[ROUTER_WORDS], farPort = far.words[1] >> 8 & 0x3F, value, state, nearCan, farCan, words[2];
    int isFarUsb4 = ROUTER_IS_USB4(far.words);
    if (!readRouter(0, 0, near, ROUTER_WORDS)) return "the M1's router does not answer";
    uint32_t in = findPort(0, near, PORT_KIND_PICTURE_IN, which ? ways[0].in : 0);
    if (!in) return "the M1's router takes no picture";
    way->inPart = findPortPart(0, in, PICTURE_PART);
    if (!way->inPart) return "a port for a picture is not as it should be";
    if (!operate(0, OPERATION_TAKES_PICTURE, in, &state)) return "the M1's router does not answer";
    if (state & OPERATION_FAILED && !(state & OPERATION_IS_UNKNOWN)) return "the M1's router has no picture to take";

    if (!readPort(0, in, way->inPart + PICTURE_CAN, &nearCan) || !readPort(lanePort, out, way->outPart + PICTURE_CAN, &farCan)) return "what the ends can is not known";
    kernelPrint("Thunderbolt: a picture can go from port %u (%08x) to port %u (%08x: speed %u, %u lanes)\n", (unsigned)in, (unsigned)nearCan, (unsigned)out, (unsigned)farCan, (unsigned)CAN_SPEED(farCan), (unsigned)CAN_LANES(farCan));
    if (CAN_SPEED(farCan) > SPEED_HBR2) farCan = (farCan & ~CAN_SPEED_BITS) | SPEED_HBR2 << 8;
    if (!ask(PacketWrite, lanePort, SpacePort, out, way->outPart + PICTURE_OTHER_CAN, &nearCan, 1) || !ask(PacketWrite, 0, SpacePort, in, way->inPart + PICTURE_OTHER_CAN, &farCan, 1)) return "the ends do not take what the other can";

    if (!readPort(lanePort, farPort, 4, &value)) return "the device's socket does not answer";
    uint32_t all = value >> 20 & 0x3FF, room = 12 * (which + 1);         // only for the pictures
    if (room + 2 > all) room = all > 2 ? all - 2 : 0;
    value = (value & ~0x3FFu) | room;
    if (!ask(PacketWrite, lanePort, SpacePort, farPort, 4, &value, 1)) return "the device has no room";

    uint32_t said = roomFor(ROOM_FOR_SAID, 1);
    const Hop hops[] = {
        { 0, in, PICTURE_NUMBER, lanePort, LINK_PICTURE_NUMBER(which), HOP_RANK(1u), 0, 1 },
        { lanePort, farPort, LINK_PICTURE_NUMBER(which), out, PICTURE_NUMBER, HOP_RANK(1u) | 1u << 23 | which << 12, 0, 0 },
        { 0, in, SAID_NUMBER, lanePort, LINK_SAID_NUMBER(which), HOP_RANK(2u) | HOP_WAITS_IN | HOP_WAITS_OUT, said, 1 },
        { lanePort, farPort, LINK_SAID_NUMBER(which), out, SAID_NUMBER, HOP_RANK(2u) | HOP_WAITS_IN, 1, 0 },
        { lanePort, out, SAID_NUMBER, farPort, LINK_ANSWER_NUMBER(which), HOP_RANK(2u) | HOP_WAITS_IN | HOP_WAITS_OUT, 1, isFarUsb4 },
        { 0, lanePort, LINK_ANSWER_NUMBER(which), in, SAID_NUMBER, HOP_RANK(2u) | HOP_WAITS_IN, said, 0 },
    };
    for (uint32_t index = 0; index < sizeof hops / sizeof *hops; index++) if (!setHop(&hops[index])) return "a hop is refused";

    if (!isFarUsb4) {                           // an older one must be told its own numbers
        if (!ask(PacketRead, lanePort, SpacePort, out, way->outPart, words, 2)) return "the device's screen does not answer";
        words[0] = (words[0] & ~(0x7FFu << 16)) | PICTURE_NUMBER << 16;
        words[1] = (words[1] & ~0x3FFFFFu) | SAID_NUMBER << 11 | SAID_NUMBER;
        if (!ask(PacketWrite, lanePort, SpacePort, out, way->outPart, words, 2)) return "the device's screen does not take its numbers";
    }
    for (int isOut = 0; isOut < 2; isOut++) {
        uint32_t route = isOut ? lanePort : 0, port = isOut ? out : in, part = isOut ? way->outPart : way->inPart;
        if (!readPort(route, port, part, &value)) return "an end of the way does not answer";
        value |= PICTURE_RUNS;
        if (!ask(PacketWrite, route, SpacePort, port, part, &value, 1)) return "an end of the way does not start";
    }
    way->in = in;
    way->state = ~0u;
    return NULL;
}
#define PICTURE_LOOKS           500u            // 20 ms apart: after that there is no hurry any more
static uint32_t pictureLooks;
// Diagnostic only: receiving packets is not proof that the panel shows a picture.
static void countPicturePackets(void) {
    static uint64_t began, next, beforeTime[WAYS];
    static uint32_t before[WAYS];
    uint64_t now = readTimeBase();
    if (!isLinked || !ways[0].in) return;
    if (!began) began = now;
    if (now - began >= ticksFromMilliseconds(45000) || now < next) return;
    next = now + ticksFromMilliseconds(500);
    for (uint32_t which = 0; which < WAYS; which++) {
        if (!ways[which].in) continue;
        uint32_t packets = 0;
        if (!ask(PacketRead, lanePort, 3, far.words[1] >> 8 & 0x3F, 3 * which, &packets, 1)) {
            kernelPrint("Picture counter: way %u read failed (%x)\n", (unsigned)which + 1, (unsigned)refusal);
            continue;
        }
        now = readTimeBase();
        uint32_t elapsed = beforeTime[which] ? (uint32_t)((now - beforeTime[which]) / ticksFromMilliseconds(1)) : 0;
        kernelPrint("Picture counter: %u ms, way %u, total %u, delta %u in %u ms\n", (unsigned)(now / ticksFromMilliseconds(1)), (unsigned)which + 1, (unsigned)packets, (unsigned)(beforeTime[which] ? packets - before[which] : 0), (unsigned)elapsed);
        before[which] = packets;
        beforeTime[which] = now;
    }
}
static void watchPicture(void) {
    countPicturePackets();
    for (uint32_t which = 0; which < WAYS && isLinked; which++) {
        Way *way = &ways[which];
        uint32_t state, both;
        if (!way->in && !way->isTried) {
            if (which && !ways[0].in) return;
            if (!(way->out = findScreen(which ? ways[0].out : 0, &way->outPart))) return;
            if (!secondMonitorListens(which, way->out)) return;     // it must hear that something is plugged in, or the screen stays silent
            way->isTried = 1;
            const char *why = openPictureWay(which);
            if (why) kernelPrint("Thunderbolt: no way for a picture: %s\n", why);
        }
        if (!way->in || !readPort(0, way->in, way->inPart + 2, &state) || !readPort(0, way->in, way->inPart + PICTURE_BOTH_CAN, &both)) return;
        state = (state & PICTURE_IS_THERE) | both >> 31;
        if (state == way->state) continue;
        way->state = state;
        if (state & PICTURE_IS_THERE) tellSecondMonitor(which);
        kernelPrint("Thunderbolt: way %u for a picture is open; %s, %s (%08x)\n", (unsigned)which + 1, state & PICTURE_IS_THERE ? "a screen is at its end" : "no screen is heard yet", state & 1 ? "read" : "not yet read", (unsigned)both);
    }
}

// MARK: - The way to the chips in the device, which are on PCI Express: one each way, between a port of the M1's router that
// has its controller behind it (PciExpress.c) and the device's port for them

#define PORT_KIND_CHIPS_NEAR    0x100101u
#define PORT_KIND_CHIPS_FAR     0x100102u
#define CHIPS_PART              4u
#define CHIPS_RUN               (1u << 31)
#define CHIPS_NUMBER            8u              // at both ends
#define LINK_CHIPS_NUMBER       12u             // on the link, behind those of the pictures
#define LINK_CHIPS_BACK_NUMBER  10u
#define CHIPS_ROOM              32u
#define PICTURES_ROOM           26u             // of the link's: what openPictureWay takes for both halves
#define CHIPS_ATTEMPTS          10u
#define PICTURE_TURNS           20u             // the pictures come first, unless they take longer than so many looks

static uint32_t chipAttempts, chipTurns;
static int isWayToChipsOpen, areChipsReached;

static const char *openWayToChips(uint32_t near, uint32_t behind) {
    const uint32_t farPort = far.words[1] >> 8 & 0x3F, nearPart = findPortPart(0, near, CHIPS_PART), farPart = findPortPart(lanePort, behind, CHIPS_PART);
    uint32_t value;
    if (!nearPart || !farPart || !readPort(lanePort, farPort, 4, &value)) return "a port for chips is not as it should be";
    uint32_t all = value >> 20 & 0x3FF, room = all > PICTURES_ROOM + CHIPS_ROOM ? CHIPS_ROOM : all > PICTURES_ROOM + 8 ? all - PICTURES_ROOM : 8;
    const Hop hops[] = {
        { 0, near, CHIPS_NUMBER, lanePort, LINK_CHIPS_NUMBER, HOP_RANK(3u) | HOP_WAITS_IN | HOP_WAITS_OUT, 7, 1 },
        { lanePort, farPort, LINK_CHIPS_NUMBER, behind, CHIPS_NUMBER, HOP_RANK(3u) | HOP_WAITS_IN, room, 0 },
        { lanePort, behind, CHIPS_NUMBER, farPort, LINK_CHIPS_BACK_NUMBER, HOP_RANK(3u) | HOP_WAITS_IN | HOP_WAITS_OUT, 7, ROUTER_IS_USB4(far.words) },
        { 0, lanePort, LINK_CHIPS_BACK_NUMBER, near, CHIPS_NUMBER, HOP_RANK(3u) | HOP_WAITS_IN, roomFor(ROOM_FOR_CHIPS, CHIPS_ROOM), 0 },
    };
    for (uint32_t index = 0; index < sizeof hops / sizeof *hops; index++) if (!setHop(&hops[index])) return "a hop is refused";
    if (!changePort(lanePort, behind, farPart, 0, CHIPS_RUN) || !changePort(0, near, nearPart, 0, CHIPS_RUN)) return "an end of the way does not start";
    kernelPrint("Thunderbolt: the way to the device's chips is open, from port %u to port %u, room for %u\n", (unsigned)near, (unsigned)behind, (unsigned)room);
    return NULL;
}
static void watchChips(void) {
    uint32_t near[ROUTER_WORDS];
    if (!isLinked || chipAttempts == CHIPS_ATTEMPTS) return;
    if (areChipsReached) {
        if (farUsbController(0)) return;
        areChipsReached = 0;                    // their link was lost
    }
    if (secondMonitorState() == X51SecondComes) return;
    if (!(ways[0].state & PICTURE_IS_THERE && ways[1].state & PICTURE_IS_THERE && ways[1].in) && chipTurns++ < PICTURE_TURNS) return;
    chipAttempts++;
    const char *why = NULL;
    if (!isWayToChipsOpen) {
        uint32_t nearPort = readRouter(0, 0, near, ROUTER_WORDS) ? findPort(0, near, PORT_KIND_CHIPS_NEAR, 0) : 0, farPort = findPort(lanePort, far.words, PORT_KIND_CHIPS_FAR, 0);
        if (!nearPort || !farPort) { chipAttempts = CHIPS_ATTEMPTS; kernelPrint("Thunderbolt: no chips can be reached in the device\n"); return; }
        why = openTunnel();
        if (!why) why = openWayToChips(nearPort, farPort);
        isWayToChipsOpen = !why;
    }
    if (!why) why = reachFarChips();
    areChipsReached = !why;
    if (why) kernelPrint("Thunderbolt: the device's chips: %s\n", why);
}

static void meetDevice(void) {
    memset(&far, 0, sizeof far);
    if (!placeRouter(lanePort, 1, far.words)) {
        kernelPrint("Thunderbolt: the link is up, but no router answers there (%x)\n", (unsigned)refusal);     // another computer has none
        return;
    }
    isLinked = 1;
    int hasNames = readNames();
    if (!ROUTER_IS_USB4(far.words)) { letItTell(); tellLinkIsUsed(); }
    kernelPrint("Thunderbolt: %s%s%s, router %04x:%04x, %u ports, Thunderbolt %s\n", hasNames ? far.maker : "a device that does not say its name", hasNames ? " " : "", far.name,
                (unsigned)(far.words[0] & 0xFFFF), (unsigned)(far.words[0] >> 16), (unsigned)ROUTER_PORTS(far.words), ROUTER_IS_USB4(far.words) ? "4 or USB4" : "3 or older");
    if (!joinLanes()) kernelPrint("Thunderbolt: the link has only one lane\n");
    if (!shareClock()) kernelPrint("Thunderbolt: the routers have no common clock\n");
    if (!findPort(lanePort, far.words, PORT_KIND_PICTURE_OUT, 0)) { ways[0].isTried = 1; kernelPrint("Thunderbolt: the device has no screen\n"); }
    watchPicture();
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
    memset(ways, 0, sizeof ways);
    chipAttempts = chipTurns = pictureLooks = 0;
    isWayToChipsOpen = areChipsReached = 0;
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
    if (!hasMonitor) { hasMonitor = 1; startSecondMonitor(); }      // its firmware wakes while the link comes up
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
    closeTunnel();
    if (hasMonitor) loseSecondMonitor();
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
    watchPicture();
    watchChips();
    return trouble;
}

// In between, while a screen is on its way: each of its steps waits for the one before. 0: there is no hurry
int hurryPicture(void) {
    if (!ringsRun || !isLinked || trouble || pictureLooks == PICTURE_LOOKS) return 0;
    if (ways[0].in && ways[0].state & PICTURE_IS_THERE && ways[1].in && ways[1].state & PICTURE_IS_THERE) return 0;
    pictureLooks++;
    takeLetters();
    if (!trouble) watchPicture();
    return 1;
}

int deviceMayHaveScreen(void) { return !(ways[0].isTried && !ways[0].in); }

const char *thunderboltName(void) { return !isLinked ? NULL : far.name[0] ? far.name : "a device without a name"; }
