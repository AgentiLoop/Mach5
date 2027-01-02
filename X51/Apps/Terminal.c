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
#include "X51Screen.h"

#define TEXT_MARGIN 10

static Window *window;
static const Font *cellFont = &smallFont;

// MARK: - The terminal's text

#define MOST_COLUMNS 568    // a window across 5120 pixels
#define MOST_ROWS 160
#define KEPT_LINES 1024     // the screen and what has scrolled off it

// A cell: a letter with its marks, and the colours of the letter and of what is under it. All
// zeros is an empty one. A colour is 0 for the usual one, or has in its highest byte 1 for one
// of the 256 of the palette and 2 for red, green and blue.
typedef struct { uint32_t letter, ink, paper; } Cell;
#define LETTER_BITS 0x1FFFFFu
#define SECOND_HALF 0x1FFFFFu       // of a letter two cells wide
#define MARK_BOLD 0x01000000u
#define MARK_DIM 0x02000000u
#define MARK_UNDERLINED 0x04000000u
#define MARK_REVERSED 0x08000000u
#define MARK_STRUCK 0x10000000u
#define MARK_HIDDEN 0x20000000u
#define MARK_ITALIC 0x80000000u
#define MARK_AWAY 0x40000000u       // the caret of a window without the focus
#define FROM_PALETTE 0x01000000u
#define FROM_RGB 0x02000000u

static Cell lines[KEPT_LINES][MOST_COLUMNS];
static Cell otherLines[MOST_ROWS][MOST_COLUMNS];    // the screen of a program that wants all of it
static Cell shownCells[MOST_ROWS][MOST_COLUMNS];
static int columnCount = 80, rowCount = 25;
static int firstLine, cursorColumn, cursorRow, wrapsNext;
static int scrolledBack, backOffset;    // lines, and points of one more
static Cell style;                      // its letter has only marks
static int regionTop, regionEnd;        // the rows that scroll; regionEnd 0: down to the last

typedef struct { int column, row; Cell style; } Place;
static Place savedPlaces[2], leftPlace; // of each screen, by ESC 7; where the usual screen was left

// What programs have switched on.
static int usesOther, hidesCaret, wrapsNot, inserts, keepsColumn, hasOtherArrows, marksPastes, isHeldBack, tellsFocus;
static int mouseMode, hasPlainMouse;    // 0, 1000: presses, 1002: also dragging, 1003: every move; whether its codes are plain text

static int controller = -1, shellProcess;

static Cell *usualLineAt(int row) { return lines[(firstLine + row + KEPT_LINES) % KEPT_LINES]; }
static Cell *lineAt(int row) { return usesOther ? otherLines[row] : usualLineAt(row); }
static int lastRegionRow(void) { return regionEnd ? regionEnd - 1 : rowCount - 1; }

static void eraseCells(int row, int from, int to) {
    Cell *line = lineAt(row);
    if (from >= to) return;
    memset(line + from, 0, (size_t)(to - from) * sizeof *line);
    for (; style.paper && from < to && from < columnCount; from++) line[from].paper = style.paper;
}

// Moves what is in the rows from `top` to `last` up, or down if `count` is negative.
static void scrollRows(int top, int last, int count) {
    int rows = last - top + 1, distance = count < 0 ? -count : count;
    if (distance > rows) distance = rows;
    for (int index = 0; index < rows - distance; index++) {
        int to = count > 0 ? top + index : last - index;
        memcpy(lineAt(to), lineAt(count > 0 ? to + distance : to - distance), MOST_COLUMNS * sizeof(Cell));
    }
    for (int index = 0; index < distance; index++) eraseCells(count > 0 ? last - index : top + index, 0, MOST_COLUMNS);
}

static void startNextLine(void) {
    wrapsNext = 0;
    if (cursorRow != lastRegionRow()) { if (cursorRow < rowCount - 1) cursorRow++; return; }
    if (usesOther || regionTop || regionEnd) { scrollRows(regionTop, cursorRow, 1); return; }
    firstLine++;
    eraseCells(rowCount - 1, 0, MOST_COLUMNS);
    if (scrolledBack && scrolledBack < KEPT_LINES - rowCount) scrolledBack++; // stay on what is being read
    else if (scrolledBack) backOffset = 0;
}

static int limited(int value, int most) { return value < 0 ? 0 : value > most ? most : value; }

static void goTo(int row, int column) {
    cursorRow = limited(row, rowCount - 1);
    cursorColumn = limited(column, columnCount - 1);
    wrapsNext = 0;
}

static void savePlace(void) { savedPlaces[usesOther] = (Place){ cursorColumn, cursorRow, style }; }
static void returnToPlace(const Place *place) { goTo(place->row, place->column); style = place->style; }

// The usual screen stays as it is while a program has the other.
static void switchScreen(int toOther) {
    if (usesOther == toOther) return;
    regionTop = regionEnd = scrolledBack = backOffset = 0;
    if (toOther) {
        leftPlace = (Place){ cursorColumn, cursorRow, style };
        usesOther = 1;
        for (int row = 0; row < rowCount; row++) eraseCells(row, 0, MOST_COLUMNS);
    } else {
        usesOther = 0;
        returnToPlace(&leftPlace);
    }
}

