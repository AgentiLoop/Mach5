// dock: every program in /Apps on a shelf at an edge of the screen: Files first, always,
// then the most used.
//
// Where something is, is said along the edge, from the left or from the top, and in its depth,
// from the edge inwards. Only `placed` and those beside it know which edge that is.
//
// A program earns points while someone works in it and for being started here. When it has
// clearly more than its neighbour it rises out of the shelf, passes over it and settles in
// the new place. The line under an icon is as long as the program's share of the use; it is
// blue while the program runs, and dim otherwise.
//
// That is the order by use. Settings can have the order of names instead, or the user's own:
// then icons are dragged to their places and stay there.
//
// Minimized windows stand after the divider, each as a small window with its program's icon;
// a click brings one back.
//
// Dragging the divider up or down makes everything larger or smaller. The other button on it
// opens a menu that has the dock hide under the edge of the screen until the pointer goes there.
//
// The Clock's icon shows the time and the date, as the clock on a NeXT did.
//
// The other button on a program opens a menu that takes it out of the dock. It is still there
// while it runs. The divider's menu puts back all that were taken out.
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "Toolkit.h"

#define COLOR_POINTED 0xFF7CC0FFu // what is lit under the pointer
#define COLOR_RUNNING 0xFF5872C8u // the line under a program that runs
#define APP_DIRECTORY "/Apps"
#define APP_LIMIT 14
#define KEPT_LIMIT 24           // with the programs, as many as fit on the smallest screen
#define SLOT_WIDTH scaled(72)
#define SHELF_HEIGHT scaled(84)
#define SHELF_MARGIN 8          // at least, at both sides of the shelf
#define SHELF_CORNER scaled(24) // only at the top; it stands on the screen's edge
#define SHELF_PADDING scaled(12)
#define DIVIDER_WIDTH scaled(14)        // after the programs
#define DIVIDER_REACH 7         // to each side of it, for the pointer
#define ROOM_ABOVE 84           // over the shelf, for names, the menu and what rises
#define WINDOW_DEPTH 240        // enough for DOCK_LARGEST_ICON
#define SIDE_DEPTH 440          // at the left and right, where names are beside the icons
#define MENU_CORNER_WIDTH 136   // at the top left, left to the main menu
#define MENU_CORNER_HEIGHT 184
#define BASKET_CORNER 124       // at the bottom right, left to the basket
#define MENU_ROW_HEIGHT 28
#define HOVER_LIFT 7.0
#define PASSING_LIFT 40.0
#define DRAG_THRESHOLD 6        // the pointer goes this far before a click becomes a drag
#define MOVE_MILLISECONDS 520
#define SLIDE_MILLISECONDS 420  // in from under the edge, or out
#define HIDING_DELAY 400        // after the pointer has left
#define START_PATIENCE 6000     // how long an icon goes on signalling that its program is starting
#define POINTS_FOR_STARTING 5
#define KEPT_EACH_DAY 0.93      // of the points, so that old habits fade

#define NO_PLACE 1000            // after all that have one

typedef struct {
    char name[WINDOW_LONGEST_TITLE + 1];
    Surface icon;
    double points;
    int isUnsaved;
    int place;                  // in the user's own order, from 1; NO_PLACE: none yet
    int isRemoved;              // here only while it runs
    uint32_t runningCount;
    int isInFront;
    double x, startX;           // the left edge of its slot now, and where its move began
    uint32_t moveStart;         // 0: at rest
    int isRising;               // it goes over the others rather than aside
    double lift;                // for the pointer over it
    uint32_t signalStart;       // 0: not starting
    uint32_t serial;            // of a minimized window; its program is `name`
    char title[WINDOW_LONGEST_TITLE + 1];
} Item;

static Item items[APP_LIMIT + KEPT_LIMIT + 1];  // in the order they stand: programs, minimized windows, the power switch
static int appCount, keptCount;
static Item removed[APP_LIMIT];     // programs that were taken out and do not run
static int removedCount;
static Window *shelf, *powerWindow;
static Font tinyFont;
static int edge, screenWidth, screenHeight;
static int shelfLeft, shelfWidth;      // along the edge
static int toldEdge = -1, toldDepth;
static Rectangle toldKept;
static Item *underPointer, *pressed;
static Surface clockIcon;           // the Clock's, whoever has it: a program or a minimized window
static long shownMinute = -1;       // on it
static int pointerIsInside;
static int iconSize = DOCK_USUAL_ICON;
static Rectangle lastDrawn;
static int isOnDivider, isScaling, grabDepth, grabSize;
static int hasDragged, grabAlong;       // since the button went down on `pressed`
static double grabLeft, heldLeft;   // the left edge of its slot then, and now
static int menuIsOpen, menuRow = -1;    // the row under the pointer; -1: none
static char menuProgram[WINDOW_LONGEST_TITLE + 1];  // whose menu it is; empty: the divider's
static int isAway;                  // under the edge, or on its way there
static double away = 1, slideFrom = 1;      // how far out: 0 in its place, 1 out of sight
static uint32_t slideStart;         // 0: not yet drawn

