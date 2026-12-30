// Tables, flexible boxes and grids: blocks whose contents share out the room between them.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Layout.h"

#define SPAN_LIMIT 1000
#define REFIT_LIMIT 3           // of boxes in boxes that are laid out again when their height is known

static void *takeList(int count, size_t size) { return takeFromPool(&layout.document->layoutPool, (size_t)(count > 0 ? count : 1) * size); }

// MARK: - Things that were laid out and then get another height

typedef struct { int first, last; double x, y, available, width, height; } Part;   // its items; the outer height

static double marginsDown(const Node *node, double room) { return marginsOf(node->style, SideTop, SideBottom, room); }

static void layOutPart(Part *part, Node *node, double x, double y, double available, double width) { // width with borders, or negative
    part->first = layout.count;
    part->x = x; part->y = y;
    part->available = available;
    part->width = width;
    part->height = layOutAlone(node, x, y, available, (Given){ width, -1, 1 });
    part->last = layout.count;
}

// A block fills the room by itself: negative. A picture or a control has a width of its own unless it is given this one.
static double filledWidth(Node *node, double room) {
    const Style *style = node->style;
    if (!style->width.isAuto || !(node->control || isPictured(node))) return -1;
    return limited(room - marginsOf(style, SideLeft, SideRight, room), style->leastWidth, style->mostWidth, room, style->isBorderBox ? 0 : edgesOf(style, SideLeft, SideRight, room));
}

static void movePart(Part *part, double right, double down) {
    moveItems(part->first, part->last, right, down);
    part->x += right;
    part->y += down;
}

static int dependsOnHeight(Node *node) {
    if (node->style->inside == InsideFlex || node->style->inside == InsideGrid || (node->control && node->control->kind > ControlOption)) return 1;     // what is on a button is in its middle
    for (Node *child = firstWithin(node); child; child = nextBeside(child)) {
        if (child->kind != NodeElement || child->style->display == DisplayNone) continue;
        if (child->style->height.percent != 0 || child->style->leastHeight.percent != 0 || (isPlaced(child->style) && !child->style->offsets[SideBottom].isAuto)) return 1;
    }
    return 0;
}

// Makes it so high, margins and all. `shift` is how far down its contents go.
static void stretchPart(Part *part, Node *node, double height, double shift) {
    double more = height - part->height;
    if (more < 0.01 && more > -0.01) return;
    if (more > 0 && shift == 0 && layout.refitDepth < REFIT_LIMIT && dependsOnHeight(node)) {
        // Once more, now that the height is known. What was made of it before is not drawn.
        for (int index = part->first; index < part->last; index++) {
            Item *item = &layout.items[index];
            if (item->isPending) { item->isPending = 0; layout.pendingCount--; }
            item->kind = ItemAtom;
            item->span = 0;
        }
        layout.refitDepth++;
        part->first = layout.count;
        layOutAlone(node, part->x, part->y, part->available, (Given){ part->width, height - marginsDown(node, part->available), 1 });
        part->last = layout.count;
        layout.refitDepth--;
    } else {
        for (int index = part->first; index < part->last; index++) {
            Item *item = &layout.items[index];
            if (item->node == node && (item->kind == ItemBox || item->kind == ItemClip || item->kind == ItemImage || item->kind == ItemField)) item->height += more; else item->y += shift;
        }
    }
    part->height = height;
}

// MARK: - Rows of cells, for tables and grids

typedef struct {
    Node *node;
    int row, column, rowSpan, columnSpan;
    Part part;
} Cell;
typedef struct { Node *node, *group; double top, bottom, least; int box, groupBox; } Row;
typedef struct { double least, most, percent, fraction, width, left; int isFixed, isUsed, byElement; } Column;    // byElement: a <col> says how wide
typedef struct {
    Cell *cells;
    Row *rows;
    Column *columns;
    int cellCount, rowCount, columnCount;
    double gapAcross, gapDown;
} Cells;

static Column *columnAt(Cells *cells, int column) {
    while (cells->columnCount <= column) {
        cells->columns = growList(cells->columns, cells->columnCount, sizeof *cells->columns);
        memset(&cells->columns[cells->columnCount++], 0, sizeof *cells->columns);
    }
    return &cells->columns[column];
}

static Row *addRow(Cells *cells, Node *node, Node *group) {
    cells->rows = growList(cells->rows, cells->rowCount, sizeof *cells->rows);
    Row *row = &cells->rows[cells->rowCount++];
    *row = (Row){ .node = node, .group = group, .box = -1, .groupBox = -1 };
    return row;
}

static Cell *addCell(Cells *cells, Node *node, int row, int column, int rowSpan, int columnSpan) {
    cells->cells = growList(cells->cells, cells->cellCount, sizeof *cells->cells);
    Cell *cell = &cells->cells[cells->cellCount++];
    *cell = (Cell){ .node = node, .row = row, .column = column, .rowSpan = rowSpan, .columnSpan = columnSpan };
    columnAt(cells, column + columnSpan - 1);
    cells->columns[column].isUsed = 1;
    return cell;
}

static void freeCells(Cells *cells) { free(cells->cells); free(cells->rows); free(cells->columns); }

static double widthOfCell(const Cells *cells, const Cell *cell) {
    const Column *last = &cells->columns[cell->column + cell->columnSpan - 1];
    return last->left + last->width - cells->columns[cell->column].left;
}

static void placeColumns(Cells *cells, double x) {
    for (int index = 0; index < cells->columnCount; index++) {
        cells->columns[index].left = x;
        x += cells->columns[index].width + (cells->columns[index].isUsed ? cells->gapAcross : 0);
    }
}