static void answer(const char *text) { if (controller >= 0) write(controller, text, strlen(text)); }

// MARK: - Escape sequences

enum EscapeState { EscapeNone, EscapeBegun, EscapeValues, EscapeText, EscapeTextEnding, EscapeSkipOne };
#define MOST_VALUES 24
static enum EscapeState escapeState;
static int escapeValues[MOST_VALUES], escapeCount;          // escapeCount: the index of the last
static uint8_t escapeIsPart[MOST_VALUES];                   // it came after a colon
static char escapePrefix, escapeBetween;                    // one of <=>?; one of space to /
static char escapeText[WINDOW_LONGEST_TITLE + 8], keptTitle[WINDOW_LONGEST_TITLE + 1];
static int escapeTextLength;
static int wantsBeep;

static void setTitle(const char *title) { if (window) retitleWindow(window, *title ? title : "Terminal"); }

static void finishText(void) {
    escapeText[escapeTextLength] = 0;
    if ((escapeText[0] == '0' || escapeText[0] == '2') && escapeText[1] == ';') setTitle(escapeText + 2);
}

// The colour after a 38 or 48; `index` goes on to its last value.
static uint32_t readColor(int *index) {
    int at = *index + 1, isParts = at <= escapeCount && escapeIsPart[at], kind = at <= escapeCount ? escapeValues[at] : 0;
    int end = at;
    if (isParts) while (end < escapeCount && escapeIsPart[end + 1]) end++;
    else end = at + (kind == 2 ? 3 : kind == 5 ? 1 : 0);
    if (end > escapeCount) end = escapeCount;
    *index = end;
    if (kind == 5 && end > at) return FROM_PALETTE | (uint32_t)(escapeValues[at + 1] & 255);
    if (kind != 2 || end < at + 3) return 0;
    return FROM_RGB | (uint32_t)(escapeValues[end - 2] & 255) << 16 | (uint32_t)(escapeValues[end - 1] & 255) << 8 | (uint32_t)(escapeValues[end] & 255);
}

static void setStyle(void) {
    for (int index = 0; index <= escapeCount; index++) {
        int value = escapeValues[index];
        if (escapeIsPart[index]) continue;
        if (value == 0) style = (Cell){ 0, 0, 0 };
        else if (value == 1) style.letter |= MARK_BOLD;
        else if (value == 2) style.letter |= MARK_DIM;
        else if (value == 3) style.letter |= MARK_ITALIC;
        else if (value == 4 || value == 21) { if (value == 4 && index < escapeCount && escapeIsPart[index + 1] && !escapeValues[index + 1]) style.letter &= ~MARK_UNDERLINED; else style.letter |= MARK_UNDERLINED; }
        else if (value == 7) style.letter |= MARK_REVERSED;
        else if (value == 8) style.letter |= MARK_HIDDEN;
        else if (value == 9) style.letter |= MARK_STRUCK;
        else if (value == 22) style.letter &= ~(MARK_BOLD | MARK_DIM);
        else if (value == 23) style.letter &= ~MARK_ITALIC;
        else if (value == 24) style.letter &= ~MARK_UNDERLINED;
        else if (value == 27) style.letter &= ~MARK_REVERSED;
        else if (value == 28) style.letter &= ~MARK_HIDDEN;
        else if (value == 29) style.letter &= ~MARK_STRUCK;
        else if (value >= 30 && value <= 36) style.ink = FROM_PALETTE | (uint32_t)(value - 30);
        else if (value == 37 || value == 39) style.ink = 0;     // white is the usual one
        else if (value >= 40 && value <= 47) style.paper = FROM_PALETTE | (uint32_t)(value - 40);
        else if (value == 49) style.paper = 0;
        else if (value >= 90 && value <= 97) style.ink = FROM_PALETTE | (uint32_t)(value - 82);
        else if (value >= 100 && value <= 107) style.paper = FROM_PALETTE | (uint32_t)(value - 92);
        else if (value == 38) style.ink = readColor(&index);
        else if (value == 48) style.paper = readColor(&index);
        else if (value == 58) readColor(&index);
    }
}

static void switchMode(int mode, int isOn) {
    if (escapePrefix != '?') {
        if (mode == 4) inserts = isOn;
        else if (mode == 20) keepsColumn = !isOn;
        return;
    }
    switch (mode) {
    case 1: hasOtherArrows = isOn; break;
    case 7: wrapsNot = !isOn; wrapsNext = 0; break;
    case 25: hidesCaret = !isOn; break;
    case 47: case 1047: case 1049: switchScreen(isOn); break;
    case 1048: if (isOn) savePlace(); else returnToPlace(&savedPlaces[usesOther]); break;
    case 1000: case 1002: case 1003: mouseMode = isOn ? mode : 0; break;
    case 1004: tellsFocus = isOn; break;
    case 1006: hasPlainMouse = isOn; break;
    case 2004: marksPastes = isOn; break;
    case 2026: isHeldBack = isOn; break;
    default: break;
    }
}

