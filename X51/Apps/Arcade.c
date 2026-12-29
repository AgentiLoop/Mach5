// Arcade: plays the games of arcade boards from their chips. The boards are in X51/Arcade, the games
// they know in /System/Arcade/Games. Chips are looked for in /Home/Arcade,
// in any folders and .zip archives there, whatever their names are; the list shows the games under those.
//   Arcade [GAME]                 the window, with the game if one is named
//   Arcade -l                     says which games are complete, and which files belong to none
//   Arcade -t                     the folders and archives with their games
//   Arcade -c GAME PICTURES       plays without a window or anybody at it; the last picture's checksum and the time it took
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Arcade.h"
#include "Archive.h"
#include "Toolkit.h"

#define SYSTEM_FOLDER "/System/Arcade"
#define OWN_FOLDER "/Home/Arcade"
#define ROW_HEIGHT 24
#define LIST_WIDTH 330
#define MARGIN 14
#define INDENT 16
#define LONGEST_OPEN_LIST 2048  // bytes of the setting that says which folders are open
#define WIDEST_PANEL 440        // beside the list, however wide the window is
#define PLAY_TOP 148            // from here on what is beside the list stays where it is, whatever game is chosen
#define SCREEN_TOP 198          // the option for the full screen
#define LAUNCHER_TOP 224        // whether Game Changer shows it, or all in a folder
#define PICTURE_TOP 276         // of a folder: its picture in Game Changer
#define SWITCHES_TOP 276        // the switches inside the cabinet
#define OPTION_HEIGHT 26
#define HINTS_HEIGHT 72         // the keys, along the bottom
#define SHORTEST_HOLD 4         // pictures: how long a game sees a key that was only touched
#define MOST_PICTURES_AT_ONCE 4 // when the time for more has passed, they are left out