// Gives every cell its place and every row its height, below `y`. The cells are in the order of their rows.
static double layOutCells(Cells *cells, double y, enum Place across) {
    int next = 0, isGrid = across != PlaceNormal;
    double *needed = calloc((size_t)cells->rowCount + 1, sizeof *needed);     // how far down each row has to reach
    if (!needed) return y;
    for (int number = 0; number < cells->rowCount; number++) {
        Row *row = &cells->rows[number];
        row->top = y;
        row->bottom = y + row->least;
        for (; next < cells->cellCount && cells->cells[next].row == number; next++) {
            Cell *cell = &cells->cells[next];
            double width = widthOfCell(cells, cell), left = cells->columns[cell->column].left;
            const Style *style = cell->node->style;
            if (isGrid) {
                enum Place place = style->justifySelf != PlaceNormal ? style->justifySelf : across;
                int isLoose = style->margin[SideLeft].isAuto || style->margin[SideRight].isAuto;
                if (place != PlaceStretch || (isLoose && style->width.isAuto) || style->width.isAuto > 1) {
                    double outer = fittingWidth(cell->node, width), spare = width - outer;
                    if (isLoose) place = style->margin[SideLeft].isAuto ? style->margin[SideRight].isAuto ? PlaceCenter : PlaceEnd : PlaceStart;
                    layOutPart(&cell->part, cell->node, left + (place == PlaceCenter ? spare / 2 : place == PlaceEnd ? spare : 0), y, width, outer - marginsOf(style, SideLeft, SideRight, width));
                } else layOutPart(&cell->part, cell->node, left, y, width, cell->node->control ? filledWidth(cell->node, width) : -1);
            } else layOutPart(&cell->part, cell->node, left, y, width, width);
            int last = number + cell->rowSpan - 1;
            if (y + cell->part.height > needed[last]) needed[last] = y + cell->part.height;
        }
        if (needed[number] > row->bottom) row->bottom = needed[number];
        y = row->bottom + (number + 1 < cells->rowCount ? cells->gapDown : 0);
    }
    free(needed);
    return y;
}

static double heightOfCell(const Cells *cells, const Cell *cell) { return cells->rows[cell->row + cell->rowSpan - 1].bottom - cells->rows[cell->row].top; }

// MARK: - Tables

static int spanFrom(const Node *cell, const char *name) {
    const char *text = attributeOf(cell, name);
    int span = text ? atoi(text) : 1;
    return span < 0 ? 1 : span > SPAN_LIMIT ? SPAN_LIMIT : span;
}

typedef struct { Cells cells; int *busy; int busyCount, groupStart, column; Node *loose; } Table;    // busy: until which row a column is taken

static void addTableCell(Table *table, Node *node) {
    Cells *cells = &table->cells;
    int row = cells->rowCount - 1, rowSpan = spanFrom(node, "rowspan"), columnSpan = spanFrom(node, "colspan"), column = table->column;
    if (columnSpan < 1) columnSpan = 1;
    if (rowSpan < 1) rowSpan = SPAN_LIMIT;
    while (column < table->busyCount && table->busy[column] > row) column++;
    if (column > SPAN_LIMIT) return;
    for (int index = table->busyCount; index < column + columnSpan; index++) { table->busy = growList(table->busy, index, sizeof *table->busy); table->busy[index] = 0; table->busyCount++; }
    for (int index = column; index < column + columnSpan; index++) table->busy[index] = row + rowSpan;
    addCell(cells, node, row, column, rowSpan, columnSpan);
    table->column = column + columnSpan;
}

static void beginRow(Table *table, Node *node, Node *group) {
    addRow(&table->cells, node, group);
    table->column = 0;
    table->loose = NULL;
}

static void endGroup(Table *table) { // cells do not reach out of it
    Cells *cells = &table->cells;
    for (int index = cells->cellCount - 1; index >= 0 && cells->cells[index].row >= table->groupStart; index--) {
        Cell *cell = &cells->cells[index];
        if (cell->row + cell->rowSpan > cells->rowCount) cell->rowSpan = cells->rowCount - cell->row;
    }
    for (int index = 0; index < table->busyCount; index++) if (table->busy[index] > cells->rowCount) table->busy[index] = cells->rowCount;
    table->groupStart = cells->rowCount;
}

static int holdsRows(Node *node) {
    for (Node *child = node->first; child; child = child->next) if (child->kind == NodeElement && (child->style->display == DisplayRow || child->style->display == DisplayRowGroup)) return 1;
    return 0;
}

static void gatherRows(Table *table, Node *parent, Node *group, int part) { // part: 0 the head, 1 the middle, 2 the foot, 3 all
    for (Node *node = firstWithin(parent); node; node = nextBeside(node)) {
        enum Display display = node->kind == NodeElement ? node->style->display : DisplayBlock;
        if (isGone(node) || isEmptyText(node) || display == DisplayCaption || display == DisplayColumn) continue;
        if (node->kind == NodeElement && isPlaced(node->style)) continue;
        int own = strcmp(node->name, "thead") == 0 ? 0 : strcmp(node->name, "tfoot") == 0 ? 2 : 1;
        if (part != 3 && own != part) continue;
        if (display == DisplayRowGroup || (display != DisplayRow && display != DisplayCell && node->kind == NodeElement && holdsRows(node))) {
            endGroup(table);
            gatherRows(table, node, display == DisplayRowGroup ? node : group, 3);
            endGroup(table);
        } else if (display == DisplayRow) {
            beginRow(table, node, group);
            for (Node *cell = firstWithin(node); cell; cell = nextBeside(cell)) {
                if (isGone(cell) || isEmptyText(cell) || (cell->kind == NodeElement && isPlaced(cell->style))) continue;
                addTableCell(table, cell->kind == NodeText ? wrapperOf(cell) : cell);
            }
        } else { // in a table without a row
            Node *cell = node->kind == NodeText ? wrapperOf(node) : node;
            if (display != DisplayCell || !table->loose) { beginRow(table, NULL, group); if (display == DisplayCell) table->loose = node; }
            addTableCell(table, cell);
        }
    }
}

static int gatherColumns(Cells *cells, Node *parent, int column) {
    for (Node *node = parent->first; node; node = node->next) {
        if (node->kind != NodeElement || node->style->display != DisplayColumn) continue;
        if (strcmp(node->name, "colgroup") == 0 && node->first) { column = gatherColumns(cells, node, column); continue; }
        const Length *width = &node->style->width;
        for (int span = spanFrom(node, "span"); span > 0 && column < cells->columnCount; span--, column++) {
            Column *one = &cells->columns[column];
            if (width->isAuto) continue;
            one->byElement = 1;
            if (width->percent != 0) one->percent = width->percent;
            else { one->least = one->most = width->pixels; one->isFixed = 1; }
        }
    }
    return column;
}

// Adds what is missing to the columns a cell goes over, to the wide ones more.
static void widenColumns(Cells *cells, const Cell *cell, double least, double most) {
    double sumLeast = 0, sumMost = 0;
    Column *columns = &cells->columns[cell->column];
    int count = 0;
    for (int index = 0; index < cell->columnSpan; index++) {
        sumLeast += columns[index].least;
        sumMost += columns[index].most;
        if (!columns[index].isUsed) continue;
        count++;
        if (index) { sumLeast += cells->gapAcross; sumMost += cells->gapAcross; }
    }
    double moreLeast = least - sumLeast, moreMost = most - sumMost;
    for (int index = 0; index < cell->columnSpan; index++) {
        if (!columns[index].isUsed) continue;
        double share = sumMost > 0 ? columns[index].most / sumMost : 1.0 / count;
        if (moreMost > 0) columns[index].most += moreMost * share;
        if (moreLeast > 0) columns[index].least += moreLeast * share;
        if (columns[index].most < columns[index].least) columns[index].most = columns[index].least;
    }
}

