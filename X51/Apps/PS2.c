// PS2: a PlayStation 2. The machine is in X51/PS2; here is the window around it. It needs the ROM of somebody's own console, which are
// files that are not X51's: 4 MB each, in /Home/PS2 or /System/PS2, with the console's settings beside it as .NVM, and maybe rom1.bin.
// Programs (.elf) and discs (.iso, .bin) are in /Home/PS2 and the folders in it. A folder with one disc is that disc; any other folder right
// in /Home/PS2 is a section of Game Changer. "browser" in place of a file is what the console itself shows without a disc.
//   PS2 [FILE]                    the window, with that program or disc if one is named
//   PS2 --list-games              all there are; --list-launcher-games those for Game Changer, with their folders and pictures
//   PS2 --config FILE             plays what Game Changer wrote into FILE; --configure FILE only shows it in the list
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
#define BROWSER "browser"               // among the paths of programs
#define LIST_WIDTH 330
#define MARGIN 14
#define ROW_HEIGHT 24
#define PLAY_TOP 148                    // these are where Arcade, VCS and Dcast have them
#define SCREEN_TOP 198
#define LAUNCHER_TOP 224
#define PICTURE_TOP 276
#define HINTS_HEIGHT 164
#define MOST_ROMS 16
#define MOST_LATE 100000                // microseconds: when it is later than that, it goes on without what it missed
#define SOUND_RATE 22050                // of /dev/sound

