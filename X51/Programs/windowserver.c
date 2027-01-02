// windowserver: runs the display. Programs draw their windows' contents; the server frames
// them, puts them together on the glass, moves, snaps and joins them, and hands each program
// the keys and pointer events meant for it.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"
#include "Gpu.h"

#define TITLE_HEIGHT 32
#define MENU_TITLE_HEIGHT 26
#define CORNER_RADIUS 11
#define SHADOW_REACH 26
#define SHADOW_DROP 9
#define GRIP_SIZE 18
#define CLIENT_LIMIT 40
#define WINDOW_LIMIT 64
#define LINK_LIMIT 256
#define GLOW_LIMIT 16
#define OPENING_MILLISECONDS 170
#define CLOSING_MILLISECONDS 130
#define GLOW_MILLISECONDS 420
#define DOUBLE_CLICK_MILLISECONDS 500
#define DOUBLE_CLICK_REACH 5    // how far apart its two clicks may be

typedef struct {
    int channel;                    // -1: free
    char name[WINDOW_LONGEST_TITLE + 1];
    int hidesPointer;
    int hidesMenus;                 // by Command-Escape
    char *argument;                 // from WindowRemember, for the window it opens next
} Client;

typedef enum { PhaseOpening, PhaseSteady, PhaseClosing, PhaseLeaving } Phase;    // leaving: for the dock, or hidden with its program
#define SPARES 4                    // of a window whose pictures take turns, besides the one it has
typedef struct DeskWindow {
    Client *client;                 // NULL once it is closing
    uint32_t number, serial;        // the program's number; the server's
    char title[WINDOW_LONGEST_TITLE + 1];
    unsigned style;
    int x, y, width, height;        // of the whole frame, title included; rolled up, of the title alone
    int lagX, lagY, lagHeight;      // how far what is shown still is from there
    int isShaded;                   // rolled up into its title
    Surface contents, frame;        // the program's picture; the title and the contents as last shown.
                                    // A bare window has no frame: its contents are shown as they are
    Surface spares[SPARES];              // the last first: what the contents were before, for a program that lets its pictures take turns
    int isDirect;                   // the display shows the contents themselves, wherever nothing is above them
    Rectangle owed;                 // the part of the frame that is out of date: it went from the contents straight to the glass
    Phase phase;
    uint32_t phaseStart;
    int owesShown;
    int wantedWidth, wantedHeight, askedWidth, askedHeight, awaitsSize; // of the contents
    int keepsRight;                 // resized by its left corner: its right edge stays where it is
    int dragX, dragY;               // from the dragged window's corner
    int isMarked;
    int isHidden;                   // a menu whose program does not have the focus, or a window that is to come back in another size
    int isMinimized;                // in the dock; hidden too, once it has left
    int isAway;                     // its program was told to hide; hidden too, once it has left
    int hasFrameBefore;             // where it was before a size of the display was tried,
    Rectangle frameBefore, frameAfter;  // and where that put it
    Rectangle unfilled;             // where it was before it filled the screen; empty: it is not known
    Rectangle beforeWhole;          // before server-managed full screen; empty: the program manages it
    int hasAim, aimX, aimY;         // where it goes once it has the size it was asked for
    int watchesSight;
    struct WindowMessage sightTold;     // the last WindowSight
    char *argument;                 // brings it back the next time; NULL: it does not come back
    Rectangle seen;                 // of a bare window: all its pixels that are not clear, from its corner
    int knowsSeen;
    int edge, depth;                // of the screen, where a panel stands, and how far it reaches from there
    Rectangle kept;                 // the part of a panel that is solid for the pointer, however clear
} DeskWindow;

typedef struct { DeskWindow *first, *second; } Link;
typedef struct { Rectangle seam; uint32_t start; } Glow;

static Surface glass, backdrop;
static Surface otherGlass;                  // what the monitor shows while the next picture is put together in `glass`; no memory: the display cannot flip
static Rectangle screens[2];                // what of the glass each display shows: beside each other, and each of its own size
static int screenCount = 1, mainScreen;     // that one has the dock, the menus and the desktop
static Rectangle stale;                     // what of the glass is out of date
static Rectangle staleBefore;               // what was when the last picture was put together, which the one before that does not have
static Client clients[CLIENT_LIMIT];
static DeskWindow *windows[WINDOW_LIMIT];   // back to front
static int windowCount;
static uint32_t nextSerial = 1;
static Link links[LINK_LIMIT];
static int linkCount;
static Glow glows[GLOW_LIMIT];
static int glowCount;
static DeskWindow *focused, *underPointer, *captured;
static int pointerX, pointerY;
static int pointerIsHidden;
#define POINTER_SIZE 32                     // points of its picture,
#define POINTER_HOT 2                       // and where in that it points
static int mainMenuX, mainMenuY;            // where every program's main menu goes

typedef enum { ActionNone, ActionDrag, ActionResize, ActionClose, ActionMinimize, ActionDetach, ActionFill } Action;
static Action action;                       // what the held button is doing to a frame
static DeskWindow *actedOn;
static uint32_t actionButton;
static int grabX, grabY, snapX, snapY;
static struct { uint32_t serial, time; int x, y; } titlePress;  // the last one, which a second may follow; serial 0: none

static void stopWith(const char *what, int status) {
    fprintf(stderr, "windowserver: %s: %s\n", what, strerror(-status));
    exit(1);
}

static int isMenu(const DeskWindow *window) { return (window->style & WindowStyleMenu) != 0; }
static int isPanel(const DeskWindow *window) { return (window->style & WindowStylePanel) != 0; }
static int isDesktop(const DeskWindow *window) { return (window->style & WindowStyleDesktop) != 0; }
static int isWhole(const DeskWindow *window) { return (window->style & WindowStyleWhole) != 0; }
static int isBare(const DeskWindow *window) { return isPanel(window) || isDesktop(window) || isWhole(window); }
// The desktop is below the windows, they are below panels, and panels below menus.
static int layerOf(const DeskWindow *window) { return isWhole(window) ? 3 : isMenu(window) ? 2 : isPanel(window) ? 1 : isDesktop(window) ? -1 : 0; }
static int canHaveFocus(const DeskWindow *window) { return layerOf(window) <= 0 || isWhole(window); }
static int isMainMenu(const DeskWindow *window) { return isMenu(window) && window->style & WindowStyleStays && !(window->style & WindowStyleAttached); }
static int titleHeight(const DeskWindow *window) { return isBare(window) ? 0 : isMenu(window) ? MENU_TITLE_HEIGHT : TITLE_HEIGHT; }
static int fullHeight(const DeskWindow *window) { return window->contents.height + titleHeight(window); }   // rolled up or not
static Rectangle frameOf(const DeskWindow *window) { return (Rectangle){ window->x, window->y, window->width, fullHeight(window) }; }
static int shownHeight(const DeskWindow *window) { return window->height + window->lagHeight; }
// Whether it is there to be pointed at, snapped to and joined.
static int isPresent(const DeskWindow *window) { return window->phase != PhaseClosing && !window->isHidden && !window->isMinimized && !window->isAway; }

static int limited(int value, int least, int most) { return value > most ? most : value < least ? least : value; }

static int screenNumberOf(Rectangle frame) { // the one that shows most of it
    int best = mainScreen, most = 0;
    for (int number = 0; number < screenCount; number++) {
        Rectangle seen = intersection(frame, screens[number]);
        if (isEmpty(seen) || seen.width * seen.height <= most) continue;
        most = seen.width * seen.height;
        best = number;
    }
    return best;
}
static Rectangle screenOf(const DeskWindow *window) { return screens[screenNumberOf(frameOf(window))]; }
static int bottomAt(int x) { // of the screen that is there
    for (int number = 0; number < screenCount; number++) if (x >= screens[number].x && x < screens[number].x + screens[number].width) return screens[number].height;
    return screens[mainScreen].height;
}

// MARK: - Talking to programs

// Never waits: a program that does not read loses events, not the desktop.
static int sendTo(DeskWindow *window, struct WindowMessage message) {
    if (!window || !window->client) return 0;
    message.window = window->number;
    return write(window->client->channel, &message, sizeof message) == sizeof message;
}

// MARK: - Programs, for the dock

#define DOCK_PROGRAM "/System/Programs/dock"
static Client *programWatcher;
static uint32_t dockStart, lastUseTold;
static const Client *lastUsed;

#define DESKTOP_PROGRAM_NAME "Files"
static uint32_t desktopStart;
static void startDesktop(void) { desktopStart = x51Milliseconds(); launchProgram("/Apps/" DESKTOP_PROGRAM_NAME); }
static void startDock(void) { dockStart = x51Milliseconds(); launchProgram(DOCK_PROGRAM); }

static void tellAbout(const char *name) {
    struct WindowMessage message = { .kind = WindowProgram };
    if (!programWatcher || !name[0]) return;
    for (int index = 0; index < CLIENT_LIMIT; index++) message.value += clients[index].channel >= 0 && strcmp(clients[index].name, name) == 0;
    message.detail = focused && focused->client && strcmp(focused->client->name, name) == 0;
    strlcpy(message.text, name, sizeof message.text);
    write(programWatcher->channel, &message, sizeof message);
}

// Where a window is that the dock shows, or no longer does.
static void tellMinimized(const DeskWindow *window) {
    struct WindowMessage message = { .kind = WindowMinimized, .value = window->serial, .detail = window->isMinimized };
    if (!programWatcher || !window->client) return;
    strlcpy(message.text, window->client->name, sizeof message.text);
    write(programWatcher->channel, &message, sizeof message);
    if (!window->isMinimized) return;
    message.kind = WindowMinimizedTitle;
    memcpy(message.text, window->title, sizeof message.text);
    write(programWatcher->channel, &message, sizeof message);
}

// Someone is at work with the program whose window this is.
static void noteUse(const DeskWindow *window) {
    if (!programWatcher || !window || !window->client || !window->client->name[0]) return;
    uint32_t now = x51Milliseconds();
    if (window->client == lastUsed && now - lastUseTold < WINDOW_USE_MILLISECONDS) return;
    lastUsed = window->client;
    lastUseTold = now;
    struct WindowMessage message = { .kind = WindowProgramUsed };
    strlcpy(message.text, window->client->name, sizeof message.text);
    write(programWatcher->channel, &message, sizeof message);
}

// The desktop and then the programs the settings name, each once the one before has its window, so that
// the last always ends up in front.
static char firstPrograms[128];                 // the names of those still to be started
#define FIRST_PROGRAM_PATIENCE 3000     // milliseconds, then the next one starts regardless

static uint32_t firstProgramStart;

// The windows of the last time, back to front. Until they are all there nothing is kept.
typedef struct { char name[WINDOW_LONGEST_TITLE + 1]; int x, y, width, height, isShaded, isMinimized; char *argument; DeskWindow *window; int isBack; } LastWindow;
static LastWindow *lastWindows;
static int lastWindowCount, nextLastWindow, isComingBack;
static void finishComingBack(void);

// Whether there is still something to start it with. An argument may have a "-" before the path.
static int canComeBack(const LastWindow *last) {
    char path[64];
    struct X51FileInformation information;
    const char *file = last->argument + (last->argument[0] == '-');
    snprintf(path, sizeof path, "/Apps/%s", last->name);
    return x51FileInformation(path, &information, 1) == 0 && (file[0] != '/' || x51FileInformation(file, &information, 1) == 0);
}

static void startNextWindow(void) {
    for (; nextLastWindow < lastWindowCount; nextLastWindow++) {
        const LastWindow *last = &lastWindows[nextLastWindow];
        char path[64];
        if (last->isBack || !canComeBack(last)) continue;   // a program may bring several at once
        snprintf(path, sizeof path, "/Apps/%s", last->name);
        nextLastWindow++;
        launchProgramWith(path, last->argument[0] ? last->argument : NULL);
        return;
    }
    finishComingBack();
}

static int isStillStarting(void) { return isComingBack || firstPrograms[strspn(firstPrograms, " ")] != 0; }
static void startNextProgram(void) {
    char path[160];
    if (!isStillStarting()) return;
    firstProgramStart = x51Milliseconds();
    if (!firstPrograms[strspn(firstPrograms, " ")]) { startNextWindow(); return; }
    const char *name = firstPrograms + strspn(firstPrograms, " ");
    size_t length = strcspn(name, " ");
    snprintf(path, sizeof path, "/Apps/%.*s", (int)length, name);
    memmove(firstPrograms, name + length, strlen(name + length) + 1);
    launchProgram(path);
}

// MARK: - What has to be drawn again

static void damage(Rectangle rectangle) { stale = unionOf(stale, intersection(rectangle, (Rectangle){ 0, 0, glass.width, glass.height })); }

static void damageWindow(const DeskWindow *window) {
    if (window->isHidden) return;
    damage((Rectangle){ window->x + window->lagX - SHADOW_REACH, window->y + window->lagY - SHADOW_REACH,
                        window->width + 2 * SHADOW_REACH, shownHeight(window) + 2 * SHADOW_REACH + SHADOW_DROP });
}

// MARK: - Sounds

enum SoundKind { SoundRollUp, SoundRollDown, SoundLink, SoundUnlink, SoundMinimize, SoundRestore, SoundBeep, SoundKindCount };
typedef struct { _Alignas(4) uint8_t bytes[X51_LONGEST_SOUND]; ssize_t byteCount; } Sound;  // a .snd file as /dev/sound wants its samples
static Sound sounds[SoundKindCount];
static int soundDevice;

// Without the file the sound is silence.
static void loadSound(enum SoundKind kind, const char *name) {
    char path[64];
    snprintf(path, sizeof path, "/System/Sounds/%s.snd", name);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    sounds[kind].byteCount = file < 0 ? 0 : read(file, sounds[kind].bytes, sizeof sounds[kind].bytes);
    if (file >= 0) close(file);
}

static void loadBeep(void) {
    char name[32];
    snprintf(name, sizeof name, "Beep%s", beepName(systemSettings.beep));
    loadSound(SoundBeep, name);
}

static void prepareSounds(void) {
    takeSoundOutput();
    static const char *const names[SoundBeep] = { "ShadeUp", "ShadeDown", "Link", "Unlink", "Minimize", "Restore" };
    soundDevice = open("/dev/sound", O_WRONLY | O_CLOEXEC);
    for (int kind = 0; kind < SoundBeep; kind++) loadSound((enum SoundKind)kind, names[kind]);
    loadBeep();
}

#define BRIGHTNESS_STEP 5
#define LEAST_BRIGHTNESS_AT_START 50
static void keepBrightness(int brightness) {
    char text[16];
    systemSettings.brightness = brightness;
    snprintf(text, sizeof text, "%d", brightness);
    saveSetting("System", "brightness", text);
}
// At the start it is never so dark that somebody takes the display for broken.
static void startBrightness(void) {
    int kept = systemSettings.brightness, first = kept < 0 ? 100 : kept < LEAST_BRIGHTNESS_AT_START ? LEAST_BRIGHTNESS_AT_START : kept;
    if (x51ControlDisplay(X51DisplaySetBrightness, (uintptr_t)first) >= 0 && first != kept) keepBrightness(first);
}
static void takeBrightness(void) { if (systemSettings.brightness >= 0) x51ControlDisplay(X51DisplaySetBrightness, (uintptr_t)systemSettings.brightness); }

// As loud as the volume says, whose square is closer to what the ear makes of it.
static void soundOut(enum SoundKind kind) {
    static uint8_t samples[sizeof sounds[0].bytes];
    const Sound *sound = &sounds[kind];
    int loudness = systemSettings.volume * systemSettings.volume;
    ssize_t start = (ssize_t)bigEndian(((const uint32_t *)sound->bytes)[1]), length = 0;    // after the header, which says where it ends
    if (!loudness) return;
    for (ssize_t index = start; index + 1 < sound->byteCount; index += 2) {
        int sample = (int16_t)(sound->bytes[index] << 8 | sound->bytes[index + 1]) * loudness / 10000;
        samples[length++] = (uint8_t)(sample >> 8);
        samples[length++] = (uint8_t)sample;
    }
    if (length) write(soundDevice, samples, (size_t)length);
}

static void playSound(enum SoundKind kind) {
    int isOn = kind == SoundBeep ? systemSettings.hasBeeps : kind <= SoundRollDown ? systemSettings.hasShadeSounds
        : kind <= SoundUnlink ? systemSettings.hasLinkSounds : systemSettings.hasMinimizeSounds;
    if (isOn) soundOut(kind);
}

// MARK: - Joined windows

static int overlap(int start, int length, int otherStart, int otherLength) {
    int first = start > otherStart ? start : otherStart, last = start + length < otherStart + otherLength ? start + length : otherStart + otherLength;
    return last - first;
}

// Whether two frames share part of an edge, and which part.
static int findSeam(const DeskWindow *a, const DeskWindow *b, Rectangle *seam) {
    int rows = overlap(a->y, a->height, b->y, b->height), columns = overlap(a->x, a->width, b->x, b->width);
    int top = a->y > b->y ? a->y : b->y, left = a->x > b->x ? a->x : b->x;
    if (rows > 0 && (a->x + a->width == b->x || b->x + b->width == a->x)) { *seam = (Rectangle){ left - 2, top, 4, rows }; return 1; }
    if (columns > 0 && (a->y + a->height == b->y || b->y + b->height == a->y)) { *seam = (Rectangle){ left, top - 2, columns, 4 }; return 1; }
    return 0;
}

static int isLinked(const DeskWindow *window) {
    for (int index = 0; index < linkCount; index++) if (links[index].first == window || links[index].second == window) return 1;
    return 0;
}

static void drawTitle(DeskWindow *window);

static void removeLink(int index) {
    Link removed = links[index];
    links[index] = links[--linkCount];
    drawTitle(removed.first);
    drawTitle(removed.second);
}

static void unlinkWindow(const DeskWindow *window) {
    for (int index = linkCount - 1; index >= 0; index--) if (links[index].first == window || links[index].second == window) removeLink(index);
}

