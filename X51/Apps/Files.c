// Files: the desktop, which is the user's home with its icons where they were put, and
// windows that show folders as they are now or as they were in any of the volume's layers.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "Toolkit.h"

#define PATH_SIZE X51_LONGEST_PATH
#define NAME_SIZE 116
#define FILES_PORT "files"
#define LAYERS_PATH "/" X51_LAYERS_DIRECTORY
#define VERSIONS_PATH "/" X51_VERSIONS_DIRECTORY

#define TILE_WIDTH 96
#define TILE_HEIGHT 100
#define ICON_SIZE 52
#define ICON_TOP 6
#define LABEL_TOP 60
#define LINE_SPACING (nameFont->cellHeight - 1)
#define SNAP_REACH 24
#define ICONS_TOP 184           // on the desktop, clear of the main menu in its corner
#define AUTOMATIC_GAP 8         // icons nobody has placed stand apart, so that they are not joined

#define HEADER_HEIGHT 38
#define STRIP_HEIGHT 48         // the line of layers along the bottom
#define CONTENT_MARGIN 10
#define APPEAR_MILLISECONDS 170
#define DOUBLE_CLICK_MILLISECONDS 500

#define BASKET_ENTRY "Basket/"  // its name among the entries, which no file can have

static Font fineFont, middleFont;
static const Font *nameFont = &smallFont;   // for the names under icons

typedef enum { SameAsNow, ChangedSince, GoneSince } Difference;

typedef struct {
    char name[NAME_SIZE];
    uint32_t kind, node, size, modifiedTime, permissions;
    int isBasket;               // the basket, which stands on the desktop
    int x, y;                   // its tile's corner
    double shownX, shownY;      // on the way there
    uint32_t appearStart;       // 0: fully there
    int isSelected, isCarried;
    Difference difference;      // between a layer and now
    const Surface *icon;
    uint32_t drawnState;        // what the desktop last drew for it, and where
    Rectangle drawnFrame;
} Entry;

typedef struct { int x, y; } Place;
#define GHOST_LIMIT 48

typedef struct View {
    Window *window;
    int isDesktop;
    char path[PATH_SIZE];       // as it is now ...
    char layer[48];             // ... or in this layer; empty: now
    int isMissing;
    Entry *entries;
    int count;
    double scroll;
    int wantedScroll;
    Button *upButton;

    // The held button.
    enum { HoldNothing, HoldEntry, HoldGroup, HoldBand, HoldKnob } hold;
    char heldName[NAME_SIZE], clickedName[NAME_SIZE];
    uint32_t clickedTime;
    int holdX, holdY, bandX, bandY, isDoubleClick;

    char hoverName[NAME_SIZE];  // the folder something is held over
    Place ghosts[GHOST_LIMIT];  // where it would go on the desktop
    int ghostCount;

    int isRenaming, caret;
    char renamedName[NAME_SIZE], typedName[NAME_SIZE];

    Rectangle dirty, lastBand, lastGhosts;
    struct View *next;
} View;

// A window that shows what is in one file.
typedef struct Look {
    Window *window;
    char path[PATH_SIZE];
    struct X51FileInformation information;
    char *text;
    int length;
    int *lineStarts, lineCount, topLine;
    // One that goes through the older versions of a file. `path` is then the one in sight.
    char original[PATH_SIZE];   // the file; empty for any other window
    struct X51FileVersion *versions;    // oldest first
    int versionCount, chosen;   // the number of versions: now
    int isGone;
    Button *backButton;
    struct Look *next;
} Look;

static View *desktop, *allViews;
static Look *allLooks;
static char home[PATH_SIZE], basket[PATH_SIZE];
static int basketIsFull;
static uint32_t lastChangeCount;
static struct X51LayerInformation layers[10];
static int layerCount;

// MARK: - Paths

static void joinPath(char result[PATH_SIZE], const char *directory, const char *name) {
    snprintf(result, PATH_SIZE, "%s/%s", strcmp(directory, "/") ? directory : "", name);
}

static const char *nameIn(const char *path) { const char *slash = strrchr(path, '/'); return slash ? slash + 1 : path; }

static void directoryOf(const char *path, char result[PATH_SIZE]) {
    size_t length = (size_t)(nameIn(path) - path);
    snprintf(result, PATH_SIZE, "%.*s", (int)(length > 1 ? length - 1 : 1), path);
}

// Whether `path` is `directory` or something in it.
static int isWithin(const char *path, const char *directory) {
    size_t length = strlen(directory);
    if (strcmp(directory, "/") == 0) return 1;
    return strncmp(path, directory, length) == 0 && (path[length] == '/' || !path[length]);
}

static int isInLayer(const char *path) { return isWithin(path, LAYERS_PATH) && strcmp(path, LAYERS_PATH) != 0; }

static int exists(const char *path) { struct X51FileInformation information; return x51FileInformation(path, &information, 0) == 0; }

// Parts "/Layers/NAME/Home" into the layer and the path in it.
static void splitLayer(const char *whole, char path[PATH_SIZE], char layer[48]) {
    layer[0] = 0;
    strlcpy(path, whole, PATH_SIZE);
    if (!isInLayer(whole)) return;
    const char *name = whole + strlen(LAYERS_PATH) + 1;
    size_t length = strcspn(name, "/");
    snprintf(layer, 48, "%.*s", (int)length, name);
    strlcpy(path, name[length] ? name + length : "/", PATH_SIZE);
}

static void directoryPath(const View *view, char result[PATH_SIZE]) {
    if (view->layer[0]) snprintf(result, PATH_SIZE, LAYERS_PATH "/%s%s", view->layer, strcmp(view->path, "/") ? view->path : "");
    else strlcpy(result, view->path, PATH_SIZE);
}

static void entryPath(const View *view, const Entry *entry, char result[PATH_SIZE]) {
    char directory[PATH_SIZE];
    if (entry->isBasket) { strlcpy(result, basket, PATH_SIZE); return; }
    directoryPath(view, directory);
    joinPath(result, directory, entry->name);
}

static void describeSize(char text[24], uint32_t bytes) {
    if (bytes < 1024) snprintf(text, 24, "%u bytes", bytes);
    else if (bytes < 1048576) snprintf(text, 24, "%u KB", (bytes + 1023) / 1024);
    else snprintf(text, 24, "%u.%u MB", bytes >> 20, (bytes >> 10) % 1024 * 10 / 1024);
}

static void describeTime(char *text, size_t capacity, uint32_t seconds) {
    time_t moment = (time_t)seconds;
    strftime(text, capacity, "%e %b %Y %H:%M", localtime(&moment));
}

// MARK: - Notices

static void showFailure(const char *path, int status) {
    char title[320];
    snprintf(title, sizeof title, "%.250s", nameIn(path));
    showNotice(title, strerror(-status));
}

// MARK: - Icons

static const Surface *findIcon(const char *name) {
    static struct { char name[32]; Surface icon; } known[32];
    static int knownCount;
    for (int index = 0; index < knownCount; index++) if (strcmp(known[index].name, name) == 0) return &known[index].icon;
    if (knownCount == 32) return &known[0].icon;
    strlcpy(known[knownCount].name, name, sizeof known[0].name);
    known[knownCount].icon = loadIcon(name);
    if (!known[knownCount].icon.memory) { fprintf(stderr, "Files: there is no icon for %s\n", name); exit(1); }
    return &known[knownCount++].icon;
}

static const Surface *iconFor(const char *directory, const Entry *entry) {
    if (entry->isBasket) return findIcon(basketIsFull ? "FullBasket" : "Basket");
    if (entry->kind == X51KindDirectory) return findIcon(strcmp(directory, LAYERS_PATH) == 0 || (strcmp(directory, "/") == 0 && (strcmp(entry->name, X51_LAYERS_DIRECTORY) == 0 || strcmp(entry->name, X51_VERSIONS_DIRECTORY) == 0)) ? "Layer" : "Folder");
    if (strcmp(directory, "/Apps") == 0) return findIcon(entry->name);
    return findIcon(entry->kind == X51KindFile && entry->permissions & 0111 ? "Program" : "Document");
}

// MARK: - The desktop's places

static int areaWidth(void) { return desktop->window->width - TILE_WIDTH; }
static int areaHeight(void) { return desktop->window->height - TILE_HEIGHT; }
static int limited(int value, int least, int most) { return value > most ? most : value < least ? least : value; }

static int tilesOverlap(int x, int y, int otherX, int otherY) { return abs(x - otherX) < TILE_WIDTH && abs(y - otherY) < TILE_HEIGHT; }

// An icon that stays where it is while others are carried.
static int isObstacle(const Entry *entry, const Entry *placed) { return entry != placed && !entry->isCarried; }

static int isFree(int x, int y, const Entry *placed, const Place *others, int otherCount) {
    for (int index = 0; index < desktop->count; index++) {
        const Entry *entry = &desktop->entries[index];
        if (isObstacle(entry, placed) && tilesOverlap(x, y, entry->x, entry->y)) return 0;
    }
    for (int index = 0; index < otherCount; index++) if (tilesOverlap(x, y, others[index].x, others[index].y)) return 0;
    return 1;
}

// The free place nearest to `place`; it stays as it is if there is none.
static Place nearestFree(Place place, const Entry *placed, const Place *others, int otherCount) {
    place.x = limited(place.x, 0, areaWidth());
    place.y = limited(place.y, 0, areaHeight());
    if (isFree(place.x, place.y, placed, others, otherCount)) return place;
    Place best = place;
    int bestDistance = 0x7FFFFFFF;
    for (int y = 0; y <= areaHeight(); y += 10) for (int x = 0; x <= areaWidth(); x += 12) {
        int distance = (x - place.x) * (x - place.x) + (y - place.y) * (y - place.y);
        if (distance < bestDistance && isFree(x, y, placed, others, otherCount)) { bestDistance = distance; best = (Place){ x, y }; }
    }
    return best;
}

// Moves the places, all alike, so that one of them stands exactly beside, above or below an
// icon it is near to. Then each goes where there is room.
static void snapPlaces(Place *places, int count) {
    int bestX = 0, bestY = 0, bestDistance = 0x7FFFFFFF;
    for (int moved = 0; moved < count; moved++) for (int index = 0; index < desktop->count; index++) {
        const Entry *entry = &desktop->entries[index];
        if (!isObstacle(entry, NULL)) continue;
        static const Place sides[4] = { { TILE_WIDTH, 0 }, { -TILE_WIDTH, 0 }, { 0, TILE_HEIGHT }, { 0, -TILE_HEIGHT } };
        for (int side = 0; side < 4; side++) {
            int moveX = entry->x + sides[side].x - places[moved].x, moveY = entry->y + sides[side].y - places[moved].y, distance = abs(moveX) + abs(moveY);
            if (abs(moveX) > SNAP_REACH || abs(moveY) > SNAP_REACH || distance >= bestDistance) continue;
            int fits = 1;
            for (int other = 0; other < count && fits; other++) {
                int x = places[other].x + moveX, y = places[other].y + moveY;
                fits = x >= 0 && y >= 0 && x <= areaWidth() && y <= areaHeight() && isFree(x, y, NULL, NULL, 0);
            }
            if (fits) { bestDistance = distance; bestX = moveX; bestY = moveY; }
        }
    }
    for (int moved = 0; moved < count; moved++) {
        places[moved].x += bestX;
        places[moved].y += bestY;
        places[moved] = nearestFree(places[moved], NULL, places, moved);
    }
}

static int areJoined(const Entry *a, const Entry *b) {
    return (a->y == b->y && abs(a->x - b->x) == TILE_WIDTH) || (a->x == b->x && abs(a->y - b->y) == TILE_HEIGHT);
}

static Place basketCorner(void) { return (Place){ areaWidth() - 16, areaHeight() - 16 }; }

static void savePlace(const Entry *entry) {
    char text[32], path[PATH_SIZE];
    snprintf(text, sizeof text, "%d %d", entry->x, entry->y);
    if (entry->isBasket) {
        Place corner = basketCorner();
        if (entry->x == corner.x && entry->y == corner.y) forgetSetting("Files", "wastebasket"); else saveSetting("Files", "wastebasket", text);
        return;
    }
    joinPath(path, home, entry->name);
    x51SetAttribute(path, "position", text, strlen(text)); // a file that may not be changed is placed anew each time
}

