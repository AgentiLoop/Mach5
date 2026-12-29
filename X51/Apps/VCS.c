// VCS: original Atari 2600 prototype for X51. VCS [ROM], or VCS -c ROM FRAMES.
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "Toolkit.h"
#include "../VCS/VCS.h"

#define LIST_WIDTH 330
#define MARGIN 14
#define ROW_HEIGHT 24
#define PLAY_TOP 148
#define SCREEN_TOP 198
#define LAUNCHER_TOP 224
#define PICTURE_TOP 276
#define HINTS_HEIGHT 100
#define PADDLE_STEP 0.35             // of 255, for what a spinner or a trackball says at once
#define PADDLE_KEY_STEP 2.5          // for each look at a key that is held
#define PADDLE_REST 2500             // of 32767: a stick let go leaves the paddle where it is

typedef struct {
    char path[X51_LONGEST_PATH], title[116];
    int parent, depth, isFolder, isOpen;
    long size;
} Cartridge;
static Cartridge *cartridges;
static int cartridgeCount, cartridgeCapacity, chosenRow, topRow;
static VCS machine;
static Window *home, *window;
static Button *playButton, *homeButton;
static MenuItem *pauseItem, *resetItem, *listItem, *screenItem, *startItem;
static int isLoaded, isPaused;
static char cartridgePath[X51_LONGEST_PATH];
static uint32_t palette[256];
static uint64_t dueTime;
static unsigned dueRemainder;
static int soundDevice = -1;
enum { OriginalFrames, BlendedFrames, PersistentFrames };
static int videoMode = BlendedFrames;
static MenuItem *videoItems[3];
static uint8_t previousPicture[4][VCSWidth * VCSHeight];
static unsigned pictureSlot, pictureCount;
static uint32_t presentedPicture[VCSWidth * VCSHeight];
static const char *launcherPath;

static void saveLauncher(void) {
    FILE *file = fopen(launcherPath, "a");
    if (!file) { showNotice("VCS", "Cannot save the game's launcher configuration."); return; }
    fprintf(file, "\nfullscreen=%s\nvideo=%s\n", startItem->isChecked ? "yes" : "no",
        videoMode == OriginalFrames ? "original" : videoMode == BlendedFrames ? "blend" : "persist");
    int failed = ferror(file);
    if (fclose(file) || failed) showNotice("VCS", "Cannot save the game's launcher configuration.");
}

static uint64_t now(void) {
    struct X51Clock clock; x51ReadUptime(&clock);
    return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds;
}

// Deliberately approximate colors, not a palette copied from another emulator.
static void makePalette(void) {
    static const uint32_t hues[16] = { 0xFFFFFF,0xD8C040,0xE0A030,0xE07830,0xDC4848,0xC84080,0x9848C0,0x6850D0,
        0x4058D0,0x387CB8,0x389CA0,0x40A870,0x68A848,0x88A838,0xB0A838,0xC89040 };
    for (unsigned code = 0; code < 256; code++) {
        uint32_t hue = hues[code >> 4]; unsigned light = (code & 14) * 15 + 30;
        unsigned red = (hue >> 16) * light / 240, green = ((hue >> 8) & 255) * light / 240, blue = (hue & 255) * light / 240;
        if (!(code >> 4)) red = green = blue = (code & 14) * 255 / 14;
        palette[code] = bigEndian(0xFF000000u | red << 16 | green << 8 | blue);
    }
}

static int addCartridge(const char *path, const char *title, int parent, int depth, int folder, long size) {
    if (cartridgeCount == cartridgeCapacity) {
        Cartridge *grown = realloc(cartridges, (size_t)(cartridgeCapacity + 32) * sizeof *cartridges);
        if (!grown) return -1;
        cartridges = grown; cartridgeCapacity += 32;
    }
    int number = cartridgeCount++;
    Cartridge *one = &cartridges[number];
    *one = (Cartridge){ .parent = parent, .depth = depth, .isFolder = folder, .isOpen = 1, .size = size };
    strlcpy(one->path, path, sizeof one->path);
    strlcpy(one->title, title, sizeof one->title);
    if (!folder) {
        char *extension = strrchr(one->title, '.');
        if (extension) *extension = 0;
    }
    return number;
}

static int compareNames(const void *left, const void *right) { return strcasecmp(*(char *const *)left, *(char *const *)right); }

static void readFolder(const char *path, const char *title, int parent, int depth) {
    if (depth > 16) return;
    DIR *directory = opendir(path);
    if (!directory) return;
    int folder = addCartridge(path, title, parent, depth, 1, 0), count = 0;
    char **names = NULL;
    struct dirent *entry;
    if (folder < 0) { closedir(directory); return; }
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] == '.') continue;
        char **grown = realloc(names, (size_t)(count + 1) * sizeof *names);
        if (!grown) break;
        names = grown;
        names[count] = strdup(entry->d_name);
        if (!names[count]) break;
        count++;
    }
    closedir(directory);
    if (count) qsort(names, (size_t)count, sizeof *names, compareNames);
    for (int number = 0; number < count; number++) {
        char filePath[X51_LONGEST_PATH];
        int length = snprintf(filePath, sizeof filePath, "%s/%s", path, names[number]);
        if (length > 0 && length < (int)sizeof filePath) {
            const char *extension = strrchr(names[number], '.');
            if (extension && (strcasecmp(extension, ".bin") == 0 || strcasecmp(extension, ".a26") == 0)) {
                FILE *file = fopen(filePath, "rb");
                long size = -1;
                if (file) { if (fseek(file, 0, SEEK_END) == 0) size = ftell(file); fclose(file); }
                addCartridge(filePath, names[number], folder, depth + 1, 0, size);
            } else readFolder(filePath, names[number], folder, depth + 1);
        }
        free(names[number]);
    }
    free(names);
}

