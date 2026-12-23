// The whole terminal as a screen (X51Screen.h).
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "X51Json.h"
#include "X51Screen.h"

#define SECOND_HALF 0xFFFFFFFFu     // of a letter two cells wide
#define ESCAPE_MILLISECONDS 50      // the rest of a key's code comes sooner than this
#define LOOK_MILLISECONDS 500       // so often the size is looked at, should a signal come at a bad moment

// MARK: - Letters

uint32_t x51ReadLetter(const char **text) {
    const unsigned char *bytes = (const unsigned char *)*text;
    uint32_t letter = bytes[0];
    if (!letter) return 0;
    int more = letter < 0x80 ? 0 : letter >= 0xC2 && letter < 0xE0 ? 1 : letter >= 0xE0 && letter < 0xF0 ? 2 : letter >= 0xF0 && letter < 0xF5 ? 3 : -1;
    if (more > 0) letter &= 0x3Fu >> more;
    for (int index = 1; index <= more; index++) {
        if ((bytes[index] & 0xC0) != 0x80) { more = -1; break; }
        letter = letter << 6 | (bytes[index] & 0x3F);
    }
    if (more < 0) { *text += 1; return 0xFFFD; }
    *text += more + 1;
    return (letter >= 0xD800 && letter < 0xE000) || letter > 0x10FFFF || (more == 2 && letter < 0x800) || (more == 3 && letter < 0x10000) ? 0xFFFD : letter;
}

int x51WriteLetter(uint32_t letter, char bytes[5]) {
    int count = letter < 0x80 ? 1 : letter < 0x800 ? 2 : letter < 0x10000 ? 3 : 4;
    bytes[count] = 0;
    for (int index = count - 1; index > 0; index--) { bytes[index] = (char)(0x80 | (letter & 0x3F)); letter >>= 6; }
    bytes[0] = (char)(count == 1 ? letter : (0xF00u >> count & 0xFF) | letter);
    return count;
}

int x51LetterWidth(uint32_t letter) {
    static const struct { uint32_t first, last; } wide[] = {
        { 0x1100, 0x115F }, { 0x231A, 0x231B }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 }, { 0x23F3, 0x23F3 }, { 0x25FD, 0x25FE }, { 0x2614, 0x2615 },
        { 0x2648, 0x2653 }, { 0x267F, 0x267F }, { 0x2693, 0x2693 }, { 0x26A1, 0x26A1 }, { 0x26AA, 0x26AB }, { 0x26BD, 0x26BE }, { 0x26C4, 0x26C5 },
        { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 }, { 0x26EA, 0x26EA }, { 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 }, { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD },
        { 0x2705, 0x2705 }, { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C }, { 0x274E, 0x274E }, { 0x2753, 0x2755 }, { 0x2757, 0x2757 },
        { 0x2795, 0x2797 }, { 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF }, { 0x2B1B, 0x2B1C }, { 0x2B50, 0x2B50 }, { 0x2B55, 0x2B55 }, { 0x2E80, 0x303E },
        { 0x3041, 0x33FF }, { 0x3400, 0x4DBF }, { 0x4E00, 0x9FFF }, { 0xA000, 0xA4CF }, { 0xA960, 0xA97F }, { 0xAC00, 0xD7A3 }, { 0xF900, 0xFAFF },
        { 0xFE30, 0xFE6F }, { 0xFF00, 0xFF60 }, { 0xFFE0, 0xFFE6 }, { 0x1F18E, 0x1F18E }, { 0x1F191, 0x1F19A }, { 0x1F200, 0x1F320 }, { 0x1F32D, 0x1F335 },
        { 0x1F337, 0x1F37C }, { 0x1F37E, 0x1F393 }, { 0x1F3A0, 0x1F3CA }, { 0x1F3CF, 0x1F3D3 }, { 0x1F3E0, 0x1F3F0 }, { 0x1F3F4, 0x1F3F4 },
        { 0x1F3F8, 0x1F43E }, { 0x1F440, 0x1F440 }, { 0x1F442, 0x1F4FC }, { 0x1F4FF, 0x1F53D }, { 0x1F54B, 0x1F567 }, { 0x1F57A, 0x1F57A },
        { 0x1F595, 0x1F596 }, { 0x1F5A4, 0x1F5A4 }, { 0x1F5FB, 0x1F64F }, { 0x1F680, 0x1F6C5 }, { 0x1F6CC, 0x1F6CC }, { 0x1F6D0, 0x1F6DF },
        { 0x1F6EB, 0x1F6EC }, { 0x1F6F4, 0x1F6FC }, { 0x1F7E0, 0x1F7F0 }, { 0x1F90C, 0x1F9FF }, { 0x1FA70, 0x1FAFF }, { 0x20000, 0x3FFFD }
    };
    if (letter < 0x300) return letter >= 0x20 && (letter < 0x7F || letter >= 0xA0) && letter != 0xAD;
    if (letter < 0x370 || (letter >= 0x200B && letter <= 0x200F) || (letter >= 0x2028 && letter <= 0x202E) || (letter >= 0x2060 && letter <= 0x206F)
        || (letter >= 0x20D0 && letter <= 0x20FF) || (letter >= 0xFE00 && letter <= 0xFE0F) || letter == 0xFEFF || (letter >= 0xE0000 && letter <= 0xE0FFF)) return 0;
    int low = 0, high = (int)(sizeof wide / sizeof wide[0]) - 1;
    while (low <= high) {
        int middle = (low + high) / 2;
        if (letter < wide[middle].first) high = middle - 1; else if (letter > wide[middle].last) low = middle + 1; else return 2;
    }
    return 1;
}

