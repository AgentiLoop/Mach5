// PS2: a PlayStation 2. The machine is in X51/PS2; here is the window around it. It needs the ROM of somebody's own console, which are
// files that are not X51's: 4 MB each, in /Home/PS2 or /System/PS2, with the console's settings beside it as .NVM, and maybe rom1.bin.
// Programs (.elf) and discs (.iso, .bin) are in /Home/PS2.
//   PS2 [FILE]                    the window, with that program or disc if one is named
//   PS2 -c ROM FIELDS [FILE]      runs it without a window or anybody at it; the last picture's checksum, and how long it took
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "Toolkit.h"
#include "GsDraw.h"
#include "Ps2.h"

#define OWN_FOLDER "/Home/PS2"
#define SYSTEM_FOLDER "/System/PS2"
#define MARGIN 16
#define ROW_HEIGHT 26
#define LIST_TOP 76
#define HINTS_HEIGHT 64
#define MOST_ROWS 256
#define MOST_ROMS 16
#define MOST_LATE 100000                // microseconds: when it is later than that, it goes on without what it missed
#define SOUND_RATE 22050                // of /dev/sound

enum { KeyA = 0x04, KeyD = 0x07, KeyE, KeyI = 0x0C, KeyJ, KeyK, KeyL, KeyP = 0x13, KeyQ, KeyR, KeyS, KeyW = 0x1A, KeyX, KeyZ = 0x1D, Key1 = 0x1E, Key3 = 0x20, KeyReturn = 0x28, KeyEscape, KeyBackspace, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

static char roms[MOST_ROMS][X51_LONGEST_PATH], rows[MOST_ROWS][X51_LONGEST_PATH];       // rows[0]: "", the console's own browser
static int romCount, rowCount, chosenRom, chosenRow, topRow;
static Window *window, *home;           // home: the ordinary one; window: the one in use
static Menu *romMenu;
static MenuItem *romItems[MOST_ROMS], *pauseItem, *resetItem, *listItem, *screenItem, *soundItem, *originalItem;

static Ps2 *machine;                    // NULL while the list is shown
static GsDraw *drawer;
static uint8_t *program;
static char settingsPath[X51_LONGEST_PATH];
static uint32_t savedChanges;

// The console has a thread of its own. These are for both.
static pthread_t thread;
static int soundDevice = -1;
static volatile int soundVolume, isPaused, isLeaving, wantsReset, wantsList, hasFocus;
static volatile uint32_t heldKeys, heldSticks;     // sticks: left one's right, left, down, up, then the right one's
static int wakes[2] = { -1, -1 };       // a picture is finished
static atomic_int isAwake;
static void pictureFinished(void *nothing) { if (!atomic_exchange(&isAwake, 1)) write(wakes[1], "", 1); }
static uint64_t now(void) { struct X51Clock clock; x51ReadUptime(&clock); return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }

// MARK: - Files

static uint8_t *readFile(const char *path, size_t most, size_t *size) {
    FILE *from = fopen(path, "rb");
    uint8_t *bytes = NULL;
    long length = from && fseek(from, 0, SEEK_END) == 0 ? ftell(from) : -1;
    if (length > 0 && (size_t)length <= most && fseek(from, 0, SEEK_SET) == 0 && (bytes = malloc((size_t)length)) && fread(bytes, 1, (size_t)length, from) != (size_t)length) { free(bytes); bytes = NULL; }
    if (from) fclose(from);
    *size = bytes ? (size_t)length : 0;
    return bytes;
}
static const char *nameOf(const char *path) { const char *slash = strrchr(path, '/'); return slash ? slash + 1 : path; }
static int endsWith(const char *path, const char *ending) { const char *dot = strrchr(path, '.'); return dot && !strcasecmp(dot, ending); }
static int compare(const void *left, const void *right) { return strcasecmp(nameOf(left), nameOf(right)); }
static int isRom(const char *path) {
    static char bytes[0x4000];
    FILE *from = endsWith(path, ".bin") ? fopen(path, "rb") : NULL;
    size_t count = from && fseek(from, 0, SEEK_END) == 0 && ftell(from) == (long)PS2_ROM && fseek(from, 0, SEEK_SET) == 0 ? fread(bytes, 1, sizeof bytes, from) : 0;
    if (from) fclose(from);
    for (size_t at = 0; at + 16 <= count; at += 16) if (!memcmp(bytes + at, "RESET\0\0\0\0", 10)) return 1;
    return 0;
}
static void readFolder(const char *path) {
    DIR *folder = opendir(path);
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        char inner[X51_LONGEST_PATH];
        if (entry->d_name[0] == '.' || snprintf(inner, sizeof inner, "%s/%s", path, entry->d_name) >= (int)sizeof inner || !strcasecmp(entry->d_name, "rom1.bin")) continue;
        if (isRom(inner)) { if (romCount < MOST_ROMS) strlcpy(roms[romCount++], inner, sizeof roms[0]); }
        else if ((endsWith(inner, ".elf") || endsWith(inner, ".iso") || endsWith(inner, ".bin")) && rowCount < MOST_ROWS && strcmp(path, SYSTEM_FOLDER)) strlcpy(rows[rowCount++], inner, sizeof rows[0]);
    }
    if (folder) closedir(folder);
}
static void look(void) {
    romCount = 0; rowCount = 1; rows[0][0] = 0;
    readFolder(OWN_FOLDER); readFolder(SYSTEM_FOLDER);
    qsort(roms, (size_t)romCount, sizeof roms[0], compare); qsort(rows + 1, (size_t)rowCount - 1, sizeof rows[0], compare);
    char wanted[X51_LONGEST_PATH];
    chosenRom = 0;
    if (loadSetting("PS2", "Console", wanted, sizeof wanted) > 0) { for (int index = 0; index < romCount; index++) if (!strcmp(nameOf(roms[index]), wanted)) chosenRom = index; }
    else for (int index = 0; index < romCount; index++) if (strstr(roms[index], "39001")) chosenRom = index;        // one whose pictures come 60 times a second
    if (chosenRow >= rowCount) chosenRow = 0;
}