// Marks `window` and everything joined to it, directly or through others.
static void markGroup(DeskWindow *window) {
    for (int index = 0; index < windowCount; index++) windows[index]->isMarked = 0;
    window->isMarked = 1;
    for (int hasGrown = 1; hasGrown;) {
        hasGrown = 0;
        for (int index = 0; index < linkCount; index++) {
            DeskWindow *first = links[index].first, *second = links[index].second;
            if (first->isMarked == second->isMarked) continue;
            first->isMarked = second->isMarked = 1;
            hasGrown = 1;
        }
    }
}

static int areLinked(const DeskWindow *window, const DeskWindow *other) {
    for (int link = 0; link < linkCount; link++) {
        if ((links[link].first == window && links[link].second == other) || (links[link].first == other && links[link].second == window)) return 1;
    }
    return 0;
}

// Windows join windows, and a program's menus its other menus.
static int mayJoin(const DeskWindow *window, const DeskWindow *other) {
    return window != other && isPresent(other) && !isBare(window) && layerOf(window) == layerOf(other) && (!isMenu(window) || window->client == other->client);
}

// Whether it has joined any.
static int joinTouching(DeskWindow *window) {
    int hasJoined = 0;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *other = windows[index];
        Rectangle seam;
        if (!mayJoin(window, other) || !findSeam(window, other, &seam) || areLinked(window, other) || linkCount == LINK_LIMIT) continue;
        links[linkCount++] = (Link){ window, other };
        if (glowCount < GLOW_LIMIT) glows[glowCount++] = (Glow){ seam, x51Milliseconds() };
        drawTitle(window);
        drawTitle(other);
        hasJoined = 1;
    }
    return hasJoined;
}

// Whether there were any.
static int dropBrokenLinks(void) {
    Rectangle seam;
    int countBefore = linkCount;
    for (int index = linkCount - 1; index >= 0; index--) if (!findSeam(links[index].first, links[index].second, &seam)) removeLink(index);
    return linkCount != countBefore;
}

// MARK: - Frames

static void drawDisc(const Surface *target, int centerX, int centerY, int radius, uint32_t color) {
    fill(target, centerX - radius, centerY - radius, radius * 2, radius * 2, color)->cornerRadius = (uint32_t)radius;
}

// Not on a window of the dock itself, which could not show it.
static int hasMinimize(const DeskWindow *window) { return layerOf(window) == 0 && !(window->style & WindowStyleStays) && window->client && window->client->name[0]; }

static int minimizeCenter(const DeskWindow *window) { return window->width - 18; }

static int detachCenter(const DeskWindow *window) { return window->width - (hasMinimize(window) ? 46 : 19); }

static int hasFill(const DeskWindow *window) { return layerOf(window) == 0 && window->style & WindowStyleResizable; }

#define FILL_CENTER 42              // beside the close button

static int closeCenter(const DeskWindow *window) { return isMenu(window) ? window->width - 15 : 18; }

static void drawMenuTitle(DeskWindow *window) {
    const Surface *frame = &window->frame;
    int isHeld = actedOn == window && action == ActionDrag, hasClose = !(window->style & WindowStyleStays);
    uint32_t top = 0xFF303A4C, bottom = 0xFF222A38;    // as a window's that is not in use
    if (isHeld) { uint32_t swapped = top; top = bottom; bottom = swapped; }
    drawGradient(frame, 0, 0, window->width, MENU_TITLE_HEIGHT, top, bottom);
    fill(frame, 0, MENU_TITLE_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    drawText(&boldFont, frame, 11, (MENU_TITLE_HEIGHT - boldFont.cellHeight) / 2 + isHeld, window->title, COLOR_INK);
    if (hasClose) {
        int isSunk = actedOn == window && action == ActionClose;
        drawDisc(frame, closeCenter(window), MENU_TITLE_HEIGHT / 2, 7, COLOR_EDGE);
        drawDisc(frame, closeCenter(window), MENU_TITLE_HEIGHT / 2, 6, isSunk ? 0xFFB5413A : 0xFFE8685F);
    }
    damageWindow(window);
}

// The whole bar has the color: blue for the window keys go to, darker while it is held.
static void drawTitle(DeskWindow *window) {
    if (isBare(window) || !window->frame.memory) { damageWindow(window); return; }
    if (isMenu(window)) { drawMenuTitle(window); return; }
    int isHeld = actedOn == window && action == ActionDrag, isFocused = window == focused;
    const Surface *frame = &window->frame;
    int left = hasFill(window) ? 58 : 34, width = window->width - 68;
    uint32_t top = isHeld ? 0xFF1F4F86 : isFocused ? 0xFF5590D0 : 0xFF303A4C, bottom = isHeld ? 0xFF3F86CF : isFocused ? 0xFF32639C : 0xFF222A38;
    drawGradient(frame, 0, 0, window->width, TITLE_HEIGHT, top, bottom);
    fill(frame, 0, TITLE_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    // In the middle, or as near to it as the buttons allow. Whatever has to go, "(edited)" stays.
    const char *note = strstr(window->title, " (edited)");
    char name[WINDOW_LONGEST_TITLE + 1];
    int room = width - (left - 34) - (isLinked(window) && hasMinimize(window) ? 26 : 0), noteWidth = note ? textWidth(&boldFont, note) : 0;
    if (!note || note[9] || noteWidth > room / 2) { note = ""; noteWidth = 0; }
    snprintf(name, sizeof name, "%.*s", (int)(strlen(window->title) - strlen(note)), window->title);
    const char *shown = fittedText(&boldFont, name, room - noteWidth);
    int nameWidth = textWidth(&boldFont, shown), titleWidth = nameWidth + noteWidth;
    int x = left + limited((width - titleWidth) / 2 - (left - 34), 0, room > titleWidth ? room - titleWidth : 0), y = (TITLE_HEIGHT - boldFont.cellHeight) / 2 + isHeld;
    uint32_t ink = isFocused || isHeld ? 0xFFFFFFFF : 0xFFAFBACB;
    setClip((Rectangle){ left, 0, room, TITLE_HEIGHT });
    drawText(&boldFont, frame, x, y, shown, ink);
    drawText(&boldFont, frame, x + nameWidth, y, note, ink);
    clearClip();
    if (!(window->style & WindowStyleStays)) {
        int isSunk = actedOn == window && action == ActionClose;
        drawDisc(frame, 18, TITLE_HEIGHT / 2, 8, COLOR_EDGE);
        drawDisc(frame, 18, TITLE_HEIGHT / 2, 7, isSunk ? 0xFFB5413A : isFocused ? 0xFFE8685F : 0xFF596579);
    }
    if (hasFill(window)) {
        int isSunk = actedOn == window && action == ActionFill;
        drawDisc(frame, FILL_CENTER, TITLE_HEIGHT / 2, 8, COLOR_EDGE);
        drawDisc(frame, FILL_CENTER, TITLE_HEIGHT / 2, 7, isSunk ? 0xFF3F8566 : isFocused ? 0xFF62B58F : 0xFF596579);
    }
    if (hasMinimize(window)) {
        int isSunk = actedOn == window && action == ActionMinimize;
        drawDisc(frame, minimizeCenter(window), TITLE_HEIGHT / 2, 8, COLOR_EDGE);
        drawDisc(frame, minimizeCenter(window), TITLE_HEIGHT / 2, 7, isSunk ? 0xFF6478B4 : isFocused ? COLOR_SLATE_BLUE : 0xFF596579);
    }
    if (isLinked(window)) { // two rings, through each other
        int center = detachCenter(window);
        for (int side = -4; side <= 4; side += 8) {
            drawDisc(frame, center + side, TITLE_HEIGHT / 2, 6, COLOR_SLATE_BLUE);
            drawDisc(frame, center + side, TITLE_HEIGHT / 2, 4, isHeld ? 0xFF2F6BAB : isFocused ? 0xFF437AB6 : 0xFF293242);
        }
        fill(frame, center - 4, TITLE_HEIGHT / 2 - 1, 8, 2, COLOR_SLATE_BLUE);
    }
    damageWindow(window);
}

// Brings the frame up to date, for whatever shows more than that part.
static void releaseContents(DeskWindow *window) {
    releaseSurface(&window->contents);
    for (int index = 0; index < SPARES; index++) releaseSurface(&window->spares[index]);
}

static void payOwed(DeskWindow *window) {
    if (isEmpty(window->owed)) return;
    if (window->contents.memory && window->frame.memory) {
        setClip(window->owed);
        placeSurface(X51DrawCopy, &window->contents, &window->frame, 0, titleHeight(window));
        clearClip();
    }
    window->owed = (Rectangle){ 0, 0, 0, 0 };
}

#define OWED_LEAST 60000            // points; less is copied twice in no time
#define MARKS_REACH 20              // from the bottom: the marks in the corners

static void drawMarks(DeskWindow *window) { // in the lower corners
    if (!(window->style & WindowStyleResizable)) return;
    for (int mark = 4; mark <= 12; mark += 4) for (int dot = 0; dot * 4 + 4 <= mark; dot++) {
        fill(&window->frame, window->width - 3 - mark + dot * 4, window->frame.height - 5 - dot * 4, 2, 2, 0xFF8291A8);
        fill(&window->frame, 1 + mark - dot * 4, window->frame.height - 5 - dot * 4, 2, 2, 0xFF8291A8);
    }
}

// Takes over what the program has drawn. Fails if its share is smaller than it said.
static int takeContents(DeskWindow *window, Rectangle changed) {
    finishDrawing();
    window->knowsSeen = 0;
    if (isBare(window)) {
        // Drawn nowhere, which still finds out whether the share is as large as it should be.
        setClip((Rectangle){ 0, 0, 0, 0 });
        placeSurface(X51DrawBlend, &window->contents, &glass, 0, 0);
        clearClip();
        changed.x += window->x;
        changed.y += window->y;
        damage(changed);
        return finishDrawing();
    }
    int top = titleHeight(window);
    changed.y += top;
    // A large part in the middle of a window, as of something that moves, is only copied once if nothing is in front of it.
    // What the marks in its corners are on is copied now, and by that it is known that the share is large enough.
    if (window->phase == PhaseSteady && !window->isHidden && changed.x >= 0 && changed.y >= top && changed.x + changed.width <= window->width && changed.y + changed.height <= window->frame.height && changed.width * changed.height >= OWED_LEAST) {
        Rectangle most = changed;
        int over = changed.y + changed.height - (window->frame.height - MARKS_REACH);
        if (over > 0) most.height -= over;
        window->owed = unionOf(window->owed, most);
        changed.y += most.height;
        changed.height -= most.height;
        most.x += window->x + window->lagX;
        most.y += window->y + window->lagY;
        damage(intersection(most, (Rectangle){ window->x + window->lagX, window->y + window->lagY, window->width, shownHeight(window) }));
        if (over <= 0) return 0;
    }
    setClip(intersection(changed, (Rectangle){ 0, top, window->width, window->frame.height - top }));
    placeSurface(X51DrawCopy, &window->contents, &window->frame, 0, top);
    drawMarks(window);
    clearClip();
    int status = finishDrawing();
    changed.x += window->x + window->lagX;
    changed.y += window->y + window->lagY;
    Rectangle shown = { window->x + window->lagX, window->y + window->lagY, window->width, shownHeight(window) };
    if (window->phase == PhaseSteady && !window->isHidden) damage(intersection(changed, shown)); else damageWindow(window);
    return status;
}

// Gives the window contents of a new size. 0, or an error that ends the program's connection;
// -X51ErrorNotFound if the share is gone, and then all is as it was.
static int adoptContents(DeskWindow *window, uint32_t share, int width, int heightAndScale) {
    int height = heightAndScale & 0xFFFF, scale = heightAndScale >> 16;
    if (scale < 1 || scale > 2 || width < WINDOW_LEAST || height < WINDOW_LEAST || width > WINDOW_LARGEST || height > WINDOW_LARGEST) return -X51ErrorInvalid;
    Surface contents = mapSurface(share, width, height, scale), frame = { 0 };
    if (!contents.memory) return -X51ErrorNotFound;
    finishDrawing();
    releaseContents(window);        // first, to have room for the new ones
    window->isDirect = 0;
    releaseSurface(&window->frame);
    if (!isBare(window)) frame = createSurfaceAt(width, height + titleHeight(window), 4, scale);
    if (!isBare(window) && !frame.memory) {
        releaseSurface(&contents);
        releaseSurface(&frame);
        return -X51ErrorOutOfMemory;
    }
    if (window->width) damageWindow(window);
    if (window->keepsRight) window->x += window->width - width;
    window->contents = contents;
    window->frame = frame;
    window->owed = (Rectangle){ 0, 0, 0, 0 };
    window->width = width;
    window->height = window->isShaded ? titleHeight(window) : fullHeight(window);
    drawTitle(window);
    return takeContents(window, (Rectangle){ 0, 0, width, height });
}

static int hasNewPage;              // one that the display shows itself

static void endDirect(DeskWindow *window) {
    window->isDirect = 0;
    takeContents(window, (Rectangle){ 0, 0, window->width, window->contents.height });
}

// The program has drawn, maybe in another share than before.
static int takeChange(DeskWindow *window, const struct WindowMessage *message) {
    Rectangle changed = { limited(message->x, 0, WINDOW_LARGEST), limited(message->y, 0, WINDOW_LARGEST), limited(message->width, 0, WINDOW_LARGEST), limited(message->height, 0, WINDOW_LARGEST) };
    int isOther = message->value && message->value != window->contents.share && window->contents.memory;
    if (isOther) {
        int which = 0;
        while (which < SPARES && window->spares[which].share != message->value) which++;
        Surface next = which < SPARES ? window->spares[which] : mapSurface(message->value, window->contents.width, window->contents.height, window->contents.scale);
        if (!next.memory) return -X51ErrorNotFound;
        finishDrawing();
        if (which == SPARES) releaseSurface(&window->spares[--which]);       // the oldest
        memmove(window->spares + 1, window->spares, (size_t)which * sizeof next);
        window->spares[0] = window->contents;
        window->contents = next;
    }
    if (message->detail && otherGlass.memory && (!isBare(window) || isWhole(window))) {
        window->isDirect = hasNewPage = 1;
        if (!isWhole(window)) window->owed = (Rectangle){ 0, titleHeight(window), window->width, window->contents.height - MARKS_REACH };
        return 0;
    }
    if (window->isDirect || isOther) { endDirect(window); return 0; }
    return takeContents(window, changed);
}

// MARK: - The order of windows and the focus

static int indexOf(const DeskWindow *window) { int index = 0; while (index < windowCount && windows[index] != window) index++; return index; }

// Moves a window with everything joined to it, which is marked afterwards.
static void shiftGroup(DeskWindow *window, int moveX, int moveY) {
    markGroup(window);
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *moved = windows[index];
        if (!moved->isMarked) continue;
        damageWindow(moved);
        moved->x += moveX;
        moved->y += moveY;
        damageWindow(moved);
    }
}

// A program may take a little less than all, such as a Terminal for whole lines. The desktop has no title to keep clear.
// Where windows begin: under a dock at the top, which would hide their titles.
static int windowsTop(void) {
    int top = 0;
    for (int index = 0; index < windowCount; index++) if (isPanel(windows[index]) && windows[index]->edge == DockAtTop && !systemSettings.dockHides && windows[index]->depth > top) top = windows[index]->depth;
    return top;
}
static int topOn(Rectangle screen) { return screen.x == screens[mainScreen].x ? windowsTop() : 0; }       // the dock is only on one
static int topFor(const DeskWindow *window) { return layerOf(window) == 0 ? windowsTop() : 0; }

static int fillsScreen(const DeskWindow *window) {
    Rectangle screen = screenOf(window);
    int height = fullHeight(window) + topOn(screen);
    return layerOf(window) == 0 && window->x == screen.x && window->y == topOn(screen) && window->width <= screen.width && window->width > screen.width - 40 && height <= screen.height && height > screen.height - 60;
}

#define MENU_CLEARANCE 84           // below the title of a window that fills the screen, and what most have under it

static int mainMenuTop(void) { return focused && fillsScreen(focused) && screenOf(focused).x == screens[mainScreen].x && mainMenuY < windowsTop() + MENU_CLEARANCE ? windowsTop() + MENU_CLEARANCE : mainMenuY; }

static void putMainMenuInPlace(DeskWindow *menu) {
    int top = mainMenuTop();
    if (menu->x != mainMenuX || menu->y != top) shiftGroup(menu, mainMenuX - menu->x, top - menu->y);
}

// After a window may have begun or ceased to fill the screen.
static void clearTitles(void) {
    if (action == ActionDrag) return;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!isMainMenu(window) || window->isHidden || window->phase == PhaseClosing || (window->x == mainMenuX && window->y == mainMenuTop())) continue;
        damageWindow(window);
        putMainMenuInPlace(window);
        damageWindow(window);
    }
    if (actedOn) markGroup(actedOn);
}

static int showsMenus(const Client *client) { return focused && focused->client == client && !client->hidesMenus; }

// Shows the menus of the program that has the focus, unless it hides them, and no others.
static void updateMenus(void) {
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!isMenu(window) || window->phase == PhaseClosing || window->isHidden == !showsMenus(window->client)) continue;
        damageWindow(window);
        window->isHidden = !window->isHidden;
        damageWindow(window);
        if (!window->isHidden && isMainMenu(window)) putMainMenuInPlace(window);
    }
    if (actedOn) markGroup(actedOn);
}

static void focusOn(DeskWindow *window) {
    if (window == focused) return;
    DeskWindow *previous = focused;
    focused = window;
    if (previous) { drawTitle(previous); sendTo(previous, (struct WindowMessage){ .kind = WindowFocusChanged, .value = 0 }); }
    if (window) { drawTitle(window); sendTo(window, (struct WindowMessage){ .kind = WindowFocusChanged, .value = 1 }); }
    updateMenus();
    if (previous && previous->client) tellAbout(previous->client->name);
    if (window && window->client) tellAbout(window->client->name);
}

