// VCS: original Atari 2600 prototype for X51. VCS [ROM], or VCS -c ROM FRAMES.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Toolkit.h"
#include "../VCS/VCS.h"

static VCS machine;
static Window *window;
static int isLoaded, isPaused;
static char cartridgePath[X51_LONGEST_PATH];
static uint32_t palette[256];
static uint64_t dueTime;

static uint64_t now(void) {
    struct X51Clock clock; x51ReadUptime(&clock);
    return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds;
}

// Deliberately approximate colors, not a palette copied from another emulator.
static void makePalette(void) {
    static const uint32_t hues[16] = { 0xFFFFFF,0xD8C040,0xE0A030,0xE07830,0xDC4848,0xC84080,0x9848C0,0x6850D0,
        0x4058D0,0x387CB8,0x389CA0,0x40A870,0x68A848,0x88A838,0xB0A838,0xC89040 };
    for (unsigned code = 0; code < 256; code++) {
        uint32_t hue = hues[code >> 4]; unsigned light = (code & 14) * 15 + 30;
        unsigned red = (hue >> 16) * light / 240, green = ((hue >> 8) & 255) * light / 240, blue = (hue & 255) * light / 240;
        if (!(code >> 4)) red = green = blue = (code & 14) * 255 / 14;
        palette[code] = bigEndian(0xFF000000u | red << 16 | green << 8 | blue);
    }
}

static int loadCartridge(const char *path) {
    uint8_t bytes[4097];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    size_t size = fread(bytes, 1, sizeof bytes, file);
    int good = !ferror(file) && (size == 2048 || size == 4096);
    fclose(file);
    if (!good || !vcsLoad(&machine, bytes, size)) return 0;
    isLoaded = 1; isPaused = 0; dueTime = now();
    strlcpy(cartridgePath, path, sizeof cartridgePath);
    if (window) { window->page = 2; retitleWindow(window, "VCS"); rememberWindow(window, cartridgePath); redrawWindow(window); }
    return 1;
}

static void chooseCartridge(const char *path) {
    if (path && *path && !loadCartridge(path)) showNotice("VCS", "Cannot read this cartridge. This prototype accepts only flat 2048-byte or 4096-byte ROM files.");
}
static void openCartridge(MenuItem *item) {
    askForText("Open cartridge", "Path of a 2 KB or 4 KB ROM in X51 (or drop a file on VCS).", cartridgePath[0] ? cartridgePath : "/System/VCS/", "Open", chooseCartridge);
}
static void playBundled(Window *shown, Button *button) {
    chooseCartridge(button->tag ? "/System/VCS/LaneDodge.bin" : "/System/VCS/LaneCatch.bin");
}
static void showGames(MenuItem *item) {
    isLoaded = 0; isPaused = 0; window->page = 1;
    machine.stopped = 0; cartridgePath[0] = 0;
    rememberWindow(window, ""); redrawWindow(window);
}
static void restart(MenuItem *item) { if (isLoaded) { vcsReset(&machine); isPaused = 0; dueTime = now(); redrawWindow(window); } }
static void pauseGame(MenuItem *item) { isPaused = !isPaused; dueTime = now(); redrawWindow(window); }
static void dropped(Window *shown, int x, int y, const char *payload) {
    char path[X51_LONGEST_PATH]; int left, top;
    if (nextCarried(payload, &left, &top, path)) chooseCartridge(path);
}
static void releaseControls(Window *shown) {
    if (shown->isFocused) return;
    machine.joystick = machine.switches = 255; machine.triggers[0] = 128;
}
static void key(uint32_t usage, int pressed) {
    unsigned direction = usage == 0x52 ? 16 : usage == 0x51 ? 32 : usage == 0x50 ? 64 : usage == 0x4F ? 128 : 0;
    if (pressed) machine.joystick &= ~direction; else machine.joystick |= direction;
    if (usage == 0x2C) machine.triggers[0] = pressed ? 0 : 128;
    unsigned console = usage == 0x1E ? 1 : usage == 0x1F ? 2 : 0;
    if (pressed) machine.switches &= ~console; else machine.switches |= console;
}
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) { key(usage, 1); }
static void keyReleased(Window *shown, uint32_t usage) { key(usage, 0); }

static void advance(void) {
    if (!isLoaded || isPaused || machine.stopped) return;
    uint64_t time = now();
    if (time < dueTime) return;
    // At most two frames per visit: the event loop must remain responsive to a slow cartridge.
    for (int frame = 0; frame < 2 && dueTime <= time; frame++) {
        if (!vcsRunFrame(&machine)) break;
        dueTime += 16667;
    }
    if (dueTime < time) dueTime = time + 16667;
    redrawWindow(window);
}

