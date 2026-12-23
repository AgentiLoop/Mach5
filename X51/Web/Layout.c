// Layout: from the document and its styles to the things that are drawn, each at its place.
//
// Blocks go below each other and lines are filled from the left. What is in a block is laid out
// before the block's own height is known; its background is put in front of that and gets its
// size afterwards.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define ENDLESS 1e6             // room for a line that is not to be broken
#define OPEN_LIMIT 32

static struct {
    Document *document;
    Item *items;
    int count, isMeasuring;
    // The number or dot of a list's item, until its first line is there.
    struct { const char *text; const Style *style; double right; Node *node; } marker;
} page;

// Going down a page. Margins that meet are one; whether they do is only known at the next thing
// that is really there, and that is also when it is known where the blocks around it begin.
typedef struct Start { double top; int isKnown; struct Start *outer; } Start;
typedef struct { double y, most, least; Start *starts; } Flow;

static void addMargin(Flow *flow, double margin) {
    if (margin > flow->most) flow->most = margin;
    if (margin < flow->least) flow->least = margin;
}

static void settle(Flow *flow) {
    flow->y += flow->most + flow->least;
    flow->most = flow->least = 0;
    for (Start *start = flow->starts; start && !start->isKnown; start = start->outer) { start->top = flow->y; start->isKnown = 1; }
}

typedef struct {
    int start;                  // its first item
    double used;                // how far it is filled
    int hasContent, mayBreak;
    int breakItem;              // it can end before this item; -1: nowhere
    double breakUsed, breakNext;    // how far it is filled then, and where the rest begins
    double space;               // seen, but not there until something follows
    int open[OPEN_LIMIT], openCount;    // items of the elements the end of the line is in
} Line;

typedef struct {                // a block with what is in it
    Flow *flow;
    double x, width;
    const Style *style;
    Line line;
    double needed;              // the width of what is in it
    double indent;              // of its first line
} Container;

static void layOutChildren(Container *container, Node *parent);
static double layOutBlock(Flow *flow, Node *node, double x, double available);

static Item *addItem(enum ItemKind kind, Node *node) {
    page.items = growList(page.items, page.count, sizeof *page.items);
    Item *item = &page.items[page.count++];
    memset(item, 0, sizeof *item);
    item->kind = kind;
    item->node = node;
    item->style = node->style;
    item->span = 0;
    return item;
}

static double edgeWidth(const Style *style, int side) { return style->borders[side].isShown ? style->borders[side].width : 0; }
static double edgeAndPadding(const Style *style, int side, double room) { return edgeWidth(style, side) + pixelsOf(style->padding[side], room); }

static double lineHeightOf(const Style *style) {
    if (style->lineHeight.isAuto) return ascentOf(&style->font) + descentOf(&style->font);
    return style->lineHeight.pixels + style->lineHeight.percent * style->font.size / 100;
}

// MARK: - Lines

static void startLine(Container *container) {
    Line *line = &container->line;
    line->start = page.count;
    line->used = container->indent;
    line->hasContent = line->mayBreak = 0;
    line->breakItem = -1;
    line->space = 0;
    container->indent = 0;
}

// How far above and below the baseline of a line something in it reaches.
static void reachOf(const Style *style, double *above, double *below) {
    double ascent = ascentOf(&style->font), descent = descentOf(&style->font), more = (lineHeightOf(style) - ascent - descent) / 2;
    *above = ascent + more;
    *below = descent + more;
}

static double riseOf(const Style *style, const Style *around) { // of small letters above or below the others
    return style->verticalAlign == VerticalSuper ? around->font.size * 0.33 : style->verticalAlign == VerticalSub ? -around->font.size * 0.18 : 0;
}

static double riseOfNode(const Node *node, const Style *line) {
    double rise = 0;
    for (; node && node->style != line; node = node->parent) if (node->kind == NodeElement && node->style->display == DisplayInline && node->parent) rise += riseOf(node->style, node->parent->style);
    return rise;
}

static void moveItems(int from, int to, double right, double down) {
    for (int index = from; index < to; index++) { page.items[index].x += right; page.items[index].y += down; }
}

// The baseline of what an atom stands for: that of its last text, or its lower end.
static double baselineOf(int atom) {
    const Item *item = &page.items[atom];
    for (int index = atom + item->span; index > atom; index--) if (page.items[index].kind == ItemText) return page.items[index].y - item->y;
    return item->height;
}