// MARK: - The cells

typedef struct { uint32_t letter; X51ScreenStyle style; } Cell;    // letter 0: a space

static Cell *cells, *shown;         // as wanted; as the terminal has them
static int columnCount, rowCount, caretRow = -1, caretColumn, shownCaretRow, shownCaretColumn;
static int isOpen, isUnknown;       // isUnknown: nothing is known of what the terminal shows
static uint32_t usualFlags;
static X51Text output;

int x51ScreenColumns(void) { return columnCount; }
int x51ScreenRows(void) { return rowCount; }

static void send(const char *bytes, size_t count) {
    while (count) {
        int written = (int)x51Call(X51CallWrite, 1, (uintptr_t)bytes, count, 0);
        if (written == -X51ErrorInterrupted) continue;
        if (written <= 0) return;
        bytes += written;
        count -= (size_t)written;
    }
}
static void sendText(const char *text) { send(text, strlen(text)); }

// Whether the size is another than before.
static int takeSize(void) {
    struct X51TerminalSettings settings;
    if (x51GetTerminalSettings(0, &settings) < 0 || !settings.columns || !settings.rows) return 0;
    int columns = settings.columns > 1000 ? 1000 : (int)settings.columns, rows = settings.rows > 1000 ? 1000 : (int)settings.rows;
    if (columns == columnCount && rows == rowCount) return 0;
    Cell *newCells = calloc((size_t)(columns * rows), sizeof *cells), *newShown = calloc((size_t)(columns * rows), sizeof *cells);
    if (!newCells || !newShown) { free(newCells); free(newShown); return 0; }
    free(cells); free(shown);
    cells = newCells;
    shown = newShown;
    columnCount = columns;
    rowCount = rows;
    isUnknown = 1;
    return 1;
}

static void setFlags(uint32_t flags) {
    struct X51TerminalSettings settings;
    if (x51GetTerminalSettings(0, &settings) < 0) return;
    settings.flags = flags;
    x51SetTerminalSettings(0, &settings);
}

static void noteSize(int number) { (void)number; }       // that it interrupts the waiting is all

int x51OpenScreen(unsigned flags) {
    static int isRegistered;
    struct X51TerminalSettings settings;
    if (!getenv("TERM") || x51GetTerminalSettings(0, &settings) < 0 || !isatty(1)) return -X51ErrorNotTerminal;
    if (isOpen) return 0;
    if (!takeSize() && !cells) return -X51ErrorOutOfMemory;
    usualFlags = settings.flags;
    if (!isRegistered) isRegistered = atexit(x51CloseScreen) == 0;
    isOpen = isUnknown = 1;
    signal(SIGWINCH, noteSize);
    setFlags(flags & X51_SCREEN_SIGNALS ? X51_TERMINAL_SIGNALS : 0);
    sendText("\x1b[?1049h\x1b[?2004h\x1b[?25l");
    if (flags & X51_SCREEN_MOUSE) sendText("\x1b[?1002h\x1b[?1006h");
    return 0;
}

void x51CloseScreen(void) {
    if (!isOpen) return;
    isOpen = 0;
    sendText(X51_SCREEN_RESET);
    setFlags(usualFlags);
    signal(SIGWINCH, SIG_DFL);
}

