// dock: every program in /Apps on a shelf at the bottom of the screen, the most used first.
//
// A program earns points while someone works in it and for being started here. When it has
// clearly more than its neighbour it rises out of the shelf, passes over it and settles in
// the new place. The line under an icon is as long as the program's share of the use; it is
// amber while the program runs.
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "Toolkit.h"

#define APP_DIRECTORY "/Apps"
#define APP_LIMIT 14
#define SLOT_WIDTH 72
#define ICON_SIZE 56
#define SHELF_HEIGHT 84
#define SHELF_MARGIN 8          // under the shelf
#define SHELF_PADDING 12
#define DIVIDER_WIDTH 14        // before the power switch
#define WINDOW_HEIGHT 176
#define SHELF_TOP (WINDOW_HEIGHT - SHELF_MARGIN - SHELF_HEIGHT)
#define ICON_TOP (SHELF_TOP + 9)
#define HOVER_LIFT 7.0
#define PASSING_LIFT 40.0
#define MOVE_MILLISECONDS 520
#define ENTRANCE_MILLISECONDS 420
#define START_PATIENCE 6000     // how long an icon goes on signalling that its program is starting
#define POINTS_FOR_STARTING 5
#define KEPT_EACH_DAY 0.93      // of the points, so that old habits fade

typedef struct {
    char name[WINDOW_LONGEST_TITLE + 1];
    Surface icon;
    double points;
    int isUnsaved;
    uint32_t runningCount;
    int isInFront;
    double x, startX;           // the left edge of its slot now, and where its move began
    uint32_t moveStart;         // 0: at rest
    int isRising;               // it goes over the others rather than aside
    double lift;                // for the pointer over it
    uint32_t signalStart;       // 0: not starting
} Item;

static Item items[APP_LIMIT + 1];       // in the order they stand; the power switch is last
static int appCount;
static Window *shelf, *powerWindow;
static int shelfLeft, shelfWidth;
static Item *underPointer, *pressed;
static int pointerIsInside;
static uint32_t entranceStart;

static double slotLeft(int position) { return shelfLeft + SHELF_PADDING + position * SLOT_WIDTH + (position == appCount ? DIVIDER_WIDTH : 0); }
static double eased(double progress) { return progress >= 1 ? 1 : progress * progress * (3 - 2 * progress); }
static uint32_t today(void) { return (uint32_t)time(NULL) / 86400; }

// MARK: - Use

static void loadUse(Item *item) {
    char value[32], *end;
    if (loadSetting("Dock", item->name, value, sizeof value) <= 0) return;
    item->points = strtol(value, &end, 10);
    int days = (int)(today() - (uint32_t)strtol(end, NULL, 10));
    while (days-- > 0 && item->points > 0.5) item->points *= KEPT_EACH_DAY;
}

static void saveUse(void) {
    for (int index = 0; index < appCount; index++) {
        char value[32];
        if (!items[index].isUnsaved) continue;
        snprintf(value, sizeof value, "%d %u", (int)(items[index].points + 0.5), today());
        saveSetting("Dock", items[index].name, value);
        items[index].isUnsaved = 0;
    }
}

static int compareNames(const void *left, const void *right) { return strcmp(((const Item *)left)->name, ((const Item *)right)->name); }

static void moveItem(int position, int isRising, uint32_t now) {
    if (!systemSettings.hasMovement) { items[position].moveStart = 0; return; }
    items[position].startX = items[position].x;
    items[position].moveStart = now ? now : 1;
    items[position].isRising = isRising;
}

static int belongsBefore(const Item *item, const Item *other) {
    if (systemSettings.dockIsByName) return strcmp(item->name, other->name) < 0;
    return item->points > other->points * 1.05 + 2;
}

// Puts programs before those they have clearly overtaken. Not while the pointer is on the
// shelf: nothing moves away from under it.
static void settleOrder(void) {
    if (pointerIsInside) return;
    uint32_t now = x51Milliseconds();
    for (int index = 1; index < appCount; index++) {
        int place = index;
        while (place > 0 && belongsBefore(&items[index], &items[place - 1])) place--;
        if (place == index) continue;
        Item overtaking = items[index];
        memmove(items + place + 1, items + place, (size_t)(index - place) * sizeof items[0]);
        items[place] = overtaking;
        moveItem(place, 1, now);
        for (int passed = place + 1; passed <= index; passed++) moveItem(passed, 0, now);
        if (shelf) redrawWindow(shelf);
    }
}