static void resetTerminal(void) {
    switchScreen(0);
    hidesCaret = wrapsNot = inserts = keepsColumn = hasOtherArrows = marksPastes = isHeldBack = tellsFocus = mouseMode = hasPlainMouse = regionTop = regionEnd = 0;
    style = (Cell){ 0, 0, 0 };
    memset(savedPlaces, 0, sizeof savedPlaces);
}

static void eraseScreen(int part) {     // 0: from the cursor on, 1: up to it, 2: all
    if (part == 0) eraseCells(cursorRow, cursorColumn, columnCount);
    if (part == 1) eraseCells(cursorRow, 0, cursorColumn + 1);
    for (int row = part == 0 ? cursorRow + 1 : 0; row < (part == 1 ? cursorRow : rowCount); row++) eraseCells(row, 0, columnCount);
}

// Moves the rest of the line to the right, or to the left if `count` is negative.
static void shiftCells(int count) {
    Cell *line = lineAt(cursorRow);
    int room = columnCount - cursorColumn, distance = limited(count < 0 ? -count : count, room);
    memmove(line + cursorColumn + (count > 0 ? distance : 0), line + cursorColumn + (count > 0 ? 0 : distance), (size_t)(room - distance) * sizeof *line);
    if (count > 0) eraseCells(cursorRow, cursorColumn, cursorColumn + distance); else eraseCells(cursorRow, columnCount - distance, columnCount);
}

static void printLetter(uint32_t letter);
static uint32_t lastLetter;

static void finishEscape(char final) {
    int first = escapeValues[0], amount = first ? first : 1, last = lastRegionRow();
    char text[48];
    if (escapeBetween) return;                      // the shape of the caret and other things this does not have
    if (escapePrefix) {
        if ((final == 'h' || final == 'l') && escapePrefix == '?') for (int index = 0; index <= escapeCount; index++) switchMode(escapeValues[index], final == 'h');
        else if (final == 'c' && escapePrefix == '>') answer("\x1b[>0;1;0c");
        return;
    }
    if (final != 'm') wrapsNext = 0;
    switch (final) {
    case 'A': goTo(cursorRow >= regionTop && cursorRow - amount < regionTop ? regionTop : cursorRow - amount, cursorColumn); break;
    case 'B': case 'e': goTo(cursorRow <= last && cursorRow + amount > last ? last : cursorRow + amount, cursorColumn); break;
    case 'C': case 'a': goTo(cursorRow, cursorColumn + amount); break;
    case 'D': goTo(cursorRow, cursorColumn - amount); break;
    case 'E': goTo(cursorRow + amount, 0); break;
    case 'F': goTo(cursorRow - amount, 0); break;
    case 'G': case '`': goTo(cursorRow, amount - 1); break;
    case 'd': goTo(amount - 1, cursorColumn); break;
    case 'H': case 'f': goTo(amount - 1, escapeCount > 0 ? escapeValues[1] - 1 : 0); break;
    case 'I': while (amount-- > 0) cursorColumn = limited((cursorColumn | 7) + 1, columnCount - 1); break;
    case 'Z': while (amount-- > 0 && cursorColumn) cursorColumn = (cursorColumn - 1) & ~7; break;
    case 'J': if (first <= 2) eraseScreen(first); break;
    case 'K': eraseCells(cursorRow, first ? 0 : cursorColumn, first == 1 ? cursorColumn + 1 : columnCount); break;
    case 'L': if (cursorRow >= regionTop && cursorRow <= last) { scrollRows(cursorRow, last, -amount); cursorColumn = 0; } break;
    case 'M': if (cursorRow >= regionTop && cursorRow <= last) { scrollRows(cursorRow, last, amount); cursorColumn = 0; } break;
    case 'S': scrollRows(regionTop, last, amount); break;
    case 'T': scrollRows(regionTop, last, -amount); break;
    case '@': shiftCells(amount); break;
    case 'P': shiftCells(-amount); break;
    case 'X': eraseCells(cursorRow, cursorColumn, limited(cursorColumn + amount, columnCount)); break;
    case 'b': for (amount = limited(amount, columnCount * rowCount); lastLetter && amount > 0; amount--) printLetter(lastLetter); break;
    case 'r': {
        int end = escapeCount > 0 && escapeValues[1] ? limited(escapeValues[1], rowCount) : rowCount;
        if (amount >= end) break;
        regionTop = amount - 1;
        regionEnd = end == rowCount ? 0 : end;
        goTo(0, 0);
        break;
    }
    case 's': savePlace(); break;
    case 'u': returnToPlace(&savedPlaces[usesOther]); break;
    case 'm': setStyle(); break;
    case 'h': case 'l': for (int index = 0; index <= escapeCount; index++) switchMode(escapeValues[index], final == 'h'); break;
    case 'c': if (!first) answer("\x1b[?62;22c"); break;
    case 'n':
        if (first == 5) answer("\x1b[0n");
        if (first == 6) { snprintf(text, sizeof text, "\x1b[%d;%dR", cursorRow + 1, cursorColumn + 1); answer(text); }
        break;
    case 't':
        if (first == 18) { snprintf(text, sizeof text, "\x1b[8;%d;%dt", rowCount, columnCount); answer(text); }
        else if (first == 22 && window) strlcpy(keptTitle, window->title, sizeof keptTitle);
        else if (first == 23 && keptTitle[0]) setTitle(keptTitle);
        break;
    default: break;
    }
}