// The place an icon was given, which may lie outside a screen that is smaller now.
static int loadPlace(const Entry *entry, Place *place) {
    char text[32] = "", path[PATH_SIZE], *end;
    int length;
    if (entry->isBasket) length = loadSetting("Files", "wastebasket", text, sizeof text);
    else {
        joinPath(path, home, entry->name);
        length = x51GetAttribute(path, "position", text, sizeof text - 1);
        text[length < 0 ? 0 : limited(length, 0, sizeof text - 1)] = 0;
    }
    if (length <= 0) return 0;
    place->x = (int)strtol(text, &end, 10);
    place->y = (int)strtol(end, NULL, 10);
    return 1;
}

static int isInArea(Place place) { return place.x >= 0 && place.y >= 0 && place.x <= areaWidth() && place.y <= areaHeight(); }

// Gives an icon its place: where it was put, or the first gap at the left. One put where the
// screen does not reach is shown in it for now and keeps its place for a larger one.
static void placeEntry(Entry *entry) {
    Place place;
    if (loadPlace(entry, &place)) {
        Place found = nearestFree(place, entry, NULL, 0);
        entry->x = found.x;
        entry->y = found.y;
        if (isInArea(place) && (found.x != place.x || found.y != place.y)) savePlace(entry);
        return;
    }
    if (entry->isBasket) { // in the corner, until it is put elsewhere
        Place corner = nearestFree(basketCorner(), entry, NULL, 0);
        entry->x = corner.x;
        entry->y = corner.y;
        return;
    }
    entry->x = 20;
    entry->y = ICONS_TOP;
    for (int column = 0, isPlaced = 0; column < 11 && !isPlaced; column++) {
        for (int y = ICONS_TOP; y <= areaHeight() - 20 && !isPlaced; y += TILE_HEIGHT + AUTOMATIC_GAP) {
            int x = 20 + column * (TILE_WIDTH + AUTOMATIC_GAP);
            if (isFree(x, y, entry, NULL, 0)) { entry->x = x; entry->y = y; isPlaced = 1; }
        }
    }
    savePlace(entry);
}

// Places the icons that have shownX below 0: first those whose place is on the screen, so
// that the others go around them.
static void placeNewEntries(View *view) {
    for (int index = 0; index < view->count; index++) if (view->entries[index].shownX < 0) view->entries[index].x = view->entries[index].y = -4 * TILE_WIDTH;
    for (int isSecondTime = 0; isSecondTime < 2; isSecondTime++) for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        Place place;
        if (entry->shownX < 0 && entry->x < 0 && (isSecondTime || (loadPlace(entry, &place) && isInArea(place)))) placeEntry(entry);
    }
}

// The screen has another size: every icon goes where it belongs on it, from where it is.
static void placeAgain(Window *window) {
    for (int index = 0; index < desktop->count; index++) desktop->entries[index].shownX -= 100000;
    placeNewEntries(desktop);
    for (int index = 0; index < desktop->count; index++) desktop->entries[index].shownX += 100000;
}

// MARK: - Reading folders

static int compareEntries(const void *left, const void *right) {
    const Entry *first = left, *second = right;
    int firstIsFolder = first->kind == X51KindDirectory, secondIsFolder = second->kind == X51KindDirectory;
    if (firstIsFolder != secondIsFolder) return secondIsFolder - firstIsFolder;
    int order = strcasecmp(first->name, second->name);
    return order ? order : strcmp(first->name, second->name);
}

static Entry *findEntry(const View *view, const char *name) {
    for (int index = 0; index < view->count && name[0]; index++) if (strcmp(view->entries[index].name, name) == 0) return &view->entries[index];
    return NULL;
}

static int columnsOf(const View *view) { int columns = (view->window->width - 2 * CONTENT_MARGIN - 8) / TILE_WIDTH; return columns > 0 ? columns : 1; }
static int contentHeight(const View *view) { return (view->count + columnsOf(view) - 1) / columnsOf(view) * TILE_HEIGHT + 2 * CONTENT_MARGIN; }
static int visibleHeight(const View *view) { return view->window->height - HEADER_HEIGHT - STRIP_HEIGHT; }

static void scrollTo(View *view, int position) {
    int most = contentHeight(view) - visibleHeight(view);
    view->wantedScroll = limited(position, 0, most > 0 ? most : 0);
    redrawWindow(view->window);
}

static void layOut(View *view) {
    if (view->isDesktop) return;
    int columns = columnsOf(view);
    for (int index = 0; index < view->count; index++) {
        view->entries[index].x = CONTENT_MARGIN + index % columns * TILE_WIDTH;
        view->entries[index].y = CONTENT_MARGIN + index / columns * TILE_HEIGHT;
    }
    scrollTo(view, view->wantedScroll);
}

static Difference compareWithNow(const View *view, const Entry *entry) {
    char path[PATH_SIZE];
    struct X51FileInformation now;
    joinPath(path, view->path, entry->name);
    if (x51FileInformation(path, &now, 0) < 0) return GoneSince;
    if (entry->kind == X51KindDirectory) return SameAsNow;
    return now.size != entry->size || now.modifiedTime != entry->modifiedTime || now.kind != entry->kind ? ChangedSince : SameAsNow;
}

// Reads the folder again. Icons that were there stay as they were; new ones grow in.
static void scan(View *view) {
    char directory[PATH_SIZE], path[PATH_SIZE];
    Entry *found = NULL;
    int count = 0, hasChanged = 0, wasMissing = view->isMissing;
    uint32_t now = x51Milliseconds();
    directoryPath(view, directory);
    DIR *opened = opendir(directory);
    struct dirent *listed;
    view->isMissing = !opened;
    for (int isBasketNext = view->isDesktop;;) {
        Entry entry = { 0 };
        if (isBasketNext) {
            isBasketNext = 0;
            entry.isBasket = 1;
            entry.kind = X51KindDirectory;
            strlcpy(entry.name, BASKET_ENTRY, sizeof entry.name);
        } else {
            if (!opened || !(listed = readdir(opened))) break;
            if (listed->d_name[0] == '.') continue;
            struct X51FileInformation information;
            strlcpy(entry.name, listed->d_name, sizeof entry.name);
            joinPath(path, directory, entry.name);
            if (x51FileInformation(path, &information, 1) < 0 && x51FileInformation(path, &information, 0) < 0) continue;
            entry.kind = information.kind;
            entry.node = information.node;
            entry.size = information.size;
            entry.modifiedTime = information.modifiedTime;
            entry.permissions = information.permissions;
        }
        const Entry *before = findEntry(view, entry.name);
        for (int index = 0; index < view->count && !before && entry.node; index++) if (view->entries[index].node == entry.node) before = &view->entries[index]; // renamed
        entry.icon = iconFor(directory, &entry);
        if (view->layer[0]) entry.difference = compareWithNow(view, &entry);
        if (before) {
            hasChanged |= before->size != entry.size || before->modifiedTime != entry.modifiedTime || before->kind != entry.kind || before->icon != entry.icon
                || before->difference != entry.difference || strcmp(before->name, entry.name) != 0;
            entry.x = before->x; entry.y = before->y;
            entry.shownX = before->shownX; entry.shownY = before->shownY;
            entry.appearStart = before->appearStart;
            entry.isSelected = before->isSelected; entry.isCarried = before->isCarried;
            entry.drawnState = before->drawnState; entry.drawnFrame = before->drawnFrame;
            if (view->isDesktop && before->node != entry.node) entry.shownX = -1; // another file under the name: find its place
        } else {
            hasChanged = 1;
            entry.shownX = -1;
            entry.appearStart = now ? now : 1;
        }
        Entry *grown = realloc(found, (size_t)(count + 1) * sizeof *found);
        if (!grown) break;
        found = grown;
        found[count++] = entry;
    }
    if (opened) closedir(opened);
    if (count) qsort(found, (size_t)count, sizeof *found, compareEntries);
    for (int index = 0; index < view->count; index++) view->dirty = unionOf(view->dirty, view->entries[index].drawnFrame);
    hasChanged |= count != view->count || wasMissing != view->isMissing;
    free(view->entries);
    view->entries = found;
    view->count = count;
    if (view->isDesktop) placeNewEntries(view);
    layOut(view);
    for (int index = 0; index < count; index++) if (found[index].shownX < 0) { found[index].shownX = found[index].x; found[index].shownY = found[index].y; }
    if (hasChanged) redrawWindow(view->window);
}

static void updateTitle(View *view) {
    char title[PATH_SIZE + 64];
    const char *name = strcmp(view->path, "/") == 0 ? "Volume" : strcmp(view->path, basket) == 0 ? "Basket" : nameIn(view->path);
    if (view->layer[0]) snprintf(title, sizeof title, "%s, %s", name, view->layer); else strlcpy(title, name, sizeof title);
    retitleWindow(view->window, title);
    directoryPath(view, title);
    rememberWindow(view->window, title);
}

static void readLayers(void) {
    layerCount = 0;
    while (layerCount < 10 && x51LayerAt((uint32_t)layerCount, &layers[layerCount]) == 1) layerCount++;
}

static void readBasket(void) {
    DIR *directory = opendir(basket);
    basketIsFull = directory && readdir(directory) != NULL;
    if (directory) closedir(directory);
}

static void refreshVersions(void);

static void rescanAll(void) {
    struct X51VolumeInformation volume;
    if (x51VolumeInformation(&volume) == 0) lastChangeCount = volume.changeCount;
    int layersBefore = layerCount;
    readLayers();
    readBasket();
    for (View *view = allViews; view; view = view->next) {
        scan(view);
        if (layersBefore != layerCount) redrawWindow(view->window);
    }
    refreshVersions();
}

static void watchVolume(void) {
    struct X51VolumeInformation volume;
    if (x51VolumeInformation(&volume) < 0 || volume.changeCount == lastChangeCount) return;
    for (View *view = allViews; view; view = view->next) if (view->hold != HoldNothing) return; // later
    rescanAll();
}

// MARK: - Moving and copying

enum { ChoiceReplace, ChoiceKeepBoth, ChoiceCancel, ChoiceAsk };

typedef struct { char *path; int hasPlace; Place place; } TransferItem;
static struct { TransferItem *items; int count; char target[PATH_SIZE]; int copies; } transfer;

static void beginTransfer(const char *target, int copies) {
    for (int index = 0; index < transfer.count; index++) free(transfer.items[index].path);
    transfer.count = 0;
    strlcpy(transfer.target, target, sizeof transfer.target);
    transfer.copies = copies;
}

static void addToTransfer(const char *path, const Place *place) {
    TransferItem *grown = realloc(transfer.items, (size_t)(transfer.count + 1) * sizeof *grown);
    if (!grown) return;
    transfer.items = grown;
    transfer.items[transfer.count++] = (TransferItem){ strdup(path), place != NULL, place ? *place : (Place){ 0, 0 } };
}

// A name like it that is not taken: "note.txt", "note 2.txt", "note 3.txt".
static void findFreeName(const char *directory, const char *name, char result[PATH_SIZE]) {
    const char *dot = strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    joinPath(result, directory, name);
    for (int number = 2; exists(result); number++) {
        char tried[NAME_SIZE + 16];
        snprintf(tried, sizeof tried, "%.*s %d%.20s", stem > 90 ? 90 : stem, name, number, name + stem);
        joinPath(result, directory, tried);
    }
}

static int discard(const char *path) {
    char place[PATH_SIZE], directory[PATH_SIZE];
    findFreeName(basket, nameIn(path), place);
    if (rename(path, place) < 0) return -errno;
    directoryOf(path, directory);
    x51SetAttribute(place, "cameFrom", directory, strlen(directory));
    x51RemoveAttribute(place, "position");
    return 0;
}

static void settleAt(const char *path, Place place) { // on the desktop
    Entry *entry = strcmp(path, basket) == 0 ? findEntry(desktop, BASKET_ENTRY) : findEntry(desktop, nameIn(path));
    if (entry) {
        entry->x = place.x;
        entry->y = place.y;
        savePlace(entry);
        redrawWindow(desktop->window);
        return;
    }
    char text[32];
    snprintf(text, sizeof text, "%d %d", place.x, place.y);
    x51SetAttribute(path, "position", text, strlen(text));
}

