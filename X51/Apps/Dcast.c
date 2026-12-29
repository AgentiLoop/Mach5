// Dcast: runs programs for the Dreamcast. The Dreamcast is in X51/Dreamcast; here is the window around it. It takes programs as files,
// .elf or .bin, and discs, .gdi, .cue or .iso, from /Home/Dcast and the folders in it.
//   Dcast [FILE]              the window, with that program if one is named
//   Dcast -c FILE FIELDS      runs it without a window or anybody at it; the last picture's checksum, and how long it took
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
#define SYSTEM_FOLDER "/System/Dcast"
#define CARD_FILE OWN_FOLDER "/Memory Card.vmu"
#define CARD_REST 30                    // fields without a change, before what is on the memory card goes into its file
#define LIST_WIDTH 250
#define MARGIN 14
#define ROW_HEIGHT 24
#define PLAY_TOP 104
#define HINTS_TOP 160
#define MOST_LATE 100000                // microseconds: when it is later than that, it goes on without what it missed

enum { KeyA = 0x04, KeyB = 0x05, KeyP = 0x13, KeyQ = 0x14, KeyW = 0x1A, KeyX = 0x1B, KeyY = 0x1C, KeyZ = 0x1D, KeyReturn = 0x28, KeyEscape, KeyRight = 0x4F, KeyLeft, KeyDown, KeyUp };

typedef struct { char path[X51_LONGEST_PATH], title[64]; } Program;
static Program *programs;
static int programCount, chosenRow, topRow;
static Window *home, *window;           // the ordinary one, and the one in use: that, or one that is the whole screen
static Button *homeButton, *playButton;
static MenuItem *pauseItem, *resetItem, *listItem, *screenItem;
static Dreamcast *machine;              // NULL while the list is shown
static PowerVR *chip;
static uint8_t *file;                   // the program that runs, for another start
static size_t fileSize;
static Disc *disc;                      // or the disc in it
static char filePath[X51_LONGEST_PATH];

// The Dreamcast has a thread of its own, which is on time whatever the window waits for. These are for both.
static pthread_t thread;
static int soundDevice = -1;
static volatile int soundVolume;       // 0 to 10000
static volatile int isPaused, isLeaving, wantsReset, wantsList, wantsPause, hasFocus;
static volatile uint32_t heldKeys;      // as buttons of the Dreamcast's controller
static volatile int heldTriggers;       // 1 left, 2 right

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