static Item *findItem(const char *name) {
    for (int index = 0; index < appCount; index++) if (strcmp(items[index].name, name) == 0) return &items[index];
    return NULL;
}

static void addUse(Item *item, int points) {
    item->points += points;
    item->isUnsaved = 1;
    redrawWindow(shelf);
    settleOrder();              // `item` may stand elsewhere now
}

static void hearOfProgram(const struct WindowMessage *message) {
    Item *item = findItem(message->text);
    if (!item) return;
    if (message->kind == WindowProgramUsed) { addUse(item, 1); return; }
    if (message->value > item->runningCount) item->signalStart = 0;
    item->runningCount = message->value;
    item->isInFront = message->detail != 0;
    redrawWindow(shelf);
}

// MARK: - Drawing

static void drawShelf(const Surface *surface, int down) {
    int left = shelfLeft, top = SHELF_TOP + down;
    struct X51DrawCommand *shadow = addCommand(X51DrawShadow, surface, left - 22, top - 16, shelfWidth + 44, SHELF_HEIGHT + 44);
    shadow->firstColor = 0xFF000000;
    shadow->opacity = 100;      // under WINDOW_SOLID: the pointer goes through it
    shadow->cornerRadius = 40;
    fill(surface, left, top, shelfWidth, SHELF_HEIGHT, 0xE0101722)->cornerRadius = 24;
    drawGradient(surface, left + 1, top + 1, shelfWidth - 2, SHELF_HEIGHT - 2, 0xB44A5A74, 0xB4182230)->cornerRadius = 23;
    // The floor the icons stand on, catching the light.
    fill(surface, left + 22, top + 1, shelfWidth - 44, 1, 0x70707070);
    drawGradient(surface, left + 2, top + SHELF_HEIGHT - 26, shelfWidth - 4, 24, 0x00000000, 0x304F9BE8)->cornerRadius = 12;
    fill(surface, (int)slotLeft(appCount) - DIVIDER_WIDTH / 2 - 1, top + 16, 2, SHELF_HEIGHT - 32, 0x50506070)->cornerRadius = 1;
}

static void drawLabel(const Surface *surface, const Item *item, int centerX, int bottom) {
    int width = textWidth(&boldFont, item->name) + 24, height = 26, left = centerX - width / 2, top = bottom - height;
    fill(surface, left, top, width, height, 0xF00B111A)->cornerRadius = 13;
    drawGradient(surface, left + 1, top + 1, width - 2, height - 2, 0xFF3D4D67, 0xFF243046)->cornerRadius = 12;
    drawText(&boldFont, surface, left + 12, top + (height - boldFont.cellHeight) / 2, item->name, COLOR_INK);
}

