// Settings of the whole system, and the backdrops one of them chooses between.
#include <stdlib.h>
#include <string.h>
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
    systemSettings.iconTextSize = settingNumber("iconTextSize", 0, 0, 2);
    systemSettings.hasMovement = settingNumber("hasMovement", 1, 0, 1);
    systemSettings.dockIsByName = settingNumber("dockIsByName", 0, 0, 1);
    if (loadSetting(OWNER, "startPrograms", systemSettings.startPrograms, sizeof systemSettings.startPrograms) < 0) {
        strcpy(systemSettings.startPrograms, "Monitor Clock Terminal");
    }
}

void changeSystemSetting(const char *name, const char *value) {
    saveSetting(OWNER, name, value);
    tellServer(WindowSettingsChanged, "");
}

static const struct { const char *name; uint32_t top, bottom; } backdrops[BACKDROP_COUNT] = {
    { "Harbour", 0xFF1C5D78, 0xFF2B2350 }, { "Ember", 0xFF8A4432, 0xFF2A1636 }, { "Moss", 0xFF2F6B4F, 0xFF12302F },
    { "Slate", 0xFF4A5666, 0xFF1D232D }, { "Dune", 0xFF9A7B4F, 0xFF4A3550 }, { "Night", 0xFF161F35, 0xFF05070C }
};

const char *backdropName(int backdrop) { return backdrops[backdrop].name; }

void drawBackdrop(const Surface *surface, int backdrop) {
    int width = surface->width, height = surface->height;
    drawGradient(surface, 0, 0, width, height, backdrops[backdrop].top, backdrops[backdrop].bottom);
    // Rings of light rising from below the edge.
    for (int part = 1500; part >= 500; part -= 200) {
        int size = part * width / 1280;
        struct X51DrawCommand *disc = fill(surface, width - size * 2 / 3, height - size / 2, size, size, 0xFFFFFFFF);
        disc->opacity = 9;
        disc->cornerRadius = (uint32_t)size / 2;
    }
}