static int transferOne(const TransferItem *item, int choice) {
    char directory[PATH_SIZE], destination[PATH_SIZE], unfinished[PATH_SIZE], position[32];
    const char *path = item->path, *target = transfer.target;
    directoryOf(path, directory);
    int isSamePlace = strcmp(directory, target) == 0, status = 0, positionLength = -1;
    if (strcmp(path, basket) == 0 || (isSamePlace && !transfer.copies)) {
        if (item->hasPlace) settleAt(path, item->place);
        return 0;
    }
    if (isWithin(target, path)) return -X51ErrorInvalid;
    if (strcmp(target, basket) == 0 && !transfer.copies) return discard(path);
    joinPath(destination, target, nameIn(path));
    if (exists(destination)) {
        if (isSamePlace || choice == ChoiceKeepBoth) findFreeName(target, nameIn(path), destination);
        else if (isWithin(path, destination)) return -X51ErrorInvalid;
    }
    if (transfer.copies) { // whole before it is seen under its name
        joinPath(unfinished, target, ".unfinished");
        if (exists(unfinished)) removeTree(unfinished);
        status = copyTree(path, unfinished);
        if (status < 0) { if (exists(unfinished)) removeTree(unfinished); return status; }
        path = unfinished;
    }
    if (exists(destination)) { // what is replaced can still be had back
        positionLength = x51GetAttribute(destination, "position", position, sizeof position);
        status = discard(destination);
    }
    if (status == 0 && rename(path, destination) < 0) status = -errno;
    if (status < 0) { if (transfer.copies) removeTree(unfinished); return status; }
    x51RemoveAttribute(destination, "cameFrom");
    x51RemoveAttribute(destination, "position");
    if (item->hasPlace) settleAt(destination, item->place);
    else if (positionLength > 0 && positionLength <= (int)sizeof position) x51SetAttribute(destination, "position", position, (size_t)positionLength);
    return 0;
}

static void runTransfer(int choice) {
    if (choice == ChoiceCancel) return;
    const char *taken = NULL;
    int takenCount = 0;
    for (int index = 0; choice == ChoiceAsk && index < transfer.count; index++) {
        char directory[PATH_SIZE], destination[PATH_SIZE];
        directoryOf(transfer.items[index].path, directory);
        joinPath(destination, transfer.target, nameIn(transfer.items[index].path));
        if (strcmp(directory, transfer.target) == 0 || strcmp(transfer.target, basket) == 0 || !exists(destination)) continue;
        taken = transfer.items[index].path;
        takenCount++;
    }
    if (taken) {
        static const char *const labels[] = { "Replace", "Keep Both", "Cancel" };
        char title[320];
        if (takenCount == 1) snprintf(title, sizeof title, "There is already a \"%.250s\" there.", nameIn(taken));
        else snprintf(title, sizeof title, "%d of these names are already there.", takenCount);
        askQuestion(title, "What is replaced goes to the basket.", labels, 3, runTransfer);
        return;
    }
    const char *failed = NULL;
    int failure = 0;
    for (int index = 0; index < transfer.count; index++) {
        int status = transferOne(&transfer.items[index], choice);
        if (status < 0 && !failed) { failed = transfer.items[index].path; failure = status; }
    }
    rescanAll();
    if (failed) showFailure(failed, failure);
}

// MARK: - Drawing icons

// The name in one or two lines no wider than a tile.
static void wrapName(const char *name, char lines[2][NAME_SIZE]) {
    const int width = TILE_WIDTH - 10;
    int length = 0, breakAt = 0;
    lines[1][0] = 0;
    for (; name[length]; length++) {
        snprintf(lines[0], NAME_SIZE, "%.*s", length + 1, name);
        if (textWidth(nameFont, lines[0]) > width) break;
        if (name[length] == ' ' || name[length] == '-' || name[length] == '.' || name[length] == '_') breakAt = length + (name[length] != '.');
    }
    if (!name[length]) { strlcpy(lines[0], name, NAME_SIZE); return; }
    if (breakAt < length / 2) breakAt = length;
    snprintf(lines[0], NAME_SIZE, "%.*s", breakAt, name);
    strlcpy(lines[1], name + breakAt + (name[breakAt] == ' '), NAME_SIZE);
    for (int kept = (int)strlen(lines[1]); textWidth(nameFont, lines[1]) > width && kept > 1; kept--) snprintf(lines[1], NAME_SIZE, "%.*s...", kept - 1, name + breakAt + (name[breakAt] == ' '));
}

static void drawTypedName(const Surface *surface, const View *view, int left, int top) {
    int offset = 0, width = TILE_WIDTH - 4;
    char beforeCaret[NAME_SIZE];
    snprintf(beforeCaret, sizeof beforeCaret, "%.*s", view->caret, view->typedName);
    int caretX = textWidth(nameFont, beforeCaret);
    if (caretX > width - 14) offset = caretX - width + 14;
    fill(surface, left + 2, top + LABEL_TOP - 1, width, LINE_SPACING + 4, COLOR_ACCENT_WARM)->cornerRadius = 5;
    fill(surface, left + 3, top + LABEL_TOP, width - 2, LINE_SPACING + 2, 0xFFF6F8FB)->cornerRadius = 4;
    // The parts before and after the field are drawn over by nobody: the text starts later instead.
    const char *text = view->typedName;
    int skipped = 0;
    while (offset > skipped && *text) { char letter[2] = { *text++, 0 }; skipped += textWidth(nameFont, letter); }
    char shown[NAME_SIZE];
    strlcpy(shown, text, sizeof shown);
    while (textWidth(nameFont, shown) > width - 8 && shown[0]) shown[strlen(shown) - 1] = 0;
    drawText(nameFont, surface, left + 7, top + LABEL_TOP + 1, shown, COLOR_EDGE);
    fill(surface, left + 6 + caretX - skipped, top + LABEL_TOP + 2, 2, LINE_SPACING - 2, 0xFF2F62A8);
}

static void drawTile(const Surface *surface, const View *view, const Entry *entry, int left, int top, int scale) {
    int size = ICON_SIZE * scale / 256, isTarget = view->hoverName[0] && strcmp(view->hoverName, entry->name) == 0;
    int centerX = left + TILE_WIDTH / 2, iconTop = top + ICON_TOP + (ICON_SIZE - size) / 2;
    if (isTarget) {
        fill(surface, left + 13, top + 1, TILE_WIDTH - 26, ICON_SIZE + 9, COLOR_ACCENT_WARM)->cornerRadius = 14;
        fill(surface, left + 15, top + 3, TILE_WIDTH - 30, ICON_SIZE + 5, 0xFF3A3226)->cornerRadius = 12;
    } else if (entry->isSelected) {
        fill(surface, left + 14, top + 2, TILE_WIDTH - 28, ICON_SIZE + 7, 0xFF3F6EA3)->cornerRadius = 13;
    }
    if (size > 0) {
        struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, entry->icon, surface, centerX - size / 2, iconTop);
        picture->destinationWidth = picture->destinationHeight = (int16_t)size;
        picture->opacity = entry->isCarried ? 80 : 255;
    }
    if (entry->difference != SameAsNow) {
        fill(surface, centerX + 14, top + ICON_TOP - 2, 16, 16, COLOR_EDGE)->cornerRadius = 8;
        fill(surface, centerX + 16, top + ICON_TOP, 12, 12, entry->difference == GoneSince ? 0xFFE8685F : COLOR_ACCENT_WARM)->cornerRadius = 6;
    }
    if (view->isRenaming && strcmp(view->renamedName, entry->name) == 0) { drawTypedName(surface, view, left, top); return; }
    char lines[2][NAME_SIZE];
    wrapName(entry->isBasket ? "Basket" : entry->name, lines);
    for (int line = 0; line < 2 && lines[line][0]; line++) {
        int width = textWidth(nameFont, lines[line]), x = centerX - width / 2, y = top + LABEL_TOP + line * LINE_SPACING;
        if (entry->isSelected) fill(surface, x - 5, y, width + 9, LINE_SPACING, 0xFF3F86CF)->cornerRadius = 6;
        else if (view->isDesktop) fill(surface, x - 5, y, width + 9, LINE_SPACING, 0x78060A12)->cornerRadius = 6;
        drawText(nameFont, surface, x, y - 1, lines[line], entry->isCarried ? COLOR_INK_QUIET : COLOR_INK);
    }
}

// Moves an icon on towards its place; whether it is still on its way.
static int advance(double *shown, int target) {
    double distance = target - *shown;
    if (fabs(distance) <= 1 || !systemSettings.hasMovement) { *shown = target; return 0; }
    double step = distance * 0.34;
    if (fabs(step) < 1) step = distance < 0 ? -1 : 1;
    *shown += step;
    return *shown != target;
}

static int scaleOf(Entry *entry, uint32_t now, int *isMoving) {
    if (!entry->appearStart) return 256;
    uint32_t elapsed = now - entry->appearStart;
    if (elapsed >= APPEAR_MILLISECONDS || !systemSettings.hasMovement) { entry->appearStart = 0; return 256; }
    *isMoving = 1;
    int remaining = 256 - (int)(elapsed * 256 / APPEAR_MILLISECONDS);
    return 256 - remaining * remaining / 256;
}

static Rectangle bandOf(const View *view) {
    if (view->hold != HoldBand) return (Rectangle){ 0, 0, 0, 0 };
    int left = view->holdX < view->bandX ? view->holdX : view->bandX, top = view->holdY < view->bandY ? view->holdY : view->bandY;
    return (Rectangle){ left, top, abs(view->holdX - view->bandX) + 1, abs(view->holdY - view->bandY) + 1 };
}

static void drawBand(const Surface *surface, Rectangle band) {
    if (isEmpty(band)) return;
    fill(surface, band.x, band.y, band.width, band.height, 0xFF4F9BE8)->opacity = 60;
    fill(surface, band.x, band.y, band.width, 1, 0xFF7CC0FF);
    fill(surface, band.x, band.y + band.height - 1, band.width, 1, 0xFF7CC0FF);
    fill(surface, band.x, band.y, 1, band.height, 0xFF7CC0FF);
    fill(surface, band.x + band.width - 1, band.y, 1, band.height, 0xFF7CC0FF);
}

// MARK: - The desktop's picture

#define CLASP_LONG 26
#define CLASP_SHORT 8

// The clasp that holds two joined icons together; dragging it moves the whole group.
static Rectangle claspBetween(const Entry *a, const Entry *b) {
    if (a->y == b->y) return (Rectangle){ (a->x > b->x ? a->x : b->x) - CLASP_SHORT / 2, a->y + ICON_TOP + (ICON_SIZE - CLASP_LONG) / 2, CLASP_SHORT, CLASP_LONG };
    return (Rectangle){ a->x + (TILE_WIDTH - CLASP_LONG) / 2, (a->y > b->y ? a->y : b->y) - CLASP_SHORT / 2 - 1, CLASP_LONG, CLASP_SHORT };
}

static int isAtRest(const Entry *entry) { return entry->shownX == entry->x && entry->shownY == entry->y && !entry->isCarried; }

static uint32_t stateOf(const View *view, const Entry *entry, int scale) {
    uint32_t state = (uint32_t)((int)entry->shownX * 2003 + (int)entry->shownY) * 31 + (uint32_t)scale;
    int joints = 0;
    for (int index = 0; index < view->count && isAtRest(entry); index++) {
        const Entry *other = &view->entries[index];
        if (other != entry && isAtRest(other) && areJoined(entry, other)) joints |= entry->y == other->y ? (other->x > entry->x ? 1 : 2) : other->y > entry->y ? 4 : 8;
    }
    state = state * 31 + (uint32_t)(entry->isSelected | entry->isCarried << 1 | (strcmp(view->hoverName, entry->name) == 0) << 2 | joints << 3);
    state = (state * 31 + (uint32_t)(uintptr_t)entry->icon) * 31 + (uint32_t)nameFont->cellHeight;
    for (const char *letter = entry->name; *letter; letter++) state = state * 31 + (uint8_t)*letter;
    if (view->isRenaming && strcmp(view->renamedName, entry->name) == 0) {
        state = state * 31 + 7 + (uint32_t)view->caret;
        for (const char *letter = view->typedName; *letter; letter++) state = state * 31 + (uint8_t)*letter;
    }
    return state ? state : 1;
}