static DeskWindow *frontWindow(void) {
    for (int index = windowCount - 1; index >= 0; index--) if (windows[index]->phase != PhaseClosing && !windows[index]->isMinimized && !windows[index]->isAway && canHaveFocus(windows[index])) return windows[index];
    return NULL;
}

// Gives the focus to a window that is wanted in front, unless one is there that is above everything: nobody would see where the keys go.
static void focusInFront(DeskWindow *window) {
    DeskWindow *front = frontWindow();
    focusOn(front && isWhole(front) ? front : window);
}

// Its program draws it for that edge.
static void placePanel(DeskWindow *window) {
    damageWindow(window);
    Rectangle screen = screens[mainScreen];
    window->x = screen.x + (window->edge == DockAtRight ? screen.width - window->width : 0);
    window->y = window->edge == DockAtBottom ? screen.height - window->height : 0;
    damageWindow(window);
}

static void beginLeaving(DeskWindow *window) {
    window->phase = systemSettings.hasMovement ? PhaseLeaving : PhaseSteady;
    window->phaseStart = x51Milliseconds();
    damageWindow(window);
    window->isHidden = !systemSettings.hasMovement;
    if (underPointer == window) underPointer = NULL;
}

// Puts the window in the dock, without those joined to it.
static void minimizeWindow(DeskWindow *window) {
    playSound(SoundMinimize);
    unlinkWindow(window);
    window->isMinimized = 1;
    beginLeaving(window);
    if (focused == window) focusOn(frontWindow());
    tellMinimized(window);
}

static void beginOpening(DeskWindow *window) {
    window->phaseStart = x51Milliseconds();
    window->phase = isBare(window) || !systemSettings.hasMovement ? PhaseSteady : PhaseOpening;    // or it makes its own entrance
}

static void bringFromDock(DeskWindow *window) {
    playSound(SoundRestore);
    window->isMinimized = window->isHidden = 0;
    beginOpening(window);
    damageWindow(window);
    joinTouching(window);
    tellMinimized(window);
}

// Whether it is a window, and not the desktop, of a program with this name.
static int isOfProgram(const DeskWindow *window, const char *name) { return window->client && (layerOf(window) == 0 || isWhole(window)) && window->phase != PhaseClosing && strcmp(window->client->name, name) == 0; }

// Takes every window of the programs with this name off the screen, or of all the others, but not
// the desktop. They stay joined to each other. Minimized ones stay in the dock.
static void hidePrograms(const char *name, int hidesOthers) {
    if (!name[0] || action != ActionNone || captured) return;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        const char *program = window->client ? window->client->name : "";
        if (!program[0] || (strcmp(program, name) == 0) == hidesOthers || !isOfProgram(window, program) || window->isMinimized || window->isAway) continue;
        window->isAway = 1;
        beginLeaving(window);
    }
    for (int index = linkCount - 1; index >= 0; index--) if (links[index].first->isAway != links[index].second->isAway) removeLink(index);
    if (focused && focused->isAway) focusOn(frontWindow());
}

static void showProgram(const char *name) {
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!isOfProgram(window, name) || !window->isAway) continue;
        window->isAway = window->isHidden = 0;
        beginOpening(window);
        damageWindow(window);
        joinTouching(window);
    }
}

// Brings the window forward with everything joined to it, itself in front of them all.
// Panels and menus stay above the windows.
static void bringForward(DeskWindow *window) {
    DeskWindow *ordered[WINDOW_LIMIT];
    int count = 0;
    if (window->isMinimized) bringFromDock(window);
    if (window->isAway) showProgram(window->client->name);
    markGroup(window);
    for (int layer = -1; layer <= 3; layer++) {
        for (int index = 0; index < windowCount; index++) if (layerOf(windows[index]) == layer && !windows[index]->isMarked) ordered[count++] = windows[index];
        for (int index = 0; index < windowCount; index++) if (layerOf(windows[index]) == layer && windows[index]->isMarked && windows[index] != window) ordered[count++] = windows[index];
        if (layerOf(window) == layer) ordered[count++] = window;
    }
    for (int index = 0; index < windowCount; index++) {
        if (windows[index] != ordered[index]) damageWindow(ordered[index]);
        windows[index] = ordered[index];
    }
    if (canHaveFocus(window)) focusInFront(window);
}

// MARK: - Carrying

static struct {
    int isActive;
    DeskWindow *source, *over;
    Surface picture;
    void *payload;              // mapped only so that it stays until the next one
    uint32_t payloadShare;
    int hotX, hotY;
} carry;

static void damageCarried(void) { damage((Rectangle){ pointerX - carry.hotX, pointerY - carry.hotY, carry.picture.width, carry.picture.height }); }

static void stopCarrying(void) {
    if (!carry.isActive) return;
    damageCarried();
    carry.isActive = 0;
    sendTo(carry.over, (struct WindowMessage){ .kind = WindowCarriedAway });
    sendTo(carry.source, (struct WindowMessage){ .kind = WindowCarryEnded });
    carry.source = carry.over = NULL;
}

static void beginClosing(DeskWindow *window) {
    if (window->phase == PhaseClosing) return;
    if (carry.over == window) carry.over = NULL;
    if (carry.source == window) stopCarrying();
    unlinkWindow(window);
    if (window->isMinimized) {
        damageWindow(window);
        window->isHidden = 1;
        window->isMinimized = 0;
        tellMinimized(window);
    }
    if (window->isAway) {
        damageWindow(window);
        window->isHidden = 1;
    }
    window->phase = PhaseClosing;
    window->phaseStart = x51Milliseconds() - (systemSettings.hasMovement ? 0 : CLOSING_MILLISECONDS);
    const Client *client = window->client;
    window->client = NULL;
    finishDrawing();
    payOwed(window);
    finishDrawing();
    releaseContents(window);
    if (actedOn == window) { action = ActionNone; actedOn = NULL; }
    if (captured == window) {
        // The button may be held on through a program's other menus.
        captured = NULL;
        for (int index = 0; isMenu(window) && index < windowCount; index++) if (windows[index]->client == client && isMenu(windows[index])) captured = windows[index];
    }
    if (underPointer == window) underPointer = NULL;
    damageWindow(window);
    for (int index = 0; index < lastWindowCount; index++) if (lastWindows[index].window == window) lastWindows[index].window = NULL;
    if (focused != window) return;
    focused = NULL;
    focusOn(frontWindow());
    updateMenus();
}

static void discardWindow(DeskWindow *window) {
    damageWindow(window);
    finishDrawing();
    releaseSurface(&window->frame);
    free(window->argument);
    int index = indexOf(window);
    windowCount--;
    memmove(windows + index, windows + index + 1, (size_t)(windowCount - index) * sizeof windows[0]);
    free(window);
}

static void endClient(Client *client) {
    for (int index = 0; index < windowCount; index++) if (windows[index]->client == client) beginClosing(windows[index]);
    close(client->channel);
    client->channel = -1;
    free(client->argument);
    client->argument = NULL;
    if (lastUsed == client) lastUsed = NULL;
    if (programWatcher == client) {
        programWatcher = NULL;
        if (x51Milliseconds() - dockStart > 3000) startDock();  // unless it cannot even start
    }
    if (strcmp(client->name, DESKTOP_PROGRAM_NAME) == 0 && x51Milliseconds() - desktopStart > 3000) startDesktop();
    tellAbout(client->name);
}

// Brings the windows of every program with this name forward in the order they are in. If
// one has the focus already, the one furthest back comes to the front instead. A program with
// only a desktop is asked for a window. Minimized ones stay in the dock unless there are no others.
// Hidden ones all come back.
static void activateProgram(const char *name) {
    DeskWindow *found[WINDOW_LIMIT];
    int count = 0, wasAway = 0, isInFront = focused && focused->client && strcmp(focused->client->name, name) == 0;
    for (int minimized = 0; minimized < 2 && count == 0; minimized++) for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!isOfProgram(window, name) || window->isMinimized != minimized) continue;
        found[count++] = window;
        wasAway |= window->isAway;
    }
    for (int index = 0; index < windowCount && count == 0; index++) {
        DeskWindow *window = windows[index];
        if (!window->client || !isDesktop(window) || strcmp(window->client->name, name) != 0) continue;
        bringForward(window);
        sendTo(window, (struct WindowMessage){ .kind = WindowReopenWanted });
        return;
    }
    if (isInFront && count > 1 && !found[0]->isMinimized && !wasAway) count = 1;
    for (int index = 0; index < count; index++) bringForward(found[index]);
}

// MARK: - The desktop of the last time
//
// .desktop/Desktop in the user's home has a line for each window that can come back, back to
// front: its program, where it is, how large its contents are, whether it is rolled up (1)
// or minimized (2) or both, and the program's argument, which goes to the end of the line.

#define KEEP_MILLISECONDS 300       // after something has happened; the computer runs on longer than that when it is told to stop
static int keepsDesktopSoon;
static int showsDetecting;           // the notice before the second display gets its own size
static int awaitsOwnSize;            // the second display has a smaller size for its first seconds (holdOwnSize); nothing is kept as it is then
static uint32_t keepTime;
static char *keptDesktop;           // what the file says

static int desktopPath(char path[128], const char *ending) {
    const char *home = getenv("HOME");
    return home && snprintf(path, 128, "%s/.desktop/Desktop%s", home, ending) < 128;
}

static char *describeDesktop(void) {
    size_t capacity = 1, length = 0;
    for (int index = 0; index < windowCount; index++) if (windows[index]->argument) capacity += strlen(windows[index]->argument) + 128;
    char *text = malloc(capacity);
    if (!text) return NULL;
    text[0] = 0;
    for (int index = 0; index < windowCount; index++) {
        const DeskWindow *window = windows[index];
        if (!window->client || !window->argument || !window->client->name[0] || window->client->name[strcspn(window->client->name, " /")] || strchr(window->argument, '\n')) continue;
        length += (size_t)snprintf(text + length, capacity - length, "%s %d %d %d %d %d %s\n", window->client->name, window->x, window->y, window->width, window->contents.height, window->isShaded | window->isMinimized << 1, window->argument);
    }
    return text;
}

// Written beside the old one and moved over it, so that there is always a whole one.
static void keepDesktop(void) {
    char path[128], newPath[128];
    if (action != ActionNone || awaitsOwnSize) { keepTime = x51Milliseconds() + KEEP_MILLISECONDS; return; }     // where it ends counts
    keepsDesktopSoon = 0;
    if (isStillStarting() || !systemSettings.remembersDesktop || !desktopPath(path, "") || !desktopPath(newPath, ".new")) return;
    char *text = describeDesktop();
    if (!text || (keptDesktop && strcmp(text, keptDesktop) == 0)) { free(text); return; }
    int file = open(newPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (file < 0 && errno == ENOENT) { // the first that is kept there
        *strrchr(newPath, '/') = 0;
        mkdir(newPath, 0755);
        desktopPath(newPath, ".new");
        file = open(newPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    }
    size_t length = strlen(text);
    int isWritten = file >= 0 && write(file, text, length) == (ssize_t)length;
    if (file >= 0) close(file);
    if (!isWritten || rename(newPath, path) < 0) fprintf(stderr, "windowserver: the desktop is not kept: %s\n", strerror(errno));
    free(keptDesktop);
    keptDesktop = text;     // failed or not: tried again after the next change
}

// Whether there is a desktop to go back to, which may be one without windows.
static int loadLastWindows(void) {
    char path[128];
    struct X51FileInformation information;
    int file = desktopPath(path, "") && x51FileInformation(path, &information, 1) == 0 ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (file < 0) return 0;
    char *text = malloc((size_t)information.size + 1);
    ssize_t length = text ? read(file, text, (size_t)information.size) : -1;
    close(file);
    lastWindows = calloc(WINDOW_LIMIT, sizeof *lastWindows);
    if (length < 0 || !lastWindows) { free(text); return 0; }
    text[length] = 0;
    for (char *line = text, *end; lastWindowCount < WINDOW_LIMIT && (end = strchr(line, '\n')); line = end + 1) {
        LastWindow *last = &lastWindows[lastWindowCount];
        int *const numbers[] = { &last->x, &last->y, &last->width, &last->height, &last->isShaded };
        *end = 0;
        size_t nameLength = strcspn(line, " ");
        if (nameLength == 0 || nameLength >= sizeof last->name || memchr(line, '/', nameLength)) continue;
        snprintf(last->name, sizeof last->name, "%.*s", (int)nameLength, line);
        char *rest = line + nameLength;
        for (int index = 0; index < 5; index++) *numbers[index] = (int)strtol(rest, &rest, 10);
        if (*rest != ' ' || !(last->argument = strdup(rest + 1))) continue;
        last->isMinimized = last->isShaded >> 1 & 1;
        last->isShaded &= 1;
        lastWindowCount++;
    }
    free(text);
    return 1;
}

// The one that this new window was, if any.
static LastWindow *findLastWindow(const DeskWindow *window) {
    for (int index = 0; isComingBack && window->argument && index < lastWindowCount; index++) {
        LastWindow *last = &lastWindows[index];
        if (!last->isBack && strcmp(last->name, window->client->name) == 0 && strcmp(last->argument, window->argument) == 0) return last;
    }
    return NULL;
}

static void askForSize(DeskWindow *window);

// Gives a window that has just opened its old size, and shows it once it has that.
static void bringBack(DeskWindow *window, LastWindow *last) {
    last->isBack = 1;
    last->window = window;
    window->askedWidth = window->width;
    window->askedHeight = window->contents.height;
    window->wantedWidth = window->style & WindowStyleResizable ? limited(last->width, WINDOW_SMALLEST, WINDOW_LARGEST) : window->askedWidth;
    window->wantedHeight = window->style & WindowStyleResizable ? limited(last->height, WINDOW_SMALLEST, WINDOW_LARGEST) : window->askedHeight;
    askForSize(window);
    window->isHidden = window->awaitsSize || window->isMinimized;
    if (!window->isHidden) joinTouching(window);
}

// All are there that can be: in the order they were in, whichever came first. Joined ones
// need not have been next to each other in it.
static void finishComingBack(void) {
    DeskWindow *front = NULL;
    isComingBack = 0;
    for (int index = 0; index < lastWindowCount; index++) {
        DeskWindow *window = lastWindows[index].window;
        free(lastWindows[index].argument);
        if (!window) continue;
        if (!window->isMinimized && !window->isAway) front = window;
        for (int place = indexOf(window); place + 1 < windowCount && layerOf(windows[place + 1]) <= layerOf(window); place++) {
            windows[place] = windows[place + 1];
            windows[place + 1] = window;
        }
        damageWindow(window);
    }
    if (front) focusInFront(front);
    free(lastWindows);
    lastWindows = NULL;
    lastWindowCount = 0;
    keepsDesktopSoon = 1;
    keepTime = x51Milliseconds() + KEEP_MILLISECONDS;
}

// MARK: - Snapping

typedef struct { int distance; } Pull;      // the shortest move to a line worth snapping to
enum { EdgeStart = 1, EdgeEnd = 2 };        // which edges of a frame can move: left or top, right or bottom

static void consider(Pull *pull, int distance) { if (abs(distance) < abs(pull->distance)) pull->distance = distance; }

// How far to move the edges of `moving` along one axis so that they meet an edge of `fixed`:
// always when the frames would stand side by side, and also in line with it when they are
// one above the other.
static void considerEdges(Pull *pull, int start, int length, int fixedStart, int fixedLength, int isBeside, int isAcross, int edges) {
    if (isBeside) {
        if (edges & EdgeStart) consider(pull, fixedStart + fixedLength - start);
        if (edges & EdgeEnd) consider(pull, fixedStart - (start + length));
    }
    if (isAcross) {
        if (edges & EdgeStart) consider(pull, fixedStart - start);
        if (edges & EdgeEnd) consider(pull, fixedStart + fixedLength - (start + length));
    }
}

static int isNear(int distance) { return abs(distance) <= systemSettings.snapReach; }

// The move that snaps `frame` to the other windows and the edges of the screen, in both
// directions at once.
static void considerSnaps(Rectangle frame, int edgesAcross, int edgesDown, Pull *horizontal, Pull *vertical) {
    for (int number = 0; number < screenCount; number++) considerEdges(horizontal, frame.x, frame.width, screens[number].x, screens[number].width, 0, 1, edgesAcross);
    for (int number = 0; number < screenCount; number++) if (overlap(frame.x, frame.width, screens[number].x, screens[number].width) > 0) considerEdges(vertical, frame.y, frame.height, topFor(actedOn), screens[number].height - topFor(actedOn), 0, 1, edgesDown);
    for (int index = 0; index < windowCount; index++) {
        const DeskWindow *other = windows[index];
        // A window does not mind where the menus are, which come and go, or the dock.
        if (other->isMarked || !isPresent(other) || isBare(other) || (isMenu(other) && !isMenu(actedOn))) continue;
        int rows = overlap(frame.y, frame.height, other->y, other->height), columns = overlap(frame.x, frame.width, other->x, other->width);
        int besideRows = rows >= -systemSettings.snapReach, besideColumns = columns >= -systemSettings.snapReach;
        int stacked = besideColumns && (isNear(other->y + other->height - frame.y) || isNear(other->y - frame.y - frame.height));
        int abreast = besideRows && (isNear(other->x + other->width - frame.x) || isNear(other->x - frame.x - frame.width));
        considerEdges(horizontal, frame.x, frame.width, other->x, other->width, besideRows, stacked, edgesAcross);
        considerEdges(vertical, frame.y, frame.height, other->y, other->height, besideColumns, abreast, edgesDown);
    }
}

static int distanceOf(Pull pull) { return isNear(pull.distance) ? pull.distance : 0; }

// MARK: - Moving and resizing

static void moveGroupTo(int x, int y) {
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!window->isMarked) continue;
        damageWindow(window);
        window->x = x + window->dragX;
        window->y = y + window->dragY;
        damageWindow(window);
    }
}

