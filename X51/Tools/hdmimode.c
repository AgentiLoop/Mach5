// Changes the size a Raspberry Pi 5 really sends to the monitor on HDMI 0, for 20 seconds, then changes it back.
//
//   cc -driver hdmimode.c; driver load hdmimode.driver
//   echo 1440 > /dev/hdmimode      (or 1080: the same steps with the size there is)
//   cat /dev/hdmimode              what was measured
//
// The firmware only ever gives 1920 x 1080, so this sets the clock, the timing and the scanout itself.
#include "Driver.h"

#define SCANOUT     0x107c580000ull
#define VALVE       0x107c410000ull
#define HDMI        0x107c701400ull
#define DVP         0x107c701000ull
#define PHY         0x107c701d00ull
#define RATE        0x107c702000ull
#define PACKETS     0x107c703800ull
#define HD          0x107c720000ull

#define SCANOUT_CONTROL (SCANOUT + 0x30)
#define SCANOUT_LIST    (SCANOUT + 0x3c)
#define SCANOUT_STATUS  (SCANOUT + 0x44)
#define VIDEO_CONTROL   (HD + 0x44)
#define FRAME_COUNT     (HD + 0x60)
#define FIFO            (HDMI + 0x7c)
#define PACKET_CONFIG   (HDMI + 0xc4)
#define PACKET_STATUS   (HDMI + 0xcc)

typedef struct {
    uint32_t clock, width, front, sync, back, height, above, pulse, below, horizontalLow, verticalLow, code;
} Mode;
static const Mode mode1080 = { 148500000, 1920, 88, 44, 148, 1080, 4, 5, 36, 0, 0, 16 };
static const Mode mode1440 = { 241500000, 2560, 48, 32, 80, 1440, 3, 5, 33, 0, 1, 0 };

static char report[6000];
static uint32_t used;
#define note(...) (used += formatText(report + used, sizeof report - used, __VA_ARGS__))

static uint32_t valveControl, list, oldPicture, oldRow;
static uint8_t *buffer;
static uint32_t bufferSize;
static const Mode *wanted;
static int isBusy;

static int waitFor(uint64_t address, uint32_t mask, uint32_t value, uint32_t milliseconds) {
    for (uint32_t tries = 0; tries < milliseconds * 10; tries++) {
        if ((readRegister(address) & mask) == value) return 1;
        waitMicroseconds(100);
    }
    return 0;
}

static void resetPhy(void) {
    writeRegister(PHY + 0x00, 0);
    writeRegister(PHY + 0x04, 0);
    writeRegister(PHY + 0x28, 1u << 4);
}

// The oscillator runs at 8 to 12 GHz, ten times a whole multiple of the pixel clock.
static void startPhy(uint32_t clock) {
    static const uint32_t constants[9] = { 0x810c6000, 0x00b8c451, 0x46402e31, 0x00b8c005, 0x42410261, 0xcc021001, 0xc8301c80, 0xb0804444, 0xf80f8000 };
    uint64_t tenfold = (uint64_t)clock * 10;
    uint32_t least = 1, most;
    while (tenfold * least < 8000000000ull) least++;
    for (most = least; tenfold * (most + 1) < 12000000000ull; ) most++;
    uint32_t divider = least + (most - least) / 2;
    uint32_t ratio = (uint32_t)((((tenfold * divider * 2) << 22) / 54000000) >> 2);
    uint32_t lane = clock <= 222000000 ? 0x80828700 : 0xc0870000, clockLane = clock <= 222000000 ? 0x80828700 : 0xc0870800;
    resetPhy();
    for (uint32_t index = 0; index < 9; index++) writeRegister(PHY + 0x60 + index * 4, constants[index]);
    writeRegister(PHY + 0x1c, 1u << 13 | 54);
    writeRegister(PHY + 0x00, 0x7f);
    writeRegister(RATE + 0x18, 0x80000000u | ratio);
    writeRegister(PHY + 0x2c, 1u << 10 | divider);
    writeRegister(PHY + 0x44, 0);
    writeRegister(PHY + 0x28, 2u << 2 | 1);
    for (uint32_t index = 0; index < 3; index++) writeRegister(PHY + 0x08 + index * 4, lane);
    writeRegister(PHY + 0x14, clockLane);
    writeRegister(PHY + 0x54, 0);
    writeRegister(PHY + 0x04, 0x1cf);
    writeRegister(PHY + 0x194, 1);
    changeRegister(PHY + 0x190, 1, 0);
    changeRegister(PHY + 0x190, 0, 1);
    note("clock %u: divider %u ratio %x\n", clock, divider, ratio);
}