// What the console keeps while it is off: at first as in the file beside its ROM, then in a file of its own.
static void readSettings(const char *rom) {
    char beside[X51_LONGEST_PATH];
    strlcpy(beside, rom, sizeof beside);
    char *ending = strrchr(beside, '.');
    if (ending) *ending = 0;
    snprintf(settingsPath, sizeof settingsPath, OWN_FOLDER "/%s.settings", nameOf(beside));
    strlcat(beside, ".NVM", sizeof beside);
    size_t size;
    uint8_t *bytes = readFile(settingsPath, PS2_SETTINGS, &size);
    if (!bytes) bytes = readFile(beside, PS2_SETTINGS, &size);
    if (size == PS2_SETTINGS) memcpy(machine->settings, bytes, size);
    free(bytes);
    savedChanges = machine->settingChanges;
}
static void saveSettings(void) {
    if (machine->settingChanges == savedChanges) return;
    FILE *to = fopen(settingsPath, "wb");
    int isGood = to && fwrite(machine->settings, 1, PS2_SETTINGS, to) == PS2_SETTINGS;
    if (to && fclose(to) == 0 && isGood) savedChanges = machine->settingChanges;
}

// MARK: - The machine

static void closeMachine(void) {
    if (machine) ps2DiscClose(machine->disc);
    gsDrawClose(drawer); ps2Close(machine); free(program);
    machine = NULL; drawer = NULL; program = NULL;
}
static int openMachine(const char *rom, const char *path, char *problem, size_t room) {
    size_t size;
    snprintf(problem, room, "There is not enough memory.");
    machine = ps2Open();
    uint8_t *bytes = machine ? readFile(rom, PS2_ROM, &size) : NULL;
    if (machine && !bytes) snprintf(problem, room, "The console's ROM cannot be read.");
    int isGood = bytes && ps2SetRom(machine, bytes, size, problem, room);
    free(bytes);
    if (isGood) {
        char more[X51_LONGEST_PATH];
        snprintf(more, sizeof more, "%.*srom1.bin", (int)(nameOf(rom) - rom), rom);
        if ((bytes = readFile(more, PS2_ROM, &size))) { ps2SetMoreRom(machine, 0, bytes, size); free(bytes); }
        if (path && path[0] && endsWith(path, ".elf")) {
            program = readFile(path, 64u << 20, &size);
            if (!program) { snprintf(problem, room, "The program cannot be read."); isGood = 0; } else isGood = ps2SetProgram(machine, program, size, problem, room);
        } else if (path && path[0]) { isGood = (machine->disc = ps2DiscOpen(path, problem, room)) != NULL; machine->startsDisc = 1; }
    }
    if (isGood) isGood = (drawer = gsDrawOpen(&machine->gs, 640, 480, 1, problem, room)) != NULL;
    if (!isGood) { closeMachine(); return 0; }
    machine->clock = time(NULL);
    long processors = sysconf(_SC_NPROCESSORS_ONLN);
    if (processors > 1) gsStartThreads(&machine->gs, processors > 2 ? 2 : 1);
    ps2Reset(machine);
    return 1;
}