static void measureColumns(Cells *cells) {
    for (int isWide = 0; isWide < 2; isWide++) for (int index = 0; index < cells->cellCount; index++) {
        const Cell *cell = &cells->cells[index];
        double least, most;
        if ((cell->columnSpan > 1) != isWide) continue;
        widthsOf(cell->node, -1, &least, &most);
        if (isWide) { widenColumns(cells, cell, least, most); continue; }
        Column *column = &cells->columns[cell->column];
        const Length *width = &cell->node->style->width;
        if (!width->isAuto && width->percent > column->percent) column->percent = width->percent;
        if (!width->isAuto && width->percent == 0) {
            if (!column->isFixed || most > column->most) column->most = most > column->least ? most : column->least;
            column->isFixed = 1;
        } else if (most > column->most && !column->isFixed) column->most = most;
        if (least > column->least) column->least = least;
        if (column->most < column->least) column->most = column->least;
    }
}

// Gives each column of one kind (0: nothing was said about it, 1: a width, 2: a part) of what is left as much
// as it wants of all they want. isMore: besides what it has; otherwise that is part of it.
static double shareAmong(Cells *cells, int kind, double left, double sum, int isMore) {
    for (int index = 0; index < cells->columnCount; index++) {
        Column *column = &cells->columns[index];
        double wish = kind == 2 ? column->percent : fmax(column->most, 1), part = sum > 0 ? left * wish / sum : 0;
        if (!column->isUsed || (column->percent > 0 ? 2 : column->isFixed ? 1 : 0) != kind) continue;
        if (!isMore && part < column->width) part = column->width;
        column->width = isMore ? column->width + part : part;
        left -= part;
        sum -= wish;
    }
    return left;
}

// Shares `total` out among the columns, in the order other browsers do.
static void shareWidth(Cells *cells, double total) {
    Column *columns = cells->columns;
    double shared = cells->gapAcross < 0 ? -cells->gapAcross : 0;       // a border that is one with that of the next column counts once
    double percents = 0, sums[3] = { 0, 0, 0 }, taken = 0;
    int counts[3] = { 0, 0, 0 };
    for (int index = 0; index < cells->columnCount; index++) {
        Column *column = &columns[index];
        if (percents + column->percent > 100) column->percent = 100 - percents;
        percents += column->percent;
        if (column->isUsed && shared > 0) { column->least -= shared; column->most -= shared; total -= shared; }
        column->width = column->least;
    }
    double left = total;
    for (int index = 0; index < cells->columnCount; index++) {
        const Column *column = &columns[index];
        int kind = column->percent > 0 ? 2 : column->isFixed ? 1 : 0;
        left -= column->least;
        if (!column->isUsed) continue;
        counts[kind]++;
        sums[kind] += kind == 2 ? column->percent : fmax(column->most, 1);
        if (!kind) taken += column->least;
    }
    for (int kind = 2; kind > 0; kind--) for (int index = 0; index < cells->columnCount && left > 0; index++) {
        Column *column = &columns[index];
        if ((column->percent > 0 ? 2 : column->isFixed ? 1 : 0) != kind) continue;
        double more = (kind == 2 ? total * column->percent / 100 : column->most) - column->width;
        if (more <= 0) continue;
        if (more > left) more = left;
        column->width += more;
        left -= more;
    }
    if (left > 0 && counts[0]) left = shareAmong(cells, 0, left + taken, sums[0], 0);
    if (left > 0.01 && counts[1]) left = shareAmong(cells, 1, left, sums[1], 1);
    if (left > 0.01 && counts[2] && percents < 100) left = shareAmong(cells, 2, left, sums[2], 1);
    if (left < -0.01) { // some must have more than their share, and the others give it
        double beyond = 0;
        for (int index = 0; index < cells->columnCount; index++) beyond += columns[index].width - columns[index].least;
        for (int index = 0; index < cells->columnCount && beyond > 0; index++) columns[index].width += fmax(left, -beyond) * (columns[index].width - columns[index].least) / beyond;
    }
    int count = counts[0] + counts[1] + counts[2];
    if (left > 0.01) for (int index = 0; index < cells->columnCount; index++) if (columns[index].isUsed) columns[index].width += left / count;
    for (int index = 0; index < cells->columnCount; index++) if (columns[index].isUsed && shared > 0) { columns[index].width += shared; columns[index].least += shared; columns[index].most += shared; }
}

// For table-layout: fixed. What is in the cells does not matter, only what the first row and <col> say.
static void shareFixed(Cells *cells, double total) {
    double pixels = 0, percents = 0;
    int autos = 0, count = cells->columnCount;
    double *fixed = takeList(count, sizeof *fixed), *percent = takeList(count, sizeof *percent);
    for (int index = 0; index < cells->cellCount; index++) {
        const Cell *cell = &cells->cells[index];
        const Style *style = cell->node->style;
        if (cell->row != 0 || style->width.isAuto) continue;
        double wide = pixelsOf(style->width, 0) + (style->isBorderBox || style->width.percent != 0 ? 0 : edgesOf(style, SideLeft, SideRight, 0));
        for (int column = cell->column; column < cell->column + cell->columnSpan && column < count; column++) if (style->width.percent != 0) percent[column] = style->width.percent / cell->columnSpan; else fixed[column] = wide / cell->columnSpan;
    }
    for (int index = 0; index < count; index++) {
        const Column *column = &cells->columns[index];
        if (column->byElement && percent[index] <= 0 && column->percent > 0) percent[index] = column->percent;
        if (column->byElement && fixed[index] <= 0 && percent[index] <= 0 && column->isFixed) fixed[index] = column->most;
        if (percent[index] > 0) percents += percent[index]; else if (fixed[index] > 0) pixels += fixed[index]; else autos++;
    }
    double whole = pixels + percents * total / 100, left = total - pixels;
    int isScaled = !autos || whole > total;
    for (int index = 0; index < count; index++) {
        Column *column = &cells->columns[index];
        if (percent[index] > 0) column->width = isScaled ? fmax(0, left) * percent[index] / percents : total * percent[index] / 100;
        else if (fixed[index] > 0) column->width = fixed[index] * (isScaled && percents <= 0 && pixels < total ? total / pixels : 1);
        else column->width = isScaled ? 0 : (total - whole) / autos;
    }
}