// Lengths are given as they are at the usual size.
static int scaled(int length) { return (length * iconSize + DOCK_USUAL_ICON / 2) / DOCK_USUAL_ICON; }
static int powerPlace(void) { return appCount + keptCount; }
static double slotLeft(int position) { return shelfLeft + SHELF_PADDING + position * SLOT_WIDTH + (position >= appCount ? DIVIDER_WIDTH : 0); }
static int isUpright(void) { return edge == DockAtLeft || edge == DockAtRight; }
static int windowWidth(void) { return isUpright() ? SIDE_DEPTH : screenWidth; }
static int windowHeight(void) { return isUpright() ? screenHeight : WINDOW_DEPTH; }
static Rectangle placed(int along, int depth, int length, int thickness) {
    if (edge == DockAtLeft) return (Rectangle){ depth, along, thickness, length };
    if (edge == DockAtRight) return (Rectangle){ SIDE_DEPTH - depth - thickness, along, thickness, length };
    return (Rectangle){ along, edge == DockAtTop ? depth : WINDOW_DEPTH - depth - thickness, length, thickness };
}
static int alongAt(int x, int y) { return isUpright() ? y : x; }
static int depthAt(int x, int y) { return edge == DockAtLeft ? x : edge == DockAtRight ? SIDE_DEPTH - 1 - x : edge == DockAtTop ? y : WINDOW_DEPTH - 1 - y; }
// Something that is read, over the shelf at `center` and wholly on the screen.
static Rectangle placedOver(int center, int depth, int width, int height) {
    int length = isUpright() ? height : width, screenLength = isUpright() ? screenHeight : screenWidth, along = center - length / 2;
    if (along + length > screenLength - 8) along = screenLength - 8 - length;
    if (along < 8) along = 8;
    return placed(along, depth, length, isUpright() ? width : height);
}
static double eased(double progress) { return progress >= 1 ? 1 : progress * progress * (3 - 2 * progress); }
static int isArranging(void) { return pressed && hasDragged; }
static uint32_t today(void) { return (uint32_t)time(NULL) / 86400; }

// MARK: - Use

static const char *settingOf(const char *kind, const char *name) {
    static char setting[WINDOW_LONGEST_TITLE + 16];
    snprintf(setting, sizeof setting, "%s %s", kind, name);
    return setting;
}

static const char *removedSetting(const char *name) { return settingOf("removed", name); }

