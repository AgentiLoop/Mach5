// Files: the desktop, which is the user's home with its icons where they were put, the dock for
// files and folders with the basket at its end, and windows that show folders as they are now or as
// they were in any of the volume's layers.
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

#define TILE_HEIGHT 100         // with a name of up to two lines; the third adds to it
#define TILE_LINES 3            // a longer name is cut in its middle
#define GRID_LINES 2            // of a name in a tile of the grid
#define PLATE_WIDTH (tileIcon + 16)     // what is lit behind a selected icon
#define USUAL_ICON 52
#define ICON_TOP 6
#define LABEL_TOP (ICON_TOP + tileIcon + labelGap)
#define LINE_SPACING (nameFont->cellHeight - 1)
#define SNAP_REACH 24
#define ICONS_TOP 184           // on the desktop, clear of the main menu in its corner
#define MAIN_MENU_RIGHT 144     // the dock for files leaves its corner free, as that for programs does
#define MAIN_MENU_BOTTOM 192
#define DOCK_PADDING 4          // at both ends of the dock for files
#define DOCK_LINE_GAP 4         // there, between an icon and its name
#define AUTOMATIC_GAP 8         // icons nobody has placed stand apart, so that they are not joined

#define HEADER_HEIGHT 38
#define PATH_LEFT 150           // in the header, after its buttons
#define LIST_HEAD 22            // what the columns of a list are, below the header
#define ROW_NAME 32             // where the name begins in a row, after a small icon
#define ROW_ICON 18
#define ROW_END 24              // for the arrow of a folder
#define LINE_LIMIT NAME_SIZE
#define STRIP_HEIGHT 48         // the line of layers along the bottom
#define CONTENT_MARGIN 10
#define APPEAR_MILLISECONDS 170
#define DOUBLE_CLICK_MILLISECONDS 500

static Font tinyFont, fineFont, middleFont;
static const Font *nameFont = &smallFont;   // for the names of files
static int tileWidth = 192;                 // of an icon with its name
static int tileIcon = USUAL_ICON, labelGap = 2;     // the icon itself, and what is between it and its name
// Tiles are as large as those of the dock for files, and on the desktop they stand in a grid from edge to edge.
// This is how wide and high each is. 0: they have another width, and stand anywhere.
static int gridStep;

typedef enum { SameAsNow, ChangedSince, GoneSince } Difference;

typedef struct {
    char name[NAME_SIZE];
    uint32_t kind, node, size, modifiedTime, permissions;
    int x, y;                   // its tile's corner, or its row's
    int width, height, lineCount;   // of the tile or row; how many lines the name has
    int labelWidth, lineSpacing;    // of the widest of them, under an icon; from one to the next
    int cuts;                   // of links that were undone: CutLeft, CutAbove
    double shownX, shownY;      // on the way there
    uint32_t appearStart;       // 0: fully there
    int isSelected, isCarried;
    Difference difference;      // between a layer and now
    const Surface *icon;
    uint32_t drawnState;        // what the desktop last drew for it, and where
    Rectangle drawnFrame;
} Entry;

enum { CutLeft = 1, CutAbove = 2 };     // to the icon at its left, and to the one above it
typedef struct { int x, y, height; } Place;

typedef enum { ShowIcons, ShowList, ShowColumns } Shape;   // how a folder window shows what is in it

// A folder on the way to the one a window shows: a column to the left of it.
typedef struct {
    char path[PATH_SIZE];       // whole, with the layer
    Entry *entries;             // the next one on the way is selected
    int count;
    int left, width, height;    // the height of all its rows
    int scroll, isNew;
} Trail;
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
    int contentHeight;
    Button *shapeButtons[3];

    Shape shape;
    Trail *trails;              // as columns: the folders above this one, from the topmost
    int trailCount, firstTrail; // the ones before have no room
    int left;                   // where this folder's own column begins
    char scrolledPath[PATH_SIZE];   // how far down the folder shown before was
    int scrolledTo;
    int pointerX, pointerY;
    uint32_t openedTime;        // a folder, by a click

    // The held button.
    enum { HoldNothing, HoldEntry, HoldGroup, HoldLink, HoldBand, HoldKnob } hold;
    int heldLink[2];            // the numbers of its two icons
    char heldName[NAME_SIZE], clickedName[NAME_SIZE];
    uint32_t clickedTime;
    int holdX, holdY, bandX, bandY, isDoubleClick;

    char hoverName[NAME_SIZE];  // the folder something is held over
    int hoverColumn;            // the trail it is in, or -1
    Place ghosts[GHOST_LIMIT];  // where it would go on the desktop
    int ghostCount;

    int isRenaming, caret, typedShift;      // typedShift: how much of the name is left of its field since the last click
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
    int *lineStarts, lineCount, topLine, topOffset;     // and how much of that line is out of sight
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
static Shape usualShape;        // of the next window: as the last one was made
static enum { SortByName, SortByTime, SortBySize, SortByKind } sortOrder;   // of lists
static int sortsBackward;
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
    if (entry->kind == X51KindDirectory) return findIcon(strcmp(directory, LAYERS_PATH) == 0 || (strcmp(directory, "/") == 0 && (strcmp(entry->name, X51_LAYERS_DIRECTORY) == 0 || strcmp(entry->name, X51_VERSIONS_DIRECTORY) == 0)) ? "Layer" : "Folder");
    if (strcmp(directory, "/Apps") == 0) return findIcon(entry->name);
    return findIcon(entry->kind == X51KindFile && entry->permissions & 0111 ? "Program" : "Document");
}

// MARK: - Names, whole in rows and in up to three lines under icons

static int letterWidth(char letter) { char text[2] = { letter, 0 }; return textWidth(nameFont, text); }

// Where each line of a name begins if none is wider than `width`, and after them its end; how many there are.
static int wrapName(const char *name, int width, int starts[LINE_LIMIT + 1]) {
    int count = 0, at = 0;
    do {
        int start = at, end = at, breakAt = 0, used = 0;
        starts[count++] = at;
        for (; name[end]; end++) {
            used += letterWidth(name[end]);
            if (used > width && end > at) break;
            if (end > at && (name[end] == ' ' || name[end] == '-' || name[end] == '.' || name[end] == '_')) breakAt = end + (name[end] != '.');
        }
        at = name[end] && breakAt > at && breakAt - at >= (end - at) / 2 ? breakAt : end;
        int dots = at;  // "..." stays together
        while (dots > start && name[dots] == '.' && name[dots - 1] == '.') dots--;
        if (dots > start) at = dots;
    } while (name[at]);
    starts[count] = at;
    return count;
}

// One of these lines, without the space it was broken at.
static void lineOfName(const char *name, const int *starts, int line, char text[NAME_SIZE]) {
    int length = starts[line + 1] - starts[line];
    if (length > 1 && name[starts[line + 1]] && name[starts[line + 1] - 1] == ' ') length--;
    snprintf(text, NAME_SIZE, "%.*s", length, name + starts[line]);
}

// The letters of a name under an icon. In the grid they are as in the dock for files: the largest the whole name fits in.
static const Font *fontUnderIcon(const char *name) {
    const Font *const fonts[] = { &smallFont, &middleFont, &fineFont };
    for (int index = 0; gridStep && index < 3; index++) if (textWidth(fonts[index], name) <= tileWidth - 10) return fonts[index];
    return gridStep ? &fineFont : nameFont;
}

// The name as it is under an icon: with "..." for as much of its middle as is too long for the
// lines there are. Where they begin, and how many there are, is as wrapName has it.
static int wrapUnderIcon(const char *name, char shown[NAME_SIZE], int starts[LINE_LIMIT + 1]) {
    int length = (int)strlen(name), count;
    strlcpy(shown, name, NAME_SIZE);
    for (int kept = length - 3; (count = wrapName(shown, tileWidth - 10, starts)) > (gridStep ? GRID_LINES : TILE_LINES) && kept > 1; kept--)
        snprintf(shown, NAME_SIZE, "%.*s...%s", kept - kept / 2, name, name + length - kept / 2);
    return count;
}

// Of the tile for an icon of that name.
static int tileHeight(const char *name) {
    char shown[NAME_SIZE];
    int starts[LINE_LIMIT + 1], count = wrapUnderIcon(name, shown, starts);
    if (systemSettings.iconNameWidth == 3) return tileWidth;
    return TILE_HEIGHT + (count > 2 ? (count - 2) * LINE_SPACING : 0);
}

static void measureTile(Entry *entry) {
    char shown[NAME_SIZE], text[NAME_SIZE];
    int starts[LINE_LIMIT + 1];
    const Font *rowFont = nameFont;
    nameFont = fontUnderIcon(entry->name);
    entry->lineSpacing = LINE_SPACING;
    entry->lineCount = wrapUnderIcon(entry->name, shown, starts);
    entry->labelWidth = 0;
    for (int line = 0; line < entry->lineCount; line++) {
        lineOfName(shown, starts, line, text);
        int width = textWidth(nameFont, text);
        if (width > entry->labelWidth) entry->labelWidth = width;
    }
    nameFont = rowFont;
    entry->width = tileWidth;
    entry->height = tileHeight(entry->name);
}

static int tileContentOffset(const Entry *entry) {
    if (gridStep) return (gridStep - tileIcon - labelGap - smallFont.cellHeight) / 2 - ICON_TOP;       // as in the dock
    char shown[NAME_SIZE];
    int starts[LINE_LIMIT + 1], count = wrapUnderIcon(entry->name, shown, starts);
    return (tileHeight(entry->name) - (LABEL_TOP - ICON_TOP + count * LINE_SPACING)) / 2 - ICON_TOP;
}

// MARK: - The desktop's places

static int areaWidth(void) { return desktop->window->width - tileWidth; }
static int areaHeight(int height) { return desktop->window->height - height; }     // for a tile of that height
static int limited(int value, int least, int most) { return value > most ? most : value < least ? least : value; }

static int tilesOverlap(Place place, int x, int y, int height) { return abs(place.x - x) < tileWidth && place.y < y + height && y < place.y + place.height; }

// An icon that stays where it is while others are carried.
static int isObstacle(const Entry *entry, const Entry *placed) { return entry != placed && !entry->isCarried; }

static int isFree(Place place, const Entry *placed, const Place *others, int otherCount) {
    for (int index = 0; index < desktop->count; index++) {
        const Entry *entry = &desktop->entries[index];
        if (isObstacle(entry, placed) && tilesOverlap(place, entry->x, entry->y, entry->height)) return 0;
    }
    for (int index = 0; index < otherCount; index++) if (tilesOverlap(place, others[index].x, others[index].y, others[index].height)) return 0;
    return 1;
}

static int isInArea(Place place) { return place.x >= 0 && place.y >= 0 && place.x <= areaWidth() && place.y <= areaHeight(place.height); }

// The grid goes from one edge of the screen to the other, and ends over the basket. What is left when as many tiles as fit
// stand side by side is shared out between them, a few points each.
static int gridEnd(int isAcross) { // where the last tile begins
    int edge = systemSettings.fileDockEdge, isUpright = edge == DockAtLeft || edge == DockAtRight;
    int end = (isAcross ? desktop->window->width : desktop->window->height) - gridStep - (isAcross != isUpright ? DOCK_PADDING : 0);
    return end > 0 ? end : 0;
}
static int gridCount(int isAcross) { return gridEnd(isAcross) / gridStep + 1; }
static int gridPlace(int isAcross, int number) { int count = gridCount(isAcross); return count > 1 ? number * gridEnd(isAcross) / (count - 1) : 0; }
static double gridSpacing(int isAcross) { int count = gridCount(isAcross); return count > 1 ? gridEnd(isAcross) / (double)(count - 1) : gridStep; }

// Whether a dock that is always there is over that place.
static int isUnderDock(Place place) {
    int width = desktop->window->width, height = desktop->window->height, filesEdge = systemSettings.fileDockEdge;
    int filesEnd = filesEdge == DockAtLeft || filesEdge == DockAtRight ? height : width;
    const struct { int edge, depth, start, end; } docks[] = {
        { systemSettings.dockEdge, DOCK_DEPTH(systemSettings.dockIconSize), systemSettings.dockStart, systemSettings.dockEnd },
        { filesEdge, FILE_DOCK_DEPTH(systemSettings.dockIconSize), filesEnd - systemSettings.fileDockLength + DOCK_PADDING, filesEnd } };
    for (int index = 0; index < 2 && !systemSettings.dockHides; index++) {
        int edge = docks[index].edge, isUpright = edge == DockAtLeft || edge == DockAtRight;
        int fromEdge = edge == DockAtLeft ? place.x : edge == DockAtTop ? place.y : edge == DockAtRight ? width - place.x - tileWidth : height - place.y - place.height;
        int start = isUpright ? place.y : place.x, end = start + (isUpright ? place.height : tileWidth);
        if (fromEdge < docks[index].depth && start < docks[index].end && end > docks[index].start) return 1;
    }
    return 0;
}

// Moves all of them as many tiles, so that each stands in a free one, if there is such a place.
static void moveToGrid(Place *places, int count) {
    int bestColumn = -1, bestRow = 0, bestDistance = 0x7FFFFFFF;
    const int columns = gridCount(1), rows = gridCount(0);
    const Place first = places[0];
    for (int row = 0; row < rows; row++) for (int column = 0; column < columns; column++) {
        int moveX = gridPlace(1, column) - first.x, moveY = gridPlace(0, row) - first.y, distance = moveX * moveX + moveY * moveY, fits = distance < bestDistance;
        for (int index = 0; index < count && fits; index++) {
            int across = column + (int)round((places[index].x - first.x) / gridSpacing(1)), down = row + (int)round((places[index].y - first.y) / gridSpacing(0));
            Place place = { gridPlace(1, across), gridPlace(0, down), gridStep };
            fits = across >= 0 && across < columns && down >= 0 && down < rows && !isUnderDock(place) && isFree(place, NULL, NULL, 0);
        }
        if (fits) { bestDistance = distance; bestColumn = column; bestRow = row; }
    }
    for (int index = 0; index < count && bestColumn >= 0; index++) {
        places[index].x = gridPlace(1, bestColumn + (int)round((places[index].x - first.x) / gridSpacing(1)));
        places[index].y = gridPlace(0, bestRow + (int)round((places[index].y - first.y) / gridSpacing(0)));
    }
}

