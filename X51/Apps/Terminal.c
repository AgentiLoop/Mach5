// Terminal: a shell in a window. What it shows, and the shell's directory, are there again the next time.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "Toolkit.h"

#define TEXT_MARGIN 10

static Window *window;
static const Font *cellFont = &smallFont;

// MARK: - The terminal's text

#define MOST_COLUMNS 568    // a window across 5120 pixels
#define MOST_ROWS 160
#define KEPT_LINES 1024     // the screen and what has scrolled off it
#define CELL_COLOR_SHIFT 8  // a cell is a character, its colour, and whether it is reversed
#define CELL_REVERSED 0x8000u

static uint16_t lines[KEPT_LINES][MOST_COLUMNS];
static uint16_t shownCells[MOST_ROWS][MOST_COLUMNS];
static int columnCount = 80, rowCount = 25;
static int firstLine, cursorColumn, cursorRow, wrapsNext;
static int scrolledBack;                // lines
static unsigned style = 7u << CELL_COLOR_SHIFT;
static int escapeState, escapeValues[8], escapeCount;

static const uint32_t palette[8] = { 0xFF5C6370, 0xFFFF7B72, 0xFF7EE0A1, 0xFFF2CC60, 0xFF79B8FF, 0xFFD2A8FF, 0xFF76E3EA, 0xFFE8EDF4 };
#define PAPER 0xFF121A26u
#define NO_CELL 0xFFFF     // nothing is shown there yet

static uint16_t *lineAt(int row) { return lines[(firstLine + row + KEPT_LINES) % KEPT_LINES]; }

static void eraseCells(int row, int from, int to) { for (uint16_t *line = lineAt(row); from < to; from++) line[from] = 7u << CELL_COLOR_SHIFT | ' '; }

static void startNextLine(void) {
    wrapsNext = 0;
    if (cursorRow < rowCount - 1) { cursorRow++; return; }
    firstLine++;
    eraseCells(rowCount - 1, 0, MOST_COLUMNS);
    if (scrolledBack && scrolledBack < KEPT_LINES - rowCount) scrolledBack++; // stay on what is being read
}

static int limited(int value, int most) { return value < 0 ? 0 : value > most ? most : value; }

static void finishEscape(char final) {
    int first = escapeValues[0], amount = first ? first : 1;
    wrapsNext = 0;
    switch (final) {
    case 'A': cursorRow = limited(cursorRow - amount, rowCount - 1); break;
    case 'B': cursorRow = limited(cursorRow + amount, rowCount - 1); break;
    case 'C': cursorColumn = limited(cursorColumn + amount, columnCount - 1); break;
    case 'D': cursorColumn = limited(cursorColumn - amount, columnCount - 1); break;
    case 'H': cursorRow = limited(amount - 1, rowCount - 1); cursorColumn = limited(escapeCount > 0 ? escapeValues[1] - 1 : 0, columnCount - 1); break;
    case 'J':
        if (first == 0) eraseCells(cursorRow, cursorColumn, columnCount);
        for (int row = first == 0 ? cursorRow + 1 : 0; row < rowCount; row++) eraseCells(row, 0, columnCount);
        break;
    case 'K': eraseCells(cursorRow, first ? 0 : cursorColumn, first == 1 ? cursorColumn + 1 : columnCount); break;
    case 'm':
        for (int index = 0; index <= escapeCount; index++) {
            int value = escapeValues[index];
            if (value == 0) style = 7u << CELL_COLOR_SHIFT;
            else if (value == 7) style |= CELL_REVERSED;
            else if (value >= 30 && value <= 37) style = (style & CELL_REVERSED) | (unsigned)(value - 30) << CELL_COLOR_SHIFT;
        }
        break;
    default: break;
    }
}

static int wantsBeep;

