// Settings of the whole system, and the backdrops one of them chooses between.
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Toolkit.h"

#define OWNER "System"

SystemSettings systemSettings;

static int settingNumber(const char *name, int usual, int least, int most) {
    char text[16];
    if (loadSetting(OWNER, name, text, sizeof text) <= 0) return usual;
    int number = atoi(text);
    return number < least || number > most ? usual : number;
}

void loadSystemSettings(void) {
    systemSettings.backdrop = settingNumber("backdrop", 0, 0, BACKDROP_COUNT - 1);
    systemSettings.snapReach = settingNumber("snapReach", 14, 0, 60);
    systemSettings.hasLargeText = settingNumber("hasLargeText", 0, 0, 1);
    systemSettings.iconTextSize = settingNumber("iconTextSize", 0, -1, 2);
    systemSettings.iconNameWidth = settingNumber("iconNameWidth", 2, 0, 3);
    systemSettings.hasMovement = settingNumber("hasMovement", 1, 0, 1);
    systemSettings.dockOrder = settingNumber("dockOrder", settingNumber("dockIsByName", DockByUse, DockByUse, DockByName), DockByUse, DockByYou); // the older name knew two
    systemSettings.dockIconSize = settingNumber("dockIconSize", DOCK_USUAL_ICON, DOCK_SMALLEST_ICON, DOCK_LARGEST_ICON);
    systemSettings.dockHides = settingNumber("dockHides", 0, 0, 1);
    systemSettings.dockEdge = settingNumber("dockEdge", DockAtRight, DockAtBottom, DockAtTop);
    systemSettings.dockOpacity = settingNumber("dockOpacity", 100, 0, 100);
    systemSettings.fileDockEdge = settingNumber("fileDockEdge", DockAtBottom, DockAtBottom, DockAtTop);
    systemSettings.dockStart = settingNumber("dockStart", 0, 0, WINDOW_LARGEST);
    systemSettings.dockEnd = settingNumber("dockEnd", WINDOW_LARGEST, 0, WINDOW_LARGEST);      // not yet known: all of it
    systemSettings.fileDockLength = settingNumber("fileDockLength", 0, 0, WINDOW_LARGEST);
    systemSettings.displays = settingNumber("displays", DisplaysSecondAtRight, DisplaysMirrored, DisplaysSecondAtLeft);
    systemSettings.mainDisplay = settingNumber("mainDisplay", 0, 0, 1);
    systemSettings.brightness = settingNumber("brightness", -1, 0, 100);
    systemSettings.remembersDesktop = settingNumber("remembersDesktop", 1, 0, 1);
    systemSettings.volume = settingNumber("volume", 100, 0, 100);
    systemSettings.soundOutput = settingNumber("soundOutput", SoundAtThunderbolt, SoundAtComputer, SoundAtThunderbolt);      // without such a display the kernel takes the computer
    systemSettings.beep = settingNumber("beep", 0, 0, BEEP_COUNT - 1);
    systemSettings.hasBeeps = settingNumber("hasBeeps", 1, 0, 1);
    systemSettings.hasLinkSounds = settingNumber("hasLinkSounds", 1, 0, 1);
    systemSettings.hasMinimizeSounds = settingNumber("hasMinimizeSounds", 1, 0, 1);
    systemSettings.hasShadeSounds = settingNumber("hasShadeSounds", 1, 0, 1);
    if (loadSetting(OWNER, "startPrograms", systemSettings.startPrograms, sizeof systemSettings.startPrograms) < 0) {
        strcpy(systemSettings.startPrograms, "Monitor Clock Terminal");
    }
}

void changeSystemSetting(const char *name, const char *value) {
    saveSetting(OWNER, name, value);
    tellServer(WindowSettingsChanged, "");
}

// Computers with only one place for sound have no such device.
#define OUTPUTS "/dev/soundoutputs"
static const char *const outputNames[SOUND_OUTPUT_COUNT] = { "Computer", "HDMI", "Thunderbolt" };
unsigned readSoundOutputs(void) {
    char text[128];
    unsigned outputs = 0;
    int file = open(OUTPUTS, O_RDONLY | O_CLOEXEC);
    if (file < 0) return 0;
    ssize_t length = read(file, text, sizeof text - 1);
    close(file);
    text[length > 0 ? length : 0] = 0;
    for (char *line = text, *end; (end = strchr(line, '\n')); line = end + 1) {
        *end = 0;
        for (int output = 0; output < SOUND_OUTPUT_COUNT; output++) if (!strcmp(line + (*line == '*'), outputNames[output])) outputs |= 1u << output;
    }
    return outputs;
}
void takeSoundOutput(void) {
    int file = open(OUTPUTS, O_WRONLY | O_CLOEXEC);
    if (file < 0) return;
    write(file, outputNames[systemSettings.soundOutput], strlen(outputNames[systemSettings.soundOutput]));
    close(file);
}