// The free place nearest to `place`; it stays as it is if there is none.
static Place nearestFree(Place place, const Entry *placed, const Place *others, int otherCount) {
    place.x = limited(place.x, 0, areaWidth());
    place.y = limited(place.y, 0, areaHeight(place.height));
    if (!gridStep && isFree(place, placed, others, otherCount)) return place;
    Place best = place, tried = place;
    int bestDistance = 0x7FFFFFFF;
    if (gridStep) {
        for (int row = 0; row < gridCount(0); row++) for (int column = 0; column < gridCount(1); column++) {
            tried.x = gridPlace(1, column);
            tried.y = gridPlace(0, row);
            int distance = (tried.x - place.x) * (tried.x - place.x) + (tried.y - place.y) * (tried.y - place.y);
            if (distance < bestDistance && !isUnderDock(tried) && isFree(tried, placed, others, otherCount)) { bestDistance = distance; best = tried; }
        }
        return best;
    }
    for (tried.y = 0; tried.y <= areaHeight(place.height); tried.y += 10) for (tried.x = 0; tried.x <= areaWidth(); tried.x += 12) {
        int distance = (tried.x - place.x) * (tried.x - place.x) + (tried.y - place.y) * (tried.y - place.y);
        if (distance < bestDistance && isFree(tried, placed, others, otherCount)) { bestDistance = distance; best = tried; }
    }
    return best;
}

