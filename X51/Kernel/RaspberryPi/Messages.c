// What is said on the serial console, on the monitor too: until the desktop is there, and when the
// kernel stops. Few have a cable for the console, and without this they would see nothing at all.
#include "Peripherals.h"

extern const uint8_t messageFont[];     // Font.S: five words, and then how much of each pixel is ink
#define FONT_HEAD       20u
#define FIRST_LETTER    32u
#define LETTER_COUNT    95u
#define MARGIN          16u
#define KEPT_BYTES      2048u           // what was said last, for when there is a place to show it

static uint8_t kept[KEPT_BYTES];
static uint32_t keptCount;              // of all that was ever said
static uint32_t column, row;
static int isShowing;

static uint32_t fontWord(uint32_t index) { return bigEndian(((const uint32_t *)messageFont)[index]); }

static void show(uint8_t byte) {
    uint32_t width, height, scale, letterWidth = fontWord(1), letterHeight = fontWord(2);
    readGlassSize(&width, &height);
    scale = width >= 2560 ? 2 : 1;
    uint32_t columns = (width - 2 * MARGIN) / (letterWidth * scale), rows = (height - 2 * MARGIN) / (letterHeight * scale);
    if (byte == '\n') { column = 0; row++; return; }
    if (byte == '\r') { column = 0; return; }
    if (byte == '\b') { if (column) column--; return; }
    if (byte < FIRST_LETTER || byte >= FIRST_LETTER + LETTER_COUNT) return;
    if (column >= columns) { column = 0; row++; }
    if (row >= rows) { clearGlass(); row = 0; }     // a new page
    const uint8_t *ink = messageFont + FONT_HEAD + (byte - FIRST_LETTER) * letterWidth * letterHeight;
    for (uint32_t y = 0; y < letterHeight * scale; y++) {
        for (uint32_t x = 0; x < letterWidth * scale; x++) {
            putGrayOnGlass(MARGIN + column * letterWidth * scale + x, MARGIN + row * letterHeight * scale + y, ink[y / scale * letterWidth + x / scale]);
        }
    }
    column++;
}

void showMessage(uint8_t byte) {
    kept[keptCount++ % KEPT_BYTES] = byte;
    if (isShowing) show(byte);
}

void startMessages(void) {
    clearGlass();
    column = row = 0;
    isShowing = 1;
    for (uint32_t index = keptCount > KEPT_BYTES ? keptCount - KEPT_BYTES : 0; index < keptCount; index++) show(kept[index % KEPT_BYTES]);
}

void stopMessages(void) { isShowing = 0; }