static int partsWhenMoved;      // taken out of its group, but still where it was

static void beginDrag(DeskWindow *window, int isAlone) {
    partsWhenMoved = isAlone && isLinked(window);
    if (isAlone) unlinkWindow(window);
    markGroup(window);
    action = ActionDrag;
    actedOn = window;
    grabX = pointerX - window->x;
    grabY = pointerY - window->y;
    snapX = snapY = 0;
    for (int index = 0; index < windowCount; index++) {
        windows[index]->dragX = windows[index]->x - window->x;
        windows[index]->dragY = windows[index]->y - window->y;
    }
    drawTitle(window);
}

static void tearOff(DeskWindow *window) {
    unlinkWindow(window);
    window->style &= ~(unsigned)(WindowStyleAttached | WindowStyleStays);
    markGroup(window);
    drawTitle(window);
    sendTo(window, (struct WindowMessage){ .kind = WindowTornOff });
}

static void continueDrag(void) {
    if (abs(pointerX - titlePress.x) > DOUBLE_CLICK_REACH || abs(pointerY - titlePress.y) > DOUBLE_CLICK_REACH) titlePress.serial = 0;
    if (actedOn->style & WindowStyleAttached) {
        if (abs(pointerX - grabX - actedOn->x) < 5 && abs(pointerY - grabY - actedOn->y) < 5) return;
        tearOff(actedOn);
    }
    // A title always stays within reach.
    int x = limited(pointerX - grabX, 60 - actedOn->width, glass.width - 60), y = limited(pointerY - grabY, topFor(actedOn), bottomAt(pointerX) - TITLE_HEIGHT);
    Pull horizontal = { systemSettings.snapReach + 1 }, vertical = { systemSettings.snapReach + 1 };
    for (int index = 0; index < windowCount; index++) {
        const DeskWindow *window = windows[index];
        if (window->isMarked) considerSnaps((Rectangle){ x + window->dragX, y + window->dragY, window->width, window->height }, EdgeStart | EdgeEnd, EdgeStart | EdgeEnd, &horizontal, &vertical);
    }
    int newSnapX = distanceOf(horizontal), newSnapY = distanceOf(vertical);
    if (y + newSnapY < topFor(actedOn)) newSnapY = topFor(actedOn) - y;
    // Going into a snap and out of one is a short glide rather than a jump.
    int changeX = snapX - newSnapX, changeY = snapY - newSnapY;
    int jumpsX = (snapX == 0) != (newSnapX == 0), jumpsY = (snapY == 0) != (newSnapY == 0);
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!window->isMarked) continue;
        damageWindow(window);
        if (jumpsX && systemSettings.hasMovement) window->lagX += changeX;
        if (jumpsY && systemSettings.hasMovement) window->lagY += changeY;
    }
    snapX = newSnapX;
    snapY = newSnapY;
    if (partsWhenMoved && (x + snapX != actedOn->x || y + snapY != actedOn->y)) { partsWhenMoved = 0; playSound(SoundUnlink); }
    moveGroupTo(x + snapX, y + snapY);
}

static void finishDrag(void) {
    DeskWindow *window = actedOn;
    action = ActionNone;
    actedOn = NULL;
    markGroup(window);
    DeskWindow *moved[WINDOW_LIMIT];
    int count = 0, hasJoined = 0;
    for (int index = 0; index < windowCount; index++) if (windows[index]->isMarked) moved[count++] = windows[index];
    for (int index = 0; index < count; index++) hasJoined |= joinTouching(moved[index]);
    if (hasJoined && !partsWhenMoved) playSound(SoundLink);
    for (int index = 0; index < count; index++) {
        if (isMenu(moved[index])) sendTo(moved[index], (struct WindowMessage){ .kind = WindowMoved, .x = moved[index]->x, .y = moved[index]->y });
    }
    if (isMainMenu(window) && (mainMenuX != window->x || mainMenuTop() != window->y)) {
        char place[32];
        mainMenuX = window->x;
        mainMenuY = window->y;
        snprintf(place, sizeof place, "%d %d", mainMenuX - screens[mainScreen].x, mainMenuY);
        saveSetting("windowserver", "mainMenu", place);
    }
    drawTitle(window);
    clearTitles();
}

static void askForSize(DeskWindow *window) {
    if (window->awaitsSize || (window->wantedWidth == window->askedWidth && window->wantedHeight == window->askedHeight)) return;
    if (!sendTo(window, (struct WindowMessage){ .kind = WindowSizeWanted, .width = window->wantedWidth, .height = window->wantedHeight })) return;
    window->askedWidth = window->wantedWidth;
    window->askedHeight = window->wantedHeight;
    window->awaitsSize = 1;
}

static void continueResize(void) {
    DeskWindow *window = actedOn;
    int left = window->x, right = pointerX + grabX, height = pointerY + grabY - window->y;
    if (window->keepsRight) {
        left = limited(pointerX - grabX, -WINDOW_LARGEST, glass.width - 60);    // the title stays within reach
        right = window->x + window->width;
    }
    Pull horizontal = { systemSettings.snapReach + 1 }, vertical = { systemSettings.snapReach + 1 };
    for (int index = 0; index < windowCount; index++) windows[index]->isMarked = windows[index] == window;
    considerSnaps((Rectangle){ left, window->y, right - left, height }, window->keepsRight ? EdgeStart : EdgeEnd, EdgeEnd, &horizontal, &vertical);
    window->wantedWidth = limited(right - left + (window->keepsRight ? -distanceOf(horizontal) : distanceOf(horizontal)), 160, WINDOW_LARGEST);
    window->wantedHeight = limited(height + distanceOf(vertical) - titleHeight(window), WINDOW_SMALLEST, WINDOW_LARGEST);
    askForSize(window);
}

// Parts the window from its neighbours, with a small hop away from them.
static void detachWindow(DeskWindow *window) {
    int pushX = 0, pushY = 0;
    for (int index = 0; index < linkCount; index++) {
        if (links[index].first != window && links[index].second != window) continue;
        const DeskWindow *other = links[index].first == window ? links[index].second : links[index].first;
        if (window->x + window->width == other->x) pushX--; else if (other->x + other->width == window->x) pushX++;
        if (window->y + window->height == other->y) pushY--; else if (other->y + other->height == window->y) pushY++;
    }
    unlinkWindow(window);
    playSound(SoundUnlink);
    if (!pushX && !pushY) pushX = pushY = 1;    // hemmed in on opposite sides
    int newX = limited(window->x + (pushX > 0) * 24 - (pushX < 0) * 24, 60 - window->width, glass.width - 60);
    int newY = limited(window->y + (pushY > 0) * 24 - (pushY < 0) * 24, topFor(window), bottomAt(newX + window->width / 2) - TITLE_HEIGHT);
    damageWindow(window);
    if (systemSettings.hasMovement) {
        window->lagX += window->x - newX;
        window->lagY += window->y - newY;
    }
    window->x = newX;
    window->y = newY;
    damageWindow(window);
}

// MARK: - Rolling up

// Rolls the window up into its title, or down again. The program is not told: it goes on
// drawing, and what it has drawn is there when the window comes down.
static void toggleShade(DeskWindow *window) {
    int heightBefore = shownHeight(window);
    window->isShaded = !window->isShaded;
    playSound(window->isShaded ? SoundRollUp : SoundRollDown);
    damageWindow(window);
    window->height = window->isShaded ? titleHeight(window) : fullHeight(window);
    window->lagHeight = systemSettings.hasMovement ? heightBefore - window->height : 0;
    damageWindow(window);
    if (!window->isShaded) { joinTouching(window); return; }
    for (int index = 0; index < windowCount; index++) { // a menu open from one of its items would hang from nothing
        DeskWindow *other = windows[index];
        if (other->style & WindowStyleAttached && other->serial > window->serial && areLinked(window, other)) sendTo(other, (struct WindowMessage){ .kind = WindowCloseWanted });
    }
    dropBrokenLinks();
}

static void reachAim(DeskWindow *window) {
    if (!window->hasAim || window->awaitsSize) return;
    window->hasAim = 0;
    damageWindow(window);
    window->x = window->aimX;
    window->y = window->aimY;
    damageWindow(window);
    dropBrokenLinks();
}

// Makes the window as large as the screen, or puts it back to where it was before that.
static void toggleFill(DeskWindow *window) {
    Rectangle screen = screenOf(window), aim = { screen.x, topOn(screen), screen.width, screen.height - topOn(screen) };
    if (window->isShaded) toggleShade(window);
    if (fillsScreen(window)) {
        aim = window->unfilled;
        if (isEmpty(aim)) aim = (Rectangle){ screen.x + screen.width / 6, screen.height / 6, screen.width * 2 / 3, screen.height * 2 / 3 };
    } else window->unfilled = frameOf(window);
    if (!window->awaitsSize) { window->askedWidth = window->width; window->askedHeight = window->contents.height; }
    window->wantedWidth = limited(aim.width, WINDOW_SMALLEST, WINDOW_LARGEST);
    window->wantedHeight = limited(aim.height - titleHeight(window), WINDOW_SMALLEST, WINDOW_LARGEST);
    window->hasAim = 1;
    window->aimX = aim.x;
    window->aimY = aim.y;
    window->keepsRight = 0;
    unlinkWindow(window);
    askForSize(window);
    reachAim(window);       // if it has that size already
    clearTitles();
}

// Ordinary windows use the same whole-screen layer as programs that manage it themselves.
static void toggleWhole(DeskWindow *window) {
    Rectangle aim = screenOf(window);
    damageWindow(window);
    if (isWhole(window)) {
        aim = window->beforeWhole;
        window->beforeWhole = (Rectangle){ 0, 0, 0, 0 };
        window->style &= ~WindowStyleWhole;
    } else {
        if (window->isShaded) toggleShade(window);
        window->beforeWhole = frameOf(window);
        window->style |= WindowStyleWhole;
    }
    window->lagX = window->lagY = window->lagHeight = 0;
    window->keepsRight = 0;
    unlinkWindow(window);
    int status = adoptContents(window, window->contents.share, window->contents.width, window->contents.height | window->contents.scale << 16);
    if (status < 0) { endClient(window->client); return; }
    window->wantedWidth = aim.width;
    window->wantedHeight = aim.height - titleHeight(window);
    window->askedWidth = window->askedHeight = -1;
    window->hasAim = 1;
    window->aimX = aim.x;
    window->aimY = aim.y;
    askForSize(window);
    reachAim(window);
    bringForward(window);
    clearTitles();
}

// Notes a press on the title; whether it is the second of a double click.
static int completesDoubleClick(const DeskWindow *window) {
    uint32_t now = x51Milliseconds();
    int isSecond = titlePress.serial == window->serial && now - titlePress.time <= DOUBLE_CLICK_MILLISECONDS
        && abs(pointerX - titlePress.x) <= DOUBLE_CLICK_REACH && abs(pointerY - titlePress.y) <= DOUBLE_CLICK_REACH;
    titlePress.serial = isSecond ? 0 : window->serial;
    titlePress.time = now;
    titlePress.x = pointerX;
    titlePress.y = pointerY;
    return isSecond;
}

// MARK: - The pointer and the keyboard

static int isInside(const DeskWindow *window, int x, int y) { return x >= window->x && x < window->x + window->width && y >= window->y && y < window->y + window->height; }

static int isSolidAt(const DeskWindow *window, int x, int y) {
    int scale = window->contents.scale, right = window->x + window->width - x, down = window->y + window->height - y;
    if (!isPanel(window)) return 1;
    int fromEdge = window->edge == DockAtBottom ? down : window->edge == DockAtRight ? right : window->edge == DockAtTop ? window->height + 1 - down : window->width + 1 - right;
    uint32_t alpha = bigEndian(((const uint32_t *)window->contents.memory)[((y - window->y) * scale * window->width + x - window->x) * scale]) >> 24;
    if (!isEmpty(intersection(window->kept, (Rectangle){ x - window->x, y - window->y, 1, 1 }))) return 1;
    // A dock that hides comes back from the screen's edge, all of it unless it said which part, and stays while the pointer is just under it.
    if (systemSettings.dockHides && fromEdge <= 10) return alpha || (fromEdge <= 2 && isEmpty(window->kept));
    return alpha >= WINDOW_SOLID;
}

static DeskWindow *windowAt(int x, int y) {
    for (int index = windowCount - 1; index >= 0; index--) if (isPresent(windows[index]) && isInside(windows[index], x, y) && isSolidAt(windows[index], x, y)) return windows[index];
    return NULL;
}

static void sendPointer(DeskWindow *window, enum WindowMessageKind kind, uint32_t button) {
    sendTo(window, (struct WindowMessage){ .kind = kind, .value = button, .x = pointerX - window->x, .y = pointerY - window->y - titleHeight(window) });
}

static void pointAt(DeskWindow *window) {
    if (window == underPointer) return;
    sendTo(underPointer, (struct WindowMessage){ .kind = WindowPointerLeft });
    underPointer = window;
}

// The menu of the same program under the pointer: a held button passes from one to another.
static DeskWindow *menuUnderPointer(const DeskWindow *menu) {
    DeskWindow *window = windowAt(pointerX, pointerY);
    return window && isMenu(window) && window->client == menu->client && pointerY >= window->y + titleHeight(window) ? window : NULL;
}

static void sendCarried(DeskWindow *window, enum WindowMessageKind kind) {
    sendTo(window, (struct WindowMessage){ .kind = kind, .value = carry.payloadShare, .x = pointerX - window->x, .y = pointerY - window->y - titleHeight(window) });
}

static void followCarry(void) {
    damageCarried();
    DeskWindow *window = windowAt(pointerX, pointerY);
    if (window != carry.over) sendTo(carry.over, (struct WindowMessage){ .kind = WindowCarriedAway });
    carry.over = window;
    if (window) sendCarried(window, WindowCarriedOver);
}

static int beginCarrying(DeskWindow *window, const struct WindowMessage *message) {
    if (captured != window || isMenu(window) || carry.isActive) { // the button was let go before this came
        sendTo(window, (struct WindowMessage){ .kind = WindowCarryEnded });
        return 0;
    }
    int height = message->height & 0xFFFF, scale = message->height >> 16;
    if (message->width < 1 || height < 1 || message->width > WINDOW_LARGEST || height > WINDOW_LARGEST || scale < 1 || scale > 2) return -X51ErrorInvalid;
    finishDrawing();
    releaseSurface(&carry.picture);
    if (carry.payload) x51UnmapShare(carry.payload);
    carry.picture = mapSurface(message->value, message->width, height, scale);
    carry.payload = x51MapShare(message->detail);
    carry.payloadShare = message->detail;
    if (!carry.picture.memory || !carry.payload) return -X51ErrorInvalid;
    // Drawn nowhere, which still finds out whether the share is as large as it should be.
    setClip((Rectangle){ 0, 0, 0, 0 });
    placeSurface(X51DrawBlend, &carry.picture, &glass, 0, 0);
    clearClip();
    int status = finishDrawing();
    if (status < 0) return status;
    carry.hotX = message->x;
    carry.hotY = message->y;
    carry.source = window;
    carry.isActive = 1;
    followCarry();
    return 0;
}

static void movePointer(uint32_t position) { // in pixels
    if (carry.isActive) damageCarried();
    pointerX = (int)(position >> 16) / glass.scale;
    pointerY = (int)(position & 0xFFFF) / glass.scale;
    x51ControlDisplay(X51DisplayMovePointer, position);
    if (carry.isActive) { followCarry(); return; }
    if (action == ActionDrag) { continueDrag(); return; }
    if (action == ActionResize) { continueResize(); return; }
    if (action != ActionNone) return;
    if (captured && !isMenu(captured)) { sendPointer(captured, WindowPointerMoved, 0); return; }
    if (captured) {
        DeskWindow *menu = menuUnderPointer(captured);
        pointAt(menu);
        if (menu) sendPointer(menu, WindowPointerMoved, 0);
        return;
    }
    DeskWindow *window = windowAt(pointerX, pointerY);
    if (window && pointerY < window->y + titleHeight(window)) window = NULL;
    pointAt(window);
    if (window) sendPointer(window, WindowPointerMoved, 0);
}

static int isOver(int centerX, const DeskWindow *window) { return abs(pointerX - window->x - centerX) <= 13 && pointerY < window->y + titleHeight(window); }

static void pressButton(uint32_t button) {
    DeskWindow *window = windowAt(pointerX, pointerY);
    if (action != ActionNone || captured) return;
    if (!window || !isMenu(window)) { // menus left open go away when something else is clicked
        for (int index = 0; index < windowCount; index++) if (windows[index]->style & WindowStyleAttached) sendTo(windows[index], (struct WindowMessage){ .kind = WindowCloseWanted });
    }
    for (int index = 0; index < windowCount; index++) if (isPanel(windows[index]) && windows[index] != window) sendTo(windows[index], (struct WindowMessage){ .kind = WindowCloseWanted });
    if (!window) return;
    bringForward(window);
    noteUse(window);
    actionButton = button;
    int fromLeft = pointerX - window->x, fromRight = window->x + window->width - pointerX, fromBottom = window->y + window->height - pointerY;
    if (pointerY < window->y + titleHeight(window)) {
        if (button == 0 && isOver(closeCenter(window), window) && !(window->style & WindowStyleStays)) { action = ActionClose; actedOn = window; drawTitle(window); }
        else if (button == 0 && hasFill(window) && isOver(FILL_CENTER, window)) { action = ActionFill; actedOn = window; drawTitle(window); }
        else if (button == 0 && hasMinimize(window) && isOver(minimizeCenter(window), window)) { action = ActionMinimize; actedOn = window; drawTitle(window); }
        else if (button == 0 && !isMenu(window) && isLinked(window) && isOver(detachCenter(window), window)) { action = ActionDetach; actedOn = window; }
        else if (button == 0 && completesDoubleClick(window)) toggleShade(window);
        else if (window->style & WindowStyleAttached) beginDrag(window, 0);     // torn off once it has moved a little
        else beginDrag(window, button != 0 || (isMenu(window) && !isMainMenu(window))); // the other button takes the window out of its group
    } else if (button == 0 && !isBare(window) && window->style & WindowStyleResizable && (fromLeft < GRIP_SIZE || fromRight <= GRIP_SIZE) && fromBottom <= GRIP_SIZE) {
        action = ActionResize;
        actedOn = window;
        window->keepsRight = fromRight > GRIP_SIZE;
        grabX = window->keepsRight ? fromLeft : fromRight;
        grabY = fromBottom;
        window->askedWidth = window->wantedWidth = window->width;
        window->askedHeight = window->wantedHeight = window->height - titleHeight(window);
    } else {
        captured = window;
        sendPointer(window, WindowButtonDown, button);
    }
}