static void printByte(unsigned char byte) {
    if (escapeState == 1) {
        escapeState = byte == '[' ? 2 : 0;
        escapeCount = 0;
        memset(escapeValues, 0, sizeof escapeValues);
        return;
    }
    if (escapeState == 2) {
        if (byte >= '0' && byte <= '9') { if (escapeValues[escapeCount] < 1000) escapeValues[escapeCount] = escapeValues[escapeCount] * 10 + byte - '0'; return; }
        if (byte == ';') { if (escapeCount < 7) escapeCount++; return; }
        if (byte < 0x40) return;
        escapeState = 0;
        finishEscape((char)byte);
        return;
    }
    switch (byte) {
    case 27: escapeState = 1; return;
    case 7: wantsBeep = 1; return;
    case '\n': cursorColumn = 0; startNextLine(); return;
    case '\r': cursorColumn = 0; wrapsNext = 0; return;
    case '\b': if (cursorColumn) cursorColumn--; wrapsNext = 0; return;
    case '\t': cursorColumn = limited((cursorColumn | 7) + 1, columnCount - 1); return;
    default: break;
    }
    if (byte < 32 || byte == 127 || (byte & 0xC0) == 0x80) return;
    if (byte > 127) byte = '?';         // Meridian has no letters beyond ASCII yet
    if (wrapsNext) { cursorColumn = 0; startNextLine(); }
    lineAt(cursorRow)[cursorColumn] = (uint16_t)(style | byte);
    if (cursorColumn == columnCount - 1) wrapsNext = 1; else cursorColumn++;
}

// MARK: - What is kept for the next time
//
// Every Terminal has a number, the lowest that is free, and in .desktop/Terminals in the
// user's home the files NUMBER, its text with escape sequences for the colours, and
// NUMBER.directory, which the shell writes. They go when the Terminal is closed, so whatever
// is there when one starts was on the screen when the computer stopped.

#define KEEP_MILLISECONDS 250       // looked at so often; kept once nothing has come since the last look
#define KEEP_LOOKS 8                // or after so many, if something always comes

static int controller = -1, shellProcess;
static int terminalNumber;
static int isTextStale, hasJustChanged, looksWaited;

static void keptPath(char path[X51_LONGEST_PATH], const char *ending) {
    const char *home = getenv("HOME");
    snprintf(path, X51_LONGEST_PATH, "%.200s/.desktop/Terminals/%d%s", home ? home : "/Home", terminalNumber, ending);
}

// The port says that the number is taken, for as long as this program runs.
static int takeNumber(int number) {
    char name[32];
    snprintf(name, sizeof name, "terminal %d", number);
    terminalNumber = number;
    return x51PublishPort(name) != -X51ErrorExists;
}

static void forgetText(void) {
    char path[X51_LONGEST_PATH];
    keptPath(path, "");
    unlink(path);
    keptPath(path, ".directory");
    unlink(path);
}

static void noteChange(void) { isTextStale = hasJustChanged = 1; }

static void writeLine(FILE *file, const uint16_t *line) {
    const unsigned usual = 7u << CELL_COLOR_SHIFT;
    unsigned written = usual;
    int length = MOST_COLUMNS;
    while (length && line[length - 1] == (usual | ' ')) length--;
    for (int column = 0; column < length; column++) {
        unsigned cellStyle = line[column] & ~0xFFu;
        if (cellStyle != written) fprintf(file, "\x1b[0;%s3%um", cellStyle & CELL_REVERSED ? "7;" : "", cellStyle >> CELL_COLOR_SHIFT & 7);
        written = cellStyle;
        fputc(line[column] & 0xFF ? line[column] & 0xFF : ' ', file);
    }
    fputs(written == usual ? "\n" : "\x1b[0m\n", file);
}

