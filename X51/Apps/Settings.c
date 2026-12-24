// Settings: how the desktop looks and behaves. Every change is kept and takes effect at once.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Toolkit.h"

#define MARGIN 20
#define WINDOW_WIDTH 600
#define WINDOW_HEIGHT 414
#define COLUMN_WIDTH 178        // three of them with a gap between fill the window
#define COLUMN_SPACING 191
#define HEADING_TOP 58
#define NOTE_TOP 80
#define SWATCH_HEIGHT 72
#define SWATCH_TOP 88
#define SWATCH_SPACING 104
#define CHOICES_LEFT 190
#define CHOICE_SPACING 104
#define GRID_TOP 112
#define APP_LIMIT 12
#define REMEMBER_TOP 280
#define VOLUME_TOP 60
#define VOLUME_WIDTH 240
#define BEEP_TOP 132
#define SOUNDS_TOP 238

enum { PageLook = 1, PageWindows, PageSound, PageScreen, PageNetwork, PageStartup, PageAbout };
static const char *const pageNames[] = { "Look", "Windows", "Sound", "Screen", "Network", "Startup", "About" };

static Window *window;
static Surface swatches[BACKDROP_COUNT];
static Button *snapButtons[3], *orderButtons[3], *nameButtons[4], *widthButtons[3], *largeText, *movement, *remembering, *startSwitches[APP_LIMIT], *beepButtons[BEEP_COUNT];
static int shownVolume, isSettingVolume;
// Which sounds there are: the name of the setting, its label, and what it is now.
static const struct { const char *name, *label; const int *isOn; } soundKinds[] = {
    { "hasBeeps", "Beeps", &systemSettings.hasBeeps },
    { "hasLinkSounds", "Linking and unlinking windows", &systemSettings.hasLinkSounds },
    { "hasMinimizeSounds", "Minimizing and expanding", &systemSettings.hasMinimizeSounds },
    { "hasShadeSounds", "Window shade, up and down", &systemSettings.hasShadeSounds }
};
#define SOUND_KIND_COUNT 4
static Button *soundSwitches[SOUND_KIND_COUNT];
static const int snapReaches[] = { 0, 14, 32 };
static int startCount;

#define TRIAL_MILLISECONDS 15000
static struct X51DisplaySizes sizes;
static Button *sizeButtons[X51_DISPLAY_SIZE_LIMIT];
typedef struct { int width, height; } DisplaySize;     // in pixels
static DisplaySize shownSize, sizeBefore, triedSize;
static enum { TrialNone, TrialRequested, TrialAsking } trialState;
static uint32_t trialEnd;
static struct X51SystemInformation machine;
static Surface emblem;
static struct X51VolumeInformation volume;
static struct X51NetworkInformation network;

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
    for (int index = 0; index < 3; index++) orderButtons[index]->isOn = systemSettings.dockOrder == index;
    for (int index = 0; index < 4; index++) nameButtons[index]->isOn = systemSettings.iconTextSize == nameButtons[index]->tag;
    for (int index = 0; index < 3; index++) widthButtons[index]->isOn = systemSettings.iconNameWidth == index;
    largeText->isOn = systemSettings.hasLargeText;
    movement->isOn = systemSettings.hasMovement;
    remembering->isOn = systemSettings.remembersDesktop;
    for (int index = 0; index < BEEP_COUNT; index++) beepButtons[index]->isOn = systemSettings.beep == index;
    for (int index = 0; index < SOUND_KIND_COUNT; index++) soundSwitches[index]->isOn = *soundKinds[index].isOn;
    if (!isSettingVolume) shownVolume = systemSettings.volume;
    for (uint32_t index = 0; index < sizes.count; index++) sizeButtons[index]->isOn = (int)sizes.sizes[index].width == shownSize.width && (int)sizes.sizes[index].height == shownSize.height;
    for (int index = 0; index < startCount; index++) startSwitches[index]->isOn = isStarted(startSwitches[index]->label);
    redrawWindow(window);
}

static void drawHeading(int y, const char *text) { drawText(&boldFont, &window->surface, MARGIN, y, text, COLOR_INK); }
static void drawNote(int y, const char *text) { drawText(&smallFont, &window->surface, MARGIN, y, text, COLOR_INK_QUIET); }

static Rectangle swatchFrame(int index) {
    return (Rectangle){ MARGIN + index % 3 * COLUMN_SPACING, SWATCH_TOP + index / 3 * SWATCH_SPACING, COLUMN_WIDTH, SWATCH_HEIGHT };
}

