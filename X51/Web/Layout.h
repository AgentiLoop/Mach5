// What the two halves of the layout share: Layout.c has pages, blocks and lines, Boxes.c tables,
// flexible boxes and grids.
#ifndef LAYOUT_H
#define LAYOUT_H

#include "Web.h"

#define ENDLESS 1e6             // room for a line that is not to be broken

// The size of a block, with borders, that whoever lays it out has decided; negative: not decided.
typedef struct { double width, height; int isAlone; } Given;    // isAlone: no margins or floats of others reach it

// The lines of a block with nothing but text in it, before they get their place. They are the same again
// as long as nothing in the block is another and it has the same room.
typedef struct { Node *node; const char *text; double x, width, lead; int length; uint8_t kind, isCutLeft, isCutRight; } LaidWord;
typedef struct { int count; double used, above, below; } LaidLine;
typedef struct LaidLines { double width, room, indent; int count; LaidLine *lines; LaidWord *words; } LaidLines;

typedef struct {
    Document *document;
    double width, height;       // of the window
    Item *items;
    int count, isMeasuring, pendingCount, refitDepth;
    int isMost;                 // it is measured how wide things would like to be, not how wide they must be
    int isFixed;                // for the items that follow
    Given given;                // for the next block
    // The number or dot of a list's item, until its first line is there.
    struct { const char *text; const Style *style; double right; Node *node; } marker;
    LaidLine *lines;            // that are being made, of all the blocks around
    LaidWord *words;
    int lineCount, wordCount;
    unsigned doubts;            // counts what a block's lines or widths can depend on besides what is in it
} Layout;
extern Layout layout;

// Going down a page. Margins that meet are one; whether they do is only known at the next thing
// that is really there, and that is also when it is known where the blocks around it begin.
typedef struct Start { double top; int isKnown; struct Start *outer; } Start;
typedef struct { double left, right, top, bottom; int isRight; } Float;
typedef struct { Float *list; int count; } Floats;
typedef struct { double y, most, least; Start *starts; Floats floats; } Flow;

typedef struct {
    int start;                  // its first item
    double left, room;          // beside floats
    double used;                // how far it is filled
    int hasContent, mayBreak;
    int breakItem;              // it can end before this item; -1: nowhere
    double breakUsed, breakNext;    // how far it is filled then, and where the rest begins
    double space;               // seen, but not there until something follows
#define OPEN_LIMIT 32
    int open[OPEN_LIMIT], openCount;    // items of the elements the end of the line is in
} Line;

typedef struct {                // a block with what is in it
    Flow *flow;
    double x, width;
    double height;              // that it has at least; negative: not known
    const Style *style;
    Line line;
    double needed;              // the width of what is in it; only while measuring
    double indent;              // of its first line
    double less;                // so much of the room for a line is left empty, for lines of the same length
} Container;

// Layout.c
Item *addItem(enum ItemKind kind, Node *node);
void moveItems(int from, int to, double right, double down);
Node *firstWithin(Node *node);          // with what is generated
Node *nextBeside(Node *node);
int isPlaced(const Style *style);       // absolutely: it is not among the others
int isGone(const Node *node);           // nothing is to be seen of it
int isEmptyText(const Node *node);
int isPictured(Node *node);             // it is a picture, whatever is written in it
Node *wrapperOf(Node *text);            // a block of its own around a text
double edgesOf(const Style *style, int first, int second, double room); // borders and padding of two sides
double marginsOf(const Style *style, int first, int second, double room);
double limited(double value, Length least, Length most, double room, double inside);  // inside: borders and padding that do not count
// How narrow and wide a block must and would like to be, margins and all. `room` is what
// percentages are of; negative: not known.
void widthsOf(Node *node, double room, double *least, double *most);
double fittingWidth(Node *node, double room);   // as wide as it likes, if there is room
void addPlaceholder(Node *node, double x, double y);    // for something absolutely placed, where it would have been
// The width a block needs, margins and all; only while measuring.
double layOutBlock(Flow *flow, Node *node, double x, double available);
double layOutAlone(Node *node, double x, double y, double available, Given given);     // its height, margins and all

// Boxes.c. Each lays out what is in the container, below flow->y.
int holdsTable(Node *node);
void layOutTable(Container *container, Node *node);
void layOutFlex(Container *container, Node *node);
void layOutGrid(Container *container, Node *node);

#endif
