// The console on the monitor (Console.c), until the desktop is there and when the kernel stops. Few have a
// cable for the serial console, and without this they would see nothing at all.
#include "Peripherals.h"
#include "Console.h"

extern const uint8_t messageFont[];     // Font.S: five words, and then how much of each pixel is ink
#define FONT_HEAD       20u
#define MARGIN          16

static int32_t scale = 1;               // pixels of the glass to one of a letter, each way

static int32_t fontWord(uint32_t index) { return (int32_t)bigEndian(((const uint32_t *)messageFont)[index]); }

void drawConsoleLetter(int32_t column, int32_t row, uint8_t letter, int isCursor) {
    int32_t letterWidth = fontWord(1), letterHeight = fontWord(2), left = MARGIN + column * letterWidth * scale, top = MARGIN + row * letterHeight * scale;
    const uint8_t *ink = messageFont + FONT_HEAD + (letter > CONSOLE_FIRST_LETTER ? letter - CONSOLE_FIRST_LETTER : 0) * (uint32_t)(letterWidth * letterHeight);
    for (int32_t y = 0; y < letterHeight * scale; y++) for (int32_t x = 0; x < letterWidth * scale; x++) {
        uint8_t gray = ink[y / scale * letterWidth + x / scale];
        putGrayOnGlass((uint32_t)(left + x), (uint32_t)(top + y), isCursor ? 255 - gray : gray);
    }
}

void clearConsolePlaces(int32_t column, int32_t row, int32_t endColumn, int32_t endRow) {
    for (; row < endRow; row++) for (int32_t place = column; place < endColumn; place++) drawConsoleLetter(place, row, 0, 0);
}

// The glass is slow to read, and most of what is drawn stays the same: only other letters are drawn anew.
void moveConsoleUp(void) {
    for (int32_t row = 0; row + 1 < consoleRows; row++) for (int32_t column = 0; column < consoleColumns; column++) {
        if (consoleLetters[row][column] != consoleLetters[row + 1][column]) drawConsoleLetter(column, row, consoleLetters[row + 1][column], 0);
    }
}

void showMessage(uint8_t byte) {
    if (!consoleColumns) setConsoleSize(MOST_CONSOLE_COLUMNS, MOST_CONSOLE_ROWS);   // the display is not there yet
    addToConsole(byte);
}

void startMessages(void) {
    uint32_t width, height;
    readGlassSize(&width, &height);
    scale = width >= 2560 ? 2 : 1;
    setConsoleSize(((int32_t)width - 2 * MARGIN) / (fontWord(1) * scale), ((int32_t)height - 2 * MARGIN) / (fontWord(2) * scale));
    clearGlass();
    showConsole();
}

void stopMessages(void) { leaveConsole(); }