static Rectangle ghostFrame(const View *view) {
    Rectangle frame = { 0, 0, 0, 0 };
    for (int index = 0; index < view->ghostCount; index++) frame = unionOf(frame, (Rectangle){ view->ghosts[index].x, view->ghosts[index].y, TILE_WIDTH, TILE_HEIGHT });
    return frame;
}

static void drawDesktop(Window *window) {
    View *view = window->context;
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    int isMoving = 0;
    // Only what is different from the last time is drawn, and all of it when that is unknown.
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        isMoving |= advance(&entry->shownX, entry->x);
        isMoving |= advance(&entry->shownY, entry->y);
    }
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        uint32_t state = stateOf(view, entry, scaleOf(entry, now, &isMoving));
        if (state == entry->drawnState) continue;
        Rectangle frame = { (int)entry->shownX - 6, (int)entry->shownY - 6, TILE_WIDTH + 12, TILE_HEIGHT + 12 };
        view->dirty = unionOf(view->dirty, unionOf(entry->drawnFrame, frame));
        entry->drawnState = state;
        entry->drawnFrame = frame;
    }
    Rectangle band = bandOf(view), ghosts = ghostFrame(view);
    if (memcmp(&band, &view->lastBand, sizeof band) != 0) view->dirty = unionOf(view->dirty, unionOf(band, view->lastBand));
    if (memcmp(&ghosts, &view->lastGhosts, sizeof ghosts) != 0 || view->ghostCount > 1) view->dirty = unionOf(view->dirty, unionOf(ghosts, view->lastGhosts));
    view->lastBand = band;
    view->lastGhosts = ghosts;
    Rectangle whole = { 0, 0, window->width, window->height };
    Rectangle dirty = window->needsEverything ? whole : intersection(view->dirty, whole);
    if (isEmpty(dirty) && isMoving) dirty = (Rectangle){ 0, 0, 1, 1 };  // so that the next frame comes
    view->dirty = (Rectangle){ 0, 0, 0, 0 };
    window->changed = dirty;
    window->isAnimating = isMoving;
    if (isEmpty(dirty)) return;

    setClip(dirty);
    fill(surface, 0, 0, window->width, window->height, 0);
    for (int index = 0; index < view->ghostCount; index++) {
        fill(surface, view->ghosts[index].x + 3, view->ghosts[index].y + 2, TILE_WIDTH - 6, TILE_HEIGHT - 4, 0x90907040)->cornerRadius = 15;
        fill(surface, view->ghosts[index].x + 5, view->ghosts[index].y + 4, TILE_WIDTH - 10, TILE_HEIGHT - 8, 0x60152030)->cornerRadius = 13;
    }
    for (int index = 0; index < view->count; index++) { // a common ground for the joined
        const Entry *entry = &view->entries[index];
        int isJoined = 0;
        for (int other = 0; other < view->count && isAtRest(entry); other++) isJoined |= other != index && isAtRest(&view->entries[other]) && areJoined(entry, &view->entries[other]);
        if (isJoined) fill(surface, entry->x + 1, entry->y + 1, TILE_WIDTH - 2, TILE_HEIGHT - 2, 0x58101A28)->cornerRadius = 14;
    }
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        int ignored;
        if (!isEmpty(intersection(entry->drawnFrame, dirty))) drawTile(surface, view, entry, (int)entry->shownX, (int)entry->shownY, scaleOf(entry, now, &ignored));
    }
    for (int index = 0; index < view->count; index++) for (int other = index + 1; other < view->count; other++) {
        const Entry *a = &view->entries[index], *b = &view->entries[other];
        if (!isAtRest(a) || !isAtRest(b) || !areJoined(a, b)) continue;
        Rectangle clasp = claspBetween(a, b);
        fill(surface, clasp.x - 1, clasp.y - 1, clasp.width + 2, clasp.height + 2, COLOR_EDGE)->cornerRadius = 5;
        drawGradient(surface, clasp.x, clasp.y, clasp.width, clasp.height, 0xFFB4C4F0, 0xFF6478B4)->cornerRadius = 4;
    }
    drawBand(surface, band);
    clearClip();
}

// MARK: - A folder window's picture

static int chosenLayer(const View *view) { // the number of layers: now
    for (int index = 0; index < layerCount; index++) if (strcmp(layers[index].name, view->layer) == 0) return index;
    return layerCount;
}

// The dots of a strip through time, from left to right, the last one for now.
static int dotX(int width, int count, int index) { return 22 + (count ? index * (width - 44) / count : 0); }
static int layerDotX(const View *view, int index) { return dotX(view->window->width, layerCount, index); }

static void drawTimeline(const Surface *surface, int width, int top, int count, int chosen, const char *text) {
    int lineY = top + 15;
    fill(surface, dotX(width, count, 0), lineY - 1, dotX(width, count, count) - dotX(width, count, 0), 2, 0xFF4A5C78);
    for (int index = 0; index <= count; index++) {
        int x = dotX(width, count, index), radius = index == chosen ? 8 : 5;
        uint32_t color = index == count ? COLOR_ACCENT : COLOR_ACCENT_WARM;
        if (index == chosen) fill(surface, x - 11, lineY - 11, 22, 22, 0xFFE8EDF4)->cornerRadius = 11;
        fill(surface, x - radius, lineY - radius, 2 * radius, 2 * radius, index == chosen ? color : (color & 0xFF000000) | (color >> 1 & 0x7F7F7F))->cornerRadius = (uint32_t)radius;
    }
    int textX = limited(dotX(width, count, chosen) - textWidth(&smallFont, text) / 2, 24, width - 24 - textWidth(&smallFont, text));    // clear of the marks in the corners that resize the window
    drawText(&smallFont, surface, textX, top + 28, text, COLOR_INK);
}

static void drawStrip(const View *view, const Surface *surface) {
    int top = view->window->height - STRIP_HEIGHT, width = view->window->width, chosen = chosenLayer(view);
    char text[128], moment[32];
    fill(surface, 0, top, width, STRIP_HEIGHT, 0xFF151D2A);
    fill(surface, 0, top, width, 1, COLOR_EDGE);
    if (layerCount == 0) {
        drawText(&smallFont, surface, 14, top + 6, "Now. Keep a layer to be able to", COLOR_INK_QUIET);
        drawText(&smallFont, surface, 14, top + 23, "come back to it (Layers menu).", COLOR_INK_QUIET);
        return;
    }
    if (chosen == layerCount) strlcpy(text, "Now", sizeof text);
    else { describeTime(moment, sizeof moment, layers[chosen].createdTime); snprintf(text, sizeof text, "%s  (%s)", layers[chosen].name, moment); }
    drawTimeline(surface, width, top, layerCount, chosen, text);
}

static int knobHeight(const View *view) { int visible = visibleHeight(view); return limited(visible * visible / contentHeight(view), 24, visible); }

static void drawFolder(Window *window) {
    View *view = window->context;
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    int isMoving = advance(&view->scroll, view->wantedScroll), isPast = view->layer[0] != 0, selected = 0;
    char text[PATH_SIZE + 32], size[24];
    uint32_t selectedBytes = 0;
    fill(surface, 0, HEADER_HEIGHT, window->width, visibleHeight(view), isPast ? 0xFF2B2620 : COLOR_PAPER);
    setClip((Rectangle){ 0, HEADER_HEIGHT, window->width, visibleHeight(view) });
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        isMoving |= advance(&entry->shownX, entry->x);
        isMoving |= advance(&entry->shownY, entry->y);
        int top = HEADER_HEIGHT + (int)entry->shownY - (int)view->scroll, scale = scaleOf(entry, now, &isMoving);
        if (entry->isSelected) { selected++; selectedBytes += entry->kind == X51KindFile ? entry->size : 0; }
        if (top > -TILE_HEIGHT && top < window->height) drawTile(surface, view, entry, (int)entry->shownX, top, scale);
    }
    if (view->count == 0) {
        const char *note = view->isMissing ? isPast ? "This folder was not there then." : "This folder cannot be read." : "Nothing here";
        drawText(&smallFont, surface, (window->width - textWidth(&smallFont, note)) / 2, HEADER_HEIGHT + visibleHeight(view) / 2 - 10, note, COLOR_INK_QUIET);
    }
    drawBand(surface, bandOf(view));
    if (contentHeight(view) > visibleHeight(view)) {
        int height = knobHeight(view), travel = visibleHeight(view) - height - 6;
        int top = HEADER_HEIGHT + 3 + (int)(view->scroll * travel / (contentHeight(view) - visibleHeight(view)));
        fill(surface, window->width - 10, top, 7, height, view->hold == HoldKnob ? 0xFF93A1B5 : 0xFF55647C)->cornerRadius = 3;
    }
    clearClip();
    fill(surface, 0, 0, window->width, HEADER_HEIGHT, isPast ? 0xFF4A3A22 : COLOR_PAPER_RAISED);
    fill(surface, 0, HEADER_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    if (selected) { describeSize(size, selectedBytes); snprintf(text, sizeof text, "%d selected, %s", selected, size); }
    else snprintf(text, sizeof text, "%d item%s", view->count, view->count == 1 ? "" : "s");
    int statusX = window->width - 12 - textWidth(&smallFont, text);
    drawText(&smallFont, surface, statusX, 10, text, COLOR_INK_QUIET);
    setClip((Rectangle){ 0, 0, statusX - 8, HEADER_HEIGHT });
    drawText(&boldFont, surface, 64, 10, fittedText(&boldFont, strcmp(view->path, basket) == 0 ? "Basket" : view->path, statusX - 8 - 64), COLOR_INK);
    clearClip();
    drawStrip(view, surface);
    window->isAnimating = isMoving;
}

// MARK: - Windows for folders and files

static void openFolder(const char *whole);
static void openLook(const char *path);
static int openVersions(const char *path);
static void openFile(const char *path);

static void closeView(Window *window) {
    View *view = window->context;
    for (View **link = &allViews; *link; link = &(*link)->next) if (*link == view) { *link = view->next; break; }
    free(view->entries);
    free(view);
    closeWindow(window);
}

static void clearSelection(View *view) {
    for (int index = 0; index < view->count; index++) view->entries[index].isSelected = 0;
    redrawWindow(view->window);
}

static void showInView(View *view, const char *path, const char *layer) {
    char newPath[PATH_SIZE], newLayer[48];
    strlcpy(newPath, path, sizeof newPath);
    strlcpy(newLayer, layer, sizeof newLayer);
    int isOtherFolder = strcmp(newPath, view->path) != 0;
    strcpy(view->path, newPath);
    strcpy(view->layer, newLayer);
    view->isRenaming = 0;
    view->clickedName[0] = 0;
    if (isOtherFolder) { // through time what is in both stays put; another folder starts afresh
        free(view->entries);
        view->entries = NULL;
        view->count = view->wantedScroll = 0;
        view->scroll = 0;
    }
    updateTitle(view);
    scan(view);
    redrawWindow(view->window);
}

static void goUp(View *view) {
    char parent[PATH_SIZE], cameFrom[NAME_SIZE];
    if (view->isDesktop || strcmp(view->path, "/") == 0) return;
    strlcpy(cameFrom, nameIn(view->path), sizeof cameFrom);
    directoryOf(view->path, parent);
    showInView(view, parent, view->layer);
    Entry *entry = findEntry(view, cameFrom);
    if (entry) entry->isSelected = 1;
}

static void pressUp(Window *window, Button *button) { goUp(window->context); }

static void openEntry(View *view, const Entry *entry) {
    char path[PATH_SIZE], directory[PATH_SIZE];
    entryPath(view, entry, path);
    directoryPath(view, directory);
    if (entry->kind == X51KindDirectory) {
        if (view->isDesktop) { openFolder(path); return; }
        // In /Versions a file is a folder of what it was.
        if (isWithin(directory, VERSIONS_PATH "/Home") && openVersions(path + strlen(VERSIONS_PATH))) return;
        char inside[PATH_SIZE], layer[48];
        splitLayer(path, inside, layer);
        showInView(view, inside, layer);
    } else if (strcmp(directory, "/Apps") == 0) {
        int status = launchProgram(path);
        if (status < 0) showFailure(path, status);
    } else {
        openFile(path);
    }
}

// MARK: - The pointer

