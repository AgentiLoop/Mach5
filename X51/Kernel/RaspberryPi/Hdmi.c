// The Pi 5's firmware only ever sends 1920 x 1080 or less, and cannot be asked for more. So the monitor is asked here for the
// sizes it has, and the clock, the timing and the scanout are set for one of them. Only the first socket, and only
// the display chip of the first Pi 5s: on others the firmware's size stays, and the picture is stretched to it.
#ifndef HDMI_IS_TESTED      // on the Mac, by Tests/hdmi-modes.c
#include "Peripherals.h"
#endif
#include "Hdmi.h"

#if defined HDMI_IS_TESTED || RASPBERRY_PI == 5

// MARK: - What the monitor says

#define MOST_CLOCK          600000000u
#define MOST_PLAIN_CLOCK    340000000u      // faster ones are scrambled, which the monitor has to be told
#define LEAST_WIDTH         1024u
#define LEAST_HEIGHT        640u
#define MOST_WIDTH          4096u

// Television's sizes by their numbers, those with whole pictures that a desktop has room in.
static const HdmiMode televisionModes[] = {
    { 74250000, 1280, 110, 40, 220, 720, 5, 5, 20, 0, 0, 4 },      { 148500000, 1920, 88, 44, 148, 1080, 4, 5, 36, 0, 0, 16 },
    { 74250000, 1280, 440, 40, 220, 720, 5, 5, 20, 0, 0, 19 },     { 148500000, 1920, 528, 44, 148, 1080, 4, 5, 36, 0, 0, 31 },
    { 74250000, 1920, 638, 44, 148, 1080, 4, 5, 36, 0, 0, 32 },    { 74250000, 1920, 528, 44, 148, 1080, 4, 5, 36, 0, 0, 33 },
    { 74250000, 1920, 88, 44, 148, 1080, 4, 5, 36, 0, 0, 34 },     { 297000000, 3840, 1276, 88, 296, 2160, 8, 10, 72, 0, 0, 93 },
    { 297000000, 3840, 1056, 88, 296, 2160, 8, 10, 72, 0, 0, 94 }, { 297000000, 3840, 176, 88, 296, 2160, 8, 10, 72, 0, 0, 95 },
    { 594000000, 3840, 1056, 88, 296, 2160, 8, 10, 72, 0, 0, 96 }, { 594000000, 3840, 176, 88, 296, 2160, 8, 10, 72, 0, 0, 97 }
};
// Computers' sizes at 60 Hz, which monitors name only by their width and shape.
static const HdmiMode computerModes[] = {
    { 65000000, 1024, 24, 136, 160, 768, 3, 6, 29, 1, 1, 0 },      { 74250000, 1280, 110, 40, 220, 720, 5, 5, 20, 0, 0, 4 },
    { 71000000, 1280, 48, 32, 80, 800, 3, 6, 14, 0, 1, 0 },        { 108000000, 1280, 96, 112, 312, 960, 1, 3, 36, 0, 0, 0 },
    { 108000000, 1280, 48, 112, 248, 1024, 1, 3, 38, 0, 0, 0 },    { 88750000, 1440, 48, 32, 80, 900, 3, 6, 17, 0, 1, 0 },
    { 108000000, 1600, 24, 80, 96, 900, 1, 3, 96, 0, 0, 0 },       { 162000000, 1600, 64, 192, 304, 1200, 1, 3, 46, 0, 0, 0 },
    { 119000000, 1680, 48, 32, 80, 1050, 3, 6, 21, 0, 1, 0 },      { 148500000, 1920, 88, 44, 148, 1080, 4, 5, 36, 0, 0, 16 },
    { 154000000, 1920, 48, 32, 80, 1200, 3, 6, 26, 0, 1, 0 }
};
#define COUNT_OF(list) (sizeof (list) / sizeof (list)[0])

static uint32_t picturesPerSecond(const HdmiMode *mode) { // in hundredths
    uint32_t all = (mode->width + mode->front + mode->sync + mode->back) * (mode->height + mode->above + mode->pulse + mode->below);
    return (uint32_t)((uint64_t)mode->clock * 100 / all);
}