static int isVisible(int row) {
    for (int parent = cartridges[row].parent; parent >= 0; parent = cartridges[parent].parent) if (!cartridges[parent].isOpen) return 0;
    return 1;
}
static int visibleCount(void) { int count = 0; for (int row = 0; row < cartridgeCount; row++) count += isVisible(row); return count; }
static int rowAt(int position) {
    for (int row = 0; row < cartridgeCount; row++) if (isVisible(row) && position-- == 0) return row;
    return -1;
}
static int positionOf(int row) { int position = 0; for (int before = 0; before < row; before++) position += isVisible(before); return position; }
static int visibleRows(void) { return (window->height - 2 * MARGIN) / ROW_HEIGHT; }
static int isPlayable(int row) { const Cartridge *one = &cartridges[row]; return !one->isFolder && (one->size == 2048 || one->size == 4096 || one->size == 8192); }
static int canPlay(void) { return chosenRow >= 0 && chosenRow < cartridgeCount && isPlayable(chosenRow); }
// The cartridges that can be played in a row, itself or what is in that folder, and how many of them Game Changer shows. `paths` may be NULL.
static int gamesWithin(int row, const char **paths, int *shown) {
    int count = 0;
    *shown = 0;
    for (int number = 0; number < cartridgeCount; number++) {
        int around = number;
        while (around >= 0 && around != row) around = cartridges[around].parent;
        if (around < 0 || !isPlayable(number)) continue;
        if (paths) paths[count] = cartridges[number].path;
        count++;
        *shown += isInGameChanger("VCS", cartridges[number].path, 1);
    }
    return count;
}
// They are taken out only if every one is there.
static void switchLauncher(void) {
    const char **paths = calloc((size_t)cartridgeCount + 1, sizeof *paths);
    int shown, count = paths ? gamesWithin(chosenRow, paths, &shown) : 0;
    if (count && !showInGameChanger("VCS", paths, count, shown < count)) showNotice("VCS", "What Game Changer shows could not be kept.");
    free(paths);
    redrawWindow(window);
}
static int panelRight(void) { return (window->width < LIST_WIDTH + 468 ? window->width : LIST_WIDTH + 468) - MARGIN; }

// The folder right in the one with all, which is a section in Game Changer; -1: none is around this row.
static int sectionOf(int row) {
    while (row >= 0 && cartridges[row].parent >= 0 && cartridges[cartridges[row].parent].parent >= 0) row = cartridges[row].parent;
    return row >= 0 && cartridges[row].isFolder && cartridges[row].parent >= 0 ? row : -1;
}
static Rectangle picturePlace(void) { return (Rectangle){ LIST_WIDTH + MARGIN, PICTURE_TOP, panelRight() - LIST_WIDTH - MARGIN, FOLDER_PICTURE_HEIGHT }; }
static void showPicture(void) { redrawWindow(window); }
static int hasPicture(int row) { int shown; return row >= 0 && sectionOf(row) == row && gamesWithin(row, NULL, &shown); }

static void showItems(void) {
    if (!pauseItem) return;
    pauseItem->isDisabled = resetItem->isDisabled = listItem->isDisabled = !isLoaded;
    pauseItem->isChecked = isPaused;
    screenItem->isChecked = window != home;
    playButton->page = isLoaded || chosenRow < 0 || chosenRow >= cartridgeCount || cartridges[chosenRow].isFolder;
    redrawMenu(pauseItem->menu); redrawMenu(listItem->menu);
    redrawWindow(window);
}
static void chooseRow(int row) {
    if (row < 0 || row >= cartridgeCount) return;
    chosenRow = row;
    int position = positionOf(row), last = visibleCount() - visibleRows();
    if (position < topRow) topRow = position;
    if (position >= topRow + visibleRows()) topRow = position - visibleRows() + 1;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    showItems();
}
static void lookAgain(MenuItem *item) {
    if (isLoaded) return;
    char selected[X51_LONGEST_PATH] = "";
    if (chosenRow >= 0 && chosenRow < cartridgeCount) strlcpy(selected, cartridges[chosenRow].path, sizeof selected);
    cartridgeCount = 0; topRow = 0;
    readFolder("/Home/VCS", "My cartridges", -1, 0);
    chosenRow = cartridgeCount ? 0 : -1;
    for (int row = 0; row < cartridgeCount; row++) if (strcmp(cartridges[row].path, selected) == 0) { chosenRow = row; break; }
    if (!selected[0]) for (int row = 0; row < cartridgeCount; row++) if (!cartridges[row].isFolder) { chosenRow = row; break; }
    showItems();
}

static Button *prepareWindow(Window *made);
static void changeSize(Window *shown);
static void enterScreen(void) {
    if (window != home) return;
    struct X51DisplayInformation display = readDisplay();
    window = createWindow(home->title, (int)display.width, (int)display.height, WindowStyleWhole | WindowStyleStays);
    window->isAuxiliary = 1;
    tellServer(WindowPointerVisibility, "hidden");
    playButton = prepareWindow(window);
    changeSize(window); showItems();
}
static void leaveScreen(void) {
    stopRepeating(leaveScreen);
    if (window == home) return;
    Window *screen = window;
    window = home; playButton = homeButton;
    closeWindow(screen);
    tellServer(WindowPointerVisibility, "visible");
    machine.joystick = machine.switches = 255; machine.triggers[0] = 128;
    changeSize(window); showItems();
}
static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void switchStart(MenuItem *item) {
    startItem->isChecked = !startItem->isChecked;
    if (launcherPath) saveLauncher(); else saveSetting("VCS", "Full Screen", startItem->isChecked ? "yes" : "no");
    showItems();
}

static void clearPresentation(void) {
    dueRemainder = 0;
    pictureSlot = pictureCount = 0;
    memset(previousPicture, 0, sizeof previousPicture);
    for (size_t pixel = 0; pixel < VCSWidth * VCSHeight; pixel++) presentedPicture[pixel] = palette[0];
}