static Place toContent(const View *view, int x, int y) { return view->isDesktop ? (Place){ x, y } : (Place){ x, y - HEADER_HEIGHT + (int)view->scroll }; }

static int isInContent(const View *view, int y) { return view->isDesktop || (y >= HEADER_HEIGHT && y < view->window->height - STRIP_HEIGHT); }

static Entry *entryAt(const View *view, int x, int y) {
    if (!isInContent(view, y)) return NULL;
    Place place = toContent(view, x, y);
    for (int index = view->count - 1; index >= 0; index--) {
        Entry *entry = &view->entries[index];
        int inX = place.x - entry->x, inY = place.y - entry->y;
        if (inX >= 14 && inX < TILE_WIDTH - 14 && inY >= 2 && inY < LABEL_TOP) return entry;
        if (inX >= 4 && inX < TILE_WIDTH - 4 && inY >= LABEL_TOP && inY < LABEL_TOP + 2 * LINE_SPACING) return entry;
    }
    return NULL;
}

static int inside(Rectangle rectangle, int x, int y) { return x >= rectangle.x && x < rectangle.x + rectangle.width && y >= rectangle.y && y < rectangle.y + rectangle.height; }

// If a clasp is there, selects the group it holds together.
static int takeGroup(View *view, int x, int y) {
    for (int index = 0; view->isDesktop && index < view->count; index++) for (int other = index + 1; other < view->count; other++) {
        if (!areJoined(&view->entries[index], &view->entries[other])) continue;
        Rectangle clasp = claspBetween(&view->entries[index], &view->entries[other]);
        if (!inside((Rectangle){ clasp.x - 4, clasp.y - 3, clasp.width + 8, clasp.height + 6 }, x, y)) continue;
        clearSelection(view);
        view->entries[index].isSelected = 1;
        for (int hasGrown = 1; hasGrown;) {
            hasGrown = 0;
            for (int a = 0; a < view->count; a++) for (int b = 0; b < view->count; b++) {
                if (!view->entries[a].isSelected || view->entries[b].isSelected || !areJoined(&view->entries[a], &view->entries[b])) continue;
                view->entries[b].isSelected = hasGrown = 1;
            }
        }
        return 1;
    }
    return 0;
}

static void finishRenaming(View *view, int keeps);

static void pressInView(View *view, int x, int y) {
    Window *window = view->window;
    if (view->isRenaming) finishRenaming(view, 1);
    if (!view->isDesktop && y >= window->height - STRIP_HEIGHT) {
        for (int index = 0; layerCount && index <= layerCount; index++) if (abs(x - layerDotX(view, index)) <= 12) {
            showInView(view, view->path, index < layerCount ? layers[index].name : "");
            break;
        }
        return;
    }
    if (!isInContent(view, y)) return;
    Place place = toContent(view, x, y);
    view->holdX = view->bandX = view->isDesktop ? place.x : x;
    view->holdY = view->bandY = view->isDesktop ? place.y : y;
    if (!view->isDesktop && x >= window->width - 13 && contentHeight(view) > visibleHeight(view)) { view->hold = HoldKnob; view->bandY = view->wantedScroll; redrawWindow(window); return; }
    if (takeGroup(view, x, y)) { view->hold = HoldGroup; return; }
    Entry *entry = entryAt(view, x, y);
    if (!entry) { clearSelection(view); view->hold = HoldBand; view->clickedName[0] = 0; return; }
    uint32_t now = x51Milliseconds();
    view->isDoubleClick = strcmp(entry->name, view->clickedName) == 0 && now - view->clickedTime < DOUBLE_CLICK_MILLISECONDS;
    view->clickedTime = now;
    strlcpy(view->clickedName, entry->name, sizeof view->clickedName);
    strlcpy(view->heldName, entry->name, sizeof view->heldName);
    view->hold = HoldEntry;
    if (!entry->isSelected) { clearSelection(view); entry->isSelected = 1; }
    redrawWindow(window);
}

#define PICTURE_LIMIT 640

// Hands the selected icons to the pointer.
static void carrySelection(View *view, int x, int y) {
    static char payload[WINDOW_PAYLOAD_BYTES];
    Place pointer = toContent(view, view->isDesktop ? view->holdX : x, view->isDesktop ? view->holdY : y);
    if (!view->isDesktop) pointer = toContent(view, view->holdX, view->holdY);
    Rectangle bounds = { 0, 0, 0, 0 };
    size_t length = 0;
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        char path[PATH_SIZE];
        if (!entry->isSelected) continue;
        entryPath(view, entry, path);
        int added = snprintf(payload + length, sizeof payload - length, "%d %d %s\n", entry->x - pointer.x, entry->y - pointer.y, path);
        if (length + (size_t)added >= sizeof payload) { showNotice("Too much at once", "Carry fewer files, or the folder they are in."); view->hold = HoldNothing; return; }
        length += (size_t)added;
        bounds = unionOf(bounds, (Rectangle){ entry->x - pointer.x, entry->y - pointer.y, TILE_WIDTH, TILE_HEIGHT });
    }
    bounds = intersection(bounds, (Rectangle){ -PICTURE_LIMIT / 2, -PICTURE_LIMIT / 2, PICTURE_LIMIT, PICTURE_LIMIT });
    Surface picture = isEmpty(bounds) ? (Surface){ 0 } : createSurface(bounds.width, bounds.height, 4);
    if (!picture.memory) { view->hold = HoldNothing; return; }
    for (int index = 0; index < view->count; index++) {
        const Entry *entry = &view->entries[index];
        if (entry->isSelected) drawTile(&picture, view, entry, entry->x - pointer.x - bounds.x, entry->y - pointer.y - bounds.y, 256);
    }
    finishDrawing();
    for (int index = 0; index < view->count; index++) view->entries[index].isCarried = view->entries[index].isSelected;
    view->clickedName[0] = 0;
    if (beginCarry(view->window, picture, -bounds.x, -bounds.y, payload) < 0) for (int index = 0; index < view->count; index++) view->entries[index].isCarried = 0;
    redrawWindow(view->window);
}

static void selectInBand(View *view) {
    Rectangle band = bandOf(view);
    if (!view->isDesktop) band.y += (int)view->scroll - HEADER_HEIGHT;
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        entry->isSelected = !isEmpty(intersection(band, (Rectangle){ entry->x + 14, entry->y + 4, TILE_WIDTH - 28, LABEL_TOP + LINE_SPACING - 8 }));
    }
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    View *view = window->context;
    if (kind == WindowButtonDown && button == 0) { pressInView(view, x, y); return; }
    if (view->hold == HoldNothing) return;
    if (kind == WindowPointerMoved) {
        if (view->hold == HoldKnob) {
            int travel = visibleHeight(view) - knobHeight(view) - 6;
            if (travel > 0) scrollTo(view, view->bandY + (y - view->holdY) * (contentHeight(view) - visibleHeight(view)) / travel);
        } else if (view->hold == HoldBand) {
            view->bandX = x;
            view->bandY = y;
            selectInBand(view);
            redrawWindow(window);
        } else if (abs(x - view->holdX) > 4 || abs(y - view->holdY) > 4) {
            Entry *held = findEntry(view, view->heldName);
            if (held && held->isCarried) return;    // the server has them now
            carrySelection(view, x, y);
        }
    } else if (kind == WindowButtonUp && button == 0) {
        int opens = view->hold == HoldEntry && view->isDoubleClick;
        view->hold = HoldNothing;
        redrawWindow(window);
        const Entry *entry = opens ? findEntry(view, view->heldName) : NULL;
        if (entry) { view->clickedName[0] = 0; openEntry(view, entry); }
    }
}

static void endCarry(Window *window) {
    View *view = window->context;
    if (view->hold == HoldGroup) clearSelection(view);  // its icons can be taken one by one again
    view->hold = HoldNothing;
    for (int index = 0; index < view->count; index++) view->entries[index].isCarried = 0;
    redrawWindow(window);
}

// MARK: - Things carried over a folder

// The folder in the view that what is carried would go into, unless it is itself carried.
static Entry *folderUnder(const View *view, int x, int y, const char *payload) {
    Entry *entry = entryAt(view, x, y);
    char path[PATH_SIZE], carried[PATH_SIZE];
    int ignoredX, ignoredY;
    if (!entry || entry->kind != X51KindDirectory) return NULL;
    entryPath(view, entry, path);
    while ((payload = nextCarried(payload, &ignoredX, &ignoredY, carried))) if (strcmp(carried, path) == 0) return NULL;
    return entry;
}

static int findPlaces(int x, int y, const char *payload, Place *places) {
    char path[PATH_SIZE], directory[PATH_SIZE];
    int offsetX, offsetY, count = 0;
    // Icons of the desktop that are carried from another window onto it are not in the way either.
    int wasCarried[256] = { 0 };
    for (int index = 0; index < desktop->count && index < 256; index++) wasCarried[index] = desktop->entries[index].isCarried;
    for (const char *rest = payload; (rest = nextCarried(rest, &offsetX, &offsetY, path));) {
        directoryOf(path, directory);
        Entry *entry = strcmp(directory, home) == 0 ? findEntry(desktop, strcmp(path, basket) == 0 ? BASKET_ENTRY : nameIn(path)) : NULL;
        if (entry) entry->isCarried = 1;
        if (count < GHOST_LIMIT) places[count++] = (Place){ x + offsetX, y + offsetY };
    }
    snapPlaces(places, count);
    for (int index = 0; index < desktop->count && index < 256; index++) desktop->entries[index].isCarried = wasCarried[index];
    return count;
}

static void showCarried(Window *window, int x, int y, const char *payload) {
    View *view = window->context;
    const Entry *folder = folderUnder(view, x, y, payload);
    strlcpy(view->hoverName, folder ? folder->name : "", sizeof view->hoverName);
    view->ghostCount = view->isDesktop && !folder ? findPlaces(x, y, payload, view->ghosts) : 0;
    redrawWindow(window);
}

static void forgetCarried(Window *window) {
    View *view = window->context;
    view->hoverName[0] = 0;
    view->ghostCount = 0;
    redrawWindow(window);
}

static void takeDropped(Window *window, int x, int y, const char *payload) {
    View *view = window->context;
    const Entry *folder = folderUnder(view, x, y, payload);
    Place places[GHOST_LIMIT];
    char target[PATH_SIZE], path[PATH_SIZE];
    int placeCount = view->isDesktop && !folder ? findPlaces(x, y, payload, places) : 0, index = 0, offsetX, offsetY;
    forgetCarried(window);
    if (folder) entryPath(view, folder, target); else directoryPath(view, target);
    if (isWithin(target, LAYERS_PATH)) {
        int isFromHere = 1;     // let go again where it came from
        char directory[PATH_SIZE];
        for (const char *rest = payload; (rest = nextCarried(rest, &offsetX, &offsetY, path));) { directoryOf(path, directory); isFromHere &= strcmp(directory, target) == 0; }
        if (!isFromHere) showNotice("A layer never changes", "It is the volume as it was. Drop files into a folder of now.");
        return;
    }
    int copies = 0;
    if (nextCarried(payload, &offsetX, &offsetY, path)) copies = isInLayer(path);
    beginTransfer(target, copies);
    for (const char *rest = payload; (rest = nextCarried(rest, &offsetX, &offsetY, path)); index++) {
        addToTransfer(path, index < placeCount ? &places[index] : NULL);
        // The icon glides on from where it was let go.
        Entry *entry = placeCount && isWithin(path, home) ? findEntry(desktop, strcmp(path, basket) == 0 ? BASKET_ENTRY : nameIn(path)) : NULL;
        if (entry) { entry->isCarried = 0; entry->shownX = x + offsetX; entry->shownY = y + offsetY; }
    }
    runTransfer(ChoiceAsk);
}

// MARK: - Renaming

static void beginRenaming(View *view, const Entry *entry) {
    if (entry->isBasket || view->layer[0] || strcmp(view->path, LAYERS_PATH) == 0) return;
    view->isRenaming = 1;
    strlcpy(view->renamedName, entry->name, sizeof view->renamedName);
    strlcpy(view->typedName, entry->name, sizeof view->typedName);
    view->caret = (int)strlen(view->typedName);
    redrawWindow(view->window);
}