// 60 Hz or the most below, and of nearly the same the slowest clock.
static int isBetter(const HdmiMode *mode, const HdmiMode *than) {
    uint32_t rate = picturesPerSecond(mode), other = picturesPerSecond(than);
    if (rate > other + 100) return 1;
    return rate + 100 >= other && mode->clock < than->clock;
}

typedef struct { HdmiMode *modes; uint32_t count, mostClock; } Found;

static void addMode(Found *found, const HdmiMode *mode) {
    // The scanout passes two pixels at a time.
    if (mode->width < LEAST_WIDTH || mode->width > MOST_WIDTH || mode->height < LEAST_HEIGHT || mode->height > MOST_WIDTH || mode->clock > found->mostClock || mode->clock < 25000000
        || ((mode->width | mode->front | mode->sync | mode->back) & 1) || !mode->front || !mode->sync || !mode->back || !mode->pulse || !mode->below
        || mode->sync > 2047 || mode->back > 2047 || mode->front > 8191 || mode->above > 127 || mode->pulse > 31 || mode->below > 511 || picturesPerSecond(mode) > 6100) return;
    for (uint32_t index = 0; index < found->count; index++) {
        HdmiMode *known = &found->modes[index];
        if (known->width != mode->width || known->height != mode->height) continue;
        if (isBetter(mode, known)) *known = *mode;
        return;
    }
    if (found->count < HDMI_MODE_LIMIT) found->modes[found->count++] = *mode;
}

static void addDetailed(Found *found, const uint8_t *bytes) {
    uint32_t clock = (bytes[0] | (uint32_t)bytes[1] << 8) * 10000, across = bytes[3] | (uint32_t)(bytes[4] & 15) << 8, down = bytes[6] | (uint32_t)(bytes[7] & 15) << 8;
    if (!clock || bytes[15] || bytes[16] || (bytes[17] & 0xF8) != 0x18) return;     // no size, with a border, in halves, for two eyes, or with another kind of sync
    HdmiMode mode;
    memset(&mode, 0, sizeof mode);
    mode.clock = clock;
    mode.width = bytes[2] | (uint32_t)(bytes[4] >> 4) << 8;
    mode.height = bytes[5] | (uint32_t)(bytes[7] >> 4) << 8;
    mode.front = bytes[8] | (uint32_t)(bytes[11] >> 6) << 8;
    mode.sync = bytes[9] | (uint32_t)(bytes[11] >> 4 & 3) << 8;
    mode.above = bytes[10] >> 4 | (uint32_t)(bytes[11] >> 2 & 3) << 4;
    mode.pulse = (bytes[10] & 15) | (uint32_t)(bytes[11] & 3) << 4;
    if (across < mode.front + mode.sync || down < mode.above + mode.pulse) return;
    mode.back = across - mode.front - mode.sync;
    mode.below = down - mode.above - mode.pulse;
    mode.horizontalIsLow = !(bytes[17] & 2);
    mode.verticalIsLow = !(bytes[17] & 4);
    for (uint32_t index = 0; index < COUNT_OF(televisionModes); index++) {
        const HdmiMode *known = &televisionModes[index];
        if (known->clock == mode.clock && known->width == mode.width && known->height == mode.height && known->front == mode.front && known->above == mode.above) mode.code = known->code;
    }
    addMode(found, &mode);
}

static void addNamed(Found *found, uint32_t width, uint32_t height) {
    for (uint32_t index = 0; index < COUNT_OF(computerModes); index++) if (computerModes[index].width == width && computerModes[index].height == height) addMode(found, &computerModes[index]);
}

static int isWhole(const uint8_t *block) {
    uint32_t sum = 0;
    for (uint32_t index = 0; index < 128; index++) sum += block[index];
    return (sum & 255) == 0;
}