// Moves the item on and draws it; whether it goes on moving.
static int drawItem(const Surface *surface, Item *item, int position, double mostPoints, int down, uint32_t now) {
    double target = slotLeft(position), rise = 0;
    int isMoving = 0;
    if (item->moveStart) {
        double progress = (now - item->moveStart) / (double)MOVE_MILLISECONDS;
        if (progress >= 1) item->moveStart = 0;
        else {
            target = item->startX + (target - item->startX) * eased(progress);
            if (item->isRising) rise = PASSING_LIFT * sin(progress * M_PI);
            isMoving = 1;
        }
    }
    item->x = target;
    double wantedLift = item == underPointer ? HOVER_LIFT : 0;
    item->lift += (wantedLift - item->lift) * 0.35;
    if (fabs(wantedLift - item->lift) < 0.3 || !systemSettings.hasMovement) item->lift = wantedLift; else isMoving = 1;

    int isPower = position == appCount, isSunk = item == pressed && item == underPointer;
    double grown = item->lift + rise / 5 - (isSunk ? 4 : 0);
    int size = ICON_SIZE + (int)(grown + 0.5), centerX = (int)(item->x + SLOT_WIDTH / 2.0 + 0.5);
    int left = centerX - size / 2, top = ICON_TOP + down + (ICON_SIZE - size) / 2 - (int)(item->lift + rise + 0.5) + (isSunk ? 3 : 0);
    int lineTop = SHELF_TOP + SHELF_HEIGHT - 11 + down;
    if (item->isInFront) fill(surface, centerX - 33, SHELF_TOP + 5 + down, 66, SHELF_HEIGHT - 10, 0x2A2A2A2A)->cornerRadius = 17;
    if (item->signalStart) {
        uint32_t elapsed = now - item->signalStart;
        if (elapsed >= START_PATIENCE) item->signalStart = 0;
        else { // rings of light, one after another
            for (int wave = 0; wave < 2; wave++) {
                double progress = fmod(elapsed / 900.0 + wave * 0.5, 1);
                int reach = (int)(26 + progress * 26);
                struct X51DrawCommand *light = fill(surface, centerX - reach, top + size / 2 - reach, 2 * reach, 2 * reach, COLOR_ACCENT_WARM);
                light->cornerRadius = (uint32_t)reach;
                light->opacity = (uint32_t)((1 - progress) * 110);
            }
            isMoving = 1;
        }
    }
    struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, &item->icon, surface, left, top);
    picture->destinationWidth = picture->destinationHeight = (int16_t)size;
    if (isPower) return isMoving;
    int length = 6 + (mostPoints > 0 ? (int)(item->points / mostPoints * 34) : 0);
    fill(surface, centerX - 20, lineTop, 40, 4, 0x80060A10)->cornerRadius = 2;
    fill(surface, centerX - length / 2, lineTop, length, 4, item->runningCount ? COLOR_ACCENT_WARM : 0xFF7F8EA5)->cornerRadius = 2;
    return isMoving;
}

static void drawDock(Window *window) {
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    if (!entranceStart) entranceStart = now ? now : 1;
    double entrance = systemSettings.hasMovement ? eased((now - entranceStart) / (double)ENTRANCE_MILLISECONDS) : 1, mostPoints = 0;
    int down = (int)((1 - entrance) * (SHELF_HEIGHT + SHELF_MARGIN + 30)), isMoving = entrance < 1;
    if (!window->needsEverything) window->changed = (Rectangle){ shelfLeft - 90, 0, shelfWidth + 180, window->height };
    fill(surface, 0, 0, window->width, window->height, 0);
    drawShelf(surface, down);
    for (int index = 0; index < appCount; index++) if (items[index].points > mostPoints) mostPoints = items[index].points;
    // Those that pass over the others come last.
    for (int rising = 0; rising < 2; rising++) for (int index = 0; index <= appCount; index++) {
        if ((items[index].moveStart && items[index].isRising) == rising) isMoving |= drawItem(surface, &items[index], index, mostPoints, down, now);
    }
    if (underPointer && !underPointer->moveStart) drawLabel(surface, underPointer, (int)(underPointer->x + SLOT_WIDTH / 2.0), SHELF_TOP - 12);
    window->isAnimating = isMoving;
}

// MARK: - The power switch

static void restartMachine(Window *window, Button *button) { saveUse(); x51SwitchPower(X51PowerRestart); }
static void switchOff(Window *window, Button *button) { saveUse(); x51SwitchPower(X51PowerOff); }
static void closePower(Window *window) { powerWindow = NULL; closeWindow(window); }
static void stayOn(Window *window, Button *button) { closePower(window); }

static void drawPower(Window *window) {
    fill(&window->surface, 0, 0, window->width, window->height, COLOR_PAPER);
    placeSurface(X51DrawBlend, &items[appCount].icon, &window->surface, 18, 16);
    drawText(&textFont, &window->surface, 98, 20, "Leave X51?", COLOR_INK);
    drawText(&smallFont, &window->surface, 98, 48, "Files and unsaved text are kept.", COLOR_INK_QUIET);
}