static void placeMarker(double baseline) {
    if (!page.marker.text) return;
    Item *item = addItem(ItemText, page.marker.node);
    item->style = page.marker.style;
    item->text = page.marker.text;
    item->length = (int)strlen(item->text);
    item->width = widthOfText(&item->style->font, 0, item->text, item->length);
    item->x = page.marker.right - item->width;
    item->y = baseline;
    page.marker.text = NULL;
}

// Gives the line its height, even an empty one, and everything in it its place.
static void finishLine(Container *container) {
    Line *line = &container->line;
    double above, below;
    settle(container->flow);
    reachOf(container->style, &above, &below);
    for (int index = line->start; index < page.count; index++) {
        Item *item = &page.items[index];
        double itemAbove, itemBelow, rise = riseOfNode(item->node, container->style);
        if (item->kind == ItemText) { reachOf(item->style, &itemAbove, &itemBelow); itemAbove += rise; itemBelow -= rise; }
        else if (item->kind == ItemAtom) {
            const Style *style = item->style;
            itemAbove = baselineOf(index);
            if (style->verticalAlign == VerticalMiddle) itemAbove = item->height / 2 + container->style->font.size * 0.25;
            else if (style->verticalAlign == VerticalTop) itemAbove = above > item->height ? above : item->height;
            itemBelow = item->height - itemAbove;
            index += item->span;
        } else continue;
        if (itemAbove > above) above = itemAbove;
        if (itemBelow > below) below = itemBelow;
    }
    double room = container->width - line->used, left = container->x, baseline = container->flow->y + above;
    if (room > 0 && container->width < ENDLESS / 2) left += container->style->textAlign == AlignCenter ? room / 2 : container->style->textAlign == AlignRight ? room : 0;
    if (line->used > container->needed) container->needed = line->used;
    for (int index = line->start; index < page.count; index++) {
        Item *item = &page.items[index];
        double rise = riseOfNode(item->node, container->style);
        if (item->kind == ItemAtom) {
            const Style *style = item->style;
            double top = baseline - baselineOf(index);
            if (style->verticalAlign == VerticalMiddle) top = baseline - item->height / 2 - container->style->font.size * 0.25;
            else if (style->verticalAlign == VerticalTop) top = container->flow->y;
            else if (style->verticalAlign == VerticalBottom) top = container->flow->y + above + below - item->height;
            int last = index + item->span;
            moveItems(index, last + 1, left, top - item->y);
            index = last;
            continue;
        }
        item->x += left;
        if (item->kind == ItemText) { item->y = baseline - rise; continue; }
        const Style *style = item->style;
        double ascent = ascentOf(&style->font) + edgeAndPadding(style, SideTop, container->width);
        item->y = baseline - rise - ascent;
        item->height = ascent + descentOf(&style->font) + edgeAndPadding(style, SideBottom, container->width);
    }
    placeMarker(baseline);
    container->flow->y += above + below;
}

static int isOpenIn(const Line *line, int index) {
    for (int open = 0; open < line->openCount; open++) if (line->open[open] == index) return open;
    return -1;
}

// Ends the line at its last break and begins the next with what came after that. The parts of
// elements that go on are cut there.
static void wrapLine(Container *container) {
    Line *line = &container->line;
    int breakItem = line->breakItem, tailCount = page.count - breakItem, tailStart = 0, wasOpen[OPEN_LIMIT], openCount = line->openCount;
    double next = line->breakNext, used = line->used;
    Item *tail = NULL;
    for (int index = line->start; index < breakItem; index++) {
        Item *item = &page.items[index];
        int open = isOpenIn(line, index);
        if (item->kind == ItemAtom) { index += item->span; continue; }
        if (item->kind != ItemInline || (open < 0 && item->x + item->width <= line->breakUsed)) continue;
        tail = growList(tail, tailStart, sizeof *tail);
        tail[tailStart] = *item;
        tail[tailStart].x = next;
        tail[tailStart].width = item->x + item->width - next;     // if it has ended
        tail[tailStart].isCutLeft = 1;
        item->isCutRight = 1;
        item->width = line->breakUsed - item->x;
        if (open >= 0) wasOpen[open] = tailStart;
        tailStart++;
    }
    for (int index = 0; index < tailCount; index++) {
        int open = isOpenIn(line, breakItem + index);
        if (open >= 0) wasOpen[open] = tailStart + index;
        tail = growList(tail, tailStart + index, sizeof *tail);
        tail[tailStart + index] = page.items[breakItem + index];
    }
    page.count = breakItem;
    line->used = line->breakUsed;
    finishLine(container);
    startLine(container);
    for (int index = 0; index < tailStart + tailCount; index++) {
        page.items = growList(page.items, page.count, sizeof *page.items);
        page.items[page.count] = tail[index];
        page.items[page.count++].x -= next;
    }
    line->openCount = openCount;
    for (int open = 0; open < openCount; open++) line->open[open] = line->start + wasOpen[open];
    line->used = used - next;
    line->hasContent = tailCount > 0;
    free(tail);
}