uint32_t readHdmiModes(const uint8_t *bytes, uint32_t length, HdmiMode *modes) {
    static const uint8_t mark[8] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    if (length < 128 || memcmp(bytes, mark, sizeof mark) != 0 || !isWhole(bytes) || !(bytes[20] & 0x80)) return 0;
    const uint8_t *more = length >= 256 && bytes[126] && bytes[128] == 2 && isWhole(bytes + 128) ? bytes + 128 : NULL;
    uint32_t end = more ? more[2] : 0, usual = 0, fast = 0;
    if (end < 4 || end > 127) end = 4;
    // How fast it can be first: a monitor that says nothing of HDMI is a DVI one, with 165 MHz at most.
    for (uint32_t at = 4; more && at < end; at += 1 + (more[at] & 31)) {
        uint32_t size = more[at] & 31;
        const uint8_t *data = more + at + 1;
        if (more[at] >> 5 != 3 || at + size >= end || size < 5) continue;
        if (data[0] == 0x03 && data[1] == 0x0C && data[2] == 0) usual = size >= 7 && data[6] ? data[6] * 5000000u : 165000000;
        if (data[0] == 0xD8 && data[1] == 0x5D && data[2] == 0xC4 && size >= 6 && data[5] & 0x80) fast = data[4] * 5000000u;
    }
    Found found = { modes, 0, usual ? usual : 165000000 };
    if (found.mostClock > MOST_PLAIN_CLOCK) found.mostClock = MOST_PLAIN_CLOCK;
    if (fast > MOST_PLAIN_CLOCK) found.mostClock = fast < MOST_CLOCK ? fast : MOST_CLOCK;

    for (uint32_t at = 54; at < 126; at += 18) addDetailed(&found, bytes + at);
    for (uint32_t at = end; more && more[2] && at + 18 <= 127; at += 18) addDetailed(&found, more + at);
    for (uint32_t at = 4; more && at < end; at += 1 + (more[at] & 31)) {
        if (more[at] >> 5 != 2) continue;
        for (uint32_t place = at + 1; place <= at + (more[at] & 31) && place < end; place++) {
            uint32_t code = more[place] >= 129 && more[place] <= 192 ? more[place] & 127 : more[place];
            for (uint32_t index = 0; index < COUNT_OF(televisionModes); index++) if (televisionModes[index].code == code) addMode(&found, &televisionModes[index]);
        }
    }
    if (bytes[36] & 8) addNamed(&found, 1024, 768);
    for (uint32_t at = 38; at < 54; at += 2) {
        uint32_t width = (bytes[at] + 31u) * 8, shape = bytes[at + 1] >> 6;
        if ((bytes[at] == 1 && bytes[at + 1] == 1) || (bytes[at + 1] & 63) != 0) continue;     // nothing, or not 60 Hz
        addNamed(&found, width, shape == 0 ? width * 10 / 16 : shape == 1 ? width * 3 / 4 : shape == 2 ? width * 4 / 5 : width * 9 / 16);
    }
    return found.count;
}

// MARK: - The two wires for questions to the monitor

#ifndef HDMI_READS_ONLY
#define WIRES       0x107D508200ull
#define SCANOUT     0x107C580000ull
#define VALVE       0x107C410000ull
#define HDMI        0x107C701400ull
#define DVP         0x107C701000ull
#define PHY         0x107C701D00ull
#define RATE        0x107C702000ull
#define PACKETS     0x107C703800ull
#define HD          0x107C720000ull

#define SCANOUT_CONTROL (SCANOUT + 0x30)
#define SCANOUT_LIST    (SCANOUT + 0x3C)
#define VIDEO_CONTROL   (HD + 0x44)
#define FIFO            (HDMI + 0x7C)
#define PACKET_CONFIG   (HDMI + 0xC4)
#define PACKET_STATUS   (HDMI + 0xCC)
#define SCHEDULER       (HDMI + 0xE8)
#define SCRAMBLER       (HDMI + 0x1E4)

#define MONITOR_FACTS   0xA0u       // who answers there
#define MONITOR_LINK    0xA8u
#define LINK_SETTING    0x20u       // 1: scrambled, 2: the clock is a fortieth of the bits
#define LINK_SCRAMBLED  0x21u
#define LINK_LOCKED     0x40u       // 1: the clock, 2, 4, 8: the three colors

