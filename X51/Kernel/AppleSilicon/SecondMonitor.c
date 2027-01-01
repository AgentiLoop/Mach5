// The monitor behind Thunderbolt. The M1 has a second display processor for it, with firmware of Apple's as the first one's
// (Monitor.c), which iBoot has loaded and started too. This wakes it, connects it to the way Thunderbolt.c has opened, has it
// switch the screen on, and lets it show the same memory as the first monitor: both have the same picture, and nothing is copied.
// Not all of it works yet: the screen is read, its link is right and it takes a size, but no picture comes through the crossbar.
//
// How it is talked to is from m1n1 (src/afk, dcp and dcp/dptx_port_ep; MIT licence, The Asahi Linux Contributors), and how the
// crossbar is set from Asahi Linux's apple-display-crossbar.c (MIT licence).
#define POWER_FRONT             0x23B700368
#define POWER_PROCESSOR         0x23B700378     // needs the one before
#define FIRMWARE                0x271C00000
#define FIRMWARE_TRANSLATION    0x27130C000
#define PICTURE_TRANSLATION     0x271304000     // of what draws the picture
#define SEEN_BY_FIRMWARE        0xF00000000ull          // it has all of this memory from here on
#define DISPLAY_NAME            "Second monitor"
#define OWN_SOUND               thunderboltSound
#include "DisplaySound.h"

#define PICTURE_TABLES          2u              // 64 MB: 5120 x 2880 are 57
// Two places it can see a picture at. The next one goes to the place that is not in use: it reads all the time, and may still
// know what was at a place before. Rows of 1920 pixels read as ones of 5120 are the picture several times beside itself.
#define PICTURE_PLACES          2u
static uint64_t pictureTable[PICTURE_PLACES * PICTURE_TABLES * DEVICE_ENTRIES] __attribute__((aligned(0x4000)));
static uint32_t picturePlace;
static void answerCall(Talk *talk, uint32_t channel, const Envelope *asked, const uint8_t *bytes, uint32_t byteCount);
static Talk controllers = { .post = PostControllers }, port = { .post = PostPorts, .service = "dcpdptx-port-epic", .answerCall = answerCall };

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
static uint32_t speeds[2], laneCounts[2];       // of both ports
static int isClockReady;
static volatile int isLost;             // the screen was unplugged: what belongs to Thunderbolt may be at rest, and is not touched

