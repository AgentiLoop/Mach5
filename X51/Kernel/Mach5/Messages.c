// The console on the display: what the serial console gets is on the glass too, from the start until
// the desktop is there, and the keyboard types at it. It is a terminal of the plainest kind, with the
// few codes the shell uses to edit a line. Prism draws the letters, in a picture the kernel keeps.
#include "Kernel.h"
#include "Messages.h"

extern const uint8_t messageFont[];     // Font.S: five words, and then how much of each pixel is ink
#define FONT_HEAD       20u
#define FIRST_LETTER    32u
#define LETTER_COUNT    95u
#define MARGIN          16
#define MOST_COLUMNS    200
#define MOST_ROWS       80
#define PAPER_COLOR     0xFF000000u
#define INK_COLOR       0xFFFFFFFFu

static uint8_t letters[MOST_ROWS][MOST_COLUMNS];    // what is on the console; 0: nothing
static int32_t columnCount, rowCount;               // 0: not measured yet
static int32_t cursorColumn, cursorRow;             // a column after the last: the next letter begins a line
static int32_t pictureWidth, pictureHeight, letterWidth, letterHeight;
static uint32_t pictureSizeNumber;
static void *picture;
static int isShowing;

// Codes: the escape character, '[', numbers with semicolons between them, and a letter.
enum { PlainText, AfterEscape, InsideCode };
static int codeState;
static int32_t codeNumbers[2];
static uint32_t codeNumberCount;

static struct X51DrawCommand drawList[64];
static uint32_t drawCount;

static uint32_t fontWord(uint32_t index) { return bigEndian(((const uint32_t *)messageFont)[index]); }

// MARK: - Drawing

static void finishDrawing(void) {
    if (drawCount) runDrawList(drawList, drawCount);
    drawCount = 0;
}

static struct X51DrawCommand *addDrawCommand(uint32_t operation, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t color) {
    if (drawCount == sizeof drawList / sizeof drawList[0]) finishDrawing();
    struct X51DrawCommand *command = &drawList[drawCount++];
    memset(command, 0, sizeof *command);
    command->operation = operation;
    command->destinationShare = (uint32_t)physicalAddress(picture);
    command->destinationBytesPerRow = (uint32_t)pictureWidth * 4;
    command->destinationX = (int16_t)x; command->destinationY = (int16_t)y;
    command->destinationWidth = (int16_t)width; command->destinationHeight = (int16_t)height;
    command->firstColor = color;
    command->opacity = 255;
    command->clipWidth = (int16_t)pictureWidth; command->clipHeight = (int16_t)pictureHeight;
    return command;
}

// Whole letters' places, from one column and row up to others.
static void drawPaper(int32_t column, int32_t row, int32_t endColumn, int32_t endRow) {
    if (column >= endColumn || row >= endRow) return;
    addDrawCommand(X51DrawFill, MARGIN + column * letterWidth, MARGIN + row * letterHeight, (endColumn - column) * letterWidth, (endRow - row) * letterHeight, PAPER_COLOR);
}

// The cursor is the letter under it with ink and paper changed over.
static void drawLetter(int32_t column, int32_t row, int isCursor) {
    if (column >= columnCount || row >= rowCount) return;
    int32_t x = MARGIN + column * letterWidth, y = MARGIN + row * letterHeight;
    uint8_t letter = letters[row][column];
    addDrawCommand(X51DrawFill, x, y, letterWidth, letterHeight, isCursor ? INK_COLOR : PAPER_COLOR);
    if (letter <= FIRST_LETTER) return;
    struct X51DrawCommand *command = addDrawCommand(X51DrawTintCoverage, x, y, letterWidth, letterHeight, isCursor ? PAPER_COLOR : INK_COLOR);
    command->sourceShare = (uint32_t)physicalAddress(messageFont) + FONT_HEAD;
    command->sourceBytesPerRow = (uint32_t)letterWidth;
    command->sourceY = (int16_t)((letter - FIRST_LETTER) * letterHeight);
    command->sourceWidth = (int16_t)letterWidth; command->sourceHeight = (int16_t)letterHeight;
}

static void drawRows(int32_t row, int32_t endRow) {
    for (; row < endRow; row++) for (int32_t column = 0; column < columnCount; column++) if (letters[row][column] > FIRST_LETTER) drawLetter(column, row, 0);
}

// MARK: - What is on the console

static void clearLetters(int32_t column, int32_t row, int32_t endColumn) {
    memset(&letters[row][column], 0, (size_t)(endColumn - column));
    if (isShowing) drawPaper(column, row, endColumn, row + 1);
}

static void clearRows(int32_t row, int32_t endRow) {
    for (int32_t cleared = row; cleared < endRow; cleared++) memset(letters[cleared], 0, (size_t)columnCount);
    if (isShowing) drawPaper(0, row, columnCount, endRow);
}

// The cursor is below the last row: everything moves up by one, and the picture with it.
static void scrollUp(void) {
    memmove(letters[0], letters[1], (size_t)(rowCount - 1) * sizeof letters[0]);
    if (isShowing) {
        struct X51DrawCommand *command = addDrawCommand(X51DrawCopy, 0, MARGIN, pictureWidth, (rowCount - 1) * letterHeight, 0);
        command->sourceShare = command->destinationShare;
        command->sourceBytesPerRow = command->destinationBytesPerRow;
        command->sourceY = (int16_t)(MARGIN + letterHeight);
        command->sourceWidth = command->destinationWidth; command->sourceHeight = command->destinationHeight;
    }
    clearRows(rowCount - 1, rowCount);
    cursorRow = rowCount - 1;
}