static void releaseButton(uint32_t button, uint32_t modifiers) {
    if (button != actionButton) return;
    if (carry.isActive) {
        DeskWindow *target = carry.over;
        carry.over = captured = NULL;
        if (target && layerOf(target) == 0) bringForward(target);  // what comes next is done there
        if (target) sendCarried(target, WindowDropped);
        stopCarrying();
        return;
    }
    if (captured) {
        DeskWindow *menu = isMenu(captured) ? menuUnderPointer(captured) : NULL;
        sendPointer(menu ? menu : captured, WindowButtonUp, button);
        captured = NULL;
        return;
    }
    DeskWindow *window = actedOn;
    Action finished = action;
    if (finished == ActionNone) return;
    if (finished == ActionDrag) { finishDrag(); return; }
    action = ActionNone;
    actedOn = NULL;
    if (finished == ActionClose) {
        drawTitle(window);
        if (isInside(window, pointerX, pointerY) && isOver(closeCenter(window), window)) sendTo(window, (struct WindowMessage){ .kind = WindowCloseWanted });
    } else if (finished == ActionFill) {
        drawTitle(window);
        if (isInside(window, pointerX, pointerY) && isOver(FILL_CENTER, window)) {
            if (modifiers & X51_MODIFIER_OPTION) toggleFill(window);
            else if (window->style & WindowStyleFillsItself) sendTo(window, (struct WindowMessage){ .kind = WindowFillWanted });
            else toggleWhole(window);
        }
    } else if (finished == ActionMinimize) {
        drawTitle(window);
        if (isInside(window, pointerX, pointerY) && isOver(minimizeCenter(window), window)) minimizeWindow(window);
    } else if (finished == ActionDetach) {
        if (isInside(window, pointerX, pointerY) && isOver(detachCenter(window), window)) detachWindow(window);
    } else {
        if (!window->awaitsSize) window->keepsRight = 0;    // otherwise once the last size has come
        if (joinTouching(window)) playSound(SoundLink);
    }
}

// Command-Escape: takes the menus of the program in front off the screen, those torn off too, or
// brings them back. Their keys work all the same.
static void toggleMenus(void) {
    if (!focused || !focused->client || isWhole(focused) || action != ActionNone || captured) return;
    Client *client = focused->client;
    client->hidesMenus = !client->hidesMenus;
    for (int index = 0; client->hidesMenus && index < windowCount; index++) {
        if (windows[index]->client == client && windows[index]->style & WindowStyleAttached) sendTo(windows[index], (struct WindowMessage){ .kind = WindowCloseWanted });
    }
    updateMenus();
    if (underPointer && underPointer->isHidden) pointAt(NULL);
}

static int isBrightnessKey(uint32_t key) { return key == X51_KEY_DARKER || key == X51_KEY_BRIGHTER; }
static void tellEveryone(const struct WindowMessage *message);
static void stepBrightness(int step) {
    int brightness = systemSettings.brightness + step;
    if (x51ControlDisplay(X51DisplayHasSecond, 0) <= 0) return;
    brightness = brightness < 0 ? 0 : brightness > 100 ? 100 : brightness;
    if (brightness == systemSettings.brightness || x51ControlDisplay(X51DisplaySetBrightness, (uintptr_t)brightness) < 0) return;
    keepBrightness(brightness);
    tellEveryone(&(struct WindowMessage){ .kind = WindowSettingsChanged });
}

// Two that follow each other become one, the second: there is one picture for both. Whether they did.
static int joinScrolls(const struct X51InputEvent *event, struct X51InputEvent *next) {
    int points = (int16_t)event->code + (int16_t)next->code;
    if (event->kind != X51InputScrolled || next->kind != X51InputScrolled || !event->code != !next->code || points != (int16_t)points || (event->code && !points)) return 0;
    next->code = (uint32_t)points & 0xFFFF;
    next->value += event->value;
    return 1;
}

static int monitorsHaveChanged;

static void handleInput(const struct X51InputEvent *event) {
    static int menuKeyIsHeld;       // a key held down comes again and again
    switch (event->kind) {
    case X51InputKeyDown:
        if (isBrightnessKey(event->code)) { stepBrightness(event->code == X51_KEY_BRIGHTER ? BRIGHTNESS_STEP : -BRIGHTNESS_STEP); break; }
        noteUse(focused);
        if (event->code == 0x29 && (event->value & ~(uint32_t)X51_MODIFIER_CAPS_LOCK) == X51_MODIFIER_COMMAND) {
            if (!menuKeyIsHeld) toggleMenus();
            menuKeyIsHeld = 1;
        } else if (event->code == 0x29 && focused && !isEmpty(focused->beforeWhole)) toggleWhole(focused);
        else sendTo(focused, (struct WindowMessage){ .kind = WindowKeyDown, .value = event->code, .detail = event->value });
        break;
    case X51InputKeyUp:
        if (isBrightnessKey(event->code)) break;
        if (event->code == 0x29 && menuKeyIsHeld) { menuKeyIsHeld = 0; break; }
        sendTo(focused, (struct WindowMessage){ .kind = WindowKeyUp, .value = event->code });
        break;
    case X51InputPointerMoved: movePointer(event->value); break;
    case X51InputButtonDown: movePointer(event->value); pressButton(event->code & 255); break;
    case X51InputButtonUp: movePointer(event->value); releaseButton(event->code & 255, event->code >> 8); break;
    case X51InputScrolled: {
        DeskWindow *window = windowAt(pointerX, pointerY);
        noteUse(window);
        sendTo(window, (struct WindowMessage){ .kind = WindowScrolled, .value = event->value, .detail = (uint32_t)(int32_t)(int16_t)event->code });
        break;
    }
    case X51InputMonitorsChanged: monitorsHaveChanged = 1; break;
    default: break;
    }
}

static void requestDisplay(int display, int width, int height, int scale, uint32_t trialMilliseconds);
static void answerDisplay(const Client *client);

static void tellEveryone(const struct WindowMessage *message) {
    for (int index = 0; index < CLIENT_LIMIT; index++) {
        if (clients[index].channel >= 0 && (clients[index].name[0] || &clients[index] == programWatcher)) write(clients[index].channel, message, sizeof *message);
    }
}

static void prepareBackdrop(void) {
    drawBackdrop(&backdrop, systemSettings.backdrop);
    damage((Rectangle){ 0, 0, glass.width, glass.height });
}

// MARK: - What programs ask for

static DeskWindow *findWindow(const Client *client, uint32_t number) {
    for (int index = 0; index < windowCount; index++) if (windows[index]->client == client && windows[index]->number == number) return windows[index];
    return NULL;
}

static void placeMenu(DeskWindow *menu, DeskWindow *hangsFrom, int distanceDown) {
    if (hangsFrom) {
        menu->x = hangsFrom->x + hangsFrom->width;
        Rectangle screen = screenOf(hangsFrom);
        if (menu->x + menu->width > screen.x + screen.width && hangsFrom->x >= screen.x + menu->width) menu->x = hangsFrom->x - menu->width;
        menu->y = limited(hangsFrom->y + distanceDown, 0, screen.height - menu->height);
        if (linkCount < LINK_LIMIT) links[linkCount++] = (Link){ menu, hangsFrom };
    } else if (isMainMenu(menu)) {
        menu->x = mainMenuX;
        menu->y = mainMenuTop();
    }
    menu->isHidden = !showsMenus(menu->client);
}

static int openWindowFor(Client *client, const struct WindowMessage *message) {
    DeskWindow *hangsFrom = message->detail & WindowStyleAttached ? findWindow(client, message->detail >> 16) : NULL;
    if (message->detail & WindowStyleAttached && !(hangsFrom && isMenu(hangsFrom) && message->detail & WindowStyleMenu)) return -X51ErrorInvalid;
    static int cascade;
    DeskWindow *window = windowCount < WINDOW_LIMIT ? calloc(1, sizeof *window) : NULL;
    if (!window) return -X51ErrorOutOfMemory;
    window->client = client;
    window->number = message->window;
    window->serial = nextSerial++;
    window->style = message->detail & 0xFFFF;
    strlcpy(window->title, message->text, sizeof window->title);
    if (window->style & WindowStyleRemembered) { window->argument = client->argument; client->argument = NULL; }
    LastWindow *last = findLastWindow(window);
    window->isShaded = last && last->isShaded;
    window->isMinimized = last && last->isMinimized;
    beginOpening(window);
    int status = adoptContents(window, message->value, message->width, message->height);
    if (status < 0) {
        releaseContents(window);
        releaseSurface(&window->frame);
        free(window->argument);
        free(window);
        return status;
    }
    Rectangle screen = screens[mainScreen];     // programs only know of that
    window->x = last ? last->x : message->x == WINDOW_ANYWHERE ? message->x : screen.x + message->x;
    window->y = last ? last->y : message->y;
    window->edge = systemSettings.dockEdge;
    if (isWhole(window)) { window->x = screen.x; window->y = 0; }
    else if (window->x == WINDOW_ANYWHERE || window->y == WINDOW_ANYWHERE) {
        window->x = screen.x + 140 + cascade % 8 * 36;
        window->y = 40 + cascade % 8 * 34;
        cascade += layerOf(window) == 0;
    }
    if (isMenu(window)) placeMenu(window, hangsFrom, message->y);
    window->x = limited(window->x, 60 - window->width, glass.width - 60);
    window->y = limited(window->y, topFor(window), bottomAt(window->x + window->width / 2) - TITLE_HEIGHT);
    if (layerOf(window) == 0 && !last) { // whole if there is room
        if (window->x + window->width > screen.x + screen.width) window->x = limited(screen.x + screen.width - window->width, screen.x, window->x);
        if (window->y + window->height > screen.height) window->y = limited(screen.height - window->height, topFor(window), window->y);
    }
    int position = windowCount++;
    for (; position > 0 && layerOf(windows[position - 1]) > layerOf(window); position--) windows[position] = windows[position - 1];
    windows[position] = window;
    if (last && awaitsOwnSize) {
        window->hasFrameBefore = 1;
        window->frameBefore = (Rectangle){ last->x, last->y, last->width, last->height + titleHeight(window) };
        window->frameAfter = frameOf(window);
    }
    if (last) bringBack(window, last);
    if (window->isMinimized) tellMinimized(window);
    damageWindow(window);
    if (isWhole(window) || (layerOf(window) == 0 && !window->isMinimized && action == ActionNone && !captured)) focusInFront(window);
    // One program may open several; the next is started after the one that was waited for.
    if (layerOf(window) <= 0 && (!isComingBack || nextLastWindow == 0 || lastWindows[nextLastWindow - 1].isBack)) startNextProgram();
    return 0;
}

static void listWindows(const Client *client, int wantsMenus) {
    struct WindowMessage answer = { .kind = WindowListed };
    for (int index = 0; index < windowCount; index++) {
        const DeskWindow *window = windows[index];
        if (!isPresent(window) || (isBare(window) && !isWhole(window)) || isMenu(window) != wantsMenus) continue;
        markGroup(windows[index]);
        answer.window = answer.value = window->serial;
        for (int other = 0; other < windowCount; other++) if (windows[other]->isMarked && windows[other]->serial < answer.value) answer.value = windows[other]->serial;
        answer.detail = window == focused;
        answer.x = window->x; answer.y = window->y; answer.width = window->width; answer.height = window->height;
        memcpy(answer.text, window->title, sizeof answer.text);
        write(client->channel, &answer, sizeof answer);
    }
    if (actedOn) markGroup(actedOn);
    write(client->channel, &(struct WindowMessage){ .kind = WindowListed }, sizeof answer);
}

// Puts an argument together from its parts, which come one right after another.
static int takeArgument(Client *client, DeskWindow *window, const struct WindowMessage *message) {
    size_t before = client->argument && message->value ? strlen(client->argument) : 0, part = strlen(message->text);
    if (message->detail >= X51_LONGEST_PATH + 2 || message->value != before || before + part > message->detail) return -X51ErrorInvalid;
    char *longer = realloc(client->argument, message->detail + 1);
    if (!longer) return -X51ErrorOutOfMemory;
    client->argument = longer;
    memcpy(longer + before, message->text, part + 1);
    if (!window || before + part < message->detail) return 0;
    free(window->argument);
    window->argument = longer;
    client->argument = NULL;
    return 0;
}

// 0, or an error: the program does not keep to the protocol.
// The dock is elsewhere or of another size: windows that filled the screen do so again, and no title stays under it.
static void clearDock(int topBefore, const uint8_t *hadFilled) {
    int top = windowsTop();
    if (top == topBefore) return;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (layerOf(window) != 0 || window->phase == PhaseClosing) continue;
        if (hadFilled[index]) {
            Rectangle before = window->unfilled;
            toggleFill(window);
            window->unfilled = before;
        } else if (window->y < top) shiftGroup(window, 0, top - window->y);
    }
    for (int index = 0; index < windowCount; index++) if (isMainMenu(windows[index]) && windows[index]->phase != PhaseClosing) putMainMenuInPlace(windows[index]);
    if (actedOn) markGroup(actedOn);
}
static int noteFilled(uint8_t *filled) {
    for (int index = 0; index < windowCount; index++) filled[index] = (uint8_t)fillsScreen(windows[index]);
    return windowsTop();
}

static int handleRequest(Client *client, struct WindowMessage *message) {
    message->text[WINDOW_LONGEST_TITLE] = 0;
    DeskWindow *window = findWindow(client, message->window);
    if (message->kind == WindowOpen) return window ? -X51ErrorExists : openWindowFor(client, message);
    if (message->kind == WindowList) { listWindows(client, message->value == 1); return 0; }
    if (message->kind == WindowIntroduce) { memcpy(client->name, message->text, sizeof client->name); tellAbout(client->name); return 0; }
    if (message->kind == WindowSettingsChanged) {
        uint8_t filled[WINDOW_LIMIT];
        int backdropBefore = systemSettings.backdrop, beepBefore = systemSettings.beep, outputBefore = systemSettings.soundOutput, brightnessBefore = systemSettings.brightness, topBefore = noteFilled(filled);
        loadSystemSettings();
        clearDock(topBefore, filled);
        if (systemSettings.backdrop != backdropBefore) prepareBackdrop();
        if (systemSettings.beep != beepBefore) loadBeep();
        if (systemSettings.soundOutput != outputBefore) takeSoundOutput();
        if (systemSettings.brightness != brightnessBefore) takeBrightness();
        tellEveryone(message);
        return 0;
    }
    if (message->kind == WindowRemember) return takeArgument(client, window, message);
    if (message->kind == WindowSetDisplay && (message->x < 0 || message->x > 1)) return -X51ErrorInvalid;
    if (message->kind == WindowSetDisplay && !message->width) { answerDisplay(client); return 0; }
    if (message->kind == WindowSetDisplay) { requestDisplay(message->x, message->width, message->height, (int)message->detail, message->value); return 0; }
    if (message->kind == WindowPointerVisibility) { client->hidesPointer = !strcmp(message->text, "hidden"); return 0; }
    if (message->kind == WindowHide) { hidePrograms(client->name, 0); return 0; }
    if (message->kind == WindowHideOthers) { hidePrograms(client->name, 1); return 0; }
    if (message->kind == WindowActivate) { activateProgram(message->text); return 0; }
    if (message->kind == WindowWatchPrograms) {
        programWatcher = client;
        for (int index = 0; index < CLIENT_LIMIT; index++) if (clients[index].channel >= 0) tellAbout(clients[index].name);
        for (int index = 0; index < windowCount; index++) if (windows[index]->isMinimized) tellMinimized(windows[index]);
        return 0;
    }
    if (message->kind == WindowBeep) { if (message->value) soundOut(SoundBeep); else playSound(SoundBeep); return 0; }
    if (message->kind == WindowRestore) {
        for (int index = 0; index < windowCount; index++) if (windows[index]->isMinimized && windows[index]->serial == message->value) { bringForward(windows[index]); break; }
        return 0;
    }
    if (!window) return -X51ErrorNotFound;
    int status = 0;
    switch (message->kind) {
    case WindowClose: beginClosing(window); break;
    case WindowRaise: bringForward(window); break;
    case WindowWatchSight: window->watchesSight = 1; break;
    case WindowCarry: status = beginCarrying(window, message); break;
    case WindowRetitle: memcpy(window->title, message->text, sizeof window->title); drawTitle(window); if (window->isMinimized) tellMinimized(window); break;
    case WindowContents:
        status = adoptContents(window, message->value, message->width, message->height);
        // The program has given it up already for one of another scale, which comes next.
        if (status == -X51ErrorNotFound) return 0;
        window->awaitsSize = 0;
        if (status == 0 && isPanel(window)) placePanel(window);
        if (status == 0 && window->isHidden && !window->isMinimized && !window->isAway && !isMenu(window)) { // as large as it was the last time
            window->isHidden = 0;
            beginOpening(window);
            damageWindow(window);
            joinTouching(window);
        }
        if (status == 0) {
            if (dropBrokenLinks() && action == ActionResize) playSound(SoundUnlink);
            askForSize(window);
            reachAim(window);
            clearTitles();
        }
        if (!window->awaitsSize && !(action == ActionResize && actedOn == window)) window->keepsRight = 0;
        break;
    case WindowSettlePanel:
        if (!isPanel(window) || message->value > DockAtTop) return -X51ErrorInvalid;
        {
            uint8_t filled[WINDOW_LIMIT];
            int topBefore = noteFilled(filled);
            window->kept = (Rectangle){ message->x, message->y, message->width, message->height };
            window->depth = limited((int)message->detail, 0, screens[mainScreen].height / 2);
            if (window->edge != (int)message->value) { window->edge = (int)message->value; placePanel(window); }
            clearDock(topBefore, filled);
        }
        break;
    case WindowChanged:
        status = takeChange(window, message);
        window->owesShown = 1;
        break;
    default: status = -X51ErrorInvalid;
    }
    return status;
}