// Written beside the old one and moved over it, so that there is always a whole one.
static void keepText(void) {
    char path[X51_LONGEST_PATH], newPath[X51_LONGEST_PATH], shape[48];
    if (!isTextStale) return;
    if (hasJustChanged && ++looksWaited < KEEP_LOOKS) { hasJustChanged = 0; return; }
    isTextStale = hasJustChanged = looksWaited = 0;
    if (!systemSettings.remembersDesktop) return;
    keptPath(path, "");
    keptPath(newPath, ".new");
    int descriptor = open(newPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *file = descriptor < 0 ? NULL : fdopen(descriptor, "w");
    if (!file) { fprintf(stderr, "Terminal: the text is not kept: %s\n", strerror(errno)); if (descriptor >= 0) close(descriptor); return; }
    // The next shell writes a prompt of its own: one that waits for a command is left out.
    struct X51TerminalSettings settings;
    int isAtPrompt = x51GetTerminalSettings(controller, &settings) == 0 && settings.flags == 0 && settings.foregroundGroup == shellProcess;
    int end = cursorRow + (!isAtPrompt && cursorColumn > 0), before = limited(firstLine, KEPT_LINES - rowCount);
    for (int row = -before; row < end; row++) writeLine(file, lineAt(row));
    int hasFailed = ferror(file);
    if (fclose(file) != 0) hasFailed = 1;
    snprintf(shape, sizeof shape, "%d %d %d", columnCount, rowCount, limited(end, rowCount - 1));
    if (hasFailed || x51SetAttribute(newPath, "shape", shape, strlen(shape)) < 0 || rename(newPath, path) < 0) {
        fprintf(stderr, "Terminal: the text is not kept\n");
        unlink(newPath);
    }
}

// Whether there was something to bring back; columnCount and rowCount are then as they were.
static int bringTextBack(void) {
    char path[X51_LONGEST_PATH], shape[48], *rest = shape;
    keptPath(path, "");
    int length = x51GetAttribute(path, "shape", shape, sizeof shape - 1);
    FILE *file = length > 0 && length < (int)sizeof shape ? fopen(path, "r") : NULL;
    if (!file) return 0;
    shape[length] = 0;
    int columns = (int)strtol(rest, &rest, 10), rows = (int)strtol(rest, &rest, 10), lastRow = (int)strtol(rest, &rest, 10);
    rowCount = rows < 4 ? 4 : limited(rows, MOST_ROWS);
    for (int row = 0; row < rowCount; row++) eraseCells(row, 0, MOST_COLUMNS);
    columnCount = MOST_COLUMNS;     // no line is broken anew
    for (int character; (character = fgetc(file)) != EOF;) printByte((unsigned char)character);
    fclose(file);
    columnCount = columns < 20 ? 20 : limited(columns, MOST_COLUMNS);
    // What had left the screen stays off it, as after Clear.
    lastRow = limited(lastRow, rowCount - 1);
    if (cursorRow > lastRow) { firstLine += cursorRow - lastRow; cursorRow = lastRow; }
    for (int row = cursorRow; row < rowCount; row++) eraseCells(row, 0, MOST_COLUMNS);
    return 1;
}

static void goToLastDirectory(void) {
    char path[X51_LONGEST_PATH], directory[X51_LONGEST_PATH];
    keptPath(path, ".directory");
    int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : read(file, directory, sizeof directory - 1);
    if (file >= 0) close(file);
    if (length <= 0) return;
    directory[length] = 0;
    chdir(directory);               // one that is gone: the shell starts where it always does
}

static void prepareKeeping(const char *wantedNumber) {
    char path[X51_LONGEST_PATH];
    int number = wantedNumber ? atoi(wantedNumber) : 0;
    if (number < 1 || !takeNumber(number)) for (number = 1; !takeNumber(number); number++) {}
    keptPath(path, "");
    *strrchr(path, '/') = 0;
    char *slash = strrchr(path, '/');
    *slash = 0;
    mkdir(path, 0755);
    *slash = '/';
    mkdir(path, 0700);
    if (!systemSettings.remembersDesktop) forgetText();
}

// MARK: - Showing it

static int caretIsOn = 1;

static void drawTerminal(Window *shown) {
    int firstRow = rowCount, lastRow = -1;
    if (shown->needsEverything) {
        fill(&shown->surface, 0, 0, shown->width, shown->height, PAPER);
        for (int row = 0; row < MOST_ROWS; row++) for (int column = 0; column < MOST_COLUMNS; column++) shownCells[row][column] = NO_CELL;
    }
    for (int row = 0; row < rowCount; row++) {
        const uint16_t *line = lineAt(row - scrolledBack);
        for (int column = 0; column < columnCount; column++) {
            unsigned cell = line[column];
            if ((caretIsOn || !shown->isFocused) && !scrolledBack && row == cursorRow && column == cursorColumn) cell ^= CELL_REVERSED;
            if (cell == shownCells[row][column]) continue;
            shownCells[row][column] = (uint16_t)cell;
            if (row < firstRow) firstRow = row;
            lastRow = row;
            uint32_t ink = palette[cell >> CELL_COLOR_SHIFT & 7], paper = PAPER;
            if (cell & CELL_REVERSED) { paper = shown->isFocused ? ink : 0xFF6B7789; ink = PAPER; }
            int x = TEXT_MARGIN + column * cellFont->cellWidth, y = TEXT_MARGIN + row * cellFont->cellHeight;
            fill(&shown->surface, x, y, cellFont->cellWidth, cellFont->cellHeight, paper);
            drawCell(cellFont, &shown->surface, x, y, cell & 0xFF, ink);
        }
    }
    if (!shown->needsEverything) shown->changed = (Rectangle){ 0, TEXT_MARGIN + firstRow * cellFont->cellHeight, shown->width, (lastRow - firstRow + 1) * cellFont->cellHeight };
}

static void fitCells(Window *shown, int *width, int *height) {
    // The glass between the last whole cell and the edge stays empty: a snapped edge fits exactly.
    if (*width > 2 * TEXT_MARGIN + MOST_COLUMNS * cellFont->cellWidth) *width = 2 * TEXT_MARGIN + MOST_COLUMNS * cellFont->cellWidth;
    if (*height > 2 * TEXT_MARGIN + MOST_ROWS * cellFont->cellHeight) *height = 2 * TEXT_MARGIN + MOST_ROWS * cellFont->cellHeight;
}

static void tellShellTheSize(void) {
    struct X51TerminalSettings settings;
    if (controller < 0 || x51GetTerminalSettings(controller, &settings) < 0) return;
    settings.columns = (uint32_t)columnCount;
    settings.rows = (uint32_t)rowCount;
    x51SetTerminalSettings(controller, &settings);
}

static void takeNewSize(Window *shown) {
    int newRows = (shown->height - 2 * TEXT_MARGIN) / cellFont->cellHeight;
    columnCount = (shown->width - 2 * TEXT_MARGIN) / cellFont->cellWidth;
    // The line being typed on stays in sight; a taller window shows lines from before.
    if (cursorRow >= newRows) { firstLine += cursorRow - newRows + 1; cursorRow = newRows - 1; }
    for (int row = rowCount; row < newRows; row++) {
        if (firstLine > 0) { firstLine--; cursorRow++; } else eraseCells(row, 0, MOST_COLUMNS);
    }
    rowCount = newRows;
    cursorColumn = limited(cursorColumn, columnCount - 1);
    wrapsNext = scrolledBack = 0;
    tellShellTheSize();
    noteChange();
}

// MARK: - The shell

static void startShell(void) {
    int descriptors[2], status = x51OpenTerminalPair(descriptors);
    if (status < 0) { fprintf(stderr, "Terminal: %s\n", strerror(-status)); exit(1); }
    controller = descriptors[0];
    tellShellTheSize();
    shellProcess = fork();
    if (shellProcess == 0) {
        setpgid(0, 0);
        x51TakeTerminal(descriptors[1]);
        for (int descriptor = 0; descriptor < 3; descriptor++) dup2(descriptors[1], descriptor);
        close(descriptors[1]);
        char path[X51_LONGEST_PATH];
        goToLastDirectory();
        keptPath(path, ".directory");
        setenv("X51_DIRECTORY_FILE", path, 1);
        execve("/System/Programs/sh", (char *[]){ "sh", NULL }, environ);
        perror("/System/Programs/sh");
        _exit(1);
    }
    if (shellProcess < 0) { perror("Terminal"); exit(1); }
    close(descriptors[1]);
}

static void readShell(int descriptor) {
    char bytes[8192];
    ssize_t count = read(descriptor, bytes, sizeof bytes);
    if (count < 0 && errno == EINTR) return;
    if (count <= 0) { // the shell has ended, and everything it started
        waitpid(shellProcess, NULL, 0);
        forgetText();
        exit(0);
    }
    for (ssize_t index = 0; index < count; index++) printByte((unsigned char)bytes[index]);
    noteChange();
    if (wantsBeep) { beep(); wantsBeep = 0; }       // once for all of them
    caretIsOn = 1;
    redrawWindow(window);
}

// MARK: - Keys and the wheel

static void scrollBy(Window *shown, int lineCount) {
    int available = firstLine < KEPT_LINES - rowCount ? firstLine : KEPT_LINES - rowCount;
    scrolledBack = limited(scrolledBack - lineCount, available);
    redrawWindow(shown);
}

static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    char text[8];
    if (usage == 0x4B || usage == 0x4E) { scrollBy(shown, usage == 0x4B ? -(rowCount - 1) : rowCount - 1); return; }
    int count = textForKey(usage, modifiers, text);
    if (!count) return;
    scrolledBack = 0;
    write(controller, text, (size_t)count);
}