static int hasBoxLook(const Node *node) {
    if (node && pagesHaveScripts) return 1;     // they ask where it is
    if (!node) return 0;
    for (int side = 0; side < 4; side++) if (node->style->borders[side].isShown && node->style->borders[side].width > 0) return 1;
    return node->style->background >> 24 != 0;
}

static void placeBox(int item, double x, double y, double width, double height) {
    if (item < 0) return;
    Item *box = &layout.items[item];
    box->x = x; box->y = y; box->width = width; box->height = height;
}

// Whether there are only parts of a table in a block that is none itself: they get a table around them, as wide as they need.
// Pages make a <table> a block so that it can be scrolled.
int holdsTable(Node *node) {
    int count = 0;
    for (Node *child = firstWithin(node); child; child = nextBeside(child)) {
        if (isGone(child) || isEmptyText(child)) continue;
        if (child->kind != NodeElement || isPlaced(child->style) || child->style->floating) return 0;
        enum Display display = child->style->display;
        if (display == DisplayRowGroup || display == DisplayRow || display == DisplayCell) count++;
        else if (display != DisplayCaption && display != DisplayColumn) return 0;
    }
    return count > 0;
}

void layOutTable(Container *container, Node *node) {
    const Style *style = container->style;
    Table table = { 0 };
    Cells *cells = &table.cells;
    for (int part = 0; part < 3; part++) gatherRows(&table, node, NULL, part);
    endGroup(&table);
    free(table.busy);
    gatherColumns(cells, node, 0);
    cells->gapAcross = style->spacing[0];
    cells->gapDown = style->spacing[1];
    if (style->collapsesBorders) { // borders of cells beside each other are in the same place
        const Style *cell = cells->cellCount ? cells->cells[cells->cellCount / 2].node->style : NULL;
        cells->gapAcross = cell && cell->borders[SideLeft].isShown && cell->borders[SideRight].isShown ? -cell->borders[SideLeft].width : 0;
        cells->gapDown = cell && cell->borders[SideTop].isShown && cell->borders[SideBottom].isShown ? -cell->borders[SideTop].width : 0;
    }
    if (style->collapsesBorders && cells->cellCount && cells->gapDown == 0) { // lines of the rows themselves have room of their own between them
        const Node *row = cells->cells[cells->cellCount / 2].node->parent;
        const Style *lines = row ? row->style : NULL;
        for (int side = SideTop; lines && lines->display == DisplayRow && side <= SideBottom; side += SideBottom - SideTop) if (lines->borders[side].isShown) cells->gapDown = fmax(cells->gapDown, lines->borders[side].width);
    }
    double outside = style->collapsesBorders ? 0 : 1, gaps = 0, sumLeast = 0, sumMost = 0, highest = 0;    // spacing is around the outermost cells too
    measureColumns(cells);
    int used = 0;
    for (int index = 0; index < cells->columnCount; index++) {
        const Column *column = &cells->columns[index];
        used += column->isUsed;
        sumLeast += column->least;
        sumMost += column->most;
        if (column->percent > 0 && column->most * 100 / column->percent > highest) highest = column->most * 100 / column->percent;
    }
    if (used) gaps = cells->gapAcross * (used - 1 + 2 * outside);
    if (highest > sumMost) sumMost = highest;

    if (layout.isMeasuring) {
        container->needed = (container->width >= ENDLESS / 2 ? sumMost : sumLeast) + gaps;
        for (Node *caption = node->first; caption; caption = caption->next) if (caption->kind == NodeElement && caption->style->display == DisplayCaption && !isGone(caption)) {
            double least, most;
            widthsOf(caption, -1, &least, &most);
            if (least > container->needed) container->needed = least;
        }
        freeCells(cells);
        return;
    }

    int isImplied = style->inside != InsideTable;
    if (isImplied) { // the size of the block is not that of the table in it
        container->width = fmax(sumLeast + gaps, fmin(sumMost + gaps, container->width));
        container->height = -1;
    }
    double y = container->flow->y;
    for (Node *caption = node->first; caption; caption = caption->next)
        if (caption->kind == NodeElement && caption->style->display == DisplayCaption && !isGone(caption)) y += layOutAlone(caption, container->x, y, container->width, (Given){ -1, -1, 1 });
    if (cells->cellCount) {
        if (style->hasFixedTable && !style->width.isAuto && !isImplied) shareFixed(cells, container->width - gaps); else shareWidth(cells, container->width - gaps);
        placeColumns(cells, container->x + outside * cells->gapAcross);
        double left = container->x + outside * cells->gapAcross, width = container->width - 2 * outside * cells->gapAcross;
        y += outside * cells->gapDown;
        for (int index = 0; index < cells->rowCount; index++) { // backgrounds are behind all cells
            Row *row = &cells->rows[index];
            if (hasBoxLook(row->group) && (!index || row->group != cells->rows[index - 1].group)) { row->groupBox = layout.count; addItem(ItemBox, row->group); }
            if (hasBoxLook(row->node)) { row->box = layout.count; addItem(ItemBox, row->node); }
            if (row->node && !row->node->style->height.isAuto && row->node->style->height.percent == 0) row->least = row->node->style->height.pixels;
        }
        double bottom = layOutCells(cells, y, PlaceNormal);
        if (container->height >= 0 && bottom + outside * cells->gapDown < container->flow->y + container->height && cells->rowCount) {
            // A table that is to be higher: the rows share what is left.
            double more = (container->flow->y + container->height - bottom - outside * cells->gapDown) / cells->rowCount;
            for (int index = 0; index < cells->rowCount; index++) { cells->rows[index].top += more * index; cells->rows[index].bottom += more * (index + 1); }
            for (int index = 0; index < cells->cellCount; index++) movePart(&cells->cells[index].part, 0, more * cells->cells[index].row);
            bottom += more * cells->rowCount;
        }
        for (int index = 0; index < cells->cellCount; index++) {
            Cell *cell = &cells->cells[index];
            double height = heightOfCell(cells, cell), spare = height - cell->part.height;
            enum VerticalAlign align = cell->node->style->verticalAlign;
            stretchPart(&cell->part, cell->node, height, align == VerticalMiddle ? spare / 2 : align == VerticalBottom ? spare : 0);
        }
        for (int index = 0, start = 0; index < cells->rowCount; index++) {
            Row *row = &cells->rows[index];
            if (row->groupBox >= 0) start = index;
            placeBox(row->box, left, row->top, width, row->bottom - row->top);
            if (row->group && cells->rows[start].group == row->group) placeBox(cells->rows[start].groupBox, left, cells->rows[start].top, width, row->bottom - cells->rows[start].top);
        }
        y = bottom + outside * cells->gapDown;
    }
    container->flow->y = y;
    freeCells(cells);
}