// The one after ESC.
static void startEscape(unsigned char byte) {
    escapeState = EscapeNone;
    switch (byte) {
    case '[':
        escapeState = EscapeValues;
        escapeCount = 0;
        escapePrefix = escapeBetween = 0;
        memset(escapeValues, 0, sizeof escapeValues);
        memset(escapeIsPart, 0, sizeof escapeIsPart);
        break;
    case ']': escapeState = EscapeText; escapeTextLength = 0; break;
    case 'P': case 'X': case '^': case '_': escapeState = EscapeText; escapeTextLength = 1; escapeText[0] = 0; break;    // for no one here
    case '(': case ')': case '*': case '+': case '#': case '%': case ' ': escapeState = EscapeSkipOne; break;
    case '7': savePlace(); break;
    case '8': returnToPlace(&savedPlaces[usesOther]); break;
    case 'D': startNextLine(); break;
    case 'E': cursorColumn = 0; startNextLine(); break;
    case 'M': wrapsNext = 0; if (cursorRow == regionTop) scrollRows(regionTop, lastRegionRow(), -1); else if (cursorRow) cursorRow--; break;
    case 'c': resetTerminal(); goTo(0, 0); eraseScreen(2); setTitle(""); break;
    default: break;
    }
}

static void readValues(unsigned char byte) {
    if (byte >= '0' && byte <= '9') { if (escapeValues[escapeCount] < 10000) escapeValues[escapeCount] = escapeValues[escapeCount] * 10 + byte - '0'; }
    else if (byte == ';' || byte == ':') { if (escapeCount < MOST_VALUES - 1) escapeIsPart[++escapeCount] = byte == ':'; }
    else if (byte >= '<' && byte <= '?') escapePrefix = (char)byte;
    else if (byte >= ' ' && byte <= '/') escapeBetween = (char)byte;
    else if (byte >= 0x40) { escapeState = EscapeNone; finishEscape((char)byte); }
}

// MARK: - Printing

static void printLetter(uint32_t letter) {
    int width = x51LetterWidth(letter);
    if (!width) return;                 // accents on their own have no place here
    if (wrapsNext || (width == 2 && cursorColumn == columnCount - 1 && !wrapsNot)) { cursorColumn = 0; startNextLine(); }
    if (inserts) shiftCells(width);
    lastLetter = letter;
    Cell *cell = lineAt(cursorRow) + cursorColumn;
    // Half a letter does not stay.
    if ((cell->letter & LETTER_BITS) == SECOND_HALF && cursorColumn) cell[-1].letter = 0;
    if (cursorColumn + width < columnCount && (cell[width].letter & LETTER_BITS) == SECOND_HALF) cell[width].letter = 0;
    *cell = (Cell){ style.letter | (letter == ' ' ? 0 : letter), style.ink, style.paper };
    if (width == 2 && cursorColumn + 1 < columnCount) { cell[1] = *cell; cell[1].letter = style.letter | SECOND_HALF; }
    cursorColumn += width;
    if (cursorColumn >= columnCount) { cursorColumn = columnCount - 1; wrapsNext = !wrapsNot; }
}

static void printByte(unsigned char byte) {
    static char letterBytes[5];
    static int letterLength, letterWanted;
    switch (escapeState) {
    case EscapeNone: break;
    case EscapeBegun: startEscape(byte); return;
    case EscapeSkipOne: escapeState = EscapeNone; return;
    case EscapeText:
        if (byte == 7) { finishText(); escapeState = EscapeNone; }
        else if (byte == 27) escapeState = EscapeTextEnding;
        else if (byte == 24 || byte == 26) escapeState = EscapeNone;
        else if (escapeTextLength < (int)sizeof escapeText - 1) escapeText[escapeTextLength++] = (char)byte;
        return;
    case EscapeTextEnding: finishText(); escapeState = EscapeNone; if (byte != '\\') startEscape(byte); return;
    case EscapeValues: if (byte == 24 || byte == 26) escapeState = EscapeNone; else if (byte == 27) escapeState = EscapeBegun; else if (byte >= ' ') { readValues(byte); return; } else break; return;
    }
    if (letterLength && (byte & 0xC0) != 0x80) { letterLength = 0; printLetter(0xFFFD); }
    switch (byte) {
    case 27: escapeState = EscapeBegun; return;
    case 7: wantsBeep = 1; return;
    case '\n': if (!keepsColumn) cursorColumn = 0; startNextLine(); return;
    case '\r': cursorColumn = 0; wrapsNext = 0; return;
    case '\b': if (cursorColumn) cursorColumn--; wrapsNext = 0; return;
    case '\t': cursorColumn = limited((cursorColumn | 7) + 1, columnCount - 1); return;
    default: break;
    }
    if (byte < 32 || byte == 127) return;
    if (byte < 0x80) { printLetter(byte); return; }
    if (byte >= 0xC0) {
        letterBytes[0] = (char)byte;
        letterLength = 1;
        letterWanted = byte >= 0xF0 ? 4 : byte >= 0xE0 ? 3 : 2;
        return;
    }
    if (!letterLength) return;
    letterBytes[letterLength++] = (char)byte;
    if (letterLength < letterWanted) return;
    letterBytes[letterLength] = 0;
    letterLength = 0;
    const char *text = letterBytes;
    printLetter(x51ReadLetter(&text));
}