// Tells the monitor which of the numbered sizes it is; 0 for one without a number.
static void tellSize(uint32_t code) {
    uint64_t packet = PACKETS + 2 * 0x24;
    changeRegister(PACKET_CONFIG, 1u << 2, 0);
    if (!waitFor(PACKET_STATUS, 1u << 2, 0, 100)) note("the size's packet did not stop\n");
    uint32_t first = readRegister(packet + 4), second = readRegister(packet + 8);
    uint32_t sum = (first + (second & 255) - code) & 255;
    writeRegister(packet + 4, (first & ~255u) | sum);
    writeRegister(packet + 8, (second & ~255u) | code);
    changeRegister(PACKET_CONFIG, 0, 1u << 2);
}

static void show(const Mode *mode, uint32_t picture, uint32_t bytesPerRow) {
    // Stop: the valve after a whole frame, then what is before and behind it. The video's enable bit must stay set, or the computer hangs.
    changeRegister(VALVE + 0x04, 1, 0);
    sleepMilliseconds(30);
    changeRegister(VIDEO_CONTROL, 0, 1u << 23);
    changeRegister(VIDEO_CONTROL, 0, 1u << 18);
    waitMicroseconds(1000);
    changeRegister(VALVE, 1, 0);
    changeRegister(VALVE, 0, 2);
    changeRegister(SCANOUT_CONTROL, 0, 1u << 30);
    changeRegister(SCANOUT_CONTROL, 1u << 31, 0);
    resetPhy();

    uint64_t element = SCANOUT + 0x4000 + list * 4;
    writeRegister(element + 0x0c, (mode->height - 1) << 16 | (mode->width - 1));
    writeRegister(element + 0x10, 0xc0c0c0c0);
    writeRegister(element + 0x18, picture);
    writeRegister(element + 0x1c, bytesPerRow);
    writeRegister(SCANOUT_LIST, list);
    writeRegister(SCANOUT_CONTROL, 1u << 30);
    writeRegister(SCANOUT_CONTROL, 1u << 31 | (mode->width - 1) << 16 | (mode->height - 1));

    startPhy(mode->clock);
    changeRegister(HDMI + 0xe8, 0, 1u << 15 | 1u << 5);
    writeRegister(HDMI + 0xec, mode->front << 16 | (mode->verticalLow ? 0 : 1u << 15) | (mode->horizontalLow ? 0 : 1u << 14) | mode->width);
    writeRegister(HDMI + 0xf0, mode->back << 16 | mode->sync);
    uint32_t vertical = mode->pulse << 24 | mode->above << 16 | mode->height;
    writeRegister(HDMI + 0xf4, vertical);
    writeRegister(HDMI + 0x100, vertical);
    writeRegister(HDMI + 0xf8, mode->below);
    writeRegister(HDMI + 0x104, mode->below);
    writeRegister(DVP + 0xbc, 0);

    // The firmware has the valve pass two pixels at a time.
    writeRegister(VALVE + 0x0c, (mode->back / 2) << 16 | mode->sync / 2);
    writeRegister(VALVE + 0x10, (mode->front / 2) << 16 | mode->width / 2);
    writeRegister(VALVE + 0x14, mode->below << 16 | mode->pulse);
    writeRegister(VALVE + 0x18, mode->above << 16 | mode->height);
    writeRegister(VALVE, (valveControl & ~1u) | 2);
    changeRegister(VALVE, 0, 1);
    writeRegister(FIFO, 1);
    changeRegister(VALVE + 0x04, 0, 1);

    uint32_t control = 1u << 31 | 1u << 16 | (mode->verticalLow ? 1u << 28 : 0) | (mode->horizontalLow ? 1u << 27 : 0);
    writeRegister(VIDEO_CONTROL, control | 1u << 23 | 1u << 18);
    writeRegister(VIDEO_CONTROL, control);
    if (!waitFor(HDMI + 0xe8, 2, 2, 1000)) note("HDMI did not become active\n");
    tellSize(mode->code);

    uint32_t drift = readRegister(FIFO) & 0xefff;
    for (uint32_t turn = 0; turn < 2; turn++) {
        writeRegister(FIFO, drift & ~(1u << 6));
        writeRegister(FIFO, drift | 1u << 6);
        waitMicroseconds(1000);
    }
    if (!waitFor(FIFO, 1u << 14, 1u << 14, 5)) note("the FIFO did not settle\n");
}