// Ends the line here, whatever is in it.
static void endLine(Container *container) {
    Line *line = &container->line;
    line->breakItem = page.count;
    line->breakUsed = line->breakNext = line->used;
    wrapLine(container);
}

// Before something is put into the line: the space it was waiting for, and a place to break.
// The space's width.
static double takeSpace(Container *container, const Style *style, int breaksHere) {
    Line *line = &container->line;
    double space = line->hasContent ? line->space : 0;
    if (line->hasContent && (line->mayBreak || breaksHere) && style->whiteSpace != SpaceNoWrap && style->whiteSpace != SpacePre) {
        line->breakItem = page.count;
        line->breakUsed = line->used;
        line->breakNext = line->used + space;
    }
    line->used += space;
    line->space = 0;
    line->mayBreak = 0;
    return space;
}

static void breakIfFull(Container *container) {
    Line *line = &container->line;
    if (line->used > container->width + 0.01 && line->breakItem >= 0) wrapLine(container);
}

static void addWord(Container *container, Node *node, const char *text, int length) {
    const Style *style = node->style;
    double lead = takeSpace(container, style, 0), width = widthOfText(&style->font, style->letterSpacing, text, length);
    Line *line = &container->line;
    Item *item = addItem(ItemText, node);
    item->text = text;
    item->length = length;
    item->x = line->used;
    item->width = width;
    item->lead = lead;
    line->used += width;
    line->hasContent = 1;
    breakIfFull(container);
}

static const char *inCase(const char *text, enum TextCase textCase) {
    size_t length = strlen(text);
    char *changed = copyToPool(&page.document->stylePool, text, length);
    for (size_t index = 0; index < length; index++) {
        unsigned char character = (unsigned char)text[index];
        int isFirst = index == 0 || isBlank(text[index - 1]);
        if (textCase == CaseLower) changed[index] = (char)tolower(character);
        else if (textCase == CaseUpper || isFirst) {
            changed[index] = (char)toupper(character);
            // The letters with marks of Latin 1 are two bytes: C3, then A0 to BE for the small ones.
            if (character == 0xC3 && (unsigned char)text[index + 1] >= 0xA0 && (unsigned char)text[index + 1] != 0xB7 && (unsigned char)text[index + 1] != 0xBF) { changed[index + 1] = (char)(text[index + 1] - 0x20); index++; }
        }
    }
    return changed;
}

static void addText(Container *container, Node *node) {
    const Style *style = node->style;
    const char *text = style->textCase == CaseAsIs ? node->text : inCase(node->text, style->textCase);
    int keepsSpaces = style->whiteSpace == SpacePre || style->whiteSpace == SpacePreWrap, keepsLines = keepsSpaces || style->whiteSpace == SpacePreLine;
    double space = advanceOf(&style->font, ' ') + style->letterSpacing;
    while (*text) {
        if (*text == '\n' && keepsLines) { endLine(container); text++; continue; }
        if (isBlank(*text) && !keepsSpaces) {
            if (container->line.hasContent && container->line.space == 0) container->line.space = space;
            container->line.mayBreak = 1;
            text++;
            continue;
        }
        const char *from = text;
        if (style->whiteSpace == SpacePre) while (*text && *text != '\n') text++;
        else {
            while (*text && !isBlank(*text)) {
                // A long word can be broken after these.
                int isJoint = (*text == '-' || *text == '/' || *text == '?') && text > from && isalpha((unsigned char)text[1]);
                text++;
                if (isJoint) break;
            }
            if (keepsSpaces) while (*text == ' ' || *text == '\t') text++;
        }
        addWord(container, node, from, (int)(text - from));
        if (*text && style->whiteSpace != SpacePre) container->line.mayBreak = 1;
        if (*text == '\r') text++;
    }
}

// MARK: - Things in a line

static int hasLook(const Style *style) {
    for (int side = 0; side < 4; side++) if (edgeWidth(style, side) > 0) return 1;
    return style->background >> 24 != 0;
}