// MARK: - What is kept for the next time
//
// Every Terminal has a number, the lowest that is free, and in .desktop/Terminals in the
// user's home the files NUMBER, its text with escape sequences for the colours, and
// NUMBER.directory, which the shell writes. They go when the Terminal is closed, so whatever
// is there when one starts was on the screen when the computer stopped.

#define KEEP_MILLISECONDS 250       // looked at so often; kept once nothing has come since the last look
#define KEEP_LOOKS 8                // or after so many, if something always comes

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

static void writeColor(FILE *file, uint32_t color, int kind) {      // kind 3: ink, 4: paper
    unsigned value = color & 0xFFFFFF;
    if (color & FROM_RGB) fprintf(file, ";%d8;2;%u;%u;%u", kind, value >> 16, value >> 8 & 255, value & 255);
    else if (color & FROM_PALETTE) fprintf(file, value < 8 ? ";%d%u" : ";%d8;5;%u", kind, value);
    else if (kind == 3) fputs(";37", file);
}

static void writeStyle(FILE *file, const Cell *cell) {
    static const struct { uint32_t mark; int number; } marks[] = { { MARK_BOLD, 1 }, { MARK_DIM, 2 }, { MARK_ITALIC, 3 }, { MARK_UNDERLINED, 4 }, { MARK_REVERSED, 7 }, { MARK_HIDDEN, 8 }, { MARK_STRUCK, 9 } };
    fputs("\x1b[0", file);
    for (size_t index = 0; index < sizeof marks / sizeof marks[0]; index++) if (cell->letter & marks[index].mark) fprintf(file, ";%d", marks[index].number);
    writeColor(file, cell->ink, 3);
    writeColor(file, cell->paper, 4);
    fputc('m', file);
}

static void writeLine(FILE *file, const Cell *line) {
    Cell written = { 0, 0, 0 };
    int length = MOST_COLUMNS;
    while (length && !line[length - 1].letter && !line[length - 1].paper) length--;
    for (int column = 0; column < length; column++) {
        const Cell *cell = &line[column];
        uint32_t letter = cell->letter & LETTER_BITS;
        char bytes[5];
        if (letter == SECOND_HALF) continue;
        if ((cell->letter & ~LETTER_BITS) != written.letter || cell->ink != written.ink || cell->paper != written.paper) {
            written = (Cell){ cell->letter & ~LETTER_BITS, cell->ink, cell->paper };
            writeStyle(file, &written);
        }
        x51WriteLetter(letter ? letter : ' ', bytes);
        fputs(bytes, file);
    }
    fputs(!written.letter && !written.ink && !written.paper ? "\n" : "\x1b[0m\n", file);
}