static void draw(Window *shown) {
    const Surface *surface = &shown->surface;
    fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    if (!isLoaded) {
        drawText(&boldFont, surface, 20, 24, "VCS - Atari 2600 prototype", COLOR_INK);
        drawText(&smallFont, surface, 20, 64, "Choose a bundled game:", COLOR_INK);
        drawText(&smallFont, surface, 20, 150, "Catch falling blocks, or dodge them. Tap Left / Right.", COLOR_INK);
        drawText(&smallFont, surface, 20, 180, "Space restarts. Green: success. Red: miss.", COLOR_INK_QUIET);
        drawText(&smallFont, surface, 20, 230, "Two original, silent CC0 test games.", COLOR_INK_QUIET);
        drawText(&smallFont, surface, 20, 260, "Command-O or drop: open another flat 2 KB / 4 KB ROM.", COLOR_INK_QUIET);
        drawText(&smallFont, surface, 20, 290, "Early NTSC video; sound is not implemented yet.", COLOR_INK_QUIET);
    } else {
        finishDrawing();
        int scale = surface->scale, width = shown->width * scale, available = (shown->height - 48) * scale;
        int factor = width / (VCSWidth * 2);
        if (factor > available / VCSHeight) factor = available / VCSHeight;
        if (factor > 0) {
            int left = (width - VCSWidth * 2 * factor) / 2, top = (available - VCSHeight * factor) / 2;
            for (int y = 0; y < VCSHeight * factor; y++) {
                uint32_t *row = (uint32_t *)((uint8_t *)surface->memory + (size_t)(top + y) * surface->bytesPerRow) + left;
                for (int x = 0; x < VCSWidth * 2 * factor; x++) row[x] = palette[machine.picture[(y / factor) * VCSWidth + x / (2 * factor)]];
            }
        }
    }
    char status[128];
    if (machine.stopped) snprintf(status, sizeof status, "Unsupported opcode $%02X at $%04X - cartridge stopped", machine.stoppedOpcode, machine.stoppedAt);
    else strlcpy(status, isPaused ? "Paused - Command-P resumes" : "Arrows: joystick   Space: fire   1: reset switch   2: select", sizeof status);
    drawText(&smallFont, surface, 12, shown->height - 42, status, COLOR_INK);
    drawText(&smallFont, surface, 12, shown->height - 22, "Cmd-G: games   Cmd-O: open   Cmd-P: pause   Cmd-R: restart", COLOR_INK_QUIET);
}

int main(int count, char **arguments) {
    if (count > 1 && strcmp(arguments[1], "-c") == 0) {
        if (count != 4) { fprintf(stderr, "usage: VCS -c ROM FRAMES\n"); return 2; }
        char *end; long frames = strtol(arguments[3], &end, 10);
        if (*end || frames < 1 || frames > 36000) { fprintf(stderr, "VCS: frames must be 1..36000\n"); return 2; }
        if (!loadCartridge(arguments[2])) { fprintf(stderr, "VCS: expected a readable flat 2 KB or 4 KB cartridge\n"); return 1; }
        for (long frame = 0; frame < frames; frame++) if (!vcsRunFrame(&machine)) {
            fprintf(stderr, "VCS: unsupported opcode $%02X at $%04X\n", machine.stoppedOpcode, machine.stoppedAt); return 1;
        }
        uint32_t checksum = 2166136261u;
        for (size_t byte = 0; byte < sizeof machine.picture; byte++) checksum = (checksum ^ machine.picture[byte]) * 16777619u;
        printf("VCS: %ld frame steps, %u VSYNC, picture %08x\n", frames, machine.frames, (unsigned)checksum);
        return 0;
    }
    if (count > 2) { fprintf(stderr, "usage: VCS [ROM] | VCS -c ROM FRAMES\n"); return 2; }
    startApplication("VCS"); makePalette();
    window = createWindow("VCS", 640, 432, 0);
    window->smallestWidth = 640; window->smallestHeight = 432;
    window->draw = draw; window->keyPressed = keyPressed; window->keyReleased = keyReleased;
    window->focusChanged = releaseControls; window->dropped = dropped;
    window->page = 1;
    addButton(window, 20, 100, 200, 36, "Play Lane Catch", playBundled)->page = 1;
    Button *dodge = addButton(window, 240, 100, 200, 36, "Play Lane Dodge", playBundled);
    dodge->page = 1; dodge->tag = 1;
    rememberWindow(window, "");
    Menu *menu = createMainMenu("VCS", "An original Atari 2600 prototype. No GPL emulator code. NTSC, 2 KB / 4 KB ROMs; no sound yet.");
    addMenuItem(menu, "Games", 'g', showGames);
    addMenuItem(menu, "Open cartridge...", 'o', openCartridge);
    addMenuItem(menu, "Pause / Resume", 'p', pauseGame);
    addMenuItem(menu, "Power cycle", 'r', restart);
    addMenuItem(menu, "Quit", 'q', quitProgram); showMainMenu(menu);
    if (count == 2) chooseCartridge(arguments[1]);
    repeatEvery(8, advance); runApplication(); return 0;
}