static uint8_t stickByte(int32_t value) { int byte = 128 + value / 256; return (uint8_t)(byte < 0 ? 0 : byte > 255 ? 255 : byte); }
static uint8_t keyStick(uint32_t held, int shift, uint8_t otherwise) { return held >> shift & 1 ? 255 : held >> (shift + 1) & 1 ? 0 : otherwise; }
static void usePads(void) {
    static const struct { uint8_t from; uint16_t to; } buttons[] = { { X51ButtonSouth, Ps2Cross }, { X51ButtonEast, Ps2Circle }, { X51ButtonWest, Ps2Square }, { X51ButtonNorth, Ps2Triangle }, { X51ButtonStart, Ps2Start }, { X51ButtonSelect, Ps2Select },
        { X51ButtonUp, Ps2Up }, { X51ButtonDown, Ps2Down }, { X51ButtonLeft, Ps2Left }, { X51ButtonRight, Ps2Right }, { X51ButtonLeftShoulder, Ps2L1 }, { X51ButtonRightShoulder, Ps2R1 }, { X51ButtonLeftTrigger, Ps2L2 }, { X51ButtonRightTrigger, Ps2R2 } };
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int count = hasFocus ? x51ReadControllers(controllers, X51_CONTROLLER_LIMIT) : 0, pad = 0;
    Ps2Pad pads[2] = { { 1, 0, 128, 128, 128, 128 } };
    for (int place = 0; place < count && pad < 2; place++) {
        const struct X51Controller *one = &controllers[place];
        if (one->kind != X51ControllerPad && one->kind != X51ControllerStick) continue;
        Ps2Pad *to = &pads[pad++];
        *to = (Ps2Pad){ 1, 0, stickByte(one->axes[X51AxisRightX]), stickByte(one->axes[X51AxisRightY]), stickByte(one->axes[X51AxisLeftX]), stickByte(one->axes[X51AxisLeftY]) };
        for (size_t index = 0; index < sizeof buttons / sizeof buttons[0]; index++) if (one->buttons >> buttons[index].from & 1) to->buttons |= buttons[index].to;
        if (one->buttons >> X51ButtonGuide & 1) wantsList = 1;
    }
    uint32_t sticks = heldSticks;
    pads[0].buttons |= (uint16_t)heldKeys;
    pads[0].leftX = keyStick(sticks, 0, pads[0].leftX); pads[0].leftY = keyStick(sticks, 2, pads[0].leftY);
    pads[0].rightX = keyStick(sticks, 4, pads[0].rightX); pads[0].rightY = keyStick(sticks, 6, pads[0].rightY);
    memcpy(machine->pads, pads, sizeof pads);
}
static void playSound(void) { // /dev/sound has one channel and fewer samples: each is the middle of those it stands for
    static int16_t heard[4096][2];
    static uint8_t bytes[4096];
    static int sum, some;
    static uint32_t part;
    uint32_t count = spuTake(&machine->spu, heard, 4096), size = 0;
    int volume = soundVolume;
    for (uint32_t index = 0; index < count; index++) {
        sum += heard[index][0] + heard[index][1]; some += 2; part += SOUND_RATE;
        if (part < SPU_RATE) continue;
        int sample = sum / some * volume / 10000;
        part -= SPU_RATE; sum = some = 0;
        bytes[size++] = (uint8_t)(sample >> 8); bytes[size++] = (uint8_t)sample;
    }
    if (soundDevice >= 0 && volume && size) write(soundDevice, bytes, size);        // fails where there is no sound
}
static void *runMachine(void *nothing) {
    uint64_t due = now();
    while (!isLeaving) {
        if (wantsReset) { wantsReset = 0; ps2Reset(machine); due = now(); }
        if (isPaused || machine->ee.stopped) { x51Sleep(10); due = now(); continue; }
        usePads();
        ps2RunField(machine);
        playSound();
        if (machine->fields % 60 == 0) saveSettings();
        due += ps2FieldLength(machine);
        uint64_t time = now();
        if (time < due) x51Sleep((uint32_t)((due - time) / 1000)); else if (time > due + MOST_LATE) due = time;
    }
    return nothing;
}

