// The console on the display: Console.c knows what is on it, and Messages.c in the board's folder draws it.
#ifndef X51_CONSOLE_H
#define X51_CONSOLE_H

#include <stdint.h>

#define MOST_CONSOLE_COLUMNS        200
#define MOST_CONSOLE_ROWS           80
#define CONSOLE_FIRST_LETTER        32u     // of those the font has
#define CONSOLE_LETTER_COUNT        95u

extern uint8_t consoleLetters[MOST_CONSOLE_ROWS][MOST_CONSOLE_COLUMNS];     // 0: nothing
extern int32_t consoleColumns, consoleRows;
extern int consoleIsShown;                  // the functions of the board's are only called then

void setConsoleSize(int32_t columns, int32_t rows);     // before anything else, and when it is another
void addToConsole(uint8_t byte);
void showConsole(void);                     // on an empty display, with what was said before; the keyboard types at it
void leaveConsole(void);                    // another picture is on the display

// The board's. The cursor is the letter under it with ink and paper changed over.
void drawConsoleLetter(int32_t column, int32_t row, uint8_t letter, int isCursor);
void clearConsolePlaces(int32_t column, int32_t row, int32_t endColumn, int32_t endRow);
void moveConsoleUp(void);                   // by a row; the letters follow after it, and the last row is cleared

#endif