enum { KeyA = 0x04, KeyC = 0x06, KeyD = 0x07, KeyP = 0x13, KeyQ = 0x14, KeyR = 0x15, KeyS = 0x16, KeyW = 0x1A, KeyX = 0x1B, KeyZ = 0x1D, Key1 = 0x1E, Key2 = 0x1F, Key5 = 0x22, Key6 = 0x23, Key9 = 0x26,
       KeyReturn = 0x28, KeyEscape = 0x29, KeySpace = 0x2C, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

static Collection collection;
static Game **shownGames;       // those that are complete, by title
static int shownCount, unknownCount;
typedef enum { RowPlace, RowGame, RowUnknown } RowKind;     // RowUnknown: the files nobody knows, last
typedef struct { RowKind kind; int depth, place; Game *game; } Row;     // place: of a game, the one it is listed under
static Row *rows;               // what is to be seen of the tree
static int rowCount, rowCapacity, chosenRow, topRow;
enum { NoOption = -3, ScreenOption = -2, LauncherOption = -1 };  // the others are the numbers of switches
static int optionUnderPointer = NoOption;
static uint8_t *openPlaces;     // for each place whether what is in it is shown
static Window *home, *window;   // the ordinary one, and the one in use: that, or one that is the whole screen
static Button *homeButton, *playButton;     // of each of them
static MenuItem *screenItem, *startItem, *pauseItem, *soundItem, *listItem, *resetItem, *coinItem, *expandItem, *compressItem;

static Board *board;            // NULL while the list is shown
static Game *game;
static int isNewScene;
// The board runs in a thread of its own, which is on time whatever the window waits for. These are for both threads.
static pthread_t boardThread;
static _Atomic int isPaused, isLeaving, wantsReset, soundVolume;
static _Atomic int hasKeys;         // whether the window in use has the focus: only then controllers are for it
static _Atomic uint32_t pictureCount, heldActions, touchedAt[ActionCount];
static pthread_mutex_t pictureLock;
static pthread_cond_t pictureCame;
static uint32_t *pictures[3];   // the one being filled, the last that is whole, and the one the window has
static int isPictureNew;
static int soundDevice = -1;

// MARK: The games there are

static int compareGames(const void *left, const void *right) {
    const Game *first = *(Game *const *)left, *second = *(Game *const *)right;
    int order = strcasecmp(first->title, second->title);
    return order ? order : strcmp(first->name, second->name);
}

static void findGames(void) {
    readGames(&collection, SYSTEM_FOLDER "/Games");
    readGames(&collection, OWN_FOLDER "/Games");
    findFiles(&collection, OWN_FOLDER);
    matchFiles(&collection);
    shownGames = calloc((size_t)collection.gameCount + 1, sizeof *shownGames);
    for (int number = 0; shownGames && number < collection.gameCount; number++) if (!collection.games[number].missingCount && collection.games[number].chipCount) shownGames[shownCount++] = &collection.games[number];
    if (shownGames) qsort(shownGames, (size_t)shownCount, sizeof *shownGames, compareGames);
    for (int number = 0; number < collection.fileCount; number++) if (!collection.files[number].isKnown) unknownCount++;
}

// MARK: The tree of folders and archives

static void addRow(Row row) {
    if (rowCount == rowCapacity) {
        Row *grown = realloc(rows, (size_t)(rowCapacity + 64) * sizeof *rows);
        if (!grown) return;
        rows = grown;
        rowCapacity += 64;
    }
    rows[rowCount++] = row;
}

static int isWithin(int place, int around) { while (place >= 0 && place != around) place = collection.places[place].parent; return place >= 0; }

// Those with games or files, not the folders that are only parts of another one's games.
static int isInTree(int place) {
    if (collection.places[place].parent < 0) return 0;
    for (int other = 0; other < collection.placeCount; other++) if (collection.places[other].isSet && isWithin(other, place)) return 1;
    return 0;
}

static int comparePlaces(const void *left, const void *right) {
    const Place *first = &collection.places[*(const int *)left], *second = &collection.places[*(const int *)right];
    int order = strcasecmp(first->name, second->name);
    return order ? order : strcmp(first->path, second->path);
}

static void addPlaces(const int *parents, int parentCount, int depth, int showsAll) {
    int *inner = malloc((size_t)collection.placeCount * sizeof *inner + 1), count = 0;
    if (!inner) return;
    for (int place = 0; place < collection.placeCount; place++) for (int number = 0; number < parentCount; number++) {
        if (collection.places[place].parent == parents[number] && isInTree(place)) inner[count++] = place;
    }
    if (count) qsort(inner, (size_t)count, sizeof *inner, comparePlaces);
    for (int number = 0; number < count; number++) {
        addRow((Row){ RowPlace, depth, inner[number], NULL });
        if (showsAll || openPlaces[inner[number]]) addPlaces(&inner[number], 1, depth + 1, showsAll);
    }
    free(inner);
    for (int number = 0; number < collection.listedCount; number++) for (int parent = 0; parent < parentCount; parent++) {
        if (collection.listed[number].place == parents[parent]) addRow((Row){ RowGame, depth, parents[parent], collection.listed[number].game });
    }
}

// What is in the two folders where chips are looked for stands side by side.
static void makeRows(int showsAll) {
    int roots[2], count = 0;
    rowCount = 0;
    for (int place = 0; place < collection.placeCount && count < 2; place++) if (collection.places[place].parent < 0) roots[count++] = place;
    addPlaces(roots, count, 0, showsAll);
    if (unknownCount) addRow((Row){ RowUnknown, 0, -1, NULL });
}

static void saveOpenPlaces(void) {
    char text[LONGEST_OPEN_LIST] = "";
    for (int place = 0; place < collection.placeCount; place++) {
        const char *path = collection.places[place].path;
        if (!openPlaces[place] || strlen(text) + strlen(path) + 2 > sizeof text) continue;
        strlcat(text, path, sizeof text);
        strlcat(text, "\n", sizeof text);
    }
    saveSetting("Arcade", "Open", text);
}

// As they were the last time. At first one that is alone is open, as nobody would want it closed.
static void loadOpenPlaces(void) {
    static char text[LONGEST_OPEN_LIST];
    openPlaces = calloc((size_t)collection.placeCount + 1, 1);
    if (!openPlaces) { fprintf(stderr, "Arcade: out of memory\n"); exit(1); }
    if (loadSetting("Arcade", "Open", text, sizeof text) >= 0) {
        for (char *line = text, *end; (end = strchr(line, '\n')); line = end + 1) {
            *end = 0;
            for (int place = 0; place < collection.placeCount; place++) if (strcmp(collection.places[place].path, line) == 0) openPlaces[place] = 1;
        }
    }
    makeRows(0);
    if (!text[0] && rowCount == 1 + (unknownCount > 0) && rows[0].kind == RowPlace) { openPlaces[rows[0].place] = 1; makeRows(0); }
}

static void openPlace(int row, int opens) {
    openPlaces[rows[row].place] = (uint8_t)opens;
    saveOpenPlaces();
    makeRows(0);
}

// The folder or archive that is chosen, or that the chosen game is listed under; -1: none.
static int chosenPlace(void) { return chosenRow < rowCount && rows[chosenRow].kind != RowUnknown ? rows[chosenRow].place : -1; }
static int canExpand(void) { int place = chosenPlace(); return !board && place >= 0 && collection.places[place].isArchive && !collection.places[collection.places[place].parent].isArchive; }
static int canCompress(void) { int place = chosenPlace(); return !board && place >= 0 && !collection.places[place].isArchive && collection.places[place].parent >= 0; }
static void showPlaceItems(void) {
    int expands = canExpand(), compresses = canCompress();
    if (expandItem->isDisabled == !expands && compressItem->isDisabled == !compresses) return;
    expandItem->isDisabled = !expands;
    compressItem->isDisabled = !compresses;
    redrawMenu(expandItem->menu);
}

// Others' copies of a game, which their maker says, are not in Game Changer unless somebody wants them there.
static int isShownInLauncher(const Game *one) { return isInGameChanger("Arcade", one->name, strncmp(one->maker, "bootleg", 7) && strncmp(one->maker, "hack", 4)); }

// The games in a folder or an archive, and how many of them Game Changer shows. `names` may be NULL.
static int gamesWithin(int place, const char **names, int *shown) {
    int count = 0;
    *shown = 0;
    for (int number = 0; number < collection.listedCount; number++) {
        if (!isWithin(collection.listed[number].place, place)) continue;
        if (names) names[count] = collection.listed[number].game->name;
        count++;
        *shown += isShownInLauncher(collection.listed[number].game);
    }
    return count;
}

// The folder or archive right in one of those that are looked through, which is a section in Game Changer; -1: none is around.
static int sectionOf(int place) {
    while (place >= 0 && collection.places[place].parent >= 0 && collection.places[collection.places[place].parent].parent >= 0) place = collection.places[place].parent;
    return place >= 0 && collection.places[place].parent >= 0 ? place : -1;
}
static int isPacMan(const Game *one);
static const char *usualPicture(int section) {
    for (int number = 0; number < collection.listedCount; number++) if (isWithin(collection.listed[number].place, section) && !isPacMan(collection.listed[number].game)) return "arcade";
    return "pacman";
}
static void showPicture(void) { redrawWindow(window); }

static Game *chosenGame(void) { return chosenRow < rowCount && rows[chosenRow].kind == RowGame ? rows[chosenRow].game : NULL; }

// A game's switches are kept as a digit for each.
static void loadSwitches(Game *one) {
    char text[64];
    int length = loadSetting("Arcade", one->name, text, sizeof text);
    for (int number = 0; number < length && number < one->controls->switchCount; number++) {
        int setting = text[number] - '0';
        if (setting >= 0 && setting < one->controls->switches[number].settingCount) one->chosen[number] = setting;
    }
}
static const char *launcherPath;
static Game *launcherGame;
static void saveLauncher(void) {
    FILE *file = fopen(launcherPath, "a");
    if (!file) { showNotice("Arcade", "Cannot save the game's launcher configuration."); return; }
    fprintf(file, "\nfullscreen=%s\nsound=%s\nswitches=", startItem->isChecked ? "yes" : "no", soundItem->isChecked ? "yes" : "no");
    for (int number = 0; number < launcherGame->controls->switchCount && number < 63; number++) fputc('0' + launcherGame->chosen[number], file);
    fputc('\n', file);
    int failed = ferror(file);
    if (fclose(file) || failed) showNotice("Arcade", "Cannot save the game's launcher configuration.");
}
static void saveSwitches(const Game *one) {
    if (launcherPath && one == launcherGame) { saveLauncher(); return; }
    char text[64];
    int count = one->controls->switchCount < 63 ? one->controls->switchCount : 63;
    for (int number = 0; number < count; number++) text[number] = (char)('0' + one->chosen[number]);
    text[count] = 0;
    saveSetting("Arcade", one->name, text);
}

// MARK: Playing

static int64_t now(void) { struct X51Clock clock; x51ReadUptime(&clock); return (int64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }

static void showItems(void) {
    pauseItem->isDisabled = resetItem->isDisabled = coinItem->isDisabled = listItem->isDisabled = !board;
    pauseItem->isChecked = isPaused;
    screenItem->isChecked = window != home;
    showPlaceItems();
    redrawMenu(pauseItem->menu);
    playButton->page = board || !chosenGame();      // of a page that is never shown
    isNewScene = 1;
    redrawWindow(window);
}

static void changeSize(Window *shown);
static Button *prepareWindow(Window *made);

static void enterScreen(void) {
    if (window != home) return;
    struct X51DisplayInformation display = readDisplay();
    home->isAnimating = 0;
    window = createWindow(home->title, (int)display.width, (int)display.height, WindowStyleWhole | WindowStyleStays);
    window->isAuxiliary = 1;
    tellServer(WindowPointerVisibility, "hidden");
    playButton = prepareWindow(window);
    changeSize(window);
    showItems();
}

// The game goes on where it is.
static void leaveScreen(void) {
    Window *screen = window;
    stopRepeating(leaveScreen);
    if (screen == home) return;
    window = home;
    playButton = homeButton;
    closeWindow(screen);
    tellServer(WindowPointerVisibility, "visible");
    heldActions = 0;
    changeSize(window);
    showItems();
}

static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }

static void stopBoard(void) {
    if (!board) return;
    isLeaving = 1;
    pthread_join(boardThread, NULL);
    closeBoard(board);
    board = NULL;
    for (int number = 0; number < 3; number++) { free(pictures[number]); pictures[number] = NULL; }
}

static void *runBoard(void *nothing);
// 0: there is not enough memory.
static int startBoard(Board *opened) {
    int isGood = 1;
    for (int number = 0; number < 3; number++) if (!(pictures[number] = calloc((size_t)(opened->kind->width * opened->kind->height), 4))) isGood = 0;
    isPaused = isLeaving = wantsReset = isPictureNew = 0;
    heldActions = 0;
    pictureCount = SHORTEST_HOLD;
    for (int action = 0; action < ActionCount; action++) touchedAt[action] = 0;
    soundVolume = soundItem->isChecked ? systemSettings.volume * systemSettings.volume : 0;
    board = opened;
    if (isGood && pthread_create(&boardThread, NULL, runBoard, NULL) == 0) return 1;
    board = NULL;
    closeBoard(opened);
    for (int number = 0; number < 3; number++) { free(pictures[number]); pictures[number] = NULL; }
    return 0;
}

static int hasNewPlaces;            // the list is not of now: looked at again once no game is played
static void lookAgain(MenuItem *item);
static void leaveGame(void) {
    if (!board) return;
    if (hasNewPlaces) lookAgain(NULL);
    stopBoard();
    game = NULL;
    isPaused = 0;
    x51KeepTime(0);
    window->isAnimating = 0;
    retitleWindow(home, "Arcade");
    rememberWindow(home, "");
    if (window != home) retitleWindow(window, home->title);
    showItems();
}

static void playGame(Game *one) {
    Board *opened = openBoard(&collection, one);
    stopBoard();
    game = one;
    if (!opened || !startBoard(opened)) {
        game = NULL;
        isPaused = 0;
        window->isAnimating = 0;
        x51KeepTime(0);
        retitleWindow(home, "Arcade");
        rememberWindow(home, "");
        showItems();
        if (window != home) repeatEvery(1, leaveScreen);    // which the notice would be behind; not now, as a button of it may be what was pressed
        showNotice(one->title, "Its chips cannot be read, or there is not enough memory.");
        return;
    }
    x51KeepTime(1);         // the window, too, as long as there is a game in it
    retitleWindow(home, one->title);
    rememberWindow(home, one->name);
    if (window != home) retitleWindow(window, one->title); else if (startItem->isChecked) enterScreen();
    showItems();
}

static void playSound(void) {
    int volume = soundVolume;   // copied from the settings by the window's thread
    if (soundDevice >= 0 && volume && board->soundCount) {
        for (int number = 0; number < board->soundCount; number++) {
            uint16_t sample = (uint16_t)(board->sound[number] * volume / 10000);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            sample = (uint16_t)(sample << 8 | sample >> 8);
#endif
            board->sound[number] = (int16_t)sample;
        }
        write(soundDevice, board->sound, (size_t)board->soundCount * 2);    // fails where there is no sound; one that failed is not the end of it
    }
    board->soundCount = 0;
}

// Of a lever's four directions only the one pushed last, as it can be in one place only.
static uint32_t leverAlone(uint32_t held, int first) {
    int latest = -1;
    for (int action = first; action < first + 4; action++) if (held >> action & 1 && (latest < 0 || touchedAt[action] >= touchedAt[latest])) latest = action;
    held &= ~(15u << first);
    return latest < 0 ? held : held | 1u << latest;
}

static void swapPictures(int one, int other) { uint32_t *picture = pictures[one]; pictures[one] = pictures[other]; pictures[other] = picture; }

static void handOver(void) {
    memcpy(pictures[0], board->picture, (size_t)(board->kind->width * board->kind->height) * 4);
    pthread_mutex_lock(&pictureLock);
    swapPictures(0, 1);
    isPictureNew = 1;
    pthread_cond_signal(&pictureCame);
    pthread_mutex_unlock(&pictureLock);
}

// Two players' game controllers, the first that is plugged in for the first. A lever's buttons are in their own order, a pad's go by
// where the thumb is. Trackballs and spinners do nothing: no board here has one.
static uint32_t actionsOfControllers(void) {
    static const struct { uint8_t pad, lever; int action; } buttons[] = { { X51ButtonSouth, X51ButtonWest, ActionButton1 }, { X51ButtonEast, X51ButtonSouth, ActionButton2 }, { X51ButtonWest, X51ButtonEast, ActionButton3 } };
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int count = x51ReadControllers(controllers, X51_CONTROLLER_LIMIT), player = 0;
    uint32_t held = 0;
    for (int place = 0; place < count && player < 2; place++) {
        const struct X51Controller *one = &controllers[place];
        if (!one->kind || one->kind == X51ControllerPointer) continue;
        uint32_t ways = x51ControllerDirections(one) >> X51ButtonUp;
        int second = player ? ActionSecondUp - ActionUp : 0;
        held |= ways << (ActionUp + second);         // up, down, left and right in both
        for (int index = 0; index < 3; index++) if (one->buttons >> (one->kind == X51ControllerStick ? buttons[index].lever : buttons[index].pad) & 1) held |= 1u << (buttons[index].action + second);
        if (one->buttons >> X51ButtonSelect & 1) held |= 1u << (player ? ActionCoin2 : ActionCoin1);
        if (one->buttons >> X51ButtonStart & 1) held |= 1u << (player ? ActionStart2 : ActionStart1);
        player++;
    }
    return held;
}

static void *runBoard(void *nothing) {
    int64_t dueTime = now(), length = 1000000000 / board->kind->picturesPerThousandSeconds;     // of the next picture, in microseconds
    uint32_t controlledBefore = 0;
    x51KeepTime(1);
    while (!isLeaving) {
        if (__c11_atomic_exchange(&wantsReset, 0, __ATOMIC_SEQ_CST)) { board->kind->reset(board); dueTime = now(); }
        if (isPaused) { x51Sleep(10); dueTime = now(); continue; }
        int64_t time = now();
        if (time < dueTime) { x51Sleep((uint32_t)((dueTime - time) / 1000) + 1); time = now(); }
        if (time - dueTime > MOST_PICTURES_AT_ONCE * length) dueTime = time;
        uint32_t controlled = hasKeys ? actionsOfControllers() : 0;
        for (int action = 1; action < ActionCount; action++) if ((controlled & ~controlledBefore) >> action & 1) touchedAt[action] = pictureCount;
        controlledBefore = controlled;
        for (; dueTime <= time && !isPaused && !isLeaving; dueTime += length) {
            uint32_t held = heldActions | controlled;
            for (int action = 1; action < ActionCount; action++) if (pictureCount - touchedAt[action] < SHORTEST_HOLD) held |= 1u << action;
            setPorts(board, game, leverAlone(leverAlone(held, ActionUp), ActionSecondUp));
            board->kind->runPicture(board);
            pictureCount++;
            playSound();
        }
        handOver();
    }
    return nothing;
}

static int actionOfKey(uint32_t usage) {
    switch (usage) {
    case KeyUp: return ActionUp; case KeyDown: return ActionDown; case KeyLeft: return ActionLeft; case KeyRight: return ActionRight;
    case KeySpace: case KeyZ: return ActionButton1; case KeyX: return ActionButton2; case KeyC: return ActionButton3;
    case KeyW: return ActionSecondUp; case KeyS: return ActionSecondDown; case KeyA: return ActionSecondLeft; case KeyD: return ActionSecondRight;
    case KeyQ: return ActionSecondButton1; case KeyR: return ActionSecondButton2;
    case Key5: return ActionCoin1; case Key6: return ActionCoin2; case Key1: return ActionStart1; case Key2: return ActionStart2; case Key9: return ActionService;
    default: return ActionNone;
    }
}

static void pauseGame(MenuItem *item);
static void touch(int action) { if (!(heldActions >> action & 1)) touchedAt[action] = pictureCount; }

// MARK: The picture on the window

static void drawGame(Window *shown) {
    soundVolume = soundItem->isChecked ? systemSettings.volume * systemSettings.volume : 0;
    const Surface *surface = &shown->surface;
    static uint32_t row[512], *wide, *drawn;     // drawn: the rows that are on the surface
    static int wideCount, drawnCount;
    int width, height, scale = surface->scale, pixelWidth = shown->width * scale, pixelHeight = shown->height * scale;
    sizeOnMonitor(game, &width, &height);
    int factor = pixelWidth / width < pixelHeight / height ? pixelWidth / width : pixelHeight / height;
    int drawnWidth = width * factor, drawnHeight = height * factor;
    if (shown != home) {
        if (pixelWidth * height <= pixelHeight * width) { drawnWidth = pixelWidth; drawnHeight = pixelWidth * height / width; }
        else { drawnHeight = pixelHeight; drawnWidth = pixelHeight * width / height; }
    }
    if (drawnWidth < 1 || drawnHeight < 1 || width > (int)(sizeof row / sizeof row[0])) return;
    int left = (pixelWidth - drawnWidth) / 2 / scale * scale, top = (pixelHeight - drawnHeight) / 2 / scale * scale;
    int isWhole = shown->needsEverything || isNewScene || isPaused, first = height, last = 0;       // of the rows that are new
    if (isWhole) fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    isNewScene = 0;
    finishDrawing();    // the rest is not Prism's work
    pthread_mutex_lock(&pictureLock);
    while (!isPictureNew && !isWhole) pthread_cond_wait(&pictureCame, &pictureLock);    // the window server does not wait for the glass if nobody can see this
    if (isPictureNew) { swapPictures(1, 2); isPictureNew = 0; }
    pthread_mutex_unlock(&pictureLock);
    const Board seen = { .kind = board->kind, .picture = pictures[2] };
    if (wideCount < drawnWidth) {
        free(wide);
        wide = malloc((size_t)drawnWidth * 4);
        wideCount = wide ? drawnWidth : 0;
        if (!wide) return;
    }
    if (drawnCount < width * height) {
        free(drawn);
        drawn = malloc((size_t)(width * height) * 4);
        drawnCount = drawn ? width * height : 0;
        if (!drawn) return;
        isWhole = 1;
    }
    for (int y = 0; y < height; y++) {
        readMonitorRow(&seen, game, y, row);
        if (!isWhole && memcmp(row, drawn + y * width, (size_t)width * 4) == 0) continue;
        memcpy(drawn + y * width, row, (size_t)width * 4);
        if (y < first) first = y;
        last = y;
        for (int x = 0; x < drawnWidth; x++) wide[x] = bigEndian(row[x * width / drawnWidth]);
        int start = (y * drawnHeight + height - 1) / height, end = ((y + 1) * drawnHeight + height - 1) / height;
        for (int copy = start; copy < end; copy++) memcpy((char *)surface->memory + (size_t)(top + copy) * surface->bytesPerRow + left * 4, wide, (size_t)drawnWidth * 4);
    }
    if (!isWhole) { // one row at least, or the window server would not say when the next picture is wanted
        int start = (top + ((first < last ? first : last) * drawnHeight + height - 1) / height) / scale;
        int end = top + ((last + 1) * drawnHeight + height - 1) / height;
        shown->changed = (Rectangle){ left / scale, start, (drawnWidth + scale - 1) / scale, (end + scale - 1) / scale - start };
    }
    if (!isPaused) return;
    int textLeft = (shown->width - textWidth(&boldFont, "Paused")) / 2;
    fill(surface, textLeft - 16, shown->height / 2 - 20, textWidth(&boldFont, "Paused") + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
    drawText(&boldFont, surface, textLeft, shown->height / 2 - boldFont.cellHeight / 2, "Paused", COLOR_INK);
}

// MARK: The list

static int visibleRows(void) { return (window->height - 2 * MARGIN) / ROW_HEIGHT; }

static void chooseRow(int row) {
    int last = rowCount - 1;
    chosenRow = row > last ? last : row;
    if (chosenRow < 0) chosenRow = 0;
    if (chosenRow < topRow) topRow = chosenRow;
    if (chosenRow >= topRow + visibleRows()) topRow = chosenRow - visibleRows() + 1;
    playButton->page = !chosenGame();
    showPlaceItems();
    redrawWindow(window);
}

static int detail(const Surface *surface, int left, int top, const char *text, uint32_t color) {
    drawText(&smallFont, surface, left, top, fittedText(&smallFont, text, window->width - left - MARGIN), color);
    return top + 20;
}

// In as many lines as it takes; where the next begins.
static int paragraph(const Font *font, const Surface *surface, int left, int top, int right, const char *text, uint32_t color) {
    char line[256] = "";
    while (*text) {
        size_t length = strcspn(text, " "), before = strlen(line);
        if (before + length + 2 > sizeof line) break;
        snprintf(line + before, sizeof line - before, "%s%.*s", before ? " " : "", (int)length, text);
        if (before && textWidth(font, line) > right - left) {
            line[before] = 0;
            drawText(font, surface, left, top, line, color);
            top += font->cellHeight + 2;
            snprintf(line, sizeof line, "%.*s", (int)length, text);
        }
        text += length;
        text += *text == ' ';
    }
    drawText(font, surface, left, top, line, color);
    return top + font->cellHeight + 2;
}

static void drawUnknownFiles(const Surface *surface, int left) {
    int top = paragraph(&smallFont, surface, left, MARGIN + 4, window->width - MARGIN, "These files belong to none of the games in " SYSTEM_FOLDER "/Games. A game for a board that is here can be added in " OWN_FOLDER "/Games, with these checksums:", COLOR_INK_QUIET) + 8;
    for (int number = 0; number < collection.fileCount && top < window->height - 20; number++) {
        char line[256];
        if (collection.files[number].isKnown) continue;
        snprintf(line, sizeof line, "%08x  %s, %u bytes", (unsigned)collection.files[number].packing.checksum, collection.files[number].name, (unsigned)collection.files[number].packing.size);
        top = detail(surface, left, top, line, COLOR_INK);
    }
}

// A folder with its tab, or a parcel with a zipper.
static void drawPlaceSign(const Surface *surface, int left, int top, int isArchive) {
    if (!isArchive) {
        fill(surface, left, top, 7, 5, 0xFFF2B95A)->cornerRadius = 1;
        fill(surface, left, top + 2, 15, 10, 0xFF7CC3E6)->cornerRadius = 2;
        return;
    }
    fill(surface, left + 1, top, 13, 12, 0xFFF2B95A)->cornerRadius = 2;
    for (int tooth = 0; tooth < 4; tooth++) fill(surface, left + 6 + tooth % 2 * 2, top + 1 + tooth * 2, 2, 2, 0xFF6B4A12);
    fill(surface, left + 6, top + 9, 4, 2, 0xFF6B4A12);
}

static void drawRow(const Surface *surface, int row, int top) {
    const Row *one = &rows[row];
    int isChosen = row == chosenRow, left = MARGIN + one->depth * INDENT, right = LIST_WIDTH - MARGIN, textTop = top + (ROW_HEIGHT - smallFont.cellHeight) / 2;
    int isQuiet = one->kind == RowUnknown || (one->kind == RowGame && !isShownInLauncher(one->game));
    uint32_t ink = isChosen ? 0xFFFFFFFF : isQuiet ? COLOR_INK_QUIET : COLOR_INK;
    char line[32];
    if (isChosen) fill(surface, 6, top, LIST_WIDTH - 12, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
    if (one->kind == RowPlace) {
        const Place *place = &collection.places[one->place];
        double middle = top + ROW_HEIGHT / 2.0;
        uint32_t quiet = isChosen ? 0xFFFFFFFF : COLOR_INK_QUIET;
        if (openPlaces[one->place]) { drawLine(surface, left, middle - 2, left + 4, middle + 2, 1.6, quiet); drawLine(surface, left + 4, middle + 2, left + 8, middle - 2, 1.6, quiet); }
        else { drawLine(surface, left + 2, middle - 4, left + 6, middle, 1.6, quiet); drawLine(surface, left + 6, middle, left + 2, middle + 4, 1.6, quiet); }
        drawPlaceSign(surface, left + 14, top + 6, place->isArchive);
        snprintf(line, sizeof line, "%d", place->gameCount);
        right -= textWidth(&smallFont, line);
        drawText(&smallFont, surface, right, textTop, line, quiet);
        left += 34;
        right -= 8;
        drawText(&smallFont, surface, left, textTop, fittedText(&smallFont, place->name, right - left), ink);
        return;
    }
    if (one->kind == RowUnknown) snprintf(line, sizeof line, "%d files of no known game", unknownCount);
    drawText(&smallFont, surface, left, textTop, fittedText(&smallFont, one->kind == RowGame ? one->game->title : line, right - left), ink);
}

static int panelRight(void) { return (window->width < LIST_WIDTH + MARGIN + WIDEST_PANEL + MARGIN ? window->width : LIST_WIDTH + MARGIN + WIDEST_PANEL + MARGIN) - MARGIN; }
static Rectangle picturePlace(void) { return (Rectangle){ LIST_WIDTH + MARGIN, PICTURE_TOP, panelRight() - LIST_WIDTH - MARGIN, FOLDER_PICTURE_HEIGHT }; }
static int stepperLeft(void) { return LIST_WIDTH + MARGIN + (panelRight() - LIST_WIDTH - MARGIN) * 45 / 100; }
static int opensWholeScreen(void) { return startItem->isChecked || window != home; }

// Those there is room for.
static int switchesInSight(const Game *one) {
    int room = (window->height - HINTS_HEIGHT - SWITCHES_TOP) / OPTION_HEIGHT;
    return room < 0 ? 0 : room < one->controls->switchCount ? room : one->controls->switchCount;
}

static int optionAt(int x, int y) {
    const Game *one = chosenGame();
    if (board || x < LIST_WIDTH + MARGIN || x >= panelRight()) return NoOption;
    if (y >= LAUNCHER_TOP && y < LAUNCHER_TOP + OPTION_HEIGHT && (one || (chosenPlace() >= 0 && collection.places[chosenPlace()].gameCount))) return LauncherOption;
    if (!one) return NoOption;
    if (y >= SCREEN_TOP && y < SCREEN_TOP + OPTION_HEIGHT) return ScreenOption;
    int number = (y - SWITCHES_TOP) / OPTION_HEIGHT;
    return y >= SWITCHES_TOP && number < switchesInSight(one) && one->controls->switches[number].settingCount ? number : NoOption;
}

static int isOnOrOff(const Switch *one) {
    if (one->settingCount != 2) return 0;
    const char *first = one->settings[0].name, *second = one->settings[1].name;
    return (strcmp(first, "On") == 0 && strcmp(second, "Off") == 0) || (strcmp(first, "Off") == 0 && strcmp(second, "On") == 0);
}

static void drawCard(const Surface *surface, int left, int top, int right, int count) {
    fill(surface, left, top - 1, right - left, count * OPTION_HEIGHT + 2, COLOR_EDGE)->cornerRadius = 8;
    fill(surface, left + 1, top, right - left - 2, count * OPTION_HEIGHT, 0xFF212C3E)->cornerRadius = 7;
    for (int number = 1; number < count; number++) fill(surface, left + 10, top + number * OPTION_HEIGHT, right - left - 20, 1, 0xFF2C394E);
}

static void drawOptionTitle(const Surface *surface, int left, int top, int width, const char *title, int option) {
    drawText(&smallFont, surface, left + 12, top + (OPTION_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, title, width), option == optionUnderPointer ? 0xFFFFFFFF : COLOR_INK);
}

// As the switches of the toolkit, but at the end of its row.
static void drawOnOrOff(const Surface *surface, int right, int top, int isOn) {
    int left = right - 48;
    top += (OPTION_HEIGHT - 20) / 2;
    fill(surface, left, top, 38, 20, COLOR_EDGE)->cornerRadius = 10;
    drawGradient(surface, left + 1, top + 1, 36, 18, isOn ? 0xFFC07F2A : 0xFF1F2A3B, isOn ? 0xFFF2B95A : 0xFF3A4A62)->cornerRadius = 9;
    drawGradient(surface, left + (isOn ? 20 : 2), top + 2, 16, 16, 0xFFFFFFFF, 0xFFC3CEDC)->cornerRadius = 8;
}

// The setting between two arrows, which lead to the one before and the next.
static void drawStepper(const Surface *surface, int left, int right, int top, const char *name, int isUnderPointer) {
    uint32_t color = isUnderPointer ? 0xFFFFFFFF : COLOR_INK_QUIET;
    double middle = top + OPTION_HEIGHT / 2.0;
    drawLine(surface, left + 11, middle - 4, left + 7, middle, 1.6, color);
    drawLine(surface, left + 7, middle, left + 11, middle + 4, 1.6, color);
    drawLine(surface, right - 15, middle - 4, right - 11, middle, 1.6, color);
    drawLine(surface, right - 11, middle, right - 15, middle + 4, 1.6, color);
    name = fittedText(&smallFont, name, right - left - 40);
    drawText(&smallFont, surface, (left + right - 4 - textWidth(&smallFont, name)) / 2, top + (OPTION_HEIGHT - smallFont.cellHeight) / 2, name, COLOR_ACCENT);
}

// What is in a folder or an archive, and if that is no whole game, what comes closest to one.
static void drawPlace(const Surface *surface, int left, int number) {
    const Place *place = &collection.places[number];
    int right = window->width - MARGIN;
    char line[256];
    setClip((Rectangle){ left, 0, right - left, 52 });
    paragraph(&boldFont, surface, left, MARGIN, right, place->name, COLOR_INK);
    clearClip();
    int top = detail(surface, left, 58, place->isArchive ? "Zip archive" : "Folder", COLOR_INK_QUIET);
    snprintf(line, sizeof line, place->gameCount == 1 ? "1 game" : "%d games", place->gameCount);
    top = detail(surface, left, top, line, COLOR_INK) + 8;
    if (place->isDamaged) top = paragraph(&smallFont, surface, left, top, right, "Not all of it can be read: it is damaged, needs a password, is larger than 32 MB or is packed in a way Arcade does not know.", COLOR_ACCENT_WARM) + 8;
    if (place->gameCount) {
        int shown, count = gamesWithin(number, NULL, &shown);
        detail(surface, left, top, openPlaces[number] ? "Return closes it" : "Return shows them", COLOR_INK_QUIET);
        snprintf(line, sizeof line, "%d of %d shown in Game Changer", shown, count);
        drawText(&smallFont, surface, left, LAUNCHER_TOP - 6 - smallFont.cellHeight, line, COLOR_INK_QUIET);
        drawCard(surface, left, LAUNCHER_TOP, panelRight(), 1);
        drawOptionTitle(surface, left, LAUNCHER_TOP, panelRight() - left - 70, "Show all in Game Changer", LauncherOption);
        drawOnOrOff(surface, panelRight(), LAUNCHER_TOP, shown == count);
        if (sectionOf(number) == number) drawFolderPicture(surface, picturePlace(), "Arcade", place->path, usualPicture(number));
        return;
    }
    const Game *closest = NULL;
    int most = 0;
    for (int other = 0; other < collection.gameCount; other++) {
        int count = collection.games[other].missingCount ? countChips(&collection, &collection.games[other], number) : 0;
        if (count > most) { most = count; closest = &collection.games[other]; }
    }
    if (!closest) return;
    snprintf(line, sizeof line, "Closest to a game: %s. Still missing:", closest->title);
    top = paragraph(&smallFont, surface, left, top, right, line, COLOR_INK) + 4;
    for (int index = 0; index < closest->chipCount && top < window->height - 20; index++) {
        if (closest->chips[index].source >= 0) continue;
        snprintf(line, sizeof line, "%08x  %s", (unsigned)closest->chips[index].checksum, closest->chips[index].name);
        top = detail(surface, left, top, line, COLOR_INK_QUIET);
    }
}

static void drawOptions(const Surface *surface, const Game *one, int left, int right) {
    int count = switchesInSight(one), middle = stepperLeft();
    drawCard(surface, left, SCREEN_TOP, right, 2);
    drawOptionTitle(surface, left, SCREEN_TOP, right - left - 70, "Full screen", ScreenOption);
    drawOnOrOff(surface, right, SCREEN_TOP, opensWholeScreen());
    drawOptionTitle(surface, left, LAUNCHER_TOP, right - left - 70, "Show in Game Changer", LauncherOption);
    drawOnOrOff(surface, right, LAUNCHER_TOP, isShownInLauncher(one));
    if (!count) return;
    drawText(&smallFont, surface, left, SWITCHES_TOP - 6 - smallFont.cellHeight, "Cabinet settings", COLOR_INK_QUIET);
    drawCard(surface, left, SWITCHES_TOP, right, count);
    for (int number = 0; number < count; number++) {
        const Switch *each = &one->controls->switches[number];
        int top = SWITCHES_TOP + number * OPTION_HEIGHT, isSimple = isOnOrOff(each);
        if (!each->settingCount) continue;
        const char *name = each->settings[one->chosen[number]].name;
        drawOptionTitle(surface, left, top, (isSimple ? right - 58 : middle) - left - 16, each->title, number);
        if (isSimple) drawOnOrOff(surface, right, top, strcmp(name, "On") == 0);
        else drawStepper(surface, middle, right, top, name, number == optionUnderPointer);
    }
}

// Keys as they are on the keyboard, and what they do.
static void drawHints(const Surface *surface, int left, int right) {
    const struct { const char *key, *meaning; } hints[] = { { "Arrows", "Move" }, { "5", "Coin" }, { "1", "" }, { "2", "Start" }, { "P", "Pause" }, { "Esc", window == home ? "Back to the list" : "Leave full screen" } };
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
        x += width + (hints[number].meaning[0] ? 12 : -2);
    }
}

// It is what one comes here for, so it has a colour of its own.
static void drawPlayButton(const Surface *surface, const Button *button, double centerX, double centerY) {
    Rectangle frame = button->frame;
    int isSunk = button->isPressed && button->isUnderPointer, width = textWidth(&boldFont, button->label) + 20;
    double left = centerX - width / 2.0;
    drawGradient(surface, frame.x + 1, frame.y + 1, frame.width - 2, frame.height - 2, isSunk ? 0xFF2A5E99 : button->isUnderPointer ? 0xFF6BB0F5 : COLOR_ACCENT, isSunk ? 0xFF3A78BC : button->isUnderPointer ? 0xFF3A7FCB : 0xFF2F6DB3)->cornerRadius = 6;
    for (int step = 0; step <= 8; step++) drawLine(surface, left + step, centerY - 5 + step * 5 / 8.0, left + step, centerY + 5 - step * 5 / 8.0, 1.6, 0xFFFFFFFF);
    drawText(&boldFont, surface, (int)left + 20, (int)centerY - boldFont.cellHeight / 2, button->label, 0xFFFFFFFF);
}

static void drawList(Window *shown) {
    const Surface *surface = &shown->surface;
    int left = LIST_WIDTH + MARGIN;
    char line[256];
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    if (!rowCount) {
        int top = paragraph(&boldFont, surface, MARGIN, MARGIN, shown->width - MARGIN, "There are no games yet", COLOR_INK) + 8;
        top = paragraph(&smallFont, surface, MARGIN, top, shown->width - MARGIN, "Put the files from their chips, or .zip archives of them, into " OWN_FOLDER " and choose Look Again. They are known by what is in them, not by their names.", COLOR_INK_QUIET) + 8;
        if (collection.complaint[0]) paragraph(&smallFont, surface, MARGIN, top, shown->width - MARGIN, collection.complaint, COLOR_ACCENT_WARM);
        return;
    }
    fill(surface, 0, 0, LIST_WIDTH, shown->height, 0xFF131B27);
    fill(surface, LIST_WIDTH, 0, 1, shown->height, COLOR_EDGE);
    for (int row = topRow; row < rowCount && row < topRow + visibleRows(); row++) drawRow(surface, row, MARGIN + (row - topRow) * ROW_HEIGHT);
    if (rows[chosenRow].kind == RowUnknown) { drawUnknownFiles(surface, left); return; }
    if (rows[chosenRow].kind == RowPlace) { drawPlace(surface, left, rows[chosenRow].place); return; }
    const Game *one = rows[chosenRow].game;
    int right = panelRight(), lowest = MARGIN + 2 * (boldFont.cellHeight + 2);     // two lines of a title
    setClip((Rectangle){ left, 0, right - left, lowest });
    int top = paragraph(&boldFont, surface, left, MARGIN, right, one->title, COLOR_INK);
    clearClip();
    snprintf(line, sizeof line, "%s%s%s", one->maker, one->maker[0] ? ", " : "", one->year);
    top = detail(surface, left, (top < lowest ? top : lowest) + 2, line, COLOR_INK_QUIET);
    snprintf(line, sizeof line, "Board: %s", one->kind->title);
    top = detail(surface, left, top, line, COLOR_INK);
    setClip((Rectangle){ left, top, right - left, PLAY_TOP - 6 - top });
    paragraph(&smallFont, surface, left, top, right, one->kind->parts, COLOR_INK_QUIET);
    clearClip();
    drawOptions(surface, one, left, right);
    drawHints(surface, left, right);
}

static void draw(Window *shown) {
    if (shown != window) { fill(&shown->surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }     // it is behind the other
    if (!board) { drawList(shown); return; }
    drawGame(shown);
    shown->isAnimating = !isPaused;
}

// MARK: What hands do

static void play(Window *shown, Button *button) { if (chosenGame()) playGame(chosenGame()); }

static void toggleRow(int row) { openPlace(row, !openPlaces[rows[row].place]); chooseRow(row); }

// Right opens a folder, or goes into one that is open; Left closes it, or goes to the one around.
static void goAcross(int isRight) {
    if (chosenRow >= rowCount) return;
    const Row *one = &rows[chosenRow];
    int isOpen = one->kind == RowPlace && openPlaces[one->place];
    if (one->kind == RowPlace && isOpen != isRight) toggleRow(chosenRow);
    else if (isRight) { if (isOpen && chosenRow + 1 < rowCount && rows[chosenRow + 1].depth > one->depth) chooseRow(chosenRow + 1); }
    else for (int row = chosenRow; row >= 0; row--) if (rows[row].kind == RowPlace && rows[row].depth < one->depth) { chooseRow(row); break; }
}

static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (modifiers & X51_MODIFIER_COMMAND || shown != window) return;
    if (usage == KeyEscape && window != home) { leaveScreen(); return; }
    if (!board) {
        int typed = usage >= KeyA && usage <= KeyZ ? (int)('a' + usage - KeyA) : 0;
        if (usage == KeyUp) chooseRow(chosenRow - 1);
        else if (usage == KeyDown) chooseRow(chosenRow + 1);
        else if (usage == KeyRight || usage == KeyLeft) goAcross(usage == KeyRight);
        else if (usage == KeyReturn) { if (chosenRow < rowCount && rows[chosenRow].kind == RowPlace) toggleRow(chosenRow); else play(shown, playButton); }
        for (int step = 1; typed && step <= rowCount; step++) {
            int row = (chosenRow + step) % rowCount;
            const char *name = rows[row].kind == RowGame ? rows[row].game->title : rows[row].kind == RowPlace ? collection.places[rows[row].place].name : "";
            if ((name[0] | 32) == typed) { chooseRow(row); break; }
        }
        return;
    }
    if (usage == KeyEscape) { leaveGame(); return; }
    if (usage == KeyP) { pauseGame(pauseItem); return; }
    int action = actionOfKey(usage);
    if (!action) return;
    touch(action);
    heldActions |= 1u << action;
}
static void releaseKey(Window *shown, uint32_t usage) { heldActions &= ~(1u << actionOfKey(usage)); }
static void changeFocus(Window *shown) { heldActions = 0; }     // who let go afterwards would not be heard

static void switchStart(MenuItem *item);

// In the list they are like keys. In a game the guide button pauses, and Select with Start goes back to the list.
static void watchControllers(void) {
    static uint32_t before;
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    hasKeys = window->isFocused;
    if (!board) { before = ~0u; takeControllerKeys(window, KeyEscape); return; }
    int count = x51ReadControllers(controllers, X51_CONTROLLER_LIMIT);
    uint32_t held = 0;
    for (int place = 0; place < count; place++) if (controllers[place].kind && controllers[place].kind != X51ControllerPointer) held |= controllers[place].buttons;
    uint32_t pressed = held & ~before, both = 1u << X51ButtonSelect | 1u << X51ButtonStart;
    before = held;
    if (!hasKeys) return;
    if (pressed >> X51ButtonGuide & 1) pauseGame(pauseItem);
    if ((held & both) == both && pressed & both) leaveGame();
}

// Turned off on the full screen, it leaves that too.
static void switchWholeScreen(void) {
    int isInUse = window != home;
    if (startItem->isChecked || !isInUse) switchStart(startItem);
    if (isInUse) repeatEvery(1, leaveScreen);      // not now, as this is about something in that window
}

// The chosen game, or all in the chosen folder: they are taken out only if every one is there.
static void switchLauncher(void) {
    const Game *one = chosenGame();
    const char **names = calloc((size_t)collection.listedCount + 1, sizeof *names);
    int shown = 0, count = 1;
    if (!names) return;
    if (one) { names[0] = one->name; shown = isShownInLauncher(one); }
    else count = gamesWithin(chosenPlace(), names, &shown);
    if (!showInGameChanger("Arcade", names, count, shown < count)) showNotice("Arcade", "What Game Changer shows could not be kept.");
    free(names);
    redrawWindow(window);
}

static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static uint32_t lastClick;
    static int lastRow = -1;
    int option = kind == WindowPointerLeft ? NoOption : optionAt(x, y);
    if (option != optionUnderPointer) { optionUnderPointer = option; if (!board) redrawWindow(shown); }
    if (!button && !board && chosenPlace() >= 0 && rows[chosenRow].kind == RowPlace && sectionOf(chosenPlace()) == chosenPlace() && collection.places[chosenPlace()].gameCount)
        pressFolderPicture(picturePlace(), kind, x, y, "Arcade", collection.places[chosenPlace()].path, showPicture);
    if (kind != WindowButtonDown || button || board) return;
    int row = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (x < LIST_WIDTH) {
        if (y < MARGIN || row >= rowCount || row >= topRow + visibleRows()) return;
        uint32_t time = x51Milliseconds();
        int isSecond = row == lastRow && time - lastClick < 400;
        lastRow = row; lastClick = time;
        int isPlace = rows[row].kind == RowPlace, arrow = MARGIN + rows[row].depth * INDENT;
        if (isPlace && (isSecond || (x >= arrow - 4 && x < arrow + 14))) { lastRow = -1; toggleRow(row); return; }
        chooseRow(row);
        if (isSecond) play(shown, playButton);
        return;
    }
    if (option == ScreenOption) switchWholeScreen();
    if (option == LauncherOption) switchLauncher();
    if (option < 0) return;
    Game *one = chosenGame();
    const Switch *turned = &one->controls->switches[option];
    int goesBack = !isOnOrOff(turned) && x >= stepperLeft() && x < stepperLeft() + 20;
    one->chosen[option] = (one->chosen[option] + (goesBack ? turned->settingCount - 1 : 1)) % turned->settingCount;
    saveSwitches(one);
    redrawWindow(shown);
}

// A picture for the section of what is chosen, or of the row it was dropped on.
static void dropped(Window *shown, int x, int y, const char *payload) {
    char path[X51_LONGEST_PATH];
    int left, top, row = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (board || !nextCarried(payload, &left, &top, path)) return;
    if (x < LIST_WIDTH && y >= MARGIN && row < rowCount && row < topRow + visibleRows()) chooseRow(row);
    int section = sectionOf(chosenPlace());
    if (section < 0 || !collection.places[section].gameCount) { showNotice("Arcade", "Choose the folder or archive with games that this picture is for, and drop it again."); return; }
    takeFolderPicture("Arcade", collection.places[section].path, path, showPicture);
}

static void scroll(Window *shown, int lines) {
    int last = rowCount - visibleRows();
    if (board) return;
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(shown);
}

static void changeSize(Window *shown) {
    if (shown != window) return;
    isNewScene = 1;
    playButton->frame.width = panelRight() - playButton->frame.x;
    if (!board) chooseRow(chosenRow);
}

static void insertCoin(MenuItem *item) { if (board) touch(ActionCoin1); }
static void pauseGame(MenuItem *item) {
    if (!board) return;
    isPaused = !isPaused;
    showItems();
}
static void resetGame(MenuItem *item) { if (board) { wantsReset = 1; isPaused = 0; showItems(); } }
static void showList(MenuItem *item) { leaveGame(); }
static void switchSound(MenuItem *item) {
    item->isChecked = !item->isChecked;
    soundVolume = item->isChecked ? systemSettings.volume * systemSettings.volume : 0;
    redrawMenu(item->menu);
    if (launcherPath) saveLauncher(); else saveSetting("Arcade", "Sound", item->isChecked ? "yes" : "no");
}
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void switchStart(MenuItem *item) {
    item->isChecked = !item->isChecked;
    redrawMenu(item->menu);
    if (launcherPath) saveLauncher(); else saveSetting("Arcade", "Full Screen", item->isChecked ? "yes" : "no");
    if (!board) redrawWindow(window);
}
// Begins anew as a program, which forgets everything there was.
static int launcherPort = -1;
static void lookAgain(MenuItem *item) {
    if (launcherPort >= 0) close(launcherPort);     // the new one's from now on
    launchProgram("/Apps/Arcade"); exit(0);
}

static void finishArchiveWork(int result, const char *said) {
    if (result) {
        const char *reason = strrchr(said, '\n');
        showNotice("That did not work", reason ? reason + 1 : said[0] ? said : "It was stopped.");
    } else if (board) hasNewPlaces = 1;
    else lookAgain(NULL);
}

// By the same programs as in Files. What comes out is beside what went in; of the system's folder, which nobody may
// change, it is in /Home/Arcade.
static void workOnPlace(const char *path, const char *name) {
    char *place = collection.places[chosenPlace()].path;
    int isSystems = strncmp(place, SYSTEM_FOLDER "/", sizeof SYSTEM_FOLDER) == 0;
    int status = runProgram(path, isSystems ? (char *[]){ (char *)name, "-b", "-d", OWN_FOLDER, "--", place, NULL } : (char *[]){ (char *)name, "-b", "--", place, NULL }, finishArchiveWork);
    if (status < 0) showNotice("That did not work", status == -X51ErrorBusy ? "The last one is still being worked on." : strerror(-status));
}
static void expandPlace(MenuItem *item) { if (canExpand()) workOnPlace("/System/Programs/unzip", "unzip"); }
static void compressPlace(MenuItem *item) { if (canCompress()) workOnPlace("/System/Programs/zip", "zip"); }

// MARK: On the console

static int listGames(void) {
    for (int number = 0; number < shownCount; number++) printf("%-12s %-10s %s\n", shownGames[number]->name, shownGames[number]->kind->name, shownGames[number]->title);
    for (int number = 0; number < collection.fileCount; number++) if (!collection.files[number].isKnown) printf("unknown %08x %s/%s\n", (unsigned)collection.files[number].packing.checksum, collection.places[collection.files[number].place].path, collection.files[number].name);
    printf("%d games of %d are complete, %d files belong to none\n", shownCount, collection.gameCount, unknownCount);
    if (collection.complaint[0]) printf("%s\n", collection.complaint);
    return collection.complaint[0] != 0;
}

static int listTree(void) {
    makeRows(1);
    for (int row = 0; row < rowCount; row++) {
        const Row *one = &rows[row];
        printf("%*s", one->depth * 4, "");
        if (one->kind == RowUnknown) printf("%d files of no known game\n", unknownCount);
        else if (one->kind == RowGame) printf("%s\n", one->game->title);
        else printf("[%s] %d%s\n", collection.places[one->place].name, collection.places[one->place].gameCount, collection.places[one->place].isDamaged ? ", not all of it can be read" : "");
    }
    return 0;
}

static int checkGame(const char *name, int pictures) {
    Game *one = findGame(&collection, name);
    Board *opened = one && one->chipCount && !one->missingCount ? openBoard(&collection, one) : NULL;
    if (!opened) { fprintf(stderr, "Arcade: %s cannot be played\n", name); return 1; }
    int64_t start = now();
    for (int number = 0; number < pictures; number++) { opened->soundCount = 0; opened->kind->runPicture(opened); }
    int microseconds = (int)(now() - start);
    uint32_t sum = 0;
    for (int pixel = 0; pixel < opened->kind->width * opened->kind->height; pixel++) {
        uint8_t bytes[3] = { (uint8_t)(opened->picture[pixel] >> 16), (uint8_t)(opened->picture[pixel] >> 8), (uint8_t)opened->picture[pixel] };
        sum = archiveChecksum(sum, bytes, 3);
    }
    printf("%s: picture %d is %08x, %d microseconds each\n", name, pictures, (unsigned)sum, pictures ? microseconds / pictures : 0);
    closeBoard(opened);
    return 0;
}

// What it does, and its Play button.
static Button *prepareWindow(Window *made) {
    made->draw = draw;
    made->keyPressed = pressKey;
    made->keyReleased = releaseKey;
    made->focusChanged = changeFocus;
    made->pointerEvent = usePointer;
    made->scrolled = scroll;
    made->dropped = dropped;
    made->resized = changeSize;
    Button *button = addButton(made, LIST_WIDTH + MARGIN, PLAY_TOP, made->width - LIST_WIDTH - 2 * MARGIN, 36, "Play", play);
    button->drawSign = drawPlayButton;
    return button;
}

static int launcherOptions(const char *path, char *name, size_t capacity, int *fullScreen, int *sound, char switches[64]) {
    FILE *file = fopen(path, "r");
    if (!file) { perror(path); return 0; }
    char line[X51_LONGEST_PATH + 128];
    while (fgets(line, sizeof line, file)) {
        line[strcspn(line, "\r\n")] = 0;
        char *value = strchr(line, '=');
        if (!value || line[0] == '#') continue;
        *value++ = 0;
        if (!strcmp(line, "game")) { if (strlcpy(name, value, capacity) >= capacity) goto invalid; }
        else if (!strcmp(line, "fullscreen") || !strcmp(line, "sound")) {
            if (strcmp(value, "yes") && strcmp(value, "no")) goto invalid;
            if (!strcmp(line, "fullscreen")) *fullScreen = !strcmp(value, "yes"); else *sound = !strcmp(value, "yes");
        } else if (!strcmp(line, "switches")) {
            if (strlcpy(switches, value, 64) >= 64 || strspn(value, "0123456789") != strlen(value)) goto invalid;
        }
    }
    int good = !ferror(file) && name[0];
    fclose(file);
    if (!good) fprintf(stderr, "Arcade: configuration needs game=NAME\n");
    return good;
invalid:
    fclose(file); fprintf(stderr, "Arcade: invalid launcher configuration\n"); return 0;
}

static int takeSwitches(Game *one, const char *switches) {
    for (int number = 0; switches[number]; number++) {
        if (number >= one->controls->switchCount || switches[number] - '0' >= one->controls->switches[number].settingCount) return 0;
        one->chosen[number] = switches[number] - '0';
    }
    return 1;
}

static void openWanted(Game *wanted, int configureOnly) {
    for (int number = 0; number < collection.listedCount; number++) {
        if (collection.listed[number].game != wanted) continue;
        for (int place = collection.listed[number].place; place >= 0; place = collection.places[place].parent) openPlaces[place] = 1;
        break;
    }
    makeRows(0);
    for (int row = 0; row < rowCount; row++) if (rows[row].game == wanted) { chooseRow(row); break; }
    if (!configureOnly) playGame(wanted);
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
    char name[X51_LONGEST_PATH] = "", switches[64] = "";
    int screen = -1, sound = -1, configureOnly = request[0] == 'c';
    if (!launcherOptions(request + 1, name, sizeof name, &screen, &sound, switches)) { showNotice("Arcade", "Cannot read the game's launcher configuration."); return; }
    Game *wanted = findGame(&collection, name);
    if (!wanted || wanted->missingCount || !wanted->chipCount) { leaveScreen(); showNotice("Arcade", "This game was not there yet when Arcade was started. Look Again in the menu finds it."); return; }
    int isPlayed = board && game == wanted;
    if (isPlayed && !configureOnly) return;
    strlcpy(path, request + 1, sizeof path);
    launcherPath = path;
    launcherGame = wanted;
    if (screen >= 0) startItem->isChecked = screen;
    if (sound >= 0) soundItem->isChecked = sound;
    if (configureOnly || !startItem->isChecked) leaveScreen();
    if (!isPlayed) {
        if (!takeSwitches(wanted, switches)) { showNotice("Arcade", "The game's launcher configuration has an invalid cabinet setting."); return; }
        if (configureOnly) leaveGame();
        openWanted(wanted, configureOnly);
    }
    showItems();
    raiseWindow(window);
}

// By its board, or by its name where it was made for another's. Crazy Mazey and Ghost Muncher are such ones with names of their own.
static int isPacMan(const Game *one) {
    return one->kind == &pacManKind || one->kind == &pacManLargeKind || one->kind == &piranhaKind || one->kind == &crazyMazeyKind
        || strstr(one->title, "Pac-Man") || strstr(one->title, "Pac Man") || strstr(one->title, "Puck Man") || !strcmp(one->name, "ghostmun");
}

// What Game Changer is to show: each game with the folder or archive it is in and that one's picture, in each it is in.
static void listForLauncher(void) {
    char *isDone = calloc((size_t)collection.placeCount + 1, 1), picture[X51_LONGEST_PATH];
    for (int number = 0; isDone && number < shownCount; number++) {
        const Game *one = shownGames[number];
        if (!isShownInLauncher(one) || strpbrk(one->name, "\t\r\n") || strpbrk(one->title, "\t\r\n")) continue;
        memset(isDone, 0, (size_t)collection.placeCount + 1);
        for (int index = 0; index < collection.listedCount; index++) {
            if (collection.listed[index].game != one) continue;
            int section = sectionOf(collection.listed[index].place);
            if (section >= 0 && strpbrk(collection.places[section].path, "\t\r\n")) section = -1;
            if (isDone[section + 1]) continue;
            isDone[section + 1] = 1;
            if (section < 0) { printf("%s\t%s\n", one->name, one->title); continue; }
            folderPicture("Arcade", collection.places[section].path, usualPicture(section), picture);
            printf("%s\t%s\t%s\t%s\n", one->name, one->title, collection.places[section].path, picture);
        }
    }
    free(isDone);
}

int main(int count, char **arguments) {
    findGames();
    if (count == 2 && (!strcmp(arguments[1], "--list-games") || !strcmp(arguments[1], "--list-launcher-games"))) {
        if (!strcmp(arguments[1], "--list-launcher-games")) { listForLauncher(); return 0; }
        for (int number = 0; number < shownCount; number++) {
            Game *one = shownGames[number];
            if (!strpbrk(one->name, "\t\r\n") && !strpbrk(one->title, "\t\r\n")) printf("%s\t%s\n", one->name, one->title);
        }
        return 0;
    }
    if (count == 2 && strcmp(arguments[1], "-l") == 0) return listGames();
    if (count == 2 && strcmp(arguments[1], "-t") == 0) return listTree();
    if (count == 4 && strcmp(arguments[1], "-c") == 0) return checkGame(arguments[2], atoi(arguments[3]));
    char configuredGame[X51_LONGEST_PATH] = "", switches[64] = "";
    int configuredScreen = -1, configuredSound = -1, configureOnly = 0;
    const char *name = count == 2 ? arguments[1] : NULL;
    if (count == 3 && (!strcmp(arguments[1], "--config") || !strcmp(arguments[1], "--configure"))) {
        configureOnly = !strcmp(arguments[1], "--configure");
        if (!launcherOptions(arguments[2], configuredGame, sizeof configuredGame, &configuredScreen, &configuredSound, switches)) return 2;
        name = configuredGame;
    } else if (count > 2 || (name && name[0] == '-')) {
        fprintf(stderr, "usage: Arcade [GAME] | --list-games | --config FILE | --configure FILE | -l | -t | -c GAME PICTURES\n"); return 2;
    }
    Game *wanted = name ? findGame(&collection, name) : NULL;
    if (name && (!wanted || wanted->missingCount || !wanted->chipCount)) { fprintf(stderr, "Arcade: %s cannot be played\n", name); return 1; }
    if (configuredGame[0]) { launcherPath = arguments[2]; launcherGame = wanted; }
    startApplication("Arcade");
    loadSystemSettings();
    mkdir(OWN_FOLDER, 0755);
    for (int number = 0; number < shownCount; number++) loadSwitches(shownGames[number]);
    loadOpenPlaces();
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    home = window = createWindow("Arcade", 720, 600, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 660;
    home->smallestHeight = 560;
    home->fillWanted = fillScreen;
    rememberWindow(home, "");
    homeButton = playButton = prepareWindow(home);
    watchDisplay(takeDisplay);
    Menu *menu = createMainMenu("Arcade", "Games of old arcade boards, from their chips."), *view = addSubmenu(menu, "Game");
    char setting[8];
    coinItem = addMenuItem(view, "Insert Coin", 'i', insertCoin);
    pauseItem = addMenuItem(view, "Pause", 'p', pauseGame);
    resetItem = addMenuItem(view, "Reset", 'r', resetGame);
    screenItem = addMenuItem(view, "Full Screen", 'f', switchScreen);
    startItem = addMenuItem(view, "Start in Full Screen", 0, switchStart);
    startItem->isChecked = loadSetting("Arcade", "Full Screen", setting, sizeof setting) > 0 && setting[0] == 'y';
    soundItem = addMenuItem(view, "Sound", 's', switchSound);
    soundItem->isChecked = loadSetting("Arcade", "Sound", setting, sizeof setting) < 0 || setting[0] == 'y';
    expandItem = addMenuItem(view, "Expand Zip", 0, expandPlace);
    compressItem = addMenuItem(view, "Compress Folder", 0, compressPlace);
    listItem = addMenuItem(menu, "All Games", 'g', showList);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    if (configuredScreen >= 0) startItem->isChecked = configuredScreen;
    if (configuredSound >= 0) soundItem->isChecked = configuredSound;
    if (wanted && !takeSwitches(wanted, switches)) { fprintf(stderr, "Arcade: invalid cabinet setting\n"); return 2; }
    showItems();
    if (wanted) openWanted(wanted, configureOnly);
    launcherPort = x51PublishPort("Arcade");
    if (launcherPort >= 0) watchDescriptor(launcherPort, hearLauncher);
    repeatEvery(16, watchControllers);
    runApplication();
    return 0;
}