static void askAboutPower(void) {
    if (powerWindow) return;
    powerWindow = createWindow("Power", 330, 142, 0);
    powerWindow->x = (shelf->width - 330) / 2;
    powerWindow->y = 260;
    powerWindow->draw = drawPower;
    powerWindow->closeWanted = closePower;
    addButton(powerWindow, 18, 96, 92, 30, "Stay", stayOn);
    addButton(powerWindow, 119, 96, 92, 30, "Restart", restartMachine);
    addButton(powerWindow, 220, 96, 92, 30, "Switch Off", switchOff);
}

// MARK: - The pointer

static Item *itemAt(int x, int y) {
    if (y < SHELF_TOP) return NULL;
    for (int index = 0; index <= appCount; index++) if (x >= items[index].x && x < items[index].x + SLOT_WIDTH) return &items[index];
    return NULL;
}

static void startProgram(Item *item) {
    char path[64];
    snprintf(path, sizeof path, APP_DIRECTORY "/%s", item->name);
    int status = launchProgram(path);
    if (status < 0) { fprintf(stderr, "dock: %s: %s\n", path, strerror(-status)); return; }
    item->signalStart = x51Milliseconds();
    if (!item->signalStart) item->signalStart = 1;
    addUse(item, POINTS_FOR_STARTING);
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    Item *item = kind == WindowPointerLeft ? NULL : itemAt(x, y);
    pointerIsInside = kind != WindowPointerLeft;
    if (item != underPointer) { underPointer = item; redrawWindow(window); }
    if (kind == WindowButtonDown) { pressed = item; redrawWindow(window); }
    if (kind == WindowButtonUp && pressed) {
        Item *chosen = pressed == item ? item : NULL;
        pressed = NULL;
        redrawWindow(window);
        if (!chosen) return;
        if (chosen == &items[appCount]) askAboutPower();
        else if (chosen->runningCount && button == 0) tellServer(WindowActivate, chosen->name);
        else if (button != 0 || !chosen->signalStart) startProgram(chosen);     // the other button starts one more
    }
    if (!pointerIsInside) settleOrder();
}

// MARK: - Start

static void findPrograms(void) {
    DIR *directory = opendir(APP_DIRECTORY);
    struct dirent *entry;
    while (directory && appCount < APP_LIMIT && (entry = readdir(directory))) {
        if (entry->d_type != X51KindFile || strlen(entry->d_name) >= sizeof items[0].name) continue;
        Item *item = &items[appCount++];
        strlcpy(item->name, entry->d_name, sizeof item->name);
        loadUse(item);
    }
    if (directory) closedir(directory);
    if (appCount) qsort(items, (size_t)appCount, sizeof items[0], compareNames);
    settleOrder();
    strlcpy(items[appCount].name, "Power", sizeof items[0].name);
    for (int index = 0; index <= appCount; index++) {
        items[index].icon = loadIcon(items[index].name);
        if (!items[index].icon.memory) { fprintf(stderr, "dock: there is no icon for %s\n", items[index].name); exit(1); }
    }
}

static void takePlace(int screenWidth) {
    shelfLeft = (screenWidth - shelfWidth) / 2;
    for (int index = 0; index <= appCount; index++) { items[index].x = slotLeft(index); items[index].moveStart = 0; }
}

static void takeDisplay(int width, int height) { // the server keeps the dock at the bottom
    if (width == shelf->width) return;
    takePlace(width);
    resizeWindow(shelf, width, WINDOW_HEIGHT);
}

static void takeSettings(void) { settleOrder(); redrawWindow(shelf); }

int main(void) {
    struct X51DisplayInformation display;
    startApplication(NULL);
    x51ControlDisplay(X51DisplayGetInformation, (uint32_t)&display);
    findPrograms();
    shelfWidth = 2 * SHELF_PADDING + (appCount + 1) * SLOT_WIDTH + DIVIDER_WIDTH;
    takePlace((int)display.width);
    shelf = createWindow("Dock", (int)display.width, WINDOW_HEIGHT, WindowStylePanel | WindowStyleStays);
    shelf->x = 0;
    shelf->y = (int)display.height - WINDOW_HEIGHT;
    shelf->draw = drawDock;
    shelf->pointerEvent = followPointer;
    watchPrograms(hearOfProgram);
    watchSystemSettings(takeSettings);
    watchDisplay(takeDisplay);
    repeatEvery(5000, saveUse);
    runApplication();
    return 0;
}