static void drawLook(const Surface *surface) {
    drawHeading(HEADING_TOP, "Backdrop");
    drawHeading(343, "File names");
    drawHeading(377, "Their width");
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        Rectangle frame = swatchFrame(index);
        int isChosen = index == systemSettings.backdrop;
        fill(surface, frame.x - 3, frame.y - 3, frame.width + 6, frame.height + 6, isChosen ? COLOR_ACCENT_WARM : COLOR_EDGE)->cornerRadius = 11;
        placeSurface(X51DrawBlend, &swatches[index], surface, frame.x, frame.y)->cornerRadius = 8;
        const char *name = backdropName(index);
        drawText(&smallFont, surface, frame.x + (frame.width - textWidth(&smallFont, name)) / 2, frame.y + frame.height + 6, name, isChosen ? COLOR_INK : COLOR_INK_QUIET);
    }
}

static void drawFact(int row, const char *label, const char *value) {
    int y = HEADING_TOP + 6 + row * 34;
    if (row) fill(&window->surface, MARGIN, y - 9, WINDOW_WIDTH - 2 * MARGIN - (row == 1 && window->page == PageAbout ? 76 : 0), 1, COLOR_PAPER_RAISED);
    drawText(&boldFont, &window->surface, MARGIN, y, label, COLOR_INK);
    drawText(&smallFont, &window->surface, 150, y, value, COLOR_INK_QUIET);
}

static void drawAbout(void) {
    char text[96];
    uint32_t blocksPerMegabyte = volume.blockSize ? 1048576 / volume.blockSize : 1;
    snprintf(text, sizeof text, "%s %s", machine.systemName, machine.release);
    drawFact(0, "System", text);
    if (emblem.memory) placeSurface(X51DrawBlend, &emblem, &window->surface, WINDOW_WIDTH - MARGIN - 64, HEADING_TOP - 3);     // beside the first two
    drawFact(1, "Computer", machine.machine);
    if (machine.processorMegahertz >= 1000) snprintf(text, sizeof text, "%u.%02u GHz", machine.processorMegahertz / 1000, machine.processorMegahertz % 1000 / 10);
    else if (machine.processorMegahertz) snprintf(text, sizeof text, "%u MHz", machine.processorMegahertz);
    else strcpy(text, "Not known");
    drawFact(2, "Speed", text);
    snprintf(text, sizeof text, "%u of %u MB free", machine.freeMemoryBytes >> 20, machine.memoryBytes >> 20);
    drawFact(3, "Memory", text);
    snprintf(text, sizeof text, "%u of %u MB free", machine.freeVideoBytes >> 20, machine.videoBytes >> 20);
    drawFact(4, "Video", text);
    drawFact(5, "Volume", volume.volumeName);
    snprintf(text, sizeof text, "%u of %u MB free", volume.freeBlockCount / blocksPerMegabyte, volume.blockCount / blocksPerMegabyte);
    drawFact(6, "Space", text);
    snprintf(text, sizeof text, "%u of 10 kept", volume.layerCount);
    drawFact(7, "Layers", text);
}

static void drawAddress(int row, const char *label, uint32_t address) {
    char text[X51_ADDRESS_TEXT];
    drawFact(row, label, address ? x51AddressText(address, text) : "None");
}

static void drawNetwork(void) {
    char text[96];
    const uint8_t *hardware = network.hardwareAddress;
    if (!network.isPresent) { drawFact(0, "Ethernet", "There is no network cable."); return; }
    drawFact(0, network.isRadio ? "Wi-Fi" : "Ethernet", network.isUnplugged ? "No cable is plugged in" : network.state == X51NetworkReady ? "Connected" : "Asking for an address");
    drawAddress(1, "Address", network.address);
    drawAddress(2, "Mask", network.mask);
    drawAddress(3, "Router", network.router);
    drawAddress(4, "Name server", network.nameServer);
    if (network.leaseSeconds) snprintf(text, sizeof text, "By DHCP, good for %u:%02u hours", network.leaseSeconds / 3600, network.leaseSeconds / 60 % 60);
    else strcpy(text, network.address ? "By DHCP" : "None");
    drawFact(5, "Given", text);
    snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", hardware[0], hardware[1], hardware[2], hardware[3], hardware[4], hardware[5]);
    drawFact(6, "Hardware", text);
    snprintf(text, sizeof text, "%u received, %u sent", network.framesReceived, network.framesSent);
    drawFact(7, "Frames", text);
}