static void setCell(int row, int column, uint32_t letter, X51ScreenStyle style) {
    Cell *cell = &cells[row * columnCount + column];
    // Half a letter cannot stay.
    if (cell->letter == SECOND_HALF && letter != SECOND_HALF && column > 0) cell[-1].letter = 0;
    if (column + 1 < columnCount && cell[1].letter == SECOND_HALF) cell[1].letter = 0;
    *cell = (Cell){ letter == ' ' ? 0 : letter, style };
}

void x51FillScreen(int row, int column, int rows, int columns, uint32_t letter, X51ScreenStyle style) {
    for (int y = row < 0 ? 0 : row; y < row + rows && y < rowCount; y++) for (int x = column < 0 ? 0 : column; x < column + columns && x < columnCount; x++) setCell(y, x, letter, style);
}

void x51ClearScreen(void) { if (cells) memset(cells, 0, (size_t)(columnCount * rowCount) * sizeof *cells); }

int x51PutText(int row, int column, int limit, const char *text, X51ScreenStyle style) {
    int used = 0;
    if (row < 0 || row >= rowCount || column < 0) return 0;
    if (limit > columnCount - column) limit = columnCount - column;
    for (uint32_t letter; (letter = x51ReadLetter(&text));) {
        if (letter < ' ' || (letter >= 0x7F && letter < 0xA0)) letter = letter == '\t' ? ' ' : '?';    // nothing in a text may steer the terminal
        int width = x51LetterWidth(letter);
        if (!width) continue;
        if (used + width > limit) break;
        setCell(row, column + used, letter, style);
        if (width == 2) setCell(row, column + used + 1, SECOND_HALF, style);
        used += width;
    }
    return used;
}

uint32_t x51LetterOnScreen(int row, int column) {
    if (row < 0 || row >= rowCount || column < 0 || column >= columnCount) return ' ';
    uint32_t letter = cells[row * columnCount + column].letter;
    return letter == SECOND_HALF ? 0 : letter ? letter : ' ';
}

void x51ReverseOnScreen(int row, int column, int columns) {
    if (row < 0 || row >= rowCount) return;
    for (int x = column < 0 ? 0 : column; x < column + columns && x < columnCount; x++) cells[row * columnCount + x].style.marks ^= X51_MARK_REVERSED;
}

void x51PutFrame(int row, int column, int rows, int columns, X51ScreenStyle style) {
    int bottom = row + rows - 1, right = column + columns - 1;
    if (rows < 2 || columns < 2) return;
    x51FillScreen(row, column + 1, 1, columns - 2, 0x2500, style);
    x51FillScreen(bottom, column + 1, 1, columns - 2, 0x2500, style);
    x51FillScreen(row + 1, column, rows - 2, 1, 0x2502, style);
    x51FillScreen(row + 1, right, rows - 2, 1, 0x2502, style);
    x51FillScreen(row, column, 1, 1, 0x256D, style);
    x51FillScreen(row, right, 1, 1, 0x256E, style);
    x51FillScreen(bottom, column, 1, 1, 0x2570, style);
    x51FillScreen(bottom, right, 1, 1, 0x256F, style);
}

void x51PlaceCaret(int row, int column) {
    caretRow = row >= rowCount ? -1 : row;
    caretColumn = column < 0 ? 0 : column >= columnCount ? columnCount - 1 : column;
}

static void addColor(uint32_t color, int kind) {        // kind 3: ink, 4: paper
    uint32_t value = color & 0xFFFFFF;
    if (color >> 24 == 2) x51AddFormat(&output, ";%d8;2;%u;%u;%u", kind, (unsigned)(value >> 16), (unsigned)(value >> 8 & 255), (unsigned)(value & 255));
    else if (color >> 24 == 1 && value < 8) x51AddFormat(&output, ";%d%u", kind, (unsigned)value);
    else if (color >> 24 == 1) x51AddFormat(&output, ";%d8;5;%u", kind, (unsigned)value);
}

static void addStyle(const X51ScreenStyle *style) {
    x51AddText(&output, "\x1b[0");
    if (style->marks & X51_MARK_BOLD) x51AddText(&output, ";1");
    if (style->marks & X51_MARK_DIM) x51AddText(&output, ";2");
    if (style->marks & X51_MARK_ITALIC) x51AddText(&output, ";3");
    if (style->marks & X51_MARK_UNDERLINED) x51AddText(&output, ";4");
    if (style->marks & X51_MARK_REVERSED) x51AddText(&output, ";7");
    if (style->marks & X51_MARK_STRUCK) x51AddText(&output, ";9");
    addColor(style->ink, 3);
    addColor(style->paper, 4);
    x51AddText(&output, "m");
}

static int isSameStyle(const X51ScreenStyle *left, const X51ScreenStyle *right) { return left->ink == right->ink && left->paper == right->paper && left->marks == right->marks; }