static void finishRenaming(View *view, int keeps) {
    char from[PATH_SIZE], to[PATH_SIZE];
    view->isRenaming = 0;
    redrawWindow(view->window);
    if (!keeps || !view->typedName[0] || strcmp(view->typedName, view->renamedName) == 0) return;
    joinPath(from, view->path, view->renamedName);
    joinPath(to, view->path, view->typedName);
    if (view->typedName[0] == '.') { showNotice(view->typedName, "Names that begin with a dot are kept out of sight."); return; }
    if (strchr(view->typedName, '/')) { showNotice(view->typedName, "A name cannot have a / in it."); return; }
    if (exists(to)) { showNotice(view->typedName, "There is already something of that name."); return; }
    if (rename(from, to) < 0) { showFailure(from, -errno); return; }
    rescanAll();
}

static void typeName(View *view, uint32_t usage, uint32_t modifiers) {
    char text[8], *name = view->typedName;
    int length = (int)strlen(name);
    switch (usage) {
    case 0x28: case 0x58: finishRenaming(view, 1); return;
    case 0x29: finishRenaming(view, 0); return;
    case 0x2A: if (view->caret) { memmove(name + view->caret - 1, name + view->caret, (size_t)(length - view->caret + 1)); view->caret--; } break;
    case 0x4C: if (view->caret < length) memmove(name + view->caret, name + view->caret + 1, (size_t)(length - view->caret)); break;
    case 0x50: if (view->caret) view->caret--; break;
    case 0x4F: if (view->caret < length) view->caret++; break;
    case 0x4A: case 0x52: view->caret = 0; break;
    case 0x4D: case 0x51: view->caret = length; break;
    default:
        if (textForKey(usage, modifiers & ~(uint32_t)X51_MODIFIER_CONTROL, text) != 1 || text[0] < ' ' || length + 1 >= NAME_SIZE) return;
        memmove(name + view->caret + 1, name + view->caret, (size_t)(length - view->caret + 1));
        name[view->caret++] = text[0];
    }
    redrawWindow(view->window);
}

// MARK: - Keys

static void removeSelected(void);

static void chooseOnly(View *view, Entry *entry) {
    clearSelection(view);
    entry->isSelected = 1;
    if (view->isDesktop) return;
    if (entry->y < view->wantedScroll) scrollTo(view, entry->y - CONTENT_MARGIN);
    else if (entry->y + TILE_HEIGHT > view->wantedScroll + visibleHeight(view)) scrollTo(view, entry->y + TILE_HEIGHT + CONTENT_MARGIN - visibleHeight(view));
}

// The nearest icon in that direction from the selected one, or the first there is.
static void chooseTowards(View *view, int directionX, int directionY) {
    const Entry *from = NULL;
    Entry *best = NULL;
    int bestDistance = 0x7FFFFFFF;
    for (int index = 0; index < view->count && !from; index++) if (view->entries[index].isSelected) from = &view->entries[index];
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        if (!from) { if (!best) best = entry; continue; }
        int along = (entry->x - from->x) * directionX + (entry->y - from->y) * directionY;
        int aside = abs((entry->x - from->x) * directionY) + abs((entry->y - from->y) * directionX);
        if (along <= 0 || along + 3 * aside >= bestDistance) continue;
        bestDistance = along + 3 * aside;
        best = entry;
    }
    if (best) chooseOnly(view, best);
}

static void travel(View *view, int step) { // through the layers
    int index = chosenLayer(view) + step;
    if (view->isDesktop || index < 0 || index > layerCount) return;
    showInView(view, view->path, index < layerCount ? layers[index].name : "");
}

static void pressKey(Window *window, uint32_t usage, uint32_t modifiers) {
    View *view = window->context;
    int hasCommand = (modifiers & X51_MODIFIER_COMMAND) != 0;
    if (view->isRenaming) { if (!hasCommand) typeName(view, usage, modifiers); return; }
    if (hasCommand) {
        if (usage == 0x52) goUp(view);
        if (usage == 0x50) travel(view, -1);
        if (usage == 0x4F) travel(view, 1);
        if (usage == 0x2A) removeSelected();
        if (usage != 0x51) return;
        usage = 0x28;
    }
    char text[8];
    switch (usage) {
    case 0x28: for (int index = 0; index < view->count; index++) if (view->entries[index].isSelected) { openEntry(view, &view->entries[index]); return; } return;
    case 0x29: clearSelection(view); return;
    case 0x4F: chooseTowards(view, 1, 0); return;
    case 0x50: chooseTowards(view, -1, 0); return;
    case 0x51: chooseTowards(view, 0, 1); return;
    case 0x52: chooseTowards(view, 0, -1); return;
    default: break;
    }
    if (textForKey(usage, modifiers, text) != 1 || !isprint(text[0])) return;
    int first = 0; // the same letter again goes on to the next
    for (int index = 0; index < view->count; index++) if (view->entries[index].isSelected) first = index + 1;
    for (int step = 0; step < view->count; step++) {
        Entry *entry = &view->entries[(first + step) % view->count];
        if (tolower(entry->name[0]) == tolower(text[0])) { chooseOnly(view, entry); return; }
    }
}

static void scrollView(Window *window, int lines) { View *view = window->context; if (!view->isDesktop) scrollTo(view, view->wantedScroll + lines * 30); }
static void resizeView(Window *window) { View *view = window->context; if (window->isOpen) layOut(view); }

static View *createView(Window *window) {
    View *view = calloc(1, sizeof *view);
    if (!view) { fprintf(stderr, "Files: out of memory\n"); exit(1); }
    view->window = window;
    window->context = view;
    window->pointerEvent = followPointer;
    window->keyPressed = pressKey;
    window->scrolled = scrollView;
    window->carriedOver = showCarried;
    window->carriedAway = forgetCarried;
    window->dropped = takeDropped;
    window->carryEnded = endCarry;
    view->next = allViews;
    allViews = view;
    return view;
}

static void openFolder(const char *whole) {
    char path[PATH_SIZE], layer[48];
    splitLayer(whole, path, layer);
    Window *window = createWindow("Files", 2 * CONTENT_MARGIN + 8 + 4 * TILE_WIDTH, HEADER_HEIGHT + 2 * CONTENT_MARGIN + 5 * TILE_HEIGHT / 2 + STRIP_HEIGHT, WindowStyleResizable);
    View *view = createView(window);
    window->smallestWidth = 2 * CONTENT_MARGIN + 8 + 2 * TILE_WIDTH;
    window->smallestHeight = HEADER_HEIGHT + STRIP_HEIGHT + TILE_HEIGHT;
    window->draw = drawFolder;
    window->resized = resizeView;
    window->closeWanted = closeView;
    view->upButton = addButton(window, 8, 6, 46, 26, "Up", pressUp);
    showInView(view, path, layer);
}

// MARK: - Looking into files

#define LOOK_HEADER 62
#define LOOK_BYTES (256 * 1024)

static int isText(const char *bytes, int length) {
    for (int index = 0; index < length && index < 4096; index++) if ((unsigned char)bytes[index] < 32 && !strchr("\n\t\r\f\x1b", bytes[index])) return 0;
    return 1;
}

static void describeBytes(Look *look) { // as hexdump does
    int shown = look->length < 4096 ? look->length : 4096, capacity = (shown / 16 + 2) * 80, used = 0;
    unsigned char *bytes = (unsigned char *)look->text;
    char *text = malloc((size_t)capacity);
    if (!text) { look->length = 0; return; }
    for (int offset = 0; offset < shown; offset += 16) {
        used += snprintf(text + used, (size_t)(capacity - used), "%06x ", (unsigned)offset);
        for (int index = offset; index < offset + 16; index++) used += snprintf(text + used, (size_t)(capacity - used), index < shown ? " %02x" : "   ", index < shown ? bytes[index] : 0);
        used += snprintf(text + used, (size_t)(capacity - used), "  ");
        for (int index = offset; index < offset + 16 && index < shown; index++) text[used++] = isprint(bytes[index]) ? (char)bytes[index] : '.';
        text[used++] = '\n';
    }
    free(look->text);
    look->text = text;
    look->length = used;
}

static int lookColumns(const Look *look) { return (look->window->width - 24) / smallFont.cellWidth; }
static int lookHeight(const Look *look) { return look->window->height - LOOK_HEADER - (look->original[0] ? STRIP_HEIGHT : 0); }
static int lookRows(const Look *look) { return (lookHeight(look) - 12) / smallFont.cellHeight; }

static void wrapLines(Window *window) {
    Look *look = window->context;
    int columns = lookColumns(look), capacity = 0, position = 0;
    look->lineCount = 0;
    while (position < look->length) {
        if (look->lineCount == capacity) {
            capacity = capacity ? capacity * 2 : 256;
            int *grown = realloc(look->lineStarts, (size_t)capacity * sizeof(int));
            if (!grown) break;
            look->lineStarts = grown;
        }
        look->lineStarts[look->lineCount++] = position;
        int end = position, column = 0, breakAt = 0;
        while (end < look->length && look->text[end] != '\n' && column < columns) {
            if (look->text[end] == ' ') breakAt = end + 1;
            column = look->text[end] == '\t' ? (column | 7) + 1 : column + 1;
            end++;
        }
        if (end < look->length && look->text[end] == '\n') position = end + 1;
        else position = end < look->length && breakAt > position ? breakAt : end;
    }
    look->topLine = limited(look->topLine, 0, look->lineCount > lookRows(look) ? look->lineCount - lookRows(look) : 0);
}

static void drawLook(Window *window) {
    const Look *look = window->context;
    const Surface *surface = &window->surface;
    char detail[160], size[24], moment[32], path[PATH_SIZE], layer[48];
    fill(surface, 0, 0, window->width, window->height, COLOR_PAPER);
    splitLayer(look->path, path, layer);
    int isPast = look->original[0] ? look->chosen < look->versionCount : layer[0] != 0;
    const char *shownPath = look->original[0] ? look->original : layer[0] ? path : look->path;
    fill(surface, 0, 0, window->width, LOOK_HEADER, isPast ? 0xFF4A3A22 : COLOR_PAPER_RAISED);
    fill(surface, 0, LOOK_HEADER - 1, window->width, 1, COLOR_EDGE);
    Entry entry = { .kind = look->information.kind, .permissions = look->information.permissions };
    char directory[PATH_SIZE];
    directoryOf(look->path, directory);
    strlcpy(entry.name, nameIn(look->path), sizeof entry.name);
    struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, iconFor(directory, &entry), surface, 12, 8);
    picture->destinationWidth = picture->destinationHeight = 46;
    describeSize(size, look->information.size);
    describeTime(moment, sizeof moment, look->information.modifiedTime);
    if (look->original[0] && !isPast && look->isGone) strlcpy(detail, "It is gone now.", sizeof detail);
    else if (look->information.kind == X51KindDirectory) snprintf(detail, sizeof detail, "Folder, changed %s", moment);
    else snprintf(detail, sizeof detail, "%s, changed %s", size, moment);
    drawText(&boldFont, surface, 70, 12, fittedText(&boldFont, shownPath, window->width - 82), COLOR_INK);
    drawText(&smallFont, surface, 70, 33, detail, COLOR_INK_QUIET);
    if (look->original[0]) {
        int top = window->height - STRIP_HEIGHT;
        fill(surface, 0, top, window->width, STRIP_HEIGHT, 0xFF151D2A);
        fill(surface, 0, top, window->width, 1, COLOR_EDGE);
        const struct X51FileVersion *version = isPast ? &look->versions[look->chosen] : NULL;
        if (!version) strlcpy(detail, "Now", sizeof detail);
        else if (version->layer[0]) snprintf(detail, sizeof detail, "%s  (layer %s)", moment, version->layer);
        else strlcpy(detail, moment, sizeof detail);
        drawTimeline(surface, window->width, top, look->versionCount, look->chosen, detail);
    }
    setClip((Rectangle){ 12, LOOK_HEADER + 6, window->width - 18, lookHeight(look) - 8 });
    for (int row = 0; row <= lookRows(look) && look->topLine + row < look->lineCount; row++) {
        int line = look->topLine + row, end = line + 1 < look->lineCount ? look->lineStarts[line + 1] : look->length, column = 0;
        for (int position = look->lineStarts[line]; position < end && look->text[position] != '\n'; position++) {
            unsigned char character = (unsigned char)look->text[position];
            if (character == '\t') { column = (column | 7) + 1; continue; }
            if ((character & 0xC0) == 0x80) continue;
            drawCell(&smallFont, surface, 12 + column++ * smallFont.cellWidth, LOOK_HEADER + 6 + row * smallFont.cellHeight, character > 126 ? '?' : character, COLOR_INK);
        }
    }
    clearClip();
}

