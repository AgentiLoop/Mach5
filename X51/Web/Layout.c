// Layout: from the document and its styles to the things that are drawn, each at its place.
//
// Blocks go below each other and lines are filled from the left. What is in a block is laid out
// before the block's own height is known; its background is put in front of that and gets its
// size afterwards.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Layout.h"

Layout layout;

static void addMargin(Flow *flow, double margin) {
    if (margin > flow->most) flow->most = margin;
    if (margin < flow->least) flow->least = margin;
}

static void settle(Flow *flow) {
    flow->y += flow->most + flow->least;
    flow->most = flow->least = 0;
    for (Start *start = flow->starts; start && !start->isKnown; start = start->outer) { start->top = flow->y; start->isKnown = 1; }
}

static double placeOf(const Flow *flow) { return flow->y + flow->most + flow->least; }

static void layOutChildren(Container *container, Node *parent);

void findBackdrops(Document *document, Node *node) {
    Backdrops *const both[] = { &node->style->backdrop, &node->style->mask };
    for (int kind = 0; kind < 2; kind++) for (int index = 0; index < both[kind]->count; index++) {
        Backdrop *layer = &both[kind]->list[index];
        layer->image = layer->picture ? imageAt(document, layer->base, layer->picture) : NULL;
    }
}

Item *addItem(enum ItemKind kind, Node *node) {
    layout.items = growList(layout.items, layout.count, sizeof *layout.items);
    Item *item = &layout.items[layout.count++];
    memset(item, 0, sizeof *item);
    item->kind = kind;
    item->node = node;
    item->style = node->style;
    item->isFixed = layout.isFixed;
    if ((kind == ItemBox || kind == ItemInline) && !layout.isMeasuring) {
        findBackdrops(layout.document, node);
    }
    return item;
}

void moveItems(int from, int to, double right, double down) {
    for (int index = from; index < to; index++) { layout.items[index].x += right; layout.items[index].y += down; }
}

// MARK: - The document as it is laid out

static Node *generatedIn(const Node *node, int which) { return node->generated[which] && node->generated[which]->style ? node->generated[which] : NULL; }

Node *firstWithin(Node *node) {
    Node *before = generatedIn(node, 0);
    return before ? before : node->first ? node->first : generatedIn(node, 1);
}

Node *nextBeside(Node *node) {
    const Node *parent = node->parent;
    if (node == parent->generated[1]) return NULL;
    Node *next = node == parent->generated[0] ? parent->first : node->next;
    return next ? next : generatedIn(parent, 1);
}

int isPlaced(const Style *style) { return style->position == PositionAbsolute || style->position == PositionFixed; }

// Whether something placed far outside may be seen all the same: it is large enough to reach back in, or it is in a box that
// cuts off what is outside of it, as the frames of a moving picture that are shifted through one.
static int mayReachIn(const Node *node, int side) {
    const Style *style = node->style;
    const Length *offset = &style->offsets[side], *size = side == SideLeft || side == SideRight ? &style->width : &style->height;
    if (!size->isAuto && size->pixels + offset->pixels > 0 && size->percent + offset->percent >= 0) return 1;
    if (!size->isAuto && size->percent + offset->percent > 0 && size->pixels + offset->pixels >= 0) return 1;
    for (const Node *around = node->parent; around && around->parent && strcmp(around->name, "body") != 0; around = around->parent) if (around->style->overflow) return 1;
    return 0;
}

// What pages take out of sight, though not out of the document.
static int isOutOfSight(const Node *node) {
    const Style *style = node->style;
    if (style->overflow && ((!style->height.isAuto && style->height.pixels <= 1 && style->height.percent == 0) || (!style->mostHeight.isAuto && style->mostHeight.pixels <= 1 && style->mostHeight.percent == 0))) return 1;
    if (!isPlaced(style)) return 0;
    for (int side = 0; side < 4; side++) if (!style->offsets[side].isAuto && (style->offsets[side].pixels <= -500 || style->offsets[side].percent <= -100) && !mayReachIn(node, side)) return 1;
    return style->opacity == 0 || (style->isHidden && !pagesHaveScripts);       // scripts ask how large it would be
}

int isGone(const Node *node) { return node->kind == NodeElement && (node->style->display == DisplayNone || isOutOfSight(node)); }

int isEmptyText(const Node *node) {
    if (node->kind != NodeText) return 0;
    for (const char *text = node->text; *text; text++) if (!isBlank(*text)) return 0;
    return 1;
}

Node *wrapperOf(Node *text) {
    if (text->wrapper) return text->wrapper;
    Pool *pool = &layout.document->layoutPool;
    Node *wrapper = text->wrapper = takeFromPool(pool, sizeof *wrapper), *copy = takeFromPool(pool, sizeof *copy);
    Style *style = takeFromPool(pool, sizeof *style);
    *style = *text->style;
    // What the element around it has for itself is not for this.
    for (int side = 0; side < 4; side++) { style->margin[side] = style->padding[side] = (Length){ 0, 0, 0 }; style->borders[side].isShown = 0; }
    style->width = style->height = style->leastWidth = style->mostWidth = style->leastHeight = style->mostHeight = style->basis = (Length){ 0, 0, 1 };
    style->display = DisplayBlock;
    style->inside = InsideFlow;
    style->position = PositionStatic;
    style->background = 0;
    style->backdrop = style->mask = (Backdrops){ NULL, 0 };
    style->shadows = NULL;
    style->clipShape = NULL;
    style->filters[0] = style->filters[1] = NULL;
    style->outline.isShown = 0;
    style->opacity = 1;
    style->ratio = 0;
    style->overflow = style->grow = style->order = 0;
    style->shrink = 1;
    style->shift[0] = style->shift[1] = (Length){ 0, 0, 0 };
    style->alignSelf = style->justifySelf = PlaceNormal;
    style->area = NULL;
    style->columnLines = style->rowLines = (Lines){ 0, 0, 0 };
    *copy = (Node){ .kind = NodeText, .name = "", .text = text->text, .parent = wrapper, .style = style };
    *wrapper = (Node){ .kind = NodeElement, .name = "", .parent = text->parent, .style = style, .first = copy, .last = copy };
    return wrapper;
}

static double edgeWidth(const Style *style, int side) { return style->borders[side].isShown ? style->borders[side].width : 0; }
static double edgeAndPadding(const Style *style, int side, double room) { return edgeWidth(style, side) + pixelsOf(style->padding[side], room); }

double edgesOf(const Style *style, int first, int second, double room) { return edgeAndPadding(style, first, room) + edgeAndPadding(style, second, room); }
double marginsOf(const Style *style, int first, int second, double room) { return pixelsOf(style->margin[first], room) + pixelsOf(style->margin[second], room); }

static double lineHeightOf(const Style *style) {
    if (style->lineHeight.isAuto) return usualLineHeight(&style->font);
    return style->lineHeight.pixels + style->lineHeight.percent * style->font.size / 100;
}

// MARK: - Floats

// What is free from `top` to `bottom` between two sides.
static void findRoom(const Flow *flow, double top, double bottom, double *left, double *right) {
    for (int index = 0; index < flow->floats.count; index++) {
        const Float *one = &flow->floats.list[index];
        if (one->bottom <= top || one->top >= bottom || one->right <= *left || one->left >= *right) continue;
        if (one->isRight) *right = one->left; else *left = one->right;
    }
}

// The next lower end of a float below `y`; `y` itself if there is none.
static double belowFloat(const Flow *flow, double y) {
    double next = y;
    for (int index = 0; index < flow->floats.count; index++) {
        double bottom = flow->floats.list[index].bottom;
        if (bottom > y + 0.01 && (next == y || bottom < next)) next = bottom;
    }
    return next;
}

static int isBesideFloats(const Flow *flow) { // or above some
    for (int index = 0; index < flow->floats.count; index++) if (flow->floats.list[index].bottom > placeOf(flow)) return 1;
    return 0;
}

static double belowFloats(const Flow *flow, unsigned sides) {
    double bottom = -ENDLESS;
    for (int index = 0; index < flow->floats.count; index++) {
        const Float *one = &flow->floats.list[index];
        if (sides & (one->isRight ? CLEAR_RIGHT : CLEAR_LEFT) && one->bottom > bottom) bottom = one->bottom;
    }
    return bottom;
}

// MARK: - Lines

static void boundLine(Container *container) {
    Line *line = &container->line;
    double left = container->x, right = left + container->width, top = placeOf(container->flow);
    if (container->flow->floats.count) findRoom(container->flow, top, top + lineHeightOf(container->style), &left, &right);
    line->left = left - container->x;
    line->room = right - left;
}

static void startLine(Container *container) {
    Line *line = &container->line;
    line->start = layout.count;
    line->used = container->indent;
    line->hasContent = line->mayBreak = 0;
    line->breakItem = -1;
    line->space = 0;
    container->indent = 0;
    boundLine(container);
}

// How far above and below the baseline of a line something in it reaches.
static void reachOf(const Style *style, double *above, double *below) {
    double ascent = ascentOf(&style->font), descent = descentOf(&style->font), more = (lineHeightOf(style) - ascent - descent) / 2;
    *above = floor((ascent + more) * 64) / 64;      // other browsers count in these parts, which adds up over a long page
    *below = floor((descent + more) * 64) / 64;
}

static double riseOf(const Style *style, const Style *around) { // of small letters above or below the others
    return style->verticalAlign == VerticalSuper ? around->font.size * 0.33 : style->verticalAlign == VerticalSub ? -around->font.size * 0.18 : 0;
}

static double riseOfNode(const Node *node, const Style *line) {
    double rise = 0;
    for (; node && node->style != line; node = node->parent) if (node->kind == NodeElement && node->style->display == DisplayInline && node->parent) rise += riseOf(node->style, node->parent->style);
    return rise;
}