static void loadUse(Item *item) {
    char value[32], *end;
    item->isRemoved = loadSetting("Dock", removedSetting(item->name), value, sizeof value) > 0;
    item->place = loadSetting("Dock", settingOf("place", item->name), value, sizeof value) > 0 ? atoi(value) : NO_PLACE;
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

// Keeps the order they stand in as the user's own.
static void savePlaces(void) {
    for (int index = 0; index < appCount; index++) {
        char value[16];
        if (items[index].place == index + 1) continue;
        items[index].place = index + 1;
        snprintf(value, sizeof value, "%d", index + 1);
        saveSetting("Dock", settingOf("place", items[index].name), value);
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
    if (strcmp(item->name, "Files") == 0) return 1;
    if (strcmp(other->name, "Files") == 0) return 0;
    if (systemSettings.dockOrder == DockByName) return strcmp(item->name, other->name) < 0;
    if (systemSettings.dockOrder == DockByYou) return item->place < other->place;
    return item->points > other->points * 1.05 + 2;
}

// Puts programs before those they have clearly overtaken. Not while the pointer is on the
// shelf: nothing moves away from under it.
static void settleOrder(void) {
    if (pointerIsInside || menuIsOpen || isArranging()) return;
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

static void takeIconSize(int wanted);

static void takeOut(int place) {
    saveUse();
    underPointer = pressed = NULL;      // they stand elsewhere now
    if (strcmp(items[place].name, menuProgram) == 0) { menuIsOpen = 0; menuRow = -1; }
    items[place].signalStart = 0;
    removed[removedCount++] = items[place];
    memmove(items + place, items + place + 1, (size_t)(powerPlace() - place) * sizeof items[0]);
    appCount--;
}

// Puts one that was taken out after the other programs.
static Item *putBack(int index) {
    underPointer = pressed = NULL;
    memmove(items + appCount + 1, items + appCount, (size_t)(keptCount + 1) * sizeof items[0]);
    items[appCount++] = removed[index];
    removed[index] = removed[--removedCount];
    return &items[appCount - 1];
}

static void fitShelf(void) {
    takeIconSize(isScaling ? iconSize : systemSettings.dockIconSize);
    redrawWindow(shelf);
}

static void removeProgram(Item *item) {
    item->isRemoved = 1;
    saveSetting("Dock", removedSetting(item->name), "1");
    if (!item->runningCount) takeOut((int)(item - items));
    fitShelf();
}

static void keepProgram(Item *item) {
    item->isRemoved = 0;
    forgetSetting("Dock", removedSetting(item->name));
}

static void putAllBack(void) {
    while (removedCount) putBack(0);
    for (int index = 0; index < appCount; index++) if (items[index].isRemoved) keepProgram(&items[index]);
    fitShelf();
    settleOrder();
}

static void hearOfMinimized(const struct WindowMessage *message) {
    int place = appCount;
    while (place < powerPlace() && items[place].serial != message->value) place++;
    int isKept = place < powerPlace();
    if (message->kind == WindowMinimizedTitle) {
        if (isKept) strlcpy(items[place].title, message->text, sizeof items[place].title);
    } else if (message->detail != (uint32_t)isKept) {
        if (!isKept && keptCount == KEPT_LIMIT) return;
        underPointer = pressed = NULL;      // they stand elsewhere now
        if (isKept) {
            memmove(items + place, items + place + 1, (size_t)(powerPlace() - place) * sizeof items[0]);
            keptCount--;
        } else {
            const Item *program = findItem(message->text);
            items[place + 1] = items[place];
            items[place] = (Item){ .serial = message->value };
            if (program) items[place].icon = program->icon;
            strlcpy(items[place].name, message->text, sizeof items[place].name);
            keptCount++;
        }
        fitShelf();
    }
    redrawWindow(shelf);
}

static void hearOfProgram(const struct WindowMessage *message) {
    if (message->kind == WindowMinimized || message->kind == WindowMinimizedTitle) { hearOfMinimized(message); return; }
    Item *item = findItem(message->text);
    if (message->kind == WindowProgramUsed) { if (item) addUse(item, 1); return; }
    for (int index = 0; !item && message->value && index < removedCount; index++) {
        if (strcmp(removed[index].name, message->text) == 0) { item = putBack(index); fitShelf(); }
    }
    if (!item) return;
    if (message->value > item->runningCount) item->signalStart = 0;
    item->runningCount = message->value;
    item->isInFront = message->detail != 0;
    if (item->isRemoved && !item->runningCount) { takeOut((int)(item - items)); fitShelf(); }
    redrawWindow(shelf);
}

// MARK: - Drawing

static int dividerCenter(void) { return (int)slotLeft(appCount) - DIVIDER_WIDTH / 2; }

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

// `out` is how far it is under the edge.
static void drawShelf(const Surface *surface, int out) {
    const double opacity = systemSettings.dockOpacity / 100.0, upper = 0xB4 / 255.0;
    Rectangle frame = placed(shelfLeft, -SHELF_CORNER - out, shelfWidth, SHELF_HEIGHT + SHELF_CORNER);     // two corners are under the edge
    Rectangle around = placed(shelfLeft - 22, -28 - out, shelfWidth + 44, SHELF_HEIGHT + 44), light = placed(shelfLeft + scaled(22), SHELF_HEIGHT - 2 - out, shelfWidth - 2 * scaled(22), 1);
    struct X51DrawCommand *shadow = addCommand(X51DrawShadow, surface, around.x, around.y, around.width, around.height);
    shadow->firstColor = 0xFF000000;
    shadow->opacity = (uint32_t)(100 * opacity);    // under WINDOW_SOLID: the pointer goes through it
    shadow->cornerRadius = 40;
    if (opacity < 1) clearUnder(surface, frame, SHELF_CORNER);
    fill(surface, frame.x, frame.y, frame.width, frame.height, faded(0xE0101722, opacity * (1 - upper) / (1 - upper * opacity)))->cornerRadius = (uint32_t)SHELF_CORNER;
    drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, faded(0xB44A5A74, opacity), faded(0xB4182230, opacity))->cornerRadius = (uint32_t)SHELF_CORNER - 1;
    fill(surface, light.x, light.y, light.width, light.height, faded(0xFF647796, opacity));
    // Solid, or the pointer would go through it.
    int isLit = isOnDivider || isScaling || (menuIsOpen && !menuProgram[0]);
    Rectangle divider = placed(dividerCenter() - (isLit ? 2 : 1), scaled(16) - out, isLit ? 4 : 2, SHELF_HEIGHT - 2 * scaled(16));
    fill(surface, divider.x, divider.y, divider.width, divider.height, isLit ? COLOR_POINTED : 0xFF8593BC)->cornerRadius = isLit ? 2 : 1;
}

static int hasRemoved(void) {
    for (int index = 0; index < appCount; index++) if (items[index].isRemoved) return 1;
    return removedCount > 0;
}

// The menu's rows from the top; how many there are.
static int menuTitles(const char *titles[2]) {
    const Item *program = findItem(menuProgram);
    if (program) {
        titles[0] = program->runningCount ? "Open Another" : "Open";
        titles[1] = program->isRemoved ? "Keep in Dock" : "Remove from Dock";
        return 2;
    }
    titles[0] = systemSettings.dockHides ? "Turn Hiding Off" : "Turn Hiding On";
    titles[1] = "Put Back Removed";
    return hasRemoved() ? 2 : 1;
}

static Rectangle menuFrame(void) {
    const char *titles[2];
    const Item *program = findItem(menuProgram);
    int count = menuTitles(titles), width = 0, center = program ? (int)(program->x + SLOT_WIDTH / 2.0) : dividerCenter();
    for (int row = 0; row < count; row++) if (textWidth(&smallFont, titles[row]) + 32 > width) width = textWidth(&smallFont, titles[row]) + 32;
    return placedOver(center, SHELF_HEIGHT + 8, width, count * MENU_ROW_HEIGHT);
}

static void drawMenu(const Surface *surface) {
    const char *titles[2];
    Rectangle frame = menuFrame();
    int count = menuTitles(titles);
    fill(surface, frame.x - 1, frame.y - 1, frame.width + 2, frame.height + 2, COLOR_EDGE)->cornerRadius = 8;
    drawGradient(surface, frame.x, frame.y, frame.width, frame.height, 0xFF34425A, 0xFF2B374B)->cornerRadius = 7;
    for (int row = 0; row < count; row++) {
        int top = frame.y + row * MENU_ROW_HEIGHT;
        if (row == menuRow) drawGradient(surface, frame.x, top, frame.width, MENU_ROW_HEIGHT, 0xFF5590D0, 0xFF32639C)->cornerRadius = 7;
        drawText(&smallFont, surface, frame.x + 16, top + (MENU_ROW_HEIGHT - smallFont.cellHeight) / 2, titles[row], row == menuRow ? 0xFFFFFFFF : COLOR_INK);
    }
}

static void drawLabel(const Surface *surface, const Item *item, int center, int depth) {
    const char *label = item->serial ? item->title : item->name;
    label = fittedText(&boldFont, label, isUpright() ? SIDE_DEPTH - SHELF_HEIGHT - 44 : surface->width - 40);
    Rectangle frame = placedOver(center, depth, textWidth(&boldFont, label) + 24, 26);
    fill(surface, frame.x, frame.y, frame.width, frame.height, 0xF00B111A)->cornerRadius = 13;
    drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, 0xFF3D4D67, 0xFF243046)->cornerRadius = 12;
    drawText(&boldFont, surface, frame.x + 12, frame.y + (frame.height - boldFont.cellHeight) / 2, label, COLOR_INK);
}

// A digit of seven bars, leaning a little; `x`, `y` is its upper left corner.
static void drawDigit(const Surface *surface, double x, double y, int digit, uint32_t color) {
    static const uint8_t bars[10] = { 0x77, 0x24, 0x5D, 0x6D, 0x2E, 0x6B, 0x7B, 0x25, 0x7F, 0x6F };
    static const struct { double fromX, fromY, toX, toY; } ends[7] = { { 0, 0, 1, 0 }, { 0, 0, 0, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 0, 1, 0, 2 }, { 1, 1, 1, 2 }, { 0, 2, 1, 2 } };
    const double width = 4.2, half = 4.4, lean = 0.55;
    for (int bar = 0; bar < 7; bar++) {
        if (!(bars[digit] >> bar & 1)) continue;
        drawLine(surface, x + ends[bar].fromX * width + (2 - ends[bar].fromY) * lean, y + ends[bar].fromY * half, x + ends[bar].toX * width + (2 - ends[bar].toY) * lean, y + ends[bar].toY * half, 1.3, color);
    }
}

static void drawCentered(const Font *font, const Surface *surface, int y, const char *text, uint32_t color) {
    drawText(font, surface, (surface->width - textWidth(font, text)) / 2 + 1, y, text, color);
}

// The time over a page of a calendar.
static void drawTime(const Surface *surface, const struct tm *moment) {
    const uint32_t green = 0xFF5BF09A, ink = 0xFF1B2433;
    int hour = moment->tm_hour % 12 ? moment->tm_hour % 12 : 12;
    char text[8];
    fill(surface, 0, 0, surface->width, surface->height, 0);
    fill(surface, 2, 3, 60, 60, 0x80000000)->cornerRadius = 16;
    drawGradient(surface, 2, 1, 60, 60, 0xFF8D9BB2, 0xFF141B26)->cornerRadius = 16;
    drawGradient(surface, 3, 2, 58, 58, 0xFF4A586F, 0xFF222C3B)->cornerRadius = 15;
    fill(surface, 7, 5, 50, 14, 0xFF07130D)->cornerRadius = 5;
    if (hour > 9) drawDigit(surface, 9.5, 7.6, 1, green);
    drawDigit(surface, 16, 7.6, hour % 10, green);
    for (int dot = 0; dot < 2; dot++) drawLine(surface, 24.3 - dot * 0.6, 10 + dot * 4.2, 24.3 - dot * 0.6, 10 + dot * 4.2, 1.5, green);
    drawDigit(surface, 27, 7.6, moment->tm_min / 10, green);
    drawDigit(surface, 34, 7.6, moment->tm_min % 10, green);
    drawText(&tinyFont, surface, 42, 8, moment->tm_hour < 12 ? "AM" : "PM", green);
    drawGradient(surface, 12, 20, 40, 38, 0xFFFFFFFF, 0xFFDDE3EC)->cornerRadius = 4;
    strftime(text, sizeof text, "%a", moment);
    for (char *letter = text; *letter; letter++) if (*letter >= 'a') *letter -= 'a' - 'A';
    drawCentered(&tinyFont, surface, 22, text, 0xFFC0392F);
    snprintf(text, sizeof text, "%d", moment->tm_mday);
    drawCentered(&boldFont, surface, 32, text, ink);
    strftime(text, sizeof text, "%b", moment);
    for (char *letter = text; *letter; letter++) if (*letter >= 'a') *letter -= 'a' - 'A';
    drawCentered(&tinyFont, surface, 48, text, ink);
}

static long minuteNow(void) { return (long)(time(NULL) / 60); }
static void refreshClock(void) {
    time_t now = time(NULL);
    if (!clockIcon.memory || shownMinute == minuteNow()) return;
    shownMinute = minuteNow();
    drawTime(&clockIcon, localtime(&now));
    if (clockIcon.fine) drawTime(clockIcon.fine, localtime(&now));
}
static void tickClock(void) { if (clockIcon.memory && shownMinute != minuteNow()) redrawWindow(shelf); }

static void drawIcon(const Surface *surface, const Item *item, int left, int top, int size) {
    const Surface *icon = size > item->icon.width && item->icon.fine ? item->icon.fine : &item->icon;
    if (!icon->memory) return;
    struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, icon, surface, left, top);
    picture->destinationWidth = picture->destinationHeight = (int16_t)size;
}