static uint8_t stickByte(int32_t value) { int byte = 128 + value / 256; return (uint8_t)(byte < 0 ? 0 : byte > 255 ? 255 : byte); }
static void usePads(void) {
    static const struct { uint8_t from; uint16_t to; } buttons[] = { { X51ButtonSouth, DcA }, { X51ButtonEast, DcB }, { X51ButtonWest, DcX }, { X51ButtonNorth, DcY }, { X51ButtonStart, DcStart },
        { X51ButtonUp, DcUp }, { X51ButtonDown, DcDown }, { X51ButtonLeft, DcLeft }, { X51ButtonRight, DcRight } };
    static int wasGuide;
    struct X51Controller controllers[X51_CONTROLLER_LIMIT];
    int isMine = hasFocus, count = isMine ? x51ReadControllers(controllers, X51_CONTROLLER_LIMIT) : 0, pad = 0, isGuide = 0;
    DcPad pads[4] = { { .isThere = 1, .x = 128, .y = 128 } };
    for (int place = 0; place < count && pad < 4; place++) {
        const struct X51Controller *one = &controllers[place];
        if (one->kind != X51ControllerPad && one->kind != X51ControllerStick) continue;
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
static void playSound(void) { // /dev/sound has one channel and half as many samples
    static int16_t heard[4096][2];
    static uint8_t bytes[4096];
    uint32_t count = aicaTake(&machine->aica, heard, 4096) / 2 * 2;
    int volume = soundVolume;
    if (soundDevice < 0 || !volume) return;
    for (uint32_t index = 0; index < count; index += 2) {
        int sample = (heard[index][0] + heard[index][1] + heard[index + 1][0] + heard[index + 1][1]) / 4 * volume / 10000;
        bytes[index] = (uint8_t)(sample >> 8); bytes[index + 1] = (uint8_t)sample;
    }
    write(soundDevice, bytes, count);           // fails where there is no sound
}
static void *runMachine(void *nothing) {
    uint64_t due = now();
    while (!isLeaving) {
        usePads();
        if (wantsReset) { char problem[100]; wantsReset = 0; begin(problem, sizeof problem); due = now(); }
        if (isPaused || machine->cpu.stopped) { x51Sleep(10); due = now(); continue; }
        uint64_t before = machine->cpu.steps;
        dcRunField(machine);
        playSound();
        tendCard();
        due += (machine->cpu.steps - before) / (DC_CLOCK / 1000000);
        uint64_t time = now();
        if (time < due) x51Sleep((uint32_t)((due - time) / 1000)); else if (time > due + MOST_LATE) due = time;
    }
    return nothing;
}

// MARK: - What there is

static int compareTitles(const void *left, const void *right) { return strcasecmp(((const Program *)left)->title, ((const Program *)right)->title); }
static void readFolder(const char *path, int depth) {
    DIR *folder = opendir(path);
    struct dirent *entry;
    int first = programCount;
    while (folder && (entry = readdir(folder))) {
        const char *ending = strrchr(entry->d_name, '.');
        char inner[X51_LONGEST_PATH];
        if (entry->d_name[0] == '.') continue;
        if (!ending || (strcasecmp(ending, ".elf") && strcasecmp(ending, ".bin") && !isDisc(entry->d_name))) { // it may be a folder
            if (depth < 2 && snprintf(inner, sizeof inner, "%s/%s", path, entry->d_name) < (int)sizeof inner) readFolder(inner, depth + 1);
            continue;
        }
        Program *grown = realloc(programs, (size_t)(programCount + 1) * sizeof *programs);
        if (!grown) break;
        programs = grown;
        Program *one = &programs[programCount];
        if (snprintf(one->path, sizeof one->path, "%s/%s", path, entry->d_name) >= (int)sizeof one->path) continue;
        snprintf(one->title, sizeof one->title, "%.*s", (int)(ending - entry->d_name), entry->d_name);
        programCount++;
    }
    if (folder) closedir(folder);
    // Beside a disc, the .bin files are its tracks.
    size_t length = strlen(path);
    int hasDisc = 0;
    #define IS_HERE(one) (strncmp((one)->path, path, length) == 0 && (one)->path[length] == '/' && !strchr((one)->path + length + 1, '/'))
    for (int row = first; row < programCount; row++) hasDisc |= isDisc(programs[row].path) && IS_HERE(&programs[row]);
    for (int row = first; hasDisc && row < programCount;) { const char *ending = strrchr(programs[row].path, '.'); if (!strcasecmp(ending, ".bin") && IS_HERE(&programs[row])) programs[row] = programs[--programCount]; else row++; }
    if (programCount > first) qsort(programs + first, (size_t)(programCount - first), sizeof *programs, compareTitles);
}
static int visibleRows(void) { return (window->height - 2 * MARGIN) / ROW_HEIGHT; }
static void showItems(void) {
    pauseItem->isDisabled = resetItem->isDisabled = listItem->isDisabled = !machine;
    pauseItem->isChecked = isPaused; screenItem->isChecked = window != home;
    playButton->page = machine || chosenRow < 0;        // there are no tabs: 1 is out of sight
    redrawMenu(pauseItem->menu); redrawMenu(listItem->menu);
    redrawWindow(window);
}
static void chooseRow(int row) {
    if (row < 0 || row >= programCount) return;
    chosenRow = row;
    if (row < topRow) topRow = row;
    if (row >= topRow + visibleRows()) topRow = row - visibleRows() + 1;
    showItems();
}
static void lookAgain(MenuItem *item) {
    if (machine) return;
    char selected[X51_LONGEST_PATH] = "";
    if (chosenRow >= 0 && chosenRow < programCount) strlcpy(selected, programs[chosenRow].path, sizeof selected);
    programCount = topRow = 0;
    readFolder(OWN_FOLDER, 0); readFolder(SYSTEM_FOLDER, 0);
    chosenRow = programCount ? 0 : -1;
    for (int row = 0; row < programCount; row++) if (strcmp(programs[row].path, selected) == 0) chooseRow(row);
    showItems();
}

// MARK: - Running one

static void fitPicture(void) { // as large as fits, of the shape of a television
    if (!chip) return;
    int width = window->width, height = window->height, scale = window->surface.scale ? window->surface.scale : 1;
    if (width * 3 > height * 4) width = height * 4 / 3; else height = width * 3 / 4;
    pvrResize(chip, width, height, scale);
}
static void enterScreen(void);
static void leaveScreen(void);
static void showList(MenuItem *item) {
    if (!machine) return;
    isLeaving = 1; pthread_join(thread, NULL);
    saveCard();
    closeMachine();
    isPaused = wantsList = wantsPause = 0; heldKeys = 0; heldTriggers = 0; filePath[0] = 0;
    if (window != home) leaveScreen();
    retitleWindow(home, "Dcast"); rememberWindow(home, "");
    window->isAnimating = 0;
    showItems();
}
static void run(const char *path) {
    char problem[300] = "";
    showList(NULL);
    if (!openMachine(path, 1, problem, sizeof problem)) { showNotice("Dcast cannot run this", problem); showItems(); return; }
    isLeaving = isPaused = wantsReset = 0;
    readCard();
    fitPicture();
    if (pthread_create(&thread, NULL, runMachine, NULL)) { closeMachine(); showNotice("Dcast cannot run this", "There is not enough memory."); showItems(); return; }
    strlcpy(filePath, path, sizeof filePath);
    const char *name = strrchr(path, '/');
    retitleWindow(home, name ? name + 1 : path); rememberWindow(home, filePath);
    showItems();
}
static void play(Window *shown, Button *button) { if (chosenRow >= 0) run(programs[chosenRow].path); }
static void pauseProgram(MenuItem *item) { if (machine) { isPaused = !isPaused; showItems(); } }
static void restart(MenuItem *item) { if (machine) { wantsReset = 1; isPaused = 0; showItems(); } }
static void openWanted(const char *path) { if (path && *path) run(path); }
static void openProgram(MenuItem *item) { askForText("Open a program", "Path of a program (.elf, .bin) or a disc (.gdi, .cue, .iso).", filePath[0] ? filePath : OWN_FOLDER "/", "Open", openWanted); }
static void dropped(Window *shown, int x, int y, const char *payload) { char path[X51_LONGEST_PATH]; int left, top; if (nextCarried(payload, &left, &top, path)) run(path); }

// MARK: - The window

static uint32_t buttonOf(uint32_t usage) {
    switch (usage) {
    case KeyA: case KeyZ: return DcA; case KeyB: return DcB; case KeyX: return DcX; case KeyY: return DcY; case KeyReturn: return DcStart;
    case KeyUp: return DcUp; case KeyDown: return DcDown; case KeyLeft: return DcLeft; case KeyRight: return DcRight;
    }
    return 0;
}
static void keyPressed(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (shown != window || modifiers & X51_MODIFIER_COMMAND) return;
    if (usage == KeyEscape) { if (window != home) leaveScreen(); else showList(NULL); return; }
    if (machine) {
        if (usage == KeyP) pauseProgram(NULL);
        heldKeys |= buttonOf(usage);
        heldTriggers |= usage == KeyQ ? 1 : usage == KeyW ? 2 : 0;
        return;
    }
    if (usage == KeyUp || usage == KeyDown) chooseRow(chosenRow + (usage == KeyUp ? -1 : 1));
    else if (usage == KeyReturn) play(shown, playButton);
}
static void keyReleased(Window *shown, uint32_t usage) { heldKeys &= ~buttonOf(usage); heldTriggers &= ~(usage == KeyQ ? 1 : usage == KeyW ? 2 : 0); }
static void changeFocus(Window *shown) { heldKeys = 0; heldTriggers = 0; }
static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static int lastRow = -1;
    static uint32_t lastClick;
    int row = topRow + (y - MARGIN) / ROW_HEIGHT;
    if (shown != window || kind != WindowButtonDown || button || machine || x >= LIST_WIDTH || y < MARGIN || row >= programCount || row >= topRow + visibleRows()) return;
    uint32_t time = x51Milliseconds();
    int isSecond = row == lastRow && time - lastClick < 400;
    lastRow = row; lastClick = time;
    chooseRow(row);
    if (isSecond) play(shown, playButton);
}
static void scroll(Window *shown, int lines) {
    int last = programCount - visibleRows();
    if (shown != window || machine) return;
    topRow += lines;
    if (topRow > last) topRow = last;
    if (topRow < 0) topRow = 0;
    redrawWindow(window);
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
static void drawList(Window *shown) {
    static const char *const hints[][2] = { { "Arrows", "the cross" }, { "A  B  X  Y", "the same buttons" }, { "Return", "Start" }, { "Q  W", "left and right trigger" }, { "P", "pause" }, { "Esc", "back to the list" } };
    const Surface *surface = &shown->surface;
    int left = LIST_WIDTH + MARGIN, right = shown->width - MARGIN, top = HINTS_TOP;
    fill(surface, 0, 0, shown->width, shown->height, COLOR_PAPER);
    fill(surface, 0, 0, LIST_WIDTH, shown->height, 0xFF131B27);
    fill(surface, LIST_WIDTH, 0, 1, shown->height, COLOR_EDGE);
    for (int row = topRow; row < programCount && row < topRow + visibleRows(); row++) {
        int y = MARGIN + (row - topRow) * ROW_HEIGHT;
        if (row == chosenRow) fill(surface, 6, y, LIST_WIDTH - 12, ROW_HEIGHT, COLOR_ACCENT)->cornerRadius = 6;
        drawText(&smallFont, surface, MARGIN, y + (ROW_HEIGHT - smallFont.cellHeight) / 2, fittedText(&smallFont, programs[row].title, LIST_WIDTH - 2 * MARGIN), row == chosenRow ? 0xFFFFFFFF : COLOR_INK);
    }
    if (chosenRow < 0) { paragraph(surface, left, MARGIN, right, "There are no programs yet.", COLOR_INK); return; }
    drawText(&boldFont, surface, left, MARGIN, fittedText(&boldFont, programs[chosenRow].title, right - left), COLOR_INK);
    paragraph(surface, left, MARGIN + boldFont.cellHeight + 8, right, programs[chosenRow].path, COLOR_INK_QUIET);
    for (size_t index = 0; index < sizeof hints / sizeof hints[0]; index++, top += smallFont.cellHeight + 5) {
        drawText(&smallFont, surface, left, top, hints[index][0], COLOR_INK);
        drawText(&smallFont, surface, left + 90, top, hints[index][1], COLOR_INK_QUIET);
    }
    paragraph(surface, left, top + 10, right, "Programs for the Dreamcast (.elf, .bin) and discs (.gdi, .cue, .iso) go into /Home/Dcast.", COLOR_INK_QUIET);
}
static void draw(Window *shown) {
    const Surface *surface = &shown->surface;
    if (shown != window) { fill(surface, 0, 0, shown->width, shown->height, 0xFF000000); return; }
    if (!machine) { drawList(shown); return; }
    fitPicture();
    fill(surface, 0, 0, shown->width, shown->height, 0xFF000000);
    const Surface *newest = f3Show(pvrSpace(chip), 0);
    if (newest) placeSurface(X51DrawCopy, newest, surface, (shown->width - newest->width) / 2, (shown->height - newest->height) / 2);
    char status[128] = "";
    if (machine->cpu.stopped) snprintf(status, sizeof status, "It stopped at %08x: %s", (unsigned)machine->cpu.stoppedAt, machine->cpu.stopped);
    else if (isPaused) strlcpy(status, "Paused", sizeof status);
    else if (!newest) strlcpy(status, "It has not drawn anything yet", sizeof status);
    if (status[0]) {
        int width = textWidth(&boldFont, status), left = (shown->width - width) / 2, middle = shown->height / 2;
        fill(surface, left - 16, middle - 20, width + 32, 40, COLOR_PAPER_RAISED)->cornerRadius = 10;
        drawText(&boldFont, surface, left, middle - boldFont.cellHeight / 2, status, COLOR_INK);
    }
    shown->isAnimating = 1;
}
static Button *prepareWindow(Window *made) {
    made->draw = draw; made->keyPressed = keyPressed; made->keyReleased = keyReleased; made->focusChanged = changeFocus;
    made->pointerEvent = usePointer; made->scrolled = scroll; made->dropped = dropped;
    return addButton(made, LIST_WIDTH + MARGIN, PLAY_TOP, 160, 36, "Run", play);
}
static void enterScreen(void) {
    if (window != home) return;
    struct X51DisplayInformation display = readDisplay();
    window = createWindow(home->title, (int)display.width, (int)display.height, WindowStyleWhole | WindowStyleStays);
    window->isAuxiliary = 1;
    tellServer(WindowPointerVisibility, "hidden");
    playButton = prepareWindow(window);
    showItems();
}
static void leaveScreen(void) {
    if (window == home) return;
    Window *screen = window;
    window = home; playButton = homeButton;
    closeWindow(screen);
    tellServer(WindowPointerVisibility, "visible");
    heldKeys = 0; heldTriggers = 0;
    showItems();
}
static void switchScreen(MenuItem *item) { if (window == home) enterScreen(); else leaveScreen(); }
static void fillScreen(Window *shown) { enterScreen(); }
static void takeDisplay(int width, int height) { if (window != home) resizeWindow(window, width, height); }
static void tend(void) { // what the machine's thread has noticed
    hasFocus = window->isFocused;
    soundVolume = systemSettings.volume * systemSettings.volume;
    if (!machine) { takeControllerKeys(window, KeyEscape); return; }
    if (wantsPause) { wantsPause = 0; pauseProgram(NULL); }
    if (wantsList) showList(NULL);
}

static int check(const char *path, long fields) {
    char problem[300] = "";
    if (!openMachine(path, 1, problem, sizeof problem)) { fprintf(stderr, "Dcast: %s: %s\n", path, problem); return 1; }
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
    if (count > 2 || (count == 2 && arguments[1][0] == '-')) { fprintf(stderr, "usage: Dcast [FILE] | -c FILE FIELDS\n"); return 2; }
    startApplication("Dcast");
    mkdir(OWN_FOLDER, 0755);
    soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    chosenRow = -1;
    home = window = createWindow("Dcast", 640, 480, WindowStyleResizable | WindowStyleFillsItself);
    home->smallestWidth = 480; home->smallestHeight = 360; home->fillWanted = fillScreen;
    homeButton = playButton = prepareWindow(home);
    rememberWindow(home, ""); watchDisplay(takeDisplay);
    Menu *menu = createMainMenu("Dcast", "A Dreamcast, written for X51 from scratch. It runs programs and discs from files."), *run_ = addSubmenu(menu, "Program");
    pauseItem = addMenuItem(run_, "Pause", 'p', pauseProgram);
    resetItem = addMenuItem(run_, "Reset", 'r', restart);
    screenItem = addMenuItem(run_, "Full Screen", 'f', switchScreen);
    listItem = addMenuItem(menu, "All Programs", 'g', showList);
    addMenuItem(menu, "Look Again", 'l', lookAgain);
    addMenuItem(menu, "Open...", 'o', openProgram);
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    lookAgain(NULL);
    if (count == 2) run(arguments[1]);
    repeatEvery(16, tend);
    runApplication();
    return 0;
}