static int shellIsAtPrompt(void) {
    struct X51TerminalSettings settings;
    return x51GetTerminalSettings(controller, &settings) == 0 && settings.flags == 0 && settings.foregroundGroup == shellProcess;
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
    int isAtPrompt = shellIsAtPrompt();
    int column = usesOther ? leftPlace.column : cursorColumn, end = (usesOther ? leftPlace.row : cursorRow) + (!isAtPrompt && column > 0), before = limited(firstLine, KEPT_LINES - rowCount);
    for (int row = -before; row < end; row++) writeLine(file, usualLineAt(row));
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
    columnCount = MOST_COLUMNS;     // no line is broken anew
    for (int character; (character = fgetc(file)) != EOF;) printByte((unsigned char)character);
    resetTerminal();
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

#define PAPER 0xFF121A26u
static int caretIsOn = 1;

static uint32_t colorOf(uint32_t color, uint32_t usual) {
    static const uint32_t first[16] = { 0xFF5C6370, 0xFFFF7B72, 0xFF7EE0A1, 0xFFF2CC60, 0xFF79B8FF, 0xFFD2A8FF, 0xFF76E3EA, 0xFFE8EDF4,
                                        0xFF7D8590, 0xFFFFA198, 0xFFA5F0BE, 0xFFFFE08A, 0xFFA5D0FF, 0xFFE2C5FF, 0xFFA5F3F7, 0xFFFFFFFF };
    static const uint8_t steps[6] = { 0, 95, 135, 175, 215, 255 };
    uint32_t value = color & 0xFFFFFF;
    if (color & FROM_RGB) return 0xFF000000u | value;
    if (!(color & FROM_PALETTE)) return usual;
    if (value < 16) return first[value];
    if (value >= 232) return 0xFF000000u | (8 + (value - 232) * 10) * 0x010101u;
    value -= 16;
    return 0xFF000000u | (uint32_t)steps[value / 36] << 16 | (uint32_t)steps[value / 6 % 6] << 8 | steps[value % 6];
}

static uint32_t halfway(uint32_t left, uint32_t right) { return ((left >> 1) & 0x7F7F7F7F) + ((right >> 1) & 0x7F7F7F7F) + 0x80000000u; }

static void colorsOf(const Cell *cell, uint32_t *ink, uint32_t *paper) {
    *ink = colorOf(cell->ink, 0xFFE8EDF4);
    *paper = cell->paper == FROM_PALETTE ? 0xFF05080Du : colorOf(cell->paper, PAPER);     // black is grey only as ink
    if (cell->letter & MARK_REVERSED) { uint32_t other = *ink; *ink = *paper; *paper = cell->letter & MARK_AWAY ? 0xFF6B7789 : other; }
    if (cell->letter & MARK_DIM) *ink = halfway(*ink, *paper);
}

static void drawLetter(const Surface *surface, int x, int y, const Cell *cell, int isWide) {
    uint32_t letter = cell->letter & LETTER_BITS, ink, paper;
    const int width = cellFont->cellWidth << isWide, height = cellFont->cellHeight;
    colorsOf(cell, &ink, &paper);
    if (cell->letter & MARK_UNDERLINED) fill(surface, x, y + height - 2, width, 1, ink);
    if (cell->letter & MARK_STRUCK) fill(surface, x, y + height / 2, width, 1, ink);
    if (!letter || letter == SECOND_HALF || cell->letter & MARK_HIDDEN) return;
    if (letter < 127) {
        const Font *font = cell->letter & MARK_BOLD && cellFont == &smallFont ? &boldFont : cellFont;
        int isBolder = cell->letter & MARK_BOLD && font == cellFont;
        if (!(cell->letter & MARK_ITALIC)) drawCell(font, surface, x, y, letter, ink);
        else for (int part = 0; part < 3; part++) {         // there is no slanted typeface: the upper part goes to the right, the lower to the left
            int top = height * part / 3, bottom = height * (part + 1) / 3;
            setClip((Rectangle){ x, y + top, width, bottom - top });
            drawCell(font, surface, x + 1 - part, y, letter, ink);
            if (isBolder) drawCell(font, surface, x + 2 - part, y, letter, ink);
            clearClip();
        }
        if (isBolder && !(cell->letter & MARK_ITALIC)) { setClip((Rectangle){ x, y, width, height }); drawCell(font, surface, x + 1, y, letter, ink); clearClip(); }
    } else if (isWide || !drawSymbol(cellFont, surface, x, y, letter, ink, paper)) {
        if (!isWide) { drawCell(cellFont, surface, x, y, '?', ink); return; }
        fill(surface, x + 2, y + 3, width - 4, height - 6, ink);        // a letter Meridian does not have
        fill(surface, x + 3, y + 4, width - 6, height - 8, paper);
    }
}

static int isSameCell(const Cell *left, const Cell *right) { return left->letter == right->letter && left->ink == right->ink && left->paper == right->paper; }

static void drawTerminal(Window *shown) {
    int firstRow = rowCount, lastRow = -1, hasCaret = (caretIsOn || !shown->isFocused) && !scrolledBack && !hidesCaret;
    static int shownOffset;
    static Cell above[MOST_COLUMNS];    // the row of which only the lower part is in sight
    const int offset = usesOther ? 0 : backOffset, isWhole = shown->needsEverything || offset || shownOffset;
    shownOffset = offset;
    if (isWhole) {
        fill(&shown->surface, 0, 0, shown->width, shown->height, PAPER);
        memset(shownCells, 0xFF, sizeof shownCells);        // nothing is shown there yet
    }
    if (offset) memset(above, 0xFF, sizeof above);
    for (int row = offset ? -1 : 0; row < rowCount; row++) {
        static uint8_t isNew[MOST_COLUMNS + 1];
        const Cell *line = lineAt(row - scrolledBack);
        Cell *drawn = row < 0 ? above : shownCells[row];
        int y = TEXT_MARGIN + row * cellFont->cellHeight + offset, hasNew = 0, start = 0;
        uint32_t startPaper = 0;
        for (int column = 0; column < columnCount; column++) {
            Cell cell = line[column];
            if (hasCaret && row == cursorRow && column == cursorColumn) cell.letter ^= shown->isFocused ? MARK_REVERSED : MARK_REVERSED | MARK_AWAY;
            isNew[column] = !isSameCell(&cell, &drawn[column]);
            if (isNew[column]) { drawn[column] = cell; hasNew = 1; }
        }
        if (!hasNew) continue;
        if (row < firstRow) firstRow = row;
        lastRow = row;
        // Both halves of a letter are drawn together.
        for (int column = 1; column < columnCount; column++) if ((drawn[column].letter & LETTER_BITS) == SECOND_HALF && (isNew[column] || isNew[column - 1])) isNew[column] = isNew[column - 1] = 1;
        isNew[columnCount] = 0;
        for (int column = 0, isRunning = 0; column <= columnCount; column++) {     // what is under them first, in one piece where it is the same
            uint32_t ink, paper = 0;
            if (isNew[column]) colorsOf(&drawn[column], &ink, &paper);
            if (isRunning && (!isNew[column] || paper != startPaper)) { fill(&shown->surface, TEXT_MARGIN + start * cellFont->cellWidth, y, (column - start) * cellFont->cellWidth, cellFont->cellHeight, startPaper); isRunning = 0; }
            if (isNew[column] && !isRunning) { start = column; startPaper = paper; isRunning = 1; }
        }
        for (int column = 0; column < columnCount; column++) {
            int isWide = column + 1 < columnCount && (drawn[column + 1].letter & LETTER_BITS) == SECOND_HALF;
            if (isNew[column] && (drawn[column].letter & LETTER_BITS) != SECOND_HALF) drawLetter(&shown->surface, TEXT_MARGIN + column * cellFont->cellWidth, y, &drawn[column], isWide);
        }
    }
    if (offset) {
        int end = TEXT_MARGIN + rowCount * cellFont->cellHeight;
        fill(&shown->surface, 0, 0, shown->width, TEXT_MARGIN, PAPER);
        fill(&shown->surface, 0, end, shown->width, shown->height - end, PAPER);
    }
    if (!isWhole) shown->changed = (Rectangle){ 0, TEXT_MARGIN + firstRow * cellFont->cellHeight, shown->width, (lastRow - firstRow + 1) * cellFont->cellHeight };
}

static void fitCells(Window *shown, int *width, int *height) {
    // The glass between the last whole cell and the edge stays empty: a snapped edge fits exactly.
    if (*width > 2 * TEXT_MARGIN + MOST_COLUMNS * cellFont->cellWidth) *width = 2 * TEXT_MARGIN + MOST_COLUMNS * cellFont->cellWidth;
    if (*height > 2 * TEXT_MARGIN + MOST_ROWS * cellFont->cellHeight) *height = 2 * TEXT_MARGIN + MOST_ROWS * cellFont->cellHeight;
}

static void tellShellTheSize(void) {
    if (controller >= 0) x51SetTerminalSize(controller, (uint32_t)columnCount, (uint32_t)rowCount);
}

static void takeNewSize(Window *shown) {
    int newRows = (shown->height - 2 * TEXT_MARGIN) / cellFont->cellHeight;
    columnCount = (shown->width - 2 * TEXT_MARGIN) / cellFont->cellWidth;
    // The line being typed on stays in sight; a taller window shows lines from before.
    int *usualRow = usesOther ? &leftPlace.row : &cursorRow;
    if (*usualRow >= newRows) { firstLine += *usualRow - newRows + 1; *usualRow = newRows - 1; }
    for (int row = rowCount; row < newRows; row++) {
        if (firstLine > 0) { firstLine--; *usualRow += 1; } else memset(usualLineAt(row), 0, sizeof lines[0]);
        memset(otherLines[row], 0, sizeof otherLines[row]);
    }
    rowCount = newRows;
    regionTop = regionEnd = 0;
    cursorRow = limited(cursorRow, rowCount - 1);
    cursorColumn = limited(cursorColumn, columnCount - 1);
    wrapsNext = scrolledBack = backOffset = 0;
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
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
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
    if (!isHeldBack) redrawWindow(window);          // or a program is in the middle of something
}

// MARK: - Keys and the mouse

static int pointerColumn, pointerRow, heldButton = -1;

// xterm's codes: the button, 32 for a move, 64 for the wheel.
static void tellMouse(int code, int isRelease) {
    char text[32];
    if (hasPlainMouse) snprintf(text, sizeof text, "\x1b[<%d;%d;%d%c", code, pointerColumn + 1, pointerRow + 1, isRelease ? 'm' : 'M');
    else if (pointerColumn > 222 || pointerRow > 222) return;
    else snprintf(text, sizeof text, "\x1b[M%c%c%c", 32 + (isRelease ? 3 : code), 33 + pointerColumn, 33 + pointerRow);
    answer(text);
}

// A click on the command that is being typed puts the shell's caret there, by as many arrow keys as it takes: the shell
// stops at the ends of what was typed. Rows belong to it if they are full, up to the caret's.
static void moveShellCaret(int row, int column) {
    if (usesOther || scrolledBack || backOffset || !shellIsAtPrompt()) return;
    for (int full = row < cursorRow ? row : cursorRow; full < (row < cursorRow ? cursorRow : row); full++) if (!(lineAt(full)[columnCount - 1].letter & LETTER_BITS)) return;
    int distance = (row - cursorRow) * columnCount + column - cursorColumn - (wrapsNext != 0);
    for (; distance > 0; distance--) answer("\x1b[C");
    for (; distance < 0; distance++) answer("\x1b[D");
}

static void usePointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    static const int numbers[3] = { 0, 2, 1 };      // the right one is the second here
    int column = limited((x - TEXT_MARGIN) / cellFont->cellWidth, columnCount - 1), row = limited((y - TEXT_MARGIN) / cellFont->cellHeight, rowCount - 1);
    if (kind == WindowPointerLeft) return;
    int hasMoved = column != pointerColumn || row != pointerRow;
    pointerColumn = column;
    pointerRow = row;
    if (!mouseMode) {
        heldButton = -1;
        if (kind == WindowButtonDown && button == 0) moveShellCaret(row, column);
        return;
    }
    if (kind == WindowPointerMoved) {
        if (hasMoved && (mouseMode == 1003 || (mouseMode == 1002 && heldButton >= 0))) tellMouse(32 + (heldButton < 0 ? 3 : heldButton), 0);
    } else if (button < 3) {
        heldButton = kind == WindowButtonDown ? numbers[button] : -1;
        tellMouse(numbers[button], kind == WindowButtonUp);
    }
}