static void addInline(Container *container, Node *node) {
    const Style *style = node->style;
    double left = pixelsOf(style->margin[SideLeft], container->width), before = edgeAndPadding(style, SideLeft, container->width), after = edgeAndPadding(style, SideRight, container->width), right = pixelsOf(style->margin[SideRight], container->width);
    Line *line = &container->line;
    int isBox = hasLook(style) && line->openCount < OPEN_LIMIT, open = line->openCount;
    if (isBox || left + before != 0) takeSpace(container, node->parent->style, 0);
    line->used += left;
    if (isBox) {
        Item *item = addItem(ItemInline, node);
        item->x = line->used;
        line->open[line->openCount++] = page.count - 1;
    }
    line->used += before;
    layOutChildren(container, node);
    line->used += after;
    if (isBox) {
        Item *item = &page.items[line->open[open]];
        item->width = line->used - item->x;
        line->openCount = open;
    }
    line->used += right;
    if (after + right > 0) breakIfFull(container);
}

// How narrow and how wide a block of its own would be: everything in it broken wherever it can be, and nowhere.
static void measure(Node *node) {
    if (node->isMeasured) return;
    int count = page.count;
    double widths[2];
    page.isMeasuring++;
    for (int isMost = 0; isMost < 2; isMost++) {
        Flow flow = { 0 };
        Style style = *node->style, *own = node->style;
        // Its own width is another matter.
        style.width = style.leastWidth = style.mostWidth = (Length){ 0, 0, 1 };
        for (int side = 0; side < 4; side++) if (style.margin[side].isAuto) style.margin[side] = (Length){ 0, 0, 0 };
        node->style = &style;
        for (Node *child = node->first; child; child = child->next) if (child->kind == NodeText) child->style = &style;
        widths[isMost] = layOutBlock(&flow, node, 0, isMost ? ENDLESS : 1);
        node->style = own;
        for (Node *child = node->first; child; child = child->next) if (child->kind == NodeText) child->style = own;
        page.count = count;
    }
    page.isMeasuring--;
    node->isMeasured = 1;
    node->least = widths[0];
    node->most = widths[1];
}

static void addAtom(Container *container, Node *node) {
    const Style *style = node->style;
    double margins = pixelsOf(style->margin[SideLeft], container->width) + pixelsOf(style->margin[SideRight], container->width), room = container->width, width = room;
    if (style->width.isAuto) {
        double most;
        const char *marker = page.marker.text;
        page.marker.text = NULL;
        measure(node);
        page.marker.text = marker;
        most = node->most;
        width = most < room ? most : node->least > room ? node->least : room;
    }
    takeSpace(container, node->parent->style, 1);
    // It is laid out as a page of its own and then moved to its place in the line.
    const char *marker = page.marker.text;
    int atom = page.count;
    Flow flow = { 0 };
    page.marker.text = NULL;
    addItem(ItemAtom, node);
    // To know how wide it is it need not be laid out again: that would double with every one inside another.
    double needed = page.isMeasuring && style->width.isAuto ? width : layOutBlock(&flow, node, 0, width);
    settle(&flow);
    page.marker.text = marker;
    Item *item = &page.items[atom];
    Line *line = &container->line;
    item->span = page.count - atom - 1;
    item->width = style->width.isAuto ? width : needed;
    if (item->width < margins) item->width = margins;
    item->height = flow.y;
    moveItems(atom, page.count, line->used, 0);
    line->used += item->width;
    line->hasContent = 1;
    breakIfFull(container);
    line->mayBreak = 1;
}

// What pages take out of sight, though not out of the document.
static int isOutOfSight(const Style *style) {
    if (style->hidesOverflow && ((!style->height.isAuto && style->height.pixels <= 1 && style->height.percent == 0) || (!style->mostHeight.isAuto && style->mostHeight.pixels <= 1 && style->mostHeight.percent == 0))) return 1;
    if (style->position != PositionAbsolute && style->position != PositionFixed) return 0;
    for (int side = 0; side < 4; side++) if (!style->offsets[side].isAuto && (style->offsets[side].pixels <= -500 || style->offsets[side].percent <= -100)) return 1;
    return style->opacity == 0 || style->isHidden;
}