static void drawSound(const Surface *surface) {
    char text[16];
    int middle = VOLUME_TOP + 14, knob = CHOICES_LEFT + shownVolume * VOLUME_WIDTH / 100;
    drawHeading(66, "Volume");
    fill(surface, CHOICES_LEFT - 4, middle - 4, VOLUME_WIDTH + 8, 8, COLOR_EDGE)->cornerRadius = 4;
    fill(surface, CHOICES_LEFT - 3, middle - 3, knob - CHOICES_LEFT + 6, 6, COLOR_SLATE_BLUE)->cornerRadius = 3;
    fill(surface, knob - 10, middle - 10, 20, 20, COLOR_EDGE)->cornerRadius = 10;
    drawGradient(surface, knob - 9, middle - 9, 18, 18, 0xFFFFFFFF, isSettingVolume ? 0xFFFFFFFF : 0xFFC3CEDC)->cornerRadius = 9;
    if (shownVolume) snprintf(text, sizeof text, "%d%%", shownVolume); else strcpy(text, "Off");
    drawText(&smallFont, surface, CHOICES_LEFT + VOLUME_WIDTH + 22, middle - smallFont.cellHeight / 2, text, COLOR_INK_QUIET);
    drawHeading(BEEP_TOP - 26, "Beep");
    drawHeading(SOUNDS_TOP - 26, "Sounds");
}

static void drawSettings(Window *shown) {
    static const char *const orderNotes[] = { "What you use most comes first.", "From A to Z.", "Drag the icons in the dock to where you want them." };
    fill(&shown->surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    switch (shown->page) {
    case PageLook: drawLook(&shown->surface); break;
    case PageWindows:
        drawHeading(66, "Windows snap");
        drawNote(94, "From how far a window jumps to an edge.");
        drawHeading(146, "Dock order by");
        drawNote(174, orderNotes[systemSettings.dockOrder]);
        drawNote(254, "Off, everything is in its place at once.");
        break;
    case PageSound: drawSound(&shown->surface); break;
    case PageScreen:
        drawHeading(HEADING_TOP, "Screen size");
        drawNote(NOTE_TOP, sizes.count && sizes.sizes[sizes.count - 1].scale == 2 ? "2x draws everything with twice the detail, not smaller." : "You are asked to keep it, or it goes back.");
        break;
    case PageNetwork: drawNetwork(); break;
    case PageStartup:
        drawHeading(HEADING_TOP, "Start with the desktop");
        drawNote(NOTE_TOP, "These open by themselves when X51 starts.");
        drawNote(REMEMBER_TOP + 34, "The windows you left open come back as they were,");
        drawNote(REMEMBER_TOP + 52, "instead of the programs above.");
        break;
    default: drawAbout();
    }
}

// MARK: - Changing it

static void chooseBackdrop(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind != WindowButtonDown || button != 0 || shown->page != PageLook) return;
    for (int index = 0; index < BACKDROP_COUNT; index++) {
        if (!isEmpty(intersection(swatchFrame(index), (Rectangle){ x, y, 1, 1 }))) changeNumber("backdrop", index);
    }
}

// The volume follows the held pointer, and is set and heard when that lets go.
static void followPointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    chooseBackdrop(shown, kind, x, y, button);
    if (kind == WindowButtonDown && button == 0 && shown->page == PageSound && y >= VOLUME_TOP && y < VOLUME_TOP + 28 && x >= CHOICES_LEFT - 12 && x <= CHOICES_LEFT + VOLUME_WIDTH + 12) isSettingVolume = 1;
    if (!isSettingVolume || kind == WindowPointerLeft) return;
    int volume = ((x - CHOICES_LEFT) * 100 + VOLUME_WIDTH / 2) / VOLUME_WIDTH;
    shownVolume = x < CHOICES_LEFT ? 0 : volume > 100 ? 100 : volume;
    redrawWindow(shown);
    if (kind != WindowButtonUp || button != 0) return;
    isSettingVolume = 0;
    changeNumber("volume", shownVolume);
    tryBeep();
}

static void chooseBeep(Window *shown, Button *button) { changeNumber("beep", button->tag); tryBeep(); }
static void switchSound(Window *shown, Button *button) { changeNumber(soundKinds[button->tag].name, !button->isOn); }

static void turnPage(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (usage == 0x4F) showPage(shown, shown->page + 1);
    if (usage == 0x50) showPage(shown, shown->page - 1);
}

static void chooseSnap(Window *shown, Button *button) { changeNumber("snapReach", snapReaches[button->tag]); }
static void chooseOrder(Window *shown, Button *button) { changeNumber("dockOrder", button->tag); }
static void chooseNameSize(Window *shown, Button *button) { changeNumber("iconTextSize", button->tag); }
static void chooseNameWidth(Window *shown, Button *button) { changeNumber("iconNameWidth", button->tag); }
static void switchLargeText(Window *shown, Button *button) { changeNumber("hasLargeText", !button->isOn); }
static void switchMovement(Window *shown, Button *button) { changeNumber("hasMovement", !button->isOn); }

static void switchRemembering(Window *shown, Button *button) { changeNumber("remembersDesktop", !button->isOn); }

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
    shownSize = (DisplaySize){ width * displayScale, height * displayScale };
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
    x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network);
}
static void readMachineAgain(void) { readMachine(); redrawWindow(window); }