// Files let go over the window: their paths are typed.
static void takeFiles(Window *shown, int x, int y, const char *payload) {
    char path[X51_LONGEST_PATH];
    while ((payload = nextCarried(payload, &x, &y, path))) {
        int isPlain = strcspn(path, " \t'\"\\$&|;<>()*?[#`") == strlen(path);
        if (!isPlain) write(controller, "'", 1);
        for (const char *character = path; *character; character++) {
            if (*character == '\'') write(controller, "'\\''", 4); else write(controller, character, 1);
        }
        write(controller, isPlain ? " " : "' ", isPlain ? 1 : 2);
    }
}

static void blinkCaret(void) { caretIsOn = !caretIsOn; if (window->isFocused) redrawWindow(window); }

// MARK: - The menu

static void openAnother(MenuItem *item) { launchProgram("/Apps/Terminal"); }
static void clearScreen(MenuItem *item) { write(controller, "\f", 1); }
static void interruptProgram(MenuItem *item) { write(controller, "\x03", 1); }
static void closeTerminal(MenuItem *item) { closeWindow(window); }
static void quitTerminal(MenuItem *item) { forgetText(); quitProgram(item); }

static void useLargeText(int isLarge) {
    cellFont = isLarge ? &textFont : &smallFont;
    if (!window->isOpen) return;
    takeNewSize(window);
    window->needsEverything = 1;
    redrawWindow(window);
}