static uint32_t isScrambled;

static void change(uint64_t address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }
static void waitShortly(uint32_t microseconds) { for (uint64_t end = readTimeBase() + (uint64_t)microseconds * (timeBaseFrequency() / 1000000); readTimeBase() < end;) {} }
static int waitFor(uint64_t address, uint32_t mask, uint32_t value, uint32_t milliseconds) {
    for (uint32_t tries = 0; tries < milliseconds * 10; tries++) {
        if ((readDevice(address) & mask) == value) return 1;
        waitShortly(100);
    }
    return 0;
}

static int moveBytes(uint32_t who, int isRead, uint8_t *bytes, uint32_t count, int goesOn) { // at most 32; goesOn: the answer follows at once, or the monitor forgets what was asked
    uint32_t setting = readDevice(WIRES + 0x28) & ~0x43u;
    if (readDevice(WIRES + 0x2C) & 1) return 0;
    change(WIRES + 0x50, 2, 0x40);
    writeDevice(WIRES, who | (uint32_t)isRead);
    writeDevice(WIRES + 0x24, count);
    for (uint32_t at = 0; !isRead && at < count; at += 4) {
        uint32_t word = 0;
        for (uint32_t byte = 0; byte < 4 && at + byte < count; byte++) word |= (uint32_t)bytes[at + byte] << (byte * 8);
        writeDevice(WIRES + 4 + at, word);
    }
    writeDevice(WIRES + 0x28, setting | (uint32_t)isRead);
    writeDevice(WIRES + 0x2C, goesOn ? 0x51 : 1);
    int isDone = waitFor(WIRES + 0x2C, 2, 2, 50) && !(readDevice(WIRES + 0x2C) & 4);
    for (uint32_t at = 0; isRead && isDone && at < count; at++) bytes[at] = (uint8_t)(readDevice(WIRES + 0x30 + (at & ~3u)) >> (at % 4 * 8));
    writeDevice(WIRES + 0x24, 0);
    writeDevice(WIRES + 0x2C, 0);
    return isDone;
}
static int askMonitor(uint32_t who, uint8_t place, uint8_t *bytes, uint32_t count) { return moveBytes(who, 0, &place, 1, 1) && moveBytes(who, 1, bytes, count, 0); }
static int tellMonitor(uint8_t place, uint8_t value) {
    uint8_t bytes[2] = { place, value };
    return moveBytes(MONITOR_LINK, 0, bytes, 2, 0);
}

static int readFacts(uint8_t *bytes, uint32_t from, uint32_t end) {
    for (; from < end; from += 32) {
        int isRead = 0;
        for (uint32_t attempt = 0; attempt < 3 && !isRead; attempt++) isRead = askMonitor(MONITOR_FACTS, (uint8_t)from, bytes + from, 32);
        if (!isRead) return 0;
    }
    return 1;
}

// A monitor may still expect the scrambled signal of a size before the restart, which the firmware does not take back: it stays dark then.
static void expectPlainSignal(void) {
    uint8_t setting = 0;
    if (readDevice(SCRAMBLER) & 1 || !askMonitor(MONITOR_LINK, LINK_SETTING, &setting, 1) || !(setting & 3)) return;
    kernelPrint("The monitor still expected a scrambled signal: %s\n", tellMonitor(LINK_SETTING, 0) ? "told" : "it does not listen");
}

static uint32_t valveSetting, scanoutList;      // as the firmware has them