// MARK: - What flexible boxes and grids have in common

// The things in it, texts as blocks of their own, in the order the page wants; how many. To be freed.
static int gatherThings(Container *container, Node *parent, Node ***things) {
    Node **list = NULL;
    int count = 0;
    for (Node *node = firstWithin(parent); node; node = nextBeside(node)) {
        if (isGone(node) || isEmptyText(node)) continue;
        if (node->kind == NodeElement && isPlaced(node->style)) { addPlaceholder(node, container->x, container->flow->y); continue; }
        if (node->kind == NodeElement && node->style->display == DisplayContents) { // as if what is in it were here
            Node **inner;
            int innerCount = gatherThings(container, node, &inner);
            for (int index = 0; index < innerCount; index++) { list = growList(list, count, sizeof *list); list[count++] = inner[index]; }
            free(inner);
            continue;
        }
        list = growList(list, count, sizeof *list);
        list[count++] = node->kind == NodeText ? wrapperOf(node) : node;
    }
    for (int index = 1; index < count; index++) { // few have an order, so this is quick
        Node *node = list[index];
        int place = index;
        for (; place > 0 && list[place - 1]->style->order > node->style->order; place--) list[place] = list[place - 1];
        list[place] = node;
    }
    *things = list;
    return count;
}

// How far in the first of `count` things begins, and how much more is between them.
static double startOf(enum Place place, double spare, int count, double *between) {
    *between = 0;
    if (place == PlaceCenter) return spare / 2;
    if (place == PlaceEnd) return spare;
    if (spare <= 0) return 0;
    if (place == PlaceBetween && count > 1) *between = spare / (count - 1);
    if (place == PlaceAround) { *between = spare / count; return *between / 2; }
    if (place == PlaceEvenly) { *between = spare / (count + 1); return *between; }
    return 0;
}

// MARK: - Flexible boxes

typedef struct { Node *node; double base, least, most, width; int isFrozen; Part part; } Thing;     // widths with margins

static double between(double value, double least, double most) { return value > most && most >= least ? most : value < least ? least : value; }

// Lets the things of a line grow or shrink until they fill it, none beyond its own limits.
static void fitLine(Thing *things, int count, double room) {
    double sum = 0;
    for (int index = 0; index < count; index++) { things[index].width = between(things[index].base, things[index].least, things[index].most); sum += things[index].width; things[index].isFrozen = 0; }
    int isGrowing = sum < room;
    for (int turn = 0; turn <= count; turn++) {
        double left = room, factors = 0, wrong = 0;
        for (int index = 0; index < count; index++) {
            const Thing *thing = &things[index];
            left -= thing->isFrozen ? thing->width : thing->base;
            if (!thing->isFrozen) factors += isGrowing ? thing->node->style->grow : thing->node->style->shrink * thing->base;
        }
        if (factors <= 0) { for (int index = 0; index < count; index++) if (!things[index].isFrozen) things[index].width = between(things[index].base, things[index].least, things[index].most); return; }
        if (isGrowing && factors < 1) left *= factors;
        for (int index = 0; index < count; index++) {
            Thing *thing = &things[index];
            if (thing->isFrozen) continue;
            double factor = isGrowing ? thing->node->style->grow : thing->node->style->shrink * thing->base, wanted = thing->base + left * factor / factors;
            thing->width = between(wanted, thing->least, thing->most);
            wrong += thing->width - wanted;
        }
        if (wrong < 0.01 && wrong > -0.01) return;
        // Those at a limit stay there, and the others share what that changes.
        for (int index = 0; index < count; index++) {
            Thing *thing = &things[index];
            if (thing->isFrozen) continue;
            double factor = isGrowing ? thing->node->style->grow : thing->node->style->shrink * thing->base, wanted = thing->base + left * factor / factors;
            if ((wrong > 0 && thing->width > wanted + 0.001) || (wrong < 0 && thing->width < wanted - 0.001)) thing->isFrozen = 1;
        }
    }
}

static enum Place alignOf(const Node *node, const Style *around) {
    enum Place place = node->style->alignSelf != PlaceNormal ? node->style->alignSelf : around->alignItems;
    return place == PlaceNormal ? PlaceStretch : place;
}

static void layOutColumn(Container *container, Thing *things, int count, double gap) {
    const Style *style = container->style;
    double y = container->flow->y, x = container->x, room = container->width, total = 0, grows = 0;
    for (int index = 0; index < count; index++) {
        Thing *thing = &things[index];
        const Style *own = thing->node->style;
        enum Place place = alignOf(thing->node, style);
        int isLoose = own->margin[SideLeft].isAuto || own->margin[SideRight].isAuto;
        if (place == PlaceStretch && !(isLoose && own->width.isAuto) && own->width.isAuto < 2) layOutPart(&thing->part, thing->node, x, y + total, room, filledWidth(thing->node, room));
        else {
            double outer = fittingWidth(thing->node, room), spare = room - outer;
            if (isLoose) place = own->margin[SideLeft].isAuto ? own->margin[SideRight].isAuto ? PlaceCenter : PlaceEnd : PlaceStart;
            layOutPart(&thing->part, thing->node, x + (place == PlaceCenter ? spare / 2 : place == PlaceEnd ? spare : 0), y + total, room, outer - marginsOf(own, SideLeft, SideRight, room));
        }
        total += thing->part.height + (index + 1 < count ? gap : 0);
        grows += own->grow;
    }
    double spare = container->height - total, down = 0, more = 0;
    if (spare > 0) {
        int autos = 0;
        for (int index = 0; index < count; index++) autos += things[index].node->style->margin[SideTop].isAuto + things[index].node->style->margin[SideBottom].isAuto;
        if (grows <= 0 && !autos) down = startOf(style->justifyContent, spare, count, &more);
        for (int index = 0; index < count; index++) {
            Thing *thing = &things[index];
            const Style *own = thing->node->style;
            if (grows <= 0 && autos && own->margin[SideTop].isAuto) down += spare / autos;
            movePart(&thing->part, 0, down);
            if (grows > 0) {
                double added = spare * own->grow / (grows < 1 ? 1 : grows);
                if (added > 0) stretchPart(&thing->part, thing->node, thing->part.height + added, 0);
                down += added;
            }
            if (grows <= 0 && autos && own->margin[SideBottom].isAuto) down += spare / autos;
            down += more;
        }
        total = container->height;
    }
    container->flow->y = y + total;
}