// The baseline of what an atom stands for: that of its last text, or its lower end.
static double baselineOf(int atom) {
    const Item *item = &layout.items[atom];
    for (int index = atom + item->span; index > atom; index--) {
        const Item *inside = &layout.items[index];
        if (inside->kind == ItemText) return inside->y - item->y;
        // A field of one line stands on the line with its text.
        if (inside->kind == ItemField && inside->node == item->node && (isTyped(inside->node->control) || inside->node->control->kind >= ControlChoice) && inside->node->control->kind != ControlArea && !inside->node->control->rows)
            return inside->y - item->y + (inside->height + ascentOf(&inside->style->font) - descentOf(&inside->style->font)) / 2;
    }
    return item->height;
}

static void placeMarker(double baseline) {
    if (!layout.marker.text) return;
    Item *item = addItem(ItemText, layout.marker.node);
    item->style = layout.marker.style;
    item->text = layout.marker.text;
    item->isMarker = 1;
    item->length = (int)strlen(item->text);
    item->width = widthOfText(&item->style->font, 0, item->text, item->length);
    item->x = layout.marker.right - item->width;
    item->y = baseline;
    layout.marker.text = NULL;
}

// Text that runs from right to left: what is in the line is put the other way round, and what runs
// from left to right in it back again.
static void turnLine(const Line *line, int isTurned) {
    typedef struct { int item, last, way; double gap; } Unit;       // way: 1 from the left, 2 from the right, 0 as those around it
    Unit *units = NULL;
    int count = 0, hasTurned = isTurned;
    for (int index = line->start; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        if (item->kind == ItemAside) { index += item->span; continue; }
        if (item->kind != ItemText && item->kind != ItemAtom) continue;
        int way = 0;
        for (const char *text = item->kind == ItemText ? item->text : "", *end = text + item->length; text < end && !way;) { unsigned character = nextCharacter(&text); way = isRightToLeft(character) ? 2 : character >= 'A' && !strchr("[]{}\\^_`|~", (int)(character < 128 ? character : 'A')) ? 1 : character >= '0' && character <= '9' ? 3 : 0; }
        hasTurned |= way == 2;
        units = growList(units, count, sizeof *units);
        units[count] = (Unit){ index, index + (item->kind == ItemAtom ? item->span : 0), way, 0 };
        if (count) { const Item *before = &layout.items[units[count - 1].item]; units[count].gap = item->x - before->x - before->width; }
        count++;
        if (item->kind == ItemAtom) index += item->span;
    }
    if (hasTurned && count > 1) {
        int base = isTurned ? 2 : 1, *order = malloc((size_t)count * sizeof *order);
        for (int index = 0; index < count; index++) { // numbers go with letters before them; the rest with what is on both sides
            if (units[index].way == 3) { units[index].way = 1; continue; }
            if (units[index].way) continue;
            int next = index;
            while (next < count && units[next].way != 1 && units[next].way != 2) next++;
            int left = index ? units[index - 1].way : base, right = next < count ? units[next].way : base;
            units[index].way = left == right ? left : base;
        }
        #define TURN(from, to) for (int one = (from), other = (to) - 1; one < other; one++, other--) { int swap = order[one]; order[one] = order[other]; order[other] = swap; }
        if (order) {
            for (int index = 0; index < count; index++) order[index] = index;
            if (isTurned) TURN(0, count)
            for (int index = 0; index < count;) { // runs of the other way
                int end = index;
                while (end < count && units[order[end]].way != base) end++;
                if (end > index) TURN(index, end)
                index = end + (end == index);
            }
            double x = layout.items[units[0].item].x;
            for (int index = 0; index < count; index++) {
                Unit *unit = &units[order[index]];
                Item *item = &layout.items[unit->item];
                if (index) { int one = order[index - 1], other = order[index]; x += units[one > other ? one : other].gap; }
                if (item->kind == ItemAtom) moveItems(unit->item, unit->last + 1, x - item->x, 0); else item->x = x;
                item->lead = index ? units[order[index - 1] > order[index] ? order[index - 1] : order[index]].gap : 0;
                x += item->width;
            }
            for (int index = line->start; index < layout.count; index++) { // what is behind a part of it
                Item *box = &layout.items[index];
                if (box->kind == ItemAtom || box->kind == ItemAside) { index += box->span; continue; }
                if (box->kind != ItemInline) continue;
                double left = 1e9, right = -1e9, edges = 0;
                for (int unit = 0; unit < count; unit++) {
                    const Item *item = &layout.items[units[unit].item];
                    const Node *around = item->node;
                    while (around && around != box->node) around = around->parent;
                    if (!around) continue;
                    left = fmin(left, item->x); right = fmax(right, item->x + item->width);
                }
                if (right > left) { edges = fmax(0, box->width - (right - left)) / 2; box->x = left - edges; }
            }
        }
        #undef TURN
        free(order);
    }
    free(units);
}

static void keepLine(const Line *line, double above, double below) {
    if (above + below < 0) layout.doubts++;     // the next one is higher, where a float can be
    for (int index = line->start; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        layout.words = growList(layout.words, layout.wordCount, sizeof *layout.words);
        layout.words[layout.wordCount++] = (LaidWord){ item->node, item->text, item->x, item->width, item->lead, item->length, (uint8_t)item->kind, (uint8_t)item->isCutLeft, (uint8_t)item->isCutRight };
    }
    layout.lines = growList(layout.lines, layout.lineCount, sizeof *layout.lines);
    layout.lines[layout.lineCount++] = (LaidLine){ layout.count - line->start, line->used, above, below };
}

static void placeLine(Container *container, double above, double below);

// Gives the line its height, even an empty one, and everything in it its place.
static void finishLine(Container *container) {
    Line *line = &container->line;
    double above, below, fromTop = 0, fromBottom = 0;
    settle(container->flow);
    reachOf(container->style, &above, &below);
    for (int index = line->start; index < layout.count; index++) {
        Item *item = &layout.items[index];
        double itemAbove, itemBelow, rise = riseOfNode(item->node, container->style);
        if (item->kind == ItemText) {
            reachOf(item->style, &itemAbove, &itemBelow);
            if (item->style->lineHeight.isAuto) { double up, down; reachOfText(&item->style->font, item->text, item->length, &up, &down); itemAbove = fmax(itemAbove, up); itemBelow = fmax(itemBelow, down); }
            itemAbove += rise; itemBelow -= rise; }
        else if (item->kind == ItemAtom) {
            const Style *style = item->style;
            itemAbove = baselineOf(index);
            if (style->verticalAlign == VerticalTop || style->verticalAlign == VerticalBottom) { // only the line's height matters to them
                double *highest = style->verticalAlign == VerticalTop ? &fromTop : &fromBottom;
                if (item->height > *highest) *highest = item->height;
                index += item->span;
                continue;
            }
            if (style->verticalAlign == VerticalMiddle) itemAbove = item->height / 2 + container->style->font.size * 0.25;
            itemBelow = item->height - itemAbove;
            index += item->span;
        } else { if (item->kind == ItemAside) index += item->span; continue; }
        if (itemAbove > above) above = itemAbove;
        if (itemBelow > below) below = itemBelow;
    }
    if (fromTop > above + below) below = fromTop - above;
    if (fromBottom > above + below) above = fromBottom - below;
    if (!layout.isMeasuring) { turnLine(line, container->style->isRightToLeft); keepLine(line, above, below); }
    placeLine(container, above, below);
}