uint32_t findHdmiModes(HdmiMode *modes) {
    static uint8_t bytes[256];
    uint32_t version, value;
    if (!readDeviceSafely(SCANOUT, &version) || (version & 255) != 0x53 || !readDeviceSafely(VALVE, &value) || !(value & 1) || !readDeviceSafely(WIRES + 0x2C, &value)) return 0;
    if (!valveSetting) {
        valveSetting = readDevice(VALVE);
        scanoutList = readDevice(SCANOUT_LIST) & 0xFFF;
        // Its list of what is shown has to be one opaque picture, as it is, and the valve has to pass two pixels at a time.
        uint32_t across = (readDevice(SCANOUT + 0x4000 + scanoutList * 4 + 0x0C) & 0xFFFF) + 1;
        if ((readDevice(SCANOUT + 0x4000 + scanoutList * 4) & 0xFF00801F) != 0x60008007 || (readDevice(VALVE + 0x10) & 0xFFFF) * 2 != across) { valveSetting = 0; return 0; }
    }
    if (!readFacts(bytes, 0, 128)) return 0;
    expectPlainSignal();
    uint32_t length = bytes[126] && readFacts(bytes, 128, 256) ? 256 : 128;
    return readHdmiModes(bytes, length, modes);
}

// MARK: - Sending a size

static void stopPhy(void) {
    writeDevice(PHY + 0x00, 0);
    writeDevice(PHY + 0x04, 0);
    writeDevice(PHY + 0x28, 1u << 4);
}

// The oscillator runs at 8 to 12 GHz, ten times a whole multiple of the pixel clock.
static void startPhy(uint32_t clock) {
    static const uint32_t constants[9] = { 0x810C6000, 0x00B8C451, 0x46402E31, 0x00B8C005, 0x42410261, 0xCC021001, 0xC8301C80, 0xB0804444, 0xF80F8000 };
    uint64_t tenfold = (uint64_t)clock * 10;
    uint32_t least = 1, most;
    while (tenfold * least < 8000000000ull) least++;
    for (most = least; tenfold * (most + 1) < 12000000000ull;) most++;
    uint32_t divider = least + (most - least) / 2, ratio = (uint32_t)((((tenfold * divider * 2) << 22) / 54000000) >> 2);
    uint32_t color = 0x80828700, beat = 0x80828700;     // how strongly the wires are driven
    if (clock > 222000000) { color = 0xC0870000; beat = 0xC0870800; }
    if (clock > 297000000) { color = 0x848F8700; beat = 0x849F8F00; }
    stopPhy();
    for (uint32_t index = 0; index < 9; index++) writeDevice(PHY + 0x60 + index * 4, constants[index]);
    writeDevice(PHY + 0x1C, 1u << 13 | 54);
    writeDevice(PHY + 0x00, 0x7F);
    writeDevice(RATE + 0x18, 0x80000000u | ratio);
    writeDevice(PHY + 0x2C, 1u << 10 | divider);
    writeDevice(PHY + 0x44, 0);
    writeDevice(PHY + 0x28, 2u << 2 | 1);
    for (uint32_t index = 0; index < 3; index++) writeDevice(PHY + 0x08 + index * 4, color);
    writeDevice(PHY + 0x14, beat);
    writeDevice(PHY + 0x54, clock >= MOST_PLAIN_CLOCK ? 3 : 0);
    writeDevice(PHY + 0x04, 0x1CF);
    writeDevice(PHY + 0x194, 1);
    change(PHY + 0x190, 1, 0);
    change(PHY + 0x190, 0, 1);
}

// Tells the monitor the size's number and shape; the rest of that packet stays the firmware's.
static void tellSize(const HdmiMode *mode) {
    uint64_t packet = PACKETS + 2 * 0x24;
    int isWide = mode->width * 9 == mode->height * 16;
    change(PACKET_CONFIG, 1u << 2, 1u << 16);
    waitFor(PACKET_STATUS, 1u << 2, 0, 50);
    writeDevice(packet, 0x000D0282);
    uint32_t first = (readDevice(packet + 4) & 0xFF00FF00) | (isWide ? 0xA8u : 0x08u) << 16, second = mode->code, sum = 0x82 + 0x02 + 0x0D + second;
    for (uint32_t shift = 8; shift < 32; shift += 8) sum += first >> shift & 255;
    writeDevice(packet + 4, first | ((0u - sum) & 255));
    writeDevice(packet + 8, second);
    for (uint32_t at = 12; at < 0x24; at += 4) writeDevice(packet + at, 0);
    change(PACKET_CONFIG, 0, 1u << 2);
}