// A small window with the icon of its program in it.
static void drawKept(const Surface *surface, const Item *item, int left, int top, int size) {
    int height = size * 7 / 8, bar = size / 6, inner = size * 9 / 16, isPointed = item == underPointer;
    uint32_t radius = (uint32_t)size / 8;
    top += (size - height) / 2;
    fill(surface, left, top, size, height, isPointed ? COLOR_POINTED : COLOR_SLATE_BLUE)->cornerRadius = radius;
    fill(surface, left + 2, top + 2, size - 4, height - 4, COLOR_PAPER)->cornerRadius = radius - 2;
    fill(surface, left + 2, top + bar, size - 4, 1, isPointed ? COLOR_POINTED : COLOR_SLATE_BLUE);
    drawIcon(surface, item, left + (size - inner) / 2, top + bar + (height - bar - inner) / 2, inner);
}

// Moves the item on and draws it; whether it goes on moving.
static int drawItem(const Surface *surface, Item *item, int position, double mostPoints, int out, uint32_t now) {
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
    if (item == pressed && isArranging()) target = heldLeft;
    item->x = target;
    double wantedLift = item == underPointer ? HOVER_LIFT : 0;
    item->lift += (wantedLift - item->lift) * 0.35;
    if (fabs(wantedLift - item->lift) < 0.3 || !systemSettings.hasMovement) item->lift = wantedLift; else isMoving = 1;

    int isSunk = item == pressed && item == underPointer && !hasDragged;
    double grown = item->lift + rise / 5 - (isSunk ? 4 : 0);
    int size = iconSize + (int)(grown + 0.5), center = (int)(item->x + SLOT_WIDTH / 2.0 + 0.5);
    int depth = SHELF_HEIGHT - scaled(9) - size - (iconSize - size) / 2 + (int)(item->lift + rise + 0.5) - (isSunk ? 3 : 0) - out;
    int lineHeight = scaled(4), lineDepth = scaled(11) - lineHeight - out;
    Rectangle icon = placed(center - size / 2, depth, size, size);
    if (item->isInFront) {      // a light on the shelf; with all its opacity a fill would take the shelf's place and leave a hole
        Rectangle lit = placed(center - scaled(33), scaled(5) - out, 2 * scaled(33), SHELF_HEIGHT - 2 * scaled(5));
        struct X51DrawCommand *light = fill(surface, lit.x, lit.y, lit.width, lit.height, 0xFFFFFFFF);
        light->cornerRadius = (uint32_t)scaled(17);
        light->opacity = 42;
    }
    if (item->signalStart) {
        uint32_t elapsed = now - item->signalStart;
        if (elapsed >= START_PATIENCE) item->signalStart = 0;
        else { // rings of light, one after another
            for (int wave = 0; wave < 2; wave++) {
                double progress = fmod(elapsed / 900.0 + wave * 0.5, 1);
                int reach = (int)(scaled(26) * (1 + progress));
                struct X51DrawCommand *light = fill(surface, icon.x + size / 2 - reach, icon.y + size / 2 - reach, 2 * reach, 2 * reach, COLOR_ACCENT_WARM);
                light->cornerRadius = (uint32_t)reach;
                light->opacity = (uint32_t)((1 - progress) * 110);
            }
            isMoving = 1;
        }
    }
    if (item->serial) drawKept(surface, item, icon.x, icon.y, size); else drawIcon(surface, item, icon.x, icon.y, size);
    if (position >= appCount) return isMoving;
    int length = scaled(6 + (mostPoints > 0 ? (int)(item->points / mostPoints * 34) : 0));
    Rectangle whole = placed(center - scaled(20), lineDepth, 2 * scaled(20), lineHeight), part = placed(center - scaled(20), lineDepth, length, lineHeight);
    struct X51DrawCommand *groove = fill(surface, whole.x, whole.y, whole.width, whole.height, 0xFF0C1420);
    groove->cornerRadius = (uint32_t)lineHeight / 2;
    groove->opacity = 128;      // on the shelf, not in its place
    fill(surface, part.x, part.y, part.width, part.height, !item->runningCount ? 0xFF55627A : item == underPointer ? COLOR_POINTED : COLOR_RUNNING)->cornerRadius = (uint32_t)lineHeight / 2;
    return isMoving;
}