static void changeFocus(Window *shown) {
    if (tellsFocus) answer(shown->isFocused ? "\x1b[I" : "\x1b[O");
    redrawWindow(shown);
}

static void scrollBy(Window *shown, int lineCount, int points) {
    if (mouseMode || usesOther) {       // the program scrolls; one that has no use for the mouse gets arrows
        for (int count = limited(lineCount < 0 ? -lineCount : lineCount, 10); count > 0; count--) {
            if (mouseMode) tellMouse(lineCount < 0 ? 64 : 65, 0);
            else answer(lineCount < 0 ? (hasOtherArrows ? "\x1bOA" : "\x1b[A") : hasOtherArrows ? "\x1bOB" : "\x1b[B");
        }
        return;
    }
    int available = firstLine < KEPT_LINES - rowCount ? firstLine : KEPT_LINES - rowCount;
    if (points) lineCount = -rowsScrolled(&backOffset, -points, cellFont->cellHeight); else backOffset = 0;
    int wanted = scrolledBack - lineCount;
    scrolledBack = limited(wanted, available);
    if (wanted < 0 || wanted >= available) backOffset = 0;
    redrawWindow(shown);
}

// Keys that are no letters, with what is held: 0 if it is another.
static int codeForKey(uint32_t usage, uint32_t modifiers, char text[16]) {
    static const char letters[] = "HFCDBA";         // Home, End, right, left, down, up
    static const uint8_t numbers[12] = { 0, 0, 0, 0, 15, 17, 18, 19, 20, 21, 23, 24 };
    int held = 1 + (modifiers & X51_MODIFIER_SHIFT ? 1 : 0) + (modifiers & X51_MODIFIER_OPTION ? 2 : 0) + (modifiers & X51_MODIFIER_CONTROL ? 4 : 0);
    int number = usage == 0x49 ? 2 : usage == 0x4C ? 3 : usage == 0x4B ? 5 : usage == 0x4E ? 6 : 0;
    char letter = usage == 0x4A ? letters[0] : usage == 0x4D ? letters[1] : usage >= 0x4F && usage <= 0x52 ? letters[usage - 0x4F + 2] : 0;
    if (modifiers & X51_MODIFIER_COMMAND) return 0;
    if (usage == 0x2B && modifiers & X51_MODIFIER_SHIFT) return snprintf(text, 16, "\x1b[Z");
    if (usage >= 0x3A && usage <= 0x3D) {
        letter = (char)('P' + usage - 0x3A);
        if (held == 1) return snprintf(text, 16, "\x1bO%c", letter);
    }
    if (usage >= 0x3E && usage <= 0x45) number = numbers[usage - 0x3A];
    if (letter && held > 1) return snprintf(text, 16, "\x1b[1;%d%c", held, letter);
    if (letter) return snprintf(text, 16, "\x1b%c%c", hasOtherArrows ? 'O' : '[', letter);
    if (number && held > 1) return snprintf(text, 16, "\x1b[%d;%d~", number, held);
    return number ? snprintf(text, 16, "\x1b[%d~", number) : 0;
}