void layOutFlex(Container *container, Node *node) {
    const Style *style = container->style;
    double room = container->width, gap = layout.isMeasuring ? style->gap[0].pixels : pixelsOf(style->gap[0], room), gapDown = style->gap[1].pixels;
    Node **nodes;
    int count = gatherThings(container, node, &nodes);
    Thing *things = takeList(count, sizeof *things);
    for (int index = 0; index < count; index++) things[style->isReversed ? count - 1 - index : index].node = nodes[index];
    free(nodes);

    if (layout.isMeasuring) {
        double sumLeast = 0, sumMost = 0, widest = 0, widestMost = 0;
        for (int index = 0; index < count; index++) {
            double least, most;
            widthsOf(things[index].node, -1, &least, &most);
            const Length *basis = &things[index].node->style->basis;
            if (!basis->isAuto && basis->percent == 0 && basis->pixels > most) most = basis->pixels;
            sumLeast += least; sumMost += most;
            if (least > widest) widest = least;
            if (most > widestMost) widestMost = most;
        }
        double gaps = count > 1 ? gap * (count - 1) : 0;
        int isMost = container->width >= ENDLESS / 2;
        container->needed = style->isColumn ? (isMost ? widestMost : widest) : isMost ? sumMost + gaps : style->wraps ? widest : sumLeast + gaps;
        return;
    }
    if (!count) return;
    if (style->isColumn) { layOutColumn(container, things, count, gapDown); return; }

    for (int index = 0; index < count; index++) {
        Thing *thing = &things[index];
        const Style *own = thing->node->style;
        double margins = marginsOf(own, SideLeft, SideRight, room), edges = edgesOf(own, SideLeft, SideRight, room), inside = own->isBorderBox ? 0 : edges, least, most;
        widthsOf(thing->node, room, &least, &most);
        thing->base = own->basis.isAuto ? most : between(pixelsOf(own->basis, room) + inside, edges, ENDLESS) + margins;
        // It does not get narrower than its longest word, unless the page says so.
        double content = thing->node->least - marginsOf(own, SideLeft, SideRight, 0) + margins;
        thing->least = own->overflow ? edges + margins : !own->width.isAuto && most < content ? most : content;
        if (!own->leastWidth.isAuto) thing->least = pixelsOf(own->leastWidth, room) + inside + margins;
        thing->most = own->mostWidth.isAuto ? ENDLESS : pixelsOf(own->mostWidth, room) + inside + margins;
        if (thing->least > thing->most) thing->least = thing->most;
    }
    double y = container->flow->y;
    for (int start = 0, end; start < count; start = end) {
        double used = 0, cross = 0;
        for (end = start; end < count; end++) {
            double width = between(things[end].base, things[end].least, things[end].most) + (end > start ? gap : 0);
            if (style->wraps && end > start && used + width > room + 0.01) break;
            used += width;
        }
        int inLine = end - start, autos = 0;
        fitLine(things + start, inLine, room - gap * (inLine - 1));
        used = gap * (inLine - 1);
        for (int index = start; index < end; index++) { used += things[index].width; autos += things[index].node->style->margin[SideLeft].isAuto + things[index].node->style->margin[SideRight].isAuto; }
        double spare = room - used, more = 0, x = container->x, share = autos && spare > 0 ? spare / autos : 0;
        enum Place justify = style->justifyContent;
        if (style->isReversed) justify = justify == PlaceEnd ? PlaceStart : justify == PlaceStart || justify == PlaceNormal ? PlaceEnd : justify;
        if (!autos) x += startOf(justify, spare, inLine, &more);
        for (int index = start; index < end; index++) {
            Thing *thing = &things[index];
            const Style *own = thing->node->style;
            if (own->margin[SideLeft].isAuto) x += share;
            layOutPart(&thing->part, thing->node, x, y, room, thing->width - marginsOf(own, SideLeft, SideRight, room));
            if (thing->part.height > cross) cross = thing->part.height;
            x += thing->width + gap + more + (own->margin[SideRight].isAuto ? share : 0);
        }
        if (start == 0 && end == count && container->height > cross) cross = container->height;
        for (int index = start; index < end; index++) {
            Thing *thing = &things[index];
            const Style *own = thing->node->style;
            enum Place place = alignOf(thing->node, style);
            double under = cross - thing->part.height;
            int topIsLoose = own->margin[SideTop].isAuto, bottomIsLoose = own->margin[SideBottom].isAuto;
            if (topIsLoose || bottomIsLoose) movePart(&thing->part, 0, topIsLoose ? bottomIsLoose ? under / 2 : under : 0);
            else if (place == PlaceCenter || place == PlaceEnd) movePart(&thing->part, 0, place == PlaceCenter ? under / 2 : under);
            else if (place == PlaceStretch && own->height.isAuto) stretchPart(&thing->part, thing->node, cross, 0);
        }
        y += cross + (end < count ? gapDown : 0);
    }
    container->flow->y = y;
}

// MARK: - Grids

// Finds a name in the picture a page draws of its grid with words: "head head" "side main".
static int findArea(const char *areas, const char *name, Cell *cell) {
    int row = -1, found = 0;
    for (const char *place = areas; place && *place;) {
        char quote = *place++;
        if (quote != '"' && quote != '\'') continue;
        row++;
        for (int column = 0; *place && *place != quote; ) {
            while (isBlank(*place)) place++;
            const char *from = place;
            while (*place && *place != quote && !isBlank(*place)) place++;
            if (place == from) break;
            if ((size_t)(place - from) == strlen(name) && strncmp(from, name, (size_t)(place - from)) == 0) {
                if (!found) { cell->row = row; cell->column = column; found = 1; }
                if (column >= cell->column) cell->columnSpan = column - cell->column + 1;
                cell->rowSpan = row - cell->row + 1;
            }
            column++;
        }
        if (*place) place++;
    }
    return found;
}

static int countAreaColumns(const char *areas) {
    int count = 0;
    if (!areas) return 0;
    const char *place = areas + strcspn(areas, "\"'");
    if (!*place) return 0;
    for (char quote = *place++; *place && *place != quote; count++) {
        while (isBlank(*place)) place++;
        if (*place == quote) break;
        while (*place && *place != quote && !isBlank(*place)) place++;
    }
    return count;
}

// From lines to a place and a span; whether there is a place.
static int readLines(const Lines *lines, int count, int *start, int *span) {
    int from = lines->start < 0 ? count + 2 + lines->start : lines->start, to = lines->end < 0 ? count + 2 + lines->end : lines->end;
    *span = lines->span > 0 ? lines->span : from > 0 && to > from ? to - from : 1;
    if (*span > 100) *span = 100;
    if (from <= 0 && to > 0) from = to - *span;
    if (from <= 0) return 0;
    *start = from - 1 > 200 ? 200 : from - 1;
    return 1;
}