static void placeLine(Container *container, double above, double below) {
    const Line *line = &container->line;
    double room = line->room - line->used, left = container->x + line->left, baseline = container->flow->y + above;
    int isTurned = container->style->isRightToLeft;
    enum TextAlign align = container->style->textAlign == AlignStart ? isTurned ? AlignRight : AlignLeft : container->style->textAlign;
    if (room > 0 && container->width < ENDLESS / 2) left += align == AlignCenter ? room / 2 : align == AlignRight ? room : 0;
    double needed = line->used + (container->width >= ENDLESS / 2 ? container->width - line->room : 0);
    if (needed > container->needed) container->needed = needed;
    for (int index = line->start; index < layout.count; index++) {
        Item *item = &layout.items[index];
        double rise = riseOfNode(item->node, container->style);
        if (item->kind == ItemAside) { index += item->span; continue; }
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
    int breakItem = line->breakItem, tailCount = layout.count - breakItem, tailStart = 0, wasOpen[OPEN_LIMIT], openCount = line->openCount;
    double next = line->breakNext, used = line->used;
    Item *tail = NULL;
    for (int index = line->start; index < breakItem; index++) {
        Item *item = &layout.items[index];
        int open = isOpenIn(line, index);
        if (item->kind == ItemAtom || item->kind == ItemAside) { index += item->span; continue; }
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
        tail[tailStart + index] = layout.items[breakItem + index];
    }
    layout.count = breakItem;
    line->used = line->breakUsed;
    finishLine(container);
    startLine(container);
    int asides = 0;         // how many of the next are not in the line
    for (int index = 0; index < tailStart + tailCount; index++) {
        layout.items = growList(layout.items, layout.count, sizeof *layout.items);
        layout.items[layout.count] = tail[index];
        if (asides) asides--; else if (tail[index].kind == ItemAside) asides = tail[index].span; else layout.items[layout.count].x -= next;
        layout.count++;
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
    line->breakItem = layout.count;
    line->breakUsed = line->breakNext = line->used;
    wrapLine(container);
}

// Gives up a line with nothing in it but what was opened there; floats and the like stay.
static void dropLine(Container *container) {
    int to = container->line.start;
    for (int index = to; index < layout.count; index++) {
        if (layout.items[index].kind != ItemAside) continue;
        int span = layout.items[index].span + 1;
        memmove(&layout.items[to], &layout.items[index], (size_t)span * sizeof *layout.items);
        to += span;
        index += span - 1;
    }
    layout.count = to;
}

static int canWrap(const Style *style) { return style->whiteSpace != SpaceNoWrap && style->whiteSpace != SpacePre; }

// Before something is put into the line: the space it was waiting for, and a place to break.
// The space's width.
static double takeSpace(Container *container, const Style *style, int breaksHere) {
    Line *line = &container->line;
    double space = line->hasContent ? line->space : 0;
    if (line->hasContent && (line->mayBreak || (breaksHere && canWrap(style)))) {
        line->breakItem = layout.count;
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
    while (line->used > line->room - container->less + 0.01) {
        if (line->breakItem >= 0) { wrapLine(container); continue; }
        if (container->less > 0) return;
        double below = belowFloat(container->flow, placeOf(container->flow));
        if (line->room >= container->width || below <= placeOf(container->flow)) return;    // it is too wide for any line
        settle(container->flow);
        container->flow->y = below;
        boundLine(container);
    }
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
    if (!layout.isMeasuring) layout.doubts++;       // the text is gone after this layout
    char *changed = copyToPool(&layout.document->layoutPool, text, length);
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

static int isIdeograph(unsigned character) { return (character >= 0x2E80 && character < 0xA000) || (character >= 0xAC00 && character < 0xD7B0) || (character >= 0xF900 && character < 0xFB00) || (character >= 0xFF00 && character < 0xFFF0) || (character >= 0x20000 && character < 0x40000); }
static int isOneOf(unsigned character, const uint16_t *list) { for (; *list; list++) if (*list == character) return 1; return 0; }
static int stays(unsigned character) { // with what is before it
    static const uint16_t list[] = { 0x3001, 0x3002, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x3017, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30FB, 0x30FC, 0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF3D, 0xFF5D, 0x2019, 0x201D, 0x2026, ',', '.', ')', ']', '!', '?', ':', ';', 0 };
    return isOneOf(character, list);
}
static int opens(unsigned character) { static const uint16_t list[] = { 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0x3014, 0x3016, 0xFF08, 0xFF3B, 0xFF5B, 0 }; return isOneOf(character, list); }

// One that may be broken anywhere if there is no other way.
static void addBrokenWord(Container *container, Node *node, const char *text, int length) {
    const Style *style = node->style;
    const char *end = text + length;
    if (layout.isMeasuring && !layout.isMost && style->breaksWords == 1) { addWord(container, node, text, length); return; }
    while (text < end) {
        const Line *line = &container->line;
        double room = line->room - container->less, used = style->breaksWords == 3 && line->hasContent ? line->used + line->space : 0;
        if (widthOfText(&style->font, style->letterSpacing, text, (int)(end - text)) <= room - used + 0.01) { addWord(container, node, text, (int)(end - text)); return; }
        const char *at = text, *fits = text;
        double wide = 0;
        while (at < end) {
            Letter letter;
            nextLetter(&style->font, text, &at, end, &letter);
            wide += letter.advance + style->letterSpacing;
            if (wide > room - used && fits > text) break;
            fits = at;
            if (wide > room - used) break;      // a line has at least one
        }
        addWord(container, node, text, (int)(fits - text));
        container->line.mayBreak = 1;
        text = fits;
    }
}

static void addText(Container *container, Node *node) {
    const Style *style = node->style;
    const char *text = node->text;
    if (style->textCase != CaseAsIs) text = inCase(text, style->textCase);
    int keepsSpaces = style->whiteSpace == SpacePre || style->whiteSpace == SpacePreWrap, keepsLines = keepsSpaces || style->whiteSpace == SpacePreLine;
    double space = advanceOf(&style->font, ' ') + style->letterSpacing + style->wordSpacing;
    while (*text) {
        if (*text == '\n' && keepsLines) { endLine(container); text++; continue; }
        if (isBlank(*text) && !keepsSpaces) {
            if (container->line.hasContent && container->line.space == 0) container->line.space = space;
            container->line.mayBreak |= canWrap(style);
            text++;
            continue;
        }
        const char *from = text;
        if (style->whiteSpace == SpacePre) while (*text && *text != '\n') text++;
        else {
            while (*text && !isBlank(*text)) {
                if ((unsigned char)*text >= 0xE2) { // Chinese and Japanese has no spaces; a line can end after any sign that need not stay with the next
                    const char *after = text;
                    unsigned character = nextCharacter(&after);
                    if (isIdeograph(character)) {
                        if (text > from && !stays(character)) break;
                        text = after;
                        if (!opens(character)) { const char *beyond = after; if (!*after || !stays(nextCharacter(&beyond))) break; }
                        continue;
                    }
                }
                // A long word can be broken after these.
                int isJoint = (*text == '-' || *text == '/' || *text == '?') && text > from && isalpha((unsigned char)text[1]);
                text++;
                if (isJoint) break;
            }
            if (keepsSpaces) while (*text == ' ' || *text == '\t') text++;
        }
        if (style->breaksWords && canWrap(style)) addBrokenWord(container, node, from, (int)(text - from)); else addWord(container, node, from, (int)(text - from));
        if (*text && canWrap(style)) container->line.mayBreak = 1;
        if (*text == '\r') text++;
    }
}

// MARK: - Things in a line

static int hasPictures(const Backdrops *backdrops) {
    for (int index = 0; index < backdrops->count; index++) if (backdrops->list[index].gradient || (backdrops->list[index].picture && layout.document->address)) return 1;
    return 0;
}

static int hasLook(const Style *style) {
    for (int side = 0; side < 4; side++) if (edgeWidth(style, side) > 0) return 1;
    return style->background >> 24 != 0 || hasPictures(&style->backdrop) || style->shadows || hasPictures(&style->mask) || style->clipShape || style->filters[1] || (style->outline.isShown && style->outline.width > 0) || style->position == PositionSticky || style->isContainer || style->turn;
}

static const Given nothingGiven = { -1, -1, 0 };

// MARK: - Pictures

int isPictured(Node *node) {
    if (node->kind != NodeElement) return 0;
    const Image *image = imageOf(layout.document, node);
    if (image || strcmp(node->name, "img") == 0) layout.doubts++;       // it can come, or be another
    return image && image->state != ImageFailed;
}

// A height with borders; negative: not known.
static double heightFrom(Length length, double around, double inside) {
    if (length.percent != 0) layout.doubts++;
    return length.isAuto || (length.percent != 0 && around < 0) ? -1 : pixelsOf(length, around) + inside;
}

// The size of a picture, without borders. As much of it as is not said follows from the picture's own.
// A drawing that only says what it looks like, not how large it is.
static int fillsRoom(const Image *image) { return image->drawing && image->drawing->width < 0 && image->drawing->height < 0 && image->drawing->ratio > 0; }

static void sizeOfPicture(Node *node, double room, Given given, double *width, double *height) {
    const Style *style = node->style;
    Image *image = node->image;
    double known = room < 0 ? 0 : room, edgesAcross = edgesOf(style, SideLeft, SideRight, known), edgesDown = edgesOf(style, SideTop, SideBottom, known);
    double insideAcross = style->isBorderBox ? 0 : edgesAcross, insideDown = style->isBorderBox ? 0 : edgesDown, around = node->parent ? node->parent->knownHeight : -1, own[2] = { 0, 0 };
    int isHere = image->state == ImageHere;
    const Drawing *drawing = image->drawing;
    if (isHere) sizeOfImage(image, node->density, &own[0], &own[1]);
    else { // it may be said how large it will be
        const char *across = attributeOf(node, "width"), *down = attributeOf(node, "height");
        if (across && down && !strchr(across, '%') && !strchr(down, '%')) { own[0] = atoi(across); own[1] = atoi(down); }
    }
    own[0] *= style->zoom; own[1] *= style->zoom;
    double ratio = drawing ? drawing->ratio : own[0] > 0 && own[1] > 0 ? own[0] / own[1] : style->ratio;
    double wide = given.width >= 0 ? given.width : style->width.isAuto || (style->width.percent != 0 && room < 0) ? -1 : pixelsOf(style->width, known) + insideAcross;
    double high = given.height >= 0 ? given.height : heightFrom(style->height, around, insideDown);
    int followsWidth = high < 0, followsHeight = wide < 0;
    if (!isHere && (followsWidth || followsHeight) && ratio <= 0) image->movesPage = 1;
    if (followsHeight) wide = (followsWidth || ratio <= 0 ? own[0] : (high - edgesDown) * ratio) + edgesAcross;
    if (followsHeight && followsWidth && fillsRoom(image) && room >= 0) wide = room - marginsOf(style, SideLeft, SideRight, known);
    if (followsWidth) high = (ratio > 0 ? (wide - edgesAcross) / ratio : own[1]) + edgesDown;
    if (given.width < 0) {
        double limitedWidth = limited(wide, style->leastWidth, style->mostWidth, room, insideAcross);
        if (limitedWidth != wide && followsWidth && ratio > 0) high = (limitedWidth - edgesAcross) / ratio + edgesDown;
        wide = limitedWidth;
    }
    double limitedHeight = limited(high, style->leastHeight, style->mostHeight, around, insideDown);
    if (limitedHeight != high && followsHeight && given.width < 0 && ratio > 0) wide = limited((limitedHeight - edgesDown) * ratio + edgesAcross, style->leastWidth, style->mostWidth, room, insideAcross);
    *width = wide > edgesAcross ? wide - edgesAcross : 0;
    *height = limitedHeight > edgesDown ? limitedHeight - edgesDown : 0;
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
        line->open[line->openCount++] = layout.count - 1;
    }
    line->used += before;
    layOutChildren(container, node);
    line->used += after;
    if (isBox) {
        Item *item = &layout.items[line->open[open]];
        item->width = line->used - item->x;
        line->openCount = open;
    }
    line->used += right;
    if (after + right > 0) breakIfFull(container);
}

// Everything in it is broken wherever it can be, and then nowhere.
static void measure(Node *node) {
    if (node->measured == IsMeasured || node->keepsWidths) {
        if (!node->keepsWidths) layout.doubts++;
        node->measured = IsMeasured;
        return;
    }
    unsigned doubts = layout.doubts;
    int count = layout.count;
    double widths[2];
    const char *marker = layout.marker.text;
    layout.marker.text = NULL;
    layout.isMeasuring++;
    int wasMost = layout.isMost;
    node->measured = BeingMeasured;
    for (int isMost = 0; isMost < 2; isMost++) {
        Flow flow = { 0 };
        Style style = *node->style, *own = node->style;
        // Its own width is another matter.
        style.width = style.leastWidth = style.mostWidth = (Length){ 0, 0, 1 };
        for (int side = 0; side < 4; side++) if (style.margin[side].isAuto) style.margin[side] = (Length){ 0, 0, 0 };
        node->style = &style;
        for (Node *child = node->first; child; child = child->next) if (child->kind == NodeText) child->style = &style;
        layout.given = (Given){ -1, -1, 1 };
        layout.isMost = isMost;
        widths[isMost] = layOutBlock(&flow, node, 0, isMost ? ENDLESS : 1);
        free(flow.floats.list);
        node->style = own;
        for (Node *child = node->first; child; child = child->next) if (child->kind == NodeText) child->style = own;
        layout.count = count;
    }
    layout.isMeasuring--;
    layout.isMost = wasMost;
    layout.marker.text = marker;
    node->measured = IsMeasured;
    node->keepsWidths = layout.doubts == doubts;
    node->least = widths[0];
    node->most = widths[1] > widths[0] ? widths[1] : widths[0];
    if (node->style->isContainer) node->least = node->most = marginsOf(node->style, SideLeft, SideRight, 0) + edgesOf(node->style, SideLeft, SideRight, 0);    // what is in it goes by it, not the other way round
}

double limited(double value, Length least, Length most, double room, double inside) {
    if (!most.isAuto && (room >= 0 || most.percent == 0) && value > pixelsOf(most, room) + inside) value = pixelsOf(most, room) + inside;
    if (!least.isAuto && (room >= 0 || least.percent == 0) && value < pixelsOf(least, room) + inside) value = pixelsOf(least, room) + inside;
    return value;
}

void widthsOf(Node *node, double room, double *least, double *most) {
    const Style *style = node->style;
    double known = room < 0 ? 0 : room, margins = marginsOf(style, SideLeft, SideRight, known), edges = edgesOf(style, SideLeft, SideRight, known), inside = style->isBorderBox ? 0 : edges;
    double outer = marginsOf(style, SideLeft, SideRight, 0);
    if (isPictured(node)) {
        double width, height;
        sizeOfPicture(node, room, nothingGiven, &width, &height);
        *least = *most = width + edges + margins;
        // One that goes by the room there is takes as little as it gets.
        if ((style->width.isAuto && style->height.isAuto && fillsRoom(node->image)) || (room < 0 && ((!style->width.isAuto && style->width.percent != 0) || (!style->mostWidth.isAuto && style->mostWidth.percent != 0)))) *least = edges + margins;
        node->least = *least;
        node->most = *most;
        return;
    }
    measure(node);
    *least = node->least - outer;
    *most = node->most - outer;
    if (!style->width.isAuto && (style->width.percent == 0 || room >= 0)) {
        double width = pixelsOf(style->width, known) + inside;
        // A table is never narrower than what is in it.
        *most = style->inside == InsideTable && width < *least ? *least : width < edges ? edges : width;
        *least = *most;
    }
    if (room < 0 && isField(node) && !style->width.isAuto && style->width.percent != 0) *least = edges;
    *least = limited(*least, style->leastWidth, style->mostWidth, room, inside) + margins;
    *most = limited(*most, style->leastWidth, style->mostWidth, room, inside) + margins;
}

double fittingWidth(Node *node, double room) {
    double least, most;
    widthsOf(node, layout.isMeasuring ? -1 : room, &least, &most);
    if (node->style->width.isAuto == AUTO_MOST) return most;
    if (node->style->width.isAuto == AUTO_LEAST) return least;
    return most < room ? most : least > room ? least : room;
}

double layOutAlone(Node *node, double x, double y, double available, Given given) {
    Flow flow = { .y = y };
    const char *marker = layout.marker.text;
    layout.marker.text = NULL;
    layout.given = given;
    layout.given.isAlone = 1;
    layOutBlock(&flow, node, x, available);
    settle(&flow);
    free(flow.floats.list);
    layout.marker.text = marker;
    return flow.y - y;
}

static void addAtom(Container *container, Node *node) {
    double outer = fittingWidth(node, container->width), margins = marginsOf(node->style, SideLeft, SideRight, container->width), height = 0;
    if (!layout.isMeasuring) layout.doubts++;
    takeSpace(container, node->parent->style, 1);
    // It is laid out by itself and then moved to its place in the line.
    int atom = layout.count;
    addItem(ItemAtom, node);
    if (!layout.isMeasuring) height = layOutAlone(node, 0, 0, container->width, (Given){ outer - margins, -1, 1 });
    Item *item = &layout.items[atom];
    Line *line = &container->line;
    item->span = layout.count - atom - 1;
    item->width = outer;
    item->height = height;
    moveItems(atom, layout.count, line->used, 0);
    line->used += outer;
    line->hasContent = 1;
    breakIfFull(container);
    line->mayBreak = canWrap(node->parent->style);
}

static void addFloat(Container *container, Node *node) {
    Flow *flow = container->flow;
    Line *line = &container->line;
    double outer = fittingWidth(node, container->width), margins = marginsOf(node->style, SideLeft, SideRight, container->width), height = 20, left, right;
    int aside = layout.count, isRight = node->style->floating == FloatRight;
    if (!layout.isMeasuring) layout.doubts++;
    addItem(ItemAside, node);
    if (!layout.isMeasuring) height = layOutAlone(node, 0, 0, container->width, (Given){ outer - margins, -1, 1 });
    layout.items[aside].span = layout.count - aside - 1;
    // As high as it can be: beside this line if there is room, and not above an earlier one.
    double top = placeOf(flow);
    if (line->hasContent && line->used + outer > line->room) top += lineHeightOf(container->style);
    for (int index = 0; index < flow->floats.count; index++) if (flow->floats.list[index].top > top) top = flow->floats.list[index].top;
    double cleared = belowFloats(flow, node->style->clear);
    if (cleared > top) top = cleared;
    for (;;) {
        left = container->x;
        right = left + container->width;
        findRoom(flow, top, top + (height > 1 ? height : 1), &left, &right);
        double below = belowFloat(flow, top);
        if (right - left >= outer - 0.01 || below <= top) break;
        top = below;
    }
    double x = isRight ? right - outer : left;
    moveItems(aside, layout.count, x, top);
    flow->floats.list = growList(flow->floats.list, flow->floats.count, sizeof *flow->floats.list);
    if (height > 0 && outer > 0) flow->floats.list[flow->floats.count++] = (Float){ x, x + outer, top, top + height, isRight };
    double needed = container->width >= ENDLESS / 2 ? (isRight ? container->width - (x - container->x) : x + outer - container->x) : outer;
    if (needed > container->needed) container->needed = needed;
    boundLine(container);
}

void addPlaceholder(Node *node, double x, double y) {
    if (layout.isMeasuring) return;
    Item *item = addItem(ItemAside, node);
    item->x = x;
    item->y = y;
    item->isPending = 1;
    layout.pendingCount++;
    layout.doubts++;
}

static void layOutChildren(Container *container, Node *parent) {
    for (Node *node = firstWithin(parent); node; node = nextBeside(node)) {
        const Style *style = node->style;
        Line *line = &container->line;
        if (node->kind == NodeText) { addText(container, node); continue; }
        if (isGone(node)) continue;
        if (strcmp(node->name, "br") == 0) {
            endLine(container);
            double below = belowFloats(container->flow, style->clear);
            if (below > placeOf(container->flow)) { settle(container->flow); container->flow->y = below; boundLine(container); }
            continue;
        }
        if (strcmp(node->name, "wbr") == 0) { line->mayBreak = 1; continue; }
        if (isPlaced(style)) {
            int isInLine = style->display == DisplayInline || style->display == DisplayInlineBlock;
            addPlaceholder(node, container->x + line->left + (isInLine ? line->used : 0), placeOf(container->flow) + (!isInLine && line->hasContent ? lineHeightOf(container->style) : 0));
        } else if (style->floating) addFloat(container, node);
        else if (style->display == DisplayContents) layOutChildren(container, node);
        else if (style->display == DisplayInline && !isPictured(node) && !(node->control && node->control->kind != ControlOption)) addInline(container, node);
        else if (style->display == DisplayInline) addAtom(container, node);
        else if (style->display == DisplayInlineBlock) addAtom(container, node);
        else {
            // A block may be inside elements of a line, which end before it and go on after it.
            Node *around[OPEN_LIMIT];
            int openCount = line->openCount;
            for (int open = 0; open < openCount; open++) around[open] = layout.items[line->open[open]].node;
            if (line->hasContent) endLine(container);
            dropLine(container);
            line->openCount = 0;
            double needed = layOutBlock(container->flow, node, container->x, container->width);
            if (needed > container->needed) container->needed = needed;
            startLine(container);
            for (; line->openCount < openCount; line->openCount++) {
                addItem(ItemInline, around[line->openCount])->isCutLeft = 1;
                line->open[line->openCount] = layout.count - 1;
            }
        }
    }
}

// MARK: - Blocks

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
        Style *small = takeFromPool(&layout.document->layoutPool, sizeof *small);
        *small = *style;
        small->font.size *= 0.55;
        style = small;
    }
    layout.marker.text = copyToPool(&layout.document->layoutPool, text, strlen(text));
    layout.marker.style = style;
    layout.marker.node = node;
    layout.marker.right = left - node->style->font.size * 0.5;
}

// Puts what waits for it into the block whose items begin at `first`. The place is that inside its borders.
static void placePending(int first, double x, double y, double width, double height, int isPage) {
    for (int index = first; index < layout.count && layout.pendingCount; index++) {
        if (!layout.items[index].isPending) continue;
        Node *node = layout.items[index].node;
        const Style *style = node->style;
        int isFixed = style->position == PositionFixed, wasFixed = layout.isFixed;
        if (isFixed && !isPage) continue;
        double staticX = layout.items[index].x, staticY = layout.items[index].y;
        layout.items[index].isPending = 0;
        layout.pendingCount--;
        if (isFixed) { x = y = 0; width = layout.width; height = layout.height; layout.isFixed = 1; }
        const Length *offsets = style->offsets;
        double left = pixelsOf(offsets[SideLeft], width), right = pixelsOf(offsets[SideRight], width), top = pixelsOf(offsets[SideTop], height), bottom = pixelsOf(offsets[SideBottom], height);
        double margins = marginsOf(style, SideLeft, SideRight, width), room = width - left - right, outer;
        int isBetween = !offsets[SideLeft].isAuto && !offsets[SideRight].isAuto, isBelow = !offsets[SideTop].isAuto && !offsets[SideBottom].isAuto;
        Given given = { -1, -1, 1 };
        if (style->width.isAuto == 1 && isBetween && style->inside != InsideTable && !isPictured(node)) {
            double inside = style->isBorderBox ? 0 : edgesOf(style, SideLeft, SideRight, width);
            outer = limited(room - margins, style->leastWidth, style->mostWidth, width, inside) + margins;
        } else if (style->width.isAuto) outer = fittingWidth(node, room > 0 ? room : 0);
        else { double least; widthsOf(node, width, &least, &outer); }
        given.width = outer - margins > 0 ? outer - margins : 0;
        double marginsDown = marginsOf(style, SideTop, SideBottom, width);
        if (style->height.isAuto && isBelow && !isPictured(node)) given.height = height - top - bottom - marginsDown;
        else if (!style->height.isAuto && style->height.percent != 0) given.height = pixelsOf(style->height, height) + (style->isBorderBox ? 0 : edgesOf(style, SideTop, SideBottom, width));
        int aside = layout.count;
        addItem(ItemAside, node);
        double tall = layOutAlone(node, 0, 0, width, given);
        layout.items[aside].span = layout.count - aside - 1;
        int isCentered = isBetween && style->margin[SideLeft].isAuto && style->margin[SideRight].isAuto, isMiddle = isBelow && style->margin[SideTop].isAuto && style->margin[SideBottom].isAuto;
        double toX = isCentered && room > outer ? x + left + (room - outer) / 2 : !offsets[SideLeft].isAuto ? x + left : !offsets[SideRight].isAuto ? x + width - right - outer : staticX;
        double spare = height - top - bottom - tall, toY = isMiddle && spare > 0 ? y + top + spare / 2 : !offsets[SideTop].isAuto ? y + top : !offsets[SideBottom].isAuto ? y + height - bottom - tall : staticY;
        moveItems(aside, layout.count, toX, toY);
        layout.isFixed = wasFixed;
    }
}

// Puts the lines a block had the last time where they belong now.
static void placeLines(Container *container, const LaidLines *laid) {
    const LaidWord *word = laid->words;
    for (int number = 0; number < laid->count; number++) {
        const LaidLine *one = &laid->lines[number];
        settle(container->flow);
        container->line.start = layout.count;
        container->line.used = one->used;
        for (int index = 0; index < one->count; index++, word++) {
            Item *item = addItem((enum ItemKind)word->kind, word->node);
            item->text = word->text;
            item->length = word->length;
            item->x = word->x;
            item->width = word->width;
            item->lead = word->lead;
            item->isCutLeft = word->isCutLeft;
            item->isCutRight = word->isCutRight;
        }
        placeLine(container, one->above, one->below);
    }
    container->line.hasContent = 0;
}

static void fillLines(Container *container, Node *node) {
    const double indent = container->indent;
    const int firstLine = layout.lineCount, firstWord = layout.wordCount;
    const unsigned doubts = layout.doubts;
    startLine(container);
    const double room = container->line.room;
    int canKeep = !layout.isMeasuring && !isBesideFloats(container->flow) && !container->style->isBalanced && node->laidStyle == node->style;
    if (canKeep && node->lines && node->lines->width == container->width && node->lines->room == room && node->lines->indent == indent) { placeLines(container, node->lines); return; }
    layOutChildren(container, node);
    if (container->line.hasContent) finishLine(container); else dropLine(container);
    if (canKeep && layout.doubts == doubts && layout.lineCount > firstLine) {
        Pool *pool = &layout.document->linesPool;
        LaidLines *laid = node->lines = takeFromPool(pool, sizeof *laid);
        size_t lineBytes = (size_t)(layout.lineCount - firstLine) * sizeof *laid->lines, wordBytes = (size_t)(layout.wordCount - firstWord) * sizeof *laid->words;
        *laid = (LaidLines){ container->width, room, indent, layout.lineCount - firstLine, takeFromPool(pool, lineBytes), takeFromPool(pool, wordBytes) };
        memcpy(laid->lines, layout.lines + firstLine, lineBytes);
        if (wordBytes) memcpy(laid->words, layout.words + firstWord, wordBytes);
    }
    layout.lineCount = firstLine;
    layout.wordCount = firstWord;
}

static int linesFrom(int first) {
    int count = 0;
    double last = -1e9;
    for (int index = first; index < layout.count; index++) if (layout.items[index].kind == ItemText && fabs(layout.items[index].y - last) > 4) { last = layout.items[index].y; count++; }
    return count;
}
static int widestFrom(int first, double limit) { // whether a single word is wider than that
    for (int index = first; index < layout.count; index++) if (layout.items[index].kind == ItemText && layout.items[index].width > limit) return 1;
    return 0;
}

double layOutBlock(Flow *flow, Node *node, double x, double available) {
    const Style *style = node->style;
    const Given given = layout.given;
    layout.given = nothingGiven;
    int isPicture = isPictured(node);
    // A block in lines ends them; and what is in a field, or how far something is scrolled, is not to be seen from its nodes.
    if (!layout.isMeasuring || node->control || style->overflow == OVERFLOW_SCROLLED) layout.doubts++;
    double pictureWidth = 0, pictureHeight = 0;
    if (isPicture && layout.isMeasuring) { double least, most; widthsOf(node, -1, &least, &most); return available >= ENDLESS / 2 ? most : least; }
    double room = layout.isMeasuring ? 0 : available;       // for what is in percent
    double left = edgeAndPadding(style, SideLeft, room), right = edgeAndPadding(style, SideRight, room), top = edgeAndPadding(style, SideTop, room), bottom = edgeAndPadding(style, SideBottom, room);
    double marginLeft = pixelsOf(style->margin[SideLeft], room), marginRight = pixelsOf(style->margin[SideRight], room);
    double inside = style->isBorderBox ? 0 : left + right, width = given.width;
    int first = layout.count;
    // Something of its own keeps the margins inside from those outside, and is beside floats, not under them.
    int isInput = isField(node), field = -1;
    int isApart = given.isAlone || isPicture || isInput || style->overflow || style->display == DisplayInlineBlock || style->inside != InsideFlow || style->display == DisplayCell, box = -1, clip = -1;
    int isFitted = (style->inside == InsideTable || isInput || (node->control && node->control->kind > ControlOption) || (style->width.isAuto > 1 && !isPicture)) && style->width.isAuto && node->measured != BeingMeasured;
    if (isPicture) { sizeOfPicture(node, available, given, &pictureWidth, &pictureHeight); width = pictureWidth + left + right; }
    else if (width < 0) {
        width = style->width.isAuto ? available - marginLeft - marginRight : pixelsOf(style->width, available) + inside;
        if (isFitted) width = fittingWidth(node, available) - marginLeft - marginRight;
        width = limited(width, style->leastWidth, style->mostWidth, available, inside);
        if (style->inside == InsideTable && !style->width.isAuto && node->measured != BeingMeasured) { double least, most; widthsOf(node, available, &least, &most); if (width < least - marginLeft - marginRight) width = least - marginLeft - marginRight; }
    }
    if (width < left + right) width = left + right;

    double cleared = belowFloats(flow, style->clear), marginTop = pixelsOf(style->margin[SideTop], room);
    Flow after = *flow;
    addMargin(&after, marginTop);
    if (cleared > placeOf(&after)) { settle(flow); flow->y = cleared; } else addMargin(flow, marginTop);
    Start start = { 0, 0, flow->starts };
    flow->starts = &start;
    if (top > 0 || isApart) settle(flow);

    double from = x, to = x + available;
    if (isApart && !given.isAlone && flow->floats.count) {
        double least = width + marginLeft + marginRight, most;
        if (style->width.isAuto && !isFitted && !isPicture) { widthsOf(node, available, &least, &most); if (least > available) least = available; }
        for (;;) {
            from = x;
            to = x + available;
            findRoom(flow, flow->y, flow->y + 1, &from, &to);
            double below = belowFloat(flow, flow->y);
            if (to - from >= least || below <= flow->y) break;
            flow->y = below;
        }
        start.top = flow->y;
        if (style->width.isAuto && !isFitted && !isPicture && width > to - from - marginLeft - marginRight) width = to - from - marginLeft - marginRight;
        if (width < left + right) width = left + right;
    }
    double over = to - from - width - marginLeft - marginRight;
    if (over > 0 && available < ENDLESS / 2 && given.width < 0) { // what is left goes to margins that take it
        int leftTakes = style->margin[SideLeft].isAuto, rightTakes = style->margin[SideRight].isAuto;
        if (leftTakes) marginLeft += rightTakes ? over / 2 : over;
        else if (!rightTakes && node->parent && node->parent->style->alignsBlocks) marginLeft += node->parent->style->textAlign == AlignCenter ? over / 2 : node->parent->style->textAlign == AlignRight ? over : 0;
    }
    x = from + marginLeft;

    // Heights that are known already.
    double around = node->parent ? node->parent->knownHeight : layout.height, insideDown = style->isBorderBox ? 0 : top + bottom;
    double wanted = given.height >= 0 ? given.height : heightFrom(style->height, around, insideDown), least = heightFrom(style->leastHeight, around, insideDown), most = heightFrom(style->mostHeight, around, insideDown);
    int hasRatio = style->ratio > 0 && wanted < 0 && !isPicture;
    if (hasRatio) wanted = (width - (style->isBorderBox ? 0 : left + right)) / style->ratio + insideDown;
    if (isPicture) { wanted = pictureHeight + top + bottom; least = most = -1; }
    if (wanted >= 0 && most >= 0 && wanted > most) wanted = most;
    if (wanted >= 0 && wanted < least) wanted = least;
    if (wanted >= 0 && wanted < top + bottom) wanted = top + bottom;
    node->knownHeight = wanted >= 0 ? wanted - top - bottom : -1;
    if (node->knownHeight < 0) node->knownHeight = -1;

    int isScroller = style->overflow == OVERFLOW_SCROLLED && (wanted >= 0 || most >= 0) && !isPicture;
    if ((style->overflow == OVERFLOW_HIDDEN || isScroller) && !isAmong(node->name, "html body")) { clip = layout.count; addItem(ItemClip, node); }
    if (hasLook(style) || isInput || pagesHaveScripts) { box = layout.count; addItem(ItemBox, node); }     // scripts ask where things are
    int firstInside = layout.count;
    flow->y += top;
    if (style->display == DisplayListItem) prepareMarker(node, x + left);
    Floats outerFloats = flow->floats;
    if (isApart) flow->floats = (Floats){ NULL, 0 };
    Container container = { .flow = flow, .x = x + left, .width = width - left - right, .style = style, .indent = pixelsOf(style->textIndent, width) };
    container.height = (wanted > least ? wanted : least) - top - bottom;
    if (isPicture) {
        Item *item = addItem(ItemImage, node);
        item->x = container.x; item->y = flow->y;
        item->width = pictureWidth; item->height = pictureHeight;
    } else if (isInput) { // it draws its text itself
        double wide, high;
        sizeOfField(node, &wide, &high);
        field = layout.count;
        Item *item = addItem(ItemField, node);
        item->x = container.x;
        item->width = container.width;
        container.needed = wide;
        flow->y += high;
    } else if (style->inside == InsideFlow && !isBesideFloats(flow) && holdsTable(node)) {
        settle(flow);
        layOutTable(&container, node);
    } else if (style->inside == InsideFlow) {
        const Flow before = *flow;
        const Container empty = container;
        int pending = layout.pendingCount;
        fillLines(&container, node);
        int lines = style->isBalanced && !layout.isMeasuring && !flow->floats.count && layout.count - firstInside < 200 ? linesFrom(firstInside) : 0;
        if (lines > 1 && lines < 7) { // as narrow as they can be without one more
            double least = 0, most = container.width * (1 - 1.0 / lines);
            for (int turn = 0; turn < 8; turn++) {
                double less = turn < 7 ? (least + most) / 2 : least;
                layout.count = firstInside;
                layout.pendingCount = pending;
                *flow = before;
                container = empty;
                container.less = less;
                fillLines(&container, node);
                if (turn < 7) { if (linesFrom(firstInside) > lines || widestFrom(firstInside, container.x + container.width - less)) most = less; else least = less; }
            }
        }
    } else if (style->inside == InsideTable) layOutTable(&container, node);
    else if (style->inside == InsideFlex) layOutFlex(&container, node);
    else layOutGrid(&container, node);
    if (style->display == DisplayListItem && layout.marker.text && layout.marker.node == node) { startLine(&container); finishLine(&container); } // nothing in it but the dot
    if (bottom > 0 || isApart) settle(flow);
    if (isApart) {
        double below = belowFloats(flow, CLEAR_LEFT | CLEAR_RIGHT);
        if (below > flow->y) flow->y = below;
        free(flow->floats.list);
        flow->floats = outerFloats;
    }
    node->scrollRange = 0;
    if (wanted >= 0 || least > 0 || most >= 0) {
        // What does not fit reaches out of the block. Only what belongs to a table gets higher by it, and what has a height by its width.
        int grows = style->display == DisplayCell || style->inside == InsideTable || (hasRatio && clip < 0);
        settle(flow);
        double natural = flow->y + bottom - start.top, height = natural;
        if (wanted >= 0 && (natural < wanted || !grows)) height = wanted;
        if (!grows && most >= 0 && height > most) height = most;
        if (height < least) height = least;
        if (isScroller && clip >= 0 && natural > height + 0.5 && height > 0) node->scrollRange = natural - height;
        flow->y = start.top + height - bottom;
        // What is written on a button is in its middle.
        if (node->control && node->control->kind > ControlOption && style->inside == InsideFlow && height > natural) moveItems(firstInside, layout.count, 0, (height - natural) / 2);
    }
    flow->y += bottom;
    if (!start.isKnown) start.top = placeOf(flow);
    flow->starts = start.outer;
    double height = start.isKnown ? flow->y - start.top : 0;
    for (int index = 0; index < 2; index++) {
        int item = index ? box : clip;
        if (item < 0) continue;
        layout.items[item].x = x;
        layout.items[item].y = start.top;
        layout.items[item].width = width;
        layout.items[item].height = height;
    }
    if (field >= 0) { layout.items[field].y = start.top + top; layout.items[field].height = height > top + bottom ? height - top - bottom : 0; }
    int isMoved = style->shift[0].pixels != 0 || style->shift[0].percent != 0 || style->shift[1].pixels != 0 || style->shift[1].percent != 0;
    if (layout.pendingCount && (style->position != PositionStatic || isMoved || !node->parent)) {
        double borders[4];
        for (int side = 0; side < 4; side++) borders[side] = edgeWidth(style, side);
        double tall = node->parent || height > layout.height ? height : layout.height;
        placePending(first, x + borders[SideLeft], start.top + borders[SideTop], width - borders[SideLeft] - borders[SideRight], tall - borders[SideTop] - borders[SideBottom], !node->parent);
    }
    if (node->scrolled > node->scrollRange) node->scrolled = node->scrollRange;
    if (node->scrollRange > 0) {
        moveItems(firstInside, layout.count, 0, -node->scrolled);
        double inner = height - edgeWidth(style, SideTop) - edgeWidth(style, SideBottom), size = inner * height / (height + node->scrollRange);
        if (size < 24) size = inner < 24 ? inner : 24;
        Item *mark = addItem(ItemScroller, node);
        mark->x = x + width - edgeWidth(style, SideRight) - 8;
        mark->width = 5;
        mark->y = start.top + edgeWidth(style, SideTop) + (inner - size) * node->scrolled / node->scrollRange;
        mark->height = size;
    }
    node->shifted[0] = isMoved ? pixelsOf(style->shift[0], width) : 0; node->shifted[1] = isMoved ? pixelsOf(style->shift[1], height) : 0;
    if (isMoved) moveItems(first, layout.count, node->shifted[0], node->shifted[1]);
    if (style->position == PositionRelative) {
        const Length *offsets = style->offsets;
        moveItems(first, layout.count, offsets[SideLeft].isAuto ? -pixelsOf(offsets[SideRight], available) : pixelsOf(offsets[SideLeft], available),
                  offsets[SideTop].isAuto ? (offsets[SideBottom].percent != 0 ? 0 : -offsets[SideBottom].pixels) : offsets[SideTop].percent != 0 ? 0 : offsets[SideTop].pixels);
    }
    addMargin(flow, pixelsOf(style->margin[SideBottom], room));
    if (!layout.isMeasuring) return 0;
    double needed = !style->width.isAuto && style->width.percent == 0 && !(style->inside == InsideTable && width < container.needed + left + right) ? width : container.needed + left + right;
    return limited(needed, style->leastWidth, style->mostWidth, -1, inside) + marginLeft + marginRight;
}

// MARK: - The page

// Elements with a place of their own are drawn after the others around them, in layers, one after
// another as their z-index says and else as they are in the document. A layer that is closed has all
// layers of what is in it between its own; those in one that is open are beside it. The page is one too.
typedef struct {
    const Node *node;
    int parent, level;          // parent: the closed one it is in
    int isClosed;
    int below, above;           // when its own box is drawn, and when the rest is; between are those with a level under 0
    int last;                   // when the last thing in it is drawn
} Layer;
static struct { Layer *list; int count; } layers;

static int makesLayer(const Node *node, int *isClosed) {
    const Style *style = node->style;
    int isPlacedByOther = node->parent && node->parent->style && (node->parent->style->inside == InsideFlex || node->parent->style->inside == InsideGrid), hasLevel = style->hasLevel && (style->position != PositionStatic || isPlacedByOther);
    *isClosed = hasLevel || style->opacity < 1 || style->isKept || hasPictures(&style->mask) || style->clipShape || style->filters[0] || style->filters[1] || style->turn || style->isIsolated || style->position == PositionFixed || style->position == PositionSticky;
    return *isClosed || style->position != PositionStatic;
}

static void findLayers(Node *node, int layer, int closed) {
    int isClosed;
    if (node->kind == NodeElement) {
        if (!node->style || node->style->display == DisplayNone) return;
        if (node->parent && makesLayer(node, &isClosed)) {
            Layer *list = growList(layers.list, layers.count, sizeof *list);
            layers.list = list;
            layer = layers.count++;
            list[layer] = (Layer){ node, closed, node->style->hasLevel && isClosed ? node->style->level : 0, isClosed, 0, 0, 0 };
            if (isClosed) closed = layer;
        }
    }
    node->layer = layer;
    if (node->wrapper) node->wrapper->layer = node->wrapper->first->layer = layer;     // what is drawn is the text in it
    for (Node *inside = firstWithin(node); inside; inside = nextBeside(inside)) findLayers(inside, layer, closed);
}

typedef struct { int parent, level, layer; } Rank;
static int compareRanks(const void *left, const void *right) {
    const Rank *one = left, *other = right;
    if (one->parent != other->parent) return one->parent < other->parent ? -1 : 1;
    if (one->level != other->level) return one->level < other->level ? -1 : 1;
    return one->layer < other->layer ? -1 : 1;
}

// `starts` says where in the ranks the layers in each one begin.
static int orderLayer(int number, const Rank *ranks, const int *starts, int next) {
    Layer *layer = &layers.list[number];
    int rank = starts[number], end = layers.count - 1;
    layer->below = next++;
    if (layer->isClosed) for (; rank < end && ranks[rank].parent == number && ranks[rank].level < 0; rank++) next = orderLayer(ranks[rank].layer, ranks, starts, next);
    layer->above = next++;
    if (layer->isClosed) for (; rank < end && ranks[rank].parent == number; rank++) next = orderLayer(ranks[rank].layer, ranks, starts, next);
    layer->last = next - 1;
    return next;
}

static int compareVeils(const void *left, const void *right) {
    const Veil *one = left, *other = right;
    if (one->first != other->first) return one->first < other->first ? -1 : 1;
    return one->end > other->end ? -1 : one->end < other->end;
}

// Puts the items in the order they are drawn, and notes what is seen through as a whole. Again after
// that is another for some of them.
void orderItems(Document *document, Page *page) {
    doubtBehind();
    if (page->isOrdered) {
        Item *before = malloc((size_t)(page->count + 1) * sizeof *before);
        if (!before) return;
        for (int index = 0; index < page->count; index++) before[page->items[index].laid] = page->items[index];
        free(page->items);
        page->items = before;
        free(page->veils);
        page->veils = NULL;
        page->veilCount = 0;
    } else for (int index = 0; index < page->count; index++) page->items[index].laid = index;
    page->isOrdered = 1;
    layers.list = growList(NULL, 0, sizeof *layers.list);
    layers.list[0] = (Layer){ document->root, -1, 0, 1, 0, 0, 0 };
    layers.count = 1;
    findLayers(document->root, 0, 0);
    int count = layers.count, stepCount = count * 2;
    if (count == 1) { free(layers.list); return; }
    Rank *ranks = malloc((size_t)count * sizeof *ranks);
    int *starts = calloc((size_t)count, sizeof *starts), *places = calloc((size_t)stepCount + 1, sizeof *places);
    Item *items = malloc((size_t)(page->count + 1) * sizeof *items);
    if (ranks && starts && places && items) {
        for (int layer = 1; layer < count; layer++) ranks[layer - 1] = (Rank){ layers.list[layer].parent, layers.list[layer].level, layer };
        qsort(ranks, (size_t)count - 1, sizeof *ranks, compareRanks);
        for (int rank = count - 2; rank >= 0; rank--) starts[ranks[rank].parent] = rank;
        orderLayer(0, ranks, starts, 0);
        #define STEP(item) ((item)->kind == ItemBox && (item)->node == layers.list[(item)->node->layer].node ? layers.list[(item)->node->layer].below : layers.list[(item)->node->layer].above)
        for (int index = 0; index < page->count; index++) places[STEP(&page->items[index]) + 1]++;
        for (int step = 0; step < stepCount; step++) places[step + 1] += places[step];
        // places[step] is where its items begin now, and where those of the next do once they are all there.
        for (int layer = 0; layer < count; layer++) {
            const Layer *one = &layers.list[layer];
            int first = places[one->below], end = places[one->last + 1];
            double opacity = layer ? one->node->style->opacity : 1;
            int isChanged = layer && (hasPictures(&one->node->style->mask) || one->node->style->clipShape || one->node->style->filters[0] || one->node->turned || one->node->style->isKept);
            if ((opacity >= 1 && !isChanged) || first == end) continue;
            page->veils = growList(page->veils, page->veilCount, sizeof *page->veils);
            page->veils[page->veilCount++] = (Veil){ first, end, opacity >= 1 ? 1 : opacity > 0 ? opacity : 0, isChanged ? (Node *)one->node : NULL, (Node *)one->node };
        }
        if (page->veilCount > 1) qsort(page->veils, (size_t)page->veilCount, sizeof *page->veils, compareVeils);
        for (int index = 0; index < page->count; index++) items[places[STEP(&page->items[index])]++] = page->items[index];
        #undef STEP
        free(page->items);
        page->items = items;
    } else free(items);
    free(places);
    free(starts);
    free(ranks);
    free(layers.list);
}

// What of the page an item can be seen in: the part all elements around it that cut off what is in them leave.
static void finishClips(void);

// isOutside: what cuts off an element that is turned, as it is seen; otherwise only what is turned with it counts.
static const Clip *clipAround(const Node *own, int isOutside) {
    const Node *node = own;
    // A thing that has a place of its own is only cut off by what it is placed in.
    for (int isFree = 0; node; node = node->parent) {
        if (node != own && node->clip && (!isFree || node->turned || (node->kind == NodeElement && node->style->position != PositionStatic))) return node->clip;
        if (node->kind == NodeElement && (node == own || !isFree || node->style->position != PositionStatic)) {
            isFree = node->style->position == PositionAbsolute;
            if (node->style->position == PositionFixed) return NULL;
        }
        if (node->turned && !(isOutside && node == own)) return NULL;
    }
    return NULL;
}
static const Clip *clipFor(const Item *item) { return clipAround(item->node, 0); }

// How an element is turned, from where its box is.
void placeTurned(Node *node, const Item *box, const Item *around) {
    const Style *style = node->style, *outer = node->parent ? node->parent->style : NULL;
    double x = box->x, y = box->y, width = box->width, height = box->height;
    if (box->kind == ItemImage) { // which is without its borders
        x -= edgeAndPadding(style, SideLeft, width); y -= edgeAndPadding(style, SideTop, width);
        width += edgesOf(style, SideLeft, SideRight, width); height += edgesOf(style, SideTop, SideBottom, box->width);
    }
    const double room[4] = { around ? around->x : x, around ? around->y : y, around ? around->width : width, around ? around->height : height };
    node->turned->forth = flatFor(style, x, y, width, height, outer, room);
    node->turned->isSeen = turnedBack(&node->turned->forth, &node->turned->back);
}

static void findTurns(void) {
    int count = 0;
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index], *around = NULL;
        Node *node = item->node;
        if ((item->kind != ItemBox && item->kind != ItemImage) || !node->style->isTurned || node->turned) continue;
        if (node->parent && node->parent->style->perspective > 0) for (int other = index; other >= 0 && !around; other--) if (layout.items[other].kind == ItemBox && layout.items[other].node == node->parent) around = &layout.items[other];
        node->turned = takeFromPool(&layout.document->layoutPool, sizeof *node->turned);
        placeTurned(node, item, around);
        count++;
    }
    for (int index = 0; index < layout.count; index++) {
        const Node *around = layout.items[index].node;
        while (count && around && !around->turned) around = around->parent;
        layout.items[index].turned = around ? around->turned : NULL;
    }
    for (int index = 0; count && index < layout.count; index++) {
        const Node *node = layout.items[index].node;
        if (!node->turned || layout.items[index].kind > ItemImage) continue;
        const Node *around = node->parent;
        while (around && !around->turned) around = around->parent;
        node->turned->outer = around ? around->turned : NULL;
    }
}

