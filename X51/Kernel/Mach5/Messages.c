// The console on the display (Console.c): what the serial console gets is on the glass too, from the start
// until the desktop is there. Prism draws the letters, in a picture the kernel keeps.
#include "Kernel.h"
#include "Console.h"
#include "Messages.h"

extern const uint8_t messageFont[];     // Font.S: five words, and then how much of each pixel is ink
#define FONT_HEAD       20u
#define MARGIN          16
#define PAPER_COLOR     0xFF000000u
#define INK_COLOR       0xFFFFFFFFu

static int32_t pictureWidth, pictureHeight, letterWidth, letterHeight;
static uint32_t pictureSizeNumber;
static void *picture;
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
void clearConsolePlaces(int32_t column, int32_t row, int32_t endColumn, int32_t endRow) {
    if (column >= endColumn || row >= endRow) return;
    addDrawCommand(X51DrawFill, MARGIN + column * letterWidth, MARGIN + row * letterHeight, (endColumn - column) * letterWidth, (endRow - row) * letterHeight, PAPER_COLOR);
}

void drawConsoleLetter(int32_t column, int32_t row, uint8_t letter, int isCursor) {
    int32_t x = MARGIN + column * letterWidth, y = MARGIN + row * letterHeight;
    addDrawCommand(X51DrawFill, x, y, letterWidth, letterHeight, isCursor ? INK_COLOR : PAPER_COLOR);
    if (letter <= CONSOLE_FIRST_LETTER) return;
    struct X51DrawCommand *command = addDrawCommand(X51DrawTintCoverage, x, y, letterWidth, letterHeight, isCursor ? PAPER_COLOR : INK_COLOR);
    command->sourceShare = (uint32_t)physicalAddress(messageFont) + FONT_HEAD;
    command->sourceBytesPerRow = (uint32_t)letterWidth;
    command->sourceY = (int16_t)((letter - CONSOLE_FIRST_LETTER) * letterHeight);
    command->sourceWidth = (int16_t)letterWidth; command->sourceHeight = (int16_t)letterHeight;
}

void moveConsoleUp(void) {
    struct X51DrawCommand *command = addDrawCommand(X51DrawCopy, 0, MARGIN, pictureWidth, (consoleRows - 1) * letterHeight, 0);
    command->sourceShare = command->destinationShare;
    command->sourceBytesPerRow = command->destinationBytesPerRow;
    command->sourceY = (int16_t)(MARGIN + letterHeight);
    command->sourceWidth = command->destinationWidth; command->sourceHeight = command->destinationHeight;
}

// MARK: - For the board

// The display's size when it is switched on, and how many letters that has room for. The boot ROM
// said what computer this is to the serial console alone: here it is said again.
static void measure(void) {
    letterWidth = (int32_t)fontWord(1); letterHeight = (int32_t)fontWord(2);
    pictureWidth = (int32_t)readBoardRegister(PRISM_BASE, PRISM_WIDTH); pictureHeight = (int32_t)readBoardRegister(PRISM_BASE, PRISM_HEIGHT);
    pictureSizeNumber = readBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER);
    setConsoleSize((pictureWidth - 2 * MARGIN) / letterWidth, (pictureHeight - 2 * MARGIN) / letterHeight);
    char name[96];
    uint32_t megahertz = processorMegahertz(), megabytes = (mainMemorySize() >> 20) + (readBoardRegister(KEYSTONE_BASE, KEYSTONE_MORE_MEMORY_SIZE) >> 20);
    if (ONE_MEMORY) megabytes += readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE) >> 20;
    if (megahertz) formatText(name, sizeof name, "%s, %u MHz, %u MB\n", boardName, (unsigned)megahertz, (unsigned)megabytes);
    else formatText(name, sizeof name, "%s, %u MB\n", boardName, (unsigned)megabytes);
    for (const char *letter = name; *letter; letter++) addToConsole((uint8_t)*letter);
}

void showMessage(uint8_t byte) {
    if (!consoleColumns) measure();
    addToConsole(byte);
    finishDrawing();
}

void prepareMessages(void) {
    if (!consoleColumns) measure();
    if (pictureWidth < 2 * MARGIN + letterWidth || pictureHeight < 2 * MARGIN + letterHeight) return;       // no display, or none to speak of
    picture = allocatePageRow((uint32_t)(ROUND_UP_TO_PAGE((uint32_t)pictureWidth * (uint32_t)pictureHeight * 4) / PAGE_SIZE));
}

void startMessages(void) {
    if (!picture) return;
    addDrawCommand(X51DrawFill, 0, 0, pictureWidth, pictureHeight, PAPER_COLOR);
    showConsole();
    finishDrawing();
    // As showPicture has it, which is for those who end the console's turn.
    writeBoardRegister(PRISM_BASE, PRISM_POINTER_ENABLE, 0);
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 0);
    writeBoardRegister(PRISM_BASE, PRISM_SIZE_NUMBER, pictureSizeNumber);
    writeBoardRegister(PRISM_BASE, PRISM_BYTES_PER_ROW, (uint32_t)pictureWidth * 4);
    writeBoardRegister(PRISM_BASE, PRISM_FRAME_ADDRESS, (uint32_t)physicalAddress(picture));
    writeBoardRegister(PRISM_BASE, PRISM_ENABLE, 1);
}

void stopMessages(void) { leaveConsole(); }
