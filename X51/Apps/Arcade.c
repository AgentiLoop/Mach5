// Arcade: plays the games of arcade boards from their chips. The boards are in X51/Arcade, the games
// they know in /System/Arcade/Games. Chips are looked for in /System/Arcade and in /Home/Arcade,
// in any folders and .zip archives there, whatever their names are.
//   Arcade [GAME]                 the window, with the game if one is named
//   Arcade -l                     says which games are complete, and which files belong to none
//   Arcade -c GAME PICTURES       plays without a window or anybody at it; the last picture's checksum and the time it took
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Arcade.h"
#include "Toolkit.h"

#define SYSTEM_FOLDER "/System/Arcade"
#define OWN_FOLDER "/Home/Arcade"
#define ROW_HEIGHT 24
#define LIST_WIDTH 330
#define MARGIN 14
#define SWITCHES_TOP 216
#define SHORTEST_HOLD 4         // pictures: how long a game sees a key that was only touched
#define MOST_PICTURES_AT_ONCE 4 // when the time for more has passed, they are left out

enum { KeyA = 0x04, KeyC = 0x06, KeyD = 0x07, KeyP = 0x13, KeyQ = 0x14, KeyR = 0x15, KeyS = 0x16, KeyW = 0x1A, KeyX = 0x1B, KeyZ = 0x1D, Key1 = 0x1E, Key2 = 0x1F, Key5 = 0x22, Key6 = 0x23, Key9 = 0x26,
       KeyReturn = 0x28, KeyEscape = 0x29, KeySpace = 0x2C, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

static Collection collection;
static Game **shownGames;       // those that are complete, by title
static int shownCount, unknownCount;
static int chosenRow, topRow;   // the row after the games stands for the files nobody knows
static Window *home, *window;   // the ordinary one, and the one in use: that, or one that is the whole screen
static Button *homeButton, *playButton;     // of each of them
static MenuItem *screenItem, *startItem, *pauseItem, *soundItem, *listItem, *resetItem, *coinItem;

static Board *board;            // NULL while the list is shown
static Game *game;
static int isPaused, isNewScene;
static int64_t dueTime;         // of the next picture, in microseconds
static uint32_t pictureCount, heldActions, touchedAt[ActionCount];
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
    findFiles(&collection, SYSTEM_FOLDER);
    findFiles(&collection, OWN_FOLDER);
    matchFiles(&collection);
    shownGames = calloc((size_t)collection.gameCount + 1, sizeof *shownGames);
    for (int number = 0; shownGames && number < collection.gameCount; number++) if (!collection.games[number].missingCount && collection.games[number].chipCount) shownGames[shownCount++] = &collection.games[number];
    if (shownGames) qsort(shownGames, (size_t)shownCount, sizeof *shownGames, compareGames);
    for (int number = 0; number < collection.fileCount; number++) if (!collection.files[number].isKnown) unknownCount++;
}

// A game's switches are kept as a digit for each.
static void loadSwitches(Game *one) {
    char text[64];
    int length = loadSetting("Arcade", one->name, text, sizeof text);
    for (int number = 0; number < length && number < one->controls->switchCount; number++) {
        int setting = text[number] - '0';
        if (setting >= 0 && setting < one->controls->switches[number].settingCount) one->chosen[number] = setting;
    }
}
static void saveSwitches(const Game *one) {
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
    redrawMenu(pauseItem->menu);
    playButton->page = board || chosenRow >= shownCount;    // of a page that is never shown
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
    heldActions = 0;
    changeSize(window);
    showItems();
}

static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }

static void leaveGame(void) {
    if (!board) return;
    closeBoard(board);
    board = NULL;
    game = NULL;
    isPaused = 0;
    window->isAnimating = 0;
    retitleWindow(home, "Arcade");
    rememberWindow(home, "");
    if (window != home) retitleWindow(window, home->title);
    showItems();
}

static void playGame(Game *one) {
    Board *opened = openBoard(&collection, one);
    if (!opened) {
        if (window != home) repeatEvery(1, leaveScreen);    // which the notice would be behind; not now, as a button of it may be what was pressed
        showNotice(one->title, "Its chips cannot be read, or there is not enough memory.");
        return;
    }
    closeBoard(board);
    board = opened;
    game = one;
    isPaused = 0;
    heldActions = 0;
    pictureCount = SHORTEST_HOLD;
    memset(touchedAt, 0, sizeof touchedAt);
    dueTime = now();
    retitleWindow(home, one->title);
    rememberWindow(home, one->name);
    if (window != home) retitleWindow(window, one->title); else if (startItem->isChecked) enterScreen();
    showItems();
}