// The same after an element began or ceased to be turned.
void renewTurns(Document *document, Page *shown) {
    layout.document = document;
    layout.items = shown->items;
    layout.count = shown->count;
    for (int index = 0; index < layout.count; index++) for (Node *node = layout.items[index].node; node && node->turned; node = node->parent) node->turned = NULL;
    findTurns();
    finishClips();
}

static void finishClips(void) {
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        if (item->kind != ItemClip) continue;
        Clip *clip = takeFromPool(&layout.document->layoutPool, sizeof *clip);
        const Clip *outer = clipFor(item);
        *clip = (Clip){ item->x, item->y, item->x + item->width, item->y + item->height };
        if (outer) {
            if (outer->left > clip->left) clip->left = outer->left;
            if (outer->top > clip->top) clip->top = outer->top;
            if (outer->right < clip->right) clip->right = outer->right;
            if (outer->bottom < clip->bottom) clip->bottom = outer->bottom;
        }
        item->node->clip = clip;
    }
    for (int index = 0; index < layout.count; index++) {
        Item *item = &layout.items[index];
        item->clip = clipFor(item);
        if (item->turned && item->turned == item->node->turned) item->node->turned->clip = clipAround(item->node, 1);
    }
}

// Where links to a part of the page lead: to the first thing that is drawn of it, or after it.
static void findTops(void) {
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        if (item->isFixed || item->kind == ItemAtom || item->kind == ItemAside) continue;
        double top = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y;
        for (Node *node = item->node; node && node->top < 0; node = node->parent) node->top = top > 0 ? top : 0;
    }
    Node *unknown = NULL, *root = layout.document->root;
    for (Node *node = root; node; node = nodeAfter(node, root)) {
        if (node->top < 0) { if (!unknown) unknown = node; continue; }
        for (; unknown && unknown != node; unknown = nodeAfter(unknown, root)) unknown->top = node->top;
        unknown = NULL;
    }
}