static MenuItem *largeText;

static void switchTextSize(MenuItem *item) { changeSystemSetting("hasLargeText", systemSettings.hasLargeText ? "0" : "1"); }

static void takeSettings(void) {
    if (largeText->isChecked == systemSettings.hasLargeText) return;
    largeText->isChecked = systemSettings.hasLargeText;
    redrawMenu(largeText->menu);
    useLargeText(largeText->isChecked);
}

static void pasteText(MenuItem *item) {
    int length;
    char *text = readClipboard(&length);
    if (text) write(controller, text, (size_t)length);
    free(text);
}

static void prepareMenu(void) {
    Menu *menu = createMainMenu("Terminal", "A shell in a window.");
    Menu *shell = addSubmenu(menu, "Shell"), *view = addSubmenu(menu, "View");
    addMenuItem(shell, "New Terminal", 'n', openAnother);
    addMenuItem(shell, "Interrupt", 0, interruptProgram);
    addMenuItem(shell, "Close", 'w', closeTerminal);
    addMenuItem(shell, "Paste", 'v', pasteText);
    addMenuItem(view, "Clear", 'k', clearScreen);
    largeText = addMenuItem(view, "Large Text", 't', switchTextSize);
    addMenuItem(menu, "Quit", 'q', quitTerminal);
    takeSettings();
    watchSystemSettings(takeSettings);
    showMainMenu(menu);
}

int main(int count, char **arguments) {
    startApplication("Terminal");
    prepareKeeping(count > 1 ? arguments[1] : NULL);
    for (int row = 0; row < rowCount; row++) eraseCells(row, 0, MOST_COLUMNS);
    const Font *font = bringTextBack() && systemSettings.hasLargeText ? &textFont : &smallFont;
    window = createWindow("Terminal", 2 * TEXT_MARGIN + columnCount * font->cellWidth, 2 * TEXT_MARGIN + rowCount * font->cellHeight, WindowStyleResizable);
    char argument[16] = "";         // the first is started without one, as from the dock
    if (terminalNumber > 1) snprintf(argument, sizeof argument, "%d", terminalNumber);
    rememberWindow(window, argument);
    window->smallestWidth = 2 * TEXT_MARGIN + 20 * smallFont.cellWidth;
    window->smallestHeight = 2 * TEXT_MARGIN + 4 * smallFont.cellHeight;
    window->draw = drawTerminal;
    window->fitSize = fitCells;
    window->resized = takeNewSize;
    window->keyPressed = pressKey;
    window->scrolled = scrollBy;
    window->focusChanged = redrawWindow;
    window->dropped = takeFiles;
    prepareMenu();
    startShell();
    watchDescriptor(controller, readShell);
    repeatEvery(500, blinkCaret);
    repeatEvery(KEEP_MILLISECONDS, keepText);
    runApplication();
    forgetText();
    return 0;
}