// Moves the shelf in or out; whether it goes on moving.
static int slide(uint32_t now) {
    if (!slideStart) slideStart = now ? now : 1;
    int elapsed = (int)(now - slideStart), length = systemSettings.hasMovement ? SLIDE_MILLISECONDS : 0;
    away = elapsed < 0 ? slideFrom : elapsed >= length ? isAway : slideFrom + (isAway - slideFrom) * eased(elapsed / (double)length);
    return elapsed < length;
}

static void drawDock(Window *window) {
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    double mostPoints = 0;
    int isMoving = slide(now), out = (int)(away * (SHELF_HEIGHT + 30));
    Rectangle drawn = intersection(placed(shelfLeft - 90, 0, shelfWidth + 180, isUpright() ? SIDE_DEPTH : SHELF_HEIGHT + ROOM_ABOVE), (Rectangle){ 0, 0, window->width, window->height });
    if (!window->needsEverything) window->changed = unionOf(drawn, lastDrawn);     // it may have been larger
    lastDrawn = drawn;
    refreshClock();
    fill(surface, window->changed.x, window->changed.y, window->changed.width, window->changed.height, 0);
    drawShelf(surface, out);
    for (int index = 0; index < appCount; index++) if (items[index].points > mostPoints) mostPoints = items[index].points;
    // Those that pass over the others come last, and so does the one that is dragged.
    for (int rising = 0; rising < 2; rising++) for (int index = 0; index <= powerPlace(); index++) {
        int isAbove = (items[index].moveStart && items[index].isRising) || (isArranging() && &items[index] == pressed);
        if (isAbove == rising) isMoving |= drawItem(surface, &items[index], index, mostPoints, out, now);
    }
    if (menuIsOpen) drawMenu(surface);
    else if (underPointer && !underPointer->moveStart) drawLabel(surface, underPointer, (int)(underPointer->x + SLOT_WIDTH / 2.0), SHELF_HEIGHT + 12 - out);
    Rectangle kept = systemSettings.dockOpacity < 100 && away == 0 ? placed(shelfLeft, 0, shelfWidth, SHELF_HEIGHT) : (Rectangle){ 0, 0, 0, 0 };
    if (edge != toldEdge || SHELF_HEIGHT != toldDepth || memcmp(&kept, &toldKept, sizeof kept) != 0) {
        if (window->isOpen) { settlePanel(window, edge, SHELF_HEIGHT, kept); toldEdge = edge; toldDepth = SHELF_HEIGHT; toldKept = kept; } else isMoving = 1;    // the server does not know it yet
    }
    window->isAnimating = isMoving;
}

