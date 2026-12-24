// Rows of text in several styles: what Markdown, code and changes of files are turned into.
#ifndef X51_AGENT_ROWS_H
#define X51_AGENT_ROWS_H
#include "Agent.h"
#include "X51Screen.h"

typedef struct { size_t length; X51ScreenStyle style; int link; } Span;     // bytes; link: 0, or the number of an address
typedef struct { X51Text text; Span *spans; int spanCount; uint32_t paper; } Row;   // paper: 0, or a colour for all of the row
typedef struct { Row *rows; int count; char **links; int linkCount; } Rows;

Row *addRow(Rows *rows);
void addSpan(Row *row, const char *text, size_t length, X51ScreenStyle style, int link);
void addWords(Row *row, const char *text, X51ScreenStyle style);
void addPart(Row *row, const Row *from, size_t start, size_t end);         // of its text
int addLink(Rows *rows, const char *address, size_t length);                // its number
void freeRow(Row *row);
void freeRows(Rows *rows);
int widthOf(const char *text, size_t length);                               // in cells
size_t fitWidth(const char *text, size_t length, int width);                // how many bytes go in; at least one letter
void addRowsOf(Rows *rows, const Row *row, int width, const char *indent);  // cut to the width, later pieces after the indent

void addMarkdown(Rows *rows, const char *text, int width);                  // Markdown.c
// Highlight.c. The language is as after ``` or the ending of a file. 0: it is not known, and nothing was added.
int addCode(Rows *rows, const char *code, const char *language);
// Undo.c: the lines that are not the same, with some around them. `old` is NULL for a new file, `limit` the most lines shown.
typedef struct { int added, removed; } Difference;
typedef struct { const char *text; int length; } FileLine;
FileLine *readLines(const char *text, int *count, int withEnds);                // withEnds: each has its \n in it, which the last one may lack
int isSameLine(const FileLine *left, const FileLine *right);
typedef struct { char sign; int number; FileLine line; } Step;                  // from the old file to the new one; number: in the one it is from
// All from the first change to the last, and up to `around` lines before and after. The caller frees them.
Step *findSteps(const FileLine *old, int oldCount, const FileLine *new, int newCount, int around, int *stepCount, Difference *difference);
Difference addDifference(Rows *rows, const char *path, const char *old, const char *new, int limit, int hasHeader);
#endif