const char *beepName(int beep) {
    static const char *const names[BEEP_COUNT] = { "Ping", "Pop", "Frog", "Funk", "Tink", "Basso" };
    return names[beep];
}

static const struct { const char *name; uint32_t top, bottom; } backdrops[BACKDROP_COUNT] = {
    { "Harbour", 0xFF1C5D78, 0xFF2B2350 }, { "Ember", 0xFF8A4432, 0xFF2A1636 }, { "Moss", 0xFF2F6B4F, 0xFF12302F },
    { "Slate", 0xFF4A5666, 0xFF1D232D }, { "Dune", 0xFF9A7B4F, 0xFF4A3550 }, { "Night", 0xFF161F35, 0xFF05070C }
};

const char *backdropName(int backdrop) { return backdrops[backdrop].name; }

void drawBackdrop(const Surface *surface, int backdrop) {
    int width = surface->width, height = surface->height;
    struct X51DrawCommand *gradient = drawGradient(surface, 0, 0, width, height, backdrops[backdrop].top, backdrops[backdrop].bottom);
    // A light rising from below the edge.
    gradient->sourceX = (int16_t)(width * 7 / 8);
    gradient->sourceY = (int16_t)height;
    gradient->sourceWidth = (int16_t)(width * 5 / 8);
    gradient->opacity = 54;
}

// MARK: - What both docks are drawn with

// The shelf is two colors, one over the other. At a lower opacity both together have to be as much clearer.
static uint32_t faded(uint32_t color, double portion) {
    uint32_t result = 0;
    for (int shift = 0; shift < 32; shift += 8) result |= (uint32_t)((color >> shift & 255) * portion + 0.5) << shift;
    return result;
}

// Makes the place of the shelf empty, round corners and all: a clear one would show its own shadow.
static void clearUnder(const Surface *surface, Rectangle frame, int corner) {
    fill(surface, frame.x, frame.y + corner, frame.width, frame.height - 2 * corner, 0);
    for (int row = 0; row < corner; row++) {
        int inset = (int)(corner - sqrt((double)corner * corner - (corner - row - 0.5) * (corner - row - 0.5)) + 0.5);
        fill(surface, frame.x + inset, frame.y + row, frame.width - 2 * inset, 1, 0);
        fill(surface, frame.x + inset, frame.y + frame.height - 1 - row, frame.width - 2 * inset, 1, 0);
    }
}

void drawDockShelf(const Surface *surface, Rectangle frame, Rectangle around, int corner) {
    const double opacity = systemSettings.dockOpacity / 100.0, upper = 0xB4 / 255.0;
    struct X51DrawCommand *shadow = addCommand(X51DrawShadow, surface, around.x, around.y, around.width, around.height);
    shadow->firstColor = 0xFF000000;
    shadow->opacity = (uint32_t)(100 * opacity);    // under WINDOW_SOLID: the pointer goes through it
    shadow->cornerRadius = 40;
    if (opacity < 1) clearUnder(surface, frame, corner);
    fill(surface, frame.x, frame.y, frame.width, frame.height, faded(0xE0101722, opacity * (1 - upper) / (1 - upper * opacity)))->cornerRadius = (uint32_t)corner;
    drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, faded(0xB44A5A74, opacity), faded(0xB4182230, opacity))->cornerRadius = (uint32_t)corner - 1;
}

int dockMenuWidth(const char *const *titles, int count) {
    int width = 0;
    for (int row = 0; row < count; row++) if (textWidth(&smallFont, titles[row]) + 32 > width) width = textWidth(&smallFont, titles[row]) + 32;
    return width;
}

void drawDockMenu(const Surface *surface, Rectangle frame, const char *const *titles, int count, int litRow) {
    fill(surface, frame.x - 1, frame.y - 1, frame.width + 2, frame.height + 2, COLOR_EDGE)->cornerRadius = 8;
    drawGradient(surface, frame.x, frame.y, frame.width, frame.height, 0xFF34425A, 0xFF2B374B)->cornerRadius = 7;
    for (int row = 0; row < count; row++) {
        int top = frame.y + row * DOCK_MENU_ROW;
        if (row == litRow) drawGradient(surface, frame.x, top, frame.width, DOCK_MENU_ROW, 0xFF5590D0, 0xFF32639C)->cornerRadius = 7;
        drawText(&smallFont, surface, frame.x + 16, top + (DOCK_MENU_ROW - smallFont.cellHeight) / 2, titles[row], row == litRow ? 0xFFFFFFFF : COLOR_INK);
    }
}