// MARK: - The power switch

static void restartMachine(Window *window, Button *button) { saveUse(); x51SwitchPower(X51PowerRestart); }
static void switchOff(Window *window, Button *button) { saveUse(); x51SwitchPower(X51PowerOff); }
static void closePower(Window *window) { powerWindow = NULL; closeWindow(window); }
static void stayOn(Window *window, Button *button) { closePower(window); }

#define POWER_DETAIL "Files and unsaved text are kept."

static void drawPower(Window *window) {
    fill(&window->surface, 0, 0, window->width, window->height, COLOR_PAPER);
    placeSurface(X51DrawBlend, &items[powerPlace()].icon, &window->surface, 18, 16);
    drawText(&textFont, &window->surface, 98, 20, "Leave X51?", COLOR_INK);
    drawText(&smallFont, &window->surface, 98, 48, POWER_DETAIL, COLOR_INK_QUIET);
}

static void askAboutPower(void) {
    if (powerWindow) return;
    static const char *const labels[] = { "Stay", "Restart", "Switch Off" };
    static void (*const actions[])(Window *window, Button *button) = { stayOn, restartMachine, switchOff };
    int width = 98 + textWidth(&smallFont, POWER_DETAIL) + 18, each = 0;
    for (int index = 0; index < 3; index++) if (buttonWidth(labels[index]) > each) each = buttonWidth(labels[index]);
    if (width < 3 * each + 54) width = 3 * each + 54;
    each = (width - 54) / 3;
    powerWindow = createWindow("Power", width, 142, 0);
    powerWindow->x = (screenWidth - width) / 2;
    powerWindow->y = 260;
    powerWindow->draw = drawPower;
    powerWindow->closeWanted = closePower;
    for (int index = 0; index < 3; index++) addButton(powerWindow, 18 + index * (each + 9), 96, each, 30, labels[index], actions[index]);
}

// MARK: - Size and hiding

// The part of the edge there is for the shelf: not where the main menu and the basket usually are.
static int roomStart(void) { return SHELF_MARGIN + (edge == DockAtLeft ? MENU_CORNER_HEIGHT : edge == DockAtTop ? MENU_CORNER_WIDTH : 0); }
static int roomEnd(void) { return (isUpright() ? screenHeight : screenWidth) - SHELF_MARGIN - (edge == DockAtRight ? BASKET_CORNER : 0); }

