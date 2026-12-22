// Settings: how the desktop looks and behaves. Every change is kept and takes effect at once.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Toolkit.h"

#define MARGIN 20
#define SWATCH_WIDTH 70
#define SWATCH_HEIGHT 44
#define SWATCH_SPACING 78
#define SWATCH_TOP 36
#define APP_LIMIT 12

static Window *window;
static Surface swatches[BACKDROP_COUNT];
static Button *snapButtons[3], *orderButtons[2], *largeText, *movement, *startSwitches[APP_LIMIT];
static const int snapReaches[] = { 0, 14, 32 };
static int startCount, screenTop, bottom;

#define TRIAL_MILLISECONDS 15000
static struct X51DisplaySizes sizes;
static Button *sizeButtons[X51_DISPLAY_SIZE_LIMIT];
typedef struct { int width, height; } DisplaySize;
static DisplaySize shownSize, sizeBefore, triedSize;
static enum { TrialNone, TrialRequested, TrialAsking } trialState;
static uint32_t trialEnd;
static struct X51SystemInformation machine;
static struct X51VolumeInformation volume;

static void changeNumber(const char *name, int number) {
    char text[16];
    snprintf(text, sizeof text, "%d", number);
    changeSystemSetting(name, text);
}

// MARK: - Showing what is set

static int isStarted(const char *name) {
    const char *names = systemSettings.startPrograms;
    size_t length = strlen(name);
    for (; *names; names += strcspn(names, " "), names += strspn(names, " ")) if (strncmp(names, name, length) == 0 && (names[length] == ' ' || !names[length])) return 1;
    return 0;
}

static void showSettings(void) {
    for (int index = 0; index < 3; index++) snapButtons[index]->isOn = systemSettings.snapReach == snapReaches[index];
    for (int index = 0; index < 2; index++) orderButtons[index]->isOn = systemSettings.dockIsByName == index;
    largeText->isOn = systemSettings.hasLargeText;
    movement->isOn = systemSettings.hasMovement;
    for (uint32_t index = 0; index < sizes.count; index++) sizeButtons[index]->isOn = (int)sizes.sizes[index].width == shownSize.width && (int)sizes.sizes[index].height == shownSize.height;
    for (int index = 0; index < startCount; index++) startSwitches[index]->isOn = isStarted(startSwitches[index]->label);
    redrawWindow(window);
}

static void drawHeading(int y, const char *text) { drawText(&boldFont, &window->surface, MARGIN, y, text, COLOR_INK); }

static void drawSettings(Window *shown) {
    const Surface *surface = &shown->surface;
    char text[128];
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    drawHeading(12, "Backdrop");
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        int x = MARGIN + index * SWATCH_SPACING, isChosen = index == systemSettings.backdrop;
        fill(surface, x - 3, SWATCH_TOP - 3, SWATCH_WIDTH + 6, SWATCH_HEIGHT + 6, isChosen ? COLOR_ACCENT_WARM : COLOR_EDGE)->cornerRadius = 10;
        placeSurface(X51DrawBlend, &swatches[index], surface, x, SWATCH_TOP)->cornerRadius = 7;
        const char *name = backdropName(index);
        drawText(&smallFont, surface, x + (SWATCH_WIDTH - textWidth(&smallFont, name)) / 2, SWATCH_TOP + SWATCH_HEIGHT + 5, name, isChosen ? COLOR_INK : COLOR_INK_QUIET);
    }
    drawHeading(126, "Windows snap");
    drawHeading(162, "Dock order");
    drawHeading(244, "Start with the desktop");
    drawHeading(screenTop, "Screen size");
    fill(surface, MARGIN, bottom, shown->width - 2 * MARGIN, 1, COLOR_EDGE);
    snprintf(text, sizeof text, "%s %s on %s at %u MHz, %u MB of memory", machine.systemName, machine.release, machine.machine, machine.processorHertz / 1000000, machine.memoryBytes >> 20);
    drawText(&smallFont, surface, MARGIN, bottom + 10, text, COLOR_INK_QUIET);
    uint32_t blocksPerMegabyte = volume.blockSize ? 1048576 / volume.blockSize : 1;
    snprintf(text, sizeof text, "Volume %.40s: %u of %u MB free, %u layer%s", volume.volumeName, volume.freeBlockCount / blocksPerMegabyte,
             volume.blockCount / blocksPerMegabyte, volume.layerCount, volume.layerCount == 1 ? "" : "s");
    drawText(&smallFont, surface, MARGIN, bottom + 30, text, COLOR_INK_QUIET);
}