static void presentPicture(void) {
    memcpy(previousPicture[pictureSlot], machine.picture, sizeof machine.picture);
    if (pictureCount < 4) pictureCount++;
    for (size_t pixel = 0; pixel < sizeof machine.picture; pixel++) {
        uint32_t current = bigEndian(palette[machine.picture[pixel]]), result = current;
        if (videoMode == BlendedFrames) {
            uint32_t previous = bigEndian(palette[previousPicture[(pictureSlot + 3) % 4][pixel]]);
            result = ((current & 0x00FEFEFE) >> 1) + ((previous & 0x00FEFEFE) >> 1)
                + (current & previous & 0x00010101);
        } else if (videoMode == PersistentFrames) {
            // Keep the brightest whole color, not independently mixed RGB channels.
            unsigned brightest = 0;
            for (unsigned age = 0; age < pictureCount; age++) {
                uint32_t color = bigEndian(palette[previousPicture[(pictureSlot + 4 - age) % 4][pixel]]);
                unsigned light = 77 * ((color >> 16) & 255) + 150 * ((color >> 8) & 255) + 29 * (color & 255);
                if (age == 0 || light > brightest) { brightest = light; result = color; }
            }
        }
        presentedPicture[pixel] = bigEndian(0xFF000000u | result);
    }
    pictureSlot = (pictureSlot + 1) % 4;
}

static void switchVideo(MenuItem *item) {
    for (int mode = 0; mode < 3; mode++) if (item == videoItems[mode]) videoMode = mode;
    for (int mode = 0; mode < 3; mode++) videoItems[mode]->isChecked = mode == videoMode;
    if (launcherPath) saveLauncher(); else saveSetting("VCS", "Video Mode", videoMode == OriginalFrames ? "original" : videoMode == BlendedFrames ? "blend" : "persist");
    clearPresentation();
    if (isLoaded) presentPicture();
    redrawMenu(item->menu); redrawWindow(window);
}

static int loadCartridge(const char *path) {
    uint8_t bytes[8193];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    size_t size = fread(bytes, 1, sizeof bytes, file);
    int good = !ferror(file) && (size == 2048 || size == 4096 || size == 8192);
    fclose(file);
    if (!good || !vcsLoad(&machine, bytes, size)) return 0;
    isLoaded = 1; isPaused = 0; dueTime = now(); clearPresentation();
    strlcpy(cartridgePath, path, sizeof cartridgePath);
    if (window) {
        const char *title = strrchr(path, '/'); title = title ? title + 1 : path;
        for (int row = 0; row < cartridgeCount; row++) if (strcmp(cartridges[row].path, path) == 0) { chosenRow = row; title = cartridges[row].title; break; }
        retitleWindow(home, title); rememberWindow(home, cartridgePath);
        if (window != home) retitleWindow(window, title); else if (startItem->isChecked) enterScreen();
        showItems();
    }
    return 1;
}
static void chooseCartridge(const char *path) {
    if (path && *path && !loadCartridge(path)) {
        if (window != home) repeatEvery(1, leaveScreen);
        showNotice("VCS", "Cannot read this cartridge. Use a flat 2 KB / 4 KB or an 8 KB F8 ROM file.");
    }
}
static void openCartridge(MenuItem *item) {
    if (window != home) leaveScreen();
    askForText("Open cartridge", "Path of a 2 KB / 4 KB / 8 KB F8 ROM in X51 (or drop a file).", cartridgePath[0] ? cartridgePath : "/Home/VCS/", "Open", chooseCartridge);
}
static void play(Window *shown, Button *button) { if (canPlay()) chooseCartridge(cartridges[chosenRow].path); }
static void showGames(MenuItem *item) {
    isLoaded = 0; isPaused = 0; machine.stopped = 0; cartridgePath[0] = 0;
    retitleWindow(home, "VCS"); rememberWindow(home, "");
    if (window != home) retitleWindow(window, "VCS");
    showItems();
}
static void restart(MenuItem *item) { if (isLoaded) { vcsReset(&machine); isPaused = 0; dueTime = now(); clearPresentation(); showItems(); } }
static void pauseGame(MenuItem *item) { if (isLoaded) { isPaused = !isPaused; dueTime = now(); showItems(); } }
static void dropped(Window *shown, int x, int y, const char *payload) {
    char path[X51_LONGEST_PATH]; int left, top;
    if (!nextCarried(payload, &left, &top, path)) return;
    const char *extension = strrchr(path, '.');
    if (isLoaded || !extension || (strcasecmp(extension, ".svg") && strcasecmp(extension, ".png") && strcasecmp(extension, ".webp"))) { chooseCartridge(path); return; }
    // A picture for the section of what is chosen, or of the row it was dropped on.
    int position = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (x < LIST_WIDTH && y >= MARGIN && position < topRow + visibleRows() && rowAt(position) >= 0) chooseRow(rowAt(position));
    int section = sectionOf(chosenRow);
    if (!hasPicture(section)) { showNotice("VCS", "Choose the folder with cartridges that this picture is for, and drop it again."); return; }
    takeFolderPicture("VCS", cartridges[section].path, path, showPicture);
}
// What the keyboard holds, which goes with what the game controllers do. Bits as in `joystick`, whose lower half is the second player's.
static uint8_t heldKeys, keyFires, keySwitches;
static MenuItem *paddleItem;
static double paddlePlaces[2] = { 127, 127 };
static uint32_t paddleOwners[2];     // the numbers of the controllers that turn them: whichever is used first gets the first

static void releaseControls(Window *shown) { heldKeys = keyFires = keySwitches = 0; }