// For scripts: where every element is, or the lines an inline one is written in.
static void findPlaces(void) {
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        if (item->kind == ItemBox && !item->node->place.isKnown) item->node->place = (Spot){ item->x, item->y, item->width, item->height, item->isFixed ? 2 : 1, 1 };
    }
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        double top = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y, height = item->kind == ItemText ? ascentOf(&item->style->font) + descentOf(&item->style->font) : item->height;
        if (item->kind == ItemAtom || item->kind == ItemAside || item->kind == ItemClip || item->kind == ItemScroller) continue;
        for (Node *node = item->node; node && !node->place.isBlock; node = node->parent) {
            Spot *place = &node->place;
            if (!place->isKnown) { *place = (Spot){ item->x, top, item->width, height, item->isFixed ? 2 : 1, 0 }; continue; }
            double right = place->x + place->width, bottom = place->y + place->height;
            if (item->x < place->x) place->x = item->x;
            if (top < place->y) place->y = top;
            place->width = (item->x + item->width > right ? item->x + item->width : right) - place->x;
            place->height = (top + height > bottom ? top + height : bottom) - place->y;
        }
    }
}

static int sticks(const Node *node) { return node->kind == NodeElement && node->style && node->style->position == PositionSticky && !node->style->offsets[SideTop].isAuto; }

