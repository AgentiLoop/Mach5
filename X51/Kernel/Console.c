// The console on the display: what the serial console gets, as rows of letters, and the keyboard types at
// it. It is a terminal of the plainest kind, with the few codes the shell uses to edit a line. How it
// gets on the display is the board's matter (Messages.c in its folder).
#include "Kernel.h"
#include "Console.h"

uint8_t consoleLetters[MOST_CONSOLE_ROWS][MOST_CONSOLE_COLUMNS];
int32_t consoleColumns, consoleRows;
int consoleIsShown;
static int32_t cursorColumn, cursorRow;             // a column after the last: the next letter begins a line

// Codes: the escape character, '[', numbers with semicolons between them, and a letter.
enum { PlainText, AfterEscape, InsideCode };
static int codeState;
static int32_t codeNumbers[2];
static uint32_t codeNumberCount;

static int32_t within(int32_t number, int32_t least, int32_t most) { return number < least ? least : number > most ? most : number; }

static void drawPlace(int32_t column, int32_t row, int isCursor) { if (column < consoleColumns && row < consoleRows) drawConsoleLetter(column, row, consoleLetters[row][column], isCursor); }

// MARK: - What is on it

static void clearLetters(int32_t column, int32_t row, int32_t endColumn) {
    memset(&consoleLetters[row][column], 0, (size_t)(endColumn - column));
    if (consoleIsShown) clearConsolePlaces(column, row, endColumn, row + 1);
}

static void clearRows(int32_t row, int32_t endRow) {
    for (int32_t cleared = row; cleared < endRow; cleared++) memset(consoleLetters[cleared], 0, (size_t)consoleColumns);
    if (consoleIsShown) clearConsolePlaces(0, row, consoleColumns, endRow);
}

// The cursor is below the last row: everything moves up by one, and the picture with it.
static void scrollUp(void) {
    if (consoleIsShown) moveConsoleUp();
    memmove(consoleLetters[0], consoleLetters[1], (size_t)(consoleRows - 1) * sizeof consoleLetters[0]);
    clearRows(consoleRows - 1, consoleRows);
    cursorRow = consoleRows - 1;
}

static void beginNextLine(void) {
    cursorColumn = 0;
    if (++cursorRow == consoleRows) scrollUp();
}

static void finishCode(uint8_t final) {
    int32_t first = codeNumbers[0], count = first ? first : 1;      // most codes take no number for one
    switch (final) {
    case 'A': cursorRow = within(cursorRow - count, 0, consoleRows - 1); break;
    case 'B': cursorRow = within(cursorRow + count, 0, consoleRows - 1); break;
    case 'C': cursorColumn = within(cursorColumn + count, 0, consoleColumns - 1); break;
    case 'D': cursorColumn = within(cursorColumn - count, 0, consoleColumns - 1); break;
    case 'H':
        cursorRow = within(first - 1, 0, consoleRows - 1);
        cursorColumn = within(codeNumbers[1] - 1, 0, consoleColumns - 1);
        break;
    case 'J':       // from the cursor on, or with 2 everything
        if (first == 2) { clearRows(0, consoleRows); break; }
        if (first != 0) break;
        if (cursorColumn < consoleColumns) clearLetters(cursorColumn, cursorRow, consoleColumns);
        clearRows(cursorRow + 1, consoleRows);
        break;
    case 'K':       // the line from the cursor on, or with 2 all of it
        if (first == 2) clearLetters(0, cursorRow, consoleColumns);
        else if (first == 0 && cursorColumn < consoleColumns) clearLetters(cursorColumn, cursorRow, consoleColumns);
        break;
    default: break; // colours and all the rest: not here
    }
}

static void putLetter(uint8_t letter) {
    if (cursorColumn >= consoleColumns) beginNextLine();
    consoleLetters[cursorRow][cursorColumn] = letter;
    if (consoleIsShown) drawConsoleLetter(cursorColumn, cursorRow, letter, 0);
    cursorColumn++;
}

static void putByte(uint8_t byte) {
    if (codeState == AfterEscape) {
        codeState = byte == '[' ? InsideCode : PlainText;
        codeNumbers[0] = codeNumbers[1] = 0;
        codeNumberCount = 0;
        return;
    }
    if (codeState == InsideCode) {
        if (byte >= '0' && byte <= '9') { if (codeNumberCount < 2 && codeNumbers[codeNumberCount] < 1000) codeNumbers[codeNumberCount] = codeNumbers[codeNumberCount] * 10 + (byte - '0'); }
        else if (byte == ';') codeNumberCount++;
        else if (byte >= 0x40) { codeState = PlainText; finishCode(byte); }
        return;
    }
    switch (byte) {
    case '\n': beginNextLine(); break;
    case '\r': cursorColumn = 0; break;
    case '\b': if (cursorColumn) cursorColumn--; break;
    case '\t': cursorColumn = within((cursorColumn + 8) & ~7, 0, consoleColumns - 1); break;
    case 0x1B: codeState = AfterEscape; break;
    default:
        if (byte >= CONSOLE_FIRST_LETTER && byte < CONSOLE_FIRST_LETTER + CONSOLE_LETTER_COUNT) putLetter(byte);
        else if (byte >= 0xC0) putLetter('?');      // a letter beyond these; the rest of its bytes show nothing
    }
}

// MARK: - For the board

void setConsoleSize(int32_t columns, int32_t rows) {
    consoleColumns = within(columns, 1, MOST_CONSOLE_COLUMNS);
    consoleRows = within(rows, 1, MOST_CONSOLE_ROWS);
    while (cursorRow >= consoleRows) {      // it was larger before
        memmove(consoleLetters[0], consoleLetters[1], sizeof consoleLetters - sizeof consoleLetters[0]);
        cursorRow--;
    }
}

void addToConsole(uint8_t byte) {
    if (consoleIsShown) drawPlace(cursorColumn, cursorRow, 0);
    putByte(byte);
    if (consoleIsShown) drawPlace(cursorColumn, cursorRow, 1);
}

void showConsole(void) {
    consoleIsShown = consoleHasKeyboard = 1;
    for (int32_t row = 0; row < consoleRows; row++) for (int32_t column = 0; column < consoleColumns; column++) if (consoleLetters[row][column] > CONSOLE_FIRST_LETTER) drawPlace(column, row, 0);
    drawPlace(cursorColumn, cursorRow, 1);
}

void leaveConsole(void) { consoleIsShown = consoleHasKeyboard = 0; }