static void beginNextLine(void) {
    cursorColumn = 0;
    if (++cursorRow == rowCount) scrollUp();
}

static int32_t within(int32_t number, int32_t least, int32_t most) { return number < least ? least : number > most ? most : number; }

static void finishCode(uint8_t final) {
    int32_t first = codeNumbers[0], count = first ? first : 1;      // most codes take no number for one
    switch (final) {
    case 'A': cursorRow = within(cursorRow - count, 0, rowCount - 1); break;
    case 'B': cursorRow = within(cursorRow + count, 0, rowCount - 1); break;
    case 'C': cursorColumn = within(cursorColumn + count, 0, columnCount - 1); break;
    case 'D': cursorColumn = within(cursorColumn - count, 0, columnCount - 1); break;
    case 'H':
        cursorRow = within(first - 1, 0, rowCount - 1);
        cursorColumn = within(codeNumbers[1] - 1, 0, columnCount - 1);
        break;
    case 'J':       // from the cursor on, or with 2 everything
        if (first == 2) { clearRows(0, rowCount); break; }
        if (first != 0) break;
        if (cursorColumn < columnCount) clearLetters(cursorColumn, cursorRow, columnCount);
        clearRows(cursorRow + 1, rowCount);
        break;
    case 'K':       // the line from the cursor on, or with 2 all of it
        if (first == 2) clearLetters(0, cursorRow, columnCount);
        else if (first == 0 && cursorColumn < columnCount) clearLetters(cursorColumn, cursorRow, columnCount);
        break;
    default: break; // colours and all the rest: not here
    }
}

static void putLetter(uint8_t letter) {
    if (cursorColumn >= columnCount) beginNextLine();
    letters[cursorRow][cursorColumn] = letter;
    if (isShowing) drawLetter(cursorColumn, cursorRow, 0);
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
    case '\t': cursorColumn = within((cursorColumn + 8) & ~7, 0, columnCount - 1); break;
    case 0x1B: codeState = AfterEscape; break;
    default:
        if (byte >= FIRST_LETTER && byte < FIRST_LETTER + LETTER_COUNT) putLetter(byte);
        else if (byte >= 0xC0) putLetter('?');      // a letter beyond these; the rest of its bytes show nothing
    }
}

// The display's size when it is switched on, and how many letters that has room for. The boot ROM
// said what computer this is to the serial console alone: here it is said again.
static void measure(void) {
    letterWidth = (int32_t)fontWord(1); letterHeight = (int32_t)fontWord(2);
    pictureWidth = (int32_t)readBoardRegister(PRISM_BASE, PRISM_WIDTH); pictureHeight = (int32_t)readBoardRegister(PRISM_BASE, PRISM_HEIGHT);
    pictureSizeNumber = readBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER);
    columnCount = within((pictureWidth - 2 * MARGIN) / letterWidth, 1, MOST_COLUMNS);
    rowCount = within((pictureHeight - 2 * MARGIN) / letterHeight, 1, MOST_ROWS);
    char name[96];
    uint32_t megahertz = processorMegahertz(), megabytes = mainMemorySize() >> 20;
    if (megahertz) formatText(name, sizeof name, "%s, %u MHz, %u MB\n", boardName, (unsigned)megahertz, (unsigned)megabytes);
    else formatText(name, sizeof name, "%s, %u MB\n", boardName, (unsigned)megabytes);
    for (const char *letter = name; *letter; letter++) putByte((uint8_t)*letter);
}

void showMessage(uint8_t byte) {
    if (!columnCount) measure();
    if (isShowing) drawLetter(cursorColumn, cursorRow, 0);
    putByte(byte);
    if (!isShowing) return;
    drawLetter(cursorColumn, cursorRow, 1);
    finishDrawing();
}

void prepareMessages(void) {
    if (!columnCount) measure();
    if (pictureWidth < 2 * MARGIN + letterWidth || pictureHeight < 2 * MARGIN + letterHeight) return;       // no display, or none to speak of
    picture = allocatePageRow((uint32_t)(ROUND_UP_TO_PAGE((uint32_t)pictureWidth * (uint32_t)pictureHeight * 4) / PAGE_SIZE));
}

void startMessages(void) {
    if (!picture) return;
    isShowing = 1;
    consoleHasKeyboard = 1;
    addDrawCommand(X51DrawFill, 0, 0, pictureWidth, pictureHeight, PAPER_COLOR);
    drawRows(0, rowCount);
    drawLetter(cursorColumn, cursorRow, 1);
    finishDrawing();
    // As showPicture has it, which is for those who end the console's turn.
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 0);
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 0);
    writeBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER, pictureSizeNumber);
    writeBoardRegister(PRISM_BASE, PRISM_BYTES_PER_ROW, (uint32_t)pictureWidth * 4);
    writeBoardRegister(PRISM_BASE, PRISM_FRAME_ADDRESS, (uint32_t)physicalAddress(picture));
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 1);
}

void stopMessages(void) {
    isShowing = 0;
    consoleHasKeyboard = 0;
}
