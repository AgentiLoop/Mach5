// The whole terminal as a screen: for programs that draw on it instead of writing lines, and are
// used with keys and the mouse. A program puts text in cells; x51ShowScreen sends what has
// changed since the last time. Works in X51's Terminal and any other that knows xterm's codes.
#ifndef X51_SCREEN_H
#define X51_SCREEN_H
#include <stdint.h>
#include "X51System.h"

// Colours: 0 is the terminal's own.
#define X51_PALETTE(number) (0x01000000u | (uint32_t)(number))      // 0 ... 255, as xterm has them
#define X51_COLOR(rgb) (0x02000000u | (uint32_t)(rgb))              // 0xRRGGBB
enum { X51_MARK_BOLD = 1, X51_MARK_DIM = 2, X51_MARK_UNDERLINED = 4, X51_MARK_REVERSED = 8, X51_MARK_ITALIC = 16, X51_MARK_STRUCK = 32 };
typedef struct { uint32_t ink, paper, marks; } X51ScreenStyle;

enum { X51_SCREEN_MOUSE = 1, X51_SCREEN_SIGNALS = 2 };      // hear of the mouse; control-C is still a signal
// 0, or -X51ErrorNotTerminal: also on the serial console, which has no TERM. The screen is given
// back by x51CloseScreen, or when the program ends.
int x51OpenScreen(unsigned flags);
void x51CloseScreen(void);
int x51ScreenColumns(void);
int x51ScreenRows(void);

void x51FillScreen(int row, int column, int rows, int columns, uint32_t letter, X51ScreenStyle style);
void x51ClearScreen(void);
// One line of UTF-8, cut off after `limit` columns; how many it took.
int x51PutText(int row, int column, int limit, const char *text, X51ScreenStyle style);
void x51PutFrame(int row, int column, int rows, int columns, X51ScreenStyle style);     // with round corners
void x51PlaceCaret(int row, int column);        // row -1: none is seen
void x51ShowScreen(void);
uint32_t x51LetterOnScreen(int row, int column);        // a space where there is none, 0 for the second half of a wide one
void x51ReverseOnScreen(int row, int column, int columns);      // as what is selected looks

enum X51ScreenEventKind { X51EventKey = 1, X51EventMouse, X51EventPaste, X51EventResized, X51EventEnd };
enum X51ScreenKey {         // beyond all letters
    X51KeyEnter = 0x110000, X51KeyTab, X51KeyBackspace, X51KeyEscape, X51KeyUp, X51KeyDown, X51KeyRight, X51KeyLeft,
    X51KeyHome, X51KeyEnd, X51KeyPageUp, X51KeyPageDown, X51KeyInsert, X51KeyDelete, X51KeyF1 = 0x110020   // ... F12
};
enum X51MouseAction { X51MousePress, X51MouseRelease, X51MouseDrag, X51MouseWheelUp, X51MouseWheelDown };
typedef struct {
    enum X51ScreenEventKind kind;
    uint32_t key;               // a letter or an X51ScreenKey; of the mouse: an X51MouseAction
    uint32_t modifiers;         // X51_MODIFIER_...; Shift only where the letter does not tell it
    int row, column, button;    // of the mouse; button 0 is the left one, 1 the middle, 2 the right
    const char *text;           // what was pasted, until the next call
} X51ScreenEvent;
// Waits up to so many milliseconds, -1: for ever. 0 if nothing came, or a signal did.
int x51ReadScreenEvent(X51ScreenEvent *event, int milliseconds);

// UTF-8. What cannot be read counts as U+FFFD.
uint32_t x51ReadLetter(const char **text);              // and goes on to the next; 0 at the end
int x51WriteLetter(uint32_t letter, char bytes[5]);     // how many
int x51LetterWidth(uint32_t letter);                    // in cells: 0, 1 or 2

// Gives a terminal back as it was before a program that ended without doing so.
#define X51_SCREEN_RESET "\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\x1b[?2004l\x1b[?2026l\x1b[?1l\x1b[?1049l\x1b[?25h\x1b[0m"
#endif