void x51ShowScreen(void) {
    X51ScreenStyle style = { 0, 0, 0 };
    int hasChanged = 0;
    if (!isOpen) return;
    x51ClearText(&output);
    // All of it at once, without the caret running about.
    x51AddText(&output, "\x1b[?2026h\x1b[?25l\x1b[0m");
    if (isUnknown) { x51AddText(&output, "\x1b[2J"); memset(shown, 0, (size_t)(columnCount * rowCount) * sizeof *shown); hasChanged = 1; }
    for (int row = 0; row < rowCount; row++) {
        int isAt = -1;              // the column the terminal writes to next in this row
        for (int column = 0; column < columnCount; column++) {
            Cell *wanted = &cells[row * columnCount + column], *old = &shown[row * columnCount + column];
            int isWide = column + 1 < columnCount && wanted[1].letter == SECOND_HALF;
            int isSame = wanted->letter == old->letter && isSameStyle(&wanted->style, &old->style);
            if (isSame && (!isWide || old[1].letter == SECOND_HALF)) continue;
            *old = *wanted;
            if (wanted->letter == SECOND_HALF) continue;
            hasChanged = 1;
            if (isAt != column) x51AddFormat(&output, "\x1b[%d;%dH", row + 1, column + 1);
            if (!isSameStyle(&style, &wanted->style)) { style = wanted->style; addStyle(&style); }
            char bytes[5];
            x51AddBytes(&output, bytes, (size_t)x51WriteLetter(wanted->letter ? wanted->letter : ' ', bytes));
            isAt = column + 1 + isWide;
            if (isAt >= columnCount) isAt = -1;
        }
    }
    if (!hasChanged && caretRow == shownCaretRow && caretColumn == shownCaretColumn) return;
    x51AddText(&output, "\x1b[0m");
    if (caretRow >= 0) x51AddFormat(&output, "\x1b[%d;%dH\x1b[?25h", caretRow + 1, caretColumn + 1);
    x51AddText(&output, "\x1b[?2026l");
    if (output.hasFailed) { x51FreeText(&output); isUnknown = 1; return; }
    isUnknown = 0;
    shownCaretRow = caretRow;
    shownCaretColumn = caretColumn;
    send(output.bytes, output.length);
}

// MARK: - Keys and the mouse

static unsigned char input[512];
static int inputCount, inputPlace, hasEnded;

// The next byte; -1 if none came in time or there will be no more, -2 if a signal came.
static int nextByte(int milliseconds) {
    if (inputPlace < inputCount) return input[inputPlace++];
    struct X51PollEntry entry = { 0, X51_POLL_READ, 0 };
    if (hasEnded) return -1;
    int ready = x51Poll(&entry, 1, milliseconds);
    if (ready <= 0) return ready == -X51ErrorInterrupted ? -2 : -1;
    int count = (int)x51Call(X51CallRead, 0, (uintptr_t)input, sizeof input, 0);
    if (count == -X51ErrorInterrupted) return -2;
    if (count <= 0) { hasEnded = 1; return -1; }
    inputCount = count;
    inputPlace = 1;
    return input[0];
}

static void readPaste(X51ScreenEvent *event) {
    static X51Text text;
    static const char ending[] = "\x1b[201~";
    x51ClearText(&text);
    for (int byte; (byte = nextByte(LOOK_MILLISECONDS)) >= 0;) {
        char character = byte == '\r' ? '\n' : (char)byte;
        if (character) x51AddBytes(&text, &character, 1);
        size_t length = sizeof ending - 1;
        if (byte == '~' && text.length >= length && memcmp(text.bytes + text.length - length, ending, length) == 0) { text.bytes[text.length -= length] = 0; break; }
    }
    event->kind = X51EventPaste;
    event->text = x51TextOf(&text);
}