static void playSound(void) {
    int volume = soundItem->isChecked ? systemSettings.volume * systemSettings.volume : 0;   // as the window server's sounds
    if (soundDevice >= 0 && volume && board->soundCount) {
        for (int number = 0; number < board->soundCount; number++) {
            uint16_t sample = (uint16_t)(board->sound[number] * volume / 10000);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            sample = (uint16_t)(sample << 8 | sample >> 8);
#endif
            board->sound[number] = (int16_t)sample;
        }
        if (write(soundDevice, board->sound, (size_t)board->soundCount * 2) < 0) { close(soundDevice); soundDevice = -1; }  // a computer without sound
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

static void runGame(void) {
    int64_t time = now(), length = 1000000000 / board->kind->picturesPerThousandSeconds;
    if (time < dueTime) { x51Sleep((uint32_t)((dueTime - time) / 1000) + 1); time = now(); }
    if (time - dueTime > MOST_PICTURES_AT_ONCE * length) dueTime = time;
    for (; dueTime <= time; dueTime += length) {
        uint32_t held = heldActions;
        for (int action = 1; action < ActionCount; action++) if (pictureCount - touchedAt[action] < SHORTEST_HOLD) held |= 1u << action;
        setPorts(board, game, leverAlone(leverAlone(held, ActionUp), ActionSecondUp));
        board->kind->runPicture(board);
        pictureCount++;
        playSound();
    }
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
    const Surface *surface = &shown->surface;
    static uint32_t row[512], *wide;
    static int wideCount;
    int width, height, scale = surface->scale, pixelWidth = shown->width * scale, pixelHeight = shown->height * scale;
    sizeOnMonitor(game, &width, &height);
    int factor = pixelWidth / width < pixelHeight / height ? pixelWidth / width : pixelHeight / height;
    if (factor < 1 || width > (int)(sizeof row / sizeof row[0])) return;
    int left = (pixelWidth - width * factor) / 2 / scale * scale, top = (pixelHeight - height * factor) / 2 / scale * scale;
    if (shown->needsEverything || isNewScene || isPaused) fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    else shown->changed = (Rectangle){ left / scale, top / scale, (width * factor + scale - 1) / scale, (height * factor + scale - 1) / scale };
    isNewScene = 0;
    finishDrawing();    // the rest is not Prism's work
    if (wideCount < width * factor) {
        free(wide);
        wide = malloc((size_t)(width * factor) * 4);
        wideCount = wide ? width * factor : 0;
        if (!wide) return;
    }
    for (int y = 0; y < height; y++) {
        readMonitorRow(board, game, y, row);
        uint32_t *next = wide;
        for (int x = 0; x < width; x++) { uint32_t pixel = bigEndian(row[x]); for (int copy = 0; copy < factor; copy++) *next++ = pixel; }
        for (int copy = 0; copy < factor; copy++) memcpy((char *)surface->memory + (size_t)(top + y * factor + copy) * surface->bytesPerRow + left * 4, wide, (size_t)(width * factor) * 4);
    }
    if (!isPaused) return;
    int textLeft = (shown->width - textWidth(&boldFont, "Paused")) / 2;
    fill(surface, textLeft - 16, shown->height / 2 - 20, textWidth(&boldFont, "Paused") + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
    drawText(&boldFont, surface, textLeft, shown->height / 2 - boldFont.cellHeight / 2, "Paused", COLOR_INK);
}

// MARK: The list

static int visibleRows(void) { return (window->height - 2 * MARGIN) / ROW_HEIGHT; }
static int rowCount(void) { return shownCount + (unknownCount > 0); }

static void chooseRow(int row) {
    int last = rowCount() - 1;
    chosenRow = row > last ? last : row;
    if (chosenRow < 0) chosenRow = 0;
    if (chosenRow < topRow) topRow = chosenRow;
    if (chosenRow >= topRow + visibleRows()) topRow = chosenRow - visibleRows() + 1;
    playButton->page = chosenRow >= shownCount;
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
        snprintf(line, sizeof line, "%08x  %s, %u bytes", (unsigned)collection.files[number].checksum, collection.files[number].name, (unsigned)collection.files[number].size);
        top = detail(surface, left, top, line, COLOR_INK);
    }
}

static void drawList(Window *shown) {
    const Surface *surface = &shown->surface;
    int left = LIST_WIDTH + MARGIN;
    char line[256];
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    if (!rowCount()) {
        int top = paragraph(&boldFont, surface, MARGIN, MARGIN, shown->width - MARGIN, "There are no games yet", COLOR_INK) + 8;
        top = paragraph(&smallFont, surface, MARGIN, top, shown->width - MARGIN, "Put the files from their chips, or .zip archives of them, into " OWN_FOLDER " and choose Look Again. They are known by what is in them, not by their names.", COLOR_INK_QUIET) + 8;
        if (collection.complaint[0]) paragraph(&smallFont, surface, MARGIN, top, shown->width - MARGIN, collection.complaint, COLOR_ACCENT_WARM);
        return;
    }
    fill(surface, 0, 0, LIST_WIDTH, shown->height, 0xFF131B27);
    fill(surface, LIST_WIDTH, 0, 1, shown->height, COLOR_EDGE);
    for (int row = topRow; row < rowCount() && row < topRow + visibleRows(); row++) {
        int top = MARGIN + (row - topRow) * ROW_HEIGHT, isChosen = row == chosenRow;
        if (isChosen) fill(surface, 6, top, LIST_WIDTH - 12, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
        if (row < shownCount) strlcpy(line, shownGames[row]->title, sizeof line); else snprintf(line, sizeof line, "%d files of no known game", unknownCount);
        drawText(&smallFont, surface, MARGIN, top + (ROW_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, line, LIST_WIDTH - 2 * MARGIN), isChosen ? 0xFFFFFFFF : row < shownCount ? COLOR_INK : COLOR_INK_QUIET);
    }
    if (chosenRow >= shownCount) { drawUnknownFiles(surface, left); return; }
    const Game *one = shownGames[chosenRow];
    setClip((Rectangle){ left, 0, shown->width - left - MARGIN, 52 });
    paragraph(&boldFont, surface, left, MARGIN, shown->width - MARGIN, one->title, COLOR_INK);
    clearClip();
    snprintf(line, sizeof line, "%s%s%s", one->maker, one->maker[0] ? ", " : "", one->year);
    int top = detail(surface, left, 58, line, COLOR_INK_QUIET);
    snprintf(line, sizeof line, "Board: %s", one->kind->title);
    top = detail(surface, left, top, line, COLOR_INK);
    setClip((Rectangle){ left, top, shown->width - left - MARGIN, 36 });
    paragraph(&smallFont, surface, left, top, shown->width - MARGIN, one->kind->parts, COLOR_INK_QUIET);
    clearClip();
    for (int number = 0; number < one->controls->switchCount; number++) {
        const Switch *each = &one->controls->switches[number];
        int place = SWITCHES_TOP + number * ROW_HEIGHT;
        if (place + ROW_HEIGHT > shown->height - 56 || !each->settingCount) continue;
        const char *name = each->settings[one->chosen[number]].name;
        int middle = left + (shown->width - left - MARGIN) / 2;
        drawText(&smallFont, surface, left, place, fittedText(&smallFont, each->title, middle - left - 8), COLOR_INK_QUIET);
        drawText(&smallFont, surface, middle, place, fittedText(&smallFont, name, shown->width - middle - MARGIN), COLOR_ACCENT);
    }
    detail(surface, left, shown->height - 46, "Arrows play, 5 is a coin, 1 and 2 start,", COLOR_INK_QUIET);
    detail(surface, left, shown->height - 28, window == home ? "P waits, Escape comes back here" : "P waits, Escape leaves the full screen", COLOR_INK_QUIET);
}

static void draw(Window *shown) {
    if (shown != window) { fill(&shown->surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }     // it is behind the other
    if (!board) { drawList(shown); return; }
    if (!isPaused) runGame();
    drawGame(shown);
    shown->isAnimating = !isPaused;
}

// MARK: What hands do

static void play(Window *shown, Button *button) { if (chosenRow < shownCount) playGame(shownGames[chosenRow]); }

static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (modifiers & X51_MODIFIER_COMMAND || shown != window) return;
    if (usage == KeyEscape && window != home) { leaveScreen(); return; }
    if (!board) {
        int typed = usage >= KeyA && usage <= KeyZ ? (int)('a' + usage - KeyA) : 0;
        if (usage == KeyUp) chooseRow(chosenRow - 1);
        else if (usage == KeyDown) chooseRow(chosenRow + 1);
        else if (usage == KeyReturn) play(shown, playButton);
        for (int step = 1; typed && step <= shownCount; step++) {
            int row = (chosenRow + step) % shownCount;
            if ((shownGames[row]->title[0] | 32) == typed) { chooseRow(row); break; }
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

static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static uint32_t lastClick;
    static int lastRow = -1;
    if (kind != WindowButtonDown || button || board) return;
    int row = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (x < LIST_WIDTH) {
        if (y < MARGIN || row >= rowCount() || row >= topRow + visibleRows()) return;
        uint32_t time = x51Milliseconds();
        int isSecond = row == lastRow && time - lastClick < 400;
        lastRow = row; lastClick = time;
        chooseRow(row);
        if (isSecond) play(shown, playButton);
        return;
    }
    int number = (y - SWITCHES_TOP) / ROW_HEIGHT;
    if (y < SWITCHES_TOP || y > shown->height - 56 || chosenRow >= shownCount || number >= shownGames[chosenRow]->controls->switchCount) return;
    Game *one = shownGames[chosenRow];
    if (!one->controls->switches[number].settingCount) return;
    one->chosen[number] = (one->chosen[number] + 1) % one->controls->switches[number].settingCount;
    saveSwitches(one);
    redrawWindow(shown);
}

static void scroll(Window *shown, int lines) {
    int last = rowCount() - visibleRows();
    if (board) return;
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(shown);
}

static void changeSize(Window *shown) {
    if (shown != window) return;
    isNewScene = 1;
    playButton->frame.x = shown->width - 104;
    if (!board) chooseRow(chosenRow);
}

static void insertCoin(MenuItem *item) { if (board) touch(ActionCoin1); }
static void pauseGame(MenuItem *item) {
    if (!board) return;
    isPaused = !isPaused;
    dueTime = now();
    showItems();
}
static void resetGame(MenuItem *item) { if (board) { board->kind->reset(board); isPaused = 0; dueTime = now(); showItems(); } }
static void showList(MenuItem *item) { leaveGame(); }
static void switchSound(MenuItem *item) {
    item->isChecked = !item->isChecked;
    redrawMenu(item->menu);
    saveSetting("Arcade", "Sound", item->isChecked ? "yes" : "no");
}
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void switchStart(MenuItem *item) {
    item->isChecked = !item->isChecked;
    redrawMenu(item->menu);
    saveSetting("Arcade", "Full Screen", item->isChecked ? "yes" : "no");
}
// Begins anew as a program, which forgets everything there was.
static void lookAgain(MenuItem *item) { launchProgram("/Apps/Arcade"); exit(0); }

// MARK: On the console

static int listGames(void) {
    for (int number = 0; number < shownCount; number++) printf("%-12s %-10s %s\n", shownGames[number]->name, shownGames[number]->kind->name, shownGames[number]->title);
    for (int number = 0; number < collection.fileCount; number++) if (!collection.files[number].isKnown) printf("unknown %08x %s %s\n", (unsigned)collection.files[number].checksum, collection.files[number].path, collection.files[number].name);
    printf("%d games of %d are complete, %d files belong to none\n", shownCount, collection.gameCount, unknownCount);
    if (collection.complaint[0]) printf("%s\n", collection.complaint);
    return collection.complaint[0] != 0;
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
        sum = checksumOf(sum, bytes, 3);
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
    made->resized = changeSize;
    return addButton(made, made->width - 104, 164, 90, 32, "Play", play);
}

int main(int count, char **arguments) {
    findGames();
    if (count == 2 && strcmp(arguments[1], "-l") == 0) return listGames();
    if (count == 4 && strcmp(arguments[1], "-c") == 0) return checkGame(arguments[2], atoi(arguments[3]));
    startApplication("Arcade");
    loadSystemSettings();
    mkdir(OWN_FOLDER, 0755);
    for (int number = 0; number < shownCount; number++) loadSwitches(shownGames[number]);
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    home = window = createWindow("Arcade", 640, 600, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 560;
    home->smallestHeight = 480;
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
    listItem = addMenuItem(menu, "All Games", 'g', showList);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    Game *wanted = count == 2 ? findGame(&collection, arguments[1]) : NULL;
    showItems();
    if (wanted && !wanted->missingCount) {
        for (int row = 0; row < shownCount; row++) if (shownGames[row] == wanted) chooseRow(row);
        playGame(wanted);
    }
    runApplication();
    return 0;
}