static void scramble(int isWanted) {
    if (isWanted) {
        tellMonitor(LINK_SETTING, 3);
        change(SCRAMBLER, 0, 1);
    } else if (isScrambled) {
        change(SCRAMBLER, 1, 0);
        tellMonitor(LINK_SETTING, 0);
    }
    isScrambled = (uint32_t)isWanted;
}

int sendHdmiMode(const HdmiMode *mode, uint32_t address, uint32_t bytesPerRow) {
    // The valve stops after a whole picture, then what is before and behind it. The video's own switch has to stay on, or the computer hangs.
    change(VALVE + 0x04, 1, 0);
    sleepMilliseconds(40);
    change(VIDEO_CONTROL, 0, 1u << 23);
    change(VIDEO_CONTROL, 0, 1u << 18);
    waitShortly(1000);
    change(VALVE, 1, 0);
    change(VALVE, 0, 2);
    change(SCANOUT_CONTROL, 0, 1u << 30);
    change(SCANOUT_CONTROL, 1u << 31, 0);
    stopPhy();

    uint64_t shown = SCANOUT + 0x4000 + scanoutList * 4;
    writeDevice(shown + 0x0C, (mode->height - 1) << 16 | (mode->width - 1));
    writeDevice(shown + 0x10, 0xC0C0C0C0);
    writeDevice(shown + 0x14, 0);
    writeDevice(shown + 0x18, address);
    writeDevice(shown + 0x1C, bytesPerRow);
    writeDevice(SCANOUT_LIST, scanoutList);
    writeDevice(SCANOUT_CONTROL, 1u << 30);
    writeDevice(SCANOUT_CONTROL, 1u << 31 | (mode->width - 1) << 16 | (mode->height - 1));

    scramble(mode->clock > MOST_PLAIN_CLOCK);
    startPhy(mode->clock);
    change(SCHEDULER, 0, 1u << 15 | 1u << 5);
    writeDevice(HDMI + 0xEC, mode->front << 16 | (mode->verticalIsLow ? 0 : 1u << 15) | (mode->horizontalIsLow ? 0 : 1u << 14) | mode->width);
    writeDevice(HDMI + 0xF0, mode->back << 16 | mode->sync);
    for (uint32_t half = 0; half < 2; half++) {
        writeDevice(HDMI + 0xF4 + half * 12, mode->pulse << 24 | mode->above << 16 | mode->height);
        writeDevice(HDMI + 0xF8 + half * 12, mode->below);
    }
    change(HDMI + 0x114, 15, 0);        // each pixel once
    writeDevice(DVP + 0xBC, 0);

    writeDevice(VALVE + 0x0C, (mode->back / 2) << 16 | mode->sync / 2);
    writeDevice(VALVE + 0x10, (mode->front / 2) << 16 | mode->width / 2);
    writeDevice(VALVE + 0x14, mode->below << 16 | mode->pulse);
    writeDevice(VALVE + 0x18, mode->above << 16 | mode->height);
    writeDevice(VALVE, (valveSetting & ~1u) | 2);
    change(VALVE, 0, 1);
    writeDevice(FIFO, 1);
    change(VALVE + 0x04, 0, 1);

    uint32_t control = 1u << 31 | 1u << 16 | (mode->verticalIsLow ? 1u << 28 : 0) | (mode->horizontalIsLow ? 1u << 27 : 0);
    writeDevice(VIDEO_CONTROL, control | 1u << 23 | 1u << 18);
    writeDevice(VIDEO_CONTROL, control);
    int isActive = waitFor(SCHEDULER, 2, 2, 200);
    tellSize(mode);

    uint32_t drift = readDevice(FIFO) & 0xEFFF;
    for (uint32_t turn = 0; turn < 2; turn++) {
        writeDevice(FIFO, drift & ~(1u << 6));
        writeDevice(FIFO, drift | 1u << 6);
        waitShortly(1000);
    }
    // A monitor that lost the signal meanwhile may have forgotten what it was told.
    for (uint32_t attempt = 0; isScrambled && attempt < 3; attempt++) {
        uint8_t is = 0;
        sleepMilliseconds(100);
        if (askMonitor(MONITOR_LINK, LINK_SCRAMBLED, &is, 1) && is & 1) break;
        tellMonitor(LINK_SETTING, 3);
    }
    return isActive;
}