// MARK: - Changing it

static void chooseBackdrop(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    int index = (x - MARGIN) / SWATCH_SPACING;
    if (kind != WindowButtonDown || button != 0 || x < MARGIN || index >= BACKDROP_COUNT || y < SWATCH_TOP || y >= SWATCH_TOP + SWATCH_HEIGHT) return;
    changeNumber("backdrop", index);
}

static void chooseSnap(Window *shown, Button *button) { changeNumber("snapReach", snapReaches[button->tag]); }
static void chooseOrder(Window *shown, Button *button) { changeNumber("dockIsByName", button->tag); }
static void switchLargeText(Window *shown, Button *button) { changeNumber("hasLargeText", !button->isOn); }
static void switchMovement(Window *shown, Button *button) { changeNumber("hasMovement", !button->isOn); }

static void switchStart(Window *shown, Button *button) {
    char names[128] = "";
    button->isOn = !button->isOn;
    for (int index = 0; index < startCount; index++) {
        if (!startSwitches[index]->isOn) continue;
        if (names[0]) strlcat(names, " ", sizeof names);
        strlcat(names, startSwitches[index]->label, sizeof names);
    }
    changeSystemSetting("startPrograms", names);
}

// MARK: - The size of the screen. One that cannot be used comes back by itself.

static int isSameSize(DisplaySize left, DisplaySize right) { return left.width == right.width && left.height == right.height; }

static void chooseSize(Window *shown, Button *button) {
    DisplaySize chosen = { (int)sizes.sizes[button->tag].width, (int)sizes.sizes[button->tag].height };
    if (isSameSize(chosen, shownSize)) return;
    if (trialState == TrialNone) sizeBefore = shownSize;
    closeQuestion();
    triedSize = chosen;
    trialState = isSameSize(chosen, sizeBefore) ? TrialNone : TrialRequested;
    requestDisplaySize(chosen.width, chosen.height, trialState == TrialNone ? 0 : TRIAL_MILLISECONDS);
}

static void answerSize(int choice) {
    DisplaySize wanted = choice == 0 ? triedSize : sizeBefore;
    trialState = TrialNone;
    requestDisplaySize(wanted.width, wanted.height, 0);
}

static void countDown(void) {
    char text[96];
    if (trialState != TrialAsking) return;
    int remaining = (int)(trialEnd - x51Milliseconds() + 999) / 1000;
    snprintf(text, sizeof text, "%d x %d comes back in %d second%s.", sizeBefore.width, sizeBefore.height, remaining > 0 ? remaining : 0, remaining == 1 ? "" : "s");
    updateQuestion(text);
}

static void takeDisplay(int width, int height) {
    static const char *const labels[] = { "Keep", "Go Back" };
    char text[96];
    shownSize = (DisplaySize){ width, height };
    showSettings();
    if (trialState == TrialNone) return;
    if (isSameSize(shownSize, triedSize)) {
        trialState = TrialAsking;
        trialEnd = x51Milliseconds() + TRIAL_MILLISECONDS;
        snprintf(text, sizeof text, "%d x %d comes back in %d seconds.", sizeBefore.width, sizeBefore.height, TRIAL_MILLISECONDS / 1000);
        askQuestion("Keep this screen size?", text, labels, 2, answerSize);
        return;
    }
    closeQuestion();
    if (trialState == TrialRequested) showNotice("The screen keeps its size", "There is not enough memory for the other one.");
    trialState = TrialNone;
}