static void readClient(Client *client) {
    struct WindowMessage messages[32];
    ssize_t byteCount = read(client->channel, messages, sizeof messages);
    if (byteCount < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (byteCount <= 0 || byteCount % (ssize_t)sizeof messages[0]) { endClient(client); return; }
    for (int index = 0; index < byteCount / (ssize_t)sizeof messages[0]; index++) {
        int status = handleRequest(client, &messages[index]);
        if (status == 0) continue;
        fprintf(stderr, "windowserver: a program sent a bad request (%u): %s\n", messages[index].kind, strerror(-status));
        endClient(client);
        return;
    }
}

static void acceptClient(int port) {
    int channel = x51AcceptPort(port, X51_OPEN_NONBLOCKING);
    if (channel < 0) return;
    for (int index = 0; index < CLIENT_LIMIT; index++) if (clients[index].channel < 0) { clients[index].channel = channel; clients[index].name[0] = 0; clients[index].hidesPointer = clients[index].hidesMenus = 0; return; }
    close(channel);
}

// MARK: - The picture

// Only the ring around the window: it covers the rest of its shadow itself.
static void drawShadow(Rectangle frame, uint32_t opacity) {
    Rectangle outside = { frame.x - SHADOW_REACH, frame.y - SHADOW_REACH + SHADOW_DROP, frame.width + 2 * SHADOW_REACH, frame.height + 2 * SHADOW_REACH };
    int innerTop = frame.y + CORNER_RADIUS, innerBottom = frame.y + frame.height - CORNER_RADIUS, innerRight = frame.x + frame.width - CORNER_RADIUS;
    Rectangle parts[4] = {
        { outside.x, outside.y, outside.width, innerTop - outside.y },
        { outside.x, innerBottom, outside.width, outside.y + outside.height - innerBottom },
        { outside.x, innerTop, frame.x + CORNER_RADIUS - outside.x, innerBottom - innerTop },
        { innerRight, innerTop, outside.x + outside.width - innerRight, innerBottom - innerTop }
    };
    for (int index = 0; index < 4; index++) {
        Rectangle visible = intersection(parts[index], stale);
        if (isEmpty(visible)) continue;
        setClip(visible);
        struct X51DrawCommand *shadow = addCommand(X51DrawShadow, &glass, outside.x, outside.y, outside.width, outside.height);
        shadow->firstColor = 0xFF000000;
        shadow->opacity = opacity;
        shadow->cornerRadius = 2 * SHADOW_REACH;
    }
    setClip(stale);
}

// 0 ... 256 through a phase, quick at first.
static int progressOf(uint32_t start, uint32_t length) {
    uint32_t elapsed = x51Milliseconds() - start;
    if (elapsed >= length) return 256;
    int remaining = 256 - (int)(elapsed * 256 / length);
    return 256 - remaining * remaining / 256;
}

static void drawDeskWindow(const DeskWindow *window) {
    if (window->isHidden || (!isBare(window) && !window->frame.memory)) return;     // there was no room for its new picture
    Rectangle frame = { window->x + window->lagX, window->y + window->lagY, window->width, shownHeight(window) };
    Rectangle reach = { frame.x - SHADOW_REACH, frame.y - SHADOW_REACH, frame.width + 2 * SHADOW_REACH, frame.height + 2 * SHADOW_REACH + SHADOW_DROP };
    if (isEmpty(intersection(reach, stale))) return;
    if (isBare(window)) {
        if (window->contents.memory) placeSurface(X51DrawBlend, &window->contents, &glass, frame.x, frame.y);
        return;
    }
    int presence = 256;
    if (window->phase == PhaseOpening) presence = progressOf(window->phaseStart, OPENING_MILLISECONDS);
    if (window->phase == PhaseClosing || window->phase == PhaseLeaving) presence = 256 - progressOf(window->phaseStart, CLOSING_MILLISECONDS);
    uint32_t shadowOpacity = window == focused ? 165 : isMenu(window) ? 125 : 95;
    if (presence == 256) {
        drawShadow(frame, shadowOpacity);
        struct X51DrawCommand *picture = placeSurface(X51DrawBlend, &window->frame, &glass, frame.x, frame.y);
        picture->sourceHeight = picture->destinationHeight = (int16_t)frame.height;     // its top, if it is rolled up
        picture->cornerRadius = CORNER_RADIUS;
        return;
    }
    if (presence <= 0) return;
    // Grows out of a slightly smaller, fainter self, or shrinks back into it.
    int shrinkX = frame.width * (256 - presence) / 2048, shrinkY = frame.height * (256 - presence) / 2048;
    Rectangle smaller = { frame.x + shrinkX, frame.y + shrinkY, frame.width - 2 * shrinkX, frame.height - 2 * shrinkY };
    drawShadow(smaller, shadowOpacity * (uint32_t)presence / 256);
    struct X51DrawCommand *picture = placeSurface(X51DrawScaleBlend, &window->frame, &glass, smaller.x, smaller.y);
    picture->sourceHeight = (int16_t)frame.height;
    picture->destinationWidth = (int16_t)smaller.width;
    picture->destinationHeight = (int16_t)smaller.height;
    picture->opacity = (uint32_t)presence * 255 / 256;
    picture->cornerRadius = CORNER_RADIUS;
}

static int catchUp(int lag) { return lag * 5 / 8; }

// Moves everything that is under way on by one frame; whether anything is.
static int animate(void) {
    int isMoving = 0;
    uint32_t now = x51Milliseconds();
    for (int index = windowCount - 1; index >= 0; index--) {
        DeskWindow *window = windows[index];
        if (window->lagX || window->lagY || window->lagHeight) {
            damageWindow(window);
            window->lagX = catchUp(window->lagX);
            window->lagY = catchUp(window->lagY);
            window->lagHeight = catchUp(window->lagHeight);
            damageWindow(window);
            isMoving = 1;
        }
        if (window->phase == PhaseSteady) continue;
        isMoving = 1;
        damageWindow(window);
        if (window->phase == PhaseOpening && now - window->phaseStart >= OPENING_MILLISECONDS) window->phase = PhaseSteady;
        else if (window->phase == PhaseClosing && now - window->phaseStart >= CLOSING_MILLISECONDS) discardWindow(window);
        else if (window->phase == PhaseLeaving && now - window->phaseStart >= CLOSING_MILLISECONDS) { window->phase = PhaseSteady; window->isHidden = 1; }
    }
    for (int index = glowCount - 1; index >= 0; index--) {
        Rectangle seam = glows[index].seam;
        damage((Rectangle){ seam.x - 4, seam.y - 4, seam.width + 8, seam.height + 8 });
        isMoving = 1;
        if (now - glows[index].start >= GLOW_MILLISECONDS) glows[index] = glows[--glowCount];
    }
    return isMoving;
}

// The largest part of what is stale that one window hides all behind, without its round corners;
// -1: there is none. What a program draws in an ordinary window is solid.
static Rectangle findCovered(int *covering) {
    Rectangle largest = { 0, 0, 0, 0 };
    *covering = -1;
    for (int index = 0; index < windowCount; index++) {
        const DeskWindow *window = windows[index];
        if (window->isHidden || (isBare(window) && !isWhole(window)) || !(isWhole(window) ? &window->contents : &window->frame)->memory || window->phase != PhaseSteady) continue;
        int corner = isWhole(window) ? 0 : CORNER_RADIUS;
        Rectangle inner = intersection((Rectangle){ window->x + window->lagX, window->y + window->lagY + corner, window->width, shownHeight(window) - 2 * corner }, stale);
        if (isEmpty(inner) || inner.width * inner.height < largest.width * largest.height) continue;
        largest = inner;
        *covering = index;
    }
    return largest;
}

// One part of what is stale; `covering`: the window that hides all behind it there, or -1.
static void drawPart(Rectangle part, int covering, int isOwed) {
    if (isEmpty(part)) return;
    stale = part;
    setClip(part);
    if (covering < 0) placeSurface(X51DrawCopy, &backdrop, &glass, 0, 0);
    else if (isOwed) placeSurface(X51DrawCopy, &windows[covering]->contents, &glass, windows[covering]->x + windows[covering]->lagX, windows[covering]->y + windows[covering]->lagY + titleHeight(windows[covering]));
    else placeSurface(X51DrawCopy, &windows[covering]->frame, &glass, windows[covering]->x + windows[covering]->lagX, windows[covering]->y + windows[covering]->lagY);
    for (int index = covering + 1; index < windowCount; index++) drawDeskWindow(windows[index]);
}

// In the middle of each display, and what is behind it is seen through it.
#define DETECTING_TEXT "Detecting Screen Res"
static Rectangle detectingFrame(int number) {
    int width = textWidth(&boldFont, DETECTING_TEXT) + 64, height = boldFont.cellHeight + 40;
    return (Rectangle){ screens[number].x + (screens[number].width - width) / 2, screens[number].y + (screens[number].height - height) / 2, width, height };
}
static void showDetecting(int isShown) {
    showsDetecting = isShown;
    for (int number = 0; number < screenCount; number++) damage(detectingFrame(number));
}
static void drawDetecting(void) {
    for (int number = 0; number < screenCount; number++) {
        Rectangle frame = detectingFrame(number);
        fill(&glass, frame.x, frame.y, frame.width, frame.height, 0x90060810)->cornerRadius = (uint32_t)frame.height / 2;
        drawText(&boldFont, &glass, frame.x + 32, frame.y + 20, DETECTING_TEXT, 0xFFFFFFFF);
    }
}

static Rectangle withShadow(Rectangle frame) { return (Rectangle){ frame.x - SHADOW_REACH, frame.y - SHADOW_REACH, frame.width + 2 * SHADOW_REACH, frame.height + 2 * SHADOW_REACH + SHADOW_DROP }; }

// Where a bare window, as the dock's, has anything at all: most of it is clear.
static Rectangle seenPart(DeskWindow *window) {
    if (!window->knowsSeen) {
        const Surface *surface = &window->contents;
        int across = surface->width * surface->scale, down = surface->height * surface->scale, left = across, right = 0, top = down, bottom = 0;
        for (int y = 0; y < down; y++) {
            const uint32_t *row = (const uint32_t *)(const void *)((const uint8_t *)surface->memory + (size_t)y * surface->bytesPerRow);
            int first = 0, last = across;
            while (first < across && !row[first]) first++;
            if (first == across) continue;
            while (!row[last - 1]) last--;
            if (first < left) left = first;
            if (last > right) right = last;
            if (y < top) top = y;
            bottom = y + 1;
        }
        int scale = surface->scale;
        window->seen = right ? (Rectangle){ left / scale, top / scale, (right + scale - 1) / scale - left / scale, (bottom + scale - 1) / scale - top / scale } : (Rectangle){ 0, 0, 0, 0 };
        window->knowsSeen = 1;
    }
    return (Rectangle){ window->x + window->lagX + window->seen.x, window->y + window->lagY + window->seen.y, window->seen.width, window->seen.height };
}

// The kernel brings to the glass what is around all of a list: small parts far from each other had better be lists of their own.
static void drawAlone(Rectangle part, int covering, int isOwed) {
    drawPart(part, covering, isOwed);
    if (finishDrawing() < 0) stopWith("drawing", -X51ErrorInvalid);
}

static int glassIsStretched;    // the picture has another size than the monitor: only the kernel brings it there

static void touchSurface(const Surface *surface) { for (size_t byte = 0; byte < (size_t)surface->bytesPerRow * (size_t)(surface->height * surface->scale); byte += GPU_PAGE) (void)*((const volatile uint8_t *)surface->memory + byte); }

// Takes a rectangle out of the parts, which become more by that. 0: more than there may be.
static int cutOut(Rectangle *parts, int *count, int most, Rectangle above) {
    for (int part = *count - 1; part >= 0; part--) {
        Rectangle one = parts[part], cut = intersection(one, above);
        if (isEmpty(cut)) continue;
        int right = one.x + one.width, bottom = one.y + one.height, cutRight = cut.x + cut.width, cutBottom = cut.y + cut.height;
        const Rectangle around[4] = { { one.x, one.y, one.width, cut.y - one.y }, { one.x, cut.y, cut.x - one.x, cut.height }, { cutRight, cut.y, right - cutRight, cut.height }, { one.x, cutBottom, one.width, bottom - cutBottom } };
        parts[part] = parts[--*count];
        for (int side = 0; side < 4; side++) if (!isEmpty(around[side])) { if (*count == most) return 0; parts[(*count)++] = around[side]; }
    }
    return 1;
}

// A large part that is all one window's can go to the glass by the GPU, where the computer has one for that (Shared/Gpu.h):
// the processor has nothing to do with the pixels then. 0: it has to be drawn. Only what other windows and the pointer are above is drawn, around that.
#define COVERED_LEAST 120000        // points; less is drawn in no time
static int bringCovered(Rectangle whole, int covering, int isOwed) {
    static int file = -1, attempts;
    static uint32_t lastAttempt;
    if (carry.isActive || showsDetecting || glowCount || whole.width * whole.height < COVERED_LEAST) return 0;
    if (file < 0) { // its driver may come later
        if (attempts == 10 || (attempts && x51Milliseconds() - lastAttempt < 3000)) return 0;
        attempts++;
        lastAttempt = x51Milliseconds();
        file = open("/dev/gpuglass", O_WRONLY | O_CLOEXEC);
        if (file < 0) return 0;
    }
    const DeskWindow *window = windows[covering];
    const Surface *source = isOwed ? &window->contents : &window->frame;
    if (source->scale != glass.scale) return 0;
    Rectangle parts[GPU_GLASS_PARTS] = { whole }, drawn[WINDOW_LIMIT + 1];
    int count = 1, drawnCount = 0;
    for (int index = covering + 1; index < windowCount + !otherGlass.memory; index++) { // the last is the pointer, if it is not a layer of its own
        Rectangle above = { pointerX - POINTER_HOT, pointerY - POINTER_HOT, POINTER_SIZE, POINTER_SIZE };
        if (index < windowCount) {
            DeskWindow *other = windows[index];
            if (other->isHidden || (isBare(other) && !other->contents.memory)) continue;
            above = isBare(other) ? seenPart(other) : withShadow((Rectangle){ other->x + other->lagX, other->y + other->lagY, other->width, shownHeight(other) });
        }
        above = intersection(above, whole);
        if (isEmpty(above)) continue;
        drawn[drawnCount++] = above;
        if (!cutOut(parts, &count, GPU_GLASS_PARTS, above)) return 0;
    }
    for (int index = 1; index < count; index++) for (int other = index; other > 0 && parts[other].y < parts[other - 1].y; other--) { Rectangle swapped = parts[other]; parts[other] = parts[other - 1]; parts[other - 1] = swapped; }     // as the monitor's beam goes
    int scale = glass.scale, fromX = window->x + window->lagX, fromY = window->y + window->lagY + (isOwed ? titleHeight(window) : 0);
    GpuGlassOrder order = { .source = (uint32_t)(uintptr_t)source->memory, .sourceBytesPerRow = source->bytesPerRow, .shown = (uint32_t)(uintptr_t)glass.memory, .shownBytesPerRow = glass.bytesPerRow, .isUnseen = otherGlass.memory != NULL };
    for (int index = 0; index < count; index++) {
        const Rectangle *one = &parts[index];
        order.parts[index] = (GpuGlassPart){ (uint32_t)((one->x - fromX) * scale), (uint32_t)((one->y - fromY) * scale), (uint32_t)(one->x * scale), (uint32_t)(one->y * scale), (uint32_t)(one->width * scale), (uint32_t)(one->height * scale) };
    }
    if (finishDrawing() < 0) stopWith("drawing", -X51ErrorInvalid);      // what lies around it
    ssize_t done = write(file, &order, sizeof order);
    if (done < 0 && errno == EFAULT) { // pages come when somebody looks at them, and nobody has yet
        touchSurface(source);
        touchSurface(&glass);
        done = write(file, &order, sizeof order);
    }
    if (done != sizeof order) {
        close(file);
        file = -1;
        return 0;
    }
    for (int index = 0; index < drawnCount; index++) drawAlone(drawn[index], covering, isOwed);
    return 1;
}

static struct X51DisplaySurface displaySurface(void) {
    int scale = glass.scale;
    return (struct X51DisplaySurface){ glass.share, 0, glass.bytesPerRow, (uint32_t)(screens[0].width * scale), (uint32_t)(screens[0].height * scale), (uint32_t)scale };
}
// What the display shows of a window's contents itself, and what is above those: that has to be drawn for each of its pictures.
typedef struct { int index, count, coverCount; Rectangle parts[X51_DISPLAY_PARTS], covers[WINDOW_LIMIT + 2]; } Direct;
static int hasNoLayers;             // it could not show them once, at this size

static int findParts(int index, Direct *direct) { // 0: it cannot
    const DeskWindow *window = windows[index];
    if (!otherGlass.memory || glassIsStretched || hasNoLayers || carry.isActive || showsDetecting || glowCount || window->phase != PhaseSteady || window->isHidden || window->isShaded || window->lagX || window->lagY || window->lagHeight
        || !window->contents.memory || window->contents.scale != glass.scale) return 0;
    Rectangle whole = intersection((Rectangle){ window->x, window->y + titleHeight(window), window->width, window->contents.height }, (Rectangle){ 0, 0, glass.width, glass.height });
    if (isEmpty(whole)) return 0;
    int bottom = window->y + shownHeight(window) - MARKS_REACH;
    direct->index = index;
    direct->count = 1;
    direct->parts[0] = whole;
    direct->covers[0] = (Rectangle){ window->x, bottom, MARKS_REACH, MARKS_REACH };     // the round corners, with their marks
    direct->covers[1] = (Rectangle){ window->x + window->width - MARKS_REACH, bottom, MARKS_REACH, MARKS_REACH };
    direct->coverCount = isWhole(window) ? 0 : 2;
    for (int other = index + 1; other < windowCount; other++) {
        DeskWindow *above = windows[other];
        if (above->isHidden || (isBare(above) && !above->contents.memory)) continue;
        direct->covers[direct->coverCount++] = isBare(above) ? seenPart(above) : withShadow((Rectangle){ above->x + above->lagX, above->y + above->lagY, above->width, shownHeight(above) });
    }
    int count = 0;
    for (int cover = 0; cover < direct->coverCount; cover++) {
        Rectangle seen = intersection(direct->covers[cover], whole);
        if (isEmpty(seen)) continue;
        direct->covers[count++] = seen;
        if (!cutOut(direct->parts, &direct->count, X51_DISPLAY_PARTS, seen)) return 0;
    }
    direct->coverCount = count;
    return direct->count;
}

static void drawCovers(const Direct *direct) {
    DeskWindow *window = windows[direct->index];
    for (int cover = 0; cover < direct->coverCount; cover++) {
        Rectangle one = direct->covers[cover];
        setClip((Rectangle){ one.x - window->x, one.y - window->y, one.width, one.height });
        if (!isWhole(window)) { placeSurface(X51DrawCopy, &window->contents, &window->frame, 0, titleHeight(window)); drawMarks(window); }
        drawPart(one, -1, 0);
    }
    clearClip();
}

static void flip(Rectangle drawn, const Direct *direct) {
    struct X51DisplayLayers layers = { .ground = displaySurface() };
    if (direct->count) {
        const DeskWindow *window = windows[direct->index];
        const Surface *contents = &window->contents;
        uint32_t scale = (uint32_t)glass.scale;
        layers.share = contents->share;
        layers.bytesPerRow = contents->bytesPerRow;
        layers.count = (uint32_t)direct->count;
        for (int index = 0; index < direct->count; index++) {
            const Rectangle *one = &direct->parts[index];
            uint32_t left = (uint32_t)(one->x - window->x), top = (uint32_t)(one->y - window->y - titleHeight(window));
            layers.parts[index].byteOffset = top * scale * contents->bytesPerRow + left * scale * 4;
            layers.parts[index].x = (uint32_t)one->x * scale; layers.parts[index].y = (uint32_t)one->y * scale;
            layers.parts[index].width = (uint32_t)one->width * scale; layers.parts[index].height = (uint32_t)one->height * scale;
        }
    }
    int status = x51ControlDisplay(X51DisplayFlipLayers, (uintptr_t)&layers);
    if (status < 0 && layers.count) { // then it is put together after all, the next time
        hasNoLayers = 1;
        layers.count = 0;
        status = x51ControlDisplay(X51DisplayFlipLayers, (uintptr_t)&layers);
    }
    if (status < 0) stopWith("display", status);
    Surface shown = glass;
    glass = otherGlass;
    otherGlass = shown;
    staleBefore = drawn;
}

// Whether the display shows all of it itself, so that nobody sees what of the glass is under it. When that ends all of the window is drawn.
static int isHiddenByParts(const Direct *direct, int covering, Rectangle one) {
    for (int index = 0; index < direct->count && covering == direct->index; index++) {
        Rectangle common = intersection(direct->parts[index], one);
        if (common.width == one.width && common.height == one.height) return 1;
    }
    return isEmpty(one);
}

static void drawUnlessHidden(const Direct *direct, Rectangle one, int covering) { if (!isHiddenByParts(direct, covering, one)) drawPart(one, covering, 0); }

static void putTogether(const Direct *direct) { // what is stale of the glass
    int covering;
    Rectangle all = stale, inner = findCovered(&covering);
    Rectangle straight = inner;             // the part of it that comes from the contents, or else all of it
    int isOwed = 0;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        Rectangle owed = { window->owed.x + window->x + window->lagX, window->owed.y + window->y + window->lagY, window->owed.width, window->owed.height }, seen = intersection(owed, all);
        if (isEmpty(window->owed) || isEmpty(seen)) continue;
        Rectangle inside = intersection(seen, inner);
        if (index == covering && inside.width == seen.width && inside.height == seen.height) { isOwed = 1; straight = seen; }
        else payOwed(window);
    }
    if (covering >= 0 && isWhole(windows[covering])) isOwed = 1;    // it has no frame
    int right = all.x + all.width, bottom = all.y + all.height, innerRight = inner.x + inner.width, innerBottom = inner.y + inner.height;
    if (covering < 0) drawPart(all, -1, 0);
    else {
        drawPart((Rectangle){ all.x, all.y, all.width, inner.y - all.y }, -1, 0);
        drawPart((Rectangle){ all.x, innerBottom, all.width, bottom - innerBottom }, -1, 0);
        drawPart((Rectangle){ all.x, inner.y, inner.x - all.x, inner.height }, -1, 0);
        drawPart((Rectangle){ innerRight, inner.y, right - innerRight, inner.height }, -1, 0);
        int straightRight = straight.x + straight.width, straightBottom = straight.y + straight.height;
        drawUnlessHidden(direct, (Rectangle){ inner.x, inner.y, inner.width, straight.y - inner.y }, covering);
        drawUnlessHidden(direct, (Rectangle){ inner.x, straightBottom, inner.width, innerBottom - straightBottom }, covering);
        drawUnlessHidden(direct, (Rectangle){ inner.x, straight.y, straight.x - inner.x, straight.height }, covering);
        drawUnlessHidden(direct, (Rectangle){ straightRight, straight.y, innerRight - straightRight, straight.height }, covering);
        if (!isHiddenByParts(direct, covering, straight) && (glassIsStretched || !bringCovered(straight, covering, isOwed))) drawPart(straight, covering, isOwed);
    }
    stale = all;
    setClip(stale);
    for (int index = 0; index < glowCount; index++) {
        Rectangle seam = glows[index].seam;
        uint32_t strength = (uint32_t)(256 - progressOf(glows[index].start, GLOW_MILLISECONDS));
        for (int spread = 4; spread >= 0; spread -= 2) {
            struct X51DrawCommand *light = fill(&glass, seam.x - spread, seam.y - spread, seam.width + 2 * spread, seam.height + 2 * spread, spread ? COLOR_ACCENT_WARM : 0xFFFFF2D8);
            light->cornerRadius = (uint32_t)spread + 2;
            light->opacity = strength * (spread ? 70 : 230) / 256;
        }
    }
    if (carry.isActive) placeSurface(X51DrawBlend, &carry.picture, &glass, pointerX - carry.hotX, pointerY - carry.hotY)->opacity = 225;
    if (showsDetecting) drawDetecting();
    clearClip();
}