// MARK: - The window

static void showItems(void) {
    if (!pauseItem) return;
    pauseItem->isDisabled = resetItem->isDisabled = listItem->isDisabled = !machine;
    pauseItem->isChecked = isPaused; screenItem->isChecked = window != home;
    for (int index = 0; index < romCount && romItems[index]; index++) romItems[index]->isChecked = index == chosenRom;
    redrawMenu(pauseItem->menu); redrawMenu(listItem->menu); redrawMenu(romMenu);
    redrawWindow(window);
}
static void leaveScreen(void);
static void showList(MenuItem *item) {
    if (!machine) return;
    isLeaving = 1; pthread_join(thread, NULL);
    saveSettings();
    closeMachine();
    isPaused = wantsList = 0; heldKeys = heldSticks = 0;
    if (window != home) leaveScreen();
    retitleWindow(home, "PS2");
    showItems();
}
static void fitPicture(int *width, int *height) { // as large as fits, of the shape of a television
    *width = window->width; *height = window->height;
    if (*width * 3 > *height * 4) *width = *height * 4 / 3; else *height = *width * 3 / 4;
    gsDrawOptions(drawer, originalItem->isChecked);
    gsDrawResize(drawer, *width, *height, window->surface.scale ? window->surface.scale : 1);
}
static void run(const char *path) {
    char problem[300] = "";
    showList(NULL);
    if (!romCount) { showNotice("PS2 needs a console's ROM", "Put the ROM of your own PlayStation 2, a file of 4 MB that ends in .bin, into " OWN_FOLDER "."); return; }
    if (!openMachine(roms[chosenRom], path, problem, sizeof problem)) { showNotice("PS2 cannot run this", problem); showItems(); return; }
    readSettings(roms[chosenRom]);
    isLeaving = isPaused = wantsReset = 0;
    f3Tell(gsDrawSpace(drawer), pictureFinished, NULL);
    int width, height;
    fitPicture(&width, &height);
    if (pthread_create(&thread, NULL, runMachine, NULL)) { closeMachine(); showNotice("PS2 cannot run this", "There is not enough memory."); showItems(); return; }
    retitleWindow(home, path[0] ? nameOf(path) : "PlayStation 2");
    showItems();
}
static void chooseRow(int row) {
    int shown = (window->height - LIST_TOP - HINTS_HEIGHT) / ROW_HEIGHT;
    if (row < 0 || row >= rowCount) return;
    chosenRow = row;
    if (row < topRow) topRow = row;
    if (row >= topRow + shown) topRow = row - shown + 1;
    redrawWindow(window);
}
static void chooseRom(MenuItem *item) {
    for (int index = 0; index < romCount; index++) if (item == romItems[index]) chosenRom = index;
    saveSetting("PS2", "Console", nameOf(roms[chosenRom]));
    showItems();
}
static void pauseProgram(MenuItem *item) { if (machine) { isPaused = !isPaused; showItems(); } }
static void restart(MenuItem *item) { if (machine) { wantsReset = 1; isPaused = 0; showItems(); } }
static void switchSetting(MenuItem *item) { item->isChecked = !item->isChecked; saveSetting("PS2", item == soundItem ? "Sound" : "Original Pixels", item->isChecked ? "yes" : "no"); redrawMenu(item->menu); redrawWindow(window); }
static void openWanted(const char *path) { if (path && *path) run(path); }
static void openProgram(MenuItem *item) { if (window != home) leaveScreen(); askForText("Open a program", "Path of a program (.elf) or a disc (.iso, .bin).", OWN_FOLDER "/", "Open", openWanted); }
static void dropped(Window *shown, int x, int y, const char *payload) { char path[X51_LONGEST_PATH]; int left, top; if (nextCarried(payload, &left, &top, path)) run(path); }

