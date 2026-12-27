// Read-only Pi 5 HDMI timing snapshot; deliberately not an automatically loaded driver.
// Build with X51's cc -driver hdmitiming.c, load it, read /dev/hdmitiming, then remove it.
// Hardware facts: raspberrypi/linux rpi-6.12.y, vc4_hdmi.c (VC5 timing fields),
// vc4_hdmi_regs.h (vc6 register offsets), vc4_regs.h (vertical back porch),
// and bcm2712.dtsi (register regions and soc address translation).
// No clock, reset, timing, framebuffer, or DDC registers are written.
#include "Driver.h"

static char report[4096];
static uint32_t reportLength;
#define note(...) (reportLength += formatText(report + reportLength, sizeof report - reportLength, __VA_ARGS__))

static void readTiming(uint32_t port) {
    uint64_t core = port ? 0x107c706400ull : 0x107c701400ull;
    uint64_t video = 0x107c720044ull + port * 4;
    uint32_t control, horizontalA, horizontalB, verticalA, verticalB, otherA, otherB, misc, scheduler;
    note("HDMI %u\n", port);
    if (!tryRegister(video, &control)) { note("video control inaccessible\n"); return; }
    note("VID_CTL %x\n", control);
    if (!(control & 0x80000000u)) { note("video disabled; timing registers left unread\n"); return; }
    if (!tryRegister(core + 0xec, &horizontalA) || !tryRegister(core + 0xf0, &horizontalB) ||
        !tryRegister(core + 0xf4, &verticalA) || !tryRegister(core + 0xf8, &verticalB) ||
        !tryRegister(core + 0x100, &otherA) || !tryRegister(core + 0x104, &otherB) ||
        !tryRegister(core + 0x114, &misc) || !tryRegister(core + 0xe8, &scheduler)) {
        note("timing registers inaccessible\n"); return;
    }
    note("HORZA %x HORZB %x VERTA0 %x VERTB0 %x\n", horizontalA, horizontalB, verticalA, verticalB);
    note("VERTA1 %x VERTB1 %x MISC %x SCHEDULER %x\n", otherA, otherB, misc, scheduler);
    uint32_t repeat = (misc & 15) + 1;
    uint32_t horizontal = horizontalA & 0x3fff, front = (horizontalA >> 16) & 0x1fff;
    uint32_t sync = horizontalB & 0x7ff, back = (horizontalB >> 16) & 0x7ff;
    uint32_t vertical = verticalA & 0x1fff, above = (verticalA >> 16) & 0x7f;
    uint32_t pulse = (verticalA >> 24) & 31, below = verticalB & 0x1ff;
    note("horizontal samples: active %u front %u sync %u back %u total %u; repetition %u\n",
         horizontal, front, sync, back, horizontal + front + sync + back, repeat);
    note("field 0 lines: active %u front %u sync %u back %u total %u\n",
         vertical, above, pulse, below, vertical + above + pulse + below);
    note("sync polarity: H%s V%s\n", horizontalA & 0x4000 ? "+" : "-", horizontalA & 0x8000 ? "+" : "-");
    if (verticalA != otherA || verticalB != otherB || ((verticalB | otherB) & 0x3fff0000u)) {
        note("unequal or offset fields; no full-frame size inferred\n");
    } else if (!horizontal || !vertical || horizontal % repeat) {
        note("invalid active dimensions; no size inferred\n");
    } else {
        note("programmed active size per field: %u x %u (equal fields)\n", horizontal / repeat, vertical);
    }
    note("Refresh rate and receiver lock are not measured by this snapshot.\n");
}

static int readReport(void *context, DeviceRequest *request) {
    (void)context;
    return answerText(request, report);
}
static const DeviceCalls calls = { .read = readReport };
int startDriver(void) {
    if (!isBoard("Raspberry Pi 5")) return -1;
    reportLength = 0;
    readTiming(0);
    readTiming(1);
    return publishDevice("hdmitiming", 0400, &calls, NULL);
}
int stopDriver(void) { return 0; }