static void layOutChildren(Container *container, Node *parent) {
    for (Node *node = parent->first; node; node = node->next) {
        const Style *style = node->style;
        node->top = container->flow->y + container->flow->most + container->flow->least;
        if (node->kind == NodeText) { addText(container, node); continue; }
        if (style->display == DisplayNone || isOutOfSight(style)) continue;
        if (strcmp(node->name, "br") == 0) { endLine(container); continue; }
        if (strcmp(node->name, "wbr") == 0) { container->line.mayBreak = 1; continue; }
        if (style->display == DisplayContents) layOutChildren(container, node);
        else if (style->display == DisplayInline) addInline(container, node);
        else if (style->display == DisplayInlineBlock) addAtom(container, node);
        else {
            // A block may be inside elements of a line, which end before it and go on after it.
            Line *line = &container->line;
            Node *around[OPEN_LIMIT];
            int openCount = line->openCount;
            for (int open = 0; open < openCount; open++) around[open] = page.items[line->open[open]].node;
            if (line->hasContent) endLine(container);
            page.count = line->start;
            line->openCount = 0;
            double needed = layOutBlock(container->flow, node, container->x, container->width);
            if (needed > container->needed) container->needed = needed;
            startLine(container);
            for (; line->openCount < openCount; line->openCount++) {
                addItem(ItemInline, around[line->openCount])->isCutLeft = 1;
                line->open[line->openCount] = page.count - 1;
            }
        }
    }
}

// MARK: - Blocks

static double limited(double value, Length least, Length most, double room, double inside) { // inside: borders and padding that do not count
    if (!most.isAuto && value > pixelsOf(most, room) + inside) value = pixelsOf(most, room) + inside;
    if (!least.isAuto && value < pixelsOf(least, room) + inside) value = pixelsOf(least, room) + inside;
    return value;
}