// 1 if it was something this knows.
static int readSequence(X51ScreenEvent *event) {
    int values[4] = { 0, 0, 0, 0 }, count = 0, isMouse = 0, byte;
    while ((byte = nextByte(ESCAPE_MILLISECONDS)) >= 0 && byte < 0x40) {
        if (byte == '<') isMouse = 1;
        else if (byte == ';') { if (count < 3) count++; }
        else if (byte >= '0' && byte <= '9' && values[count] < 10000) values[count] = values[count] * 10 + byte - '0';
    }
    if (isMouse && (byte == 'M' || byte == 'm')) {
        int code = values[0];
        event->kind = X51EventMouse;
        event->key = code & 64 ? (code & 1 ? X51MouseWheelDown : X51MouseWheelUp) : byte == 'm' ? X51MouseRelease : code & 32 ? X51MouseDrag : X51MousePress;
        event->button = code & 3;
        event->modifiers = (code & 4 ? X51_MODIFIER_SHIFT : 0) | (code & 8 ? X51_MODIFIER_OPTION : 0) | (code & 16 ? X51_MODIFIER_CONTROL : 0);
        event->column = values[1] - 1;
        event->row = values[2] - 1;
        return event->column >= 0 && event->row >= 0 && event->column < columnCount && event->row < rowCount;
    }
    int held = count > 0 && values[1] > 0 ? values[1] - 1 : 0;
    event->modifiers |= (held & 1 ? X51_MODIFIER_SHIFT : 0) | (held & 2 ? X51_MODIFIER_OPTION : 0) | (held & 4 ? X51_MODIFIER_CONTROL : 0);
    switch (byte) {
    case 'A': event->key = X51KeyUp; return 1;
    case 'B': event->key = X51KeyDown; return 1;
    case 'C': event->key = X51KeyRight; return 1;
    case 'D': event->key = X51KeyLeft; return 1;
    case 'H': event->key = X51KeyHome; return 1;
    case 'F': event->key = X51KeyEnd; return 1;
    case 'P': case 'Q': case 'R': case 'S': event->key = X51KeyF1 + (uint32_t)(byte - 'P'); return 1;
    case 'Z': event->key = X51KeyTab; event->modifiers |= X51_MODIFIER_SHIFT; return 1;
    case '~': break;
    default: return 0;
    }
    switch (values[0]) {
    case 1: case 7: event->key = X51KeyHome; return 1;
    case 4: case 8: event->key = X51KeyEnd; return 1;
    case 2: event->key = X51KeyInsert; return 1;
    case 3: event->key = X51KeyDelete; return 1;
    case 5: event->key = X51KeyPageUp; return 1;
    case 6: event->key = X51KeyPageDown; return 1;
    case 200: readPaste(event); return 1;
    default: break;
    }
    int number = values[0] >= 11 && values[0] <= 15 ? values[0] - 11 : values[0] >= 17 && values[0] <= 21 ? values[0] - 12 : values[0] == 23 || values[0] == 24 ? values[0] - 13 : -1;
    event->key = X51KeyF1 + (uint32_t)number;
    return number >= 0;
}

static int readKey(X51ScreenEvent *event, int byte) {
    event->kind = X51EventKey;
    if (byte == 27) {
        int next = nextByte(ESCAPE_MILLISECONDS);
        if (next < 0) { event->key = X51KeyEscape; return 1; }
        if (next == '[' || next == 'O') return readSequence(event);
        if (next == 27) { inputPlace--; event->key = X51KeyEscape; return 1; }
        event->modifiers |= X51_MODIFIER_OPTION;
        byte = next;
    }
    if (byte == 13) event->key = X51KeyEnter;
    else if (byte == 9) event->key = X51KeyTab;
    else if (byte == 8 || byte == 127) event->key = X51KeyBackspace;
    else if (byte < 32) { event->key = byte == 0 ? ' ' : byte < 27 ? (uint32_t)byte + 'a' - 1 : (uint32_t)byte + '@'; event->modifiers |= X51_MODIFIER_CONTROL; }
    else {
        char bytes[5] = { (char)byte, 0, 0, 0, 0 };
        const char *text = bytes;
        for (int index = 1; index < (byte >= 0xF0 ? 4 : byte >= 0xE0 ? 3 : byte >= 0xC0 ? 2 : 1); index++) {
            int more = nextByte(ESCAPE_MILLISECONDS);
            if (more < 0) break;
            bytes[index] = (char)more;
        }
        event->key = x51ReadLetter(&text);
    }
    return 1;
}

int x51ReadScreenEvent(X51ScreenEvent *event, int milliseconds) {
    for (;;) {
        memset(event, 0, sizeof *event);
        if (takeSize()) { event->kind = X51EventResized; return 1; }
        int portion = milliseconds < 0 || milliseconds > LOOK_MILLISECONDS ? LOOK_MILLISECONDS : milliseconds;
        int byte = nextByte(portion);
        if (byte >= 0) { if (readKey(event, byte)) return 1; continue; }
        if (hasEnded) { event->kind = X51EventEnd; return 1; }
        if (takeSize()) { event->kind = X51EventResized; return 1; }
        if (byte == -2 || (milliseconds >= 0 && (milliseconds -= portion) <= 0)) return 0;
    }
}