static int compareCells(const void *left, const void *right) {
    const Cell *one = left, *other = right;
    return one->row != other->row ? one->row - other->row : one->column - other->column;
}

typedef struct { char *taken; int columns, rows; } Map;    // of the places of a grid

static int isFree(const Map *map, int row, int column, int rowSpan, int columnSpan) {
    if (column + columnSpan > map->columns) return 0;
    for (int y = row; y < row + rowSpan && y < map->rows; y++) for (int x = column; x < column + columnSpan; x++) if (map->taken[y * map->columns + x]) return 0;
    return 1;
}

static void occupy(Map *map, const Cell *cell) {
    if (cell->row + cell->rowSpan > map->rows) {
        int rows = (cell->row + cell->rowSpan) * 2;
        char *longer = takeList(rows * map->columns, 1);
        if (map->rows) memcpy(longer, map->taken, (size_t)(map->rows * map->columns));
        map->taken = longer;
        map->rows = rows;
    }
    for (int y = cell->row; y < cell->row + cell->rowSpan; y++) for (int x = cell->column; x < cell->column + cell->columnSpan && x < map->columns; x++) map->taken[y * map->columns + x] = 1;
}

static double sizeOfTrack(const Track *track, double room) { // to know how many fit
    const Length *size = track->least.isAuto ? &track->most : &track->least;
    double width = pixelsOf(*size, room);
    return width > 1 ? width : 1;
}

// The columns a page asks for, with those that repeat as often as there is room.
static int spreadTracks(const Tracks *tracks, double room, double gap, int thingCount, Track *spread, int limit) {
    double fixed = 0, repeated = 0;
    int repeatedCount = 0, count = 0, times = 1;
    for (int index = 0; index < tracks->count; index++) {
        double size = sizeOfTrack(&tracks->tracks[index], room) + gap;
        if (tracks->tracks[index].repeat == RepeatOnce) fixed += size; else { repeated += size; repeatedCount++; }
    }
    if (repeatedCount && room < ENDLESS / 2) times = (int)((room + gap - fixed) / repeated);
    if (times < 1) times = 1;
    for (int index = 0; index < tracks->count && count < limit; index++) {
        if (tracks->tracks[index].repeat == RepeatOnce) { spread[count++] = tracks->tracks[index]; continue; }
        int most = tracks->tracks[index].repeat == RepeatFit ? (thingCount + repeatedCount - 1) / repeatedCount : limit;
        for (int time = 0; time < times && (time == 0 || time < most); time++) for (int one = 0; one < repeatedCount && count < limit; one++) spread[count++] = tracks->tracks[index + one];
        index += repeatedCount - 1;
    }
    return count;
}

// How wide the columns are: what was said, what is in them, and shares of the rest.
static void sizeColumns(Cells *cells, const Track *tracks, int trackCount, double room, int stretches) {
    double left = room - cells->gapAcross * (cells->columnCount - 1), wish = 0;
    int autos = 0;
    for (int index = 0; index < cells->columnCount; index++) {
        Column *column = &cells->columns[index];
        const Track *track = index < trackCount ? &tracks[index] : NULL;
        double least = column->least, most = column->most;
        column->fraction = track ? track->fraction : 0;
        column->isFixed = 0;
        if (track && !track->least.isAuto) column->least = column->most = pixelsOf(track->least, room);
        if (track && !track->least.isAuto && track->most.isAuto && column->fraction <= 0) column->most = most > column->least ? most : column->least;
        if (track && !track->most.isAuto) { double limit = pixelsOf(track->most, room); column->most = track->least.isAuto && most < limit ? most : limit; column->isFixed = 1; if (track->least.isAuto && least > limit) column->least = limit; }
        if (column->most < column->least) column->most = column->least;
        column->width = column->least;
        if (column->fraction <= 0) { left -= column->least; wish += column->most - column->least; autos += !column->isFixed; }
    }
    // The shares: a column whose contents need more than its share keeps what it needs.
    double fractions = 0;
    for (int turn = 0; turn <= cells->columnCount; turn++) {
        double rest = left;
        fractions = 0;
        for (int index = 0; index < cells->columnCount; index++) {
            const Column *column = &cells->columns[index];
            if (column->fraction > 0 && !column->isFixed) fractions += column->fraction; else if (column->fraction > 0) rest -= column->least;
        }
        if (fractions <= 0) { left = rest; break; }
        // Columns by their contents come first.
        double part = rest > wish ? wish : rest > 0 ? rest : 0, unit = (rest - part) / (fractions < 1 ? 1 : fractions);
        int isChanged = 0;
        for (int index = 0; index < cells->columnCount; index++) {
            Column *column = &cells->columns[index];
            if (column->fraction <= 0 || column->isFixed) continue;
            if (column->least > unit * column->fraction + 0.01) { column->isFixed = 1; isChanged = 1; }
            else column->width = unit * column->fraction;
        }
        if (!isChanged) { left = part; break; }
    }
    double part = wish > 0 ? (left >= wish ? 1 : left > 0 ? left / wish : 0) : 0, rest = left - wish * part;
    for (int index = 0; index < cells->columnCount; index++) {
        Column *column = &cells->columns[index];
        if (column->fraction > 0) continue;
        column->width += (column->most - column->least) * part;
        if (stretches && fractions <= 0 && rest > 0 && autos && !column->isFixed) column->width += rest / autos;
    }
}

