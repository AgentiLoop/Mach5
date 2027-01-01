// The HDMI monitor, once the desktop runs. Monitor.c, or what started X51, has switched it on and let its firmware sleep. This
// wakes the firmware again and stays with it, for the sound that a monitor or a television plays; and one that is unplugged and
// comes back has its picture again.
#define FIRMWARE                0x231C00000
#define FIRMWARE_TRANSLATION    0x23130C000
#define SEEN_BY_FIRMWARE        0xF00000000ull          // it has all of this memory from here on
#define DISPLAY_NAME            "HDMI"
#define OWN_SOUND               hdmiSound
#include "DisplaySound.h"

#define LOOK_MILLISECONDS       1000u

static int isPluggedIn(void) {
    uint32_t told[3];
    if (!askDisplay(AskMonitor, NULL, 0, PATIENCE_MILLISECONDS)) return 0;
    memcpy(told, displaySaid(), sizeof told);
    return (told[0] & 0xFF) && told[1] && told[2];
}
// As it was: the same size, and the picture's memory where iBoot shows it.
static int showAgain(void) {
    const uint8_t on = 1;
    uint32_t width = (uint32_t)bootArguments.glassWidth, height = (uint32_t)bootArguments.glassHeight, bytesPerRow = (uint32_t)bootArguments.glassBytesPerRow;
    uint64_t room, seen = findGlassSeen(bootArguments.glassAddress, &room);
    Mode mode;
    if (room < (uint64_t)bytesPerRow * height) return 0;
    if (!askDisplay(AskPower, &on, 1, 5000)) return 0;
    listenFor(100);
    if (!chooseMode(&mode, width, height) || !mode.size.isUsable || !mode.color.isUsable) return 0;
    if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) { listenFor(500); if (!askDisplay(AskMode, &mode, sizeof mode, 5000)) return 0; }
    return showSurface(seen, width, height, bytesPerRow);
}

static void runFirstMonitor(void) {
    static Talk *const all[] = { &display, &sound };
    int isThere = 0;
    if (!openTable(FIRMWARE_TRANSLATION, ownTable, 0)) fail("it is not known how its firmware sees memory");
    else if (startFirmware()) openTalks(all, sizeof all / sizeof *all);
    for (uint32_t since = LOOK_MILLISECONDS; !trouble; since += 10) {
        if (since >= LOOK_MILLISECONDS) {
            since = 0;
            int isNow = isPluggedIn();
            if (isNow != isThere) kernelPrint("HDMI: %s\n", !isNow ? "unplugged" : showAgain() ? "the monitor is on" : "the monitor does not show the picture");
            isThere = isNow;
        }
        tendSound();
        listenFor(10);
    }
    kernelPrint("HDMI: %s\n", trouble);
    hdmiSound.isThere = 0;
    endKernelProcess();
}
void startFirstMonitor(void) { startKernelProcess("monitor 1", runFirstMonitor); }