// The first controller is the first player's. With paddles, whatever turns, rolls or leans to a side turns one, and any button of it fires.
static int paddleOf(uint32_t number, int isUsed) {
    for (int side = 0; side < 2; side++) if (paddleOwners[side] == number) return side;
    for (int side = 0; side < 2 && isUsed; side++) if (!paddleOwners[side]) { paddleOwners[side] = number; return side; }
    return -1;
}
static void useControllers(void) {
    static struct { uint32_t number, held; int32_t turned; } before[X51_CONTROLLER_LIMIT];
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int count = x51ReadControllers(controllers, X51_CONTROLLER_LIMIT), player = 0, hasPaddles = paddleItem->isChecked;
    uint8_t held = heldKeys, fires = keyFires, switches = keySwitches, paddleFires = keyFires;
    int isMine = window->isFocused, isOwned[2] = { 0, 0 };
    for (int place = 0; place < count; place++) {
        const struct X51Controller *one = &controllers[place];
        if (!one->kind) { before[place].number = 0; continue; }
        int32_t way = one->turned[0] ? one->turned[0] : one->turned[2];
        int isNew = before[place].number != one->number, isPointer = one->kind == X51ControllerPointer;
        uint32_t pressed = isNew ? 0 : one->buttons & ~before[place].held;
        int32_t turned = isNew ? 0 : (int32_t)((uint32_t)way - (uint32_t)before[place].turned);
        before[place].number = one->number; before[place].held = one->buttons; before[place].turned = way;
        for (int side = 0; side < 2; side++) isOwned[side] |= paddleOwners[side] == one->number;
        if (!isMine) continue;
        const uint32_t both = 1u << X51ButtonSelect | 1u << X51ButtonStart;
        if (!isPointer && pressed >> X51ButtonGuide & 1) pauseGame(NULL);
        if (!isPointer && (one->buttons & both) == both && pressed & both) { showGames(NULL); return; }
        if (hasPaddles) {
            int leans = one->axes[X51AxisLeftX] > PADDLE_REST || one->axes[X51AxisLeftX] < -PADDLE_REST;
            uint32_t buttons = isPointer ? one->buttons : one->buttons & ((1u << X51ButtonSelect) - 1);
            int side = paddleOf(one->number, turned || leans || buttons);
            if (side < 0) continue;
            isOwned[side] = 1;
            if (turned) paddlePlaces[side] -= turned * PADDLE_STEP;
            else if (leans) paddlePlaces[side] = 127.5 - one->axes[X51AxisLeftX] * 127.5 / 32767;
            if (buttons) paddleFires |= (uint8_t)(1 << side);
        } else if (!isPointer && player < 2) {
            uint32_t ways = x51ControllerDirections(one) >> X51ButtonUp;        // up, down, left and right in both
            held |= (uint8_t)(ways << (player ? 0 : 4));
            if (one->buttons & ((1u << X51ButtonSelect) - 1)) fires |= (uint8_t)(1 << player);
            player++;
        }
        if (!isPointer) switches |= (one->buttons >> X51ButtonStart & 1) | (one->buttons >> X51ButtonSelect & 1) << 1;
    }
    for (int side = 0; side < 2 && count >= 0; side++) if (!isOwned[side]) paddleOwners[side] = 0;     // it was unplugged
    machine.hasPaddles = hasPaddles;
    if (hasPaddles) {
        if (heldKeys & 64) paddlePlaces[0] += PADDLE_KEY_STEP;
        if (heldKeys & 128) paddlePlaces[0] -= PADDLE_KEY_STEP;
        for (int side = 0; side < 2; side++) {
            if (paddlePlaces[side] < 0) paddlePlaces[side] = 0;
            if (paddlePlaces[side] > 255) paddlePlaces[side] = 255;
            machine.paddles[side] = (uint8_t)paddlePlaces[side];
        }
        held = (uint8_t)((paddleFires & 1) << 7 | (paddleFires >> 1 & 1) << 6);       // their buttons are where a joystick has right and left
        fires = 0;
    }
    machine.joystick = (uint8_t)~held;
    machine.switches = (uint8_t)~switches;
    for (int side = 0; side < 2; side++) machine.triggers[side] = fires >> side & 1 ? 0 : 128;
}
static void switchPaddles(MenuItem *item) {
    item->isChecked = !item->isChecked;
    paddlePlaces[0] = paddlePlaces[1] = 127;
    paddleOwners[0] = paddleOwners[1] = 0;
    saveSetting("VCS", "Paddles", item->isChecked ? "yes" : "no");
    redrawMenu(item->menu);
}
static void key(uint32_t usage, int pressed) {
    unsigned direction = usage == 0x52 ? 16 : usage == 0x51 ? 32 : usage == 0x50 ? 64 : usage == 0x4F ? 128 : 0;
    if (pressed) heldKeys |= (uint8_t)direction; else heldKeys &= (uint8_t)~direction;
    if (usage == 0x2C) keyFires = pressed != 0;
    unsigned console = usage == 0x1E ? 1 : usage == 0x1F ? 2 : 0;
    if (pressed) keySwitches |= (uint8_t)console; else keySwitches &= (uint8_t)~console;
}
static void toggleFolder(int row) { cartridges[row].isOpen = !cartridges[row].isOpen; chooseRow(row); }
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (shown != window || modifiers & X51_MODIFIER_COMMAND) return;
    if (usage == 0x29) { if (window != home) leaveScreen(); else showGames(NULL); return; }
    if (isLoaded) { if (usage == 0x13) pauseGame(NULL); else key(usage, 1); return; }
    if (chosenRow < 0) return;
    Cartridge *one = &cartridges[chosenRow];
    if (usage == 0x52 || usage == 0x51) chooseRow(rowAt(positionOf(chosenRow) + (usage == 0x52 ? -1 : 1)));
    else if (usage == 0x28) { if (one->isFolder) toggleFolder(chosenRow); else play(shown, playButton); }
    else if (usage == 0x4F) { if (one->isFolder && !one->isOpen) toggleFolder(chosenRow); else if (one->isFolder) chooseRow(rowAt(positionOf(chosenRow) + 1)); }
    else if (usage == 0x50) { if (one->isFolder && one->isOpen) toggleFolder(chosenRow); else chooseRow(one->parent); }
    else if (usage >= 0x04 && usage <= 0x1D) {
        for (int step = 1; step <= cartridgeCount; step++) {
            int row = (chosenRow + step) % cartridgeCount;
            if (isVisible(row) && (cartridges[row].title[0] | 32) == (int)('a' + usage - 0x04)) { chooseRow(row); break; }
        }
    }
}
static void keyReleased(Window *shown, uint32_t usage) { if (isLoaded && shown == window) key(usage, 0); }
static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static int lastRow = -1;
    static uint32_t lastClick;
    if (shown == window && !button && !isLoaded && hasPicture(chosenRow)) pressFolderPicture(picturePlace(), kind, x, y, "VCS", cartridges[chosenRow].path, showPicture);
    if (shown != window || kind != WindowButtonDown || button || isLoaded) return;
    if (x < LIST_WIDTH && y >= MARGIN) {
        int position = topRow + (y - MARGIN) / ROW_HEIGHT, row = rowAt(position);
        if (row < 0 || position >= topRow + visibleRows()) return;
        uint32_t time = x51Milliseconds();
        int isSecond = row == lastRow && time - lastClick < 400;
        lastRow = row; lastClick = time;
        int arrow = MARGIN + cartridges[row].depth * 16;
        if (cartridges[row].isFolder && (isSecond || (x >= arrow - 4 && x < arrow + 14))) { lastRow = -1; toggleFolder(row); return; }
        chooseRow(row);
        if (isSecond) play(shown, playButton);
    } else if (chosenRow >= 0 && !cartridges[chosenRow].isFolder && x >= LIST_WIDTH + MARGIN && x < panelRight() && y >= SCREEN_TOP && y < SCREEN_TOP + 26) {
        int wasFull = window != home;
        if (startItem->isChecked || !wasFull) switchStart(NULL);
        if (wasFull) repeatEvery(1, leaveScreen);
    } else if (chosenRow >= 0 && x >= LIST_WIDTH + MARGIN && x < panelRight() && y >= LAUNCHER_TOP && y < LAUNCHER_TOP + 26) switchLauncher();
}
static void scroll(Window *shown, int lines) {
    if (shown != window || isLoaded) return;
    int last = visibleCount() - visibleRows();
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(window);
}
static void changeSize(Window *shown) {
    if (shown != window) return;
    playButton->frame.width = panelRight() - playButton->frame.x;
    if (!isLoaded) chooseRow(chosenRow);
}