// What stays in sight, and all that is in it.
static void findSticks(void) {
    int count = 0;
    for (int index = 0; index < layout.count; index++) {
        const Item *item = &layout.items[index];
        Node *node = item->node;
        if (item->kind != ItemBox || !sticks(node) || node->stick || item->isFixed) continue;
        int isInside = 0;       // of something that is scrolled itself, or cuts it off: it only stays there
        for (const Node *around = node->parent; around; around = around->parent) isInside |= around->style && around->style->overflow && !isAmong(around->name, "html body");
        if (isInside) continue;
        Stick *stick = takeFromPool(&layout.document->layoutPool, sizeof *stick);
        const Style *style = node->style, *outer = node->parent ? node->parent->style : NULL;
        double end = 1e9;
        for (int other = 0; other < layout.count; other++) if (layout.items[other].kind == ItemBox && layout.items[other].node == node->parent) { end = layout.items[other].y + layout.items[other].height - edgeAndPadding(outer, SideBottom, layout.items[other].width); break; }
        double room = end - item->y - item->height - pixelsOf(style->margin[SideBottom], item->width);
        *stick = (Stick){ pixelsOf(style->offsets[SideTop], layout.height), item->y, room > 0 ? room : 0 };
        node->stick = stick;
        count++;
    }
    if (count) for (int index = 0; index < layout.count; index++) {
        const Node *around = layout.items[index].node;
        while (around && !around->stick) around = around->parent;
        if (around) layout.items[index].stick = around->stick;
    }
}