static void writeRoman(int number, char *text) {
    static const struct { int value; const char *letters; } parts[] = { { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" }, { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } };
    *text = 0;
    for (int index = 0; index < 13; index++) for (; number >= parts[index].value; number -= parts[index].value) strcat(text, parts[index].letters);
}

static void prepareMarker(Node *node, double left) {
    char text[40];
    enum ListStyle kind = node->style->listStyle;
    if (kind == ListNone) return;
    if (kind <= ListSquare) strcpy(text, kind == ListDisc ? "\xE2\x80\xA2" : kind == ListCircle ? "\xE2\x97\x8B" : "\xE2\x96\xA0");
    else {
        const char *start = node->parent ? attributeOf(node->parent, "start") : NULL, *own = NULL;
        int number = 0;
        for (const Node *item = node; item && !own; item = item->previous) if (strcmp(item->name, "li") == 0) { own = attributeOf(item, "value"); number++; }
        number += own ? atoi(own) - 1 : start ? atoi(start) - 1 : 0;
        int isLetters = kind == ListLowerLetters || kind == ListUpperLetters, isRoman = kind == ListLowerRoman || kind == ListUpperRoman;
        if (isLetters && number >= 1 && number <= 26) snprintf(text, sizeof text, "%c", 'a' + number - 1);
        else if (isRoman && number >= 1 && number < 4000) writeRoman(number, text);
        else snprintf(text, sizeof text, "%d", number);
        if (kind == ListUpperLetters || kind == ListUpperRoman) for (char *letter = text; *letter; letter++) *letter = (char)toupper((unsigned char)*letter);
        strcat(text, ".");
    }
    Style *style = node->style;
    if (kind == ListCircle || kind == ListSquare) { // these two are too large as letters
        Style *small = takeFromPool(&page.document->stylePool, sizeof *small);
        *small = *style;
        small->font.size *= 0.55;
        style = small;
    }
    page.marker.text = copyToPool(&page.document->stylePool, text, strlen(text));
    page.marker.style = style;
    page.marker.node = node;
    page.marker.right = left - node->style->font.size * 0.5;
}

// Lays a block out below what is there. The width it needs, margins and all.
static double layOutBlock(Flow *flow, Node *node, double x, double available) {
    const Style *style = node->style;
    double left = edgeAndPadding(style, SideLeft, available), right = edgeAndPadding(style, SideRight, available), top = edgeAndPadding(style, SideTop, available), bottom = edgeAndPadding(style, SideBottom, available);
    double marginLeft = pixelsOf(style->margin[SideLeft], available), marginRight = pixelsOf(style->margin[SideRight], available);
    double inside = style->isBorderBox ? 0 : left + right, width = style->width.isAuto ? available - marginLeft - marginRight : pixelsOf(style->width, available) + inside;
    width = limited(width, style->leastWidth, style->mostWidth, available, inside);
    if (width < left + right) width = left + right;
    double over = available - width - marginLeft - marginRight;
    if (over > 0 && available < ENDLESS / 2) { // what is left goes to margins that take it
        int leftTakes = style->margin[SideLeft].isAuto, rightTakes = style->margin[SideRight].isAuto;
        if (leftTakes) marginLeft += rightTakes ? over / 2 : over;
        else if (!rightTakes && node->parent && attributeOf(node->parent, "align") && node->parent->style->textAlign == AlignCenter) marginLeft += over / 2;
    }
    x += marginLeft;
    // Something of its own keeps the margins inside from those outside.
    int isApart = style->hidesOverflow || style->display == DisplayInlineBlock, box = -1;
    addMargin(flow, pixelsOf(style->margin[SideTop], available));
    Start start = { 0, 0, flow->starts };
    flow->starts = &start;
    if (top > 0 || isApart) settle(flow);
    if (hasLook(style)) {
        Item *item = addItem(ItemBox, node);
        box = page.count - 1;
        item->x = x;
        item->width = width;
    }
    flow->y += top;
    if (style->display == DisplayListItem) prepareMarker(node, x + left);
    Container container = { .flow = flow, .x = x + left, .width = width - left - right, .style = style, .indent = pixelsOf(style->textIndent, width) };
    startLine(&container);
    layOutChildren(&container, node);
    if (container.line.hasContent) finishLine(&container); else page.count = container.line.start;
    if (style->display == DisplayListItem && page.marker.text && page.marker.node == node) { startLine(&container); finishLine(&container); } // nothing in it but the dot
    if (bottom > 0 || isApart) settle(flow);
    if (!style->height.isAuto || !style->leastHeight.isAuto) {
        // Percentages are of a height that is seldom known. What does not fit makes the block higher.
        double insideHeight = style->isBorderBox ? 0 : top + bottom, wanted = !style->height.isAuto && style->height.percent == 0 ? style->height.pixels + insideHeight : 0;
        if (!style->leastHeight.isAuto && style->leastHeight.percent == 0 && style->leastHeight.pixels + insideHeight > wanted) wanted = style->leastHeight.pixels + insideHeight;
        if (wanted > 0) {
            settle(flow);
            if (flow->y + bottom < start.top + wanted) flow->y = start.top + wanted - bottom;
        }
    }
    flow->y += bottom;
    if (!start.isKnown) start.top = flow->y;
    flow->starts = start.outer;
    if (box >= 0) { page.items[box].y = start.top; page.items[box].height = flow->y - start.top; }
    node->top = start.isKnown ? start.top : flow->y + flow->most + flow->least;
    addMargin(flow, pixelsOf(style->margin[SideBottom], available));
    double needed = container.needed + left + right;
    if (!style->width.isAuto && style->width.percent == 0) needed = width;
    return limited(needed, style->leastWidth.percent == 0 ? style->leastWidth : (Length){ 0, 0, 1 }, style->mostWidth.percent == 0 ? style->mostWidth : (Length){ 0, 0, 1 }, available, inside)
        + pixelsOf(style->margin[SideLeft], 0) + pixelsOf(style->margin[SideRight], 0);
}

// MARK: - The page

void layOutDocument(Document *document, double width, Page *result) {
    Flow flow = { 0 };
    memset(&page, 0, sizeof page);
    page.document = document;
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) node->isMeasured = 0;
    // The background of the page is that of its root, or else its body's.
    Node *look = document->root->style->background >> 24 ? document->root : document->body;
    uint32_t background = look->style->background;
    look->style->background = 0;
    if (document->root->style->display != DisplayNone) layOutBlock(&flow, document->root, 0, width);
    look->style->background = background;
    settle(&flow);
    freePage(result);
    *result = (Page){ page.items, page.count, width, flow.y, background };
    for (int index = 0; index < page.count; index++) {
        const Item *item = &page.items[index];
        double bottom = item->y + (item->kind == ItemText ? descentOf(&item->style->font) : item->height), right = item->x + item->width;
        if (item->style->isHidden) continue;
        if (bottom > result->height) result->height = bottom;
        if (right > result->width) result->width = right;
    }
}

void freePage(Page *result) { free(result->items); memset(result, 0, sizeof *result); }

Node *nodeAt(const Page *shown, double x, double y) {
    for (int index = shown->count - 1; index >= 0; index--) {
        const Item *item = &shown->items[index];
        double top = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y, height = item->kind == ItemText ? ascentOf(&item->style->font) + descentOf(&item->style->font) : item->height;
        if (item->kind == ItemAtom || item->style->isHidden) continue;
        if (x >= item->x - item->lead && x < item->x + item->width && y >= top && y < top + height) return item->node;
    }
    return NULL;
}