// MARK: - Layers

// The chip can also show pictures as programs have them, one above the other, and begins with another list only between two
// frames. So there are three lists: the one shown, the one wanted next, and one to write in.
#define SCANOUT_SHOWN   (SCANOUT + 0x48)
#define LIST_WORD(at)   (SCANOUT + 0x4000 + (at) * 4)
#define LIST_FREE       0xB0B0B0B0u
#define LIST_END        0x80000000u
#define LIST_NEXT       (63u << 24)     // how many words further the next layer is
#define LIST_ORDER      (3u << 13)      // of a pixel's bytes
#define PROGRAMS_ORDER  (1u << 13)      // alpha, red, green, blue
#define LAYER_WORDS     8u
#define LAYERS_WORDS    (HDMI_LAYER_LIMIT * LAYER_WORDS + 1)
#define LINE_MEMORY     1024u           // the chip's own, for two rows of each layer, in pieces of 256 bytes

static uint32_t layerLists;             // where the first of them is, or 0
static uint32_t layerNumbers[3];        // whose they are

static uint32_t linesFor(const HdmiLayer *layer) { return (layer->width * 4 * 2 + 255) / 256; }

int findRoomForLayers(void) {
    if (!valveSetting) return 0;
    for (uint32_t at = 4095, run = 0; at > 0 && !layerLists; at--) {
        run = readDevice(LIST_WORD(at)) == LIST_FREE ? run + 1 : 0;
        if (run == 3 * LAYERS_WORDS) layerLists = at;
    }
    return layerLists != 0;
}

int layersFit(const HdmiLayer *layers, uint32_t count) {
    uint32_t lines = 0;
    for (uint32_t index = 0; index < count; index++) lines += linesFor(&layers[index]);
    return count <= HDMI_LAYER_LIMIT && lines <= LINE_MEMORY;
}

void showLayers(const HdmiLayer *layers, uint32_t count, uint32_t number) {
    uint32_t wanted = readDevice(SCANOUT_LIST) & 0xFFF, shown = readDevice(SCANOUT_SHOWN) & 0xFFF, which = 0, lines = 0;
    while (layerLists + which * LAYERS_WORDS == wanted || layerLists + which * LAYERS_WORDS == shown) which++;
    uint32_t first = layerLists + which * LAYERS_WORDS, at = first, head = (readDevice(LIST_WORD(scanoutList)) & ~(LIST_ORDER | LIST_NEXT)) | LAYER_WORDS << 24 | PROGRAMS_ORDER, solid = readDevice(LIST_WORD(scanoutList + 2));
    for (uint32_t index = 0; index < count; index++) { // what is not solid has its colors multiplied already
        const HdmiLayer *layer = &layers[index];
        const uint32_t words[LAYER_WORDS] = { head, layer->y << 16 | layer->x, layer->isSolid ? solid : 1u << 29 | 0xFFF0, (layer->height - 1) << 16 | (layer->width - 1), 0xC0C0C0C0, lines << 16 | index << 10, layer->address, layer->bytesPerRow };
        for (uint32_t word = 0; word < LAYER_WORDS; word++) writeDevice(LIST_WORD(at++), words[word]);
        lines += linesFor(layer);
    }
    writeDevice(LIST_WORD(at), LIST_END);
    layerNumbers[which] = number;
    __asm__ volatile("dsb sy" ::: "memory");
    writeDevice(SCANOUT_LIST, first);
}
int layersAreShown(uint32_t number) {
    uint32_t shown = readDevice(SCANOUT_SHOWN) & 0xFFF;
    for (uint32_t which = 0; which < 3; which++) if (shown == layerLists + which * LAYERS_WORDS) return layerNumbers[which] == number;
    return 0;
}
void leaveLayers(void) { writeDevice(SCANOUT_LIST, scanoutList); }

void leaveHdmiMode(void) { if (isScrambled) scramble(0); }
#endif
#endif