enum { KeyA = 0x04, KeyD = 0x07, KeyI = 0x0C, KeyJ, KeyK, KeyL, KeyP = 0x13, KeyQ, KeyS = 0x16, KeyW = 0x1A, KeyX, KeyZ = 0x1D, Key1 = 0x1E, Key3 = 0x20, KeyReturn = 0x28, KeyEscape, KeyBackspace, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

typedef struct { char path[X51_LONGEST_PATH], title[116]; int parent, depth, isFolder, isOpen; } Program;
static Program *programs;               // and the folders they are in, each before what is in it
static int programCount, programCapacity, chosenRow, topRow;
static char roms[MOST_ROMS][X51_LONGEST_PATH];
static int romCount, chosenRom;
static Window *window, *home;           // home: the ordinary one; window: the one in use
static Button *homeButton, *playButton;
static Menu *romMenu;
static MenuItem *romItems[MOST_ROMS], *pauseItem, *resetItem, *listItem, *screenItem, *startItem, *soundItem, *windowItem, *originalItem;

static Ps2 *machine;                    // NULL while the list is shown
static GsDraw *drawer;
static uint8_t *program;
static char settingsPath[X51_LONGEST_PATH], filePath[X51_LONGEST_PATH];
static const char *launcherPath;        // the configuration that Game Changer keeps for what is played
static uint32_t savedChanges;

// The console has a thread of its own. These are for both.
static pthread_t thread;
static int soundDevice = -1;
static volatile int soundVolume, isPaused, isLeaving, wantsReset, wantsList, wantsPause, hasFocus;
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
static int isDisc(const char *path) { return endsWith(path, ".iso") || endsWith(path, ".bin"); }
static int isRom(const char *path) {
    static char bytes[0x4000];
    FILE *from = endsWith(path, ".bin") ? fopen(path, "rb") : NULL;
    size_t count = from && fseek(from, 0, SEEK_END) == 0 && ftell(from) == (long)PS2_ROM && fseek(from, 0, SEEK_SET) == 0 ? fread(bytes, 1, sizeof bytes, from) : 0;
    if (from) fclose(from);
    for (size_t at = 0; at + 16 <= count; at += 16) if (!memcmp(bytes + at, "RESET\0\0\0\0", 10)) return 1;
    return 0;
}
static int addProgram(const char *path, const char *title, int parent, int depth, int isFolder) {
    if (programCount == programCapacity) {
        Program *grown = realloc(programs, (size_t)(programCapacity + 32) * sizeof *programs);
        if (!grown) return -1;
        programs = grown; programCapacity += 32;
    }
    Program *one = &programs[programCount];
    *one = (Program){ .parent = parent, .depth = depth, .isFolder = isFolder, .isOpen = 1 };
    strlcpy(one->path, path, sizeof one->path);
    strlcpy(one->title, title, sizeof one->title);
    char *ending = isFolder ? NULL : strrchr(one->title, '.');
    if (ending) *ending = 0;
    return programCount++;
}
static int compareNames(const void *left, const void *right) { return strcasecmp(*(char *const *)left, *(char *const *)right); }
static int takeRom(const char *path) { // 1: it is one, or a part of one, and so no program
    if (!strcasecmp(nameOf(path), "rom1.bin")) return 1;
    if (!isRom(path)) return 0;
    if (romCount < MOST_ROMS) strlcpy(roms[romCount++], path, sizeof roms[0]);
    return 1;
}
static void readRoms(const char *path) {
    DIR *directory = opendir(path);
    for (struct dirent *entry; directory && (entry = readdir(directory));) {
        char inner[X51_LONGEST_PATH];
        if (entry->d_name[0] != '.' && snprintf(inner, sizeof inner, "%s/%s", path, entry->d_name) < (int)sizeof inner) takeRom(inner);
    }
    if (directory) closedir(directory);
}
static void readFolder(const char *path, const char *title, int parent, int depth) {
    DIR *directory = depth > 16 ? NULL : opendir(path);
    if (!directory) return;
    int folder = addProgram(path, title, parent, depth, 1), count = 0, games = 0, last = 0;
    char **names = NULL;
    for (struct dirent *entry; folder >= 0 && (entry = readdir(directory));) {
        if (entry->d_name[0] == '.') continue;
        char **grown = realloc(names, (size_t)(count + 1) * sizeof *names);
        if (!grown) break;
        names = grown;
        if (!(names[count] = strdup(entry->d_name))) break;
        count++;
    }
    closedir(directory);
    if (count) qsort(names, (size_t)count, sizeof *names, compareNames);
    if (parent < 0 && folder >= 0) addProgram(BROWSER, "PS2 Browser", folder, depth + 1, 0);
    for (int number = 0; number < count; number++) {
        char inner[X51_LONGEST_PATH];
        if (snprintf(inner, sizeof inner, "%s/%s", path, names[number]) < (int)sizeof inner) {
            if (!isDisc(inner) && !endsWith(inner, ".elf")) readFolder(inner, names[number], folder, depth + 1);
            else if (!takeRom(inner)) addProgram(inner, names[number], folder, depth + 1, 0);
        }
        free(names[number]);
    }
    free(names);
    if (parent < 0) return;
    // The disc that is alone in its folder has the folder's name and place.
    for (int row = folder + 1; row < programCount; row++) if (!programs[row].isFolder) { games++; last = row; }
    if (games != 1 || programs[last].parent != folder || !isDisc(programs[last].path)) return;
    strlcpy(programs[folder].path, programs[last].path, sizeof programs[folder].path);
    programs[folder].isFolder = 0;
    programCount = folder + 1;
}
static void look(void) {
    romCount = programCount = 0;
    readFolder(OWN_FOLDER, "My games", -1, 0); readRoms(SYSTEM_FOLDER);
    qsort(roms, (size_t)romCount, sizeof roms[0], compare);
    char wanted[X51_LONGEST_PATH];
    chosenRom = 0;
    if (loadSetting("PS2", "Console", wanted, sizeof wanted) > 0) { for (int index = 0; index < romCount; index++) if (!strcmp(nameOf(roms[index]), wanted)) chosenRom = index; }
    else for (int index = 0; index < romCount; index++) if (strstr(roms[index], "39001")) chosenRom = index;        // one whose pictures come 60 times a second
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
    int count = hasFocus ? x51ReadControllers(controllers, X51_CONTROLLER_LIMIT) : 0, pad = 0, isGuide = 0;
    static int wasGuide;
    Ps2Pad pads[2] = { { 1, 0, 128, 128, 128, 128 } };
    for (int place = 0; place < count && pad < 2; place++) {
        const struct X51Controller *one = &controllers[place];
        if (one->kind != X51ControllerPad && one->kind != X51ControllerStick) continue;
        Ps2Pad *to = &pads[pad++];
        *to = (Ps2Pad){ 1, 0, stickByte(one->axes[X51AxisRightX]), stickByte(one->axes[X51AxisRightY]), stickByte(one->axes[X51AxisLeftX]), stickByte(one->axes[X51AxisLeftY]) };
        for (size_t index = 0; index < sizeof buttons / sizeof buttons[0]; index++) if (one->buttons >> buttons[index].from & 1) to->buttons |= buttons[index].to;
        const uint32_t both = 1u << X51ButtonSelect | 1u << X51ButtonStart;
        if ((one->buttons & both) == both) wantsList = 1;
        isGuide |= one->buttons >> X51ButtonGuide & 1;
    }
    if (isGuide && !wasGuide) wantsPause = 1;
    wasGuide = isGuide;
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
    x51KeepTime(1);
    while (!isLeaving) {
        usePads();
        if (wantsReset) { wantsReset = 0; ps2Reset(machine); due = now(); }
        if (isPaused || machine->ee.stopped) { x51Sleep(10); due = now(); continue; }
        ps2RunField(machine);
        playSound();
        if (machine->fields % 60 == 0) saveSettings();
        due += ps2FieldLength(machine);
        uint64_t time = now();
        if (time < due) x51Sleep((uint32_t)((due - time) / 1000)); else if (time > due + MOST_LATE) due = time;
    }
    return nothing;
}

static int isVisible(int row) {
    for (int parent = programs[row].parent; parent >= 0; parent = programs[parent].parent) if (!programs[parent].isOpen) return 0;
    return 1;
}
static int visibleCount(void) { int count = 0; for (int row = 0; row < programCount; row++) count += isVisible(row); return count; }
static int rowAt(int position) {
    for (int row = 0; row < programCount; row++) if (isVisible(row) && position-- == 0) return row;
    return -1;
}
static int positionOf(int row) { int position = 0; for (int before = 0; before < row; before++) position += isVisible(before); return position; }
static int visibleRows(void) { return (window->height - 2 * MARGIN) / ROW_HEIGHT; }
static int panelRight(void) { return (window->width < LIST_WIDTH + 468 ? window->width : LIST_WIDTH + 468) - MARGIN; }
static int canPlay(void) { return chosenRow >= 0 && chosenRow < programCount && !programs[chosenRow].isFolder; }

// MARK: - What Game Changer shows

// The programs in a row, itself or what is in that folder, and how many of them are there. `paths` may be NULL.
static int gamesWithin(int row, const char **paths, int *shown) {
    int count = 0;
    *shown = 0;
    for (int number = 0; number < programCount; number++) {
        int around = number;
        while (around >= 0 && around != row) around = programs[around].parent;
        if (around < 0 || programs[number].isFolder) continue;
        if (paths) paths[count] = programs[number].path;
        count++;
        *shown += isInGameChanger("PS2", programs[number].path, 1);
    }
    return count;
}
// They are taken out only if every one is there.
static void switchLauncher(void) {
    const char **paths = calloc((size_t)programCount + 1, sizeof *paths);
    int shown, count = paths ? gamesWithin(chosenRow, paths, &shown) : 0;
    if (count && !showInGameChanger("PS2", paths, count, shown < count)) showNotice("PS2", "What Game Changer shows could not be kept.");
    free(paths);
    redrawWindow(window);
}
// The folder right in the one with all, which is a section there; -1: none is around this row.
static int sectionOf(int row) {
    while (row >= 0 && programs[row].parent >= 0 && programs[programs[row].parent].parent >= 0) row = programs[row].parent;
    return row >= 0 && programs[row].isFolder && programs[row].parent >= 0 ? row : -1;
}
static Rectangle picturePlace(void) { return (Rectangle){ LIST_WIDTH + MARGIN, PICTURE_TOP, panelRight() - LIST_WIDTH - MARGIN, FOLDER_PICTURE_HEIGHT }; }
static void showPicture(void) { redrawWindow(window); }
static int hasPicture(int row) { int shown; return row >= 0 && sectionOf(row) == row && gamesWithin(row, NULL, &shown); }
static void listGames(int isForLauncher) {
    look();
    for (int row = 0; row < programCount; row++) {
        const Program *one = &programs[row];
        if (one->isFolder || (!strcmp(one->path, BROWSER) && !romCount) || strpbrk(one->path, "\t\r\n") || strpbrk(one->title, "\t\r\n") || (isForLauncher && !isInGameChanger("PS2", one->path, 1))) continue;
        int section = isForLauncher ? sectionOf(row) : -1;
        char picture[X51_LONGEST_PATH];
        if (section < 0 || strpbrk(programs[section].path, "\t\r\n")) { printf("%s\t%s\n", one->path, one->title); continue; }
        folderPicture("PS2", programs[section].path, "ps2", picture);
        printf("%s\t%s\t%s\t%s\n", one->path, one->title, programs[section].path, picture);
    }
}

// MARK: - The list

static void showItems(void) {
    if (!pauseItem) return;
    pauseItem->isDisabled = resetItem->isDisabled = listItem->isDisabled = !machine;
    pauseItem->isChecked = isPaused; screenItem->isChecked = window != home;
    playButton->page = machine || !canPlay();           // there are no tabs: 1 is out of sight
    for (int index = 0; index < MOST_ROMS && romItems[index]; index++) romItems[index]->isChecked = index == chosenRom && index < romCount;
    redrawMenu(pauseItem->menu); redrawMenu(listItem->menu); redrawMenu(romMenu);
    redrawWindow(window);
}
static void chooseRow(int row) {
    if (row < 0 || row >= programCount) return;
    chosenRow = row;
    int position = positionOf(row), last = visibleCount() - visibleRows();
    if (position < topRow) topRow = position;
    if (position >= topRow + visibleRows()) topRow = position - visibleRows() + 1;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    showItems();
}
static int rowOf(const char *path) { for (int row = 0; row < programCount; row++) if (!strcmp(programs[row].path, path)) return row; return -1; }
static void chooseRom(MenuItem *item) {
    for (int index = 0; index < romCount; index++) if (item == romItems[index]) chosenRom = index;
    saveSetting("PS2", "Console", nameOf(roms[chosenRom]));
    showItems();
}
static void lookAgain(MenuItem *item) {
    if (machine) return;
    char selected[X51_LONGEST_PATH] = "";
    if (chosenRow >= 0 && chosenRow < programCount) strlcpy(selected, programs[chosenRow].path, sizeof selected);
    topRow = 0;
    look();
    for (int index = 0; index < MOST_ROMS && (index < romCount || romItems[index]); index++) { // a menu loses no items: those of ROMs that are gone are empty
        if (!romItems[index]) romItems[index] = addMenuItem(romMenu, "", 0, chooseRom);
        strlcpy(romItems[index]->title, index < romCount ? nameOf(roms[index]) : "", sizeof romItems[index]->title);
        romItems[index]->isDisabled = index >= romCount;
    }
    chosenRow = rowOf(BROWSER);
    for (int row = 0; row < programCount && !selected[0]; row++) if (!programs[row].isFolder && strcmp(programs[row].path, BROWSER)) { chosenRow = row; break; }
    if (selected[0] && rowOf(selected) >= 0) chosenRow = rowOf(selected);
    chooseRow(chosenRow);
    showItems();
}

// MARK: - Running one

static void enterScreen(void);
static void leaveScreen(void);
static void showList(MenuItem *item) {
    if (!machine) return;
    isLeaving = 1; pthread_join(thread, NULL);
    saveSettings();
    closeMachine();
    isPaused = wantsList = wantsPause = 0; heldKeys = heldSticks = 0; filePath[0] = 0;
    if (window != home) leaveScreen();
    retitleWindow(home, "PS2"); rememberWindow(home, "");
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
    int isReady = romCount && openMachine(roms[chosenRom], strcmp(path, BROWSER) ? path : NULL, problem, sizeof problem);
    if (!isReady) {
        if (window != home) repeatEvery(1, leaveScreen);    // which the notice would be behind; not now, as a button of it may be what was pressed
        if (romCount) showNotice("PS2 cannot run this", problem); else showNotice("PS2 needs a console's ROM", "Put the ROM of your own PlayStation 2, a file of 4 MB that ends in .bin, into " OWN_FOLDER ".");
        showItems(); return;
    }
    readSettings(roms[chosenRom]);
    isLeaving = isPaused = wantsReset = 0;
    f3Tell(gsDrawSpace(drawer), pictureFinished, NULL);
    int width, height;
    fitPicture(&width, &height);
    if (pthread_create(&thread, NULL, runMachine, NULL)) { closeMachine(); showNotice("PS2 cannot run this", "There is not enough memory."); showItems(); return; }
    strlcpy(filePath, path, sizeof filePath);
    if (rowOf(path) >= 0) chooseRow(rowOf(path));
    retitleWindow(home, rowOf(path) >= 0 ? programs[rowOf(path)].title : nameOf(path)); rememberWindow(home, filePath);
    if (window != home) retitleWindow(window, home->title); else if (startItem->isChecked) enterScreen();
    showItems();
}
static void play(Window *shown, Button *button) { if (canPlay()) run(programs[chosenRow].path); }
static void pauseProgram(MenuItem *item) { if (machine) { isPaused = !isPaused; showItems(); } }
static void restart(MenuItem *item) { if (machine) { wantsReset = 1; isPaused = 0; showItems(); } }
static void openWanted(const char *path) { if (path && *path) run(path); }
static void openProgram(MenuItem *item) {
    if (window != home) leaveScreen();
    askForText("Open a program", "Path of a program (.elf) or a disc (.iso, .bin).", filePath[0] == '/' ? filePath : OWN_FOLDER "/", "Open", openWanted);
}
static void dropped(Window *shown, int x, int y, const char *payload) {
    char path[X51_LONGEST_PATH]; int left, top;
    if (!nextCarried(payload, &left, &top, path)) return;
    const char *ending = strrchr(path, '.');
    if (machine || !ending || (strcasecmp(ending, ".svg") && strcasecmp(ending, ".png") && strcasecmp(ending, ".webp"))) { run(path); return; }
    // A picture for the section of what is chosen, or of the row it was dropped on.
    int position = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (x < LIST_WIDTH && y >= MARGIN && position < topRow + visibleRows() && rowAt(position) >= 0) chooseRow(rowAt(position));
    int section = sectionOf(chosenRow);
    if (!hasPicture(section)) { showNotice("PS2", "Choose the folder with games that this picture is for, and drop it again."); return; }
    takeFolderPicture("PS2", programs[section].path, path, showPicture);
}

static void saveLauncher(void) {
    FILE *to = fopen(launcherPath, "a");
    if (to) fprintf(to, "\nfullscreen=%s\nsound=%s\n", startItem->isChecked ? "yes" : "no", soundItem->isChecked ? "yes" : "no");
    int failed = !to || ferror(to);
    if ((to && fclose(to)) || failed) showNotice("PS2", "Cannot save the game's launcher configuration.");
}
static void switchStart(MenuItem *item) {
    startItem->isChecked = !startItem->isChecked;
    if (launcherPath) saveLauncher(); else saveSetting("PS2", "Full Screen", startItem->isChecked ? "yes" : "no");
    showItems();
}
static void chooseResolution(MenuItem *item) {
    windowItem->isChecked = item == windowItem; originalItem->isChecked = item == originalItem;
    saveSetting("PS2", "Original Pixels", item == originalItem ? "yes" : "no");
    redrawMenu(item->menu); redrawWindow(window);
}
static void switchSound(MenuItem *item) {
    item->isChecked = !item->isChecked;
    if (launcherPath) saveLauncher(); else saveSetting("PS2", "Sound", item->isChecked ? "yes" : "no");
    redrawMenu(item->menu);
}

// MARK: - The window

static uint32_t buttonOf(uint32_t usage) {
    switch (usage) {
    case KeyX: return Ps2Cross; case KeyZ: return Ps2Square; case KeyS: return Ps2Triangle; case KeyD: return Ps2Circle; case KeyReturn: return Ps2Start; case KeyBackspace: return Ps2Select;
    case KeyQ: return Ps2L1; case KeyW: return Ps2R1; case Key1: return Ps2L2; case Key3: return Ps2R2;
    case KeyUp: return Ps2Up; case KeyDown: return Ps2Down; case KeyLeft: return Ps2Left; case KeyRight: return Ps2Right;
    }
    return 0;
}
static uint32_t stickOf(uint32_t usage) { return usage == KeyL ? 16 : usage == KeyJ ? 32 : usage == KeyK ? 64 : usage == KeyI ? 128 : 0; }
static void toggleFolder(int row) { programs[row].isOpen = !programs[row].isOpen; chooseRow(row); }
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (shown != window || modifiers & X51_MODIFIER_COMMAND) return;
    if (usage == KeyEscape) { if (window != home) leaveScreen(); else showList(NULL); return; }
    if (machine) {
        if (usage == KeyP) pauseProgram(NULL);
        heldKeys |= buttonOf(usage);
        heldSticks |= stickOf(usage);
        return;
    }
    if (chosenRow < 0) return;
    const Program *one = &programs[chosenRow];
    if (usage == KeyUp || usage == KeyDown) chooseRow(rowAt(positionOf(chosenRow) + (usage == KeyUp ? -1 : 1)));
    else if (usage == KeyReturn) { if (one->isFolder) toggleFolder(chosenRow); else play(shown, playButton); }
    else if (usage == KeyRight) { if (one->isFolder && !one->isOpen) toggleFolder(chosenRow); else if (one->isFolder) chooseRow(rowAt(positionOf(chosenRow) + 1)); }
    else if (usage == KeyLeft) { if (one->isFolder && one->isOpen) toggleFolder(chosenRow); else chooseRow(one->parent); }
    else if (usage >= KeyA && usage <= KeyZ) for (int step = 1; step <= programCount; step++) {
        int row = (chosenRow + step) % programCount;
        if (isVisible(row) && (programs[row].title[0] | 32) == (int)('a' + usage - KeyA)) { chooseRow(row); break; }
    }
}
static void keyReleased(Window *shown, uint32_t usage) { heldKeys &= ~buttonOf(usage); heldSticks &= ~stickOf(usage); }
static void changeFocus(Window *shown) { heldKeys = heldSticks = 0; }
static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static int lastRow = -1;
    static uint32_t lastClick;
    if (shown == window && !button && !machine && hasPicture(chosenRow)) pressFolderPicture(picturePlace(), kind, x, y, "PS2", programs[chosenRow].path, showPicture);
    if (shown != window || kind != WindowButtonDown || button || machine || chosenRow < 0) return;
    if (x < LIST_WIDTH) {
        int position = topRow + (y - MARGIN) / ROW_HEIGHT, row = rowAt(position);
        if (y < MARGIN || row < 0 || position >= topRow + visibleRows()) return;
        uint32_t time = x51Milliseconds();
        int isSecond = row == lastRow && time - lastClick < 400, arrow = MARGIN + programs[row].depth * 16;
        lastRow = row; lastClick = time;
        if (programs[row].isFolder && (isSecond || (x >= arrow - 4 && x < arrow + 14))) { lastRow = -1; toggleFolder(row); return; }
        chooseRow(row);
        if (isSecond) play(shown, playButton);
        return;
    }
    if (x < LIST_WIDTH + MARGIN || x >= panelRight()) return;
    if (canPlay() && y >= SCREEN_TOP && y < SCREEN_TOP + 26) {
        int wasWhole = window != home;
        if (startItem->isChecked || !wasWhole) switchStart(NULL);
        if (wasWhole) repeatEvery(1, leaveScreen);
    } else if (y >= LAUNCHER_TOP && y < LAUNCHER_TOP + 26) switchLauncher();
}
static void scroll(Window *shown, int lines) {
    int last = visibleCount() - visibleRows();
    if (shown != window || machine) return;
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(window);
}
static void changeSize(Window *shown) {
    if (shown != window) return;
    playButton->frame.width = panelRight() - playButton->frame.x;
    if (!machine) chooseRow(chosenRow);
}
static int paragraph(const Surface *surface, int left, int top, int right, const char *text, uint32_t color) {
    char line[256] = "";
    while (*text) {
        size_t length = strcspn(text, " "), before = strlen(line);
        if (before + length + 2 > sizeof line) break;
        snprintf(line + before, sizeof line - before, "%s%.*s", before ? " " : "", (int)length, text);
        if (before && textWidth(&smallFont, line) > right - left) {
            line[before] = 0; drawText(&smallFont, surface, left, top, line, color);
            top += smallFont.cellHeight + 3;
            snprintf(line, sizeof line, "%.*s", (int)length, text);
        }
        text += length; text += *text == ' ';
    }
    drawText(&smallFont, surface, left, top, fittedText(&smallFont, line, right - left), color);
    return top + smallFont.cellHeight + 3;
}
static void drawHints(const Surface *surface, int left, int right) {
    const struct { const char *key, *meaning; } hints[] = { { "Arrows", "Directions" }, { "X", "Cross" }, { "D", "Circle" }, { "Z", "Square" }, { "S", "Triangle" }, { "Q W", "L1 R1" }, { "1 3", "L2 R2" }, { "I J K L", "Right stick" },
        { "Return", "Start" }, { "Backspace", "Select" }, { "P", "Pause" }, { "Esc", window == home ? "Back to the list" : "Leave full screen" } };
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
static void drawFolderSign(const Surface *surface, int x, int top, int isOpen, uint32_t ink) {
    double middle = top + ROW_HEIGHT / 2.0;
    if (isOpen) { drawLine(surface, x, middle - 2, x + 4, middle + 2, 1.6, ink); drawLine(surface, x + 4, middle + 2, x + 8, middle - 2, 1.6, ink); }
    else { drawLine(surface, x + 2, middle - 4, x + 6, middle, 1.6, ink); drawLine(surface, x + 6, middle, x + 2, middle + 4, 1.6, ink); }
    fill(surface, x + 14, top + 6, 7, 5, 0xFFF2B95A)->cornerRadius = 1;
    fill(surface, x + 14, top + 8, 15, 10, 0xFF7CC3E6)->cornerRadius = 2;
}
static void drawList(Window *shown) {
    const Surface *surface = &shown->surface;
    int left = LIST_WIDTH + MARGIN, right = panelRight(), top = MARGIN + boldFont.cellHeight + 8, shownCount;
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    fill(surface, 0, 0, LIST_WIDTH, shown->height, 0xFF131B27);
    fill(surface, LIST_WIDTH, 0, 1, shown->height, COLOR_EDGE);
    for (int position = topRow; position < topRow + visibleRows() && rowAt(position) >= 0; position++) {
        int row = rowAt(position), y = MARGIN + (position - topRow) * ROW_HEIGHT, x = MARGIN + programs[row].depth * 16;
        const Program *one = &programs[row];
        uint32_t ink = row == chosenRow ? 0xFFFFFFFF : !one->isFolder && !isInGameChanger("PS2", one->path, 1) ? COLOR_INK_QUIET : COLOR_INK;
        if (row == chosenRow) fill(surface, 6, y, LIST_WIDTH - 12, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
        if (one->isFolder) { drawFolderSign(surface, x, y, one->isOpen, ink); x += 34; }
        drawText(&smallFont, surface, x, y + (ROW_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, one->title, LIST_WIDTH - MARGIN - x), ink);
    }
    if (chosenRow < 0) { paragraph(surface, left, MARGIN, right, "There is no folder " OWN_FOLDER ".", COLOR_INK); return; }
    const Program *one = &programs[chosenRow];
    int count = gamesWithin(chosenRow, NULL, &shownCount);
    drawText(&boldFont, surface, left, MARGIN, fittedText(&boldFont, one->title, right - left), COLOR_INK);
    if (one->isFolder) {
        top = paragraph(surface, left, top, right, one->path, COLOR_INK_QUIET) + 8;
        setClip((Rectangle){ left, top, right - left, LAUNCHER_TOP - 26 - top });
        paragraph(surface, left, top, right, one->parent >= 0 ? "Return opens or closes this folder." : "Discs (.iso, .bin), programs (.elf) and the ROM of your own console go in here. A folder is a section of Game Changer; one with a single disc is that game.", COLOR_INK);
        clearClip();
        if (!count) return;
        char line[80];
        snprintf(line, sizeof line, "%d of %d shown in Game Changer", shownCount, count);
        drawText(&smallFont, surface, left, LAUNCHER_TOP - 6 - smallFont.cellHeight, line, COLOR_INK_QUIET);
        drawCard(surface, left, right, LAUNCHER_TOP, 26);
        drawSwitch(surface, left, right, LAUNCHER_TOP, "Show all in Game Changer", shownCount == count);
        if (hasPicture(chosenRow)) drawFolderPicture(surface, picturePlace(), "PS2", one->path, "ps2");
        return;
    }
    int isBrowser = !strcmp(one->path, BROWSER);
    char console[X51_LONGEST_PATH + 16] = "It needs the ROM of your own PlayStation 2: a file of 4 MB that ends in .bin, in " OWN_FOLDER ".";
    if (romCount) snprintf(console, sizeof console, "Console: %s", nameOf(roms[chosenRom]));
    top = paragraph(surface, left, top, right, isBrowser ? "The PlayStation 2 itself" : isDisc(one->path) ? "PlayStation 2 disc" : "PlayStation 2 program", COLOR_INK_QUIET);
    if (romCount) top = paragraph(surface, left, top, right, "R5900 CPU, two vector units, SPU2", COLOR_INK_QUIET);
    paragraph(surface, left, top, right, console, COLOR_INK_QUIET);
    drawCard(surface, left, right, SCREEN_TOP, 52);
    drawSwitch(surface, left, right, SCREEN_TOP, "Full screen", startItem->isChecked || window != home);
    fill(surface, left + 10, LAUNCHER_TOP, right - left - 20, 1, 0xFF2C394E);
    drawSwitch(surface, left, right, LAUNCHER_TOP, "Show in Game Changer", shownCount == count);
    setClip((Rectangle){ left, PICTURE_TOP, right - left, shown->height - HINTS_HEIGHT - PICTURE_TOP });
    paragraph(surface, left, PICTURE_TOP, right, isBrowser ? "What the console shows when there is no disc in it." : one->path, COLOR_INK_QUIET);
    clearClip();
    drawHints(surface, left, right);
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
static Button *prepareWindow(Window *made) {
    made->draw = draw; made->keyPressed = keyPressed; made->keyReleased = keyReleased; made->focusChanged = changeFocus;
    made->pointerEvent = usePointer; made->scrolled = scroll; made->dropped = dropped; made->resized = changeSize;
    Button *button = addButton(made, LIST_WIDTH + MARGIN, PLAY_TOP, made->width - LIST_WIDTH - 2 * MARGIN, 36, "Play", play);
    button->drawSign = drawPlayButton;
    return button;
}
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
    heldKeys = heldSticks = 0;
    changeSize(window); showItems();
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
    if (wantsPause) { wantsPause = 0; pauseProgram(NULL); }
    if (wantsList) showList(NULL);
}
static void leave(MenuItem *item) { showList(NULL); quitProgram(item); }

// MARK: - Game Changer

static int launcherOptions(const char *path, char *wanted, size_t capacity, int *fullScreen, int *sound) {
    FILE *from = fopen(path, "r");
    if (!from) { perror(path); return 0; }
    char line[X51_LONGEST_PATH + 128];
    int isGood = 1;
    while (isGood && fgets(line, sizeof line, from)) {
        line[strcspn(line, "\r\n")] = 0;
        char *value = strchr(line, '=');
        if (!value || line[0] == '#') continue;
        *value++ = 0;
        int *option = !strcmp(line, "fullscreen") ? fullScreen : !strcmp(line, "sound") ? sound : NULL;
        if (!strcmp(line, "game")) isGood = strlcpy(wanted, value, capacity) < capacity;
        else if (option) { *option = !strcmp(value, "yes"); isGood = *option || !strcmp(value, "no"); }
    }
    isGood = isGood && !ferror(from) && wanted[0];
    fclose(from);
    if (!isGood) fprintf(stderr, "PS2: %s is no launcher configuration\n", path);
    return isGood;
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
    char wanted[X51_LONGEST_PATH] = "";
    int screen = -1, sound = -1, configureOnly = request[0] == 'c';
    if (!launcherOptions(request + 1, wanted, sizeof wanted, &screen, &sound)) { showNotice("PS2", "Cannot read the game's launcher configuration."); return; }
    int isPlayed = machine && !strcmp(filePath, wanted);
    if (isPlayed && !configureOnly) return;
    strlcpy(path, request + 1, sizeof path);
    launcherPath = path;
    if (screen >= 0) startItem->isChecked = screen;
    if (sound >= 0) soundItem->isChecked = sound;
    if (configureOnly || !startItem->isChecked) leaveScreen();
    if (!isPlayed) {
        showList(NULL); lookAgain(NULL);
        chooseRow(rowOf(wanted));
        if (!configureOnly) run(wanted);
    }
    showItems();
    raiseWindow(window);
}

// MARK: - Without a window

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
    x51KeepTime(1);         // as with a window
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
    if (count == 2 && (!strcmp(arguments[1], "--list-games") || !strcmp(arguments[1], "--list-launcher-games"))) { listGames(!strcmp(arguments[1], "--list-launcher-games")); return 0; }
    char configured[X51_LONGEST_PATH] = "";
    int screen = -1, sound = -1, configureOnly = 0;
    const char *wanted = count == 2 ? arguments[1] : NULL;
    if (count == 3 && (!strcmp(arguments[1], "--config") || !strcmp(arguments[1], "--configure"))) {
        if (!launcherOptions(arguments[2], configured, sizeof configured, &screen, &sound)) return 2;
        configureOnly = !strcmp(arguments[1], "--configure");
        wanted = configured; launcherPath = arguments[2];
    } else if (count > 2 || (wanted && wanted[0] == '-')) { fprintf(stderr, "usage: PS2 [FILE] | --list-games | --config FILE | --configure FILE | -c ROM FIELDS [FILE]\n"); return 2; }
    startApplication("PS2");
    mkdir(OWN_FOLDER, 0755);
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    chosenRow = -1;
    home = window = createWindow("PS2", 720, 600, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 660; home->smallestHeight = 540; home->fillWanted = fillScreen;
    homeButton = playButton = prepareWindow(home);
    rememberWindow(home, ""); watchDisplay(takeDisplay);
    Menu *menu = createMainMenu("PS2", "A PlayStation 2, written for X51 from scratch. It needs the ROM of your own console."), *game = addSubmenu(menu, "Game");
    char setting[16];
    pauseItem = addMenuItem(game, "Pause", 'p', pauseProgram);
    resetItem = addMenuItem(game, "Reset", 'r', restart);
    screenItem = addMenuItem(game, "Full Screen", 'f', switchScreen);
    startItem = addMenuItem(game, "Start in Full Screen", 0, switchStart);
    startItem->isChecked = screen >= 0 ? screen : loadSetting("PS2", "Full Screen", setting, sizeof setting) > 0 && setting[0] == 'y';
    soundItem = addMenuItem(game, "Sound", 's', switchSound);
    soundItem->isChecked = sound >= 0 ? sound : loadSetting("PS2", "Sound", setting, sizeof setting) <= 0 || setting[0] == 'y';
    Menu *video = addSubmenu(menu, "Video");
    windowItem = addMenuItem(video, "Resolution of the Window", 0, chooseResolution);
    originalItem = addMenuItem(video, "Original Pixels", 0, chooseResolution);
    originalItem->isChecked = loadSetting("PS2", "Original Pixels", setting, sizeof setting) > 0 && setting[0] == 'y';
    windowItem->isChecked = !originalItem->isChecked;
    romMenu = addSubmenu(menu, "Console");
    listItem = addMenuItem(menu, "All Games", 'g', showList);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Open...", 'o', openProgram);
    addMenuItem(menu, "Quit", 'q', leave);
    showMainMenu(menu);
    lookAgain(NULL);
    if (pipe(wakes) == 0) watchDescriptor(wakes[0], hearPicture);
    if (wanted) { chooseRow(rowOf(wanted)); if (!configureOnly) run(wanted); }
    int port = x51PublishPort("PS2");
    if (port >= 0) watchDescriptor(port, hearLauncher);
    repeatEvery(16, tend);
    runApplication();
    return 0;
}