static void measure(const char *when) {
    uint32_t clock[2] = { 9, 0 }, before = readRegister(FRAME_COUNT);
    uint64_t start = uptimeMicroseconds();
    sleepMilliseconds(2000);
    uint32_t frames = readRegister(FRAME_COUNT) - before;
    uint64_t passed = uptimeMicroseconds() - start;
    int status = askFirmware(0x00030047, clock, 2);
    note("%s: scanout %x status %x, valve %x stat %x, video %x, scheduler %x fifo %x\n", when, readRegister(SCANOUT_CONTROL), readRegister(SCANOUT_STATUS),
         readRegister(VALVE), readRegister(VALVE + 0x2c), readRegister(VIDEO_CONTROL), readRegister(HDMI + 0xe8), readRegister(FIFO));
    note("  %u frames in %u us, pixel clock measured %u Hz (status %d), errors %x, monitor connected %u\n", frames, (uint32_t)passed, clock[1], status, readRegister(SCANOUT + 0x2c), readRegister(HDMI + 0x1c8) & 1);
    note("  size detected at the transmitter:");
    for (uint32_t at = 0x148; at < 0x174; at += 4) note(" %x", readRegister(HDMI + at));
    note("\n");
}

// What is on the glass now, unscaled in the middle of a larger one with a white line around its edge.
static void drawPicture(const Mode *mode) {
    const volatile uint32_t *from = deviceMemory(oldPicture);
    uint32_t *to = (uint32_t *)buffer, left = (mode->width - 1920) / 2, top = (mode->height - 1080) / 2;
    for (uint32_t y = 0; y < mode->height; y++) {
        for (uint32_t x = 0; x < mode->width; x++) {
            uint32_t color = 0x204060;
            if (y < 4 || x < 4 || y >= mode->height - 4 || x >= mode->width - 4) color = 0xffffff;
            if (y >= top && y < top + 1080 && x >= left && x < left + 1920) color = from[(y - top) * (oldRow / 4) + x - left];
            to[y * mode->width + x] = color;
        }
        if (y % 64 == 63) sleepMilliseconds(10);
    }
    settleMemory(buffer, bufferSize);
}

static void change(void *context) {
    (void)context;
    const Mode *mode = wanted;
    used = 0;
    if (mode == &mode1080) show(mode, oldPicture, oldRow);
    else {
        drawPicture(mode);
        show(mode, (uint32_t)physicalAddress(buffer), mode->width * 4);
    }
    measure("changed");
    sleepMilliseconds(18000);
    if (mode != &mode1080) show(&mode1080, oldPicture, oldRow);
    measure("back");
    note("done\n");
    isBusy = 0;
}

static int writeMode(void *context, DeviceRequest *request) {
    (void)context;
    if (isBusy) return -X51ErrorBusy;
    if (isWord(request, "1440")) wanted = &mode1440; else if (isWord(request, "1080")) wanted = &mode1080; else return -X51ErrorInvalid;
    isBusy = 1;
    int status = startTask("hdmimode", change, NULL);
    if (status < 0) { isBusy = 0; return status; }
    return (int)request->byteCount;
}
static int readReport(void *context, DeviceRequest *request) { (void)context; return answerText(request, report); }
static const DeviceCalls calls = { .read = readReport, .write = writeMode };

int startDriver(void) {
    uint32_t version;
    if (!isBoard("Raspberry Pi 5") || !tryRegister(SCANOUT, &version) || (version & 255) != 0x53) return -X51ErrorNotSupported;
    // Only from the state the firmware leaves: one opaque picture of 1920 x 1080, two pixels at a time.
    list = readRegister(SCANOUT_LIST) & 0xfff;
    uint64_t element = SCANOUT + 0x4000 + list * 4;
    if (readRegister(SCANOUT_CONTROL) != 0x877f0437 || readRegister(element + 0x0c) != 0x0437077f || readRegister(VALVE + 0x10) != 0x002c03c0) return -X51ErrorNotSupported;
    valveControl = readRegister(VALVE);
    oldPicture = readRegister(element + 0x18);
    oldRow = readRegister(element + 0x1c);
    bufferSize = mode1440.width * mode1440.height * 4;
    buffer = allocateLarge(bufferSize);
    if (!buffer) return -X51ErrorOutOfMemory;
    if (physicalAddress(buffer) + bufferSize > 0x100000000ull) { release(buffer, bufferSize); return -X51ErrorOutOfMemory; }
    int status = publishDevice("hdmimode", 0600, &calls, NULL);
    if (status < 0) release(buffer, bufferSize);
    return status;
}
int stopDriver(void) {
    if (isBusy) return -X51ErrorBusy;
    release(buffer, bufferSize);
    return 0;
}