static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    char text[16];
    if ((usage == 0x4B || usage == 0x4E) && !usesOther) { scrollBy(shown, usage == 0x4B ? -(rowCount - 1) : rowCount - 1, 0); return; }
    int count = codeForKey(usage, modifiers, text);
    if (!count) {
        int hasOption = (modifiers & X51_MODIFIER_OPTION) != 0;
        text[0] = 27;
        count = textForKey(usage, modifiers, text + hasOption);
        if (!count) return;
        if (modifiers & X51_MODIFIER_CONTROL && count == 1) {
            char *key = text + hasOption;
            if (*key == ' ' || *key == '@') *key = 0;
            else if (*key == '-' || *key == '/') *key = 31;
            else if ((*key >= '[' && *key <= '_')) *key &= 31;
        }
        count += hasOption;
    }
    scrolledBack = backOffset = 0;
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
    if (text && marksPastes) {
        for (int index = 0; index < length; index++) if (text[index] == 27) text[index] = ' ';     // or it could end the mark itself
        answer("\x1b[200~");
    }
    if (text) write(controller, text, (size_t)length);
    if (text && marksPastes) answer("\x1b[201~");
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
    window->scrolledFinely = scrollBy;
    window->pointerEvent = usePointer;
    window->focusChanged = changeFocus;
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