// Puts the stale part of the picture together on the glass itself. That is one list, so it
// goes from the old picture to the new in one step.
static void showStale(void) {
    static Direct direct, tried;
    direct.count = 0;
    for (int index = windowCount - 1; index >= 0; index--) {
        if (!windows[index]->isDirect) continue;
        if (!direct.count && findParts(index, &tried)) direct = tried; else endDirect(windows[index]);
    }
    if (isEmpty(stale) && (!hasNewPage || !direct.count)) return;
    hasNewPage = 0;
    if (finishDrawing() < 0) stopWith("drawing", -X51ErrorInvalid);
    Rectangle new = stale;
    if (otherGlass.memory) {
        x51ControlDisplay(X51DisplayAwaitFlip, 0);
        stale = unionOf(stale, staleBefore);
    }
    if (!isEmpty(stale)) putTogether(&direct);
    if (direct.count) drawCovers(&direct);
    int status = finishDrawing();
    if (status < 0) stopWith("drawing", status);
    if (otherGlass.memory) flip(new, &direct);
    stale = (Rectangle){ 0, 0, 0, 0 };
}

// MARK: - What is in sight

// What a panel covers, to a few points: the rest of it is clear.
static Rectangle solidPart(const DeskWindow *panel) {
    enum { step = 8 };
    Rectangle solid = { 0, 0, 0, 0 };
    for (int y = panel->y + step / 2; y < panel->y + panel->height; y += step) for (int x = panel->x + step / 2; x < panel->x + panel->width; x += step) {
        if (isSolidAt(panel, x, y)) solid = unionOf(solid, (Rectangle){ x - step / 2, y - step / 2, step, step });
    }
    return solid;
}

// Tells the program where nothing is in front of its window. While windows are moved it is
// out of sight as a whole, so that the picture here is the only one there is.
static void tellSight(DeskWindow *window) {
    int top = titleHeight(window), count = 0;
    Rectangle contents = { window->x, window->y + top, window->width, window->height - top };
    struct WindowCover covers[WINDOW_COVER_LIMIT];
    struct WindowMessage message = { .kind = WindowSight, .x = contents.x, .y = contents.y, .height = CORNER_RADIUS };
    message.value = window->phase == PhaseSteady && !window->isHidden && !window->isShaded && !window->lagX && !window->lagY && !window->lagHeight && action != ActionDrag && action != ActionResize && !carry.isActive && !glowCount;
    for (int index = indexOf(window) + 1; message.value && index < windowCount; index++) {
        const DeskWindow *other = windows[index];
        Rectangle frame = { other->x + other->lagX, other->y + other->lagY, other->width, shownHeight(other) };
        if (other->isHidden || isEmpty(intersection(contents, withShadow(frame)))) continue;
        if (isPanel(other)) frame = solidPart(other);
        if (isEmpty(frame)) continue;
        Rectangle covered = intersection(contents, withShadow(frame));
        if (isEmpty(covered)) continue;
        covered.x -= contents.x;
        covered.y -= contents.y;
        if (count == WINDOW_COVER_LIMIT) {
            count--;
            covered = unionOf(covered, (Rectangle){ covers[count].x, covers[count].y, covers[count].width, covers[count].height });
        }
        covers[count++] = (struct WindowCover){ (int16_t)covered.x, (int16_t)covered.y, (int16_t)covered.width, (int16_t)covered.height };
    }
    message.detail = (uint32_t)count;
    memcpy(message.text, covers, (size_t)count * sizeof covers[0]);
    if (memcmp(&message, &window->sightTold, sizeof message) != 0 && sendTo(window, message)) window->sightTold = message;
}

// A dart with its point at the hot spot, dark with a light edge.
static int isInsideDart(int x, int y) { // sixteenths of a point from the point
    // Two triangles, mirrored about the diagonal; test the lower one.
    if (x > y) { int swapped = x; x = y; y = swapped; }
    return 17 * x - 5 * y >= 0 && 3 * (y - 128) <= -9 * (x - 128);
}
static int dartCoverage(int column, int row) {
    int inside = 0, unit = 2 / glass.scale;
    for (int sample = 0; sample < 16; sample++) inside += isInsideDart((column * 8 + sample % 4 * 2 + 1) * unit - 32, (row * 8 + sample / 4 * 2 + 1) * unit - 32);
    return inside * 255 / 16;
}
static void setPointerImage(void) {
    static struct X51PointerImage image;
    int scale = glass.scale, size = POINTER_SIZE * scale;
    image.size = (uint32_t)size;
    image.hotSpotX = image.hotSpotY = POINTER_HOT * (uint32_t)scale;
    for (int row = 0; row < size; row++) for (int column = 0; column < size; column++) {
        if (pointerIsHidden) { image.pixels[row * size + column] = 0; continue; }
        int inside = dartCoverage(column, row), edge = inside;
        for (int near = 0; near < 9; near++) { int coverage = dartCoverage(column + (near % 3 - 1) * scale, row + (near / 3 - 1) * scale); if (coverage > edge) edge = coverage; }
        int light = edge * (255 - inside) / 255, alpha = light + inside;
        int shade = light + inside * 24 / 255;
        image.pixels[row * size + column] = bigEndian((uint32_t)alpha << 24 | (uint32_t)shade << 16 | (uint32_t)shade << 8 | (uint32_t)shade);
    }
    int status = x51ControlDisplay(X51DisplaySetPointerImage, (uintptr_t)&image);
    if (status < 0) stopWith("pointer", status);
}

// MARK: - The display's size

typedef struct { int width, height, scale; } DisplayChoice;    // in pixels
static DisplayChoice chosenSizes[2];        // of each display; while there is one, or both show the same, the first
static const char *const sizeSettings[2] = { "displaySize", "secondDisplaySize" };
static int isSameChoice(DisplayChoice one, DisplayChoice other) { return one.width == other.width && one.height == other.height && one.scale == other.scale; }
static struct { int isActive; DisplayChoice before[2]; uint32_t deadline; } trial;    // the sizes to go back to, and when

// Of a size in pixels: the wanted one, or the usual one if it does not have that; 0: the display does not have the size.
static int scaleOfSize(int width, int height, int wanted) {
    struct X51DisplaySizes sizes;
    if (x51ControlDisplay(X51DisplayGetSizes, (uintptr_t)&sizes) < 0) return 0;
    int usual = width >= 2560 && height >= 1600 ? 2 : 1, other = 0;
    for (uint32_t number = 0; number < sizes.count; number++) {
        int scale = (int)sizes.sizes[number].scale;
        if ((int)sizes.sizes[number].width != width || (int)sizes.sizes[number].height != height) continue;
        if (scale == wanted) return scale;
        if (other != usual) other = scale;
    }
    return other;
}

static void loadMainMenuPlace(void) {
    char place[32], *end;
    mainMenuX = screens[mainScreen].x;
    if (loadSetting("windowserver", "mainMenu", place, sizeof place) <= 0) return;
    mainMenuX = limited(mainMenuX + (int)strtol(place, &end, 10), 0, glass.width - 60);
    mainMenuY = limited((int)strtol(end, NULL, 10), 0, screens[mainScreen].height - TITLE_HEIGHT);
}

// How far a group must move back to end within a screen that has become smaller.
static int moveIntoView(int start, int end, int length, int lengthBefore) {
    if (length >= lengthBefore || end <= length || start <= 0) return 0;
    return end - length < start ? length - end : -start;
}

// Brings the windows into a screen of another size. Those joined stay together.
static void arrangeWindows(const Rectangle *screensBefore, int countBefore) {
    int isArranged[WINDOW_LIMIT] = { 0 }, screenBefore[WINDOW_LIMIT];
    // Each goes with its screen, or to the main one if that is gone.
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        int from = 0;
        for (int number = 1; number < countBefore; number++) if (window->x + window->width / 2 >= screensBefore[number].x && window->x + window->width / 2 < screensBefore[number].x + screensBefore[number].width) from = number;
        screenBefore[index] = from;
        int move = screens[from < screenCount ? from : mainScreen].x - screensBefore[from].x;
        if (isDesktop(window) || (isWhole(window) && isEmpty(window->beforeWhole))) window->x = screens[mainScreen].x;
        else window->x += move;
        window->unfilled.x += move;
        window->beforeWhole.x += move;
        window->aimX += move;
    }
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!isEmpty(window->beforeWhole)) {
            Rectangle screen = screens[screenBefore[index] < screenCount ? screenBefore[index] : mainScreen];
            window->wantedWidth = screen.width;
            window->wantedHeight = screen.height;
            askForSize(window);
        }
        if (isPanel(window)) placePanel(window);
        if (isArranged[index] || isBare(window) || window->phase == PhaseClosing) continue;
        Rectangle bounds = { 0, 0, 0, 0 };
        markGroup(window);
        for (int other = 0; other < windowCount; other++) if (windows[other]->isMarked) bounds = unionOf(bounds, (Rectangle){ windows[other]->x, windows[other]->y, windows[other]->width, windows[other]->height });
        Rectangle before = screensBefore[screenBefore[index]], screen = screens[screenBefore[index] < screenCount ? screenBefore[index] : mainScreen];
        shiftGroup(window, moveIntoView(bounds.x - screen.x, bounds.x - screen.x + bounds.width, screen.width, before.width), moveIntoView(bounds.y, bounds.y + bounds.height, screen.height, before.height));
        for (int other = 0; other < windowCount; other++) {
            DeskWindow *moved = windows[other];
            if (!moved->isMarked) continue;
            isArranged[other] = 1;
            moved->x = limited(moved->x, 60 - moved->width, glass.width - 60);  // a title always stays within reach
            moved->y = limited(moved->y, topFor(moved), bottomAt(moved->x + moved->width / 2) - TITLE_HEIGHT);
            if (!(moved->style & WindowStyleResizable) || (moved->width <= screen.width && fullHeight(moved) <= screen.height)) continue;
            moved->askedWidth = moved->width;
            moved->askedHeight = moved->contents.height;
            moved->wantedWidth = moved->width < screen.width ? moved->width : screen.width;
            moved->wantedHeight = (fullHeight(moved) < screen.height ? fullHeight(moved) : screen.height) - titleHeight(moved);
            askForSize(moved);
        }
    }
    loadMainMenuPlace();
    for (int index = 0; index < windowCount; index++) if (isMainMenu(windows[index]) && windows[index]->phase != PhaseClosing) putMainMenuInPlace(windows[index]);
    dropBrokenLinks();
    if (actedOn) markGroup(actedOn);
}

// Draws everything at the new size before the glass changes over to it. 0, or an error; then
// all is as it was.
static int hasNoWide;               // it did not work with the monitors there are
static int shownDisplays, shownMain;        // the settings it was done with
static int canBeWide(void) { return systemSettings.displays != DisplaysMirrored && !hasNoWide && x51ControlDisplay(X51DisplayHasSecond, 0) > 0; }