static uint32_t buttonOf(uint32_t usage) {
    switch (usage) {
    case KeyX: return Ps2Cross; case KeyZ: return Ps2Square; case KeyS: return Ps2Triangle; case KeyD: return Ps2Circle; case KeyReturn: return Ps2Start; case KeyBackspace: return Ps2Select;
    case KeyQ: return Ps2L1; case KeyW: return Ps2R1; case Key1: return Ps2L2; case Key3: return Ps2R2;
    case KeyUp: return Ps2Up; case KeyDown: return Ps2Down; case KeyLeft: return Ps2Left; case KeyRight: return Ps2Right;
    }
    return 0;
}
static uint32_t stickOf(uint32_t usage) { return usage == KeyL ? 16 : usage == KeyJ ? 32 : usage == KeyK ? 64 : usage == KeyI ? 128 : 0; }
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (shown != window || modifiers & X51_MODIFIER_COMMAND) return;
    if (usage == KeyEscape) { if (window != home) leaveScreen(); else showList(NULL); return; }
    if (machine) { if (usage == KeyP) pauseProgram(NULL); heldKeys |= buttonOf(usage); heldSticks |= stickOf(usage); return; }
    if (usage == KeyUp) chooseRow(chosenRow - 1); else if (usage == KeyDown) chooseRow(chosenRow + 1); else if (usage == KeyReturn) run(rows[chosenRow]);
}
static void keyReleased(Window *shown, uint32_t usage) { heldKeys &= ~buttonOf(usage); heldSticks &= ~stickOf(usage); }
static void changeFocus(Window *shown) { heldKeys = heldSticks = 0; }
static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static int lastRow = -1;
    static uint32_t lastClick;
    int row = topRow + (y - LIST_TOP) / ROW_HEIGHT;
    if (shown != window || kind != WindowButtonDown || button || machine || y < LIST_TOP || y >= window->height - HINTS_HEIGHT || row >= rowCount) return;
    uint32_t time = x51Milliseconds();
    int isSecond = row == lastRow && time - lastClick < 400;
    lastRow = row; lastClick = time;
    chooseRow(row);
    if (isSecond) run(rows[row]);
}
static void scroll(Window *shown, int lines) {
    int last = rowCount - (window->height - LIST_TOP - HINTS_HEIGHT) / ROW_HEIGHT;
    if (shown != window || machine) return;
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(window);
}
static void drawList(Window *shown) {
    const Surface *surface = &shown->surface;
    char line[X51_LONGEST_PATH + 64];
    int width = shown->width - 2 * MARGIN, bottom = shown->height - HINTS_HEIGHT;
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    drawText(&boldFont, surface, MARGIN, MARGIN, "PlayStation 2", COLOR_INK);
    if (romCount) snprintf(line, sizeof line, "Console: %s", nameOf(roms[chosenRom])); else snprintf(line, sizeof line, "There is no console's ROM: a file of 4 MB that ends in .bin, in " OWN_FOLDER);
    drawText(&smallFont, surface, MARGIN, MARGIN + boldFont.cellHeight + 6, fittedText(&smallFont, line, width), COLOR_INK_QUIET);
    for (int row = topRow; row < rowCount && LIST_TOP + (row - topRow + 1) * ROW_HEIGHT <= bottom; row++) {
        int top = LIST_TOP + (row - topRow) * ROW_HEIGHT;
        if (row == chosenRow) fill(surface, MARGIN - 8, top, width + 16, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
        drawText(&smallFont, surface, MARGIN, top + (ROW_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, row ? nameOf(rows[row]) : "The console's own browser", width), row == chosenRow ? 0xFFFFFFFF : COLOR_INK);
    }
    fill(surface, MARGIN, bottom, width, 1, COLOR_EDGE);
    drawText(&smallFont, surface, MARGIN, bottom + 10, fittedText(&smallFont, "X cross   D circle   Z square   S triangle   Q W L1 R1   1 3 L2 R2   I J K L right stick", width), COLOR_INK_QUIET);
    drawText(&smallFont, surface, MARGIN, bottom + 10 + smallFont.cellHeight + 6, fittedText(&smallFont, "Return start   Backspace select   P pause   Esc back to this list", width), COLOR_INK_QUIET);
}
static void draw(Window *shown) {
    const Surface *surface = &shown->surface;
    if (shown != window) { fill(surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }
    if (!machine) { drawList(shown); return; }
    int width, height;
    fitPicture(&width, &height);
    fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    const Surface *newest = f3Show(gsDrawSpace(drawer), 0);
    if (newest) placeSurface(X51DrawCopy, newest, surface, (shown->width - newest->width) / 2, (shown->height - newest->height) / 2);
    char status[128] = "";
    if (machine->ee.stopped) snprintf(status, sizeof status, "It stopped at %08x: %s", (unsigned)machine->ee.stoppedAt, machine->ee.stopped); else if (isPaused) strlcpy(status, "Paused", sizeof status);
    if (!status[0]) return;
    int across = textWidth(&boldFont, status), left = (shown->width - across) / 2, middle = shown->height / 2;
    fill(surface, left - 16, middle - 20, across + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
    drawText(&boldFont, surface, left, middle - boldFont.cellHeight / 2, status, COLOR_INK);
}
static void hearPicture(int descriptor) { char byte; read(descriptor, &byte, 1); atomic_store(&isAwake, 0); if (machine) redrawWindow(window); }
static void prepareWindow(Window *made) {
    made->draw = draw; made->keyPressed = keyPressed; made->keyReleased = keyReleased; made->focusChanged = changeFocus;
    made->pointerEvent = usePointer; made->scrolled = scroll; made->dropped = dropped;
}
static void enterScreen(void) {
    if (window != home) return;
    struct X51DisplayInformation display = readDisplay();
    window = createWindow(home->title, (int)display.width, (int)display.height, WindowStyleWhole | WindowStyleStays);
    window->isAuxiliary = 1;
    tellServer(WindowPointerVisibility, "hidden");
    prepareWindow(window);
    showItems();
}
static void leaveScreen(void) {
    if (window == home) return;
    Window *screen = window;
    window = home;
    closeWindow(screen);
    tellServer(WindowPointerVisibility, "visible");
    heldKeys = heldSticks = 0;
    showItems();
}
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }
static void tend(void) { // what the machine's thread has noticed
    static int hasStopped;
    hasFocus = window->isFocused;
    soundVolume = !soundItem->isChecked ? 0 : systemSettings.volume * systemSettings.volume;
    if (!machine) { takeControllerKeys(window, KeyEscape); return; }
    if ((machine->ee.stopped != NULL) != hasStopped) { hasStopped = !hasStopped; redrawWindow(window); }
    if (wantsList) showList(NULL);
}
static void leave(MenuItem *item) { showList(NULL); quitProgram(item); }

static void say(void *context, char letter) { putchar(letter); }
static int check(const char *rom, long fields, const char *path) {
    char problem[300] = "";
    if (!openMachine(rom, path, problem, sizeof problem)) { fprintf(stderr, "PS2: %s\n", problem); return 1; }
    char beside[X51_LONGEST_PATH];
    strlcpy(beside, rom, sizeof beside);
    if (strrchr(beside, '.')) *strrchr(beside, '.') = 0;
    strlcat(beside, ".NVM", sizeof beside);
    size_t size;
    uint8_t *settings = readFile(beside, PS2_SETTINGS, &size);
    if (size == PS2_SETTINGS) memcpy(machine->settings, settings, size);
    free(settings);
    machine->clock = 1767225600; machine->said = say;
    uint64_t start = now();
    long field = 0;
    for (; field < fields && !machine->ee.stopped; field++) ps2RunField(machine);
    gsFinish(&machine->gs);
    const Surface *shown = f3Show(gsDrawSpace(drawer), 1);
    uint32_t took = (uint32_t)((now() - start) / (uint64_t)(field ? field : 1)), sum = 2166136261u;
    F3Report report = f3Report(gsDrawSpace(drawer));
    GsDrawReport own = gsDrawReport(drawer);
    for (int y = 0; shown && y < shown->height * shown->scale; y++) for (int x = 0; x < shown->width * shown->scale * 4; x++) sum = (sum ^ ((const uint8_t *)shown->memory)[(size_t)y * shown->bytesPerRow + (size_t)x]) * 16777619u;
    printf("\nPS2: %ld fields, %u pictures, %u failed, the last one %08x, %u.%02u ms a field\n", field, (unsigned)report.pictures, (unsigned)report.failed, (unsigned)(shown ? sum : 0), (unsigned)(took / 1000), (unsigned)(took % 1000 / 10));
    printf("PS2: %u primitives, %u draws, %u brought back, %u pages loaded, %u textures read, %u not exact\n", (unsigned)machine->gs.drawn, (unsigned)report.draws, (unsigned)own.brought, (unsigned)own.loaded, (unsigned)own.decoded, (unsigned)own.inexact);
    if (machine->ee.stopped) printf("PS2: it stopped at %08x: %s\n", (unsigned)machine->ee.stoppedAt, machine->ee.stopped);
    if (machine->unknownCount) printf("PS2: %u times it wanted something that is not there yet, last at %08x\n", (unsigned)machine->unknownCount, (unsigned)machine->unknownAddress);
    int isStopped = machine->ee.stopped != NULL;
    closeMachine();
    return isStopped;
}

int main(int count, char **arguments) {
    if ((count == 4 || count == 5) && !strcmp(arguments[1], "-c") && atoi(arguments[3]) > 0) return check(arguments[2], atoi(arguments[3]), count == 5 ? arguments[4] : NULL);
    if (count > 2 || (count == 2 && arguments[1][0] == '-')) { fprintf(stderr, "usage: PS2 [FILE] | -c ROM FIELDS [FILE]\n"); return 2; }
    startApplication("PS2");
    mkdir(OWN_FOLDER, 0755);
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    home = window = createWindow("PS2", 720, 540, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 480; home->smallestHeight = 360; home->fillWanted = fillScreen;
    prepareWindow(home);
    watchDisplay(takeDisplay);
    look();
    char setting[16];
    Menu *menu = createMainMenu("PS2", "A PlayStation 2, written for X51 from scratch. It needs the ROM of your own console."), *game = addSubmenu(menu, "Game");
    pauseItem = addMenuItem(game, "Pause", 'p', pauseProgram);
    resetItem = addMenuItem(game, "Reset", 'r', restart);
    screenItem = addMenuItem(game, "Full Screen", 'f', switchScreen);
    soundItem = addMenuItem(game, "Sound", 's', switchSetting);
    soundItem->isChecked = loadSetting("PS2", "Sound", setting, sizeof setting) <= 0 || setting[0] == 'y';
    originalItem = addMenuItem(game, "Original Pixels", 0, switchSetting);
    originalItem->isChecked = loadSetting("PS2", "Original Pixels", setting, sizeof setting) > 0 && setting[0] == 'y';
    romMenu = addSubmenu(menu, "Console");
    for (int index = 0; index < romCount; index++) romItems[index] = addMenuItem(romMenu, nameOf(roms[index]), 0, chooseRom);
    listItem = addMenuItem(menu, "All Games", 'g', showList);
    addMenuItem(menu, "Open...", 'o', openProgram);
    addMenuItem(menu, "Quit", 'q', leave);
    showMainMenu(menu);
    showItems();
    if (pipe(wakes) == 0) watchDescriptor(wakes[0], hearPicture);
    if (count == 2) run(arguments[1]);
    repeatEvery(16, tend);
    runApplication();
    return 0;
}