static void closeLook(Window *window) {
    Look *look = window->context;
    for (Look **link = &allLooks; *link; link = &(*link)->next) if (*link == look) { *link = look->next; break; }
    free(look->text);
    free(look->lineStarts);
    free(look->versions);
    free(look);
    closeWindow(window);
}

static void scrollLook(Window *window, int lines) {
    Look *look = window->context;
    look->topLine = limited(look->topLine + lines, 0, look->lineCount > lookRows(look) ? look->lineCount - lookRows(look) : 0);
    redrawWindow(window);
}

static void pressLookKey(Window *window, uint32_t usage, uint32_t modifiers) {
    int page = lookRows(window->context) - 1;
    int lines = usage == 0x51 ? 1 : usage == 0x52 ? -1 : usage == 0x4E || usage == 0x2C ? page : usage == 0x4B ? -page : usage == 0x4A ? -0x100000 : usage == 0x4D ? 0x100000 : 0;
    if (lines) scrollLook(window, lines);
}

static void bringBack(const char *path) { addToTransfer(path, NULL); }

// Copies the file, or the selected ones, from a layer to where they were in what is now.
static void prepareToBringBack(const char *directory) {
    char path[PATH_SIZE], layer[48];
    splitLayer(directory, path, layer);
    for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) { *slash = 0; mkdir(path, 0777); *slash = '/'; }
    mkdir(path, 0777);      // the folder may be gone as well
    beginTransfer(path, 1);
}

static void pressBringBack(Window *window, Button *button) {
    const Look *look = window->context;
    char directory[PATH_SIZE];
    directoryOf(look->path, directory);
    prepareToBringBack(directory);
    bringBack(look->path);
    runTransfer(ChoiceAsk);
}

// Reads what is at `path` into the window's text.
static int readLook(Look *look, const char *path) {
    free(look->text);
    look->text = NULL;
    look->length = 0;
    int status = x51FileInformation(path, &look->information, 1);
    if (status == 0 && look->information.kind == X51KindFile) {
        int descriptor = open(path, O_RDONLY);
        if (descriptor < 0) status = -errno;
        else {
            look->text = malloc(LOOK_BYTES);
            ssize_t count = look->text ? read(descriptor, look->text, LOOK_BYTES) : -1;
            if (count < 0) status = look->text ? -errno : -X51ErrorOutOfMemory; else look->length = (int)count;
            close(descriptor);
        }
    }
    if (status == 0 && look->length && !isText(look->text, look->length)) describeBytes(look);
    strlcpy(look->path, path, sizeof look->path);
    return status;
}

static void openLook(const char *path) {
    Look *look = calloc(1, sizeof *look);
    int status = look ? readLook(look, path) : -X51ErrorOutOfMemory;
    if (status < 0) { if (look) free(look->text); free(look); showFailure(path, status); return; }
    Window *window = createWindow(nameIn(path), 24 + 76 * smallFont.cellWidth, look->length ? 400 : LOOK_HEADER + 10, look->length ? WindowStyleResizable : 0);
    char argument[PATH_SIZE + 1];
    snprintf(argument, sizeof argument, "-%s", path);
    rememberWindow(window, argument);
    window->smallestWidth = 300;
    window->smallestHeight = LOOK_HEADER + 60;
    window->context = look;
    look->window = window;
    window->draw = drawLook;
    window->resized = wrapLines;
    window->closeWanted = closeLook;
    window->scrolled = scrollLook;
    window->keyPressed = pressLookKey;
    if (isInLayer(path)) addButton(window, 560, 16, 104, 30, "Bring Back", pressBringBack);
    if (isInLayer(path)) window->smallestWidth = 676;
    if (window->width < window->smallestWidth) window->width = window->smallestWidth;
    look->next = allLooks;
    allLooks = look;
}

// MARK: - The older versions of a file

// The path the window's chosen moment is read from.
static const char *chosenPath(const Look *look) { return look->chosen < look->versionCount ? look->versions[look->chosen].path : look->original; }

static void showMoment(Look *look, int index) {
    look->chosen = limited(index, 0, look->versionCount);
    int isPast = look->chosen < look->versionCount, status = readLook(look, chosenPath(look));
    look->isGone = !isPast && status < 0;
    look->backButton->page = isPast ? 0 : -1;   // now needs no bringing back
    if (isPast && status < 0) showFailure(look->original, status);
    wrapLines(look->window);
    redrawWindow(look->window);
}

// Something in the volume has changed: there may be another version, or one less.
static void refreshVersions(void) {
    static struct X51FileVersion found[X51_MOST_VERSIONS];
    for (Look *look = allLooks; look; look = look->next) {
        struct X51FileInformation now;
        if (!look->original[0]) continue;
        int count = x51ListVersions(look->original, found, X51_MOST_VERSIONS), wasPast = look->chosen < look->versionCount, chosen = count;
        for (int index = 0; wasPast && index < count; index++) if (strcmp(found[index].path, look->path) == 0) chosen = index;
        int isSame = count == look->versionCount && memcmp(found, look->versions, (size_t)count * sizeof *found) == 0;
        if (isSame && (wasPast || (x51FileInformation(look->original, &now, 1) < 0 ? look->isGone
            : !look->isGone && now.node == look->information.node && now.modifiedTime == look->information.modifiedTime && now.size == look->information.size))) continue;
        memset(look->versions, 0, X51_MOST_VERSIONS * sizeof *look->versions);
        memcpy(look->versions, found, (size_t)count * sizeof *found);
        look->versionCount = count;
        showMoment(look, chosen);
    }
}

static void bringChosenBack(Window *window, Button *button) {
    Look *look = window->context;
    if (look->chosen == look->versionCount) return;
    int status = bringVersionBack(look->path, look->original);
    if (status < 0) { showFailure(look->original, status); return; }
    look->chosen = look->versionCount;
    look->isGone = 1;           // so that it is read again
    rescanAll();
}

static void pressVersionKey(Window *window, uint32_t usage, uint32_t modifiers) {
    Look *look = window->context;
    if (usage == 0x50) showMoment(look, look->chosen - 1);
    else if (usage == 0x4F) showMoment(look, look->chosen + 1);
    else pressLookKey(window, usage, modifiers);
}

static void pressTimeline(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    Look *look = window->context;
    if (kind != WindowButtonDown || button != 0 || y < window->height - STRIP_HEIGHT) return;
    int nearest = 0;
    for (int index = 1; index <= look->versionCount; index++) {
        if (abs(x - dotX(window->width, look->versionCount, index)) < abs(x - dotX(window->width, look->versionCount, nearest))) nearest = index;
    }
    showMoment(look, nearest);
}

// A window on everything the file ever was, at now, or at the last there was of it if it is gone.
// Whether there are any versions.
static int openVersions(const char *path) {
    for (Look *look = allLooks; look; look = look->next) if (strcmp(look->original, path) == 0) { raiseWindow(look->window); return 1; }
    Look *look = calloc(1, sizeof *look);
    if (look) look->versions = calloc(X51_MOST_VERSIONS, sizeof *look->versions);
    if (!look || !look->versions) { free(look); showFailure(path, -X51ErrorOutOfMemory); return 1; }
    look->versionCount = x51ListVersions(path, look->versions, X51_MOST_VERSIONS);
    if (look->versionCount == 0) { free(look->versions); free(look); return 0; }
    strlcpy(look->original, path, sizeof look->original);
    char text[PATH_SIZE + 32];
    snprintf(text, sizeof text, "%.40s, versions", nameIn(path));
    Window *window = createWindow(text, 24 + 76 * smallFont.cellWidth, 400 + STRIP_HEIGHT, WindowStyleResizable);
    snprintf(text, sizeof text, "@%s", path);
    rememberWindow(window, text);
    window->smallestWidth = 676;
    if (window->width < window->smallestWidth) window->width = window->smallestWidth;
    window->smallestHeight = LOOK_HEADER + 60 + STRIP_HEIGHT;
    window->context = look;
    look->window = window;
    window->draw = drawLook;
    window->resized = wrapLines;
    window->closeWanted = closeLook;
    window->scrolled = scrollLook;
    window->keyPressed = pressVersionKey;
    window->pointerEvent = pressTimeline;
    look->backButton = addButton(window, 560, 16, 104, 30, "Bring Back", bringChosenBack);
    look->next = allLooks;
    allLooks = look;
    showMoment(look, look->versionCount - !exists(path));
    return 1;
}

static void askForVersions(const char *path) {
    if (!openVersions(path)) showNotice("There are no older versions", "What a file in Home held is kept each time it changes or is removed.");
}

// Text of today goes to the Editor. The rest is only looked at, and so is the past.
static void openFile(const char *path) {
    char start[4096];
    struct X51FileInformation information;
    int isForEditor = 0, descriptor = isWithin(path, LAYERS_PATH) || x51FileInformation(path, &information, 1) < 0 || information.kind != X51KindFile
        || information.size > 2 * 1024 * 1024 ? -1 : open(path, O_RDONLY);
    if (descriptor >= 0) {
        ssize_t count = read(descriptor, start, sizeof start);
        isForEditor = count >= 0 && isText(start, (int)count);
        close(descriptor);
    }
    if (!isForEditor) { openLook(path); return; }
    int status = launchProgramWith("/Apps/Editor", path);
    if (status < 0) showFailure(path, status);
}

// MARK: - The menu

static View *frontView(void) {
    for (View *view = allViews; view; view = view->next) if (view->window->isFocused) return view;
    return desktop;
}
static Look *frontLook(void) {
    for (Look *look = allLooks; look; look = look->next) if (look->window->isFocused) return look;
    return NULL;
}

static int countSelected(const View *view) { int count = 0; for (int index = 0; index < view->count; index++) count += view->entries[index].isSelected && !view->entries[index].isBasket; return count; }

static void openNewWindow(MenuItem *item) {
    char path[PATH_SIZE];
    directoryPath(frontView(), path);
    openFolder(path);
}

static void createFolder(MenuItem *item) {
    View *view = frontView();
    char path[PATH_SIZE], directory[PATH_SIZE];
    directoryPath(view, directory);
    if (isWithin(directory, LAYERS_PATH)) { showNotice("A layer never changes", "It is the volume as it was."); return; }
    findFreeName(directory, "New Folder", path);
    if (mkdir(path, 0777) < 0) { showFailure(path, -errno); return; }
    rescanAll();
    Entry *entry = findEntry(view, nameIn(path));
    if (!entry) return;
    chooseOnly(view, entry);
    beginRenaming(view, entry);
}

static void openSelected(MenuItem *item) {
    View *view = frontView();
    char names[16][NAME_SIZE];
    int count = 0;
    for (int index = 0; index < view->count && count < 16; index++) if (view->entries[index].isSelected) strlcpy(names[count++], view->entries[index].name, NAME_SIZE);
    for (int index = 0; index < count; index++) { // a folder opened in this window ends it
        const Entry *entry = findEntry(view, names[index]);
        if (entry) openEntry(view, entry);
    }
}

static void renameSelected(MenuItem *item) {
    View *view = frontView();
    for (int index = 0; index < view->count; index++) if (view->entries[index].isSelected) { beginRenaming(view, &view->entries[index]); return; }
}

static void addSelected(const View *view) {
    char path[PATH_SIZE];
    for (int index = 0; index < view->count; index++) {
        if (!view->entries[index].isSelected || view->entries[index].isBasket) continue;
        entryPath(view, &view->entries[index], path);
        addToTransfer(path, NULL);
    }
}

static void duplicateSelected(MenuItem *item) {
    const View *view = frontView();
    char directory[PATH_SIZE];
    directoryPath(view, directory);
    if (isWithin(directory, LAYERS_PATH)) return;
    beginTransfer(directory, 1);
    addSelected(view);
    runTransfer(ChoiceAsk);
}