// MARK: - Start

static int compareNames(const void *left, const void *right) { return strcmp(left, right); }

static Button *addControl(int page, enum ButtonKind kind, int x, int y, int width, const char *label, int tag, void (*action)(Window *shown, Button *button)) {
    Button *button = addButton(window, x, y, width, 28, label, action);
    button->page = page;
    button->kind = kind;
    button->tag = tag;
    return button;
}

int main(void) {
    static const char *const snapLabels[] = { "Never", "Near", "Far" }, *const orderLabels[] = { "Use", "Name", "You" }, *const nameLabels[] = { "Tiny", "Small", "Medium", "Large" }, *const widthLabels[] = { "Narrow", "Wide", "Widest" };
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
        swatches[index] = createSurface(COLUMN_WIDTH, SWATCH_HEIGHT, 4);
        if (!swatches[index].memory) { fprintf(stderr, "Settings: out of memory\n"); return 1; }
        drawBackdrop(&swatches[index], index);
    }
    finishDrawing();
    emblem = loadIcon("X51");
    window = createWindow("Settings", WINDOW_WIDTH, WINDOW_HEIGHT, 0);
    rememberWindow(window, "");
    window->x = 280;
    window->y = 90;
    window->draw = drawSettings;
    window->pointerEvent = followPointer;
    window->keyPressed = turnPage;
    addTabs(window, pageNames, PageAbout);
    largeText = addControl(PageLook, ButtonSwitch, MARGIN, 298, 400, "Large text in Editor and Terminal", 0, switchLargeText);
    for (int index = 0; index < 4; index++) nameButtons[index] = addControl(PageLook, ButtonChoice, CHOICES_LEFT + index * 98, 338, 92, nameLabels[index], index - 1, chooseNameSize);
    for (int index = 0; index < 3; index++) widthButtons[index] = addControl(PageLook, ButtonChoice, CHOICES_LEFT + index * 98, 372, 92, widthLabels[index], index, chooseNameWidth);
    for (int index = 0; index < 3; index++) snapButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * CHOICE_SPACING, 60, 98, snapLabels[index], index, chooseSnap);
    for (int index = 0; index < 3; index++) orderButtons[index] = addControl(PageWindows, ButtonChoice, CHOICES_LEFT + index * CHOICE_SPACING, 140, 98, orderLabels[index], index, chooseOrder);
    movement = addControl(PageWindows, ButtonSwitch, MARGIN, 222, 300, "Things glide into place", 0, switchMovement);
    for (int index = 0; index < BEEP_COUNT; index++) beepButtons[index] = addControl(PageSound, ButtonChoice, MARGIN + index % 3 * COLUMN_SPACING, BEEP_TOP + index / 3 * 36, COLUMN_WIDTH, beepName(index), index, chooseBeep);
    for (int index = 0; index < SOUND_KIND_COUNT; index++) soundSwitches[index] = addControl(PageSound, ButtonSwitch, MARGIN, SOUNDS_TOP + index * 33, 400, soundKinds[index].label, index, switchSound);
    remembering = addControl(PageStartup, ButtonSwitch, MARGIN, REMEMBER_TOP, 400, "Remember the desktop", 0, switchRemembering);
    for (int index = 0; index < startCount; index++) {
        startSwitches[index] = addControl(PageStartup, ButtonSwitch, MARGIN + index % 3 * COLUMN_SPACING, GRID_TOP + index / 3 * 38, COLUMN_WIDTH, names[index], index, switchStart);
    }
    x51ControlDisplay(X51DisplayGetSizes, (uintptr_t)&sizes);
    struct X51DisplayInformation display = readDisplay();
    shownSize = (DisplaySize){ (int)(display.width * display.scale), (int)(display.height * display.scale) };
    for (uint32_t index = 0; index < sizes.count; index++) {
        char label[32];
        snprintf(label, sizeof label, "%u x %u%s", sizes.sizes[index].width, sizes.sizes[index].height, sizes.sizes[index].scale == 2 ? " (2x)" : "");
        sizeButtons[index] = addControl(PageScreen, ButtonChoice, MARGIN + (int)index % 3 * COLUMN_SPACING, GRID_TOP + (int)index / 3 * 38, COLUMN_WIDTH, label, (int)index, chooseSize);
    }
    watchDisplay(takeDisplay);
    readMachine();
    showSettings();
    watchSystemSettings(showSettings);
    Menu *menu = createMainMenu("Settings", "How the desktop looks and behaves.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    repeatEvery(3000, readMachineAgain);
    repeatEvery(250, countDown);
    runApplication();
    return 0;
}
