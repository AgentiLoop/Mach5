// Dcast: runs programs for the Dreamcast. The Dreamcast is in X51/Dreamcast; here is the window around it. It takes programs as files,
// .elf or .bin, and discs, .gdi, .cue or .iso, from /Home/Dcast and the folders in it. A folder with one disc and its tracks is that
// disc; any other folder right in /Home/Dcast is a section of Game Changer.
//   Dcast [FILE]              the window, with that program if one is named
//   Dcast --list-games        all there are; --list-launcher-games those for Game Changer, with their folders and pictures
//   Dcast --config FILE       plays what Game Changer wrote into FILE; --configure FILE only shows it in the list
//   Dcast -c FILE FIELDS      runs it without a window or anybody at it; the last picture's checksum, and how long it took
#include <stdatomic.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"
#include "PowerVR.h"

#define OWN_FOLDER "/Home/Dcast"
#define CARD_FILE OWN_FOLDER "/Memory Card.vmu"
#define CARD_REST 30                    // fields without a change, before what is on the memory card goes into its file
#define LIST_WIDTH 330
#define MARGIN 14
#define ROW_HEIGHT 24
#define PLAY_TOP 148                    // these are where Arcade and VCS have them
#define SCREEN_TOP 198
#define LAUNCHER_TOP 224
#define PICTURE_TOP 276
#define HINTS_HEIGHT 100
#define MOST_LATE 100000                // microseconds: when it is later than that, it goes on without what it missed