// What was gathered for the transfer is gone for good once this is answered with 0.
static void removeForGood(int choice) {
    if (choice != 0) return;
    for (int index = 0; index < transfer.count; index++) {
        const char *path = transfer.items[index].path;
        int isLayer = isInLayer(path), status = isLayer ? x51DeleteLayer(nameIn(path)) : removeTree(path);
        if (status < 0) { rescanAll(); showFailure(path, status); return; }
    }
    rescanAll();
}

static void askToRemove(const char *title, const char *detail) {
    static const char *const labels[] = { "Remove", "Cancel" };
    if (transfer.count) askQuestion(title, detail, labels, 2, removeForGood);
}

static void removeSelected(void) {
    const View *view = frontView();
    if (!countSelected(view)) return;
    if (view->layer[0]) { showNotice("A layer never changes", "Remove the whole layer in the folder Layers instead."); return; }
    beginTransfer(basket, 0);
    addSelected(view);
    if (strcmp(view->path, LAYERS_PATH) == 0) askToRemove("Let go of what this layer kept?", "Files that only it still has are lost.");
    else if (isWithin(view->path, VERSIONS_PATH)) askToRemove("Forget these older versions?", "They cannot be had back, except from a layer.");
    else if (isWithin(view->path, basket)) askToRemove("Remove this for good?", "It cannot be put back, except from a layer.");
    else runTransfer(ChoiceAsk);
}
static void chooseRemove(MenuItem *item) { removeSelected(); }

static void emptyBasket(MenuItem *item) {
    DIR *directory = opendir(basket);
    struct dirent *entry;
    char path[PATH_SIZE];
    beginTransfer(basket, 0);
    while (directory && (entry = readdir(directory))) { joinPath(path, basket, entry->d_name); addToTransfer(path, NULL); }
    if (directory) closedir(directory);
    if (!transfer.count) showNotice("The basket is empty", "There is nothing to remove.");
    askToRemove("Empty the basket?", "What is in it cannot be put back, except from a layer.");
}

static void putBack(MenuItem *item) {
    const View *view = frontView();
    if (strcmp(view->path, basket) != 0 || view->layer[0]) { showNotice("Put Back", "Select something in the basket first."); return; }
    char target[PATH_SIZE] = "";
    for (int index = 0; index < view->count; index++) {
        char path[PATH_SIZE], from[PATH_SIZE];
        if (!view->entries[index].isSelected) continue;
        entryPath(view, &view->entries[index], path);
        int length = x51GetAttribute(path, "cameFrom", from, sizeof from - 1);
        from[length < 0 || length >= (int)sizeof from ? 0 : length] = 0;
        if (!exists(from)) strcpy(from, home);
        if (target[0] && strcmp(target, from) != 0) continue;   // one folder at a time
        if (!target[0]) { strcpy(target, from); beginTransfer(target, 0); }
        addToTransfer(path, NULL);
    }
    if (target[0]) runTransfer(ChoiceAsk);
}

static void closeFront(MenuItem *item) {
    if (frontLook()) closeLook(frontLook()->window);
    else if (frontView() != desktop) closeView(frontView()->window);
}

static char **copiedPaths;
static int copiedCount;

static void copySelected(MenuItem *item) {
    const View *view = frontView();
    const Look *look = frontLook();
    int count = look ? 1 : countSelected(view), added = 0;
    if (!count) return;
    for (int index = 0; index < copiedCount; index++) free(copiedPaths[index]);
    char **grown = realloc(copiedPaths, (size_t)count * sizeof *grown);
    copiedCount = 0;
    if (!grown) return;
    copiedPaths = grown;
    if (look) copiedPaths[added++] = strdup(look->path);
    for (int index = 0; !look && index < view->count; index++) {
        char path[PATH_SIZE];
        if (!view->entries[index].isSelected || view->entries[index].isBasket) continue;
        entryPath(view, &view->entries[index], path);
        copiedPaths[added++] = strdup(path);
    }
    copiedCount = added;
}

static void pasteCopied(MenuItem *item) {
    char directory[PATH_SIZE];
    directoryPath(frontView(), directory);
    if (isWithin(directory, LAYERS_PATH)) { showNotice("A layer never changes", "It is the volume as it was."); return; }
    beginTransfer(directory, 1);
    for (int index = 0; index < copiedCount; index++) addToTransfer(copiedPaths[index], NULL);
    runTransfer(ChoiceAsk);
}

static void selectAll(MenuItem *item) {
    View *view = frontView();
    for (int index = 0; index < view->count; index++) view->entries[index].isSelected = !view->entries[index].isBasket;
    redrawWindow(view->window);
}

static void showDetails(MenuItem *item) {
    const View *view = frontView();
    char path[PATH_SIZE];
    for (int index = 0; index < view->count; index++) if (view->entries[index].isSelected) { entryPath(view, &view->entries[index], path); openLook(path); return; }
}

static void goUpInFront(MenuItem *item) { goUp(frontView()); }

static void goTo(MenuItem *item) {
    const char *const places[] = { home, "/", "/Apps", LAYERS_PATH, basket };
    View *view = frontView();
    if (view->isDesktop || frontLook()) openFolder(places[item->tag]); else showInView(view, places[item->tag], "");
}

static void keepLayer(MenuItem *item) {
    char name[48], moment[32];
    time_t now = time(NULL);
    strftime(moment, sizeof moment, "%e %b %H:%M", localtime(&now));
    const char *start = moment[0] == ' ' ? moment + 1 : moment;
    strlcpy(name, start, sizeof name);
    int status = x51CreateLayer(name);
    for (int number = 2; status == -X51ErrorExists && number < 100; number++) { snprintf(name, sizeof name, "%s %d", start, number); status = x51CreateLayer(name); }
    rescanAll();
    if (status == -X51ErrorNoSpace) showNotice("Ten layers are kept already", "Open Layers from the Go menu and remove one first.");
    else if (status < 0) showFailure("Layer", status);
    else { char title[96]; snprintf(title, sizeof title, "Kept as \"%s\"", name); showNotice(title, "Every folder window can go back to it."); }
}

// Of the selected file; with nothing selected, or a folder, all there are of what was in it.
static void showOlderVersions(MenuItem *item) {
    const View *view = frontView();
    const Look *look = frontLook();
    const Entry *entry = NULL;
    char path[PATH_SIZE], shelf[PATH_SIZE + 16], layer[48];
    if (look) { splitLayer(look->original[0] ? look->original : look->path, path, layer); askForVersions(path); return; }
    for (int index = 0; index < view->count && !entry; index++) if (view->entries[index].isSelected && !view->entries[index].isBasket) entry = &view->entries[index];
    if (entry) joinPath(path, view->path, entry->name); else strlcpy(path, view->path, sizeof path);
    if (isWithin(path, VERSIONS_PATH)) { if (entry) openEntry(frontView(), entry); return; }
    if (entry && entry->kind != X51KindDirectory) { askForVersions(path); return; }
    snprintf(shelf, sizeof shelf, VERSIONS_PATH "%s", path);
    if (exists(shelf)) openFolder(shelf); else askForVersions(path);
}

static void bringSelectedBack(MenuItem *item) {
    const View *view = frontView();
    const Look *look = frontLook();
    if (look && look->original[0]) { bringChosenBack(look->window, NULL); return; }
    if (look && isInLayer(look->path)) { pressBringBack(look->window, NULL); return; }
    if (!view->layer[0] || !countSelected(view)) { showNotice("Bring Back", "Go back to a layer in a folder window and select something there."); return; }
    char directory[PATH_SIZE];
    directoryPath(view, directory);
    prepareToBringBack(directory);
    addSelected(view);
    runTransfer(ChoiceAsk);
}

static void prepareMenu(void) {
    static const char *const places[] = { "Home", "Volume", "Programs", "Layers", "Basket" };
    Menu *menu = createMainMenu("Files", "The desktop and its folders.");
    Menu *file = addSubmenu(menu, "File"), *edit = addSubmenu(menu, "Edit"), *go = addSubmenu(menu, "Go"), *layer = addSubmenu(menu, "Layers");
    addMenuItem(file, "New Window", 'n', openNewWindow);
    addMenuItem(file, "New Folder", 'f', createFolder);
    addMenuItem(file, "Open", 'o', openSelected);
    addMenuItem(file, "Details", 'i', showDetails);
    addMenuItem(file, "Rename", 'e', renameSelected);
    addMenuItem(file, "Duplicate", 'd', duplicateSelected);
    addMenuItem(file, "Remove", 'r', chooseRemove);
    addMenuItem(file, "Put Back", 0, putBack);
    addMenuItem(file, "Empty Basket", 0, emptyBasket);
    addMenuItem(file, "Close", 'w', closeFront);
    addMenuItem(edit, "Copy", 'c', copySelected);
    addMenuItem(edit, "Paste", 'v', pasteCopied);
    addMenuItem(edit, "Select All", 'a', selectAll);
    addMenuItem(go, "Up", 'u', goUpInFront);
    for (int index = 0; index < 5; index++) addMenuItem(go, places[index], 0, goTo)->tag = index;
    addMenuItem(layer, "Keep Layer", 'l', keepLayer);
    addMenuItem(layer, "Bring Back", 'b', bringSelectedBack);
    addMenuItem(layer, "Older Versions", 't', showOlderVersions);
    showMainMenu(menu);
}

// MARK: - Start

// With a "-" before it the path is only looked at, as before the desktop was left; with a "@"
// its older versions are.
static void openPath(const char *path) {
    struct X51FileInformation information;
    if (path[0] == '-') { openLook(path + 1); return; }
    if (path[0] == '@') { askForVersions(path + 1); return; }
    int status = x51FileInformation(path, &information, 1);
    if (status < 0) showFailure(path, status);
    else if (information.kind == X51KindDirectory) openFolder(path);
    else openFile(path);
}

static void hearFromOthers(int port) { // the program open, and Files started a second time
    static char path[PATH_SIZE];
    int channel = x51AcceptPort(port, 0);
    if (channel < 0) return;
    struct X51PollEntry entry = { channel, X51_POLL_READ, 0 };
    if (x51Poll(&entry, 1, 500) > 0 && read(channel, path, sizeof path) == sizeof path && !path[PATH_SIZE - 1]) openPath(path);
    close(channel);
}

static void takeDisplay(int width, int height) { resizeWindow(desktop->window, width, height); }

static void takeSettings(void) {
    const Font *const fonts[] = { &fineFont, &middleFont, &smallFont };
    nameFont = fonts[systemSettings.iconTextSize];
    for (View *view = allViews; view; view = view->next) redrawWindow(view->window);
}

static void openHome(Window *window) { openFolder(home); }

int main(int count, char **arguments) {
    static char wanted[PATH_SIZE];
    const char *homeVariable = getenv("HOME");
    strlcpy(home, homeVariable ? homeVariable : "/Home", sizeof home);
    static char oldBasket[PATH_SIZE];
    joinPath(basket, home, ".Basket");
    joinPath(oldBasket, home, ".Wastebasket");     // what it was called at first
    strlcpy(wanted, count > 1 ? arguments[1] : home, sizeof wanted);
    int other = x51ConnectPort(FILES_PORT);
    if (other >= 0) { write(other, wanted, sizeof wanted); return 0; }
    int port = x51PublishPort(FILES_PORT);
    startApplication("Files");
    struct X51DisplayInformation display = readDisplay();
    rename(oldBasket, basket);
    mkdir(basket, 0755);
    int status = loadFont(&fineFont, "/System/Fonts/MeridianFine");
    if (status == 0) status = loadFont(&middleFont, "/System/Fonts/MeridianMiddle");
    if (status < 0) { fprintf(stderr, "Files: fonts: %s\n", strerror(-status)); return 1; }
    takeSettings();
    watchSystemSettings(takeSettings);

    Window *window = createWindow("Desktop", (int)display.width, (int)display.height, WindowStyleDesktop | WindowStyleStays);
    window->x = window->y = 0;
    window->draw = drawDesktop;
    window->reopenWanted = openHome;
    window->resized = placeAgain;
    watchDisplay(takeDisplay);
    desktop = createView(window);
    desktop->isDesktop = 1;
    strlcpy(desktop->path, home, sizeof desktop->path);
    rescanAll();
    prepareMenu();
    if (port >= 0) watchDescriptor(port, hearFromOthers);
    if (count > 1) openPath(wanted);
    repeatEvery(500, watchVolume);
    runApplication();
    return 0;
}