static void advance(void) {
    if (!isLoaded) { takeControllerKeys(window, 0x29); return; }
    useControllers();
    if (!isLoaded || isPaused || machine.stopped) return;
    uint64_t time = now();
    if (time < dueTime) return;
    int changed = 0;
    // Bounded chunks are not necessarily frames: charge only their actual CPU time.
    for (int chunk = 0; chunk < 4 && dueTime <= time; chunk++) {
        uint64_t before = machine.cycles;
        unsigned frame = machine.frames;
        int running = vcsRunFrame(&machine);
        uint64_t elapsed = (machine.cycles - before) * 1000000 + dueRemainder;
        dueTime += elapsed / 1193182;
        dueRemainder = (unsigned)(elapsed % 1193182);
        if (soundDevice >= 0 && machine.soundCount) {
            uint8_t bytes[sizeof machine.sound];
            int volume = systemSettings.volume * systemSettings.volume;
            for (unsigned sample = 0; sample < machine.soundCount; sample++) {
                uint16_t value = (uint16_t)(machine.sound[sample] * volume / 10000);
                bytes[sample * 2] = (uint8_t)(value >> 8);
                bytes[sample * 2 + 1] = (uint8_t)value;
            }
            write(soundDevice, bytes, machine.soundCount * 2);
        }
        machine.soundCount = 0;
        if (machine.frames != frame || !running || machine.line >= 524) {
            presentPicture();
            changed = 1;
        }
        if (!running) break;
    }
    if (dueTime + 100000 < time) dueTime = time;
    if (changed) redrawWindow(window);
}