enum { KeyA = 0x04, KeyB = 0x05, KeyP = 0x13, KeyQ = 0x14, KeyW = 0x1A, KeyX = 0x1B, KeyY = 0x1C, KeyZ = 0x1D, KeyReturn = 0x28, KeyEscape, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

typedef struct { char path[X51_LONGEST_PATH], title[116]; int parent, depth, isFolder, isOpen; } Program;
static Program *programs;               // and the folders they are in, each before what is in it
static int programCount, programCapacity, chosenRow, topRow;
static Window *home, *window;           // the ordinary one, and the one in use: that, or one that is the whole screen
static Button *homeButton, *playButton;
static MenuItem *pauseItem, *resetItem, *listItem, *screenItem, *startItem, *soundItem, *rumbleItem, *windowItem, *originalItem, *smoothItem, *distantItem, *wideItem, *shapeItem, *paceItem, *effectItems[4];
static const struct { const char *title, *setting; unsigned option; } effects[4] = { { "Fog", "Fog", PvrFog }, { "Shadows", "Shadows", PvrShadows }, { "Bump Maps", "Bump Maps", PvrBumps }, { "Drawing into Textures", "Drawn Textures", PvrAsides } };
static Dreamcast *machine;              // NULL while the list is shown
static PowerVR *chip;
static uint8_t *file;                   // the program that runs, for another start
static size_t fileSize;
static Disc *disc;                      // or the disc in it
static char filePath[X51_LONGEST_PATH];
static const char *launcherPath;        // the configuration that Game Changer keeps for what is played

// The Dreamcast has a thread of its own, which is on time whatever the window waits for. These are for both.
static pthread_t thread;
static int soundDevice = -1;
static volatile int soundVolume;       // 0 to 10000
static volatile int isPaused, isLeaving, wantsReset, wantsList, wantsPause, hasFocus;
static volatile uint32_t heldKeys;      // as buttons of the Dreamcast's controller
static volatile int heldTriggers;       // 1 left, 2 right

// Where the display can show a window's picture itself, the GPU draws straight into those that the window has in turns: nothing is copied then.
#define TURNS 4                         // besides the one that the window has now
static Surface held[TURNS + 1], still;   // held: may still be on the screen, the oldest first; still: the last picture, when that ended
static int heldCount, isLending;
static int wakes[2] = { -1, -1 };       // a picture is finished
static atomic_int isAwake;
static void pictureFinished(void *nothing) { if (!atomic_exchange(&isAwake, 1)) write(wakes[1], "", 1); }

static uint64_t now(void) { struct X51Clock clock; x51ReadUptime(&clock); return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }

// MARK: - The machine

// The memory card is a file, for all programs the same one.
static uint32_t savedChanges;
static int isCardKept;                  // 0: what is in the file is no card, or it could not be read; it is left alone
static void readCard(void) {
    static uint8_t bytes[DC_CARD + 1];
    FILE *from = fopen(CARD_FILE, "rb");
    size_t size = from ? fread(bytes, 1, sizeof bytes, from) : 0;
    if (from) fclose(from);
    isCardKept = !from || (size == DC_CARD && dcIsCard(bytes));
    if (from && isCardKept) memcpy(machine->card, bytes, DC_CARD);
    savedChanges = machine->cardChanges;
}
static void saveCard(void) { // beside the old one, which it then takes the place of
    static const char next[] = CARD_FILE ".new";
    if (!isCardKept || machine->cardChanges == savedChanges) return;
    FILE *to = fopen(next, "wb");
    int isGood = to && fwrite(machine->card, 1, DC_CARD, to) == DC_CARD;
    if (to && fclose(to) != 0) isGood = 0;
    if (isGood && rename(next, CARD_FILE) == 0) savedChanges = machine->cardChanges; else remove(next);
}
static void tendCard(void) {
    static uint32_t seen, rest;
    if (machine->cardChanges != seen) { seen = machine->cardChanges; rest = 0; } else if (++rest == CARD_REST) saveCard();
}

static int readFile(const char *path, char *problem, size_t room) {
    FILE *from = fopen(path, "rb");
    uint8_t *bytes = NULL;
    long size = -1;
    if (from && fseek(from, 0, SEEK_END) == 0) size = ftell(from);
    if (size >= 0 && size <= (long)(64u << 20) && fseek(from, 0, SEEK_SET) == 0) bytes = malloc((size_t)size + 1);
    int isGood = bytes && fread(bytes, 1, (size_t)size, from) == (size_t)size;
    if (from) fclose(from);
    if (!isGood) { snprintf(problem, room, size > (long)(64u << 20) ? "It is too large to be a program." : "It cannot be read."); free(bytes); return 0; }
    free(file);
    file = bytes; fileSize = (size_t)size;
    return 1;
}
static int isDisc(const char *path) { const char *ending = strrchr(path, '.'); return ending && (!strcasecmp(ending, ".gdi") || !strcasecmp(ending, ".cue") || !strcasecmp(ending, ".iso")); }
static void closeMachine(void) { dcClose(machine); pvrClose(chip); discClose(disc); machine = NULL; chip = NULL; disc = NULL; }
static int begin(char *problem, size_t room) { return disc ? dcBoot(machine, problem, room) : dcLoad(machine, file, fileSize, problem, room); }
static int openMachine(const char *path, int scale, char *problem, size_t room) {
    if (isDisc(path) ? !(disc = discOpen(path, problem, room)) : !readFile(path, problem, room)) return 0;
    chip = pvrOpen(scale, problem, room);
    machine = chip ? dcOpen() : NULL;
    if (chip && !machine) snprintf(problem, room, "There is not enough memory.");
    if (machine) { machine->draw = pvrDraw; machine->context = chip; machine->disc = disc; }
    if (!machine || !begin(problem, room)) { closeMachine(); return 0; }
    return 1;
}

static uint32_t padNumbers[4];          // X51's, of each of the Dreamcast's; 0: the keyboard, or nothing
#define SHORTEST_RUMBLE 100             // milliseconds: a motor needs some to turn at all,
#define WEAKEST_RUMBLE 16384            // and of 65535 more than this
static void useMotors(void) {
    static uint32_t counts[4], running[4];      // running: X51's number of the one that was told to
    int isMine = hasFocus && !isPaused && rumbleItem->isChecked && !machine->cpu.stopped && !isLeaving;
    machine->hasPacks = rumbleItem->isChecked;
    for (int port = 0; port < 4; port++) {
        uint32_t strength = machine->rumbles[port].strength, length = machine->rumbles[port].milliseconds;
        int isNew = machine->rumbles[port].count != counts[port];
        counts[port] = machine->rumbles[port].count;
        if (running[port] && (!isMine || (isNew && !strength))) { x51RumbleController(running[port], 0, 0, 0); running[port] = 0; }       // programs say so in each field of a menu: once is enough
        if (!isMine || !isNew || !strength || !padNumbers[port]) continue;
        strength = WEAKEST_RUMBLE + strength * (65535 - WEAKEST_RUMBLE) / 7;
        x51RumbleController(running[port] = padNumbers[port], strength, strength, length < SHORTEST_RUMBLE ? SHORTEST_RUMBLE : length);
    }
}

static uint8_t stickByte(int32_t value) { int byte = 128 + value / 256; return (uint8_t)(byte < 0 ? 0 : byte > 255 ? 255 : byte); }
static void usePads(void) {
    static const struct { uint8_t from; uint16_t to; } buttons[] = { { X51ButtonSouth, DcA }, { X51ButtonEast, DcB }, { X51ButtonWest, DcX }, { X51ButtonNorth, DcY }, { X51ButtonStart, DcStart },
        { X51ButtonUp, DcUp }, { X51ButtonDown, DcDown }, { X51ButtonLeft, DcLeft }, { X51ButtonRight, DcRight } };
    static int wasGuide;
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int isMine = hasFocus, count = isMine ? x51ReadControllers(controllers, X51_CONTROLLER_LIMIT) : 0, pad = 0, isGuide = 0;
    DcPad pads[4] = { { .isThere = 1, .x = 128, .y = 128 } };
    memset(padNumbers, 0, sizeof padNumbers);
    for (int place = 0; place < count && pad < 4; place++) {
        const struct X51Controller *one = &controllers[place];
        if (one->kind != X51ControllerPad && one->kind != X51ControllerStick) continue;
        padNumbers[pad] = one->number;
        DcPad *to = &pads[pad++];
        *to = (DcPad){ .isThere = 1, .x = stickByte(one->axes[X51AxisLeftX]), .y = stickByte(one->axes[X51AxisLeftY]), .left = (uint8_t)(one->axes[X51AxisLeftTrigger] / 129), .right = (uint8_t)(one->axes[X51AxisRightTrigger] / 129) };
        for (size_t index = 0; index < sizeof buttons / sizeof buttons[0]; index++) if (one->buttons >> buttons[index].from & 1) to->buttons |= buttons[index].to;
        // A trigger is a button too as soon as it moves: that counts only where nothing says how far it is.
        if (one->buttons >> X51ButtonLeftShoulder & 1 || (one->buttons >> X51ButtonLeftTrigger & 1 && !one->axes[X51AxisLeftTrigger])) to->left = 255;
        if (one->buttons >> X51ButtonRightShoulder & 1 || (one->buttons >> X51ButtonRightTrigger & 1 && !one->axes[X51AxisRightTrigger])) to->right = 255;
        const uint32_t both = 1u << X51ButtonSelect | 1u << X51ButtonStart;
        if ((one->buttons & both) == both) wantsList = 1;
        isGuide |= one->buttons >> X51ButtonGuide & 1;
    }
    if (isGuide && !wasGuide) wantsPause = 1;
    wasGuide = isGuide;
    pads[0].buttons |= heldKeys;
    if (heldTriggers & 1) pads[0].left = 255;
    if (heldTriggers & 2) pads[0].right = 255;
    memcpy(machine->pads, pads, sizeof pads);
}
// Where a Dreamcast's field takes nearly as long as a picture on the screen, it is made to take just that long: at 59.94 of 60 a second one would be seen twice every 17 seconds.
#define SCREEN_PERIOD 16667             // microseconds
#define AFTER_SCREEN 2000               // a field begins so long after the screen began a picture
static volatile uint32_t screenTime;    // when it did, as the window server says
static uint64_t onTime(uint64_t due) {
    static uint32_t seen, thirds;
    uint32_t time = screenTime;
    due += SCREEN_PERIOD - (thirds++ % 3 == 0);
    if (time == seen) return due;
    seen = time;
    int off = (int)((uint32_t)due - time - AFTER_SCREEN) % SCREEN_PERIOD;      // it may be before that
    if (off > SCREEN_PERIOD / 2) off -= SCREEN_PERIOD; else if (off < -SCREEN_PERIOD / 2) off += SCREEN_PERIOD;
    off /= 32;
    return due - (uint64_t)(int64_t)(off > 100 ? 100 : off < -100 ? -100 : off);
}
static void playSound(int excess) { // /dev/sound has one channel and half as many samples. excess: so many microseconds of the field have no time
    static int left;
    static int16_t heard[4096][2];
    static uint8_t bytes[4096];
    uint32_t count = aicaTake(&machine->aica, heard, 4096) / 2 * 2;
    int volume = soundVolume;
    if (soundDevice < 0 || !volume) return;
    for (uint32_t index = 0; index < count; index += 2) {
        int sample = (heard[index][0] + heard[index][1] + heard[index + 1][0] + heard[index + 1][1]) / 4 * volume / 10000;
        bytes[index] = (uint8_t)(sample >> 8); bytes[index + 1] = (uint8_t)sample;
    }
    left = excess ? left + (int)count / 2 * excess : 0;
    if (left >= SCREEN_PERIOD && count >= 4) { left -= SCREEN_PERIOD; count -= 2; }     // one in a thousand is left out
    write(soundDevice, bytes, count);           // fails where there is no sound
}
static void *runMachine(void *nothing) {
    uint64_t due = now();
    x51KeepTime(1);
    while (!isLeaving) {
        usePads(); useMotors();
        if (wantsReset) { char problem[100]; wantsReset = 0; begin(problem, sizeof problem); due = now(); }
        if (isPaused || machine->cpu.stopped) { x51Sleep(10); due = now(); continue; }
        uint64_t before = machine->cpu.steps;
        machine->isWide = wideItem->isChecked;
        dcRunField(machine);
        uint32_t length = (uint32_t)((machine->cpu.steps - before) / (DC_CLOCK / 1000000));
        int isMatched = paceItem->isChecked && length > SCREEN_PERIOD - 170 && length < SCREEN_PERIOD + 170;
        playSound(isMatched && length > SCREEN_PERIOD ? (int)length - SCREEN_PERIOD : 0);
        tendCard();
        due = isMatched ? onTime(due) : due + length;
        uint64_t time = now();
        if (time < due) x51Sleep((uint32_t)((due - time) / 1000)); else if (time > due + MOST_LATE) due = time;
    }
    useMotors();
    return nothing;
}

// MARK: - What there is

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
static void readFolder(const char *path, const char *title, int parent, int depth) {
    DIR *directory = depth > 16 ? NULL : opendir(path);
    if (!directory) return;
    int folder = addProgram(path, title, parent, depth, 1), count = 0, discs = 0, others = 0;
    char **names = NULL;
    for (struct dirent *entry; folder >= 0 && (entry = readdir(directory));) {
        if (entry->d_name[0] == '.') continue;
        char **grown = realloc(names, (size_t)(count + 1) * sizeof *names);
        if (!grown) break;
        names = grown;
        if (!(names[count] = strdup(entry->d_name))) break;
        discs += isDisc(names[count++]);
    }
    closedir(directory);
    if (count) qsort(names, (size_t)count, sizeof *names, compareNames);
    for (int number = 0; number < count; number++) {
        const char *ending = strrchr(names[number], '.');
        char inner[X51_LONGEST_PATH];
        if (snprintf(inner, sizeof inner, "%s/%s", path, names[number]) < (int)sizeof inner) {
            if (isDisc(names[number]) || (ending && !strcasecmp(ending, ".elf"))) addProgram(inner, names[number], folder, depth + 1, 0);
            else if (ending && !strcasecmp(ending, ".bin")) { if (!discs) addProgram(inner, names[number], folder, depth + 1, 0); }     // beside a disc they are its tracks
            else readFolder(inner, names[number], folder, depth + 1);
        }
        free(names[number]);
    }
    free(names);
    if (parent < 0 || discs != 1) return;
    // The disc that is alone in its folder has the folder's name and place.
    int disc = folder;
    for (int row = folder + 1; row < programCount; row++) if (isDisc(programs[row].path) && !programs[row].isFolder && programs[row].parent == folder && disc == folder) disc = row; else others += !programs[row].isFolder;
    if (others || disc == folder) return;
    strlcpy(programs[folder].path, programs[disc].path, sizeof programs[folder].path);
    programs[folder].isFolder = 0;
    programCount = folder + 1;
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
        *shown += isInGameChanger("Dcast", programs[number].path, 1);
    }
    return count;
}
// They are taken out only if every one is there.
static void switchLauncher(void) {
    const char **paths = calloc((size_t)programCount + 1, sizeof *paths);
    int shown, count = paths ? gamesWithin(chosenRow, paths, &shown) : 0;
    if (count && !showInGameChanger("Dcast", paths, count, shown < count)) showNotice("Dcast", "What Game Changer shows could not be kept.");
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
    readFolder(OWN_FOLDER, "My games", -1, 0);
    for (int row = 0; row < programCount; row++) {
        const Program *one = &programs[row];
        if (one->isFolder || strpbrk(one->path, "\t\r\n") || strpbrk(one->title, "\t\r\n") || (isForLauncher && !isInGameChanger("Dcast", one->path, 1))) continue;
        int section = isForLauncher ? sectionOf(row) : -1;
        char picture[X51_LONGEST_PATH];
        if (section < 0 || strpbrk(programs[section].path, "\t\r\n")) { printf("%s\t%s\n", one->path, one->title); continue; }
        folderPicture("Dcast", programs[section].path, "dreamcast", picture);
        printf("%s\t%s\t%s\t%s\n", one->path, one->title, programs[section].path, picture);
    }
}