static void readMachine(void) {
    x51SystemInformation(&machine);
    x51VolumeInformation(&volume);
}
static void readMachineAgain(void) { readMachine(); redrawWindow(window); }

// MARK: - Start

static int compareNames(const void *left, const void *right) { return strcmp(left, right); }

static Button *addControl(enum ButtonKind kind, int x, int y, int width, const char *label, int tag, void (*action)(Window *shown, Button *button)) {
    Button *button = addButton(window, x, y, width, 28, label, action);
    button->kind = kind;
    button->tag = tag;
    return button;
}

int main(void) {
    static const char *const snapLabels[] = { "Never", "Near", "Far" }, *const orderLabels[] = { "By Use", "By Name" };
    char names[APP_LIMIT][32];
    startApplication("Settings");
    DIR *directory = opendir("/Apps");
    struct dirent *entry;
    while (directory && startCount < APP_LIMIT && (entry = readdir(directory))) { // Files is the desktop itself and always there
        if (entry->d_type == X51KindFile && strcmp(entry->d_name, "Files") != 0 && strlen(entry->d_name) < sizeof names[0]) strlcpy(names[startCount++], entry->d_name, sizeof names[0]);
    }
    if (directory) closedir(directory);
    if (startCount) qsort(names, (size_t)startCount, sizeof names[0], compareNames);
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        swatches[index] = createSurface(SWATCH_WIDTH, SWATCH_HEIGHT, 4);
        if (!swatches[index].memory) { fprintf(stderr, "Settings: out of memory\n"); return 1; }
        drawBackdrop(&swatches[index], index);
    }
    finishDrawing();
    screenTop = 268 + (startCount + 2) / 3 * 32 + 12;
    bottom = screenTop + 64;
    window = createWindow("Settings", 2 * MARGIN + BACKDROP_COUNT * SWATCH_SPACING - (SWATCH_SPACING - SWATCH_WIDTH), bottom + 58, 0);
    window->x = 380;
    window->y = 90;
    window->draw = drawSettings;
    window->pointerEvent = chooseBackdrop;
    for (int index = 0; index < 3; index++) snapButtons[index] = addControl(ButtonChoice, 170 + index * 104, 120, 98, snapLabels[index], index, chooseSnap);
    for (int index = 0; index < 2; index++) orderButtons[index] = addControl(ButtonChoice, 170 + index * 104, 156, 98, orderLabels[index], index, chooseOrder);
    largeText = addControl(ButtonSwitch, MARGIN, 200, 160, "Large text", 0, switchLargeText);
    movement = addControl(ButtonSwitch, MARGIN + 160, 200, 200, "Things glide into place", 0, switchMovement);
    for (int index = 0; index < startCount; index++) startSwitches[index] = addControl(ButtonSwitch, MARGIN + index % 3 * 160, 268 + index / 3 * 32, 150, names[index], index, switchStart);
    struct X51DisplayInformation display;
    x51ControlDisplay(X51DisplayGetSizes, (uint32_t)&sizes);
    x51ControlDisplay(X51DisplayGetInformation, (uint32_t)&display);
    shownSize = (DisplaySize){ (int)display.width, (int)display.height };
    for (uint32_t index = 0; index < sizes.count; index++) {
        char label[32];
        snprintf(label, sizeof label, "%u x %u", sizes.sizes[index].width, sizes.sizes[index].height);
        sizeButtons[index] = addControl(ButtonChoice, MARGIN + (int)index * 93, screenTop + 24, 88, label, (int)index, chooseSize);
    }
    watchDisplay(takeDisplay);
    readMachine();
    showSettings();
    watchSystemSettings(showSettings);
    Menu *menu = createMainMenu("Settings", "How the desktop looks and behaves.");
    addMenuItem(menu, "Quit", 0, quitProgram);
    showMainMenu(menu);
    repeatEvery(3000, readMachineAgain);
    repeatEvery(250, countDown);
    runApplication();
    return 0;
}