static int paragraph(const Font *font, const Surface *surface, int left, int top, int right, const char *text, uint32_t color) {
    char line[256] = "";
    while (*text) {
        size_t length = strcspn(text, " "), before = strlen(line);
        if (before + length + 2 > sizeof line) break;
        snprintf(line + before, sizeof line - before, "%s%.*s", before ? " " : "", (int)length, text);
        if (before && textWidth(font, line) > right - left) {
            line[before] = 0; drawText(font, surface, left, top, line, color);
            top += font->cellHeight + 2;
            snprintf(line, sizeof line, "%.*s", (int)length, text);
        }
        text += length; text += *text == ' ';
    }
    drawText(font, surface, left, top, fittedText(font, line, right - left), color);
    return top + font->cellHeight + 2;
}
static void drawHints(const Surface *surface, int left, int right) {
    const struct { const char *key, *meaning; } hints[] = { { "Arrows", "Move" }, { "Space", "Fire" }, { "1", "Reset" }, { "2", "Select" }, { "P", "Pause" }, { "Esc", window == home ? "Back to the list" : "Leave full screen" } };
    int x = left, top = window->height - HINTS_HEIGHT + 14;
    fill(surface, left, top - 9, right - left, 1, 0xFF2C394E);
    for (size_t number = 0; number < sizeof hints / sizeof hints[0]; number++) {
        int keyWidth = textWidth(&smallFont, hints[number].key) + 12, width = keyWidth + 6 + textWidth(&smallFont, hints[number].meaning);
        if (keyWidth < 20) { width += 20 - keyWidth; keyWidth = 20; }
        if (x > left && x + width > right) { x = left; top += 25; }
        fill(surface, x, top, keyWidth, 20, COLOR_EDGE)->cornerRadius = 5;
        drawGradient(surface, x + 1, top + 1, keyWidth - 2, 17, 0xFF3D4D67, 0xFF2A374C)->cornerRadius = 4;
        drawText(&smallFont, surface, x + (keyWidth - textWidth(&smallFont, hints[number].key)) / 2, top + (19 - smallFont.cellHeight) / 2, hints[number].key, COLOR_INK);
        drawText(&smallFont, surface, x + keyWidth + 6, top + (20 - smallFont.cellHeight) / 2, hints[number].meaning, COLOR_INK_QUIET);
        x += width + 12;
    }
}
static void drawPlayButton(const Surface *surface, const Button *button, double centerX, double centerY) {
    Rectangle frame = button->frame;
    int isSunk = button->isPressed && button->isUnderPointer, width = textWidth(&boldFont, button->label) + 20;
    double left = centerX - width / 2.0;
    drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, isSunk ? 0xFF2A5E99 : button->isUnderPointer ? 0xFF6BB0F5 : COLOR_ACCENT, isSunk ? 0xFF3A78BC : button->isUnderPointer ? 0xFF3A7FCB : 0xFF2F6DB3)->cornerRadius = 6;
    for (int step = 0; step <= 8; step++) drawLine(surface, left + step, centerY - 5 + step * 5 / 8.0, left + step, centerY + 5 - step * 5 / 8.0, 1.6, 0xFFFFFFFF);
    drawText(&boldFont, surface, (int)left + 20, (int)centerY - boldFont.cellHeight / 2, button->label, 0xFFFFFFFF);
}
static void drawSwitch(const Surface *surface, int left, int right, int top, const char *title, int isOn) {
    drawText(&smallFont, surface, left + 12, top + (26 - smallFont.cellHeight) / 2, title, COLOR_INK);
    int switchLeft = right - 48, switchTop = top + 3;
    fill(surface, switchLeft, switchTop, 38, 20, COLOR_EDGE)->cornerRadius = 10;
    drawGradient(surface, switchLeft + 1, switchTop + 1, 36, 18, isOn ? 0xFFC07F2A : 0xFF1F2A3B, isOn ? 0xFFF2B95A : 0xFF3A4A62)->cornerRadius = 9;
    drawGradient(surface, switchLeft + (isOn ? 20 : 2), switchTop + 2, 16, 16, 0xFFFFFFFF, 0xFFC3CEDC)->cornerRadius = 8;
}
static void drawCard(const Surface *surface, int left, int right, int top, int height) {
    fill(surface, left, top - 1, right - left, height + 2, COLOR_EDGE)->cornerRadius = 8;
    fill(surface, left + 1, top, right - left - 2, height, 0xFF212C3E)->cornerRadius = 7;
}
static void drawList(Window *shown) {
    const Surface *surface = &shown->surface;
    int left = LIST_WIDTH + MARGIN, right = panelRight();
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    fill(surface, 0, 0, LIST_WIDTH, shown->height, 0xFF131B27);
    fill(surface, LIST_WIDTH, 0, 1, shown->height, COLOR_EDGE);
    for (int position = topRow; position < topRow + visibleRows(); position++) {
        int row = rowAt(position);
        if (row < 0) break;
        Cartridge *one = &cartridges[row];
        int top = MARGIN + (position - topRow) * ROW_HEIGHT, x = MARGIN + one->depth * 16;
        uint32_t ink = row == chosenRow ? 0xFFFFFFFF : isPlayable(row) && !isInGameChanger("VCS", one->path, 1) ? COLOR_INK_QUIET : COLOR_INK;
        if (row == chosenRow) fill(surface, 6, top, LIST_WIDTH - 12, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
        if (one->isFolder) {
            double middle = top + ROW_HEIGHT / 2.0;
            if (one->isOpen) { drawLine(surface, x, middle - 2, x + 4, middle + 2, 1.6, ink); drawLine(surface, x + 4, middle + 2, x + 8, middle - 2, 1.6, ink); }
            else { drawLine(surface, x + 2, middle - 4, x + 6, middle, 1.6, ink); drawLine(surface, x + 6, middle, x + 2, middle + 4, 1.6, ink); }
            fill(surface, x + 14, top + 6, 7, 5, 0xFFF2B95A)->cornerRadius = 1;
            fill(surface, x + 14, top + 8, 15, 10, 0xFF7CC3E6)->cornerRadius = 2;
            x += 34;
        }
        drawText(&smallFont, surface, x, top + (ROW_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, one->title, LIST_WIDTH - MARGIN - x), ink);
    }
    if (chosenRow < 0) { paragraph(&boldFont, surface, left, MARGIN, right, "There are no cartridges yet", COLOR_INK); return; }
    Cartridge *one = &cartridges[chosenRow];
    int top = paragraph(&boldFont, surface, left, MARGIN, right, one->title, COLOR_INK) + 8, shownCount, count = gamesWithin(chosenRow, NULL, &shownCount);
    char line[80];
    if (one->isFolder) {
        if (count) {
            snprintf(line, sizeof line, "%d of %d shown in Game Changer", shownCount, count);
            drawText(&smallFont, surface, left, LAUNCHER_TOP - 6 - smallFont.cellHeight, line, COLOR_INK_QUIET);
            drawCard(surface, left, right, LAUNCHER_TOP, 26);
            drawSwitch(surface, left, right, LAUNCHER_TOP, "Show all in Game Changer", shownCount == count);
            if (hasPicture(chosenRow)) drawFolderPicture(surface, picturePlace(), "VCS", one->path, "atari-arcade");
        }
        top = paragraph(&smallFont, surface, left, top, right, "Folder", COLOR_INK_QUIET) + 8;
        top = paragraph(&smallFont, surface, left, top, right, one->path, COLOR_INK_QUIET) + 8;
        paragraph(&smallFont, surface, left, top, right, "Return opens or closes this folder. Add .bin or .a26 cartridges to /Home/VCS and choose Look Again.", COLOR_INK);
        return;
    }
    snprintf(line, sizeof line, "Cartridge: %ld bytes", one->size);
    top = paragraph(&smallFont, surface, left, top, right, "Atari 2600 / NTSC", COLOR_INK_QUIET);
    top = paragraph(&smallFont, surface, left, top, right, line, COLOR_INK);
    paragraph(&smallFont, surface, left, top, right, "6507 CPU, TIA video, RIOT", COLOR_INK_QUIET);
    if (!canPlay()) paragraph(&smallFont, surface, left, PLAY_TOP, right, "Unsupported cartridge size. Only flat 2 KB / 4 KB or 8 KB F8 ROMs can play.", COLOR_ACCENT_WARM);
    drawCard(surface, left, right, SCREEN_TOP, count ? 52 : 26);
    drawSwitch(surface, left, right, SCREEN_TOP, "Full screen", startItem->isChecked || window != home);
    if (count) {
        fill(surface, left + 10, LAUNCHER_TOP, right - left - 20, 1, 0xFF2C394E);
        drawSwitch(surface, left, right, LAUNCHER_TOP, "Show in Game Changer", shownCount == count);
    }
    top = 276;
    top = paragraph(&smallFont, surface, left, top, right, "NTSC video with frame blending and two-channel TIA sound.", COLOR_INK_QUIET) + 12;
    setClip((Rectangle){ left, top, right - left, shown->height - HINTS_HEIGHT - top });
    paragraph(&smallFont, surface, left, top, right, one->path, COLOR_INK_QUIET);
    clearClip(); drawHints(surface, left, right);
}
static void draw(Window *shown) {
    const Surface *surface = &shown->surface;
    if (shown != window) { fill(surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }
    if (!isLoaded) { drawList(shown); return; }
    fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    finishDrawing();
    int scale = surface->scale, width = shown->width * scale, available = shown->height * scale;
    int factor = width / (VCSWidth * 2);
    if (factor > available / VCSHeight) factor = available / VCSHeight;
    if (factor > 0) {
        int left = (width - VCSWidth * 2 * factor) / 2, top = (available - VCSHeight * factor) / 2;
        for (int y = 0; y < VCSHeight * factor; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)surface->memory + (size_t)(top + y) * surface->bytesPerRow) + left;
            for (int x = 0; x < VCSWidth * 2 * factor; x++) row[x] = presentedPicture[(y / factor) * VCSWidth + x / (2 * factor)];
        }
    }
    if (machine.stopped || isPaused) {
        char status[128];
        if (machine.stopped) snprintf(status, sizeof status, "Unsupported opcode $%02X at $%04X", machine.stoppedOpcode, machine.stoppedAt);
        else strlcpy(status, "Paused", sizeof status);
        int textLeft = (shown->width - textWidth(&boldFont, status)) / 2;
        fill(surface, textLeft - 16, shown->height / 2 - 20, textWidth(&boldFont, status) + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
        drawText(&boldFont, surface, textLeft, shown->height / 2 - boldFont.cellHeight / 2, status, COLOR_INK);
    }
}
static Button *prepareWindow(Window *made) {
    made->draw = draw; made->keyPressed = keyPressed; made->keyReleased = keyReleased;
    made->focusChanged = releaseControls; made->dropped = dropped;
    made->pointerEvent = usePointer; made->scrolled = scroll; made->resized = changeSize;
    Button *button = addButton(made, LIST_WIDTH + MARGIN, PLAY_TOP, made->width - LIST_WIDTH - 2 * MARGIN, 36, "Play", play);
    button->drawSign = drawPlayButton;
    return button;
}
static int launcherOptions(const char *path, char *rom, size_t capacity, int *fullScreen, int *video) {
    FILE *file = fopen(path, "r");
    if (!file) { perror(path); return 0; }
    char line[X51_LONGEST_PATH + 128];
    while (fgets(line, sizeof line, file)) {
        line[strcspn(line, "\r\n")] = 0;
        char *value = strchr(line, '=');
        if (!value || line[0] == '#') continue;
        *value++ = 0;
        if (!strcmp(line, "game")) { if (strlcpy(rom, value, capacity) >= capacity) goto invalid; }
        else if (!strcmp(line, "fullscreen")) {
            if (strcmp(value, "yes") && strcmp(value, "no")) goto invalid;
            *fullScreen = !strcmp(value, "yes");
        } else if (!strcmp(line, "video")) {
            if (!strcmp(value, "original")) *video = OriginalFrames;
            else if (!strcmp(value, "blend")) *video = BlendedFrames;
            else if (!strcmp(value, "persist")) *video = PersistentFrames;
            else goto invalid;
        }
    }
    int good = !ferror(file) && rom[0];
    fclose(file);
    if (!good) fprintf(stderr, "VCS: configuration needs game=ROM\n");
    return good;
invalid:
    fclose(file); fprintf(stderr, "VCS: invalid launcher configuration\n"); return 0;
}

static void openWanted(const char *wanted, int configureOnly) {
    int row;
    for (row = 0; row < cartridgeCount; row++) if (!strcmp(cartridges[row].path, wanted)) break;
    if (row == cartridgeCount) {
        FILE *file = fopen(wanted, "rb");
        long size = file && fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
        if (file) fclose(file);
        const char *title = strrchr(wanted, '/');
        row = addCartridge(wanted, title ? title + 1 : wanted, -1, 0, 0, size);
    }
    chooseRow(row);
    if (!configureOnly) chooseCartridge(wanted);
}

// Game Changer wants this program, and maybe a game, while it is running: its letter and the path of the game's configuration.
// The channel stays open, so that it hears when this program ends.
static void hearLauncher(int port) {
    static int channel = -1;
    static char request[1 + X51_LONGEST_PATH], path[X51_LONGEST_PATH];
    int came = x51AcceptPort(port, 0);
    if (came < 0) return;
    if (channel >= 0) close(channel);
    channel = came;
    struct X51PollEntry entry = { channel, X51_POLL_READ, 0 };
    if (x51Poll(&entry, 1, 500) <= 0 || read(channel, request, sizeof request) != sizeof request || request[X51_LONGEST_PATH] || !request[0]) return;
    char rom[X51_LONGEST_PATH] = "";
    int screen = -1, video = -1, configureOnly = request[0] == 'c';
    if (!launcherOptions(request + 1, rom, sizeof rom, &screen, &video)) { showNotice("VCS", "Cannot read the game's launcher configuration."); return; }
    int isPlayed = isLoaded && !strcmp(cartridgePath, rom);
    if (isPlayed && !configureOnly) return;
    strlcpy(path, request + 1, sizeof path);
    launcherPath = path;
    if (screen >= 0) startItem->isChecked = screen;
    if (video >= 0) videoMode = video;
    for (int mode = 0; mode < 3; mode++) videoItems[mode]->isChecked = mode == videoMode;
    redrawMenu(videoItems[0]->menu);
    if (configureOnly || !startItem->isChecked) leaveScreen();
    if (!isPlayed) {
        if (configureOnly) showGames(NULL);
        openWanted(rom, configureOnly);
    }
    showItems();
    raiseWindow(window);
}

int main(int count, char **arguments) {
    if (count == 2 && (!strcmp(arguments[1], "--list-games") || !strcmp(arguments[1], "--list-launcher-games"))) {
        int isForLauncher = !strcmp(arguments[1], "--list-launcher-games");     // what it is to show, with the folder it is in and that one's picture
        readFolder("/Home/VCS", "My cartridges", -1, 0);
        for (int row = 0; row < cartridgeCount; row++) {
            Cartridge *one = &cartridges[row];
            if (!isPlayable(row) || strpbrk(one->path, "\t\r\n") || strpbrk(one->title, "\t\r\n")) continue;
            if (!isForLauncher) printf("%s\t%s\n", one->path, one->title);
            else if (isInGameChanger("VCS", one->path, 1)) {
                int section = sectionOf(row);
                char picture[X51_LONGEST_PATH];
                if (section < 0 || strpbrk(cartridges[section].path, "\t\r\n")) { printf("%s\t%s\n", one->path, one->title); continue; }
                folderPicture("VCS", cartridges[section].path, "atari-arcade", picture);
                printf("%s\t%s\t%s\t%s\n", one->path, one->title, cartridges[section].path, picture);
            }
        }
        return 0;
    }
    char configuredROM[X51_LONGEST_PATH] = "";
    int configuredScreen = -1, configuredVideo = -1, configureOnly = 0;
    const char *wanted = count == 2 ? arguments[1] : NULL;
    if (count == 3 && (!strcmp(arguments[1], "--config") || !strcmp(arguments[1], "--configure"))) {
        configureOnly = !strcmp(arguments[1], "--configure");
        if (!launcherOptions(arguments[2], configuredROM, sizeof configuredROM, &configuredScreen, &configuredVideo)) return 2;
        wanted = configuredROM;
        launcherPath = arguments[2];
    }

    if (count > 1 && strcmp(arguments[1], "-c") == 0) {
        if (count != 4) { fprintf(stderr, "usage: VCS -c ROM FRAMES\n"); return 2; }
        char *end; long frames = strtol(arguments[3], &end, 10);
        if (*end || frames < 1 || frames > 36000) { fprintf(stderr, "VCS: frames must be 1..36000\n"); return 2; }
        if (!loadCartridge(arguments[2])) { fprintf(stderr, "VCS: expected a readable flat 2 KB / 4 KB or 8 KB F8 cartridge\n"); return 1; }
        for (long frame = 0; frame < frames; frame++) if (!vcsRunFrame(&machine)) {
            fprintf(stderr, "VCS: unsupported opcode $%02X at $%04X\n", machine.stoppedOpcode, machine.stoppedAt); return 1;
        }
        uint32_t checksum = 2166136261u;
        for (size_t byte = 0; byte < sizeof machine.picture; byte++) checksum = (checksum ^ machine.picture[byte]) * 16777619u;
        printf("VCS: %ld frame steps, %u VSYNC, picture %08x\n", frames, machine.frames, (unsigned)checksum);
        return 0;
    }
    if ((!configuredROM[0] && count > 2) || (count == 2 && arguments[1][0] == '-')) {
        fprintf(stderr, "usage: VCS [ROM] | --list-games | --config FILE | --configure FILE | -c ROM FRAMES\n"); return 2;
    }
    startApplication("VCS"); makePalette();
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    mkdir("/Home/VCS", 0755); lookAgain(NULL);
    home = window = createWindow("VCS", 720, 600, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 660; home->smallestHeight = 540; home->fillWanted = fillScreen;
    homeButton = playButton = prepareWindow(home);
    rememberWindow(home, ""); watchDisplay(takeDisplay);
    Menu *menu = createMainMenu("VCS", "An original Atari 2600 prototype. No GPL emulator code. NTSC, 2 KB / 4 KB or 8 KB F8 ROMs; two-channel TIA sound."), *game = addSubmenu(menu, "Game");
    pauseItem = addMenuItem(game, "Pause", 'p', pauseGame);
    resetItem = addMenuItem(game, "Reset", 'r', restart);
    screenItem = addMenuItem(game, "Full Screen", 'f', switchScreen);
    startItem = addMenuItem(game, "Start in Full Screen", 0, switchStart);
    char setting[16];
    startItem->isChecked = loadSetting("VCS", "Full Screen", setting, sizeof setting) > 0 && setting[0] == 'y';
    if (configuredScreen >= 0) startItem->isChecked = configuredScreen;
    paddleItem = addMenuItem(game, "Paddles", 0, switchPaddles);
    paddleItem->isChecked = loadSetting("VCS", "Paddles", setting, sizeof setting) > 0 && setting[0] == 'y';
    Menu *video = addSubmenu(menu, "Video");
    videoItems[OriginalFrames] = addMenuItem(video, "Original frames", 0, switchVideo);
    videoItems[BlendedFrames] = addMenuItem(video, "Blend two frames", 0, switchVideo);
    videoItems[PersistentFrames] = addMenuItem(video, "Anti-flicker (4 frames)", 0, switchVideo);
    if (loadSetting("VCS", "Video Mode", setting, sizeof setting) > 0) {
        if (strcmp(setting, "original") == 0) videoMode = OriginalFrames;
        else if (strcmp(setting, "persist") == 0) videoMode = PersistentFrames;
    }
    if (configuredVideo >= 0) videoMode = configuredVideo;
    videoItems[videoMode]->isChecked = 1;
    listItem = addMenuItem(menu, "All Games", 'g', showGames);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Open cartridge...", 'o', openCartridge);
    addMenuItem(menu, "Quit", 'q', quitProgram); showMainMenu(menu); showItems();
    if (wanted) {
        int file = open(wanted, O_RDONLY);
        if (file < 0) { perror(wanted); return 1; }
        close(file);
        openWanted(wanted, configureOnly);
    }
    int port = x51PublishPort("VCS");
    if (port >= 0) watchDescriptor(port, hearLauncher);
    repeatEvery(8, advance); runApplication(); return 0;
}
