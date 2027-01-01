// Settings of the whole system, and the backdrops one of them chooses between.
#include <fcntl.h>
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
    systemSettings.dockEdge = settingNumber("dockEdge", DockAtBottom, DockAtBottom, DockAtTop);
    systemSettings.dockOpacity = settingNumber("dockOpacity", 100, 0, 100);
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