// MARK: - The list

static void showItems(void) {
    if (!pauseItem) return;
    pauseItem->isDisabled = resetItem->isDisabled = listItem->isDisabled = !machine;
    pauseItem->isChecked = isPaused; screenItem->isChecked = window != home;
    playButton->page = machine || !canPlay();           // there are no tabs: 1 is out of sight
    redrawMenu(pauseItem->menu); redrawMenu(listItem->menu);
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
static void lookAgain(MenuItem *item) {
    if (machine) return;
    char selected[X51_LONGEST_PATH] = "";
    if (chosenRow >= 0 && chosenRow < programCount) strlcpy(selected, programs[chosenRow].path, sizeof selected);
    programCount = topRow = 0;
    readFolder(OWN_FOLDER, "My games", -1, 0);
    chosenRow = programCount ? 0 : -1;
    for (int row = programCount - 1; row >= 0 && !selected[0]; row--) if (!programs[row].isFolder) chosenRow = row;
    if (selected[0] && rowOf(selected) >= 0) chosenRow = rowOf(selected);
    chooseRow(chosenRow);
    showItems();
}

// MARK: - Running one

static int pictureWidth, pictureHeight;
static int fitPicture(void) { // as large as fits, of the shape of a television, or of a wide one. 0: it is another size than before
    if (!chip) return 0;
    int width = window->width, height = window->height, scale = window->surface.scale ? window->surface.scale : 1, shapeWidth = wideItem->isChecked ? 16 : 4, shapeHeight = wideItem->isChecked ? 9 : 3;
    unsigned effectOptions = 0;
    for (int index = 0; index < 4; index++) if (effectItems[index]->isChecked) effectOptions |= effects[index].option;
    pvrOptions(chip, effectOptions | (originalItem->isChecked ? PvrOriginal : 0) | (smoothItem->isChecked ? PvrSmooth : 0) | (distantItem->isChecked ? PvrDistant : 0) | (shapeItem->isChecked ? PvrPinned : 0));
    if (originalItem->isChecked) { // so many pixels for each of its own, the same everywhere; a wide picture has them a third wider
        int across = width * scale * shapeHeight / (480 * shapeWidth), times = height * scale / 480;
        if (across < times) times = across;
        while (times > 1 && ((!wideItem->isChecked && 640 * times % scale) || 480 * times % scale)) times--;
        if (times < 1) times = 1;
        width = 480 * times * shapeWidth / shapeHeight / scale; height = 480 * times / scale;
    } else if (width * shapeHeight > height * shapeWidth) width = height * shapeWidth / shapeHeight; else height = width * shapeHeight / shapeWidth;
    pvrResize(chip, width, height, scale);
    int isSame = width == pictureWidth && height == pictureHeight;
    pictureWidth = width; pictureHeight = height;
    return isSame;
}
static void stopLending(void) {
    if (!isLending) return;
    Surface back[F3_GIVEN];
    int count = f3TakeBack(pvrSpace(chip), back);
    Surface *last = window->needsEverything ? &window->before : &window->surface;
    releaseSurface(&still);
    still = *last;
    *last = (Surface){ 0 };
    if (!window->needsEverything) window->surface = count ? back[--count] : createSurface(window->width, window->height, 4);        // the one it had may be on the screen
    while (count) releaseSurface(&back[--count]);
    while (heldCount) releaseSurface(&held[--heldCount]);
    window->isDirect = isLending = 0;
}
// What the window has now was just drawn, with a picture of this size.
static void startLending(void) {
    Surface made[TURNS];
    int count = 0;
    while (count < TURNS && (made[count] = createSurfaceAt(window->width, window->height, 4, window->surface.scale)).memory) count++;
    if (count < TURNS) { while (count) releaseSurface(&made[--count]); return; }
    for (int index = 0; index < TURNS; index++) fill(&made[index], 0, 0, window->width, window->height, 0xFF000000);
    finishDrawing();
    for (int index = 0; index < TURNS; index++) f3Give(pvrSpace(chip), &made[index]);
    isLending = 1;
}
// The one before the last one is on the screen now, or will be next: nobody sees those before it any more.
static void pictureShown(Window *shown) {
    if (shown != window) return;
    screenTime = shown->screenTime;
    if (!isLending) return;
    while (heldCount > 1) { f3Give(pvrSpace(chip), &held[0]); memmove(held, held + 1, (size_t)--heldCount * sizeof held[0]); }
    redrawWindow(shown);                // another picture may be finished already
}
static void hearPicture(int descriptor) {
    char byte;
    read(descriptor, &byte, 1);
    atomic_store(&isAwake, 0);
    if (machine) redrawWindow(window);
}
static void enterScreen(void);
static void leaveScreen(void);
static void showList(MenuItem *item) {
    if (!machine) return;
    isLeaving = 1; pthread_join(thread, NULL);
    saveCard();
    stopLending(); releaseSurface(&still);
    closeMachine();
    isPaused = wantsList = wantsPause = 0; heldKeys = 0; heldTriggers = 0; filePath[0] = 0;
    if (window != home) leaveScreen();
    retitleWindow(home, "Dcast"); rememberWindow(home, "");
    showItems();
}
static void run(const char *path) {
    char problem[300] = "";
    showList(NULL);
    if (!openMachine(path, 1, problem, sizeof problem)) {
        if (window != home) repeatEvery(1, leaveScreen);    // which the notice would be behind; not now, as a button of it may be what was pressed
        showNotice("Dcast cannot run this", problem); showItems(); return;
    }
    isLeaving = isPaused = wantsReset = 0;
    f3Tell(pvrSpace(chip), pictureFinished, NULL);
    readCard();
    fitPicture();
    if (pthread_create(&thread, NULL, runMachine, NULL)) { closeMachine(); showNotice("Dcast cannot run this", "There is not enough memory."); showItems(); return; }
    strlcpy(filePath, path, sizeof filePath);
    const char *name = strrchr(path, '/');
    if (rowOf(path) >= 0) chooseRow(rowOf(path));
    retitleWindow(home, rowOf(path) >= 0 ? programs[rowOf(path)].title : name ? name + 1 : path); rememberWindow(home, filePath);
    if (window != home) retitleWindow(window, home->title); else if (startItem->isChecked) enterScreen();
    showItems();
}
static void play(Window *shown, Button *button) { if (canPlay()) run(programs[chosenRow].path); }
static void pauseProgram(MenuItem *item) { if (machine) { isPaused = !isPaused; showItems(); } }
static void restart(MenuItem *item) { if (machine) { wantsReset = 1; isPaused = 0; showItems(); } }
static void openWanted(const char *path) { if (path && *path) run(path); }
static void openProgram(MenuItem *item) {
    if (window != home) leaveScreen();
    askForText("Open a program", "Path of a program (.elf, .bin) or a disc (.gdi, .cue, .iso).", filePath[0] ? filePath : OWN_FOLDER "/", "Open", openWanted);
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
    if (!hasPicture(section)) { showNotice("Dcast", "Choose the folder with games that this picture is for, and drop it again."); return; }
    takeFolderPicture("Dcast", programs[section].path, path, showPicture);
}

static void saveLauncher(void) {
    FILE *to = fopen(launcherPath, "a");
    if (to) fprintf(to, "\nfullscreen=%s\nsound=%s\n", startItem->isChecked ? "yes" : "no", soundItem->isChecked ? "yes" : "no");
    int failed = !to || ferror(to);
    if ((to && fclose(to)) || failed) showNotice("Dcast", "Cannot save the game's launcher configuration.");
}
static void switchStart(MenuItem *item) {
    startItem->isChecked = !startItem->isChecked;
    if (launcherPath) saveLauncher(); else saveSetting("Dcast", "Full Screen", startItem->isChecked ? "yes" : "no");
    showItems();
}
static void switchEffect(MenuItem *item) {
    item->isChecked = !item->isChecked;
    for (int index = 0; index < 4; index++) if (item == effectItems[index]) saveSetting("Dcast", effects[index].setting, item->isChecked ? "yes" : "no");
    redrawMenu(item->menu); redrawWindow(window);
}
static void chooseResolution(MenuItem *item) {
    windowItem->isChecked = item == windowItem; originalItem->isChecked = item == originalItem;
    saveSetting("Dcast", "Resolution", item == originalItem ? "original" : "window");
    redrawMenu(item->menu); redrawWindow(window);
}
static void switchRumble(MenuItem *item) { item->isChecked = !item->isChecked; saveSetting("Dcast", "Vibration", item->isChecked ? "yes" : "no"); redrawMenu(item->menu); }
static void switchVideo(MenuItem *item) {
    item->isChecked = !item->isChecked;
    saveSetting("Dcast", item == smoothItem ? "Antialiasing" : item == wideItem ? "Widescreen" : item == shapeItem ? "Keep Shapes" : item == paceItem ? "Match Screen" : "Distant Textures", item->isChecked ? "yes" : "no");
    redrawMenu(item->menu); redrawWindow(window);
}
static void switchSound(MenuItem *item) {
    item->isChecked = !item->isChecked;
    if (launcherPath) saveLauncher(); else saveSetting("Dcast", "Sound", item->isChecked ? "yes" : "no");
    redrawMenu(item->menu);
}

// MARK: - The window

static uint32_t buttonOf(uint32_t usage) {
    switch (usage) {
    case KeyA: case KeyZ: return DcA; case KeyB: return DcB; case KeyX: return DcX; case KeyY: return DcY; case KeyReturn: return DcStart;
    case KeyUp: return DcUp; case KeyDown: return DcDown; case KeyLeft: return DcLeft; case KeyRight: return DcRight;
    }
    return 0;
}
static void toggleFolder(int row) { programs[row].isOpen = !programs[row].isOpen; chooseRow(row); }
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (shown != window || modifiers & X51_MODIFIER_COMMAND) return;
    if (usage == KeyEscape) { if (window != home) leaveScreen(); else showList(NULL); return; }
    if (machine) {
        if (usage == KeyP) pauseProgram(NULL);
        heldKeys |= buttonOf(usage);
        heldTriggers |= usage == KeyQ ? 1 : usage == KeyW ? 2 : 0;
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
static void keyReleased(Window *shown, uint32_t usage) { heldKeys &= ~buttonOf(usage); heldTriggers &= ~(usage == KeyQ ? 1 : usage == KeyW ? 2 : 0); }
static void changeFocus(Window *shown) { heldKeys = 0; heldTriggers = 0; }
static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static int lastRow = -1;
    static uint32_t lastClick;
    if (shown == window && !button && !machine && hasPicture(chosenRow)) pressFolderPicture(picturePlace(), kind, x, y, "Dcast", programs[chosenRow].path, showPicture);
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
    const struct { const char *key, *meaning; } hints[] = { { "Arrows", "Cross" }, { "A B X Y", "Buttons" }, { "Return", "Start" }, { "Q W", "Triggers" }, { "P", "Pause" }, { "Esc", window == home ? "Back to the list" : "Leave full screen" } };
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
        uint32_t ink = row == chosenRow ? 0xFFFFFFFF : !one->isFolder && !isInGameChanger("Dcast", one->path, 1) ? COLOR_INK_QUIET : COLOR_INK;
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
        paragraph(surface, left, top, right, one->parent >= 0 ? "Return opens or closes this folder." : "Discs (.gdi, .cue, .iso) and programs (.elf, .bin) go in here. A folder is a section of Game Changer; one with a single disc is that game.", COLOR_INK);
        clearClip();
        if (!count) return;
        char line[80];
        snprintf(line, sizeof line, "%d of %d shown in Game Changer", shownCount, count);
        drawText(&smallFont, surface, left, LAUNCHER_TOP - 6 - smallFont.cellHeight, line, COLOR_INK_QUIET);
        drawCard(surface, left, right, LAUNCHER_TOP, 26);
        drawSwitch(surface, left, right, LAUNCHER_TOP, "Show all in Game Changer", shownCount == count);
        if (hasPicture(chosenRow)) drawFolderPicture(surface, picturePlace(), "Dcast", one->path, "dreamcast");
        return;
    }
    top = paragraph(surface, left, top, right, isDisc(one->path) ? "Dreamcast disc" : "Dreamcast program", COLOR_INK_QUIET);
    top = paragraph(surface, left, top, right, "SH-4 CPU, PowerVR video, AICA sound", COLOR_INK_QUIET);
    drawCard(surface, left, right, SCREEN_TOP, 52);
    drawSwitch(surface, left, right, SCREEN_TOP, "Full screen", startItem->isChecked || window != home);
    fill(surface, left + 10, LAUNCHER_TOP, right - left - 20, 1, 0xFF2C394E);
    drawSwitch(surface, left, right, LAUNCHER_TOP, "Show in Game Changer", shownCount == count);
    setClip((Rectangle){ left, PICTURE_TOP, right - left, shown->height - HINTS_HEIGHT - PICTURE_TOP });
    paragraph(surface, left, PICTURE_TOP, right, one->path, COLOR_INK_QUIET);
    clearClip();
    drawHints(surface, left, right);
}
static void draw(Window *shown) {
    const Surface *surface = &shown->surface;
    if (shown != window) { fill(surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }
    if (!machine) { drawList(shown); return; }
    int isSame = fitPicture(), isStill = isPaused || machine->cpu.stopped;
    if (isLending && isSame && !isStill && !shown->needsEverything && shown->canBeDirect) {
        Surface next;
        if (!f3Take(pvrSpace(chip), &next)) { shown->changed = (Rectangle){ 0, 0, 0, 0 }; return; }
        held[heldCount++] = shown->surface;
        shown->surface = next;
        shown->isDirect = 1;
        return;
    }
    stopLending();
    fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    const Surface *newest = f3Show(pvrSpace(chip), 0);
    int isReady = newest && newest->width == pictureWidth && newest->height == pictureHeight && newest->scale == surface->scale;
    if (newest) releaseSurface(&still); else if (still.memory) newest = &still;
    if (newest) placeSurface(X51DrawCopy, newest, surface, (shown->width - newest->width) / 2, (shown->height - newest->height) / 2);
    char status[128] = "";
    if (machine->cpu.stopped) snprintf(status, sizeof status, "It stopped at %08x: %s", (unsigned)machine->cpu.stoppedAt, machine->cpu.stopped);
    else if (isPaused) strlcpy(status, "Paused", sizeof status);
    else if (!newest) strlcpy(status, "It has not drawn anything yet", sizeof status);
    if (status[0]) {
        int width = textWidth(&boldFont, status), left = (shown->width - width) / 2, middle = shown->height / 2;
        fill(surface, left - 16, middle - 20, width + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
        drawText(&boldFont, surface, left, middle - boldFont.cellHeight / 2, status, COLOR_INK);
    } else if (isReady && shown->canBeDirect && !shown->needsEverything && shown->isOpen) startLending();
}
static Button *prepareWindow(Window *made) {
    made->draw = draw; made->keyPressed = keyPressed; made->keyReleased = keyReleased; made->focusChanged = changeFocus;
    made->pointerEvent = usePointer; made->scrolled = scroll; made->dropped = dropped; made->resized = changeSize; made->shown = pictureShown;
    Button *button = addButton(made, LIST_WIDTH + MARGIN, PLAY_TOP, made->width - LIST_WIDTH - 2 * MARGIN, 36, "Play", play);
    button->drawSign = drawPlayButton;
    return button;
}
static void enterScreen(void) {
    if (window != home) return;
    stopLending();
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
    stopLending();
    Window *screen = window;
    window = home; playButton = homeButton;
    closeWindow(screen);
    tellServer(WindowPointerVisibility, "visible");
    heldKeys = 0; heldTriggers = 0;
    changeSize(window); showItems();
}
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }
static void tend(void) { // what the machine's thread has noticed
    hasFocus = window->isFocused;
    soundVolume = !soundItem->isChecked ? 0 : systemSettings.volume * systemSettings.volume;
    if (!machine) { takeControllerKeys(window, KeyEscape); return; }
    static int hasStopped;
    if ((machine->cpu.stopped != NULL) != hasStopped) { hasStopped = !hasStopped; redrawWindow(window); }
    if (wantsPause) { wantsPause = 0; pauseProgram(NULL); }
    if (wantsList) showList(NULL);
}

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
    if (!isGood) fprintf(stderr, "Dcast: %s is no launcher configuration\n", path);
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
    if (!launcherOptions(request + 1, wanted, sizeof wanted, &screen, &sound)) { showNotice("Dcast", "Cannot read the game's launcher configuration."); return; }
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

static int check(const char *path, long fields) {
    char problem[300] = "";
    if (!openMachine(path, 1, problem, sizeof problem)) { fprintf(stderr, "Dcast: %s: %s\n", path, problem); return 1; }
    x51KeepTime(1);         // as with a window
    uint64_t start = now();
    long field = 0;
    for (; field < fields && !machine->cpu.stopped; field++) dcRunField(machine);
    const Surface *shown = f3Show(pvrSpace(chip), 1);
    uint32_t took = (uint32_t)((now() - start) / (uint64_t)(field ? field : 1)), sum = 2166136261u;
    F3Report report = f3Report(pvrSpace(chip));
    for (int y = 0; shown && y < shown->height * shown->scale; y++) for (int x = 0; x < shown->width * shown->scale * 4; x++) sum = (sum ^ ((const uint8_t *)shown->memory)[(size_t)y * shown->bytesPerRow + (size_t)x]) * 16777619u;
    printf("Dcast: %ld fields, %u pictures, %u failed, the last one %08x, %u.%02u ms a field\n", field, (unsigned)report.pictures, (unsigned)report.failed, (unsigned)(shown ? sum : 0), (unsigned)(took / 1000), (unsigned)(took % 1000 / 10));
    if (machine->cpu.stopped) printf("Dcast: it stopped at %08x: %s\n", (unsigned)machine->cpu.stoppedAt, machine->cpu.stopped);
    if (machine->unknownCount) printf("Dcast: %u times it wanted something that is not there yet, last at %08x\n", (unsigned)machine->unknownCount, (unsigned)machine->unknownAddress);
    int isStopped = machine->cpu.stopped != NULL;
    closeMachine();
    return isStopped;
}

int main(int count, char **arguments) {
    if (count == 4 && strcmp(arguments[1], "-c") == 0 && atoi(arguments[3]) > 0) return check(arguments[2], atoi(arguments[3]));
    if (count == 2 && (!strcmp(arguments[1], "--list-games") || !strcmp(arguments[1], "--list-launcher-games"))) { listGames(!strcmp(arguments[1], "--list-launcher-games")); return 0; }
    char configured[X51_LONGEST_PATH] = "";
    int screen = -1, sound = -1, configureOnly = 0;
    const char *wanted = count == 2 ? arguments[1] : NULL;
    if (count == 3 && (!strcmp(arguments[1], "--config") || !strcmp(arguments[1], "--configure"))) {
        if (!launcherOptions(arguments[2], configured, sizeof configured, &screen, &sound)) return 2;
        configureOnly = !strcmp(arguments[1], "--configure");
        wanted = configured; launcherPath = arguments[2];
    } else if (count > 2 || (wanted && wanted[0] == '-')) { fprintf(stderr, "usage: Dcast [FILE] | --list-games | --config FILE | --configure FILE | -c FILE FIELDS\n"); return 2; }
    startApplication("Dcast");
    mkdir(OWN_FOLDER, 0755);
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    chosenRow = -1;
    home = window = createWindow("Dcast", 720, 600, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 660; home->smallestHeight = 540; home->fillWanted = fillScreen;
    homeButton = playButton = prepareWindow(home);
    rememberWindow(home, ""); watchDisplay(takeDisplay);
    Menu *menu = createMainMenu("Dcast", "A Dreamcast, written for X51 from scratch. It runs programs and discs from files."), *game = addSubmenu(menu, "Game");
    char setting[16];
    pauseItem = addMenuItem(game, "Pause", 'p', pauseProgram);
    resetItem = addMenuItem(game, "Reset", 'r', restart);
    screenItem = addMenuItem(game, "Full Screen", 'f', switchScreen);
    startItem = addMenuItem(game, "Start in Full Screen", 0, switchStart);
    startItem->isChecked = screen >= 0 ? screen : loadSetting("Dcast", "Full Screen", setting, sizeof setting) > 0 && setting[0] == 'y';
    soundItem = addMenuItem(game, "Sound", 's', switchSound);
    soundItem->isChecked = sound >= 0 ? sound : loadSetting("Dcast", "Sound", setting, sizeof setting) <= 0 || setting[0] == 'y';
    rumbleItem = addMenuItem(game, "Vibration", 0, switchRumble);
    rumbleItem->isChecked = loadSetting("Dcast", "Vibration", setting, sizeof setting) <= 0 || setting[0] == 'y';
    Menu *video = addSubmenu(menu, "Video");
    windowItem = addMenuItem(video, "Resolution of the Window", 0, chooseResolution);
    originalItem = addMenuItem(video, "Original Pixels (640 x 480)", 0, chooseResolution);
    originalItem->isChecked = loadSetting("Dcast", "Resolution", setting, sizeof setting) > 0 && setting[0] == 'o';
    windowItem->isChecked = !originalItem->isChecked;
    smoothItem = addMenuItem(video, "Antialiasing", 0, switchVideo);
    smoothItem->isChecked = loadSetting("Dcast", "Antialiasing", setting, sizeof setting) > 0 && setting[0] == 'y';
    distantItem = addMenuItem(video, "Smooth Distant Textures", 0, switchVideo);
    distantItem->isChecked = loadSetting("Dcast", "Distant Textures", setting, sizeof setting) <= 0 || setting[0] == 'y';
    wideItem = addMenuItem(video, "Widescreen 16:9", 0, switchVideo);
    wideItem->isChecked = loadSetting("Dcast", "Widescreen", setting, sizeof setting) > 0 && setting[0] == 'y';
    shapeItem = addMenuItem(video, "Keep Score and Text Unstretched", 0, switchVideo);
    shapeItem->isChecked = loadSetting("Dcast", "Keep Shapes", setting, sizeof setting) <= 0 || setting[0] == 'y';
    for (int index = 0; index < 4; index++) {
        effectItems[index] = addMenuItem(video, effects[index].title, 0, switchEffect);
        effectItems[index]->isChecked = loadSetting("Dcast", effects[index].setting, setting, sizeof setting) <= 0 || setting[0] == 'y';
    }
    paceItem = addMenuItem(video, "Match the Screen", 0, switchVideo);
    paceItem->isChecked = loadSetting("Dcast", "Match Screen", setting, sizeof setting) <= 0 || setting[0] == 'y';
    listItem = addMenuItem(menu, "All Games", 'g', showList);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Open...", 'o', openProgram);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    lookAgain(NULL);
    if (pipe(wakes) == 0) watchDescriptor(wakes[0], hearPicture);
    if (wanted) { chooseRow(rowOf(wanted)); if (!configureOnly) run(wanted); }
    int port = x51PublishPort("Dcast");
    if (port >= 0) watchDescriptor(port, hearLauncher);
    repeatEvery(16, tend);
    runApplication();
    return 0;
}