static void takePlace(void) { // in the middle of the edge, if there is room
    shelfLeft = ((isUpright() ? screenHeight : screenWidth) - shelfWidth) / 2;
    if (shelfLeft + shelfWidth > roomEnd()) shelfLeft = roomEnd() - shelfWidth;
    if (shelfLeft < roomStart()) shelfLeft = roomStart();
    for (int index = 0; index <= powerPlace(); index++) { items[index].x = slotLeft(index); items[index].moveStart = 0; }
}

// Takes the wanted size, or the largest that there is room for.
static void takeIconSize(int wanted) {
    iconSize = wanted > DOCK_LARGEST_ICON ? DOCK_LARGEST_ICON : wanted < DOCK_SMALLEST_ICON ? DOCK_SMALLEST_ICON : wanted;
    do shelfWidth = 2 * SHELF_PADDING + (powerPlace() + 1) * SLOT_WIDTH + DIVIDER_WIDTH;
    while (shelfWidth > roomEnd() - roomStart() && iconSize > DOCK_SMALLEST_ICON && iconSize--);
    takePlace();
}

static void considerHiding(void) {
    int isLeaving = edge != systemSettings.dockEdge;    // for another edge, where it comes in again
    int wantsAway = isLeaving || (systemSettings.dockHides && !pointerIsInside && !menuIsOpen && !isScaling && !isArranging());
    if (wantsAway == isAway) return;
    isAway = wantsAway;
    slideFrom = away;
    slideStart = x51Milliseconds() + (wantsAway && !isLeaving ? HIDING_DELAY : 0);
    if (!slideStart) slideStart = 1;
    redrawWindow(shelf);
}

static void changeEdge(void) { // while it is out of sight
    stopRepeating(changeEdge);
    edge = systemSettings.dockEdge;
    underPointer = pressed = NULL;
    pointerIsInside = isOnDivider = isScaling = hasDragged = menuIsOpen = 0;
    menuRow = -1;
    takeIconSize(systemSettings.dockIconSize);
    lastDrawn = (Rectangle){ 0, 0, windowWidth(), windowHeight() };
    if (shelf->width != windowWidth() || shelf->height != windowHeight()) resizeWindow(shelf, windowWidth(), windowHeight());
    redrawWindow(shelf);
    considerHiding();
}

static void closeMenu(Window *window) { // the server asks for it when something else is clicked
    if (!menuIsOpen) return;
    menuIsOpen = 0;
    menuRow = -1;
    redrawWindow(window);
    considerHiding();
    settleOrder();
}

static void changeNumber(const char *name, int number) {
    char text[16];
    snprintf(text, sizeof text, "%d", number);
    changeSystemSetting(name, text);
}

// MARK: - The pointer

static int isIn(Rectangle frame, int x, int y) { return !isEmpty(intersection(frame, (Rectangle){ x, y, 1, 1 })); }