static void answerCall(Talk *talk, uint32_t channel, const Envelope *asked, const uint8_t *bytes, uint32_t byteCount) {
    uint8_t reply[512];
    uint32_t kind, count, values[8] = { 0 };
    if (byteCount < CALL_HEAD || byteCount > sizeof reply) return;
    memcpy(&kind, bytes + CALL_KIND, 4);
    memcpy(&count, bytes + CALL_BYTES, 4);
    if (count > byteCount - CALL_HEAD) return;
    const uint32_t way = channel == port.otherChannel;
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

// MARK: - The port, which the way through Thunderbolt begins at

#define PORT_MILLISECONDS       20000u          // it answers a plug only when it has read the screen
#define PORT_CAN_CONNECT        0, 12
#define PORT_CONNECTS           0, 11
#define PORT_TAKES_SCREEN       0, 6
#define PORT_GIVES_SCREEN       0, 7
#define PORT_IS_PLUGGED         8, 8
#define TARGET_IS_THERE         (1u << 15)
#define CONNECTS_THROUGH        0x101u          // Thunderbolt; above it is the port of the device. Without it the screen is read, and gets no picture
#define TARGET_FIRST_WAY        1u              // of a socket: 0 its own wires, 1 and 2 through Thunderbolt
static int askPort(uint32_t way, uint32_t group, uint32_t what, const uint32_t *values, uint32_t byteCount) {
    const uint32_t first = port.channel;
    if (way) port.channel = port.otherChannel;
    kernelPrint("Second monitor timing: %u ms uptime, way %u, port %u:%u begins\n", (unsigned)uptimeMilliseconds(), (unsigned)way, (unsigned)group, (unsigned)what);
    int isRight = call(&port, group, what, values, byteCount, byteCount, PORT_MILLISECONDS);
    kernelPrint("Second monitor timing: %u ms uptime, way %u, port %u:%u returns %u\n", (unsigned)uptimeMilliseconds(), (unsigned)way, (unsigned)group, (unsigned)what, (unsigned)isRight);
    port.channel = first;
    return isRight;
}

// MARK: - All of it

static int openPictureTables(void) {
    for (uint32_t number = 0; number < PICTURE_PLACES * PICTURE_TABLES; number++) if (!openTable(PICTURE_TRANSLATION, pictureTable + number * DEVICE_ENTRIES, number)) return 0;
    return 1;
}
static int wakeFirmware(void) {
    static Talk *const all[] = { &display, &controllers, &port, &sound };
    kernelPrint("Second monitor timing: %u ms uptime, firmware wake begins\n", (unsigned)uptimeMilliseconds());
    if (!givePower(POWER_FRONT) || !givePower(POWER_PROCESSOR)) return fail("no power");
    if (!openTable(FIRMWARE_TRANSLATION, ownTable, 0) || !openPictureTables()) return fail("it is not known how its firmware sees memory");
    int isReady = startFirmware() && openTalks(all, sizeof all / sizeof *all);
    kernelPrint("Second monitor timing: %u ms uptime, firmware wake returns %u\n", (unsigned)uptimeMilliseconds(), (unsigned)isReady);
    return isReady;
}

// The first monitor's picture, or its own, where what draws this one sees it. 0: it does not fit
static SecondGlass ownGlass;            // address 0: it shows the first one's
static SecondGlass wantedGlass(void) {
    if (ownGlass.address) return ownGlass;
    return (SecondGlass){ bootArguments.glassAddress, (uint32_t)bootArguments.glassWidth, (uint32_t)bootArguments.glassHeight, (uint32_t)bootArguments.glassBytesPerRow };
}
static int isSameShape(const SecondGlass *one, const SecondGlass *other) { return one->width == other->width && one->height == other->height && one->bytesPerRow == other->bytesPerRow; }
static uint64_t shareGlass(const SecondGlass *glass) {
    uint64_t byteCount = (uint64_t)glass->bytesPerRow * glass->height;
    if (!glass->address || glass->address % DEVICE_PAGE || byteCount > PICTURE_TABLES * TABLE_REACHES) return 0;
    uint64_t *entries = pictureTable + picturePlace * PICTURE_TABLES * DEVICE_ENTRIES;
    for (uint64_t offset = 0; offset < byteCount; offset += DEVICE_PAGE) entries[offset / DEVICE_PAGE] = (glass->address + offset) | ENTRY_WHOLE_PAGE | ENTRY_IS_THERE;
    return forgetTables(PICTURE_TRANSLATION) ? SEEN_FROM + picturePlace * PICTURE_TABLES * TABLE_REACHES : 0;
}
// A screen in two halves is lit at once only in the size that uses both, and some seconds later in others. The display
// processor makes the picture as large as that by itself. How it is asked is from m1n1, too (src/dcp_iboot.c).
#define HALVES_WIDTH            5120u
#define HALVES_HEIGHT           2880u
enum { AskSwapBegin = 15, AskSwapLayer = 16, AskSwapEnd = 18 };
typedef struct { uint32_t width, height, left, top; } Place;
static int isEnlarged;                  // it is lit in that size
static int showEnlarged(uint64_t seen, uint32_t width, uint32_t height, uint32_t bytesPerRow) {
    static uint32_t more;               // firmware from 13.3 on has 8 bytes more behind the surface
    const Surface surface = { .planes = { { .address = seen, .bytesPerRow = bytesPerRow, .format = FORMAT_ROWS } }, .planeCount = 1, .width = width, .height = height, .format = FORMAT_TEN_BITS, .colors = COLORS_USUAL, .curve = CURVE_USUAL };
    const uint32_t isWide = width * HALVES_HEIGHT >= height * HALVES_WIDTH, all[3] = { 0 };
    const Place from = { width, height, 0, 0 };
    Place to = { isWide ? HALVES_WIDTH : (width * HALVES_HEIGHT / height & ~1u), isWide ? (height * HALVES_WIDTH / width & ~1u) : HALVES_HEIGHT, 0, 0 };
    to.left = (HALVES_WIDTH - to.width) / 2;
    to.top = (HALVES_HEIGHT - to.height) / 2;
    for (uint32_t turn = 0; turn < 2; turn++, more ^= 8) {
        uint8_t layer[8 + sizeof surface + 8 + 2 * sizeof(Place) + 4] = { 0 };
        memcpy(layer + 8, &surface, sizeof surface);
        memcpy(layer + 8 + sizeof surface + more, &from, sizeof from);
        memcpy(layer + 8 + sizeof surface + more + sizeof from, &to, sizeof to);
        if (!askDisplay(AskSwapBegin, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
        int isRight = askDisplay(AskSwapLayer, layer, (uint32_t)sizeof layer - 8 + more, PATIENCE_MILLISECONDS);
        if (askDisplay(AskSwapEnd, all, sizeof all, PATIENCE_MILLISECONDS) && isRight) return 1;
    }
    return 0;
}
static SecondGlass shownGlass;          // what it was last asked to show
static volatile int isNewShape;
static void showNewShape(void) {        // by its own process, which is who talks to the firmware
    isNewShape = 0;
    const SecondGlass glass = wantedGlass();
    picturePlace ^= 1;
    uint64_t seen = shareGlass(&glass);
    if (seen && showEnlarged(seen, glass.width, glass.height, glass.bytesPerRow)) {
        shownGlass = glass;
        listenFor(50);                  // until it reads there: the place before may be used again then
        kernelPrint("Second monitor: it is given a picture of %u x %u\n", (unsigned)glass.width, (unsigned)glass.height);
        return;
    }
    picturePlace ^= 1;                  // it reads on where it was
    kernelPrint("Second monitor: it does not take a picture of %u x %u\n", (unsigned)glass.width, (unsigned)glass.height);
}
static int connectHalf(uint32_t way);
static int lacks(const char *what) { if (!trouble && !isLost) kernelPrint("Second monitor: %s\n", what); return 0; }       // another may be plugged in
static int showOnSecond(void) {
    const uint32_t width = (uint32_t)bootArguments.glassWidth, height = (uint32_t)bootArguments.glassHeight, bytesPerRow = (uint32_t)bootArguments.glassBytesPerRow;
    uint32_t told[3] = { 0 };
    const uint8_t on = 1;
    Mode mode;
    for (uint32_t turn = 0; turn < 750 && !((told[0] & 0xFF) && told[1] && told[2]); turn++) {     // it does not know at once, and only when both halves are there
        if (turn) listenFor(20);
        if (isLost || !connectHalf(1)) return 0;
        if (!askDisplay(AskMonitor, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
        memcpy(told, displaySaid(), sizeof told);
    }
    if (!(told[0] & 0xFF) || !told[1] || !told[2]) return lacks("it finds no screen");
    kernelPrint("Second monitor timing: %u ms uptime, screen discovered, power request begins\n", (unsigned)uptimeMilliseconds());
    if (!askDisplay(AskPower, &on, 1, 5000)) return lacks("the screen does not go on");
    kernelPrint("Second monitor timing: %u ms uptime, power request accepted\n", (unsigned)uptimeMilliseconds());
    listenFor(100);
    if (!chooseMode(&mode, HALVES_WIDTH, HALVES_HEIGHT)) return 0;
    isEnlarged = mode.size.isUsable && mode.color.isUsable;
    if (!isEnlarged && !chooseMode(&mode, width, height)) return 0;
    if (!mode.size.isUsable || !mode.color.isUsable) return lacks("the screen has not the size of the first monitor");
    ownGlass = (SecondGlass){ 0 };      // until both displays are arranged anew
    isNewShape = 0;
    shownGlass = wantedGlass();
    uint64_t seen = shareGlass(&shownGlass);
    if (!seen) return lacks("the first monitor's picture does not fit");
    kernelPrint("Second monitor timing: %u ms uptime, mode request begins\n", (unsigned)uptimeMilliseconds());
    if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) { listenFor(500); if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) return lacks("the screen does not take the size"); }
    kernelPrint("Second monitor timing: %u ms uptime, mode accepted, surface request begins\n", (unsigned)uptimeMilliseconds());
    if (isEnlarged && !showEnlarged(seen, width, height, bytesPerRow)) {
        kernelPrint("Second monitor: the picture is not made larger\n");
        if (!chooseMode(&mode, width, height) || !mode.size.isUsable || !askDisplay(AskMode, &mode, sizeof mode, 5000)) return lacks("the screen has not the size of the first monitor");
        isEnlarged = 0;
    }
    if (!isEnlarged && !showSurface(seen, width, height, bytesPerRow)) return lacks("the screen does not take the picture");
    kernelPrint("Second monitor timing: %u ms uptime, surface accepted (panel illumination not measured)\n", (unsigned)uptimeMilliseconds());
    kernelPrint("Second monitor: its screen has %u x %u, %u pictures a second\n", (unsigned)mode.size.width, (unsigned)mode.size.height, (unsigned)((mode.size.rate + 0x8000) >> 16));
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
static volatile int hasPicture, hasFailed;      // failed: this screen gets none
int secondMonitorShows(void) { return hasPicture && !isLost; }
int secondMonitorState(void) { return secondMonitorShows() ? X51SecondShows : !hasEnded && !hasFailed && socketMayHaveScreen() ? X51SecondComes : X51SecondIsNone; }
int secondMonitorEnlarges(void) { return isEnlarged; }
void secondMonitorTakes(uint32_t *width, uint32_t *height) {
    *width = isEnlarged ? HALVES_WIDTH : (uint32_t)bootArguments.glassWidth;
    *height = isEnlarged ? HALVES_HEIGHT : (uint32_t)bootArguments.glassHeight;
}
void giveSecondMonitor(const SecondGlass *glass) {
    const SecondGlass wanted = glass ? *glass : (SecondGlass){ 0 };
    if (wanted.address == ownGlass.address && isSameShape(&wanted, &ownGlass)) return;
    ownGlass = wanted;
    if (!hasPicture) return;
    const SecondGlass next = wantedGlass();
    if (!isEnlarged && isSameShape(&next, &shownGlass)) { isNewShape = 0; shareGlass(&next); }     // it reads on where it was, and finds the other one there
    else isNewShape = 1;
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
        if (isLost) { hasPicture = hasFailed = 0; loseSound(); letGo(); isShown = 0; addInputEvent(X51InputMonitorsChanged, 0, 0); inputWasAdded(); }
        if (!isShown && connectHalf(0) && hasPlugged[0]) { isShown = 1; hasPicture = showOnSecond(); hasFailed = !hasPicture; addInputEvent(X51InputMonitorsChanged, 0, 0); inputWasAdded(); }
        if (isNewShape && hasPicture && !isLost) showNewShape();
        tendSound();
        listenFor(10);
    }
    kernelPrint("Second monitor: %s\n", trouble);
    thunderboltSound.isThere = 0;
    hasEnded = 1;
    endKernelProcess();
}
void startSecondMonitor(void) { startKernelProcess("monitor 2", runSecondMonitor); }