// Nothing is kept of a block when anything in it is another, or the style of what it is in.
static void noteOther(Node *node) { for (; node && !node->isOther; node = node->parent) { node->isOther = 1; node->keepsWidths = 0; node->lines = NULL; } }

static void compareLaid(const Document *document, Node *node) { // after what it is in
    node->isOther = 0;
    node->isRestyled = node->laidStyle != node->style || node->laidRound != document->laidRound;
    if (node->isRestyled || node->laidText != node->text || node->laidParent != node->parent || node->laidFirst != node->first || (node->parent && node->parent->isRestyled)) noteOther(node);
    if (node->laidNext != node->next) noteOther(node->parent);
    node->laidStyle = node->style; node->laidText = node->text; node->laidParent = node->parent; node->laidFirst = node->first; node->laidNext = node->next;
    node->laidRound = document->laidRound;
}

static void forget(Node *node) {
    compareLaid(layout.document, node);
    node->stick = NULL;
    node->turned = NULL;
    node->shifted[0] = node->shifted[1] = 0;
    node->place.isKnown = node->place.isBlock = 0;
    node->measured = NotMeasured;
    node->top = node->knownHeight = -1;
    node->wrapper = NULL;
    node->clip = NULL;
    node->layer = 0;
}

static void dropPage(Page *result) { forgetKept(); free(result->items); free(result->veils); memset(result, 0, sizeof *result); }