void layOutGrid(Container *container, Node *node) {
    const Style *style = container->style;
    double room = container->width;
    Cells cells = { .gapAcross = layout.isMeasuring ? style->gap[0].pixels : pixelsOf(style->gap[0], room), .gapDown = style->gap[1].pixels };
    Node **nodes;
    int count = gatherThings(container, node, &nodes);
    Track *tracks = takeList(200, sizeof *tracks);
    int trackCount = spreadTracks(&style->columns, room, cells.gapAcross, count, tracks, 200), areaColumns = countAreaColumns(style->areas);
    int columnCount = trackCount > areaColumns ? trackCount : areaColumns > 0 ? areaColumns : 1;

    // Where everything goes: first what has a place, then the others where there is room, row by row.
    Cell *all = takeList(count, sizeof *all);
    char *isKnown = takeList(count, 1);
    for (int index = 0; index < count; index++) {
        Cell *cell = &all[index];
        const Style *own = nodes[index]->style;
        *cell = (Cell){ .node = nodes[index], .row = -1, .column = -1, .rowSpan = 1, .columnSpan = 1 };
        if (own->area && style->areas && findArea(style->areas, own->area, cell)) { isKnown[index] = 1; continue; }
        int hasColumn = readLines(&own->columnLines, trackCount, &cell->column, &cell->columnSpan), hasRow = readLines(&own->rowLines, style->rows.count, &cell->row, &cell->rowSpan);
        isKnown[index] = hasColumn && hasRow;
        if (cell->column + cell->columnSpan > columnCount && hasColumn) columnCount = cell->column + cell->columnSpan;
        if (cell->columnSpan > columnCount) columnCount = cell->columnSpan;
    }
    free(nodes);
    Map map = { NULL, columnCount, 0 };
    for (int index = 0; index < count; index++) if (isKnown[index]) occupy(&map, &all[index]);
    for (int index = 0, row = 0, column = 0; index < count; index++) {
        Cell *cell = &all[index];
        if (isKnown[index]) continue;
        if (cell->row >= 0) { cell->column = 0; while (!isFree(&map, cell->row, cell->column, cell->rowSpan, cell->columnSpan) && cell->column + cell->columnSpan < columnCount) cell->column++; }
        else if (cell->column >= 0) {
            if (cell->column < column) row++;
            while (!isFree(&map, row, cell->column, cell->rowSpan, cell->columnSpan)) row++;
            cell->row = row;
            column = cell->column + cell->columnSpan;
        } else {
            while (!isFree(&map, row, column, cell->rowSpan, cell->columnSpan)) if (++column >= columnCount) { column = 0; row++; }
            cell->row = row;
            cell->column = column;
            column += cell->columnSpan;
        }
        occupy(&map, cell);
    }
    if (count > 1) qsort(all, (size_t)count, sizeof *all, compareCells);
    columnAt(&cells, columnCount - 1);
    int rowCount = style->rows.count;
    for (int index = 0; index < count; index++) {
        addCell(&cells, all[index].node, all[index].row, all[index].column, all[index].rowSpan, all[index].columnSpan);
        if (all[index].row + all[index].rowSpan > rowCount) rowCount = all[index].row + all[index].rowSpan;
    }
    for (int index = 0; index < columnCount; index++) cells.columns[index].isUsed = 1;
    double shares = 0;
    for (int index = 0; index < rowCount; index++) {
        Row *row = addRow(&cells, NULL, NULL);
        const Track *track = index < style->rows.count ? &style->rows.tracks[index] : NULL;
        if (track && !track->least.isAuto && track->least.percent == 0) row->least = track->least.pixels;
        if (track) shares += track->fraction;
    }
    for (int isWide = 0; isWide < 2; isWide++) for (int index = 0; index < cells.cellCount; index++) {
        const Cell *cell = &cells.cells[index];
        double least, most;
        if ((cell->columnSpan > 1) != isWide) continue;
        widthsOf(cell->node, -1, &least, &most);
        if (cell->node->style->overflow) least = 0;
        if (isWide) { if (cell->columnSpan < columnCount || !trackCount) widenColumns(&cells, cell, least, most); continue; }
        Column *column = &cells.columns[cell->column];
        if (least > column->least) column->least = least;
        if (most > column->most) column->most = most;
    }

    if (layout.isMeasuring) {
        int isMost = layout.isMost;
        double sum = cells.gapAcross * (columnCount - 1);
        double share = 0;       // with all the room they want, columns that take shares are as wide as the one that wants most for its share
        for (int index = 0; isMost && index < columnCount && index < trackCount; index++) if (tracks[index].fraction > 0) { double one = cells.columns[index].most / (tracks[index].fraction > 1 ? tracks[index].fraction : 1); if (one > share) share = one; }
        for (int index = 0; index < columnCount; index++) {
            const Track *track = index < trackCount ? &tracks[index] : NULL;
            double size = isMost && track && track->fraction > 0 ? share * track->fraction : isMost ? cells.columns[index].most : cells.columns[index].least;
            int isOpen = isMost && track && track->fraction <= 0 && track->most.isAuto;     // minmax(0, auto): as wide as what is in it, if there is room
            if (track && !track->least.isAuto && track->least.percent == 0 && (track->least.pixels > size || (track->fraction <= 0 && !isOpen))) size = track->least.pixels;
            sum += size;
        }
        container->needed = sum;
        freeCells(&cells);
        return;
    }

    int stretches = style->justifyContent == PlaceNormal || style->justifyContent == PlaceStretch;
    sizeColumns(&cells, tracks, trackCount, room, stretches);
    double more = 0, left = container->x, used = cells.gapAcross * (columnCount - 1);
    for (int index = 0; index < columnCount; index++) used += cells.columns[index].width;
    if (!stretches) left += startOf(style->justifyContent, room - used, columnCount, &more);
    cells.gapAcross += more;
    placeColumns(&cells, left);
    double top = container->flow->y, bottom = layOutCells(&cells, top, style->justifyItems == PlaceNormal ? PlaceStretch : style->justifyItems);
    double spare = top + container->height - bottom;
    if (container->height >= 0 && spare > 0 && rowCount) {
        // The rows that take shares get what is left, or else all; or the rows stay together where the page wants them.
        enum Place place = style->alignContent;
        int isShared = shares > 0 || place == PlaceNormal || place == PlaceStretch;
        double between = 0, down = isShared ? 0 : startOf(place, spare, rowCount, &between);
        double *moves = takeList(rowCount, sizeof *moves);
        for (int index = 0; index < rowCount; index++) {
            const Track *track = index < style->rows.count ? &style->rows.tracks[index] : NULL;
            double added = !isShared ? 0 : shares > 0 ? (track ? spare * track->fraction / shares : 0) : spare / rowCount;
            moves[index] = down;
            cells.rows[index].top += down;
            down += added;
            cells.rows[index].bottom += down;
            down += between;
        }
        for (int index = 0; index < cells.cellCount; index++) movePart(&cells.cells[index].part, 0, moves[cells.cells[index].row]);
        bottom = top + container->height;
    }
    for (int index = 0; index < cells.cellCount; index++) {
        Cell *cell = &cells.cells[index];
        enum Place place = alignOf(cell->node, style);
        double height = heightOfCell(&cells, cell), under = height - cell->part.height;
        if (place == PlaceCenter || place == PlaceEnd) movePart(&cell->part, 0, place == PlaceCenter ? under / 2 : under);
        else if (place == PlaceStretch && cell->node->style->height.isAuto && !isPictured(cell->node)) stretchPart(&cell->part, cell->node, height, 0);
    }
    container->flow->y = bottom;
    freeCells(&cells);
}