// Both displays show parts of one glass, so that has the detail of the finer one, and the kernel makes each part as large as its
// display. Unless a part would be larger than it can take.
static int scaleForBoth(const DisplayChoice *sizes) {
    for (int number = 0; number < 2; number++) if (sizes[number].width / sizes[number].scale > 3840 || sizes[number].height / sizes[number].scale > 2160) return 1;
    return sizes[0].scale > sizes[1].scale ? sizes[0].scale : sizes[1].scale;
}

static int changeDisplay(const DisplayChoice *wanted) {
    const DisplayChoice sizes[2] = { wanted[0], wanted[1] };
    int count = canBeWide() ? 2 : 1, scale = count > 1 ? scaleForBoth(sizes) : sizes[0].scale, width = 0, height = 0;
    Rectangle newScreens[2] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    for (int number = 0; number < count; number++) {
        newScreens[number] = (Rectangle){ width, 0, sizes[number].width / sizes[number].scale, sizes[number].height / sizes[number].scale };
        width += newScreens[number].width;
        if (newScreens[number].height > height) height = newScreens[number].height;
    }
    if (count > 1 && systemSettings.displays == DisplaysSecondAtLeft) { newScreens[1].x = 0; newScreens[0].x = newScreens[1].width; }
    Surface newGlass = createSurfaceAt(width, height, 4, scale), newBackdrop = createSurfaceAt(width, height, 4, scale);
    if (!newGlass.memory || !newBackdrop.memory) {
        releaseSurface(&newGlass);
        releaseSurface(&newBackdrop);
        return -X51ErrorOutOfMemory;
    }
    int isFirst = !glass.width, scaleBefore = glass.scale, countBefore = screenCount;
    Rectangle screensBefore[2] = { screens[0], screens[1] };
    finishDrawing();
    releaseSurface(&glass);
    releaseSurface(&otherGlass);
    releaseSurface(&backdrop);
    glass = newGlass;
    backdrop = newBackdrop;
    stale = (Rectangle){ 0, 0, 0, 0 };
    shownDisplays = systemSettings.displays;
    shownMain = systemSettings.mainDisplay;
    screenCount = count;
    mainScreen = count > 1 ? shownMain : 0;
    for (int number = 0; number < 2; number++) { screens[number] = newScreens[number]; chosenSizes[number] = sizes[number]; }
    if (!isFirst) arrangeWindows(screensBefore, countBefore);
    prepareBackdrop();
    showStale();
    struct X51DisplaySurface surface = displaySurface();
    int status;
    if (count > 1) {
        struct X51DisplayWide wide = { .ground = surface, .mainPart = (uint32_t)mainScreen };
        wide.ground.width = (uint32_t)(width * scale);
        wide.ground.height = (uint32_t)(height * scale);
        for (int number = 0; number < 2; number++) {
            wide.parts[number].x = (uint32_t)(screens[number].x * scale); wide.parts[number].y = (uint32_t)(screens[number].y * scale);
            wide.parts[number].width = (uint32_t)(screens[number].width * scale); wide.parts[number].height = (uint32_t)(screens[number].height * scale);
        }
        status = x51ControlDisplay(X51DisplayShowWide, (uintptr_t)&wide);
        if (status < 0) { hasNoWide = 1; return changeDisplay(sizes); }      // it went meanwhile
    } else status = x51ControlDisplay(X51DisplayShow, (uintptr_t)&surface);
    if (status < 0) stopWith("display", status);
    glassIsStretched = x51ControlDisplay(X51DisplayIsStretched, 0) > 0;
    // Two that take turns, if the display can flip and there is memory for another.
    if (x51ControlDisplay(X51DisplayAwaitFlip, 0) > 0) otherGlass = createSurfaceAt(width, height, 4, scale);
    hasNoLayers = 0;
    if (otherGlass.memory) flip((Rectangle){ 0, 0, width, height }, &(Direct){ .count = 0 });
    displayScale = scale;
    if (scale != scaleBefore) setPointerImage();
    if (scale != scaleBefore || pointerX >= width || pointerY >= bottomAt(pointerX)) {
        int x = limited(pointerX, 0, width - 1);
        movePointer((uint32_t)(x * scale) << 16 | (uint32_t)(limited(pointerY, 0, bottomAt(x) - 1) * scale));
    }
    return 0;
}

static int beginTrial(const DisplayChoice *wanted, uint32_t milliseconds) {
    const DisplayChoice before[2] = { chosenSizes[0], chosenSizes[1] };
    for (int index = 0; index < windowCount; index++) { windows[index]->frameBefore = frameOf(windows[index]); windows[index]->hasFrameBefore = !isBare(windows[index]); }
    int status = changeDisplay(wanted);
    if (status < 0) return status;
    for (int index = 0; index < windowCount; index++) windows[index]->frameAfter = frameOf(windows[index]);
    trial.isActive = 1;
    memcpy(trial.before, before, sizeof before);
    trial.deadline = x51Milliseconds() + milliseconds;
    return 0;
}

// The old size again, and every window that nobody has moved since where it was.
static void endTrial(void) {
    trial.isActive = awaitsOwnSize = 0;
    if (showsDetecting) showDetecting(0);
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        window->hasFrameBefore = window->hasFrameBefore && window->x == window->frameAfter.x && window->y == window->frameAfter.y;
    }
    if (changeDisplay(trial.before) < 0) return;
    for (int index = 0; index < windowCount; index++) {
        DeskWindow *window = windows[index];
        if (!window->hasFrameBefore || window->phase == PhaseClosing) continue;
        damageWindow(window);
        window->x = window->frameBefore.x;
        window->y = window->frameBefore.y;
        damageWindow(window);
        if (!(window->style & WindowStyleResizable) || (window->width == window->frameBefore.width && fullHeight(window) == window->frameBefore.height)) continue;
        window->askedWidth = window->width;
        window->askedHeight = window->contents.height;
        window->wantedWidth = window->frameBefore.width;
        window->wantedHeight = window->frameBefore.height - titleHeight(window);
        askForSize(window);
    }
    dropBrokenLinks();
}

static struct WindowMessage aboutSize(int display) { return (struct WindowMessage){ .kind = WindowDisplaySize, .value = (uint32_t)display, .detail = (uint32_t)chosenSizes[display].scale, .width = chosenSizes[display].width, .height = chosenSizes[display].height }; }
static struct WindowMessage aboutDisplay(void) { return (struct WindowMessage){ .kind = WindowDisplayChanged, .value = (uint32_t)glass.scale, .width = screens[mainScreen].width, .height = screens[mainScreen].height }; }
static void tellDisplay(void) {
    const struct WindowMessage messages[] = { aboutSize(0), aboutSize(1), aboutDisplay() };
    for (int index = 0; index < 3; index++) tellEveryone(&messages[index]);
}
static void answerDisplay(const Client *client) {
    const struct WindowMessage messages[] = { aboutSize(0), aboutSize(1), aboutDisplay() };
    for (int index = 0; index < 3; index++) write(client->channel, &messages[index], sizeof messages[index]);
}

// A Thunderbolt display in two halves went black at some starts when its picture became larger two seconds after the first one. So it
// begins with the first display's size, as a trial that ends with its own one: when the desktop is there and the display answers.
#define DETECTING_LOOKS 200             // milliseconds from one look to the next
#define DETECTING_SHOWN 1500            // so long the notice can be read
#define DETECTING_LIMIT 10000           // one that never says anything of itself gets its size then
static uint32_t heldSince;
#define HELD_DISPLAY 1
static DisplayChoice firstSize;
static void holdOwnSize(DisplayChoice *sizes) {
    if (trial.isActive || (sizes[HELD_DISPLAY].width <= firstSize.width && sizes[HELD_DISPLAY].height <= firstSize.height)) return;
    memcpy(trial.before, sizes, sizeof trial.before);
    sizes[HELD_DISPLAY] = firstSize;
    for (int index = 0; index < windowCount; index++) windows[index]->hasFrameBefore = 0;
    trial.isActive = awaitsOwnSize = 1;
    heldSince = x51Milliseconds();
    trial.deadline = heldSince + DETECTING_LOOKS;
}
static int heldDisplayAnswers(void) { return x51ControlDisplay(X51DisplaySecondState, 0) == X51SecondShows && x51ControlDisplay(X51DisplayGetBrightness, 0) >= 0; }
static int ownSizeMayCome(void) {
    uint32_t now = x51Milliseconds();
    if (showsDetecting) return 1;
    trial.deadline = now + DETECTING_LOOKS;
    if (isStillStarting() || (!heldDisplayAnswers() && now - heldSince < DETECTING_LIMIT)) return 0;
    showDetecting(1);
    trial.deadline = now + DETECTING_SHOWN;
    return 0;
}

// After a monitor came or went, or one of those settings was changed.
static void considerScreens(void) {
    if (!monitorsHaveChanged && systemSettings.displays == shownDisplays && systemSettings.mainDisplay == shownMain) return;
    if (monitorsHaveChanged) hasNoWide = 0;
    if (monitorsHaveChanged && screenCount == 1 && canBeWide()) { // the second one has come just now
        if (awaitsOwnSize) heldSince = x51Milliseconds();
        holdOwnSize(chosenSizes);
    }
    monitorsHaveChanged = 0;
    if (canBeWide() || screenCount > 1) {
        if (changeDisplay(chosenSizes) == 0) tellDisplay();
    }
    shownDisplays = systemSettings.displays;
    shownMain = systemSettings.mainDisplay;
}

static void requestDisplay(int display, int width, int height, int wantedScale, uint32_t trialMilliseconds) {
    DisplayChoice choice = { width, height, scaleOfSize(width, height, wantedScale) };
    if (choice.scale) {
        int status = 0;
        if (trial.isActive && !isSameChoice(choice, chosenSizes[display])) endTrial();
        DisplayChoice wanted[2] = { chosenSizes[0], chosenSizes[1] };
        wanted[display] = choice;
        if (!isSameChoice(choice, chosenSizes[display])) status = trialMilliseconds ? beginTrial(wanted, trialMilliseconds) : changeDisplay(wanted);
        if (status == 0 && !trialMilliseconds) {
            trial.isActive = awaitsOwnSize = 0;
            if (showsDetecting) showDetecting(0);
            for (int number = 0; number < 2; number++) { // the other's too: without one of its own it would follow this one
                char size[32];
                snprintf(size, sizeof size, "%d %d %d", chosenSizes[number].width, chosenSizes[number].height, chosenSizes[number].scale);
                saveSetting("System", sizeSettings[number], size);
            }
        }
        if (status < 0) fprintf(stderr, "windowserver: display: %s\n", strerror(-status));
    }
    tellDisplay();
}

// MARK: - Start

static void prepareDisplay(void) {
    struct X51DisplayInformation display;
    int status = x51ControlDisplay(X51DisplayClaim, 0);
    if (status == 0) status = x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display);
    if (status == 0) status = loadFont(&boldFont, "/System/Fonts/MeridianBold");
    if (status < 0) stopWith("display", status);
    loadSystemSettings();
    startBrightness();
    DisplayChoice sizes[2] = { { (int)display.width, (int)display.height, 0 } };     // scale 0: of one kept without: the usual one
    for (int number = 0; number < 2; number++) {
        char size[32], *end;
        if (number) sizes[1] = sizes[0];
        if (loadSetting("System", sizeSettings[number], size, sizeof size) > 0) {
            int width = (int)strtol(size, &end, 10), height = (int)strtol(end, &end, 10), scale = (int)strtol(end, NULL, 10);
            // The same size may have become a finer one: that of a Mac's screen has, and those with HiDPI, which had half the room once.
            int own = scaleOfSize(width, height, scale), factor = own && (!scale || own == scale) ? 1 : scaleOfSize(2 * width, 2 * height, 2) == 2 ? 2 : own ? 1 : 0;
            if (factor) sizes[number] = (DisplayChoice){ factor * width, factor * height, scale };
        }
        sizes[number].scale = scaleOfSize(sizes[number].width, sizes[number].height, sizes[number].scale);
    }
    firstSize = (DisplayChoice){ (int)display.width, (int)display.height, scaleOfSize((int)display.width, (int)display.height, 1) };
    if (firstSize.scale && x51ControlDisplay(X51DisplaySecondState, 0) > 0) holdOwnSize(sizes);
    status = sizes[0].scale && sizes[1].scale ? changeDisplay(sizes) : -X51ErrorInvalid;
    if (status == -X51ErrorOutOfMemory && canBeWide()) { hasNoWide = 1; status = changeDisplay(sizes); }
    if (status < 0) stopWith("display", status);
    Rectangle screen = screens[mainScreen];
    movePointer((uint32_t)((screen.x + screen.width / 2) * glass.scale) << 16 | (uint32_t)(screen.height / 2 * glass.scale));
    loadMainMenuPlace();
}

// How long the loop may wait for something to happen; -1: for ever.
static int patience(int isAnimating) {
    if (isAnimating || !isEmpty(stale)) return 0;
    uint32_t now = x51Milliseconds();
    int shortest = 60001;
    if (isStillStarting()) shortest = limited((int)(firstProgramStart + FIRST_PROGRAM_PATIENCE - now), 1, shortest);
    if (keepsDesktopSoon) shortest = limited((int)(keepTime - now), 1, shortest);
    if (trial.isActive) shortest = limited((int)(trial.deadline - now), 1, shortest);
    return shortest > 60000 ? -1 : shortest;
}

static uint32_t microseconds(void) { struct X51Clock clock; x51ReadUptime(&clock); return clock.uptimeSeconds * 1000000u + clock.uptimeMicroseconds; }

int main(void) {
    for (int index = 0; index < CLIENT_LIMIT; index++) clients[index].channel = -1;
    signal(SIGPIPE, SIG_IGN);
    x51KeepTime(1);         // what every program shows goes through here
    int input = open("/dev/input", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (input < 0) stopWith("/dev/input", -errno);
    prepareDisplay();
    prepareSounds();
    int port = x51PublishPort(WINDOW_PORT);
    if (port < 0) stopWith("port", port);
    startDock();
    isComingBack = systemSettings.remembersDesktop && loadLastWindows();
    snprintf(firstPrograms, sizeof firstPrograms, DESKTOP_PROGRAM_NAME " %.100s", isComingBack ? "" : systemSettings.startPrograms);
    startNextProgram();

    uint32_t lastFrame = 0;         // the last one this waited for
    uint32_t screenTime = 0;        // when that was, for WindowShown
    for (;;) {
        struct X51PollEntry entries[2 + CLIENT_LIMIT] = { { input, X51_POLL_READ, 0 }, { port, X51_POLL_READ, 0 } };
        for (int index = 0; index < CLIENT_LIMIT; index++) entries[2 + index] = (struct X51PollEntry){ clients[index].channel, X51_POLL_READ, 0 };
        int isAnimating = animate();
        int readyCount = x51Poll(entries, 2 + CLIENT_LIMIT, patience(isAnimating));
        if (readyCount < 0 && readyCount != -X51ErrorInterrupted) stopWith("waiting", readyCount);
        if (isStillStarting() && x51Milliseconds() - firstProgramStart >= FIRST_PROGRAM_PATIENCE) startNextProgram();
        if (keepsDesktopSoon && (int)(x51Milliseconds() - keepTime) >= 0) keepDesktop();
        if (readyCount > 0 && !keepsDesktopSoon) { keepsDesktopSoon = 1; keepTime = x51Milliseconds() + KEEP_MILLISECONDS; }
        if (readyCount > 0 && entries[0].ready) {
            struct X51InputEvent events[64];
            ssize_t byteCount = read(input, events, sizeof events);
            ssize_t count = byteCount / (ssize_t)sizeof events[0];
            for (ssize_t index = 0; index < count; index++) {
                if (index + 1 < count && joinScrolls(&events[index], &events[index + 1])) continue;
                handleInput(&events[index]);
            }
        }
        if (readyCount > 0) for (int index = 0; index < CLIENT_LIMIT; index++) if (entries[2 + index].ready && clients[index].channel >= 0) readClient(&clients[index]);
        if (readyCount > 0 && entries[1].ready) acceptClient(port);
        if (trial.isActive && (int)(x51Milliseconds() - trial.deadline) >= 0 && (!awaitsOwnSize || ownSizeMayCome())) { endTrial(); tellDisplay(); }
        considerScreens();
        int hidePointer = focused && isPresent(focused) && focused->client && focused->client->hidesPointer;
        if (hidePointer && isWhole(focused)) {      // it has one display, and hides the pointer only there
            Rectangle screen = screenOf(focused);
            hidePointer = pointerX >= screen.x && pointerX < screen.x + screen.width;
        }
        if (hidePointer != pointerIsHidden) { pointerIsHidden = hidePointer; setPointerImage(); }
        int hasNewPicture = !isEmpty(stale) || hasNewPage;
        showStale();
        for (int index = 0; index < windowCount; index++) if (windows[index]->owesShown && sendTo(windows[index], (struct WindowMessage){ .kind = WindowShown, .value = otherGlass.memory != NULL, .detail = screenTime })) windows[index]->owesShown = 0;
        for (int index = 0; index < windowCount; index++) if (windows[index]->watchesSight) tellSight(windows[index]);
        // No more often than the glass is refreshed; but if that has happened while this was drawn, the next picture is due already.
        uint32_t before = microseconds();
        if (hasNewPicture && otherGlass.memory) x51ControlDisplay(X51DisplayAwaitFlip, 0);      // the monitor itself says when
        else if (hasNewPicture || isAnimating) { int count = x51ControlDisplay(X51DisplayWaitForFrame, X51_DISPLAY_SINCE | lastFrame); if (count >= 0) lastFrame = (uint32_t)count; }
        uint32_t after = microseconds();
        if (after - before > 300) screenTime = after ? after : 1;       // it did wait, so the screen has only just begun
    }
}