static Item *itemAt(int x, int y) {
    int along = alongAt(x, y);
    if (depthAt(x, y) >= SHELF_HEIGHT) return NULL;
    for (int index = 0; index <= powerPlace(); index++) if (along >= items[index].x && along < items[index].x + SLOT_WIDTH) return &items[index];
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

static void openMenu(Window *window, const char *program) {
    strlcpy(menuProgram, program, sizeof menuProgram);
    menuIsOpen = 1;
    redrawWindow(window);
}

static void chooseFromMenu(Window *window, int row) {
    closeMenu(window);
    Item *program = findItem(menuProgram);      // closing may have moved it
    if (!program) {
        if (row == 0) changeNumber("dockHides", !systemSettings.dockHides); else putAllBack();
    } else if (row == 0) startProgram(program);
    else if (program->isRemoved) keepProgram(program);
    else removeProgram(program);
}

static int canArrange(const Item *item) { return systemSettings.dockOrder == DockByYou && item < items + appCount && strcmp(item->name, "Files") != 0; }

// The dragged program follows the pointer, and those it passes make room.
static void arrange(int along) {
    int first = strcmp(items[0].name, "Files") == 0, place = (int)(pressed - items);
    heldLeft = fmin(fmax(grabLeft + along - grabAlong, slotLeft(first)), slotLeft(appCount - 1));
    int wanted = (int)((heldLeft - slotLeft(0)) / SLOT_WIDTH + 0.5), step = wanted > place ? 1 : -1;
    uint32_t now = x51Milliseconds();
    for (; place != wanted; place += step) {
        Item passed = items[place + step];
        items[place + step] = items[place];
        items[place] = passed;
        moveItem(place, 0, now);
    }
    underPointer = pressed = &items[wanted];
    redrawWindow(shelf);
}

static void endArranging(void) {
    int place = (int)(pressed - items);
    pressed = underPointer = NULL;
    moveItem(place, 0, x51Milliseconds());      // from where it was let go into its slot
    savePlaces();
    redrawWindow(shelf);
    considerHiding();
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    int along = alongAt(x, y), depth = depthAt(x, y), isPresent = kind != WindowPointerLeft, wasOnDivider = isOnDivider, oldRow = menuRow;
    pointerIsInside = isPresent && along >= shelfLeft && along < shelfLeft + shelfWidth;
    menuRow = isPresent && menuIsOpen && isIn(menuFrame(), x, y) ? (y - menuFrame().y) / MENU_ROW_HEIGHT : -1;
    isOnDivider = isPresent && isIn(placed(dividerCenter() - DIVIDER_REACH, 0, 2 * DIVIDER_REACH, SHELF_HEIGHT), x, y);
    if (isOnDivider != wasOnDivider || menuRow != oldRow) redrawWindow(window);
    considerHiding();
    if (isScaling) {
        if (iconSize != grabSize + depth - grabDepth) { takeIconSize(grabSize + depth - grabDepth); redrawWindow(window); }
        if (kind == WindowButtonUp) { isScaling = 0; changeNumber("dockIconSize", iconSize); considerHiding(); }
        return;
    }
    if (pressed && kind == WindowPointerMoved && !hasDragged && canArrange(pressed) && abs(along - grabAlong) > DRAG_THRESHOLD) hasDragged = 1;
    if (isArranging()) {
        arrange(along);
        if (kind == WindowButtonUp) endArranging();
        return;
    }
    Item *item = isPresent && !isOnDivider && !menuIsOpen ? itemAt(x, y) : NULL;
    if (menuIsOpen) {
        if (kind == WindowButtonDown && menuRow < 0) closeMenu(window);
        if (kind == WindowButtonUp && menuRow >= 0) chooseFromMenu(window, menuRow);
    } else if (kind == WindowButtonDown && isOnDivider) {
        if (button == 0) { isScaling = 1; grabDepth = depth; grabSize = iconSize; } else openMenu(window, "");
        redrawWindow(window);
    } else if (kind == WindowButtonDown && button != 0 && item && item < items + appCount && strcmp(item->name, "Files") != 0) { // Files always stays
        openMenu(window, item->name);
        item = NULL;
    }
    if (item != underPointer) { underPointer = item; redrawWindow(window); }
    if (kind == WindowButtonDown) {
        pressed = item;
        hasDragged = 0;
        grabAlong = along;
        if (item) grabLeft = item->x;
        redrawWindow(window);
    }
    if (kind == WindowButtonUp && pressed) {
        Item *chosen = pressed == item ? item : NULL;
        pressed = NULL;
        redrawWindow(window);
        if (!chosen) return;
        if (chosen == &items[powerPlace()]) askAboutPower();
        else if (chosen->serial) restoreWindow(chosen->serial);
        else if (chosen->runningCount && button == 0) tellServer(WindowActivate, chosen->name);
        else if (button != 0 || !chosen->signalStart) startProgram(chosen);     // the other button on Files opens one more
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
    for (int index = 0; index <= powerPlace(); index++) {
        items[index].icon = loadIcon(items[index].name);
        if (strcmp(items[index].name, "Clock") == 0) clockIcon = items[index].icon;
        if (!items[index].icon.memory) { fprintf(stderr, "dock: there is no icon for %s\n", items[index].name); exit(1); }
    }
    for (int index = appCount - 1; index >= 0; index--) if (items[index].isRemoved) takeOut(index);
}

static void takeDisplay(int width, int height) { // the server keeps the dock at its edge
    screenWidth = width;
    screenHeight = height;
    if (windowWidth() == shelf->width && windowHeight() == shelf->height) return;
    takeIconSize(systemSettings.dockIconSize);
    resizeWindow(shelf, windowWidth(), windowHeight());
}

// The user's own order begins as the one that is there.
static void startOwnOrder(void) {
    if (systemSettings.dockOrder != DockByYou) return;
    for (int index = 0; index < appCount; index++) if (items[index].place != NO_PLACE) return;
    savePlaces();
}

static void takeSettings(void) {
    if (!isScaling && systemSettings.dockIconSize != iconSize) takeIconSize(systemSettings.dockIconSize);
    stopRepeating(changeEdge);
    if (edge != systemSettings.dockEdge) repeatEvery(systemSettings.hasMovement ? SLIDE_MILLISECONDS + 80 : 1, changeEdge);
    considerHiding();
    startOwnOrder();
    settleOrder();
    redrawWindow(shelf);
}

int main(void) {
    startApplication(NULL);
    if (loadFont(&tinyFont, "/System/Fonts/MeridianTiny") < 0) tinyFont = smallFont;
    struct X51DisplayInformation display = readDisplay();
    findPrograms();
    screenWidth = (int)display.width;
    screenHeight = (int)display.height;
    edge = systemSettings.dockEdge;
    takeIconSize(systemSettings.dockIconSize);
    isAway = systemSettings.dockHides;
    shelf = createWindow("Dock", windowWidth(), windowHeight(), WindowStylePanel | WindowStyleStays);
    shelf->x = edge == DockAtRight ? screenWidth - SIDE_DEPTH : 0;
    shelf->y = edge == DockAtBottom ? screenHeight - WINDOW_DEPTH : 0;
    shelf->draw = drawDock;
    shelf->pointerEvent = followPointer;
    shelf->closeWanted = closeMenu;
    watchPrograms(hearOfProgram);
    watchSystemSettings(takeSettings);
    watchDisplay(takeDisplay);
    repeatEvery(5000, saveUse);
    repeatEvery(1000, tickClock);
    runApplication();
    return 0;
}