// Moves the places, all alike, so that one of them stands exactly beside, above or below an
// icon it is near to. Then each goes where there is room.
static void snapPlaces(Place *places, int count) {
    int bestX = 0, bestY = 0, bestDistance = 0x7FFFFFFF;
    if (gridStep && count) moveToGrid(places, count);
    for (int moved = 0; moved < count && !gridStep; moved++) for (int index = 0; index < desktop->count; index++) {
        const Entry *entry = &desktop->entries[index];
        if (!isObstacle(entry, NULL)) continue;
        const int sides[4][2] = { { tileWidth, 0 }, { -tileWidth, 0 }, { 0, entry->height }, { 0, -places[moved].height } };
        for (int side = 0; side < 4; side++) {
            int moveX = entry->x + sides[side][0] - places[moved].x, moveY = entry->y + sides[side][1] - places[moved].y, distance = abs(moveX) + abs(moveY);
            if (abs(moveX) > SNAP_REACH || abs(moveY) > SNAP_REACH || distance >= bestDistance) continue;
            int fits = 1;
            for (int other = 0; other < count && fits; other++) {
                Place place = { places[other].x + moveX, places[other].y + moveY, places[other].height };
                fits = isInArea(place) && isFree(place, NULL, NULL, 0);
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

// In the grid there may be a little between two that stand side by side, but less than there is room for a third in.
static int areNext(int distance, int length) { return gridStep ? distance >= length && distance < 2 * length : distance == length; }
static int areJoined(const Entry *a, const Entry *b) {
    return (a->y == b->y && areNext(abs(a->x - b->x), tileWidth)) || (a->x == b->x && areNext(abs(a->y - b->y), a->y < b->y ? a->height : b->height));
}

// Icons that stand together are linked until somebody undoes that. It is kept with the one at the right, or below.
static Entry *laterOf(Entry *a, Entry *b) { return a->y == b->y ? (a->x > b->x ? a : b) : a->y > b->y ? a : b; }
static int cutBetween(const Entry *a, const Entry *b) { return a->y == b->y ? CutLeft : CutAbove; }
static int areLinked(const Entry *a, const Entry *b) { return areJoined(a, b) && !(laterOf((Entry *)a, (Entry *)b)->cuts & cutBetween(a, b)); }

static void saveCuts(const Entry *entry) {
    char text[2] = { (char)('0' + entry->cuts), 0 }, path[PATH_SIZE];
    joinPath(path, home, entry->name);
    if (entry->cuts) x51SetAttribute(path, "unlinked", text, 1); else x51RemoveAttribute(path, "unlinked");
}
static int loadCuts(const Entry *entry) {
    char text[2] = "", path[PATH_SIZE];
    joinPath(path, home, entry->name);
    if (x51GetAttribute(path, "unlinked", text, 1) != 1) return 0;
    return text[0] >= '0' && text[0] <= '3' ? text[0] - '0' : 0;
}
static void setLinked(Entry *a, Entry *b, int linked) {
    Entry *later = laterOf(a, b);
    int cuts = linked ? later->cuts & ~cutBetween(a, b) : later->cuts | cutBetween(a, b);
    if (cuts == later->cuts) return;
    later->cuts = cuts;
    saveCuts(later);
}

static void savePlace(const Entry *entry) {
    char text[32], path[PATH_SIZE];
    snprintf(text, sizeof text, "%d %d", entry->x, entry->y);
    joinPath(path, home, entry->name);
    x51SetAttribute(path, "position", text, strlen(text)); // a file that may not be changed is placed anew each time
}

// The place an icon was given, which may lie outside a screen that is smaller now.
static int loadPlace(const Entry *entry, Place *place) {
    char text[32] = "", path[PATH_SIZE], *end;
    joinPath(path, home, entry->name);
    int length = x51GetAttribute(path, "position", text, sizeof text - 1);
    text[length < 0 ? 0 : limited(length, 0, sizeof text - 1)] = 0;
    if (length <= 0) return 0;
    place->x = (int)strtol(text, &end, 10);
    place->y = (int)strtol(end, NULL, 10);
    place->height = entry->height;
    return 1;
}

// Gives an icon its place: where it was put, or the first gap at the left. One put where the
// screen does not reach is shown in it for now and keeps its place for a larger one, and so
// does one that has to make room, unless `keeps`.
static void placeEntry(Entry *entry, int keeps) {
    Place place;
    if (loadPlace(entry, &place)) {
        Place found = nearestFree(place, entry, NULL, 0);
        entry->x = found.x;
        entry->y = found.y;
        if (keeps && isInArea(place) && (found.x != place.x || found.y != place.y)) savePlace(entry);
        return;
    }
    if (gridStep) { // the first tile that is free, and not linked to those beside it: nobody put them together
        Place found = nearestFree((Place){ 0, ICONS_TOP, entry->height }, entry, NULL, 0);
        for (int column = 0, isPlaced = 0; column < gridCount(1) && !isPlaced; column++) for (int row = 0; row < gridCount(0) && !isPlaced; row++) {
            Place tried = { gridPlace(1, column), gridPlace(0, row), gridStep };
            if (tried.y >= ICONS_TOP && !isUnderDock(tried) && isFree(tried, entry, NULL, 0)) { found = tried; isPlaced = 1; }
        }
        entry->x = found.x;
        entry->y = found.y;
        savePlace(entry);
        for (int index = 0; index < desktop->count; index++) if (areJoined(entry, &desktop->entries[index])) setLinked(entry, &desktop->entries[index], 0);
        return;
    }
    int left = 20;      // clear of the docks
    if (systemSettings.dockEdge == DockAtLeft) left = 20 + systemSettings.dockIconSize * 3 / 2;
    if (systemSettings.fileDockEdge == DockAtLeft) left = 20 + FILE_DOCK_DEPTH(systemSettings.dockIconSize);
    entry->x = left;
    entry->y = ICONS_TOP;
    for (int x = left, isPlaced = 0; x <= areaWidth() && !isPlaced; x += tileWidth + AUTOMATIC_GAP) {
        for (int y = ICONS_TOP; y <= areaHeight(entry->height) - 20 && !isPlaced; y += 4) {
            if (isFree((Place){ x, y - AUTOMATIC_GAP, entry->height + 2 * AUTOMATIC_GAP }, entry, NULL, 0)) { entry->x = x; entry->y = y; isPlaced = 1; }
        }
    }
    savePlace(entry);
}

// Places the icons that have shownX below 0: first those whose place is on the screen, so
// that the others go around them.
static void placeNewEntries(View *view, int keeps) {
    for (int index = 0; index < view->count; index++) if (view->entries[index].shownX < 0) view->entries[index].x = view->entries[index].y = -4 * tileWidth;
    for (int isSecondTime = 0; isSecondTime < 2; isSecondTime++) for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        Place place;
        if (entry->shownX < 0 && entry->x < 0 && (isSecondTime || (loadPlace(entry, &place) && isInArea(place)))) placeEntry(entry, keeps);
    }
}

static void setTiles(int step, int width) {
    gridStep = step;
    tileWidth = width;
    tileIcon = step ? systemSettings.dockIconSize : USUAL_ICON;
    labelGap = step ? DOCK_LINE_GAP : 2;
}

// Every icon goes into the grid, with what is linked to it. From where it is, and its place there is kept: then what only comes to
// stand side by side is not linked. Or, unless `keeps`, from the place that was kept, on a screen that may have had another size.
static void enterGrid(int step, int keeps) {
    typedef struct { int number, column, row; } Member;     // of a group; how many tiles from its first
    int count = desktop->count;
    Entry *before = malloc((size_t)(count + 1) * sizeof *before);
    Place *places = malloc((size_t)(count + 1) * sizeof *places);
    Member *group = malloc((size_t)(count + 1) * sizeof *group);
    char *wereLinked = calloc((size_t)count + 1, (size_t)count + 1), text[16];
    if (!before || !places || !group || !wereLinked) { fprintf(stderr, "Files: out of memory\n"); exit(1); }
    memcpy(before, desktop->entries, (size_t)count * sizeof *before);
    for (int index = 0; index < count && !keeps; index++) {
        Place place;
        if (loadPlace(&before[index], &place)) { before[index].x = place.x; before[index].y = place.y; }
    }
    for (int a = 0; a < count; a++) for (int b = 0; b < count; b++) wereLinked[a * count + b] = (char)(a != b && areLinked(&before[a], &before[b]));
    setTiles(step, step);
    for (int index = 0; index < count; index++) {
        measureTile(&desktop->entries[index]);
        desktop->entries[index].x = desktop->entries[index].y = -4 * step;      // not in the way until it has its turn
    }
    // First those whose place is on the screen, so that the others go around them.
    for (int isSecondTime = 0; isSecondTime < 2; isSecondTime++) for (int first = 0; first < count; first++) {
        const Entry *start = &before[first];
        int size = 1;
        if (desktop->entries[first].x >= 0 || (!isSecondTime && !isInArea((Place){ start->x, start->y, step }))) continue;
        group[0] = (Member){ first, 0, 0 };
        for (int known = 0; known < size; known++) for (int other = 0; other < count; other++) {
            const Entry *from = &before[group[known].number], *to = &before[other];
            int isIn = !wereLinked[group[known].number * count + other];
            for (int index = 0; index < size && !isIn; index++) isIn = group[index].number == other;
            if (!isIn) group[size++] = (Member){ other, group[known].column + (to->x > from->x) - (to->x < from->x), group[known].row + (to->y > from->y) - (to->y < from->y) };
        }
        for (int index = 0; index < size; index++) places[index] = (Place){ start->x + (int)round(group[index].column * gridSpacing(1)), start->y + (int)round(group[index].row * gridSpacing(0)), step };
        snapPlaces(places, size);
        for (int index = 0; index < size; index++) { desktop->entries[group[index].number].x = places[index].x; desktop->entries[group[index].number].y = places[index].y; }
    }
    for (int a = 0; a < count && keeps; a++) {
        savePlace(&desktop->entries[a]);
        for (int b = a + 1; b < count; b++) if (areJoined(&desktop->entries[a], &desktop->entries[b])) setLinked(&desktop->entries[a], &desktop->entries[b], wereLinked[a * count + b]);
    }
    snprintf(text, sizeof text, "%d", step);
    if (keeps) saveSetting("Files", "grid", text);
    free(before); free(places); free(group); free(wereLinked);
}

// The screen or the icons have another size: every icon goes where it belongs, from where it is.
static void placeAgain(Window *window) {
    if (gridStep) { enterGrid(gridStep, 0); return; }
    for (int index = 0; index < desktop->count; index++) desktop->entries[index].shownX -= 100000;
    placeNewEntries(desktop, 0);
    for (int index = 0; index < desktop->count; index++) desktop->entries[index].shownX += 100000;
}

// MARK: - Reading folders

static int dockedAt(const char *path);
static void refreshDocked(void);

static const char *kindOf(const Entry *entry) {
    if (entry->kind == X51KindDirectory) return "Folder";
    return entry->kind != X51KindFile ? "Device" : entry->permissions & 0111 ? "Program" : "Document";
}

static int compareNames(const void *left, const void *right) {
    const Entry *first = left, *second = right;
    int firstIsFolder = first->kind == X51KindDirectory, secondIsFolder = second->kind == X51KindDirectory;
    if (firstIsFolder != secondIsFolder) return secondIsFolder - firstIsFolder;
    int order = strcasecmp(first->name, second->name);
    return order ? order : strcmp(first->name, second->name);
}

// As the head of a list says; folders stay first.
static int compareInList(const void *left, const void *right) {
    const Entry *first = left, *second = right;
    int order = 0;
    if ((first->kind == X51KindDirectory) != (second->kind == X51KindDirectory)) return compareNames(left, right);
    if (sortOrder == SortByTime) order = (first->modifiedTime > second->modifiedTime) - (first->modifiedTime < second->modifiedTime);
    if (sortOrder == SortBySize) order = (first->size > second->size) - (first->size < second->size);
    if (sortOrder == SortByKind) order = strcmp(kindOf(first), kindOf(second));
    if (!order) order = sortOrder == SortByName ? compareNames(left, right) : 0;
    if (!order) return compareNames(left, right);
    return sortsBackward ? -order : order;
}

static Entry *findEntry(const View *view, const char *name) {
    for (int index = 0; index < view->count && name[0]; index++) if (strcmp(view->entries[index].name, name) == 0) return &view->entries[index];
    return NULL;
}

static int columnsOf(const View *view) { int columns = (view->window->width - 2 * CONTENT_MARGIN - 8) / tileWidth; return columns > 0 ? columns : 1; }
static int contentTop(const View *view) { return view->isDesktop ? 0 : HEADER_HEIGHT + (view->shape == ShowList ? LIST_HEAD : 0); }
static int visibleHeight(const View *view) { return view->window->height - contentTop(view) - STRIP_HEIGHT; }

static void scrollTo(View *view, int position) {
    int most = view->contentHeight - visibleHeight(view);
    view->wantedScroll = limited(position, 0, most > 0 ? most : 0);
    redrawWindow(view->window);
}

// Where the columns of a list are. The name has the most room; when there is little the others go.
typedef struct { int nameEnd, timeLeft, sizeEnd, kindLeft; } ListColumns;  // 0: not there

static ListColumns listColumns(const View *view) {
    ListColumns columns = { view->window->width - 14, 0, 0, 0 };
    int time = textWidth(nameFont, "30 Nov 2026 20:00") + 20, size = textWidth(nameFont, "1023 bytes") + 20, kind = textWidth(nameFont, "Document") + 20;
    int spare = columns.nameEnd - ROW_NAME - 150;
    int hasSize = spare >= size, hasTime = spare >= size + time, hasKind = spare >= size + time + kind;
    if (hasKind) { columns.nameEnd -= kind; columns.kindLeft = columns.nameEnd + 20; }
    if (hasSize) { columns.sizeEnd = columns.nameEnd; columns.nameEnd -= size; }
    if (hasTime) { columns.nameEnd -= time; columns.timeLeft = columns.nameEnd + 20; }
    return columns;
}

// Puts entries one under the other, each as high as its name needs; how high all are.
static int stackRows(Entry *entries, int count, int left, int width, int nameWidth) {
    int top = 4, starts[LINE_LIMIT + 1];
    for (int index = 0; index < count; index++) {
        Entry *entry = &entries[index];
        entry->lineCount = wrapName(entry->name, nameWidth, starts);
        entry->x = left;
        entry->y = top;
        entry->width = width;
        entry->height = entry->lineCount * LINE_SPACING + 7;
        if (entry->height < ROW_ICON + 4) entry->height = ROW_ICON + 4;
        top += entry->height;
    }
    return top + 4;
}

// As wide as its longest name, if that leaves room for the others.
static int columnWidth(const View *view, const Entry *entries, int count) {
    int widest = 0;
    for (int index = 0; index < count; index++) { int width = textWidth(nameFont, entries[index].name); if (width > widest) widest = width; }
    return limited(ROW_NAME + widest + ROW_END, 130, view->window->width * 6 / 10);
}

static void scrollTrail(const View *view, Trail *trail, int position) {
    int most = trail->height - visibleHeight(view);
    trail->scroll = limited(position, 0, most > 0 ? most : 0);
}

// This folder's column stands at the right end, and before it those above it that there is room for.
static void placeColumns(View *view) {
    int room = view->window->width - columnWidth(view, view->entries, view->count), first = view->trailCount;
    for (int index = 0; index < view->trailCount; index++) view->trails[index].width = columnWidth(view, view->trails[index].entries, view->trails[index].count);
    while (first > 0 && room >= view->trails[first - 1].width) room -= view->trails[--first].width;
    view->firstTrail = first;
    view->left = 0;
    for (int index = first; index < view->trailCount; index++) {
        Trail *trail = &view->trails[index];
        trail->left = view->left;
        trail->height = stackRows(trail->entries, trail->count, trail->left, trail->width, trail->width - ROW_NAME - ROW_END);
        view->left += trail->width;
        scrollTrail(view, trail, trail->scroll);
        for (int row = 0; row < trail->count && trail->isNew; row++) {
            const Entry *entry = &trail->entries[row];
            if (!entry->isSelected) continue;
            if (entry->y < trail->scroll) scrollTrail(view, trail, entry->y - 4);
            if (entry->y + entry->height > trail->scroll + visibleHeight(view)) scrollTrail(view, trail, entry->y + entry->height + 4 - visibleHeight(view));
        }
        trail->isNew = 0;
    }
}

static void layOut(View *view) {
    if (view->isDesktop) return;
    int width = view->window->width;
    view->left = 0;
    if (view->shape == ShowList) {
        view->contentHeight = stackRows(view->entries, view->count, 0, width, listColumns(view).nameEnd - ROW_NAME);
    } else if (view->shape == ShowColumns) {
        placeColumns(view);
        view->contentHeight = stackRows(view->entries, view->count, view->left, width - view->left, width - view->left - ROW_NAME - ROW_END);
    } else {
        int columns = columnsOf(view), top = CONTENT_MARGIN, tallest = 0;
        for (int index = 0; index < view->count; index++) {
            Entry *entry = &view->entries[index];
            if (index % columns == 0) { top += tallest; tallest = 0; }
            measureTile(entry);
            entry->x = CONTENT_MARGIN + index % columns * tileWidth;
            entry->y = top;
            if (entry->height > tallest) tallest = entry->height;
        }
        view->contentHeight = top + tallest + CONTENT_MARGIN;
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

// What is under that name in the folder; 0 if it cannot be known.
static int readEntry(const char *directory, const char *name, Entry *entry) {
    char path[PATH_SIZE];
    struct X51FileInformation information;
    *entry = (Entry){ 0 };
    strlcpy(entry->name, name, sizeof entry->name);
    joinPath(path, directory, entry->name);
    if (x51FileInformation(path, &information, 1) < 0 && x51FileInformation(path, &information, 0) < 0) return 0;
    entry->kind = information.kind;
    entry->node = information.node;
    entry->size = information.size;
    entry->modifiedTime = information.modifiedTime;
    entry->permissions = information.permissions;
    return 1;
}

static void freeTrails(Trail *trails, int count) {
    for (int index = 0; index < count; index++) free(trails[index].entries);
    free(trails);
}

// Reads the folders above the one in sight. Those that were there stay scrolled as they were.
static void readTrails(View *view) {
    Trail *before = view->trails;
    int countBefore = view->trailCount, count = 0;
    char path[PATH_SIZE], whole[PATH_SIZE], next[NAME_SIZE];
    for (const char *letter = view->path; view->shape == ShowColumns && view->path[1] && *letter; letter++) count += *letter == '/';
    view->trails = count ? calloc((size_t)count, sizeof *view->trails) : NULL;
    view->trailCount = view->trails ? count : 0;
    directoryPath(view, whole);
    strlcpy(path, view->path, sizeof path);
    for (int index = view->trailCount - 1; index >= 0; index--) {
        Trail *trail = &view->trails[index];
        char parent[PATH_SIZE];
        strlcpy(next, nameIn(path), sizeof next);
        directoryOf(path, parent);
        strlcpy(path, parent, sizeof path);
        if (view->layer[0]) snprintf(trail->path, PATH_SIZE, LAYERS_PATH "/%s%s", view->layer, path[1] ? path : "");
        else strlcpy(trail->path, path, PATH_SIZE);
        trail->isNew = 1;
        for (int old = 0; old < countBefore; old++) if (strcmp(before[old].path, trail->path) == 0) { trail->scroll = before[old].scroll; trail->isNew = 0; }
        if (trail->isNew && strcmp(view->scrolledPath, trail->path) == 0) trail->scroll = view->scrolledTo;
        DIR *opened = opendir(trail->path);
        for (struct dirent *listed; opened && (listed = readdir(opened));) {
            Entry entry;
            if (listed->d_name[0] == '.' || !readEntry(trail->path, listed->d_name, &entry)) continue;
            entry.icon = iconFor(trail->path, &entry);
            entry.isSelected = strcmp(entry.name, next) == 0;
            Entry *grown = realloc(trail->entries, (size_t)(trail->count + 1) * sizeof *grown);
            if (!grown) break;
            trail->entries = grown;
            grown[trail->count++] = entry;
        }
        if (opened) closedir(opened);
        if (trail->count) qsort(trail->entries, (size_t)trail->count, sizeof *trail->entries, compareNames);
    }
    freeTrails(before, countBefore);
}

// Reads the folder again. Icons that were there stay as they were; new ones grow in.
static void scan(View *view) {
    char directory[PATH_SIZE];
    Entry *found = NULL;
    int count = 0, hadAny = view->count != 0, hasChanged = view->shape == ShowColumns, wasMissing = view->isMissing;
    uint32_t now = x51Milliseconds();
    directoryPath(view, directory);
    DIR *opened = opendir(directory);
    struct dirent *listed;
    view->isMissing = !opened;
    while (opened && (listed = readdir(opened))) {
        Entry entry;
        char path[PATH_SIZE];
        if (listed->d_name[0] == '.') continue;
        joinPath(path, directory, listed->d_name);
        if (view->isDesktop && dockedAt(path) >= 0) continue;      // it stands there instead
        if (!readEntry(directory, listed->d_name, &entry)) continue;
        if (view->isDesktop) measureTile(&entry);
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
            entry.cuts = before->cuts;
            entry.isSelected = before->isSelected; entry.isCarried = before->isCarried;
            entry.drawnState = before->drawnState; entry.drawnFrame = before->drawnFrame;
            if (view->isDesktop && (before->node != entry.node || before->height != entry.height)) entry.shownX = -1; // another file under the name, or a longer name: find its place
        } else {
            hasChanged = 1;
            if (view->isDesktop) entry.cuts = loadCuts(&entry);
            entry.shownX = -1;
            entry.appearStart = now ? now : 1;
        }
        Entry *grown = realloc(found, (size_t)(count + 1) * sizeof *found);
        if (!grown) break;
        found = grown;
        found[count++] = entry;
    }
    if (opened) closedir(opened);
    if (count) qsort(found, (size_t)count, sizeof *found, view->shape == ShowList ? compareInList : compareNames);
    for (int index = 0; index < view->count; index++) view->dirty = unionOf(view->dirty, view->entries[index].drawnFrame);
    hasChanged |= count != view->count || wasMissing != view->isMissing;
    free(view->entries);
    view->entries = found;
    view->count = count;
    readTrails(view);
    if (view->isDesktop) placeNewEntries(view, hadAny);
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
    refreshDocked();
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
    transfer.items[transfer.count++] = (TransferItem){ strdup(path), place != NULL, place ? *place : (Place){ 0, 0, 0 } };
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
    x51RemoveAttribute(place, "unlinked");
    return 0;
}

static void settleAt(const char *path, Place place) { // on the desktop
    Entry *entry = findEntry(desktop, nameIn(path));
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
    if (isSamePlace && !transfer.copies) {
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
    x51RemoveAttribute(destination, "unlinked");
    if (item->hasPlace) settleAt(destination, item->place);
    else if (positionLength > 0 && positionLength <= (int)sizeof position) x51SetAttribute(destination, "position", position, (size_t)positionLength);
    return 0;
}

// Whether it is one of those that are moved: by its name, or by the place it was given.
static int isTransferred(const Entry *entry) {
    char path[PATH_SIZE];
    joinPath(path, home, entry->name);
    for (int index = 0; index < transfer.count; index++) {
        const TransferItem *item = &transfer.items[index];
        if (strcmp(item->path, path) == 0 || (item->hasPlace && item->place.x == entry->x && item->place.y == entry->y)) return 1;
    }
    return 0;
}
// What comes away from an icon or is put beside one is linked again the next time; what moves together stays as it is.
static void forgetCuts(void) {
    for (int index = 0; desktop && index < desktop->count; index++) for (int other = index + 1; other < desktop->count; other++) {
        Entry *a = &desktop->entries[index], *b = &desktop->entries[other];
        if (areJoined(a, b) && !areLinked(a, b) && isTransferred(a) != isTransferred(b)) setLinked(a, b, 1);
    }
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
    forgetCuts();
    for (int index = 0; index < transfer.count; index++) {
        int status = transferOne(&transfer.items[index], choice);
        if (status < 0 && !failed) { failed = transfer.items[index].path; failure = status; }
    }
    rescanAll();
    forgetCuts();
    if (failed) showFailure(failed, failure);
}

// MARK: - Drawing icons

static const View *typedView;           // whose field that was,
static Rectangle typedFrame;            // and where

// The first letter of the name that is shown, and how wide those before it are, so that the caret is in sight.
static const char *firstTyped(const View *view, int width, int caretX, int *skipped) {
    const char *text = view->typedName;
    int offset = view->typedShift < caretX ? view->typedShift : caretX;
    if (caretX - width + 14 > offset) offset = caretX - width + 14;
    for (*skipped = 0; offset > *skipped && *text;) *skipped += letterWidth(*text++);
    return text;
}

static void drawTypedName(const Surface *surface, const View *view, Rectangle field) {
    int width = field.width, skipped;
    char beforeCaret[NAME_SIZE];
    typedView = view;
    typedFrame = field;
    snprintf(beforeCaret, sizeof beforeCaret, "%.*s", view->caret, view->typedName);
    int caretX = textWidth(nameFont, beforeCaret);
    fill(surface, field.x, field.y, width, field.height, COLOR_ACCENT_WARM)->cornerRadius = 5;
    fill(surface, field.x + 1, field.y + 1, width - 2, field.height - 2, 0xFFF6F8FB)->cornerRadius = 4;
    // The parts before and after the field are drawn over by nobody: the text starts later instead.
    const char *text = firstTyped(view, width, caretX, &skipped);
    char shown[NAME_SIZE];
    strlcpy(shown, text, sizeof shown);
    while (textWidth(nameFont, shown) > width - 8 && shown[0]) shown[strlen(shown) - 1] = 0;
    drawText(nameFont, surface, field.x + 5, field.y + 2, shown, COLOR_EDGE);
    fill(surface, field.x + 4 + caretX - skipped, field.y + 3, 2, field.height - 6, 0xFF2F62A8);
}

static void drawIcon(const Surface *surface, const Entry *entry, int left, int top, int size) {
    if (size <= 0) return;
    struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, size > entry->icon->width && entry->icon->fine ? entry->icon->fine : entry->icon, surface, left, top);
    picture->destinationWidth = picture->destinationHeight = (int16_t)size;
    picture->opacity = entry->isCarried ? 80 : 255;
}

// Puts the caret between the letters nearest to it; whether that was in the field.
static int clickTypedName(View *view, int x, int y) {
    if (typedView != view || x < typedFrame.x || x >= typedFrame.x + typedFrame.width || y < typedFrame.y || y >= typedFrame.y + typedFrame.height) return 0;
    char beforeCaret[NAME_SIZE];
    int skipped, left = typedFrame.x + 5;
    const Font *rowFont = nameFont;
    if (view->shape == ShowIcons) nameFont = fontUnderIcon(view->renamedName);
    snprintf(beforeCaret, sizeof beforeCaret, "%.*s", view->caret, view->typedName);
    const char *text = firstTyped(view, typedFrame.width, textWidth(nameFont, beforeCaret), &skipped);
    for (; *text && x >= left + letterWidth(*text) / 2; text++) left += letterWidth(*text);
    nameFont = rowFont;
    view->caret = (int)(text - view->typedName);
    view->typedShift = skipped;
    redrawWindow(view->window);
    return 1;
}

static int isRenamed(const View *view, const Entry *entry) { return view->isRenaming && strcmp(view->renamedName, entry->name) == 0; }

static void drawTile(const Surface *surface, const View *view, const Entry *entry, int left, int top, int scale) {
    int size = tileIcon * scale / 256, isTarget = view->hoverName[0] && view->hoverColumn < 0 && strcmp(view->hoverName, entry->name) == 0;
    top += tileContentOffset(entry);
    int centerX = left + tileWidth / 2, iconTop = top + ICON_TOP + (tileIcon - size) / 2;
    if (isTarget) {
        fill(surface, centerX - PLATE_WIDTH / 2 - 1, top + 1, PLATE_WIDTH + 2, tileIcon + 9, COLOR_ACCENT_WARM)->cornerRadius = 14;
        fill(surface, centerX - PLATE_WIDTH / 2 + 1, top + 3, PLATE_WIDTH - 2, tileIcon + 5, 0xFF3A3226)->cornerRadius = 12;
    } else if (entry->isSelected) {
        fill(surface, centerX - PLATE_WIDTH / 2, top + 2, PLATE_WIDTH, tileIcon + 7, 0xFF3F6EA3)->cornerRadius = 13;
    }
    drawIcon(surface, entry, centerX - size / 2, iconTop, size);
    if (entry->difference != SameAsNow) {
        fill(surface, centerX + 14, top + ICON_TOP - 2, 16, 16, COLOR_EDGE)->cornerRadius = 8;
        fill(surface, centerX + 16, top + ICON_TOP, 12, 12, entry->difference == GoneSince ? 0xFFE8685F : COLOR_ACCENT_WARM)->cornerRadius = 6;
    }
    const Font *rowFont = nameFont;
    nameFont = fontUnderIcon(entry->name);
    if (isRenamed(view, entry)) { drawTypedName(surface, view, (Rectangle){ left + 2, top + LABEL_TOP - 1, tileWidth - 4, LINE_SPACING + 4 }); nameFont = rowFont; return; }
    char shown[NAME_SIZE], text[NAME_SIZE];
    int starts[LINE_LIMIT + 1], count = wrapUnderIcon(entry->name, shown, starts);
    for (int line = 0; line < count; line++) {
        lineOfName(shown, starts, line, text);
        int width = textWidth(nameFont, text), x = centerX - width / 2, y = top + LABEL_TOP + line * LINE_SPACING;
        if (entry->isSelected) fill(surface, x - 5, y, width + 9, LINE_SPACING, 0xFF3F86CF)->cornerRadius = 6;
        else if (view->isDesktop) fill(surface, x - 5, y, width + 9, LINE_SPACING, 0x78060A12)->cornerRadius = 6;
        drawText(nameFont, surface, x, y - 1, text, entry->isCarried ? COLOR_INK_QUIET : COLOR_INK);
    }
    nameFont = rowFont;
}

// An entry as a row of a list or of a column; `column` is its trail, or -1.
static void drawRow(const Surface *surface, const View *view, const Entry *entry, int column, int top, int scale) {
    int left = entry->x, isTarget = view->hoverName[0] && view->hoverColumn == column && strcmp(view->hoverName, entry->name) == 0;
    int size = ROW_ICON * scale / 256, textTop = top + (entry->height - entry->lineCount * LINE_SPACING) / 2;
    uint32_t ink = entry->isCarried ? COLOR_INK_QUIET : COLOR_INK, quietInk = entry->isSelected ? COLOR_INK : COLOR_INK_QUIET;
    Rectangle back = { left + 4, top, entry->width - (column < 0 ? 16 : 8), entry->height - 1 };
    if (isTarget) {
        fill(surface, back.x, back.y, back.width, back.height, COLOR_ACCENT_WARM)->cornerRadius = 5;
        fill(surface, back.x + 1, back.y + 1, back.width - 2, back.height - 2, 0xFF3A3226)->cornerRadius = 4;
    } else if (entry->isSelected) {
        fill(surface, back.x, back.y, back.width, back.height, column < 0 ? 0xFF3F6EA3 : 0xFF3A4A62)->cornerRadius = 5;
    }
    drawIcon(surface, entry, left + 9 + (ROW_ICON - size) / 2, top + (entry->height - 1 - size) / 2, size);
    if (entry->difference != SameAsNow) fill(surface, left + 20, top + 2, 8, 8, entry->difference == GoneSince ? 0xFFE8685F : COLOR_ACCENT_WARM)->cornerRadius = 4;
    ListColumns columns = view->shape == ShowList ? listColumns(view) : (ListColumns){ left + entry->width - ROW_END, 0, 0, 0 };
    if (column < 0 && isRenamed(view, entry)) {
        drawTypedName(surface, view, (Rectangle){ left + ROW_NAME - 5, textTop - 1, columns.nameEnd - left - ROW_NAME + 5, LINE_SPACING + 4 });
    } else {
        char text[NAME_SIZE];
        int starts[LINE_LIMIT + 1], count = wrapName(entry->name, columns.nameEnd - left - ROW_NAME, starts);
        for (int line = 0; line < count; line++) {
            lineOfName(entry->name, starts, line, text);
            drawText(nameFont, surface, left + ROW_NAME, textTop + line * LINE_SPACING - 1, text, ink);
        }
    }
    if (view->shape == ShowColumns && entry->kind == X51KindDirectory) {
        double right = left + entry->width - (column < 0 ? 18 : 12), middle = top + (entry->height - 1) / 2.0;
        drawLine(surface, right - 4, middle - 4, right, middle, 1.5, quietInk);
        drawLine(surface, right, middle, right - 4, middle + 4, 1.5, quietInk);
    }
    char text[32];
    if (columns.timeLeft) { describeTime(text, sizeof text, entry->modifiedTime); drawText(nameFont, surface, columns.timeLeft, textTop - 1, text, quietInk); }
    if (columns.sizeEnd && entry->kind == X51KindFile) { describeSize(text, entry->size); drawText(nameFont, surface, columns.sizeEnd - textWidth(nameFont, text), textTop - 1, text, quietInk); }
    if (columns.kindLeft) drawText(nameFont, surface, columns.kindLeft, textTop - 1, kindOf(entry), quietInk);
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

// The clasp that links two icons, in the middle of the side they share; a click undoes it.
static Rectangle claspBetween(const Entry *a, const Entry *b) {
    const Entry *first = a->x < b->x || a->y < b->y ? a : b, *second = first == a ? b : a;
    if (a->y == b->y) return (Rectangle){ (first->x + tileWidth + second->x - CLASP_SHORT) / 2, a->y + ((a->height < b->height ? a->height : b->height) - CLASP_LONG) / 2, CLASP_SHORT, CLASP_LONG };
    return (Rectangle){ a->x + (tileWidth - CLASP_LONG) / 2, (first->y + first->height + second->y - CLASP_SHORT) / 2, CLASP_LONG, CLASP_SHORT };
}

static int isAtRest(const Entry *entry) { return entry->shownX == entry->x && entry->shownY == entry->y && !entry->isCarried; }

static uint32_t stateOf(const View *view, const Entry *entry, int scale) {
    uint32_t state = (uint32_t)((int)entry->shownX * 2003 + (int)entry->shownY) * 31 + (uint32_t)scale;
    int joints = 0;
    for (int index = 0; index < view->count && isAtRest(entry); index++) {
        const Entry *other = &view->entries[index];
        if (other != entry && isAtRest(other) && areLinked(entry, other)) joints |= entry->y == other->y ? (other->x > entry->x ? 1 : 2) : other->y > entry->y ? 4 : 8;
    }
    state = state * 31 + (uint32_t)(entry->isSelected | entry->isCarried << 1 | (strcmp(view->hoverName, entry->name) == 0) << 2 | joints << 3);
    state = (state * 31 + (uint32_t)(uintptr_t)entry->icon) * 31 + (uint32_t)(nameFont->cellHeight << 8 ^ tileWidth ^ gridStep << 16);
    for (const char *letter = entry->name; *letter; letter++) state = state * 31 + (uint8_t)*letter;
    if (view->isRenaming && strcmp(view->renamedName, entry->name) == 0) {
        state = state * 31 + 7 + (uint32_t)view->caret;
        for (const char *letter = view->typedName; *letter; letter++) state = state * 31 + (uint8_t)*letter;
    }
    return state ? state : 1;
}

static Rectangle ghostFrame(const View *view) {
    Rectangle frame = { 0, 0, 0, 0 };
    for (int index = 0; index < view->ghostCount; index++) frame = unionOf(frame, (Rectangle){ view->ghosts[index].x, view->ghosts[index].y, tileWidth, view->ghosts[index].height });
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
        Rectangle frame = { (int)entry->shownX - 6, (int)entry->shownY - 6, tileWidth + 12, entry->height + 12 };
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
        fill(surface, view->ghosts[index].x + 3, view->ghosts[index].y + 2, tileWidth - 6, view->ghosts[index].height - 4, 0x90907040)->cornerRadius = 15;
        fill(surface, view->ghosts[index].x + 5, view->ghosts[index].y + 4, tileWidth - 10, view->ghosts[index].height - 8, 0x60152030)->cornerRadius = 13;
    }
    for (int index = 0; index < view->count; index++) { // a common ground for the linked
        const Entry *entry = &view->entries[index];
        int isJoined = 0;
        for (int other = 0; other < view->count && isAtRest(entry); other++) isJoined |= other != index && isAtRest(&view->entries[other]) && areLinked(entry, &view->entries[other]);
        if (isJoined) fill(surface, entry->x + 1, entry->y + 1, tileWidth - 2, entry->height - 2, 0x58101A28)->cornerRadius = 14;
    }
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        int ignored;
        if (!isEmpty(intersection(entry->drawnFrame, dirty))) drawTile(surface, view, entry, (int)entry->shownX, (int)entry->shownY, scaleOf(entry, now, &ignored));
    }
    for (int index = 0; index < view->count; index++) for (int other = index + 1; other < view->count; other++) {
        const Entry *a = &view->entries[index], *b = &view->entries[other];
        if (!isAtRest(a) || !isAtRest(b) || !areLinked(a, b)) continue;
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

static int knobHeight(const View *view) { int visible = visibleHeight(view); return limited(visible * visible / view->contentHeight, 24, visible); }

// A bar that shows how much of it is in sight.
static void drawKnob(const Surface *surface, int right, int top, int visible, int whole, double scroll, uint32_t color) {
    if (whole <= visible) return;
    int height = limited(visible * visible / whole, 24, visible);
    fill(surface, right - 10, top + 3 + (int)(scroll * (visible - height - 6) / (whole - visible)), 7, height, color)->cornerRadius = 3;
}

// A folder above the one in sight.
static void drawTrail(const Surface *surface, const View *view, int number) {
    const Trail *trail = &view->trails[number];
    int start = contentTop(view), visible = visibleHeight(view);
    setClip((Rectangle){ trail->left, start, trail->width, visible });
    fill(surface, trail->left, start, trail->width, visible, view->layer[0] ? 0xFF241F1A : 0xFF17202D);
    for (int index = 0; index < trail->count; index++) {
        const Entry *entry = &trail->entries[index];
        int top = start + entry->y - trail->scroll;
        if (top > start - entry->height && top < start + visible) drawRow(surface, view, entry, number, top, 256);
    }
    drawKnob(surface, trail->left + trail->width, start, visible, trail->height, trail->scroll, 0xFF3A4860);
    fill(surface, trail->left + trail->width - 1, start, 1, visible, COLOR_EDGE);
    clearClip();
}

// What the columns of a list are; the one it is in the order of is lit, with an arrow.
static void drawListHead(const Surface *surface, const View *view) {
    static const char *const names[] = { "Name", "Changed", "Size", "Kind" };
    ListColumns columns = listColumns(view);
    const int places[] = { ROW_NAME, columns.timeLeft, columns.sizeEnd - textWidth(nameFont, names[2]), columns.kindLeft }, isThere[] = { 1, columns.timeLeft, columns.sizeEnd, columns.kindLeft };
    int textTop = HEADER_HEIGHT + (LIST_HEAD - nameFont->cellHeight) / 2;
    fill(surface, 0, HEADER_HEIGHT, view->window->width, LIST_HEAD, view->layer[0] ? 0xFF3A2F20 : 0xFF202B3C);
    fill(surface, 0, HEADER_HEIGHT + LIST_HEAD - 1, view->window->width, 1, COLOR_EDGE);
    for (int index = 0; index < 4; index++) {
        if (!isThere[index]) continue;
        drawText(nameFont, surface, places[index], textTop, names[index], (int)sortOrder == index ? COLOR_INK : COLOR_INK_QUIET);
        if ((int)sortOrder != index) continue;
        double x = places[index] - 8, y = HEADER_HEIGHT + LIST_HEAD / 2.0, tip = sortsBackward ? 2 : -2;
        drawLine(surface, x - 3.5, y - tip, x, y + tip, 1.5, COLOR_ACCENT_WARM);
        drawLine(surface, x, y + tip, x + 3.5, y - tip, 1.5, COLOR_ACCENT_WARM);
    }
}

static void drawFolder(Window *window) {
    View *view = window->context;
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    int isMoving = advance(&view->scroll, view->wantedScroll), isPast = view->layer[0] != 0, selected = 0;
    char text[PATH_SIZE + 32], size[24];
    uint32_t selectedBytes = 0;
    const int contentStart = contentTop(view);
    fill(surface, 0, HEADER_HEIGHT, window->width, window->height - HEADER_HEIGHT - STRIP_HEIGHT, isPast ? 0xFF2B2620 : COLOR_PAPER);
    for (int number = view->firstTrail; number < view->trailCount; number++) drawTrail(surface, view, number);
    setClip((Rectangle){ view->left, contentStart, window->width - view->left, visibleHeight(view) });
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        isMoving |= advance(&entry->shownX, entry->x);
        isMoving |= advance(&entry->shownY, entry->y);
        int top = contentStart + (int)entry->shownY - (int)view->scroll, scale = scaleOf(entry, now, &isMoving);
        if (entry->isSelected) { selected++; selectedBytes += entry->kind == X51KindFile ? entry->size : 0; }
        if (top <= contentStart - entry->height || top >= window->height) continue;
        if (view->shape == ShowIcons) drawTile(surface, view, entry, (int)entry->shownX, top, scale); else drawRow(surface, view, entry, -1, top, scale);
    }
    if (view->count == 0) {
        const char *note = view->isMissing ? isPast ? "This folder was not there then." : "This folder cannot be read." : "Nothing here";
        drawText(&smallFont, surface, (window->width + view->left - textWidth(&smallFont, note)) / 2, contentStart + visibleHeight(view) / 2 - 10, note, COLOR_INK_QUIET);
    }
    drawBand(surface, bandOf(view));
    drawKnob(surface, window->width, contentStart, visibleHeight(view), view->contentHeight, view->scroll, view->hold == HoldKnob ? 0xFF93A1B5 : 0xFF55647C);
    clearClip();
    if (view->shape == ShowList) drawListHead(surface, view);
    fill(surface, 0, 0, window->width, HEADER_HEIGHT, isPast ? 0xFF4A3A22 : COLOR_PAPER_RAISED);
    fill(surface, 0, HEADER_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    if (selected) { describeSize(size, selectedBytes); snprintf(text, sizeof text, "%d selected, %s", selected, size); }
    else snprintf(text, sizeof text, "%d item%s", view->count, view->count == 1 ? "" : "s");
    int statusX = window->width - 12 - textWidth(&smallFont, text);
    if (selected && statusX < PATH_LEFT) { snprintf(text, sizeof text, "%d selected", selected); statusX = window->width - 12 - textWidth(&smallFont, text); }
    drawText(&smallFont, surface, statusX, 10, text, COLOR_INK_QUIET);
    if (statusX - 8 - PATH_LEFT > 30) drawText(&boldFont, surface, PATH_LEFT, 10, fittedText(&boldFont, strcmp(view->path, basket) == 0 ? "Basket" : view->path, statusX - 8 - PATH_LEFT), COLOR_INK);
    drawStrip(view, surface);
    window->isAnimating = isMoving;
}

// MARK: - Windows for folders and files

static void openFolder(const char *whole);
static void openLook(const char *path);
static int openVersions(const char *path);
static void openFile(const char *path);
static int isArchive(const char *path);
static void expandArchive(const char *path);

static void closeView(Window *window) {
    View *view = window->context;
    for (View **link = &allViews; *link; link = &(*link)->next) if (*link == view) { *link = view->next; break; }
    freeTrails(view->trails, view->trailCount);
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
    directoryPath(view, view->scrolledPath);
    view->scrolledTo = view->wantedScroll;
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

// Shows what is in the folder the other way from now on, and in the windows still to come.
static void showAs(View *view, Shape shape) {
    char text[8];
    if (view->isDesktop) return;
    usualShape = view->shape = shape;
    snprintf(text, sizeof text, "%d", (int)shape);
    saveSetting("Files", "shape", text);
    for (int index = 0; index < 3; index++) view->shapeButtons[index]->isOn = index == (int)shape;
    scan(view);
    for (int index = 0; index < view->count; index++) { view->entries[index].shownX = view->entries[index].x; view->entries[index].shownY = view->entries[index].y; }
    view->scroll = view->wantedScroll;
    redrawWindow(view->window);
}

static void pressShape(Window *window, Button *button) { showAs(window->context, (Shape)button->tag); }

static void drawShapeSign(const Surface *surface, const Button *button, double centerX, double centerY) {
    int x = (int)centerX, y = (int)centerY;
    for (int row = 0; row < 3; row++) {
        if (button->tag == ShowIcons && row < 2) { fill(surface, x - 6, y - 6 + row * 7, 5, 5, COLOR_INK)->cornerRadius = 1; fill(surface, x + 1, y - 6 + row * 7, 5, 5, COLOR_INK)->cornerRadius = 1; }
        if (button->tag == ShowList) { fill(surface, x - 7, y - 5 + row * 5, 2, 2, COLOR_INK); fill(surface, x - 3, y - 5 + row * 5, 10, 2, COLOR_INK); }
        if (button->tag == ShowColumns) fill(surface, x - 7 + row * 5, y - 6, 4, 12, COLOR_INK)->cornerRadius = 1;
    }
}

// The head of a list: its order, or the other way round if it is that already.
static void pressListHead(View *view, int x) {
    ListColumns columns = listColumns(view);
    int chosen = columns.kindLeft && x >= columns.kindLeft - 14 ? SortByKind : columns.sizeEnd && x >= columns.sizeEnd - textWidth(nameFont, "1023 bytes") ? SortBySize
        : columns.timeLeft && x >= columns.timeLeft - 14 ? SortByTime : SortByName;
    char text[8];
    sortsBackward = chosen == (int)sortOrder ? !sortsBackward : chosen == SortByTime || chosen == SortBySize;   // the newest and largest first
    sortOrder = chosen;
    snprintf(text, sizeof text, "%d %d", chosen, sortsBackward);
    saveSetting("Files", "sort", text);
    for (View *other = allViews; other; other = other->next) if (other->shape == ShowList) scan(other);
}

static void openWhatIsNoFolder(const char *path, uint32_t kind) {
    char directory[PATH_SIZE];
    directoryOf(path, directory);
    if (strcmp(directory, "/Apps") == 0) {
        int status = launchProgram(path);
        if (status < 0) showFailure(path, status);
    } else if (kind == X51KindFile && isArchive(path) && !isWithin(directory, LAYERS_PATH)) {
        expandArchive(path);
    } else {
        openFile(path);
    }
}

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
    } else openWhatIsNoFolder(path, entry->kind);
}

// MARK: - The pointer

static Place toContent(const View *view, int x, int y) { return view->isDesktop ? (Place){ x, y, 0 } : (Place){ x, y - contentTop(view) + (int)view->scroll, 0 }; }

static int isInContent(const View *view, int y) { return view->isDesktop || (y >= contentTop(view) && y < view->window->height - STRIP_HEIGHT); }

static Entry *entryAt(const View *view, int x, int y) {
    if (!isInContent(view, y)) return NULL;
    Place place = toContent(view, x, y);
    for (int index = view->count - 1; index >= 0; index--) {
        Entry *entry = &view->entries[index];
        int inX = place.x - entry->x, inY = place.y - entry->y;
        if (view->shape != ShowIcons) { if (inX >= 0 && inY >= 0 && inY < entry->height) return entry; continue; }
        inY -= tileContentOffset(entry);
        int aside = abs(inX - tileWidth / 2);
        if (aside <= PLATE_WIDTH / 2 && inY >= 2 && inY < LABEL_TOP) return entry;
        if (aside <= entry->labelWidth / 2 + 6 && inY >= LABEL_TOP && inY < LABEL_TOP + entry->lineCount * entry->lineSpacing) return entry;
    }
    return NULL;
}

// The trail at that place, or -1, and what is in it there.
static int trailAt(const View *view, int x, int y, const Entry **found) {
    *found = NULL;
    if (view->isDesktop || !isInContent(view, y)) return -1;
    for (int number = view->firstTrail; number < view->trailCount; number++) {
        const Trail *trail = &view->trails[number];
        if (x < trail->left || x >= trail->left + trail->width) continue;
        int inside = y - contentTop(view) + trail->scroll;
        for (int index = 0; index < trail->count; index++) if (inside >= trail->entries[index].y && inside < trail->entries[index].y + trail->entries[index].height) *found = &trail->entries[index];
        return number;
    }
    return -1;
}

static int inside(Rectangle rectangle, int x, int y) { return x >= rectangle.x && x < rectangle.x + rectangle.width && y >= rectangle.y && y < rectangle.y + rectangle.height; }

// If a clasp is there, the two icons it links.
static int linkAt(const View *view, int x, int y, int link[2]) {
    for (int index = 0; view->isDesktop && index < view->count; index++) for (int other = index + 1; other < view->count; other++) {
        if (!areLinked(&view->entries[index], &view->entries[other])) continue;
        Rectangle clasp = claspBetween(&view->entries[index], &view->entries[other]);
        if (!inside((Rectangle){ clasp.x - 4, clasp.y - 3, clasp.width + 8, clasp.height + 6 }, x, y)) continue;
        link[0] = index;
        link[1] = other;
        return 1;
    }
    return 0;
}

static void finishRenaming(View *view, int keeps);

static void pressInView(View *view, int x, int y) {
    Window *window = view->window;
    if (view->isRenaming && clickTypedName(view, x, y)) return;
    if (view->isRenaming) finishRenaming(view, 1);
    if (!view->isDesktop && y >= window->height - STRIP_HEIGHT) {
        for (int index = 0; layerCount && index <= layerCount; index++) if (abs(x - layerDotX(view, index)) <= 12) {
            showInView(view, view->path, index < layerCount ? layers[index].name : "");
            break;
        }
        return;
    }
    if (view->shape == ShowList && y >= HEADER_HEIGHT && y < contentTop(view)) { pressListHead(view, x); return; }
    if (!isInContent(view, y)) return;
    if (x51Milliseconds() - view->openedTime < DOUBLE_CLICK_MILLISECONDS && view->openedTime && abs(x - view->holdX) < 5 && abs(y - view->holdY) < 5) return; // it is open already
    const Entry *passed;
    int number = trailAt(view, x, y, &passed);
    char passedName[NAME_SIZE] = "";
    if (number >= 0) { // a folder above becomes the one in sight, and what was pressed is chosen in it
        char path[PATH_SIZE], layer[48];
        int scroll = view->trails[number].scroll;
        if (passed) strlcpy(passedName, passed->name, sizeof passedName);
        splitLayer(view->trails[number].path, path, layer);
        showInView(view, path, layer);
        scrollTo(view, scroll);
        view->scroll = view->wantedScroll;
    }
    Place place = toContent(view, x, y);
    view->holdX = view->bandX = view->isDesktop ? place.x : x;
    view->holdY = view->bandY = view->isDesktop ? place.y : y;
    if (number < 0 && !view->isDesktop && x >= window->width - 13 && view->contentHeight > visibleHeight(view)) { view->hold = HoldKnob; view->bandY = view->wantedScroll; redrawWindow(window); return; }
    if (linkAt(view, x, y, view->heldLink)) { view->hold = HoldLink; return; }
    Entry *entry = number >= 0 ? findEntry(view, passedName) : entryAt(view, x, y);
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

// Where the icon of a selected entry is from the pointer that carries it. Rows become icons, a
// few beside each other.
static Place carriedPlace(const View *view, const Entry *entry, int number, Place pointer) {
    int height = tileHeight(entry->name);
    if (view->shape == ShowIcons) return (Place){ entry->x - pointer.x, entry->y - pointer.y, height };
    const int columns = 4 * 96 / tileWidth;
    return (Place){ number % columns * tileWidth - tileWidth / 2, number / columns * (systemSettings.iconNameWidth == 3 ? tileWidth : TILE_HEIGHT) - tileContentOffset(entry) - ICON_TOP - tileIcon / 2, height };
}

// Selects everything that is linked to what is selected, over however many links; whether there was anything.
static int selectLinked(View *view) {
    int hasAny = 0;
    for (int hasGrown = view->isDesktop; hasGrown;) {
        hasGrown = 0;
        for (int a = 0; a < view->count; a++) for (int b = 0; b < view->count; b++) {
            if (!view->entries[a].isSelected || view->entries[b].isSelected || !areLinked(&view->entries[a], &view->entries[b])) continue;
            view->entries[b].isSelected = hasGrown = hasAny = 1;
        }
    }
    return hasAny;
}

// Hands the selected icons to the pointer, and those linked to them.
static void carrySelection(View *view, int x, int y) {
    static char payload[WINDOW_PAYLOAD_BYTES];
    if (selectLinked(view)) view->hold = HoldGroup;
    Place pointer = toContent(view, view->isDesktop ? view->holdX : x, view->isDesktop ? view->holdY : y);
    if (!view->isDesktop) pointer = toContent(view, view->holdX, view->holdY);
    Rectangle bounds = { 0, 0, 0, 0 };
    size_t length = 0;
    for (int index = 0, number = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        char path[PATH_SIZE];
        if (!entry->isSelected) continue;
        entryPath(view, entry, path);
        Place place = carriedPlace(view, entry, number++, pointer);
        int added = snprintf(payload + length, sizeof payload - length, "%d %d %s\n", place.x, place.y, path);
        if (length + (size_t)added >= sizeof payload) { showNotice("Too much at once", "Carry fewer files, or the folder they are in."); view->hold = HoldNothing; return; }
        length += (size_t)added;
        bounds = unionOf(bounds, (Rectangle){ place.x, place.y, tileWidth, place.height });
    }
    bounds = intersection(bounds, (Rectangle){ -PICTURE_LIMIT / 2, -PICTURE_LIMIT / 2, PICTURE_LIMIT, PICTURE_LIMIT });
    Surface picture = isEmpty(bounds) ? (Surface){ 0 } : createSurface(bounds.width, bounds.height, 4);
    if (!picture.memory) { view->hold = HoldNothing; return; }
    for (int index = 0, number = 0; index < view->count; index++) {
        const Entry *entry = &view->entries[index];
        if (!entry->isSelected) continue;
        Place place = carriedPlace(view, entry, number++, pointer);
        drawTile(&picture, view, entry, place.x - bounds.x, place.y - bounds.y, 256);
    }
    finishDrawing();
    for (int index = 0; index < view->count; index++) view->entries[index].isCarried = view->entries[index].isSelected;
    view->clickedName[0] = 0;
    if (beginCarry(view->window, picture, -bounds.x, -bounds.y, payload) < 0) for (int index = 0; index < view->count; index++) view->entries[index].isCarried = 0;
    redrawWindow(view->window);
}

static void selectInBand(View *view) {
    Rectangle band = bandOf(view);
    if (!view->isDesktop) band.y += (int)view->scroll - contentTop(view);
    for (int index = 0; index < view->count; index++) {
        Entry *entry = &view->entries[index];
        entry->isSelected = !isEmpty(intersection(band, view->shape == ShowIcons ? (Rectangle){ entry->x + (tileWidth - PLATE_WIDTH) / 2, entry->y + tileContentOffset(entry) + 4, PLATE_WIDTH, LABEL_TOP + LINE_SPACING - 8 }
                                                                                 : (Rectangle){ entry->x, entry->y, entry->width, entry->height }));
    }
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    View *view = window->context;
    view->pointerX = x;
    view->pointerY = y;
    if (kind == WindowButtonDown && button == 0) { pressInView(view, x, y); return; }
    if (view->hold == HoldNothing) return;
    if (kind == WindowPointerMoved) {
        if (view->hold == HoldKnob) {
            int travel = visibleHeight(view) - knobHeight(view) - 6;
            if (travel > 0) scrollTo(view, view->bandY + (y - view->holdY) * (view->contentHeight - visibleHeight(view)) / travel);
        } else if (view->hold == HoldBand) {
            view->bandX = x;
            view->bandY = y;
            selectInBand(view);
            redrawWindow(window);
        } else if (view->hold == HoldLink) {
            return;
        } else if (abs(x - view->holdX) > 4 || abs(y - view->holdY) > 4) {
            Entry *held = findEntry(view, view->heldName);
            if (held && held->isCarried) return;    // the server has them now
            carrySelection(view, x, y);
        }
    } else if (kind == WindowButtonUp && button == 0) {
        int opens = view->hold == HoldEntry && view->isDoubleClick, opensColumn = view->hold == HoldEntry && view->shape == ShowColumns;
        int link[2];
        if (view->hold == HoldLink && linkAt(view, x, y, link) && link[0] == view->heldLink[0] && link[1] == view->heldLink[1]) setLinked(&view->entries[link[0]], &view->entries[link[1]], 0);
        int wasLink = view->hold == HoldLink;
        view->hold = HoldNothing;
        redrawWindow(window);
        if (wasLink) return;
        const Entry *entry = findEntry(view, view->heldName);
        if (entry && opensColumn && entry->kind == X51KindDirectory) { view->openedTime = x51Milliseconds(); opens = 1; }  // one click is enough
        if (entry && opens) { view->clickedName[0] = 0; openEntry(view, entry); }
    }
}

static void endCarry(Window *window) {
    View *view = window->context;
    if (view->hold == HoldGroup) clearSelection(view);  // only one of them was chosen
    view->hold = HoldNothing;
    for (int index = 0; index < view->count; index++) view->entries[index].isCarried = 0;
    redrawWindow(window);
}

// MARK: - Things carried over a folder

static int isFromDock;          // what is carried now
static void takeOutOfDock(int index);

// Where what is carried would go: into the folder it is over, unless that is itself carried, which
// is what is returned; otherwise into the one the window or the column shows.
static const Entry *folderUnder(const View *view, int x, int y, const char *payload, char target[PATH_SIZE], int *column) {
    char directory[PATH_SIZE], path[PATH_SIZE], carried[PATH_SIZE];
    const Entry *entry;
    int ignoredX, ignoredY;
    *column = trailAt(view, x, y, &entry);
    if (*column < 0) { entry = entryAt(view, x, y); directoryPath(view, directory); } else strlcpy(directory, view->trails[*column].path, sizeof directory);
    strlcpy(target, directory, PATH_SIZE);
    if (!entry || entry->kind != X51KindDirectory) return NULL;
    joinPath(path, directory, entry->name);
    while ((payload = nextCarried(payload, &ignoredX, &ignoredY, carried))) if (strcmp(carried, path) == 0) return NULL;
    strlcpy(target, path, PATH_SIZE);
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
        Entry *entry = strcmp(directory, home) == 0 ? findEntry(desktop, nameIn(path)) : NULL;
        if (entry) entry->isCarried = 1;
        if (count < GHOST_LIMIT) places[count++] = (Place){ x + offsetX, y + offsetY, tileHeight(nameIn(path)) };
    }
    snapPlaces(places, count);
    for (int index = 0; index < desktop->count && index < 256; index++) desktop->entries[index].isCarried = wasCarried[index];
    return count;
}

static void showCarried(Window *window, int x, int y, const char *payload) {
    View *view = window->context;
    char target[PATH_SIZE];
    const Entry *folder = folderUnder(view, x, y, payload, target, &view->hoverColumn);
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
    Place places[GHOST_LIMIT];
    char target[PATH_SIZE], path[PATH_SIZE];
    const Entry *folder = folderUnder(view, x, y, payload, target, &view->hoverColumn);
    int placeCount = view->isDesktop && !folder ? findPlaces(x, y, payload, places) : 0, index = 0, offsetX, offsetY;
    forgetCarried(window);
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
        if (isFromDock && view->isDesktop && !folder) { // out of the dock: what is not of the desktop only leaves that
            char directory[PATH_SIZE];
            directoryOf(path, directory);
            if (dockedAt(path) >= 0) takeOutOfDock(dockedAt(path));
            if (strcmp(directory, home) != 0) continue;
        }
        addToTransfer(path, index < placeCount ? &places[index] : NULL);
        // The icon glides on from where it was let go.
        Entry *entry = placeCount && isWithin(path, home) ? findEntry(desktop, nameIn(path)) : NULL;
        if (entry) { entry->isCarried = 0; entry->shownX = x + offsetX; entry->shownY = y + offsetY; }
    }
    runTransfer(ChoiceAsk);
}

// MARK: - The dock for files
//
// It stands along an edge of the screen and ends in the corner, with the basket as the last. What is
// dragged there stays there, and something from the desktop is no longer on that meanwhile. Dragged to
// the desktop it is back. Its size, opacity and hiding are those of the dock for programs.

#define DOCKED_LIMIT 12
#define DOCK_CORNER 24          // the one that is not under an edge of the screen
#define DOCK_WINDOW_DEPTH 240   // enough for DOCK_LARGEST_ICON and the menu
#define DOCK_SIDE_DEPTH 360     // at the left and right, where the menu is beside it
#define DOCK_LIFT 5.0           // for the pointer
#define DOCK_DRAG_THRESHOLD 6
#define DOCK_SLIDE_MILLISECONDS 420
#define DOCK_HIDING_DELAY 400

typedef struct { char path[PATH_SIZE]; Entry entry; double lift; } DockedFile;
static DockedFile docked[DOCKED_LIMIT + 1];     // in the order they stand, and after them the basket
static int dockedCount;                         // without that
static Window *dock;
static int dockEdge, screenWidth, screenHeight;
static int dockIconSize, dockTile, dockStart, dockLength;       // along the edge
static int dockIsInGrid;                        // its tiles are in line with those of the desktop, and as far apart
static int toldEdge = -1, toldDepth;
static Rectangle toldKept, dockDrawn;
static int dockPointed = -1, dockPressed = -1, dockPressX, dockPressY;      // -1: none of them
static int dockMenu = -1, dockMenuRow = -1;     // whose menu is open
static int dropPlace = -1, dropGoesInside;      // where something carried would go: between two, or into one
static int dockIsAway;                          // under the edge, or on its way there
static double dockAway = 1, dockSlideFrom = 1;
static uint32_t dockSlideStart;                 // 0: not yet drawn

static int dockDepth(void) { return FILE_DOCK_DEPTH(dockIconSize); }
static int dockIsUpright(void) { return dockEdge == DockAtLeft || dockEdge == DockAtRight; }
static int dockEdgeLength(void) { return dockIsUpright() ? screenHeight : screenWidth; }
static int dockWidth(void) { return dockIsUpright() ? DOCK_SIDE_DEPTH : screenWidth; }
static int dockHeight(void) { return dockIsUpright() ? screenHeight : DOCK_WINDOW_DEPTH; }
static Rectangle placedInDock(int along, int depth, int length, int thickness) {
    if (dockEdge == DockAtLeft) return (Rectangle){ depth, along, thickness, length };
    if (dockEdge == DockAtRight) return (Rectangle){ DOCK_SIDE_DEPTH - depth - thickness, along, thickness, length };
    return (Rectangle){ along, dockEdge == DockAtTop ? depth : DOCK_WINDOW_DEPTH - depth - thickness, length, thickness };
}
static int dockGridPlace(int index) { return gridPlace(!dockIsUpright(), gridCount(!dockIsUpright()) - 1 - dockedCount + index); }     // the basket has the last
static int tileStart(int index) { return dockIsInGrid ? dockGridPlace(index) : dockStart + DOCK_PADDING + index * dockTile; }

static int dockedAt(const char *path) {
    for (int index = 0; index < dockedCount; index++) if (strcmp(docked[index].path, path) == 0) return index;
    return -1;
}

static void saveDocked(void) {
    char name[16], count[16];
    for (int index = 0; index < DOCKED_LIMIT; index++) {
        snprintf(name, sizeof name, "%d", index + 1);
        if (index < dockedCount) saveSetting("FileDock", name, docked[index].path); else forgetSetting("FileDock", name);
    }
    snprintf(count, sizeof count, "%d", dockedCount);
    saveSetting("FileDock", "count", count);
}

// Whether it was ever kept.
static int loadDocked(void) {
    char name[16], count[16];
    if (loadSetting("FileDock", "count", count, sizeof count) <= 0) return 0;
    for (int index = 0; index < limited(atoi(count), 0, DOCKED_LIMIT); index++) {
        snprintf(name, sizeof name, "%d", index + 1);
        if (loadSetting("FileDock", name, docked[dockedCount].path, PATH_SIZE) > 0) dockedCount++;
    }
    return 1;
}

// The basket was an icon of the desktop before there was this dock. What was linked to it comes along, from left to right.
static void bringBasketsNeighbours(void) {
    char text[32] = "", *end;
    int height = systemSettings.iconNameWidth == 3 ? tileWidth : TILE_HEIGHT;
    Entry old = { .x = areaWidth() - 16, .y = areaHeight(height) - 16, .height = height };
    if (loadSetting("Files", "wastebasket", text, sizeof text) > 0) { old.x = (int)strtol(text, &end, 10); old.y = (int)strtol(end, NULL, 10); }
    if (loadSetting("Files", "basketUnlinked", text, sizeof text) > 0) old.cuts = limited(atoi(text), 0, 3);
    for (int index = 0; index < desktop->count; index++) desktop->entries[index].isSelected = areLinked(&desktop->entries[index], &old);
    selectLinked(desktop);
    while (dockedCount < DOCKED_LIMIT) {
        Entry *next = NULL;
        for (int index = 0; index < desktop->count; index++) {
            Entry *entry = &desktop->entries[index];
            if (entry->isSelected && (!next || entry->x < next->x || (entry->x == next->x && entry->y < next->y))) next = entry;
        }
        if (!next) break;
        next->isSelected = 0;
        joinPath(docked[dockedCount++].path, home, next->name);
    }
    clearSelection(desktop);
    forgetSetting("Files", "wastebasket");
    forgetSetting("Files", "basketUnlinked");
    saveDocked();
}

// Takes the size the docks have, or the largest there is room for; the dock for programs leaves that free.
static void fitDock(void) {
    int count = dockedCount + 1, whole = dockEdgeLength(), programs = systemSettings.dockEdge, start = 8;
    if (dockEdge == DockAtLeft) start = MAIN_MENU_BOTTOM;
    if (dockEdge == DockAtTop) start = MAIN_MENU_RIGHT;
    if ((dockEdge == DockAtBottom && programs == DockAtLeft) || (dockEdge == DockAtRight && programs == DockAtTop)) start = 8 + DOCK_DEPTH(systemSettings.dockIconSize);
    if (dockEdge == programs) start = whole / 2;
    int room = whole - start - 2 * DOCK_PADDING;
    dockIconSize = systemSettings.dockIconSize;
    while (count * dockDepth() > room && dockIconSize > DOCK_SMALLEST_ICON) dockIconSize--;
    dockTile = count * dockDepth() > room ? room / count : dockDepth();
    dockIsInGrid = gridStep && dockTile == gridStep && dockEdge == systemSettings.fileDockEdge && count <= gridCount(!dockIsUpright()) && dockGridPlace(0) >= start + DOCK_PADDING;
    dockLength = dockIsInGrid ? whole - dockGridPlace(0) + DOCK_PADDING : count * dockTile + 2 * DOCK_PADDING;
    dockStart = whole - dockLength;
    redrawWindow(dock);
    if (systemSettings.fileDockLength == dockLength) return;
    char text[16];
    systemSettings.fileDockLength = dockLength;
    snprintf(text, sizeof text, "%d", dockLength);
    changeSystemSetting("fileDockLength", text);
}

static void removeDocked(int index) {
    memmove(docked + index, docked + index + 1, (size_t)(dockedCount - index) * sizeof docked[0]);
    dockedCount--;
    dockPointed = dockPressed = dockMenu = dockMenuRow = -1;    // they stand elsewhere now
}
static void takeOutOfDock(int index) { removeDocked(index); saveDocked(); }

// What has that node in the folder, under whatever name.
static int findNode(const char *directory, uint32_t node, Entry *found) {
    DIR *opened = node ? opendir(directory) : NULL;
    int isFound = 0;
    for (struct dirent *listed; opened && !isFound && (listed = readdir(opened));) isFound = listed->d_name[0] != '.' && readEntry(directory, listed->d_name, found) && found->node == node;
    if (opened) closedir(opened);
    return isFound;
}

// What was renamed is still there; what is gone, or in another folder, is not.
static void refreshDocked(void) {
    int hasChanged = 0;
    if (!dock) return;
    for (int index = 0; index < dockedCount;) {
        DockedFile *file = &docked[index];
        char directory[PATH_SIZE];
        Entry found;
        directoryOf(file->path, directory);
        if (!readEntry(directory, nameIn(file->path), &found)) {
            hasChanged = 1;
            if (!findNode(directory, file->entry.node, &found)) { removeDocked(index); continue; }
            joinPath(file->path, directory, found.name);
        }
        found.icon = iconFor(directory, &found);
        found.isCarried = file->entry.isCarried;
        file->entry = found;
        index++;
    }
    DockedFile *last = &docked[dockedCount];
    strlcpy(last->path, basket, sizeof last->path);
    last->entry = (Entry){ .name = "Basket", .kind = X51KindDirectory, .icon = findIcon(basketIsFull ? "FullBasket" : "Basket") };
    if (hasChanged) saveDocked();
    fitDock();
}

static int dockMenuTitles(const char *titles[2]) {
    titles[0] = "Open";
    titles[1] = dockMenu == dockedCount ? "Empty Basket" : "Remove from Dock";
    return 2;
}

static Rectangle dockMenuFrame(void) {
    const char *titles[2];
    int count = dockMenuTitles(titles), width = dockMenuWidth(titles, count), height = count * DOCK_MENU_ROW, length = dockIsUpright() ? height : width;
    int along = limited(tileStart(dockMenu) + (dockTile - length) / 2, 8, dockEdgeLength() - 8 - length);
    return placedInDock(along, dockDepth() + 8, length, dockIsUpright() ? width : height);
}

// What links two of them, or where something would go between them.
static void drawDockClasp(const Surface *surface, int index, int out, int isPlace) {
    int across = isPlace ? CLASP_SHORT + 2 : CLASP_SHORT, along = isPlace ? dockDepth() * 2 / 3 : CLASP_LONG;
    int start = index ? (tileStart(index - 1) + dockTile + tileStart(index) - across) / 2 : tileStart(0) - across / 2;
    Rectangle clasp = placedInDock(start < dockStart + 2 ? dockStart + 2 : start, (dockDepth() - along) / 2 - out, across, along);
    fill(surface, clasp.x - 1, clasp.y - 1, clasp.width + 2, clasp.height + 2, COLOR_EDGE)->cornerRadius = 5;
    drawGradient(surface, clasp.x, clasp.y, clasp.width, clasp.height, isPlace ? 0xFFFFD08A : 0xFFB4C4F0, isPlace ? COLOR_ACCENT_WARM : 0xFF6478B4)->cornerRadius = 4;
}

// Whether it goes on moving. All that is on the shelf lets that through, or it would take its place and leave a hole.
static int drawDocked(const Surface *surface, int index, int out) {
    DockedFile *file = &docked[index];
    Entry shown = file->entry;
    int isPointed = index == dockPointed || index == dockMenu, isTarget = dropPlace == index && dropGoesInside, isMoving;
    Rectangle tile = placedInDock(tileStart(index), -out, dockTile, dockDepth());
    isMoving = advance(&file->lift, isPointed && dockPressed != index ? DOCK_LIFT : 0);
    struct X51DrawCommand *plate = fill(surface, tile.x + 3, tile.y + 3, tile.width - 6, tile.height - 6, isTarget ? COLOR_ACCENT_WARM : 0xFFFFFFFF);
    plate->cornerRadius = 14;
    plate->opacity = isTarget ? 110 : isPointed ? 42 : 14;
    int size = dockIconSize + (int)(file->lift + 0.5), top = tile.y + (tile.height - dockIconSize - DOCK_LINE_GAP - smallFont.cellHeight) / 2;
    drawIcon(surface, &shown, tile.x + (tile.width - size) / 2, top + dockIconSize - size, size);
    const Font *const fonts[] = { &smallFont, &middleFont, &fineFont, &tinyFont }, *font = fonts[0];      // the largest the whole name fits in
    for (int next = 1; next < 4 && textWidth(font, shown.name) > dockTile - 10; next++) font = fonts[next];
    const char *name = fittedText(font, shown.name, dockTile - 10);
    int width = textWidth(font, name), left = tile.x + (tile.width - width) / 2, line = top + dockIconSize + DOCK_LINE_GAP;
    struct X51DrawCommand *ground = fill(surface, left - 5, line, width + 9, font->cellHeight - 1, 0xFF060A12);
    ground->cornerRadius = 6;
    ground->opacity = 120;
    drawText(font, surface, left, line - 1, name, shown.isCarried ? COLOR_INK_QUIET : COLOR_INK);
    return isMoving;
}

static void drawFileDock(Window *window) {
    const Surface *surface = &window->surface;
    uint32_t now = x51Milliseconds();
    if (!dockSlideStart) dockSlideStart = now ? now : 1;
    int elapsed = (int)(now - dockSlideStart), length = systemSettings.hasMovement ? DOCK_SLIDE_MILLISECONDS : 0;
    double progress = elapsed < 0 ? 0 : elapsed >= length ? 1 : elapsed / (double)length;
    dockAway = dockSlideFrom + (dockIsAway - dockSlideFrom) * progress * progress * (3 - 2 * progress);
    int isMoving = progress < 1, out = (int)(dockAway * (dockDepth() + 30));
    Rectangle drawn = intersection(placedInDock(dockStart - 90, 0, dockLength + 90, dockIsUpright() ? DOCK_SIDE_DEPTH : dockDepth() + 84), (Rectangle){ 0, 0, window->width, window->height });
    if (!window->needsEverything) window->changed = unionOf(drawn, dockDrawn);     // it may have been larger
    dockDrawn = drawn;
    fill(surface, window->changed.x, window->changed.y, window->changed.width, window->changed.height, 0);
    drawDockShelf(surface, placedInDock(dockStart, -DOCK_CORNER - out, dockLength + DOCK_CORNER, dockDepth() + DOCK_CORNER), placedInDock(dockStart - 22, -28 - out, dockLength + 50, dockDepth() + 44), DOCK_CORNER);
    for (int index = 0; index <= dockedCount; index++) isMoving |= drawDocked(surface, index, out);
    for (int index = 1; index <= dockedCount; index++) drawDockClasp(surface, index, out, 0);
    if (dropPlace >= 0 && !dropGoesInside) drawDockClasp(surface, dropPlace, out, 1);
    if (dockMenu >= 0) { const char *titles[2]; int count = dockMenuTitles(titles); drawDockMenu(surface, dockMenuFrame(), titles, count, dockMenuRow); }
    // The pointer is its own on all of it, and when it is under the edge on that part of the edge.
    Rectangle kept = dockAway == 0 ? placedInDock(dockStart, 0, dockLength, dockDepth()) : systemSettings.dockHides ? placedInDock(dockStart, 0, dockLength, 2) : (Rectangle){ 0, 0, 0, 0 };
    if (dockEdge != toldEdge || dockDepth() != toldDepth || memcmp(&kept, &toldKept, sizeof kept) != 0) {
        if (window->isOpen) { settlePanel(window, dockEdge, dockDepth(), kept); toldEdge = dockEdge; toldDepth = dockDepth(); toldKept = kept; } else isMoving = 1;    // the server does not know it yet
    }
    window->isAnimating = isMoving;
}

static void considerHidingDock(void) {
    int isLeaving = dockEdge != systemSettings.fileDockEdge;    // for another edge, where it comes in again
    int wantsAway = isLeaving || (systemSettings.dockHides && dockPointed < 0 && dockPressed < 0 && dockMenu < 0 && dropPlace < 0 && !isFromDock);
    if (wantsAway == dockIsAway) return;
    dockIsAway = wantsAway;
    dockSlideFrom = dockAway;
    dockSlideStart = x51Milliseconds() + (wantsAway && !isLeaving ? DOCK_HIDING_DELAY : 0);
    if (!dockSlideStart) dockSlideStart = 1;
    redrawWindow(dock);
}

static void changeDockEdge(void) { // while it is out of sight
    stopRepeating(changeDockEdge);
    dockEdge = systemSettings.fileDockEdge;
    dockPointed = dockPressed = dockMenu = dockMenuRow = dropPlace = -1;
    dockDrawn = (Rectangle){ 0, 0, dockWidth(), dockHeight() };
    if (dock->width != dockWidth() || dock->height != dockHeight()) resizeWindow(dock, dockWidth(), dockHeight());
    fitDock();
    considerHidingDock();
}

static void takeDockSettings(void) {
    stopRepeating(changeDockEdge);
    if (dockEdge != systemSettings.fileDockEdge) repeatEvery(systemSettings.hasMovement ? DOCK_SLIDE_MILLISECONDS + 80 : 1, changeDockEdge);
    fitDock();
    considerHidingDock();
}

static void openDocked(int index) {
    const DockedFile *file = &docked[index];
    for (View *view = allViews; view; view = view->next) if (!view->isDesktop && !view->layer[0] && strcmp(view->path, file->path) == 0) { raiseWindow(view->window); return; }
    if (file->entry.kind == X51KindDirectory) openFolder(file->path); else openWhatIsNoFolder(file->path, file->entry.kind);
}

static void emptyBasket(MenuItem *item);

static void closeDockMenu(Window *window) { // the server asks for it when something else is clicked
    if (dockMenu < 0) return;
    dockMenu = dockMenuRow = -1;
    redrawWindow(window);
    considerHidingDock();
}

static void chooseFromDockMenu(int index, int row) {
    closeDockMenu(dock);
    if (row == 0) openDocked(index);
    else if (index == dockedCount) emptyBasket(NULL);
    else { takeOutOfDock(index); rescanAll(); }
}

static void carryDocked(int index) {
    static char payload[PATH_SIZE + 32];
    DockedFile *file = &docked[index];
    int left = -tileWidth / 2, top = -tileContentOffset(&file->entry) - ICON_TOP - tileIcon / 2;     // the pointer has the middle of the icon
    Surface picture = createSurface(tileWidth, tileHeight(file->entry.name), 4);
    if (!picture.memory) return;
    drawTile(&picture, desktop, &file->entry, 0, 0, 256);
    finishDrawing();
    snprintf(payload, sizeof payload, "%d %d %s\n", left, top, file->path);
    isFromDock = beginCarry(dock, picture, -left, -top, payload) >= 0;
    file->entry.isCarried = isFromDock;
    redrawWindow(dock);
}

static void endDockCarry(Window *window) {
    isFromDock = 0;
    for (int index = 0; index < dockedCount; index++) docked[index].entry.isCarried = 0;
    redrawWindow(window);
    considerHidingDock();
}

// Which of them is there, or -1.
static int dockedUnder(int x, int y) {
    Rectangle all = placedInDock(dockStart, 0, dockLength, dockDepth());
    if (!inside(all, x, y)) return -1;
    int index = dockedCount;
    while (index > 0 && (dockIsUpright() ? y : x) < tileStart(index)) index--;
    return index;
}

static void followDockPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    int isPresent = kind != WindowPointerLeft, index = isPresent ? dockedUnder(x, y) : -1;
    if (dockMenu >= 0) {
        int row = isPresent && inside(dockMenuFrame(), x, y) ? (y - dockMenuFrame().y) / DOCK_MENU_ROW : -1;
        if (row != dockMenuRow) { dockMenuRow = row; redrawWindow(window); }
        if (kind == WindowButtonDown && row < 0) closeDockMenu(window);
        if (kind == WindowButtonUp && row >= 0) chooseFromDockMenu(dockMenu, row);
        return;
    }
    if (index != dockPointed) { dockPointed = index; redrawWindow(window); }
    if (kind == WindowButtonDown && button != 0 && index >= 0) {
        dockMenu = index;
        redrawWindow(window);
    } else if (kind == WindowButtonDown) {
        dockPressed = index;
        dockPressX = x;
        dockPressY = y;
        redrawWindow(window);
    } else if (kind == WindowPointerMoved && dockPressed >= 0 && dockPressed < dockedCount && abs(x - dockPressX) + abs(y - dockPressY) > DOCK_DRAG_THRESHOLD) { // the basket always stays
        int held = dockPressed;
        dockPressed = dockPointed = -1;
        carryDocked(held);
    } else if (kind == WindowButtonUp && dockPressed >= 0) {
        int held = dockPressed;
        dockPressed = -1;
        redrawWindow(window);
        if (held == index && button == 0) openDocked(index);
    }
    considerHidingDock();
}

// Not what never changes or has been thrown away.
static int canBeDocked(const char *path) { return !isWithin(path, LAYERS_PATH) && !isWithin(path, basket); }

// Where what is carried would go: into a folder or the basket if it is over the middle of that, otherwise between two; -1: nowhere.
static int placeForCarried(int x, int y, const char *payload, int *goesInside) {
    int index = dockedUnder(x, y), ignoredX, ignoredY, isItself = 0, canStay = 0;
    char path[PATH_SIZE];
    *goesInside = 0;
    if (index < 0) return -1;
    while ((payload = nextCarried(payload, &ignoredX, &ignoredY, path))) {
        isItself |= strcmp(path, docked[index].path) == 0;
        canStay |= canBeDocked(path);
    }
    int within = (dockIsUpright() ? y : x) - tileStart(index), margin = dockTile / 4;
    if (docked[index].entry.kind == X51KindDirectory && !isItself && within >= margin && (index == dockedCount || within < dockTile - margin)) { *goesInside = 1; return index; }
    return canStay ? limited(index + (within > dockTile / 2), 0, dockedCount) : -1;
}

static void showOverDock(Window *window, int x, int y, const char *payload) {
    dropPlace = placeForCarried(x, y, payload, &dropGoesInside);
    redrawWindow(window);
    considerHidingDock();
}

static void forgetOverDock(Window *window) {
    dropPlace = -1;
    redrawWindow(window);
    considerHidingDock();
}

static void takeIntoDock(Window *window, int x, int y, const char *payload) {
    char path[PATH_SIZE], target[PATH_SIZE];
    int goesInside, place = placeForCarried(x, y, payload, &goesInside), offsetX, offsetY;
    forgetOverDock(window);
    if (place < 0) return;
    if (goesInside) {
        strlcpy(target, docked[place].path, sizeof target);
        beginTransfer(target, nextCarried(payload, &offsetX, &offsetY, path) && isInLayer(path));
        while ((payload = nextCarried(payload, &offsetX, &offsetY, path))) addToTransfer(path, NULL);
        runTransfer(ChoiceAsk);
        return;
    }
    while ((payload = nextCarried(payload, &offsetX, &offsetY, path))) {
        static DockedFile placed;
        int before = dockedAt(path);
        if (!canBeDocked(path)) continue;
        if (before < 0 && dockedCount == DOCKED_LIMIT) { showNotice("The dock is full", "Drag something out of it to the desktop first."); break; }
        memset(&placed, 0, sizeof placed);
        if (before >= 0) { placed = docked[before]; removeDocked(before); place -= before < place; }
        strlcpy(placed.path, path, sizeof placed.path);
        memmove(docked + place + 1, docked + place, (size_t)(dockedCount + 1 - place) * sizeof docked[0]);
        docked[place++] = placed;
        dockedCount++;
    }
    saveDocked();
    rescanAll();
}

static void openFileDock(void) {
    dockEdge = systemSettings.fileDockEdge;
    dockIsAway = systemSettings.dockHides;
    dock = createWindow("Dock for files", dockWidth(), dockHeight(), WindowStylePanel | WindowStyleStays);
    dock->isAuxiliary = 1;
    dock->x = dockEdge == DockAtRight ? screenWidth - DOCK_SIDE_DEPTH : 0;
    dock->y = dockEdge == DockAtBottom ? screenHeight - DOCK_WINDOW_DEPTH : 0;
    dock->draw = drawFileDock;
    dock->pointerEvent = followDockPointer;
    dock->closeWanted = closeDockMenu;
    dock->carriedOver = showOverDock;
    dock->carriedAway = forgetOverDock;
    dock->dropped = takeIntoDock;
    dock->carryEnded = endDockCarry;
    if (loadDocked()) return;
    scan(desktop);
    bringBasketsNeighbours();
}

// MARK: - Renaming

static void beginRenaming(View *view, const Entry *entry) {
    if (view->layer[0] || strcmp(view->path, LAYERS_PATH) == 0) return;
    view->isRenaming = 1;
    strlcpy(view->renamedName, entry->name, sizeof view->renamedName);
    strlcpy(view->typedName, entry->name, sizeof view->typedName);
    view->caret = (int)strlen(view->typedName);
    view->typedShift = 0;
    typedView = NULL;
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
    else if (entry->y + entry->height > view->wantedScroll + visibleHeight(view)) scrollTo(view, entry->y + entry->height + CONTENT_MARGIN - visibleHeight(view));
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
        if (usage >= 0x1E && usage <= 0x20) showAs(view, (Shape)(usage - 0x1E));   // 1 to 3
        if (usage != 0x51) return;
        usage = 0x28;
    }
    char text[8];
    if (view->shape == ShowColumns && usage == 0x50) { goUp(view); return; }
    if (view->shape == ShowColumns && usage == 0x4F) { // into the chosen folder, or to the first there is
        const Entry *chosen = NULL;
        for (int index = 0; index < view->count && !chosen; index++) if (view->entries[index].isSelected) chosen = &view->entries[index];
        if (chosen && chosen->kind != X51KindDirectory) return;
        if (chosen) openEntry(view, chosen);
        if (view->count) chooseOnly(view, &view->entries[0]);
        return;
    }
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

static void scrollView(Window *window, int lines, int points) {
    View *view = window->context;
    const Entry *ignored;
    int number = trailAt(view, view->pointerX, view->pointerY, &ignored), way = points ? points : lines * 30;
    if (number >= 0) { scrollTrail(view, &view->trails[number], view->trails[number].scroll + way); redrawWindow(window); }
    else if (!view->isDesktop) {
        scrollTo(view, view->wantedScroll + way);
        if (points) view->scroll = view->wantedScroll;      // it goes with the fingers
    }
}
static void resizeView(Window *window) { View *view = window->context; if (window->isOpen) layOut(view); }

static View *createView(Window *window) {
    View *view = calloc(1, sizeof *view);
    if (!view) { fprintf(stderr, "Files: out of memory\n"); exit(1); }
    view->window = window;
    view->hoverColumn = -1;
    window->context = view;
    window->pointerEvent = followPointer;
    window->keyPressed = pressKey;
    window->scrolledFinely = scrollView;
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
    Window *window = createWindow("Files", usualShape == ShowIcons ? 2 * CONTENT_MARGIN + 8 + (tileWidth > 96 ? 3 : 4) * tileWidth : 720, HEADER_HEIGHT + 2 * CONTENT_MARGIN + 5 * TILE_HEIGHT / 2 + STRIP_HEIGHT, WindowStyleResizable);
    View *view = createView(window);
    window->smallestWidth = 300;
    window->smallestHeight = HEADER_HEIGHT + STRIP_HEIGHT + TILE_HEIGHT;
    window->draw = drawFolder;
    window->resized = resizeView;
    window->closeWanted = closeView;
    view->shape = usualShape;
    addButton(window, 8, 6, 46, 26, "Up", pressUp);
    for (int index = 0; index < 3; index++) {
        Button *button = view->shapeButtons[index] = addButton(window, 60 + index * 28, 6, 26, 26, "", pressShape);
        button->kind = ButtonChoice;
        button->tag = index;
        button->isOn = index == (int)usualShape;
        button->drawSign = drawShapeSign;
    }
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

static void moveLook(Look *look, int line) {
    int last = look->lineCount > lookRows(look) ? look->lineCount - lookRows(look) : 0;
    look->topLine = limited(line, 0, last);
    if (line < 0 || line >= last) look->topOffset = 0;
}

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
    moveLook(look, look->topLine);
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
    for (int row = 0; row <= lookRows(look) + 1 && look->topLine + row < look->lineCount; row++) {
        int line = look->topLine + row, end = line + 1 < look->lineCount ? look->lineStarts[line + 1] : look->length, column = 0;
        for (int position = look->lineStarts[line]; position < end && look->text[position] != '\n'; position++) {
            unsigned char character = (unsigned char)look->text[position];
            if (character == '\t') { column = (column | 7) + 1; continue; }
            if ((character & 0xC0) == 0x80) continue;
            drawCell(&smallFont, surface, 12 + column++ * smallFont.cellWidth, LOOK_HEADER + 6 + row * smallFont.cellHeight - look->topOffset, character > 126 ? '?' : character, COLOR_INK);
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

static void scrollLook(Window *window, int lines, int points) {
    Look *look = window->context;
    if (points) lines = rowsScrolled(&look->topOffset, points, smallFont.cellHeight); else look->topOffset = 0;
    moveLook(look, look->topLine + lines);
    redrawWindow(window);
}

static void pressLookKey(Window *window, uint32_t usage, uint32_t modifiers) {
    int page = lookRows(window->context) - 1;
    int lines = usage == 0x51 ? 1 : usage == 0x52 ? -1 : usage == 0x4E || usage == 0x2C ? page : usage == 0x4B ? -page : usage == 0x4A ? -0x100000 : usage == 0x4D ? 0x100000 : 0;
    if (lines) scrollLook(window, lines, 0);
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
    window->scrolledFinely = scrollLook;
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
    window->scrolledFinely = scrollLook;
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

// MARK: - Archives

// /System/Programs/zip and unzip do it, so that the desktop goes on meanwhile. What comes out is beside what
// went in, under a name that is free, and is chosen.
static const char *archiveWork;         // what did not work, if it does not

static void finishArchiveWork(int result, const char *said) {
    rescanAll();
    if (result) {
        const char *reason = strrchr(said, '\n');
        reason = reason ? reason + 1 : said;
        if (strncmp(reason, "zip: ", 5) == 0) reason += 5; else if (strncmp(reason, "unzip: ", 7) == 0) reason += 7;
        showNotice(archiveWork, reason[0] ? reason : "It was stopped.");
        return;
    }
    for (View *view = allViews; view; view = view->next) {
        char directory[PATH_SIZE], made[PATH_SIZE];
        directoryPath(view, directory);
        directoryOf(said, made);
        Entry *entry = strcmp(directory, made) == 0 ? findEntry(view, nameIn(said)) : NULL;
        if (entry) { chooseOnly(view, entry); redrawWindow(view->window); }
    }
}

static void startArchiveWork(const char *path, char *const arguments[], const char *work) {
    int status = runProgram(path, arguments, finishArchiveWork);
    if (status == -X51ErrorBusy) { showNotice("One archive after another", "The last one is still being worked on."); return; }
    if (status < 0) { showNotice(work, strerror(-status)); return; }
    archiveWork = work;
}

static int isArchive(const char *path) { size_t length = strlen(path); return length > 4 && strcasecmp(path + length - 4, ".zip") == 0; }

static void expandArchive(const char *path) { startArchiveWork("/System/Programs/unzip", (char *[]){ "unzip", "-b", "--", (char *)path, NULL }, "It is not expanded"); }

// MARK: - The menu

static View *frontView(void) {
    for (View *view = allViews; view; view = view->next) if (view->window->isFocused) return view;
    return desktop;
}
static Look *frontLook(void) {
    for (Look *look = allLooks; look; look = look->next) if (look->window->isFocused) return look;
    return NULL;
}

static int countSelected(const View *view) { int count = 0; for (int index = 0; index < view->count; index++) count += view->entries[index].isSelected; return count; }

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
        if (!view->entries[index].isSelected) continue;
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
        if (!view->entries[index].isSelected) continue;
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
    for (int index = 0; index < view->count; index++) view->entries[index].isSelected = 1;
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
    for (int index = 0; index < view->count && !entry; index++) if (view->entries[index].isSelected) entry = &view->entries[index];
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

static int neverChanges(const View *view) {
    char directory[PATH_SIZE];
    directoryPath(view, directory);
    if (!isWithin(directory, LAYERS_PATH)) return 0;
    showNotice("A layer never changes", "It is the volume as it was. Take a copy out of it first.");
    return 1;
}

static void compressSelected(MenuItem *item) {
    const View *view = frontView();
    int count = countSelected(view), length = 3;
    if (!count) { showNotice("Compress", "Select the files and folders to put into an archive first."); return; }
    if (neverChanges(view)) return;
    char **arguments = calloc((size_t)count + 4, sizeof *arguments), path[PATH_SIZE];
    if (!arguments) return;
    arguments[0] = "zip"; arguments[1] = "-b"; arguments[2] = "--";
    for (int index = 0; index < view->count; index++) {
        if (!view->entries[index].isSelected) continue;
        entryPath(view, &view->entries[index], path);
        if ((arguments[length] = strdup(path))) length++;
    }
    startArchiveWork("/System/Programs/zip", arguments, "It is not compressed");
    while (length > 3) free(arguments[--length]);
    free(arguments);
}

static void expandSelected(MenuItem *item) {
    const View *view = frontView();
    char path[PATH_SIZE];
    for (int index = 0; index < view->count; index++) {
        if (!view->entries[index].isSelected || view->entries[index].kind != X51KindFile || !isArchive(view->entries[index].name)) continue;
        if (neverChanges(view)) return;
        entryPath(view, &view->entries[index], path);
        expandArchive(path);
        return;
    }
    showNotice("Expand", "Select a .zip archive first. Opening one expands it too.");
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
    addMenuItem(file, "Compress", 'k', compressSelected);
    addMenuItem(file, "Expand", 0, expandSelected);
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

static void takeDisplay(int width, int height) {
    resizeWindow(desktop->window, width, height);
    screenWidth = width;
    screenHeight = height;
    fitDock();
    if (dock->width != dockWidth() || dock->height != dockHeight()) resizeWindow(dock, dockWidth(), dockHeight());
}

static void takeSettings(void) {
    const Font *const fonts[] = { &tinyFont, &fineFont, &middleFont, &smallFont };
    const Font *font = fonts[systemSettings.iconTextSize + 1];
    const int widths[] = { 96, 144, 192, 68 + TILE_LINES * (font->cellHeight - 1) };     // the last as tiles were before there was the grid
    static int cornersBefore[6];
    const int corners[6] = { systemSettings.dockEdge, systemSettings.dockStart, systemSettings.dockEnd, systemSettings.fileDockEdge, systemSettings.fileDockLength, systemSettings.dockHides };
    int step = systemSettings.iconNameWidth == 3 ? FILE_DOCK_DEPTH(systemSettings.dockIconSize) : 0, width = step ? step : widths[systemSettings.iconNameWidth];
    int isOther = font != nameFont || width != tileWidth || step != gridStep, hasMoved = memcmp(corners, cornersBefore, sizeof corners) != 0;
    nameFont = font;
    memcpy(cornersBefore, corners, sizeof corners);
    if (!desktop) { // the icons are still where they were kept, in a grid of whatever size or in none; main comes here again once they are read
        char kept[16];
        int stepKept = loadSetting("Files", "grid", kept, sizeof kept) > 0 ? atoi(kept) : 0;
        setTiles(step && stepKept > 0 ? stepKept : 0, step && stepKept > 0 ? stepKept : widths[systemSettings.iconNameWidth]);
        return;
    }
    if (step && step != gridStep) enterGrid(step, 1);
    else if (isOther || (step && hasMoved)) {
        if (gridStep && !step) forgetSetting("Files", "grid");
        setTiles(step, width);
        for (int index = 0; index < desktop->count; index++) measureTile(&desktop->entries[index]);
        placeAgain(desktop->window);
    }
    if (isOther || hasMoved) redrawWindow(desktop->window);
    for (View *view = allViews; view && isOther; view = view->next) {
        if (view->isDesktop) continue;
        layOut(view);
        redrawWindow(view->window);
    }
    if (dock) takeDockSettings();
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
    int status = loadFont(&tinyFont, "/System/Fonts/MeridianTiny");
    if (status == 0) status = loadFont(&fineFont, "/System/Fonts/MeridianFine");
    if (status == 0) status = loadFont(&middleFont, "/System/Fonts/MeridianMiddle");
    if (status < 0) { fprintf(stderr, "Files: fonts: %s\n", strerror(-status)); return 1; }
    takeSettings();
    char kept[16], *end;
    if (loadSetting("Files", "shape", kept, sizeof kept) > 0) usualShape = (Shape)limited(atoi(kept), ShowIcons, ShowColumns);
    if (loadSetting("Files", "sort", kept, sizeof kept) > 0) { sortOrder = limited((int)strtol(kept, &end, 10), SortByName, SortByKind); sortsBackward = strtol(end, NULL, 10) != 0; }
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
    screenWidth = window->width;
    screenHeight = window->height;
    openFileDock();
    rescanAll();
    takeSettings();
    if (gridStep) placeAgain(window);
    prepareMenu();
    if (port >= 0) watchDescriptor(port, hearFromOthers);
    if (count > 1) openPath(wanted);
    repeatEvery(500, watchVolume);
    runApplication();
    return 0;
}