void layOutDocument(Document *document, double width, double height, Page *result) {
    Flow flow = { 0 };
    memset(&layout, 0, sizeof layout);
    useFonts(document);
    emptyPool(&document->layoutPool);
    forgetDrawings(document, 0);        // something about them may be another now
    layout.document = document;
    for (Image *image = document->images; image; image = image->next) image->movesPage = 0;
    layout.width = width;
    layout.height = height;
    layout.given = nothingGiven;
    if (document->laidWith.address != document->address || document->laidWith.fonts != fontsInUse() || document->laidWith.hasScripts != pagesHaveScripts || document->linesPool.pieceCount > document->linePieces * 2 + 16) document->laidRound++;
    document->laidWith.address = document->address; document->laidWith.fonts = fontsInUse(); document->laidWith.hasScripts = pagesHaveScripts;
    const int isAll = document->linesRound != document->laidRound;
    if (isAll) emptyPool(&document->linesPool);
    document->linesRound = document->laidRound;
    doubtMoving(document);
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        forget(node);
        for (int which = 0; which < 2; which++) if (node->generated[which]) { forget(node->generated[which]); forget(node->generated[which]->first); }
    }
    // The background of the page is that of its root, or else its body's.
    Node *look = document->root->style->background >> 24 || !isInDocument(document, document->body) ? document->root : document->body;
    const Style *root = document->root->style;
    if (!(root->background >> 24) && hasPictures(&root->backdrop)) look = document->root;
    uint32_t background = look->style->background;
    const Backdrops backdrop = look->style->backdrop;
    look->style->background = 0;
    look->style->backdrop = (Backdrops){ NULL, 0 };
    if (document->root->style->display != DisplayNone) layOutBlock(&flow, document->root, 0, width);
    look->style->background = background;
    look->style->backdrop = backdrop;
    for (int index = 0; index < backdrop.count; index++) backdrop.list[index].image = backdrop.list[index].picture ? imageAt(document, backdrop.list[index].base, backdrop.list[index].picture) : NULL;
    settle(&flow);
    free(flow.floats.list);
    free(layout.lines);
    free(layout.words);
    if (isAll) document->linePieces = document->linesPool.pieceCount;
    findTops();
    if (pagesHaveScripts) findPlaces();
    findTurns();
    finishClips();
    findSticks();
    const Page before = *result;
    dropPage(result);           // orderItems sees whether what is behind something is still the same
    *result = (Page){ .items = layout.items, .count = layout.count, .width = width, .height = flow.y, .document = document, .background = background, .backdrop = hasPictures(&backdrop) ? look : NULL,
                      .focus = before.focus, .hasRing = before.hasRing, .selection = { before.selection[0], before.selection[1] }, .isSelected = before.isSelected };
    int textCount = 0;
    for (int index = 0; index < layout.count; index++) {
        Item *item = &layout.items[index];
        double bottom = item->y + (item->kind == ItemText ? descentOf(&item->style->font) : item->height), right = item->x + item->width;
        if (item->kind == ItemText) item->number = item->isMarker ? -1 : textCount++;
        if (item->style->isHidden || item->isFixed || item->kind > ItemText) continue;
        if (item->clip) { if (bottom > item->clip->bottom) bottom = item->clip->bottom; if (right > item->clip->right) right = item->clip->right; }
        for (const Turned *turned = item->turned; turned; turned = turned->outer) {
            double left = item->x, top = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y;
            boundsOnFlat(&turned->forth, &left, &top, &right, &bottom);
            if (turned->clip) { right = fmin(right, turned->clip->right); bottom = fmin(bottom, turned->clip->bottom); }
        }
        if (bottom > result->height) result->height = bottom;
        if (right > result->width) result->width = right;
    }
    orderItems(document, result);
    forgetLooks(document);
    // Styles that go by the size of an element can be others now, and then so can the sizes.
    static int turn;
    int isOther = 0;
    for (int index = 0; document->hasContainers && turn < 4 && index < result->count; index++) {
        const Item *item = &result->items[index];
        Node *node = item->node;
        if (item->kind != ItemBox || !node->style->isContainer) continue;
        double across = item->width - edgesOf(node->style, SideLeft, SideRight, item->width), down = item->height - edgesOf(node->style, SideTop, SideBottom, item->width);
        if (fabs(across - node->roomWidth) > 0.05) isOther = 1;
        node->roomWidth = across; node->roomHeight = down;
    }
    if (!isOther) { compareOver(result); return; }
    turn++;
    styleDocument(document, width, height);
    layOutDocument(document, width, height, result);
    turn--;
}

void freePage(Page *result) { forgetBehind(); dropPage(result); }

// From a place on the page to where that is in something turned. 0: it cannot be seen there.
int placeInTurned(const Turned *turned, double *x, double *y) {
    if (turned->outer && !placeInTurned(turned->outer, x, y)) return 0;
    if (!turned->isSeen || (turned->clip && (*x < turned->clip->left || *x >= turned->clip->right || *y < turned->clip->top || *y >= turned->clip->bottom))) return 0;
    return placeOnFlat(&turned->back, x, y);
}

Node *nodeAt(const Page *shown, double x, double y, double scroll) {
    for (int index = shown->count - 1; index >= 0; index--) {
        const Item *item = &shown->items[index];
        if (item->kind == ItemAtom || item->kind == ItemAside || item->kind == ItemClip || item->style->isHidden || item->style->isPassed) continue;
        double top = item->y, height = item->height, at = y - scroll + scrollFor(item, scroll), across = x;
        if (item->turned && !placeInTurned(item->turned, &across, &at)) continue;
        if (item->kind == ItemText) { double ascent = ascentOf(&item->style->font); top -= ascent; height = ascent + descentOf(&item->style->font); }
        if (item->clip && (across < item->clip->left || across >= item->clip->right || at < item->clip->top || at >= item->clip->bottom)) continue;
        if (across >= item->x - item->lead && across < item->x + item->width && at >= top && at < top + height) return item->node;
    }
    return NULL;
}
