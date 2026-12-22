// Launcher: a button for every program in /Apps.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Toolkit.h"

#define APP_LIMIT 16
#define APP_DIRECTORY "/Apps"
#define BUTTON_WIDTH 112
#define BUTTON_HEIGHT 34
#define GAP 8

static char names[APP_LIMIT][32];
static int nameCount;

static void drawPanel(Window *window) { fill(&window->surface, 0, 0, window->width, window->height, COLOR_PAPER); }

static void launch(Window *window, Button *button) {
    char path[64];
    snprintf(path, sizeof path, APP_DIRECTORY "/%s", names[button->tag]);
    int status = launchProgram(path);
    if (status < 0) fprintf(stderr, "Launcher: %s: %s\n", path, strerror(-status));
}

static void restartMachine(MenuItem *item) { x51SwitchPower(X51PowerRestart); }
static void switchOff(MenuItem *item) { x51SwitchPower(X51PowerOff); }

static int compareNames(const void *left, const void *right) { return strcmp(left, right); }

int main(void) {
    struct X51DisplayInformation display;
    startApplication();
    DIR *directory = opendir(APP_DIRECTORY);
    struct dirent *entry;
    while (directory && nameCount < APP_LIMIT && (entry = readdir(directory))) {
        if (entry->d_type != X51KindFile || strcmp(entry->d_name, "Launcher") == 0 || strlen(entry->d_name) >= sizeof names[0]) continue;
        strlcpy(names[nameCount++], entry->d_name, sizeof names[0]);
    }
    if (directory) closedir(directory);
    if (nameCount) qsort(names, (size_t)nameCount, sizeof names[0], compareNames);
    x51ControlDisplay(X51DisplayGetInformation, (uint32_t)&display);
    int width = BUTTON_WIDTH + 2 * GAP, height = GAP + (nameCount ? nameCount : 1) * (BUTTON_HEIGHT + GAP);
    Window *window = createWindow("Apps", width, height, WindowStyleStays);
    window->x = (int)display.width - width;
    window->y = 0;
    window->draw = drawPanel;
    for (int index = 0; index < nameCount; index++) addButton(window, GAP, GAP + index * (BUTTON_HEIGHT + GAP), BUTTON_WIDTH, BUTTON_HEIGHT, names[index], launch)->tag = index;
    Menu *menu = createMainMenu("Apps", "Starts the programs in /Apps."), *machine = addSubmenu(menu, "Machine");
    addMenuItem(machine, "Restart", 0, restartMachine);
    addMenuItem(machine, "Switch Off", 0, switchOff);
    showMainMenu(menu);
    runApplication();
    return 0;
}
