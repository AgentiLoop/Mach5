// Draws the part of a page that is in sight, on the processor.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Paint.h"

static uint32_t faded(uint32_t color, double opacity) { return opacity >= 1 ? color : (color & 0xFFFFFF) | (uint32_t)((color >> 24) * (opacity < 0 ? 0 : opacity)) << 24; }

typedef struct { const Picture *picture; int left; int right; uint32_t color; uint32_t alpha; uint32_t solid; } AreaFilling;
static void fillAreaRows(void *context, int from_, int until_) {
    const AreaFilling *all = context;
    const Picture *picture = all->picture;
    const int left = all->left;
    const int right = all->right;
    const uint32_t color = all->color;
    const uint32_t alpha = all->alpha;
    const uint32_t solid = all->solid;
    for (int y = from_; y < until_; y++) {
        uint32_t *row = rowAt(picture, y);
        if (alpha == 255) for (int x = left; x < right; x++) row[x] = solid;
        else for (int x = left; x < right; x++) row[x] = inMemory(mix(inMemory(row[x]), color, alpha));
    }
}

// Places are in pixels of the picture and may be outside it.
static void fillArea(const Picture *picture, int left, int top, int right, int bottom, uint32_t color) {
    uint32_t alpha = color >> 24, solid = inMemory(color);
    if (left < window.left) left = window.left;
    if (top < window.top) top = window.top;
    if (right > window.right) right = window.right;
    if (bottom > window.bottom) bottom = window.bottom;
    if (!alpha) return;
    doRows(fillAreaRows, &(AreaFilling){ picture, left, right, color, alpha, solid }, top, bottom, right - left);
}

// A rounded rectangle, or, with `width`, only its border.
static void fillRound(const Picture *picture, int left, int top, int right, int bottom, double radius, double width, uint32_t color) {
    double most = (right - left < bottom - top ? right - left : bottom - top) / 2.0;
    if (radius > most) radius = most;
    Shape shape = { left, top, right, bottom, { radius, radius, radius, radius }, { radius, radius, radius, radius }, radius >= 0.5 }, hole = insideShape(&shape, (double[]){ width, width, width, width });
    fillShape(picture, &shape, width > 0 ? &hole : NULL, color);
}

static const Page *paintedPage;

// MARK: - Pictures

#define LARGEST_DRAWN 4000000.0     // of a drawing; a larger one is stretched
#define LARGEST_SHOWN 12000000.0    // pixels of a resized picture that are kept to be drawn again

// The picture in that size; NULL: it is too large to be made. Until another size is asked for.
static const uint32_t *pixelsFor(Image *image, int width, int height, int scale) {
    if (image->drawing) { // as sharp as it can be in any size
        if (image->shown && image->shownWidth == width && image->shownHeight == height) return image->shown;
        double pixels = (double)width * height, less = pixels > LARGEST_DRAWN ? sqrt(LARGEST_DRAWN / pixels) : 1;
        free(image->shown);
        image->shown = NULL;
        image->shownWidth = width;
        image->shownHeight = height;
        if (less == 1) return image->shown = drawnPixels(image->drawing, width, height, (double)width / scale, (double)height / scale);
        int columns = (int)(width * less), rows = (int)(height * less);
        if (image->bitmap.pixels && image->bitmap.columns == columns && image->bitmap.rows == rows) return NULL;
        free(image->bitmap.pixels);
        image->bitmap.columns = columns;
        image->bitmap.rows = rows;
        image->bitmap.pixels = columns && rows ? drawnPixels(image->drawing, columns, rows, (double)width / scale, (double)height / scale) : NULL;
        return NULL;
    }
    if (image->board && (double)width * height <= LARGEST_SHOWN) { const uint32_t *pixels = canvasPixels(image, width, height); if (pixels) return pixels; }
    else if (image->board) fetchCanvas(image);
    if (!image->bitmap.pixels || (width == image->bitmap.columns && height == image->bitmap.rows)) return image->bitmap.pixels;
    if (image->shown && image->shownWidth == width && image->shownHeight == height) return image->shown;
    if ((double)width * height > LARGEST_SHOWN) return NULL;
    free(image->shown);
    image->shown = resizedPixels(&image->bitmap, width, height);
    image->shownWidth = width;
    image->shownHeight = height;
    return image->shown;
}

typedef struct { const Picture *picture; const Bitmap *bitmap; const uint32_t *pixels; const Shape *shape; int x; int y; int width; int height; int left; int right; uint32_t tint; } ImageDrawing;
static void drawImageRows(void *context, int from_, int until_) {
    const ImageDrawing *all = context;
    const Picture *picture = all->picture;
    const Bitmap *bitmap = all->bitmap;
    const uint32_t *pixels = all->pixels;
    const Shape *shape = all->shape;
    const int x = all->x;
    const int y = all->y;
    const int width = all->width;
    const int height = all->height;
    const int left = all->left;
    const int right = all->right;
    const uint32_t tint = all->tint;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        int from = (int)((((int64_t)row - y) % height + height) % height), column = (int)((((int64_t)left - x) % width + width) % width);
        const uint32_t *line = pixels ? pixels + (size_t)from * (size_t)width : bitmap->pixels + (size_t)((int64_t)from * bitmap->rows / height) * (size_t)bitmap->columns;
        if (pixels && !tint && !shape->isRound && column + (right - left) <= width) { putRow(to + left, line + column, right - left, 255); continue; }
        double whole, wholeEnd;
        straightPart(shape, row + 0.5, &whole, &wholeEnd);
        for (int place = left; place < right; place++) {
            uint32_t color = pixels ? line[column] : line[(int64_t)column * bitmap->columns / width], part = 256;
            if (++column == width) column = 0;
            if (shape->isRound && (place + 0.5 < whole || place + 0.5 >= wholeEnd)) part = (uint32_t)(part * coverOf(shape, place + 0.5, row + 0.5));
            if (tint) {
                uint32_t seen = (color >> 24) * (tint >> 24) * part / (255 * 256);
                if (seen) to[place] = inMemory(mix(inMemory(to[place]), tint, seen));
                continue;
            }
            if (color >> 24 == 255 && part == 256) { to[place] = inMemory(color); continue; }
            if (!(color >> 24) || !part) continue;
            uint32_t under = inMemory(to[place]), kept = 255 - (color >> 24) * part / 256, mixed = 0xFF000000;
            for (int shift = 0; shift < 24; shift += 8) {
                uint32_t value = ((color >> shift & 255) * part >> 8) + ((under >> shift & 255) * kept + 127) / 255;
                mixed |= (value > 255 ? 255 : value) << shift;
            }
            to[place] = inMemory(mixed);
        }
    }
}

// With a `tint` it is only where that color is to be seen, and how much of it.
// The picture at a place in pixels, inside of `shape`, and again and again beside itself or below if it repeats.
void drawImage(const Picture *picture, Image *image, int x, int y, int width, int height, const Shape *shape, unsigned repeat, uint32_t tint) {
    Area area = { (int)shape->left, (int)shape->top, (int)shape->right, (int)shape->bottom };
    int left = area.left > window.left ? area.left : window.left, right = area.right < window.right ? area.right : window.right;
    int top = area.top > window.top ? area.top : window.top, bottom = area.bottom < window.bottom ? area.bottom : window.bottom;
    if (width < 1 || height < 1) return;
    if (!(repeat & 1)) { if (x > left) left = x; if (x + (int64_t)width < right) right = x + width; }
    if (!(repeat & 2)) { if (y > top) top = y; if (y + (int64_t)height < bottom) bottom = y + height; }
    if (left >= right || top >= bottom) return;
    const uint32_t *pixels = pixelsFor(image, width, height, picture->scale);
    const Bitmap *bitmap = &image->bitmap;
    if (!pixels && !bitmap->pixels) return;
    doRows(drawImageRows, &(ImageDrawing){ picture, bitmap, pixels, shape, x, y, width, height, left, right, tint }, top, bottom, (right - left) * (pixels && !tint && !shape->isRound ? 1 : 3));
}

// Where all of the picture is, in pixels, and the shape in which it is seen. 0: there is none.
static int placeImage(const Item *item, double scroll, int scale, Area *all, Shape *seen) {
    const Style *style = item->style;
    Image *image = item->node->image;
    if (!image || image->state != ImageHere || item->width <= 0 || item->height <= 0) return 0;
    double width = item->width, height = item->height, own[2];
    sizeOfImage(image, item->node->density, &own[0], &own[1]);
    own[0] *= style->zoom; own[1] *= style->zoom;
    if (style->objectFit != FitFill) {
        double across = width / own[0], down = height / own[1], size = style->objectFit == FitAround ? (across > down ? across : down) : style->objectFit == FitAsIs ? 1 : across < down ? across : down;
        if (style->objectFit == FitSmaller && size > 1) size = 1;
        width = own[0] * size;
        height = own[1] * size;
    }
    double x = item->x + pixelsOf(style->objectPlace[0], item->width - width), y = item->y - scroll + pixelsOf(style->objectPlace[1], item->height - height);
    // The border goes round the picture, so its corners are a little less round.
    double edges[4], widths[4];
    for (int side = 0; side < 4; side++) { edges[side] = (style->borders[side].isShown ? style->borders[side].width : 0) + pixelsOf(style->padding[side], item->width); widths[side] = edges[side] * scale; }
    Shape outer = shapeOf(style, item->x - edges[SideLeft], item->y - scroll - edges[SideTop], item->width + edges[SideLeft] + edges[SideRight], item->height + edges[SideTop] + edges[SideBottom], scale), shape = insideShape(&outer, widths);
    shape.left = pixelAt(item->x, scale); shape.top = pixelAt(item->y - scroll, scale); shape.right = pixelAt(item->x + item->width, scale); shape.bottom = pixelAt(item->y - scroll + item->height, scale);
    *seen = shape;
    *all = (Area){ pixelAt(x, scale), pixelAt(y, scale), pixelAt(x + width, scale), pixelAt(y + height, scale) };
    return 1;
}

static void paintImage(const Item *item, double scroll, const Picture *picture) {
    Area all;
    Shape shape;
    if (placeImage(item, scroll, picture->scale, &all, &shape)) drawImage(picture, item->node->image, all.left, all.top, all.right - all.left, all.bottom - all.top, &shape, 0, 0);
}

static void paintGlyph(const Glyph *glyph, const Picture *picture, int x, int y, uint32_t color) {
    uint32_t alpha = color >> 24;
    x += glyph->left; y += glyph->top;
    if (glyph->colors) {
        for (int row = y < window.top ? window.top - y : 0; row < glyph->height && y + row < window.bottom; row++) {
            uint32_t *pixels = rowAt(picture, y + row);
            const uint32_t *colors = glyph->colors + row * glyph->width;
            for (int column = x < window.left ? window.left - x : 0; column < glyph->width && x + column < window.right; column++) {
                uint32_t own = colors[column], under, result = 0xFF000000, kept = 255 - (own >> 24) * alpha / 255;
                if (!(own >> 24)) continue;
                under = inMemory(pixels[x + column]);
                for (int shift = 0; shift < 24; shift += 8) { uint32_t sum = ((own >> shift & 255) * alpha + (under >> shift & 255) * kept + 127) / 255; result |= (sum > 255 ? 255 : sum) << shift; }
                pixels[x + column] = inMemory(result);
            }
        }
        return;
    }
    if (!glyph->coverage) return;
    for (int row = y < window.top ? window.top - y : 0; row < glyph->height && y + row < window.bottom; row++) {
        uint32_t *pixels = rowAt(picture, y + row);
        const uint8_t *coverage = glyph->coverage + row * glyph->width;
        for (int column = x < window.left ? window.left - x : 0; column < glyph->width && x + column < window.right; column++) {
            if (coverage[column]) pixels[x + column] = inMemory(mix(inMemory(pixels[x + column]), color, coverage[column] * alpha / 255));
        }
    }
}

#define COLOR_SELECTED 0xFFB4D5FE
#define COLOR_CHOSEN 0xFF2F7DE1

typedef struct { const Picture *picture; const FontChoice *font; double x; int baseline; uint32_t color; } Writing;
static void paintLetter(void *context, const Letter *letter, double x) {
    const Writing *writing = context;
    double place = (writing->x + x) * writing->picture->scale, whole = floor(place * 4 + 0.5) / 4;
    if (whole < -1e6 || whole > 1e6) return;
    int column = (int)floor(whole);
    paintGlyph(glyphFor(writing->font, letter, writing->picture->scale, (int)((whole - column) * 4), writing->color), writing->picture, column, writing->baseline, writing->color);
}

static void paintLetters(const Picture *picture, const FontChoice *font, double spacing, const char *text, int length, double x, int baseline, uint32_t color) {
    Writing writing = { picture, font, x, baseline, color };
    placeLetters(font, spacing, text, length, paintLetter, &writing);
}

// A straight line with round ends, in points.
static void paintStroke(const Picture *picture, double fromX, double fromY, double toX, double toY, double width, uint32_t color) {
    double scale = picture->scale, dx, dy, length, reach = width * scale / 2 + 1;
    fromX *= scale; fromY *= scale; toX *= scale; toY *= scale;
    dx = toX - fromX; dy = toY - fromY; length = dx * dx + dy * dy;
    for (int row = (int)floor((fromY < toY ? fromY : toY) - reach); row <= (fromY > toY ? fromY : toY) + reach; row++) for (int place = (int)floor((fromX < toX ? fromX : toX) - reach); place <= (fromX > toX ? fromX : toX) + reach; place++) {
        if (row < window.top || row >= window.bottom || place < window.left || place >= window.right) continue;
        double x = place + 0.5 - fromX, y = row + 0.5 - fromY, along = length > 0 ? (x * dx + y * dy) / length : 0;
        along = along < 0 ? 0 : along > 1 ? 1 : along;
        x -= along * dx; y -= along * dy;
        double covered = reach - 0.5 - sqrt(x * x + y * y);
        if (covered <= 0) continue;
        uint32_t *pixel = rowAt(picture, row) + place;
        *pixel = inMemory(mix(inMemory(*pixel), color, (uint32_t)((covered > 1 ? 1 : covered) * (color >> 24))));
    }
}

// A box or a round one with its mark.
static void paintMark(const Item *item, double y, const Control *control, const Picture *picture) {
    int scale = picture->scale;
    double x = item->x, size = item->width < item->height ? item->width : item->height;
    uint32_t color = isDisabled(item->node) ? 0xFF9AA5B5 : COLOR_CHOSEN;
    if (!control->isOn) return;
    x += (item->width - size) / 2;
    y += (item->height - size) / 2;
    if (control->kind == ControlRadio) {
        fillRound(picture, pixelAt(x - 1, scale), pixelAt(y - 1, scale), pixelAt(x + size + 1, scale), pixelAt(y + size + 1, scale), size * scale, 0, color);
        fillRound(picture, pixelAt(x + size * 0.28, scale), pixelAt(y + size * 0.28, scale), pixelAt(x + size * 0.72, scale), pixelAt(y + size * 0.72, scale), size * scale, 0, 0xFFFFFFFF);
        return;
    }
    fillRound(picture, pixelAt(x - 1, scale), pixelAt(y - 1, scale), pixelAt(x + size + 1, scale), pixelAt(y + size + 1, scale), 3 * scale, 0, color);
    paintStroke(picture, x + size * 0.2, y + size * 0.52, x + size * 0.42, y + size * 0.74, size * 0.15, 0xFFFFFFFF);
    paintStroke(picture, x + size * 0.42, y + size * 0.74, x + size * 0.8, y + size * 0.26, size * 0.15, 0xFFFFFFFF);
}

// Something to type or choose in. The window is that of the page; nothing is written outside of the field.
static void paintField(const Item *item, double scroll, const Picture *picture, int isFocused) {
    const Style *style = item->style;
    const Control *control = item->node->control;
    int scale = picture->scale, left = pixelAt(item->x, scale), top = pixelAt(item->y - scroll, scale), right = pixelAt(item->x + item->width, scale), bottom = pixelAt(item->y - scroll + item->height, scale);
    uint32_t color = style->color;
    double y = item->y - scroll, height = fieldLineHeight(style), up = (height + ascentOf(&style->font) - descentOf(&style->font)) / 2;
    if (control->kind == ControlCheck || control->kind == ControlRadio) { paintMark(item, y, control, picture); return; }
    if (left > window.left) window.left = left;
    if (top > window.top && control->kind == ControlArea) window.top = top;
    if (right < window.right) window.right = right;
    if (bottom < window.bottom && control->kind == ControlArea) window.bottom = bottom;
    if (control->kind == ControlFile) { const char *note = "Files cannot be sent yet"; paintLetters(picture, &style->font, style->letterSpacing, note, (int)strlen(note), item->x, pixelAt(y + fieldTop(item) + up, scale), color); return; }
    if (control->kind == ControlChoice && control->rows) {
        double at = y + fieldTop(item);
        if (top > window.top) window.top = top;
        if (bottom < window.bottom) window.bottom = bottom;
        for (Control *option = NULL; (option = optionAfter(control, option)); at += height) {
            if (option->isOn) fillArea(picture, left, pixelAt(at, scale), right, pixelAt(at + height, scale), COLOR_SELECTED);
            paintLetters(picture, &style->font, style->letterSpacing, option->label, (int)strlen(option->label), item->x + 1, pixelAt(at + up, scale), isDisabled(option->node) ? faded(color, 0.5) : color);
        }
        return;
    }
    if (control->kind == ControlChoice) {
        const char *label = chosenLabel(control);
        double middle = y + item->height / 2, end = item->x + item->width;
        if (!style->hasOwnLook) {
            paintStroke(picture, end - 11, middle - 2, end - 7, middle + 2, 1.5, color);
            paintStroke(picture, end - 7, middle + 2, end - 3, middle - 2, 1.5, color);
            if (window.right > right - 16 * scale) window.right = right - 16 * scale;
        }
        double wide = widthOfText(&style->font, style->letterSpacing, label, (int)strlen(label)), room = item->width - (style->hasOwnLook ? 0 : 20) - wide;
        double x = item->x + (room <= 0 || style->textAlign == AlignLeft ? 0 : style->textAlign == AlignCenter ? room / 2 : room);
        paintLetters(picture, &style->font, style->letterSpacing, label, (int)strlen(label), x, pixelAt(y + fieldTop(item) + up, scale), color);
        return;
    }
    double at = y + fieldTop(item);
    const char *value = control->value.bytes, *hint = attributeOf(item->node, "placeholder");
    int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from, hasCaret = 0;
    if (!control->value.length && hint) {
        double wide = widthOfText(&style->font, style->letterSpacing, hint, (int)strlen(hint));
        double hintUp = at;
        for (const char *part = hint; *part; hintUp += height) { // of an area it can be several lines
            const char *next = strchr(part, '\n');
            int length = next ? (int)(next - part) : (int)strlen(part);
            paintLetters(picture, &style->font, style->letterSpacing, part, length, item->x + fieldStart(item, next || part != hint ? 0 : wide), pixelAt(hintUp + up, scale), faded(color, 0.55));
            if (!next) break;
            part = next + 1;
        }
    }
    FieldLine line;
    for (int start = 0; start >= 0; start = line.next, at += height) {
        fieldLineAt(item, start, &line);
        if (at > y + item->height && control->kind == ControlArea) break;
        double x = item->x + fieldStart(item, widthInField(item, line.start, line.end));
        int isLast = line.next < 0, isIn = control->caret >= line.start && (isLast || control->caret < line.next);
        if (at + height >= y || control->kind != ControlArea) {
            if (isFocused && from < to && from <= line.end && to >= line.start) {
                int first = from > line.start ? from : line.start, last = to < line.end ? to : line.end;
                double begin = x + widthInField(item, line.start, first);
                fillArea(picture, pixelAt(begin, scale), pixelAt(at, scale), pixelAt(begin + widthInField(item, first, last) + (to > line.end && !isLast ? 4 : 0), scale), pixelAt(at + height, scale), COLOR_SELECTED);
            }
            double letter = x;
            for (const char *text = value + line.start, *end = value + line.end; text < end;) {
                unsigned character = shownCharacter(control, &text);
                char one[8];
                Buffer shown = { one, 0, sizeof one };
                addCharacter(&shown, character);
                if (character != '\t') paintLetters(picture, &style->font, 0, one, (int)shown.length, letter, pixelAt(at + up, scale), color);
                letter += character == '\t' ? 8 * advanceOf(&style->font, ' ') : advanceOf(&style->font, character) + style->letterSpacing;
            }
            if (isFocused && isIn && from == to && !hasCaret) {
                int place = pixelAt(x + widthInField(item, line.start, control->caret < line.end ? control->caret : line.end), scale);
                hasCaret = 1;
                fillArea(picture, place, pixelAt(at + 1, scale), place + scale + (scale > 1), pixelAt(at + height - 1, scale), 0xFF000000 | color);
            }
        }
    }
}


static void paintSelection(const Item *item, int baseline, const Picture *picture) {
    TextPlace from = paintedPage->selection[0], to = paintedPage->selection[1];
    if (to.number < from.number || (to.number == from.number && to.byte < from.byte)) { TextPlace swap = from; from = to; to = swap; }
    if (item->number < from.number || item->number > to.number) return;
    int first = item->number == from.number ? from.byte : 0, last = item->number == to.number ? to.byte : item->length, scale = picture->scale;
    if (first > item->length) first = item->length;
    if (last > item->length) last = item->length;
    double x = item->x + widthOfText(&item->style->font, item->style->letterSpacing, item->text, first), end = x + widthOfText(&item->style->font, item->style->letterSpacing, item->text + first, last - first);
    if (item->number > from.number) x -= item->lead;
    fillArea(picture, pixelAt(x, scale), baseline - pixelAt(ascentOf(&item->style->font), scale), pixelAt(end, scale), baseline + pixelAt(descentOf(&item->style->font), scale), COLOR_SELECTED);
}

// Around what keys go to.
static void paintRing(const Page *page, double scroll, const Picture *picture) {
    const Item *box = NULL;
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
    int scale = picture->scale;
    for (int index = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        const Node *node = item->node;
        if (item->kind > ItemText) continue;
        if (item->kind == ItemBox && node == page->focus) { box = item; break; }
        while (node && node != page->focus) node = node->parent;
        if (!node) continue;
        double upper = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y, lower = item->kind == ItemText ? item->y + descentOf(&item->style->font) : item->y + item->height;
        double shift = scrollFor(item, scroll);
        if (item->x < left) left = item->x;
        if (item->x + item->width > right) right = item->x + item->width;
        if (upper - shift < top) top = upper - shift;
        if (lower - shift > bottom) bottom = lower - shift;
    }
    if (box) { left = box->x; right = box->x + box->width; top = box->y - scrollFor(box, scroll); bottom = top + box->height; }
    if (right <= left || bottom <= top) return;
    double radius = box ? pixelsOf(box->style->radius[0], box->width) + 2 : 4;
    openWindow();
    fillRound(picture, pixelAt(left - 2, scale), pixelAt(top - 2, scale), pixelAt(right + 2, scale), pixelAt(bottom + 2, scale), radius * scale, 2 * scale, COLOR_CHOSEN);
}

static void blurredText(const Item *item, const Shadow *shadow, int baseline, const Picture *picture) {
    const Style *style = item->style;
    int scale = picture->scale, reach = pixelAt(shadow->softness * 1.5, scale) + 1, right = pixelAt(shadow->x, scale), down = pixelAt(shadow->y, scale), size = pixelAt(style->font.size, scale);
    uint32_t color = shadow->hasColor ? shadow->color : style->color;
    Area area = { pixelAt(item->x, scale) - size / 2 - reach + right, baseline - size * 3 / 2 - reach + down, pixelAt(item->x + item->width, scale) + size / 2 + reach + right, baseline + size + reach + down }, window_ = window, bounds_ = bounds;
    if (area.left < window.left - reach) area.left = window.left - reach;
    if (area.top < window.top - reach) area.top = window.top - reach;
    if (area.right > window.right + reach) area.right = window.right + reach;
    if (area.bottom > window.bottom + reach) area.bottom = window.bottom + reach;
    Picture black = partOf(picture, area);
    if (!black.pixels) return;
    fillPart(&black, area, 0);
    bounds = window = area;
    paintLetters(&black, &style->font, style->letterSpacing, item->text, item->length, item->x + shadow->x, baseline + down, 0xFFFFFFFF);
    window = window_; bounds = bounds_;
    int width = area.right - area.left, height = area.bottom - area.top;
    uint8_t *letters = malloc((size_t)width * (size_t)height);
    if (letters) for (int row = 0; row < height; row++) { const uint32_t *from = rowAt(&black, area.top + row) + area.left; uint8_t *to = letters + (size_t)row * (size_t)width; for (int place = 0; place < width; place++) to[place] = (uint8_t)(inMemory(from[place]) & 255); }
    const uint8_t *strengths = letters ? softText(letters, width, height, shadow->softness / 2 * scale) : NULL;
    free(letters);
    const Filter soft = { .kind = FilterBlur, .amount = shadow->softness / 2 };
    if (!strengths) filterPart(&soft, &black, NULL, area, scale);
    for (int row = area.top > window.top ? area.top : window.top; row < area.bottom && row < window.bottom; row++) for (int place = area.left > window.left ? area.left : window.left; place < area.right && place < window.right; place++) {
        uint32_t own = strengths ? strengths[(size_t)(row - area.top) * (size_t)width + (size_t)(place - area.left)] : rowAt(&black, row)[place] & 255, strength = own * (color >> 24) / 255, *to = &rowAt(picture, row)[place];
        if (strength) *to = inMemory(mix(inMemory(*to), color, strength));
    }
    freePart(&black, area);
}

static void paintTextShadows(const Item *item, int baseline, const Picture *picture) {
    const Shadow *shadows[8];
    int count = 0;
    for (const Shadow *shadow = item->style->textShadows; shadow && count < 8; shadow = shadow->next) shadows[count++] = shadow;
    while (count--) {
        const Shadow *shadow = shadows[count];
        if (shadow->softness >= 0.5) blurredText(item, shadow, baseline, picture);
        else paintLetters(picture, &item->style->font, item->style->letterSpacing, item->text, item->length, item->x + shadow->x, baseline + pixelAt(shadow->y, picture->scale), shadow->hasColor ? shadow->color : item->style->color);
    }
}

void paintTextsIn(const Node *node, double scroll, const Picture *picture, uint32_t color) {
    for (int index = 0; index < paintedPage->count; index++) {
        const Item *item = &paintedPage->items[index];
        const Node *around = item->node;
        if (item->kind != ItemText || item->style->isHidden) continue;
        while (around && around != node) around = around->laidParent ? around->laidParent : around->parent;      // where it was laid out: a script may have taken it away since
        if (around) paintLetters(picture, &item->style->font, item->style->letterSpacing, item->text, item->length, item->x, pixelAt(item->y - scroll, picture->scale), color);
    }
}

// A line along a text. Where letters reach through one below it, it makes room for them.
static void paintRule(const Item *item, double y, double thick, int makesRoom, int baseline, const Picture *picture) {
    const Style *style = item->style;
    const Ruling *ruling = &style->ruling;
    uint32_t color = ruling->hasColor ? ruling->color : style->color;
    int scale = picture->scale, left = pixelAt(item->x - item->lead, scale), right = pixelAt(item->x + item->width, scale), top = pixelAt(y, scale), high = pixelAt(thick, scale);
    if (high < 1) high = 1;
    Area band = { left < window.left ? window.left : left, top, right > window.right ? window.right : right, top + high * (ruling->line == LineDouble ? 3 : 1) };
    if (band.left >= band.right || band.bottom <= window.top || band.top >= window.bottom) return;
    uint8_t *taken = calloc((size_t)(band.right - band.left), 1);
    if (!taken) return;
    if (makesRoom) {
        Picture letters = partOf(picture, band);
        if (letters.pixels) {
            Area window_ = window, bounds_ = bounds;
            for (int row = band.top; row < band.bottom; row++) for (int place = band.left; place < band.right; place++) rowAt(&letters, row)[place] = 0;
            bounds = window = band;
            paintLetters(&letters, &style->font, style->letterSpacing, item->text, item->length, item->x, baseline, 0xFFFFFFFF);
            window = window_; bounds = bounds_;
            for (int place = band.left; place < band.right; place++) {
                int isInk = 0;
                for (int row = band.top; row < band.bottom; row++) isInk |= (inMemory(rowAt(&letters, row)[place]) & 255) > 60;
                for (int near = place - high; isInk && near <= place + high; near++) if (near >= band.left && near < band.right) taken[near - band.left] = 1;
            }
            freePart(&letters, band);
        }
    }
    for (int place = band.left; place < band.right; place++) {
        if (taken[place - band.left]) continue;
        int along = place - left, end = place + 1;
        if (ruling->line == LineSolid || ruling->line == LineDouble) {
            while (end < band.right && !taken[end - band.left]) end++;
            fillArea(picture, place, top, end, top + high, color);
            if (ruling->line == LineDouble) fillArea(picture, place, top + high * 2, end, top + high * 3, color);
            place = end - 1;
        } else if (ruling->line == LineWavy) { int down = (int)floor(sin(along * M_PI / (high * 2.5)) * high * 1.2 + 0.5); fillArea(picture, place, top + down, end, top + down + high, color); }
        else if (along % (high * (ruling->line == LineDashed ? 5 : 2)) < high * (ruling->line == LineDashed ? 3 : 1)) fillArea(picture, place, top, end, top + high, color);
    }
    free(taken);
}

static void paintText(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    uint32_t color = style->hasFillColor ? style->fillColor : style->color;
    int scale = picture->scale, baseline = pixelAt(item->y - scroll, scale);
    if (paintedPage->isSelected && item->number >= 0) paintSelection(item, baseline, picture);
    if (style->textShadows) paintTextShadows(item, baseline, picture);
    paintLetters(picture, &style->font, style->letterSpacing, item->text, item->length, item->x, baseline, color);
    if (!style->decoration) return;
    double thick = style->ruling.hasThickness ? fmax(style->ruling.thickness, 1.0 / scale) : fmax(1, style->font.size / 16), line = item->y - scroll, ascent = ascentOf(&style->font);
    double offset = style->ruling.hasOffset ? style->ruling.offset : fmax(1, ceil(thick / 2));
    if (style->decoration & DECORATION_UNDER) paintRule(item, line + offset, thick, 1, baseline, picture);
    if (style->decoration & DECORATION_THROUGH) paintRule(item, line - ascent + ascent * 2 / 3, thick, 0, baseline, picture);
    if (style->decoration & DECORATION_OVER) paintRule(item, line - ascent, thick, 0, baseline, picture);
}

// How far from its line a text can be seen, or something from its box.
static double reachOf(const Item *item) {
    if (item->node == withoutShadow && item->kind != ItemText) return item->style->outline.isShown ? item->style->outline.width + fmax(0, item->style->outlineOffset) : 0;
    if (item->kind == ItemText) { double more = 0; for (const Shadow *shadow = item->style->textShadows; shadow; shadow = shadow->next) more = fmax(more, fabs(shadow->y) + fabs(shadow->x) + shadow->softness * 1.5); return item->style->font.size * 1.5 + more; }
    return item->kind == ItemBox || item->kind == ItemInline ? shadowReach(item->style) : 0;
}

// Whether there is anything to see of a box; scripts have boxes made only to know where things are.
static int isDrawn(const Style *style) {
    if (style->background >> 24 || style->backdrop.count || style->shadows || style->filters[1] || style->outline.isShown) return 1;
    for (int side = 0; side < 4; side++) if (style->borders[side].isShown && style->borders[side].width > 0) return 1;
    return 0;
}

static enum { DrawAll, DrawAlong, DrawLoose } drawn;     // only what goes along with the page when it is scrolled, or only what does not
static int isLoose(const Item *item) { return item->isFixed || item->stick; }
static const Turned *within;        // what is being drawn is in this one, as if it were straight; NULL: the page

// Where an item is seen, from the window's upper left corner.
static void seenRect(const Item *item, double scroll, double *left, double *top, double *right, double *bottom) {
    double reach = reachOf(item), down = scrollFor(item, scroll);
    *left = item->x - item->lead - reach; *right = item->x + item->width + reach;
    *top = item->y - reach; *bottom = item->y + (item->kind == ItemText ? 0 : item->height) + reach;
    for (const Turned *turned = item->turned; turned && turned != within; turned = turned->outer) boundsOnFlat(&turned->forth, left, top, right, bottom);
    *top -= down; *bottom -= down;
}

// The same for whoever wants to know what to draw again. 0: there is nothing to see of it.
int seenPlace(const Item *item, double scroll, double edges[4]) {
    if (item->kind > ItemText || item->style->isHidden || (item->kind == ItemBox && !isDrawn(item->style))) return 0;
    seenRect(item, scroll, &edges[0], &edges[1], &edges[2], &edges[3]);
    if (item->clip && !item->turned) {
        double down = scrollFor(item, scroll);
        edges[0] = fmax(edges[0], item->clip->left); edges[1] = fmax(edges[1], item->clip->top - down); edges[2] = fmin(edges[2], item->clip->right); edges[3] = fmin(edges[3], item->clip->bottom - down);
    }
    return edges[0] < edges[2] && edges[1] < edges[3];
}

// The same for something whose picture is kept: where that has anything in it. first: its first item. 0: that is not known.
int seenKept(const Node *node, const Item *first, double scroll, double edges[4]) {
    const Kept *kept = node->style->isKept && !node->style->hasOtherShadow ? keptNow(node) : NULL;
    if (!kept || !kept->isAll) return 0;
    double scale = kept->picture.scale, right = first->x - kept->x, down = first->y - kept->y + kept->down, own = scrollFor(first, scroll);
    edges[0] = (kept->area.left - 2) / scale + right; edges[1] = (kept->area.top - 2) / scale + down; edges[2] = (kept->area.right + 2) / scale + right; edges[3] = (kept->area.bottom + 2) / scale + down;
    for (const Turned *turned = node->turned ? node->turned : first->turned; turned; turned = turned->outer) boundsOnFlat(&turned->forth, &edges[0], &edges[1], &edges[2], &edges[3]);
    edges[1] -= own; edges[3] -= own;
    return 1;
}

static int isSeen(const Item *item, double scroll, const Picture *picture) {
    if (item->kind > ItemText || item->style->isHidden || (drawn && isLoose(item) == (drawn == DrawAlong))) return 0;
    double left, top, right, bottom, one = 1.0 / picture->scale;
    seenRect(item, scroll, &left, &top, &right, &bottom);
    return top <= bounds.bottom * one && bottom >= bounds.top * one && left <= bounds.right * one && right >= bounds.left * one;
}

static void paintItem(const Page *page, const Item *item, double scroll, const Picture *picture) {
    double top = scrollFor(item, scroll);
    int scale = picture->scale;
    if (item->kind == ItemBox && !isDrawn(item->style)) return;
    openWindow();
    if (item->clip) {
        int left = pixelAt(item->clip->left, scale), right = pixelAt(item->clip->right, scale), upper = pixelAt(item->clip->top - top, scale), lower = pixelAt(item->clip->bottom - top, scale);
        if (left > window.left) window.left = left;
        if (upper > window.top) window.top = upper;
        if (right < window.right) window.right = right;
        if (lower < window.bottom) window.bottom = lower;
    }
    if (item->kind == ItemText) paintText(item, top, picture); else if (item->kind == ItemImage) paintImage(item, top, picture);
    else if (item->kind == ItemField) paintField(item, top, picture, item->node == page->focus);
    else if (item->kind == ItemScroller) fillRound(picture, pixelAt(item->x, scale), pixelAt(item->y - top + 2, scale), pixelAt(item->x + item->width, scale), pixelAt(item->y - top + item->height - 2, scale), 2.5 * scale, 0, 0x80606878);
    else paintBox(item, top, picture);
}

// The part of the picture some items are in; 0: they are not in it.
static int findArea(const Page *page, int first, int end, double more, double scroll, const Picture *picture, Area *area) {
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
    for (int index = first; index < end; index++) {
        const Item *item = &page->items[index];
        double edges[4];
        if (!isSeen(item, scroll, picture)) continue;
        seenRect(item, scroll, &edges[0], &edges[1], &edges[2], &edges[3]);
        left = fmin(left, edges[0]); right = fmax(right, edges[2]);
        top = fmin(top, edges[1]); bottom = fmax(bottom, edges[3]);
    }
    int scale = picture->scale;
    area->left = pixelAt(left - more, scale) - 1; area->right = pixelAt(right + more, scale) + 1;
    area->top = pixelAt(top - more, scale) - 1; area->bottom = pixelAt(bottom + more, scale) + 1;
    if (area->left < bounds.left) area->left = bounds.left;
    if (area->top < bounds.top) area->top = bounds.top;
    if (area->right > bounds.right) area->right = bounds.right;
    if (area->bottom > bounds.bottom) area->bottom = bounds.bottom;
    return area->left < area->right && area->top < area->bottom;
}

#define VEILS_WITHIN 8      // each other; those further in are not seen through

static int paintItems(const Page *page, int first, int end, int veil, int depth, double scroll, const Picture *picture);
static int straightVeil = -1;       // its items are drawn as if they were not turned, as that comes afterwards
static int isWholeSeen;             // likewise as if nothing were seen through all of it

static Flat inPixels(const Flat *flat, double scroll, double fromScale, double toScale) { // from pixels of one picture to those of another, both from the window's corner
    Flat before = { { 1 / fromScale, 0, 0, 0, 1 / fromScale, scroll, 0, 0, 1 } }, after = { { toScale, 0, 0, 0, toScale, -scroll * toScale, 0, 0, 1 } }, both = joinedFlat(flat, &before);
    return joinedFlat(&after, &both);
}

#define KEPT_WHOLE 6000000.0         // pixels; of what is larger only what is in sight and some more is drawn
#define KEPT_AROUND 256

static const Item *boxOfVeil(const Page *page, const Veil *veil) {
    for (int index = veil->first; index < veil->end; index++) if (page->items[index].node == veil->node && page->items[index].kind == ItemBox) return &page->items[index];
    return NULL;
}

// The shadow of something whose picture is kept without it, where that is seen.
static int placeShadowOf(const Item *box, const Turned *turned, const Flat *forth, double down, const Picture *picture, Area *seen, Shape *shape) { // 0: nothing of it is seen
    if (!box || box->style->isHidden) return 0;
    int scale = picture->scale;
    double reach = shadowReach(box->style), left = box->x - reach, top = box->y - down - reach, right = box->x + box->width + reach, bottom = box->y - down + box->height + reach;
    const Clip *clip = turned ? turned->clip : box->clip;
    boundsOnFlat(forth, &left, &top, &right, &bottom);
    Area area = { (int)fmax(bounds.left, floor(left)), (int)fmax(bounds.top, floor(top)), (int)fmin(bounds.right, ceil(right)), (int)fmin(bounds.bottom, ceil(bottom)) };
    if (clip) area = (Area){ (int)fmax(area.left, pixelAt(clip->left, scale)), (int)fmax(area.top, pixelAt(clip->top - down, scale)), (int)fmin(area.right, pixelAt(clip->right, scale)), (int)fmin(area.bottom, pixelAt(clip->bottom - down, scale)) };
    if (area.left >= area.right || area.top >= area.bottom) return 0;
    *shape = shapeOf(box->style, box->x, box->y - down, box->width, box->height, scale);
    *seen = area;
    return 1;
}

static void paintShadowOf(const Item *box, const Turned *turned, const Flat *forth, const Flat *look, double down, uint32_t strength, const Picture *picture) {
    Area area;
    Shape shape;
    if (placeShadowOf(box, turned, forth, down, picture, &area, &shape)) paintOtherShadow(box->style, &shape, look, area, strength, picture);
}

// Something kept, and where it is seen.
typedef struct { Kept *kept; const Item *box; const Turned *turned; Flat forth, look, keptLook; int right, below; double down; Area area; uint32_t strength; } Seen;
static Seen *wanted;                // it is not to be drawn, but told here; NULL: it is

static int paintKeptPart(const Page *page, int number, int depth, double scroll, const Picture *picture) {
    const Veil *veil = &page->veils[number];
    const Item *first = &page->items[veil->first];
    const Turned *turned = veil->node->turned, *outer = within;
    int next = number + 1, scale = picture->scale, isLoose_ = isLoose(first);
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, down = scrollFor(first, scroll), more = filterReach(veil->node->style->filters[0]);
    uint32_t strength = (uint32_t)(veil->opacity * 255 + 0.5);
    while (next < page->veilCount && page->veils[next].first < veil->end) next++;
    if (!strength || (turned && !turned->isSeen) || (drawn && isLoose_ == (drawn == DrawAlong))) return next;
    if (depth >= VEILS_WITHIN) return -1;
    if (turned) within = turned;
    for (int index = veil->first; index < veil->end; index++) {
        const Item *item = &page->items[index];
        double edges[4];
        if (isLoose(item) != isLoose_ || scrollFor(item, scroll) != down || (!turned && item->style->filters[1])) { within = outer; return -1; }
        if (item->kind > ItemText || item->style->isHidden || (item->kind == ItemBox && !isDrawn(item->style))) continue;
        seenRect(item, scroll, &edges[0], &edges[1], &edges[2], &edges[3]);
        if (item->clip && item->turned == within) { edges[0] = fmax(edges[0], item->clip->left); edges[1] = fmax(edges[1], item->clip->top - down); edges[2] = fmin(edges[2], item->clip->right); edges[3] = fmin(edges[3], item->clip->bottom - down); }
        if (edges[0] >= edges[2] || edges[1] >= edges[3]) continue;
        left = fmin(left, edges[0]); top = fmin(top, edges[1]); right = fmax(right, edges[2]); bottom = fmax(bottom, edges[3]);
    }
    within = outer;
    if (left >= right && !withoutShadow) return next;
    // What is to be drawn of the picture, and what of the thing is seen there.
    static const Flat still = { { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
    Flat forth = inPixels(turned ? &turned->forth : &still, down, 1, scale), look = inPixels(turned ? &turned->back : &still, down, scale, scale);
    double seen[4] = { left - more, top - more, right + more, bottom + more };
    Area whole = { (int)floor(seen[0] * scale) - 2, (int)floor(seen[1] * scale) - 2, (int)ceil(seen[2] * scale) + 2, (int)ceil(seen[3] * scale) + 2 };
    boundsOnFlat(&forth, &seen[0], &seen[1], &seen[2], &seen[3]);
    Area area = { (int)fmax(bounds.left, floor(seen[0]) - 1), (int)fmax(bounds.top, floor(seen[1]) - 1), (int)fmin(bounds.right, ceil(seen[2]) + 1), (int)fmin(bounds.bottom, ceil(seen[3]) + 1) };
    if (turned && turned->clip) {
        int cut[4] = { pixelAt(turned->clip->left, scale), pixelAt(turned->clip->top - down, scale), pixelAt(turned->clip->right, scale), pixelAt(turned->clip->bottom - down, scale) };
        if (cut[0] > area.left) area.left = cut[0];
        if (cut[1] > area.top) area.top = cut[1];
        if (cut[2] < area.right) area.right = cut[2];
        if (cut[3] < area.bottom) area.bottom = cut[3];
    }
    const Item *box = withoutShadow ? boxOfVeil(page, veil) : NULL;
    if (wanted && (left >= right || area.left >= area.right || area.top >= area.bottom)) return -1;
    if (left >= right || area.left >= area.right || area.top >= area.bottom) { paintShadowOf(box, turned, &forth, &look, down, strength, picture); return next; }
    double from[4] = { area.left, area.top, area.right, area.bottom };
    boundsOnFlat(&look, &from[0], &from[1], &from[2], &from[3]);
    Area source = { (int)fmax(whole.left, floor(from[0]) - 2), (int)fmax(whole.top, floor(from[1]) - 2), (int)fmin(whole.right, ceil(from[2]) + 2), (int)fmin(whole.bottom, ceil(from[3]) + 2) };
    if (wanted && (source.left >= source.right || source.top >= source.bottom)) return -1;
    if (source.left >= source.right || source.top >= source.bottom) { paintShadowOf(box, turned, &forth, &look, down, strength, picture); return next; }
    Kept *kept = keptOf(veil->node);
    if (!kept) return -1;
    double across = (first->x - kept->x) * scale, along = (first->y - kept->y - down + kept->down) * scale;
    int stepRight = (int)floor(across + 0.5), stepDown = (int)floor(along + 0.5);
    // What it is in may have moved it by a part of a pixel; there is nothing in the outermost ones.
    if (!kept->picture.pixels || kept->picture.scale != scale
        || source.left + 1 < kept->drawn.left + stepRight || source.top + 1 < kept->drawn.top + stepDown || source.right - 1 > kept->drawn.right + stepRight || source.bottom - 1 > kept->drawn.bottom + stepDown) {
        Area all = whole;
        if ((double)(whole.right - whole.left) * (whole.bottom - whole.top) > KEPT_WHOLE) all = (Area){ (int)fmax(whole.left, source.left - KEPT_AROUND), (int)fmax(whole.top, source.top - KEPT_AROUND), (int)fmin(whole.right, source.right + KEPT_AROUND), (int)fmin(whole.bottom, source.bottom + KEPT_AROUND) };
        if (!makeRoomToKeep(kept, all)) return -1;
        Picture parts[2] = { partOf(picture, all), partOf(picture, all) };
        int isMade = parts[0].pixels && parts[1].pixels, straight = straightVeil, isWhole = isWholeSeen;
        Area bounds_ = bounds, window_ = window;
        if (isMade) {
            if (turned) within = turned;
            straightVeil = number;
            isWholeSeen = 1;
            bounds = all;
            for (int part = 0; part < 2; part++) {
                fillPart(&parts[part], all, part ? 0xFFFFFF : 0);
                paintItems(page, veil->first, veil->end, number, depth + 1, scroll, &parts[part]);
            }
            filterPart(NULL, &parts[0], &parts[1], all, scale);
            within = outer;
            straightVeil = straight;
            isWholeSeen = isWhole;
            bounds = bounds_;
            window = window_;
            keep(kept, parts[0], all, memcmp(&all, &whole, sizeof all) == 0);
            kept->x = first->x; kept->y = first->y; kept->down = down;
            stepRight = stepDown = 0;
            across = along = 0;
        } else if (parts[0].pixels) freePart(&parts[0], all);
        if (parts[1].pixels) freePart(&parts[1], all);
        if (!isMade) return -1;
    }
    kept->uses++;
    const Flat rest = { { 1, 0, stepRight - across, 0, 1, stepDown - along, 0, 0, 1 } }, keptLook = joinedFlat(&rest, &look);
    double ink[4] = { (kept->area.left + across) / scale, (kept->area.top + along) / scale, (kept->area.right + across) / scale, (kept->area.bottom + along) / scale };
    boundsOnFlat(&forth, &ink[0], &ink[1], &ink[2], &ink[3]);
    area = (Area){ (int)fmax(area.left, floor(ink[0]) - 1), (int)fmax(area.top, floor(ink[1]) - 1), (int)fmin(area.right, ceil(ink[2]) + 1), (int)fmin(area.bottom, ceil(ink[3]) + 1) };
    if (wanted) { *wanted = (Seen){ kept, box, turned, forth, look, keptLook, stepRight, stepDown, down, area, strength }; return next; }
    paintShadowOf(box, turned, &forth, &look, down, strength, picture);
    if (area.left < area.right && area.top < area.bottom) showKept(kept, &keptLook, stepRight, stepDown, area, strength, picture);
    return next;
}

// Something on its way, whose picture is kept. Gives the first veil that begins later, or -1 if it has to be drawn anew.
static int paintKept(const Page *page, int number, int depth, double scroll, const Picture *picture) {
    const Node *before = withoutShadow, *node = page->veils[number].node;
    withoutShadow = node->style->hasOtherShadow ? node : NULL;
    int next = paintKeptPart(page, number, depth, scroll, picture);
    withoutShadow = before;
    return next;
}

typedef struct { const Picture *picture; const Picture *parts; const double *v; Area source; Area area; int wide; int samples; } TurnedShowing;
static void showTurnedRows(void *context, int from_, int until_) {
    const TurnedShowing *all = context;
    const Picture *picture = all->picture;
    const Picture *parts = all->parts;
    const double *v = all->v;
    const Area source = all->source;
    const Area area = all->area;
    const int wide = all->wide;
    const int samples = all->samples;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        for (int place = area.left; place < area.right; place++) {
            uint32_t sums[4] = { 0, 0, 0, 0 };
            for (int sample = 0; sample < samples * samples; sample++) {
                double x = place + (sample % samples + 0.5) / samples, y = row + (sample / samples + 0.5) / samples, w = v[6] * x + v[7] * y + v[8];
                if (!(w > 1e-9)) continue;
                double atX = (v[0] * x + v[1] * y + v[2]) / w - 0.5 - source.left, atY = (v[3] * x + v[4] * y + v[5]) / w - 0.5;
                if (!(atX > 0) || !(atY > source.top) || atX >= wide - 1 || atY >= source.bottom - 1) continue;
                int column = (int)atX, line = (int)floor(atY);
                uint32_t across = (uint32_t)((atX - column) * 256), below = (uint32_t)((atY - line) * 256);
                const uint32_t *one = rowAt(&parts[0], line) + source.left + column, *other = rowAt(&parts[0], line + 1) + source.left + column;
                if (!(one[0] | one[1] | other[0] | other[1])) continue;
                uint32_t weights[4] = { (256 - across) * (256 - below), across * (256 - below), (256 - across) * below, across * below };
                for (int part = 0; part < 4; part++) { int shift = part * 8; sums[part] += ((one[0] >> shift & 255) * weights[0] + (one[1] >> shift & 255) * weights[1] + (other[0] >> shift & 255) * weights[2] + (other[1] >> shift & 255) * weights[3] + 128) >> 8; }
            }
            uint32_t divisor = (uint32_t)(samples * samples) * 256, alpha = (sums[3] + divisor / 2) / divisor;
            if (!alpha) continue;
            uint32_t under = inMemory(to[place]), kept = 255 - (alpha > 255 ? 255 : alpha), result = 0xFF000000;
            for (int part = 0; part < 3; part++) { uint32_t sum = (sums[part] + divisor / 2) / divisor + ((under >> part * 8 & 255) * kept + 127) / 255; result |= (sum > 255 ? 255 : sum) << part * 8; }
            to[place] = inMemory(result);
        }
    }
}

// Something that is turned is drawn straight first, on black and on white, which tells how much is
// seen through it, and then every pixel is looked for there.
static int paintTurned(const Page *page, int number, int depth, double scroll, const Picture *picture) {
    const Veil *veil = &page->veils[number];
    const Turned *turned = veil->node->turned, *outer = within;
    int next = number + 1, scale = picture->scale, isHurried = turned->isMoving || veil->node->style->isKept, isWhole = isWholeSeen;
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, down = scroll, more = filterReach(veil->node->style->filters[0]);
    Area bounds_ = bounds, window_ = window;
    while (next < page->veilCount && page->veils[next].first < veil->end) next++;
    if (!turned->isSeen || depth >= VEILS_WITHIN || veil->opacity <= 0) return next;
    within = turned;
    for (int index = veil->first; index < veil->end; index++) {
        const Item *item = &page->items[index];
        double edges[4];
        if (item->kind > ItemText || item->style->isHidden || (item->kind == ItemBox && !isDrawn(item->style))) continue;
        down = scrollFor(item, scroll);
        seenRect(item, scroll, &edges[0], &edges[1], &edges[2], &edges[3]);
        if (item->clip && item->turned == turned) { edges[0] = fmax(edges[0], item->clip->left); edges[1] = fmax(edges[1], item->clip->top - down); edges[2] = fmin(edges[2], item->clip->right); edges[3] = fmin(edges[3], item->clip->bottom - down); }
        if (edges[0] >= edges[2] || edges[1] >= edges[3]) continue;
        left = fmin(left, edges[0]); top = fmin(top, edges[1]); right = fmax(right, edges[2]); bottom = fmax(bottom, edges[3]);
    }
    within = outer;
    if (left >= right) return next;
    left -= more; top -= more; right += more; bottom += more;
    // Where it is seen,
    Flat forth = inPixels(&turned->forth, down, 1, scale);
    double seen[4] = { left, top, right, bottom };
    boundsOnFlat(&forth, &seen[0], &seen[1], &seen[2], &seen[3]);
    Area area = { (int)fmax(bounds.left, floor(seen[0]) - 1), (int)fmax(bounds.top, floor(seen[1]) - 1), (int)fmin(bounds.right, ceil(seen[2]) + 1), (int)fmin(bounds.bottom, ceil(seen[3]) + 1) };
    if (turned->clip) {
        int cut[4] = { pixelAt(turned->clip->left, scale), pixelAt(turned->clip->top - down, scale), pixelAt(turned->clip->right, scale), pixelAt(turned->clip->bottom - down, scale) };
        if (cut[0] > area.left) area.left = cut[0];
        if (cut[1] > area.top) area.top = cut[1];
        if (cut[2] < area.right) area.right = cut[2];
        if (cut[3] < area.bottom) area.bottom = cut[3];
    }
    if (area.left >= area.right || area.top >= area.bottom) return next;
    // what of it that is, and how many pixels it is best drawn with.
    const double *m = turned->forth.v;
    double size = sqrt(fabs(m[0] * m[4] - m[1] * m[3])) / fmax(1e-3, fabs(m[8]));
    if (m[6] != 0 || m[7] != 0) { double wide = right - left, high = bottom - top; size = sqrt((seen[2] - seen[0]) * (seen[3] - seen[1]) / fmax(1, wide * high)) / scale; }
    int finer = isHurried || size < 0.7 ? 1 : scale > 1 ? (size > 1.3 ? 2 : 1) : size > 1.6 ? 3 : 2;     // small points need no more
    double from[4] = { area.left, area.top, area.right, area.bottom };
    Flat back = inPixels(&turned->back, down, scale, 1);
    boundsOnFlat(&back, &from[0], &from[1], &from[2], &from[3]);
    from[0] = fmax(from[0], left); from[1] = fmax(from[1], top); from[2] = fmin(from[2], right); from[3] = fmin(from[3], bottom);
    if (from[0] >= from[2] || from[1] >= from[3]) return next;
    while (finer > 1 && (from[2] - from[0]) * (from[3] - from[1]) * scale * scale * finer * finer > 12e6) finer--;
    int fine = scale * finer;
    Area source = { (int)floor(from[0] * fine) - 2, (int)floor(from[1] * fine) - 2, (int)ceil(from[2] * fine) + 2, (int)ceil(from[3] * fine) + 2 };
    if ((double)(source.right - source.left) * (source.bottom - source.top) > 40e6) return next;
    Picture whole = *picture;
    whole.scale = fine;
    Picture parts[2] = { partOf(&whole, source), partOf(&whole, source) };
    if (parts[0].pixels && parts[1].pixels) {
        int straight = straightVeil;
        within = turned;
        straightVeil = number;
        isWholeSeen = 0;
        bounds = source;
        for (int part = 0; part < 2; part++) {
            fillPart(&parts[part], source, part ? 0xFFFFFF : 0);
            paintItems(page, veil->first, veil->end, number, depth + 1, scroll, &parts[part]);
        }
        filterPart(NULL, &parts[0], &parts[1], source, fine);
        within = outer;
        straightVeil = straight;
        isWholeSeen = isWhole;
        bounds = bounds_;
        window = window_;
        // Each pixel is the mean of a few places in it.
        Flat look = inPixels(&turned->back, down, scale, fine);
        double steps = finer / fmax(size, 0.05);
        int samples = isHurried ? 1 : steps <= 1.05 ? 1 : steps <= 2.1 ? 2 : steps <= 3.2 ? 3 : 4, wide = source.right - source.left;
        const double *v = look.v;
        doRows(showTurnedRows, &(TurnedShowing){ picture, parts, v, source, area, wide, samples }, area.top, area.bottom, (area.right - area.left) * samples * samples * 5);
    }
    for (int part = 0; part < 2; part++) if (parts[part].pixels) freePart(&parts[part], source);
    return next;
}

typedef struct { const Picture *picture; const Picture *parts; const uint8_t *cover; Area area; uint32_t strength; } PartShowing;
static void showPartRows(void *context, int from_, int until_) {
    const PartShowing *all = context;
    const Picture *picture = all->picture;
    const Picture *parts = all->parts;
    const uint8_t *cover = all->cover;
    const Area area = all->area;
    const uint32_t strength = all->strength;
    for (int row = from_; row < until_; row++) {
        const uint8_t *seen = cover ? cover + (size_t)(row - area.top) * (size_t)(area.right - area.left) : NULL;
        for (int place = area.left; place < area.right; place++) {
            uint32_t color = rowAt(&parts[0], row)[place], part = seen ? strength * *seen++ / 255 : strength, *to = &rowAt(picture, row)[place], under = inMemory(*to), kept = 255 - (color >> 24) * part / 255, result = 0xFF000000;
            if (!(color >> 24) || !part) continue;
            for (int shift = 0; shift < 24; shift += 8) { uint32_t sum = ((color >> shift & 255) * part + (under >> shift & 255) * kept + 127) / 255; result |= (sum > 255 ? 255 : sum) << shift; }
            *to = inMemory(result);
        }
    }
}

typedef struct { const Picture *picture; const Picture *behind; const uint8_t *cover; Area area; uint32_t strength; } BehindMixing;
static void mixBehindRows(void *context, int from_, int until_) {
    const BehindMixing *all = context;
    const Picture *picture = all->picture;
    const Picture *behind = all->behind;
    const uint8_t *cover = all->cover;
    const Area area = all->area;
    const uint32_t strength = all->strength;
    for (int y = from_; y < until_; y++) {
        uint32_t *row = rowAt(picture, y);
        const uint32_t *old = rowAt(behind, y);
        const uint8_t *seen = cover ? cover + (size_t)(y - area.top) * (size_t)(area.right - area.left) : NULL;
        for (int x = area.left; x < area.right; x++) {
            uint32_t part = seen ? strength * *seen++ / 255 : strength;
            if (row[x] != old[x]) row[x] = inMemory(mix(inMemory(old[x]), inMemory(row[x]), part));
        }
    }
}

// What is behind a veil is kept while the items are painted over it, and then put back as far as it is
// seen through them. `veil` is the first that can begin here; gives the first that begins later.
static int paintItems(const Page *page, int first, int end, int veil, int depth, double scroll, const Picture *picture) {
    for (int index = first; index < end; index++) {
        if (veil == page->veilCount || page->veils[veil].first != index) {
            if (isSeen(&page->items[index], scroll, picture)) paintItem(page, &page->items[index], scroll, picture);
            continue;
        }
        if (page->veils[veil].node && page->veils[veil].node->style->isKept && veil != straightVeil) {
            int next = paintKept(page, veil, depth, scroll, picture);
            if (next >= 0) { index = page->veils[veil].end - 1; veil = next; continue; }
        }
        if (page->veils[veil].node && page->veils[veil].node->turned && veil != straightVeil) { index = page->veils[veil].end - 1; veil = paintTurned(page, veil, depth, scroll, picture); continue; }
        int isWhole = isWholeSeen && veil == straightVeil;
        const Veil *one = &page->veils[veil++];
        const Style *style = one->node ? one->node->style : NULL;
        const Filter *filters = style ? style->filters[0] : NULL;
        const Item *box = NULL;
        uint32_t strength = isWhole ? 255 : (uint32_t)(one->opacity * 255 + 0.5);
        Area area;
        index = one->end - 1;
        if (!strength || !findArea(page, one->first, one->end, filterReach(filters), scroll, picture, &area)) {
            while (veil < page->veilCount && page->veils[veil].first < one->end) veil++;
            continue;
        }
        if (depth >= VEILS_WITHIN || (strength == 255 && !filters && !(style && hasCover(style)))) { veil = paintItems(page, one->first, one->end, veil, depth + 1, scroll, picture); continue; }
        for (int place = one->first; one->node && place < one->end && !box; place++) if (page->items[place].node == one->node && page->items[place].kind <= ItemImage) box = &page->items[place];
        double top = box ? scrollFor(box, scroll) : scroll;
        uint8_t *cover = box && hasCover(style) ? coverFor(box, top, picture, area) : NULL;
        if (filters) { // drawn on black and on white, which tells how much is seen through it
            Picture parts[2] = { partOf(picture, area), partOf(picture, area) };
            Area bounds_ = bounds;
            int next = veil;
            for (int part = 0; part < 2 && parts[0].pixels && parts[1].pixels; part++) {
                fillPart(&parts[part], area, part ? 0xFFFFFF : 0);
                bounds = area;
                next = paintItems(page, one->first, one->end, veil, depth + 1, scroll, &parts[part]);
                bounds = bounds_;
            }
            if (next == veil) while (next < page->veilCount && page->veils[next].first < one->end) next++;
            veil = next;
            if (parts[0].pixels && parts[1].pixels) {
                filterPart(filters, &parts[0], &parts[1], area, picture->scale);
                doRows(showPartRows, &(PartShowing){ picture, parts, cover, area, strength }, area.top, area.bottom, (area.right - area.left) * 4);
            }
            for (int part = 0; part < 2; part++) if (parts[part].pixels) freePart(&parts[part], area);
            free(cover);
            continue;
        }
        Picture behind = partOf(picture, area);
        if (behind.pixels) copyArea(&behind, picture, area);
        veil = paintItems(page, one->first, one->end, veil, depth + 1, scroll, picture);
        if (behind.pixels) doRows(mixBehindRows, &(BehindMixing){ picture, &behind, cover, area, strength }, area.top, area.bottom, (area.right - area.left) * 3);
        if (behind.pixels) freePart(&behind, area);
        free(cover);
    }
    return veil;
}

// All of the page that is in one part of the picture.
// Everything below the first thing whose picture is kept: it stays the same while that moves, but for what is `old` in it.
static struct { Picture picture; Area area, old; double scroll; const Node *node; int first; CardPicture card; int unsent, unsentEnd, isStill; uint32_t plain; int isUnsure; } behind;     // pixels NULL: there is none; unsent: the first row that is another on Facet; isStill: it was right for this picture already
static int mayBeLate;               // whoever has a canvas painted calls finishLateCanvas
static int isAgain;                 // the same page is drawn as before, but for what moves

static int isWithin(Area area, Area other) { return area.left >= other.left && area.top >= other.top && area.right <= other.right && area.bottom <= other.bottom; }

void forgetBehind(void) { if (behind.picture.pixels) freePart(&behind.picture, behind.area); behind.picture.pixels = NULL; forgetCardPicture(&behind.card); }

// The items are in another order, or others. If one color was all there was, that is probably so still.
void doubtBehind(void) { if (behind.plain) behind.isUnsure = 1; else forgetBehind(); }

void forgetBehindAt(const Node *node, int first, double left, double top, double right, double bottom) {
    if (!behind.picture.pixels || first >= behind.first || left >= right || top >= bottom) return;
    for (const Node *around = node; around; around = around->parent) if (around == behind.node) return;
    int scale = behind.picture.scale;
    Area area = { (int)fmax(behind.area.left, floor(left * scale) - 2), (int)fmax(behind.area.top, floor(top * scale) - 2), (int)fmin(behind.area.right, ceil(right * scale) + 2), (int)fmin(behind.area.bottom, ceil(bottom * scale) + 2) }, *old = &behind.old;
    if (area.left >= area.right || area.top >= area.bottom) return;
    *old = old->left >= old->right ? area : (Area){ old->left < area.left ? old->left : area.left, old->top < area.top ? old->top : area.top, old->right > area.right ? old->right : area.right, old->bottom > area.bottom ? old->bottom : area.bottom };
}

// The first veil of something that is kept and in nothing else that is drawn apart, if it is seen in `bounds`; or -1.
static int movingVeil(const Page *page, double scroll, const Picture *picture) {
    for (int veil = 0, end = 0; veil < page->veilCount; veil++) {
        const Veil *one = &page->veils[veil];
        if (one->first < end) continue;
        end = one->end;
        if (!one->node || !one->node->style->isKept) continue;
        for (int index = one->first; index < one->end; index++) if (isSeen(&page->items[index], scroll, picture)) return veil;
        return -1;
    }
    return -1;
}

// How many of the first items are there already, below what moves, as nothing of them has changed.
static int stillGround(const Page *page, double scroll, const Picture *picture) {
    if (!behind.picture.pixels || behind.isUnsure || behind.scroll != scroll || behind.old.left < behind.old.right) return 0;
    int veil = movingVeil(page, scroll, picture);
    return veil >= 0 && page->veils[veil].first == behind.first && page->veils[veil].node == behind.node ? behind.first : 0;
}

// The first canvas in sight that is in nothing that is drawn apart, or -1; and the first veil that begins after it.
static int seenCanvas(const Page *page, double scroll, const Picture *picture, int *next) {
    for (int index = 0, veil = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        while (veil < page->veilCount && page->veils[veil].first < index) veil++;
        if (veil < page->veilCount && page->veils[veil].first == index) { index = page->veils[veil].end - 1; continue; }
        if (item->kind != ItemImage || !item->node->image || (!item->node->image->canvas && !item->node->image->videoTexture) || item->style->isHidden || !isSeen(item, scroll, picture)) continue;
        *next = veil;
        return index;
    }
    return -1;
}

static void paintGround(const Page *page, double scroll, const Picture *picture, int end) { // and the first items
    int scale = picture->scale;
    double height = (double)picture->height / scale;
    openWindow();
    if (page->background >> 24 < 255) fillArea(picture, 0, 0, picture->width, picture->height, 0xFFFFFFFF);
    fillArea(picture, 0, 0, picture->width, picture->height, page->background);
    if (page->backdrop) paintBackdrop(page->backdrop, 0, -scroll, (double)picture->width / scale, page->height > height ? page->height : height, scroll, picture);
    paintItems(page, 0, end, 0, 0, scroll, picture);
}

// Whether it is one color all over the window, with nothing to be seen through it.
static int isPlainCover(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    double left, top, right, bottom, one = 1.0 / picture->scale;
    if (item->kind != ItemBox || style->background >> 24 != 255 || style->shadows || style->filters[0] || style->filters[1] || style->outline.isShown || item->clip) return 0;
    for (int index = 0; index < style->backdrop.count; index++) if (style->backdrop.list[index].picture || style->backdrop.list[index].gradient || style->backdrop.list[index].clip != BoxBorder) return 0;
    for (int side = 0; side < 4; side++) if (style->borders[side].isShown || style->radius[side].pixels > 0 || style->radius[side].percent > 0) return 0;
    left = item->x; top = item->y - scrollFor(item, scroll); right = left + item->width; bottom = top + item->height;
    return left <= 0 && top <= 0 && right >= picture->width * one && bottom >= picture->height * one;
}

// The color that is all there is below that item; 0: there is more.
static uint32_t plainGround(const Page *page, double scroll, const Picture *picture, int end) {
    Area bounds_ = bounds;
    uint32_t color = page->backdrop ? 0 : page->background >> 24 == 255 ? page->background : page->background >> 24 ? 0 : 0xFFFFFFFF;
    int isApart = 0;            // something of it is seen through as one
    for (int veil = 0; veil < page->veilCount && page->veils[veil].first < end; veil++) isApart = 1;
    bounds = (Area){ 0, 0, picture->width, picture->height };
    for (int index = 0; index < end; index++) {
        const Item *item = &page->items[index];
        if (!isApart && isSeen(item, scroll, picture) && isPlainCover(item, scroll, picture)) { color = item->style->background; continue; }
        if (item->kind == ItemImage && (item->width <= 0 || item->height <= 0)) continue;
        if ((item->kind != ItemBox || isDrawn(item->style)) && isSeen(item, scroll, picture)) color = 0;
    }
    bounds = bounds_;
    return color;
}

#define BEHIND_AROUND 48            // pixels more than are wanted now, as it may move there

// Has what is below that item, the first of what moves, ready for `bounds`. 0: there is no memory for it.
static int findBehind(const Page *page, const Node *node, int first, double scroll, const Picture *picture) {
    Area bounds_ = bounds, *old = &behind.old;
    uint32_t plain = plainGround(page, scroll, picture, first);
    if (behind.isUnsure && plain != behind.plain) forgetBehind();
    behind.isUnsure = 0;
    if (!behind.picture.pixels || behind.scroll != scroll || behind.node != node || behind.first != first || behind.picture.scale != picture->scale || behind.picture.width != picture->width || behind.picture.height != picture->height || !isWithin(bounds, behind.area)) {
        forgetBehind();
        behind.area = (Area){ bounds.left > BEHIND_AROUND ? bounds.left - BEHIND_AROUND : 0, bounds.top > BEHIND_AROUND ? bounds.top - BEHIND_AROUND : 0, bounds.right + BEHIND_AROUND < picture->width ? bounds.right + BEHIND_AROUND : picture->width, bounds.bottom + BEHIND_AROUND < picture->height ? bounds.bottom + BEHIND_AROUND : picture->height };
        behind.picture = partOf(picture, behind.area);
        if (!behind.picture.pixels) return 0;
        behind.scroll = scroll; behind.node = node; behind.first = first; behind.plain = plain;
        *old = behind.area;
    }
    behind.isStill = old->left >= old->right;
    if (!behind.isStill) {
        for (int index = 0; index < first; index++) if (page->items[index].kind <= ItemImage && (page->items[index].style->filters[0] || page->items[index].style->filters[1])) *old = behind.area;   // what is blurred reaches farther
        bounds = *old;
        paintGround(page, scroll, &behind.picture, first);
        if (behind.unsent >= behind.unsentEnd) { behind.unsent = old->top; behind.unsentEnd = old->bottom; }
        if (old->top < behind.unsent) behind.unsent = old->top;
        if (old->bottom > behind.unsentEnd) behind.unsentEnd = old->bottom;
        bounds = bounds_;
        *old = (Area){ 0, 0, 0, 0 };
    }
    return 1;
}

static void takeBehind(const Picture *picture, int left, int top, int right, int bottom) { copyArea(picture, &behind.picture, (Area){ left, top, right, bottom }); }

#define CARD_PIXELS 400000          // with fewer it is not worth to ask Facet

static Area joinedArea(Area one, Area other) { return (Area){ one.left < other.left ? one.left : other.left, one.top < other.top ? one.top : other.top, one.right > other.right ? one.right : other.right, one.bottom > other.bottom ? one.bottom : other.bottom }; }

// What is kept with what is behind it, by Facet: this one and those that come right after it. Gives the first veil that begins later, and in *end the
// first item after them; or -1 if it is to be done here. isAlone: only if nothing else is seen above them.
static int paintOnCard(const Page *page, int veil, double scroll, const Picture *picture, int isAlone, int *end) {
    Seen seen[LAYERS_MOST];
    int count = 0, next = veil, last = page->veils[veil].first;
    if (!cardHost || cardHost->isDirect || !behind.isStill) return -1;        // what changes all the time would have to be sent all the time
    while (count < LAYERS_MOST && next < page->veilCount) {
        const Veil *one = &page->veils[next];
        while (last < one->first && !isSeen(&page->items[last], scroll, picture)) last++;
        if (last != one->first || !one->node || !one->node->style->isKept || (count && one->node->style->hasOtherShadow)) break;
        seen[count].kept = NULL;
        wanted = &seen[count];
        int after = paintKept(page, next, 0, scroll, picture);
        wanted = NULL;
        if (after < 0 || !seen[count].kept || seen[count].area.left >= seen[count].area.right || seen[count].area.top >= seen[count].area.bottom) break;
        last = one->end;
        next = after;
        count++;
    }
    if (!count) return -1;
    if (isAlone) for (int index = last; index < page->count; index++) if ((page->items[index].kind != ItemBox || isDrawn(page->items[index].style)) && isSeen(&page->items[index], scroll, picture)) return -1;
    Layers layers = { .ground = &behind.card, .groundArea = behind.area, .area = seen[0].area, .shadowLook = seen[0].look, .count = count };
    Shape shape;
    OtherShadow shadow;
    int hasShadow = placeShadowOf(seen[0].box, seen[0].turned, &seen[0].forth, seen[0].down, picture, &layers.shadowSeen, &shape);
    if (hasShadow) layers.area = joinedArea(layers.area, layers.shadowSeen);
    for (int index = 1; index < count; index++) layers.area = joinedArea(layers.area, seen[index].area);
    const Area all = layers.area;
    if ((double)(all.right - all.left) * (all.bottom - all.top) < CARD_PIXELS || !hasCard()) return -1;
    int width = behind.area.right - behind.area.left, height = behind.area.bottom - behind.area.top;
    if (!sendToCard(&behind.card, rowAt(&behind.picture, behind.area.top) + behind.area.left, (size_t)width, width, height, behind.unsent - behind.area.top, behind.unsentEnd - behind.area.top)) return -1;
    behind.unsent = behind.unsentEnd = 0;
    for (int index = 0; index < count; index++) {
        const Seen *one = &seen[index];
        Kept *kept = one->kept;
        int keptWidth = kept->area.right - kept->area.left, keptHeight = kept->area.bottom - kept->area.top;
        if (!kept->card.name && !sendToCard(&kept->card, rowAt(&kept->picture, kept->area.top) + kept->area.left, (size_t)keptWidth, keptWidth, keptHeight, 0, keptHeight)) return -1;
        layers.list[index] = (Layer){ &kept->card, { kept->area.left + one->right, kept->area.top + one->below, kept->area.right + one->right, kept->area.bottom + one->below }, one->area, one->keptLook, one->strength };
        const double *v = one->keptLook.v;
        if (isStraight(&one->keptLook)) layers.list[index].look = (Flat){ { 1, 0, floor(v[2] / v[8] + 0.5), 0, 1, floor(v[5] / v[8] + 0.5), 0, 0, 1 } };
    }
    if (hasShadow && makeOtherShadow(seen[0].box->style, &shape, &seen[0].look, layers.shadowSeen, picture, &shadow)) layers.shadow = &shadow;
    int isDone = showLayersOnCard(&layers, picture);
    if (layers.shadow) freePart(&shadow.picture, shadow.area);
    if (!isDone) return -1;
    takeBehind(picture, bounds.left, bounds.top, bounds.right, all.top);
    takeBehind(picture, bounds.left, all.bottom, bounds.right, bounds.bottom);
    takeBehind(picture, bounds.left, all.top, all.left, all.bottom);
    takeBehind(picture, all.right, all.top, bounds.right, all.bottom);
    *end = last;
    return next;
}

// What moves, if nothing else is above it there: by Facet, in the window itself. 0: it is to be done like everything else.
static int paintMoving(const Page *page, double scroll, const Picture *picture, Area area) {
    if (!cardHost || !cardHost->aim || cardHost->isDirect || (page->focus && page->hasRing)) return 0;
    paintedPage = page;
    if (page->document) useFonts(page->document);
    bounds = area;
    int veil = movingVeil(page, scroll, picture), end;
    return veil >= 0 && findBehind(page, page->veils[veil].node, page->veils[veil].first, scroll, picture) && paintOnCard(page, veil, scroll, picture, 1, &end) >= 0;
}

static void paintPart(const Page *page, double scroll, const Picture *picture, Area area) {
    paintedPage = page;
    if (page->document) useFonts(page->document);
    bounds = area;
    int veil = isAgain ? movingVeil(page, scroll, picture) : -1, isKept = veil >= 0, first = isKept ? page->veils[veil].first : isAgain ? seenCanvas(page, scroll, picture, &veil) : -1;
    if (first >= 0 && findBehind(page, isKept ? page->veils[veil].node : page->items[first].node, first, scroll, picture)) {
        int end, next = isKept ? paintOnCard(page, veil, scroll, picture, 0, &end) : -1;
        if (next >= 0) paintItems(page, end, page->count, next, 0, scroll, picture);
        else {
            takeBehind(picture, area.left, area.top, area.right, area.bottom);
            paintItems(page, first, page->count, veil, 0, scroll, picture);
        }
    } else paintGround(page, scroll, picture, page->count);
    if (page->focus && page->hasRing) paintRing(page, scroll, picture);
}

// A canvas that is drawn in space, with what is behind it, by Facet and without a copy here. Only the rows in
// which something else is over it are put together aside. 0: it is to be done like everything else.
static struct { Area aside; int isOver, isLate, isThere; } late;       // what is over a canvas that a GPU may still be at

int canvasFills;
int isCanvasLate(void) { return late.isLate; }
void awaitLateCanvas(void) {
    if (late.isLate && !late.isThere && cardHost->awaitCanvas) cardHost->awaitCanvas();
    late.isThere = 1;
}
// Waits for that, and draws what is over it.
void finishLateCanvas(const Page *page, double scroll, const Picture *picture) {
    if (!late.isLate) return;
    awaitLateCanvas();
    late.isLate = 0;
    int next = 0, first;
    bounds = late.aside;
    if (!late.isOver || (first = seenCanvas(page, scroll, picture, &next)) < 0) return;
    paintedPage = page;
    if (page->document) useFonts(page->document);
    openWindow();
    paintItems(page, first + 1, page->count, next, 0, scroll, picture);
}

typedef struct { const Picture *parts; Area area; } OverMixing;
static void mixOverRows(void *context, int from, int until) { // drawn on black and on white, which tells how much is seen through it
    const OverMixing *all = context;
    for (int row = from; row < until; row++) {
        const uint32_t *black = rowAt(&all->parts[0], row), *white = rowAt(&all->parts[1], row);
        uint32_t *to = over.pixels + (size_t)row * (size_t)over.width;
        for (int place = all->area.left; place < all->area.right; place++) {
            uint32_t color = inMemory(black[place]) & 0xFFFFFF, more = inMemory(white[place]) & 0xFFFFFF;
            int seen = (int)(more >> 8 & 255) - (int)(color >> 8 & 255), alpha = 255 - (seen < 0 ? 0 : seen);
            to[place] = alpha ? color | (uint32_t)alpha << 24 : 0;
        }
    }
}

static void noteCovered(Area area) {
    for (int down = area.top / OVER_CELL; down * OVER_CELL < area.bottom && down < OVER_CELLS; down++) for (int across = area.left / OVER_CELL; across * OVER_CELL < area.right && across < OVER_CELLS; across++) over.cells[down][across] = 1;
}
static void noteUnsent(Area area) {
    for (int band = area.top / OVER_BAND; band * OVER_BAND < area.bottom; band++) {
        if (over.unsent[band].left >= over.unsent[band].right) { over.unsent[band].left = area.left; over.unsent[band].right = area.right; }
        if (area.left < over.unsent[band].left) over.unsent[band].left = area.left;
        if (area.right > over.unsent[band].right) over.unsent[band].right = area.right;
    }
}

// Whether a text beside something stays beside it. What reachOf leaves around letters is for the largest there are; to the side they
// hardly go beyond their place.
static int isTextBeside(const Item *item, const Picture *picture) {
    if (item->kind != ItemText || item->turned) return 0;
    double more = item->style->font.size / 4;
    for (const Shadow *shadow = item->style->textShadows; shadow; shadow = shadow->next) more = fmax(more, item->style->font.size / 4 + fabs(shadow->x) + shadow->softness * 1.5);
    return (item->x + item->width + more) * picture->scale < bounds.left || (item->x - item->lead - more) * picture->scale > bounds.right;
}

// A canvas of which only the pixels are others, with nothing else at its place: they are what is to be seen. 0: it has to be painted like all else.
static int copyOver(const Page *page, const Node *node, int first, double scroll, const Picture *picture) {
    const Item *item = NULL;
    Image *image = node->image;
    Area all, bounds_ = bounds;
    Shape shape;
    int which = first;
    for (; which < page->count; which++) if (page->items[which].node == node && page->items[which].kind == ItemImage) { item = &page->items[which]; break; }
    if (!item) return 1;        // it is not to be seen
    if (item->turned || item->clip || item->style->isHidden || !image || isInSpace(image) || !image->bitmap.pixels) return 0;
    for (int veil = 0; veil < page->veilCount; veil++) if (page->veils[veil].first <= which && page->veils[veil].end > which) return 0;
    if (!placeImage(item, scrollFor(item, scroll), picture->scale, &all, &shape)) return 0;
    int width = all.right - all.left, height = all.bottom - all.top, columns = image->bitmap.columns, rows = image->bitmap.rows, round = 0;
    if (all.left < 0 || all.top < 0 || all.right > over.width || all.bottom > over.height || abs(width - columns) > 1 || abs(height - rows) > 1 || columns < 1 || rows < 1) return 0;     // one more or less comes from where it is
    if ((int)shape.left != all.left || (int)shape.top != all.top || (int)shape.right != all.right || (int)shape.bottom != all.bottom) return 0;
    bounds = all;
    int isAlone = 1;
    for (int index = first; index < page->count && isAlone; index++) {
        const Item *other = &page->items[index];
        if (index == which || (other->kind == ItemBox && !isDrawn(other->style)) || !isSeen(other, scroll, picture) || isTextBeside(other, picture)) continue;
        // Its own box may have a border and a shadow around it, but nothing under it.
        if (other->node != node || other->kind != ItemBox || other->style->background >> 24 || other->style->backdrop.count || other->style->filters[1]) isAlone = 0;
    }
    bounds = bounds_;
    if (!isAlone) return 0;
    if (shape.isRound) for (int corner = 0; corner < 4; corner++) { round = (int)fmax(round, ceil(fmax(shape.across[corner], shape.down[corner])) + 1); }
    if (round * 2 >= width || round * 2 >= height) return 0;
    for (int row = 0; row < height; row++) {
        const uint32_t *from = image->bitmap.pixels + (size_t)(row < rows ? row : rows - 1) * (size_t)columns;
        uint32_t *to = over.pixels + (size_t)(all.top + row) * (size_t)over.width + all.left;
        int start = row < round || row >= height - round ? round : 0, end = width - start, some = end < columns ? end : columns;
        memcpy(to + start, from + start, (size_t)(some - start) * 4);
        if (end > some) to[some] = from[some - 1];
    }
    noteUnsent(all);
    noteCovered(all);
    double one = 1.0 / over.scale, side = round * one, left = all.left * one, top = all.top * one, right = all.right * one, bottom = all.bottom * one, less = 2 * one;      // forgetOverAt takes two pixels more
    if (round) for (int corner = 0; corner < 4; corner++) {
        double x = corner & 1 ? right - side : left, y = corner >> 1 ? bottom - side : top;
        forgetOverAt(NULL, x + less, y + less, x + fmax(side - less, less + one), y + fmax(side - less, less + one));
    }
    return 1;
}

// Where the GPU has a copy it gets what is another now.
static int sendOver(void) {
    int bands = (over.height + OVER_BAND - 1) / OVER_BAND;
    for (int first = 0, end; first < bands; first = end) {
        end = first + 1;
        if (over.unsent[first].left >= over.unsent[first].right) continue;
        while (end < bands && over.unsent[end].left == over.unsent[first].left && over.unsent[end].right == over.unsent[first].right) end++;
        int last = end * OVER_BAND < over.height ? end * OVER_BAND : over.height;
        if (!cardHost->putOver(over.width, over.height, (int[]){ over.unsent[first].left, first * OVER_BAND, over.unsent[first].right, last })) { forgetOver(); return 0; }
    }
    memset(over.unsent, 0, sizeof over.unsent);
    return 1;
}

// Has the picture of what is above a canvas that is all of the window. 0: that cannot be: something changes what is behind it, or there is no memory.
static int paintOver(const Page *page, const Node *node, int first, int veil, double scroll, const Picture *picture) {
    const CardHost *host = cardHost;
    Area bounds_ = bounds, all = { 0, 0, picture->width, picture->height };
    if (!host->makeOver || picture->height > OVER_BAND * (int)(sizeof over.unsent / sizeof over.unsent[0]) || page->height * picture->scale > picture->height + 0.5) return 0;     // the scroller is above it as well
    for (int index = first; index < page->count; index++) if (page->items[index].style->filters[1] && isSeen(&page->items[index], scroll, picture)) return 0;
    if (!over.pixels || over.width != picture->width || over.height != picture->height) {
        over.pixels = (uint32_t *)(void *)host->makeOver((size_t)picture->width * (size_t)picture->height * 4);
        over.width = picture->width; over.height = picture->height;
        if (!over.pixels) return 0;
        forgetOver();
    }
    if (over.scale != picture->scale || over.scroll != scroll || over.node != node || over.document != page->document) forgetOver();
    over.scale = picture->scale; over.scroll = scroll; over.node = node; over.document = page->document;
    if (over.isAll) {
        memset(over.pixels, 0, (size_t)over.width * (size_t)over.height * 4);
        noteUnsent(all);
        memset(over.cells, 0, sizeof over.cells);
        over.isAll = 0;
        over.count = 0;
        for (int index = first; index < page->count; index++) {
            double edges[4];
            if (isSeen(&page->items[index], scroll, picture) && seenPlace(&page->items[index], scroll, edges)) forgetOverAt(NULL, edges[0], edges[1], edges[2], edges[3]);
        }
        for (int index = 0; index < page->veilCount; index++) if (page->veils[index].first >= first && page->veils[index].node && page->veils[index].node->style->filters[0]) { over.list[0] = all; over.count = 1; }
    }
    for (int index = 0; index < over.canvasCount; index++) {
        const Node *one = over.canvases[index];
        if (copyOver(page, one, first, scroll, picture)) continue;
        for (int item = first; item < page->count; item++) { double edges[4]; if (page->items[item].node == one && seenPlace(&page->items[item], scroll, edges)) forgetOverAt(NULL, edges[0], edges[1], edges[2], edges[3]); }
    }
    over.canvasCount = 0;
    for (int index = 0; index < over.count; index++) {
        Area area = over.list[index];
        Picture parts[2] = { partOf(picture, area), partOf(picture, area) };
        int isThere = parts[0].pixels && parts[1].pixels;
        for (int part = 0; part < 2 && isThere; part++) {
            fillPart(&parts[part], area, part ? 0xFFFFFF : 0);
            bounds = area;
            openWindow();
            paintItems(page, first, page->count, veil, 0, scroll, &parts[part]);
        }
        if (isThere) doRows(mixOverRows, &(OverMixing){ parts, area }, area.top, area.bottom, (area.right - area.left) * 2);
        for (int part = 0; part < 2; part++) if (parts[part].pixels) freePart(&parts[part], area);
        if (!isThere) { bounds = bounds_; forgetOver(); return 0; }
        noteUnsent(area);
        noteCovered(area);
    }
    over.count = 0;
    bounds = bounds_;
    return !host->putOver || sendOver();
}

static int paintCanvas(const Page *page, double scroll, const Picture *picture, Area area) {
    int next = 0, scale = picture->scale;
    Area all, clip;
    Shape shape;
    paintedPage = page;
    if (!cardHost || !cardHost->aim || (page->focus && page->hasRing)) return 0;
    if (page->document) useFonts(page->document);
    bounds = area;
    int first = movingVeil(page, scroll, picture) < 0 ? seenCanvas(page, scroll, picture, &next) : -1;
    const Item *item = first >= 0 ? &page->items[first] : NULL;
    if (!item || item->turned || !canShowCanvas(item->node->image) || !placeImage(item, scrollFor(item, scroll), scale, &all, &shape) || shape.isRound || all.left >= all.right || all.top >= all.bottom) return 0;
    clip = (Area){ (int)fmax(all.left, shape.left), (int)fmax(all.top, shape.top), (int)fmin(all.right, shape.right), (int)fmin(all.bottom, shape.bottom) };
    if (item->clip) {
        double down = scrollFor(item, scroll);
        int left = pixelAt(item->clip->left, scale), top = pixelAt(item->clip->top - down, scale), right = pixelAt(item->clip->right, scale), bottom = pixelAt(item->clip->bottom - down, scale);
        clip = (Area){ clip.left > left ? clip.left : left, clip.top > top ? clip.top : top, clip.right < right ? clip.right : right, clip.bottom < bottom ? clip.bottom : bottom };
    }
    // One color behind all of it needs no picture, which may be large.
    int isAll = isWithin(area, clip) && isWithin(area, all) && needsNoGround(item->node->image, all.right - all.left, all.bottom - all.top);
    uint32_t plain = isAll ? isSeenThrough(item->node->image) ? plainGround(page, scroll, picture, first) : 0xFF000000 : 0;
    isAll = plain != 0;
    if (isAll && behind.node == item->node) forgetBehind();
    if (!isAll && (!findBehind(page, item->node, first, scroll, picture) || (!behind.isStill && !item->node->image->video))) return 0;     // video has no CPU pixels to fall back to
    int isWindow = all.left == area.left && all.right == area.right && all.top == area.top && all.bottom == area.bottom;       // all of it goes to the window at once: what is over it is drawn there
    int width = behind.area.right - behind.area.left, height = behind.area.bottom - behind.area.top, over_ = area.bottom, overEnd = area.top;
    for (int index = first + 1, veil = next; index < page->count; index++) {
        while (veil < page->veilCount && page->veils[veil].first < index) veil++;
        int isApart = veil < page->veilCount && page->veils[veil].first == index, end = isApart ? page->veils[veil].end : index + 1;
        for (; index < end; index++) {
            double edges[4];
            if (!isSeen(&page->items[index], scroll, picture)) continue;
            if (isApart && !isWindow) return 0;
            if (isApart) { over_ = area.top; overEnd = area.bottom; }      // it may reach farther than it is
            if (!seenPlace(&page->items[index], scroll, edges)) continue;
            int from = pixelAt(edges[1], scale) - 2, to = pixelAt(edges[3], scale) + 2;
            if (from < over_) over_ = from;
            if (to > overEnd) overEnd = to;
        }
        index = end - 1;
    }
    if (over_ < area.top) over_ = area.top;
    if (overEnd > area.bottom) overEnd = area.bottom;
    if (over_ >= overEnd) over_ = overEnd = area.bottom;
    if (!isAll) {
        if (!sendToCard(&behind.card, rowAt(&behind.picture, behind.area.top) + behind.area.left, (size_t)width, width, height, behind.unsent - behind.area.top, behind.unsentEnd - behind.area.top)) return 0;
        behind.unsent = behind.unsentEnd = 0;
    }
    CanvasPlace canvas = { item->node->image, isAll ? NULL : &behind.card, behind.area, clip, all.left, all.top, all.right - all.left, all.bottom - all.top, NULL, 0, plain };
    Area straight[2] = { { area.left, area.top, area.right, over_ }, { area.left, overEnd, area.right, area.bottom } }, aside = { area.left, over_, area.right, overEnd };
    if (isWindow) {
        CardHost *host = (CardHost *)cardHost;
        int isOver = over_ < overEnd, isTogether = isOver && paintOver(page, item->node, first + 1, next, scroll, picture);
        if (isTogether) { canvas.over = over.pixels + (size_t)area.top * (size_t)over.width + area.left; canvas.overRow = over.width; isOver = 0; host->overCells = (const uint8_t (*)[OVER_CELLS])over.cells; }
        host->showsLater = mayBeLate && host->awaitCanvas && (host->isDirect || !isOver);      // nobody is to see it without what is over it
        int isShown = showCanvasOnCard(&canvas, &area, 1, (Area){ 0, 0, 0, 0 }, picture, picture);
        late.isLate = isShown && host->showsLater;
        late.isThere = 0;
        host->showsLater = 0;
        if (!isShown) return 0;
        canvasFills = !isOver && area.left == 0 && area.top == 0 && area.right == picture->width && area.bottom == picture->height;
        late.aside = aside;
        late.isOver = isOver;
        if (late.isLate || !late.isOver) return 1;
        bounds = aside;
        paintItems(page, first + 1, page->count, next, 0, scroll, picture);
        return 1;
    }
    Picture part = partOf(picture, aside);
    if (over_ < overEnd && !part.pixels) return 0;
    int isDone = showCanvasOnCard(&canvas, straight, 2, aside, picture, &part);
    if (isDone && part.pixels) {
        bounds = aside;
        paintItems(page, first + 1, page->count, next, 0, scroll, &part);
        for (int row = over_; row < overEnd; row++) memcpy(rowAt(picture, row) + area.left, rowAt(&part, row) + area.left, (size_t)(area.right - area.left) * 4);
    }
    if (part.pixels) freePart(&part, aside);
    return isDone;
}

// The same, but the picture gets it all at once: it is in a window, and what is behind something must not
// be seen there before that is drawn. `more`: how much is drawn for it. 0: there is no memory for that.
static int paintAside(const Page *page, double scroll, const Picture *picture, Area area, Area more) {
    Picture part = partOf(picture, more);
    if (!part.pixels) return 0;
    paintPart(page, scroll, &part, more);
    copyArea(picture, &part, area);
    freePart(&part, more);
    return 1;
}

void paintPage(const Page *page, double scroll, const Picture *picture) {
    Area all = { 0, 0, picture->width, picture->height };
    beginKeeping();
    forgetBehind();
    if (!paintAside(page, scroll, picture, all, all)) paintPart(page, scroll, picture, all);
}

// MARK: - After scrolling

#define REGION_LIMIT 48
typedef struct { Area list[REGION_LIMIT]; int count; } Regions;

static void addRegion(Regions *regions, Area area, const Picture *picture) {
    if (area.left < 0) area.left = 0;
    if (area.top < 0) area.top = 0;
    if (area.right > picture->width) area.right = picture->width;
    if (area.bottom > picture->height) area.bottom = picture->height;
    if (area.left >= area.right || area.top >= area.bottom) return;
    // With the one that becomes the least larger by it, if both together are hardly more to draw.
    double least = 1e18, own = (double)(area.right - area.left) * (area.bottom - area.top);
    int nearest = -1;
    for (int index = 0; index < regions->count; index++) {
        const Area *one = &regions->list[index];
        int left = one->left < area.left ? one->left : area.left, top = one->top < area.top ? one->top : area.top, right = one->right > area.right ? one->right : area.right, bottom = one->bottom > area.bottom ? one->bottom : area.bottom;
        double more = (double)(right - left) * (bottom - top) - (double)(one->right - one->left) * (one->bottom - one->top);
        if (more < least) { least = more; nearest = index; }
    }
    if (nearest >= 0 && (regions->count == REGION_LIMIT || least <= own + 1600)) {
        Area *one = &regions->list[nearest];
        if (area.left < one->left) one->left = area.left;
        if (area.top < one->top) one->top = area.top;
        if (area.right > one->right) one->right = area.right;
        if (area.bottom > one->bottom) one->bottom = area.bottom;
        return;
    }
    regions->list[regions->count++] = area;
}

static Area largerBy(Area area, int more, const Picture *picture) {
    area.left = area.left > more ? area.left - more : 0; area.top = area.top > more ? area.top - more : 0;
    area.right = area.right + more < picture->width ? area.right + more : picture->width; area.bottom = area.bottom + more < picture->height ? area.bottom + more : picture->height;
    return area;
}

// How far around a part things matter to it, as something in it is blurred.
static int isInKept(const Item *item) { // of which there is a whole picture, with what is blurred of it
    if (item->style->filters[1]) return 0;
    for (const Node *around = item->node; around; around = around->parent) if (around->style && around->style->isKept) { const Kept *kept = keptNow(around); return kept && kept->isAll; }
    return 0;
}
static int blurReach(const Page *page, double scroll, const Picture *picture, Area area, int isMoving) {
    double most = 0;
    bounds = area;
    for (int index = isMoving ? stillGround(page, scroll, picture) : 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        if (item->kind > ItemImage || (!item->style->filters[0] && !item->style->filters[1])) continue;
        double reach = fmax(filterReach(item->style->filters[0]), filterReach(item->style->filters[1]));
        if (reach > most && isSeen(item, scroll, picture) && !(isMoving && isInKept(item))) most = reach;
    }
    return most > 0 ? pixelAt(most, picture->scale) + 1 : 0;
}

// MARK: Ahead of the scrolling

// Strips across the page that are ready before they come into sight, without what stays where it is
// when the page is scrolled. Of what has changed in one since, only the place is known.
#define STRIP_HEIGHT 256        // pixels
#define STRIP_LIMIT 64
#define STRIPS_PIXELS 20000000.0
typedef struct { uint32_t *pixels; int number; Area old; } Strip;       // pixels NULL: not in use. The number: which one from the top. old: in it, empty if all is right
static struct { Strip list[STRIP_LIMIT]; int width, scale; } strips;

void forgetAhead(void) { forgetKept(); for (int index = 0; index < STRIP_LIMIT; index++) { free(strips.list[index].pixels); strips.list[index].pixels = NULL; } }

void forgetAheadAt(double left, double top, double right, double bottom) {
    int scale = strips.scale;
    if (left >= right || top >= bottom) return;
    for (int index = 0; index < STRIP_LIMIT; index++) {
        Strip *strip = &strips.list[index];
        if (!strip->pixels) continue;
        int upper = strip->number * STRIP_HEIGHT;
        Area area = { pixelAt(left, scale) - 2, pixelAt(top, scale) - 2 - upper, pixelAt(right, scale) + 2, pixelAt(bottom, scale) + 2 - upper }, *old = &strip->old;
        if (area.left < 0) area.left = 0;
        if (area.top < 0) area.top = 0;
        if (area.right > strips.width) area.right = strips.width;
        if (area.bottom > STRIP_HEIGHT) area.bottom = STRIP_HEIGHT;
        if (area.left >= area.right || area.top >= area.bottom) continue;
        if (old->left >= old->right) { *old = area; continue; }
        if (area.left < old->left) old->left = area.left;
        if (area.top < old->top) old->top = area.top;
        if (area.right > old->right) old->right = area.right;
        if (area.bottom > old->bottom) old->bottom = area.bottom;
    }
}

static Strip *stripAt(int number) {
    for (int index = 0; index < STRIP_LIMIT; index++) if (strips.list[index].pixels && strips.list[index].number == number) return &strips.list[index];
    return NULL;
}

static int stripsFor(const Picture *picture) { // how many there may be
    double count = STRIPS_PIXELS / ((double)picture->width * STRIP_HEIGHT);
    return count > STRIP_LIMIT ? STRIP_LIMIT : (int)count;
}

static int stripsGoUp;          // the way the page was last scrolled

// How far a strip is from those in sight, `first` to `last`. Where the page comes from is farther than the same distance where it goes.
static int farOf(int number, int first, int last) {
    int far = number < first ? first - number : number > last ? number - last : 0;
    return far * 2 + (far && (number < first) != stripsGoUp);
}

// NULL: there is no memory for it. The one farthest from what is in sight makes room for it, but only for one that is
// nearer: or two that are as far would take each other's place for ever.
static Strip *makeStrip(const Page *page, int number, double scroll, const Picture *like) {
    int scale = like->scale, width = like->width, most = stripsFor(like), count = 0, top = pixelAt(scroll, scale), first = top / STRIP_HEIGHT, screen = (top + like->height - 1) / STRIP_HEIGHT, mostFar = -1;
    Strip *strip = NULL, *farthest = NULL;
    for (int index = 0; index < STRIP_LIMIT; index++) {
        Strip *one = &strips.list[index];
        if (!one->pixels) { if (!strip) strip = one; continue; }
        count++;
        int far = farOf(one->number, first, screen);
        if (far > mostFar) { farthest = one; mostFar = far; }
    }
    if (count >= most) {
        if (!farthest || mostFar <= farOf(number, first, screen)) return NULL;
        free(farthest->pixels); farthest->pixels = NULL; strip = farthest;
    }
    if (!strip) return NULL;
    // What is blurred in it has to know what is around it.
    int reach, upper = number * STRIP_HEIGHT, last = (int)ceil(page->height * scale), end = upper + STRIP_HEIGHT;
    Picture whole = *like;
    whole.height = STRIP_HEIGHT;
    drawn = DrawAlong;
    reach = blurReach(page, (double)upper / scale, &whole, (Area){ 0, 0, width, STRIP_HEIGHT }, 0);
    reach = (reach + 7) & ~7;
    int from = upper > reach ? upper - reach : 0, until = end + reach < last ? end + reach : last > end ? last : end;
    Area all = { 0, 0, width, until - from };
    whole.height = until - from;
    Picture part = partOf(&whole, all);
    strip->pixels = malloc((size_t)width * STRIP_HEIGHT * 4);
    if (part.pixels && strip->pixels) {
        paintPart(page, (double)from / scale, &part, all);
        memcpy(strip->pixels, rowAt(&part, upper - from), (size_t)width * STRIP_HEIGHT * 4);
        strip->number = number;
        strip->old = (Area){ 0, 0, 0, 0 };
    } else { free(strip->pixels); strip->pixels = NULL; }
    drawn = DrawAll;
    if (part.pixels) freePart(&part, all);
    return strip->pixels ? strip : NULL;
}

static int canPaintAhead(const Page *page, double scroll, const Picture *picture) { // a place between two pixels, or the ring around something fixed, is not worth it
    if (strips.width != picture->width || strips.scale != picture->scale) { forgetAhead(); strips.width = picture->width; strips.scale = picture->scale; }
    return scroll == floor(scroll) && !(page->focus && page->hasRing) && stripsFor(picture) >= picture->height / STRIP_HEIGHT + 4;
}

int paintAhead(const Page *page, double before, double scroll, const Picture *like) {
    if (!canPaintAhead(page, scroll, like)) return 0;
    int top = pixelAt(scroll, like->scale), first = top / STRIP_HEIGHT, last = (top + like->height - 1) / STRIP_HEIGHT, end = ((int)ceil(page->height * like->scale) - 1) / STRIP_HEIGHT, isUp = scroll < before;
    int screen = last - first + 1, spare = stripsFor(like) - screen, behind = spare / 4, most = spare - behind;
    stripsGoUp = isUp;
    if (most > screen) most = screen;      // of them where it goes, and fewer where it comes from
    for (int far = 0; far <= most; far++) for (int turn = 0; turn < (far <= behind ? 2 : 1); turn++) {
        int number = (turn == 0) == isUp ? first - far : last + far;
        if (number < 0 || number > end || stripAt(number)) continue;
        return makeStrip(page, number, scroll, like) != NULL;
    }
    return 0;
}

// Copies a part of the picture from strips, making those that are not there. What is old in them goes to `regions`.
// 0: not all of it is there. `like`: the whole picture.
static int takeAhead(const Page *page, double scroll, const Picture *picture, Area area, const Picture *like, Regions *regions) {
    int top = pixelAt(scroll, picture->scale);
    for (int row = area.top, until = area.bottom; row < until;) {
        int number = (top + row) / STRIP_HEIGHT, start = number * STRIP_HEIGHT - top, end = start + STRIP_HEIGHT < until ? start + STRIP_HEIGHT : until;
        Strip *strip = stripAt(number);
        if (!strip) strip = makeStrip(page, number, scroll, like);
        if (!strip) return 0;
        for (int line = row; line < end; line++) memcpy(rowAt(picture, line) + area.left, strip->pixels + (size_t)(line - start) * (size_t)strips.width + area.left, (size_t)(area.right - area.left) * 4);
        Area old = strip->old;
        old.top += start; old.bottom += start;
        if (old.top < row) old.top = row;
        if (old.bottom > end) old.bottom = end;
        if (old.left < area.left) old.left = area.left;
        if (old.right > area.right) old.right = area.right;
        if (old.left < old.right && old.top < old.bottom) addRegion(regions, old, like);
        row = end;
    }
    return 1;
}

// Whether what is loose is above all else there, so that it can be drawn last.
static int isLooseAbove(const Page *page, double scroll, const Picture *picture, Area area) {
    int hasLoose = 0;
    bounds = area;
    for (int index = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        if (isLoose(item) ? hasLoose : !hasLoose) continue;
        if ((item->kind == ItemBox && !isDrawn(item->style)) || !isSeen(item, scroll, picture)) continue;
        if (!isLoose(item)) return 0;
        hasLoose = 1;
        for (int veil = 0; veil < page->veilCount && page->veils[veil].first <= index; veil++) if (page->veils[veil].end > index && !isLoose(&page->items[page->veils[veil].first])) return 0;
    }
    return 1;
}

// One part again, with what goes along taken from the strips. 0: that cannot be done.
static int paintLoose(const Page *page, double scroll, const Picture *picture, Area area, int reach) {
    Area more = largerBy(area, reach, picture);
    Regions old = { .count = 0 };
    if (!isLooseAbove(page, scroll, picture, more)) return 0;
    Picture part = partOf(picture, more);
    if (!part.pixels) return 0;
    int isDone = takeAhead(page, scroll, &part, more, picture, &old) && !old.count;
    if (isDone) {
        bounds = more;
        drawn = DrawLoose;
        paintItems(page, 0, page->count, 0, 0, scroll, &part);
        drawn = DrawAll;
        for (int row = area.top; row < area.bottom; row++) memcpy(rowAt(picture, row) + area.left, rowAt(&part, row) + area.left, (size_t)(area.right - area.left) * 4);
    }
    freePart(&part, more);
    return isDone;
}

static void paintRegions(const Page *page, double scroll, const Picture *picture, const Regions *regions, int reach) {
    for (int index = 0; index < regions->count; index++) {
        Area area = regions->list[index], more = largerBy(area, reach, picture);
        if (area.left >= area.right || area.top >= area.bottom || (isAgain && !reach && (paintCanvas(page, scroll, picture, area) || paintMoving(page, scroll, picture, area))) || paintAside(page, scroll, picture, area, more)) continue;
        if (reach) { paintPage(page, scroll, picture); return; }
        paintPart(page, scroll, picture, area);
    }
}

void paintScrolled(const Page *page, double before, double scroll, const Picture *picture) {
    int scale = picture->scale, distance = pixelAt(scroll - before, scale), width = picture->width, height = picture->height, away = distance < 0 ? -distance : distance;
    Regions regions = { .count = 0 };
    Area all = { 0, 0, width, height };
    if (distance && paintAroundCanvas(page, scroll, picture)) return;
    if (away >= height * 3 / 4) { paintPage(page, scroll, picture); return; }
    // What comes into sight. What was blurred beside it did not know yet what comes.
    int reach = blurReach(page, scroll, picture, all, 0);
    Area fresh = distance > 0 ? (Area){ 0, height - away - reach, width, height } : (Area){ 0, 0, width, away + reach };
    int hasStrips = distance && away + reach < height && canPaintAhead(page, scroll, picture);
    if (distance) stripsGoUp = distance < 0;
    if (distance && !hasStrips) addRegion(&regions, fresh, picture);
    // The mark of how far it was scrolled.
    Scroller old = scrollerOf(page, before, (double)height / scale);
    if (old.height > 0) addRegion(&regions, (Area){ width - 10 * scale, pixelAt(old.top, scale) - distance, width, pixelAt(old.top + old.height, scale) - distance }, picture);
    // What does not go along: where it is, and where it has been taken to.
    bounds = all;
    for (int index = 0, veil = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        while (veil < page->veilCount && page->veils[veil].first < index) veil++;
        if (veil < page->veilCount && page->veils[veil].first == index && page->veils[veil].opacity <= 0) { index = page->veils[veil].end - 1; continue; }
        if ((!item->isFixed && !item->stick) || item->kind > ItemText || item->style->isHidden || (item->kind == ItemBox && !isDrawn(item->style))) continue;
        double old_ = item->y - scrollFor(item, before) - (scroll - before), now = item->y - scrollFor(item, scroll), more = reachOf(item) + filterReach(item->style->filters[0]), tall = item->kind == ItemText ? 0 : item->height;
        int isStill = fabs(old_ - now) < 0.001;
        if (isStill && (!hasStrips || now - more > (double)fresh.bottom / scale || now + tall + more < (double)fresh.top / scale)) continue;      // but it is not in the strips
        for (int time = isStill; time < 2; time++) {
            double y = time ? now : old_;
            addRegion(&regions, (Area){ pixelAt(item->x - item->lead - more, scale) - 1, pixelAt(y - more, scale) - 1, pixelAt(item->x + item->width + more, scale) + 1, pixelAt(y + tall + more, scale) + 1 }, picture);
        }
    }
    double work = 0;
    for (int index = 0; index < regions.count; index++) { Area more = largerBy(regions.list[index], reach, picture); work += (double)(more.right - more.left) * (more.bottom - more.top); }
    if (work > 0.8 * width * height) { paintPage(page, scroll, picture); return; }
    size_t rowSize = (size_t)width * 4;
    if (distance && cardHost && cardHost->moveRows && cardHost->moveRows(picture->pixels, picture->bytesPerRow, width, height, distance)) {}
    else if (distance >= 0) for (int row = 0; distance && row < height - away; row++) memcpy(rowAt(picture, row), rowAt(picture, row + away), rowSize);
    else for (int row = height - 1; row >= away; row--) memcpy(rowAt(picture, row), rowAt(picture, row - away), rowSize);
    if (hasStrips && !takeAhead(page, scroll, picture, fresh, picture, &regions)) addRegion(&regions, fresh, picture);
    for (int index = 0; index < regions.count; index++) {
        int own = blurReach(page, scroll, picture, regions.list[index], 0);
        if (hasStrips && paintLoose(page, scroll, picture, regions.list[index], own)) continue;
        paintRegions(page, scroll, picture, &(Regions){ .list = { regions.list[index] }, .count = 1 }, own);
    }
}

void letCanvasBeLate(int may) { mayBeLate = may; }

Patch paintPatches(const Page *page, double scroll, const Picture *picture, const Patches *patches) {
    Regions regions = { .count = 0 };
    int scale = picture->scale;
    Patch all = { picture->width, picture->height, 0, 0 };
    beginKeeping();
    for (int index = 0; index < patches->count; index++) {
        const Patch *patch = &patches->list[index];
        addRegion(&regions, (Area){ pixelAt(patch->left, scale) - 2, pixelAt(patch->top, scale) - 2, pixelAt(patch->right, scale) + 2, pixelAt(patch->bottom, scale) + 2 }, picture);
    }
    for (int index = 0; index < regions.count; index++) {
        int reach = blurReach(page, scroll, picture, regions.list[index], 1);
        Regions one = { .list = { largerBy(regions.list[index], reach, picture) }, .count = 1 };
        const Area *area = &one.list[0];
        all = (Patch){ fmin(all.left, area->left), fmin(all.top, area->top), fmax(all.right, area->right), fmax(all.bottom, area->bottom) };
        isAgain = 1;
        paintRegions(page, scroll, picture, &one, reach);
        isAgain = 0;
    }
    return all;
}

// All of the page anew, where a canvas is that a GPU shows: that need not come here for it. 0: it is to be done like any other page.
int paintAroundCanvas(const Page *page, double scroll, const Picture *picture) {
    Area all = { 0, 0, picture->width, picture->height };
    if (!cardHost || !cardHost->aim || blurReach(page, scroll, picture, all, 0)) return 0;
    beginKeeping();
    isAgain = 1;
    behind.isStill = 1;
    int isDone = paintCanvas(page, scroll, picture, all);
    if (!isDone && !behind.isStill) isDone = paintCanvas(page, scroll, picture, all);     // what is behind it is there now
    isAgain = 0;
    return isDone;
}

Scroller scrollerOf(const Page *page, double scroll, double height) {
    Scroller scroller = { 0, 0 };
    if (page->height <= height) return scroller;
    scroller.height = height * height / page->height;
    if (scroller.height < 28) scroller.height = 28;
    scroller.top = (height - scroller.height) * scroll / (page->height - height);
    return scroller;
}

void paintScroller(Scroller scroller, const Picture *picture) {
    int scale = picture->scale;
    if (scroller.height <= 0) return;
    bounds = (Area){ 0, 0, picture->width, picture->height };
    openWindow();
    fillRound(picture, picture->width - 9 * scale, pixelAt(scroller.top + 2, scale), picture->width - 3 * scale, pixelAt(scroller.top + scroller.height - 2, scale), 3 * scale, 0, 0x80404858);
}

void paintChoices(const ChoiceList *list, const Picture *picture) {
    static const FontChoice font = { 14, 400, 0, FAMILY_SYSTEM, 0 }, heading = { 13, 700, 0, FAMILY_SYSTEM, 0 };
    int scale = picture->scale;
    if (!list->rows) return;
    bounds = (Area){ 0, 0, picture->width, picture->height };
    openWindow();
    for (int edge = 5; edge > 0; edge--) fillRound(picture, pixelAt(list->x - edge, scale), pixelAt(list->y - edge + 2, scale), pixelAt(list->x + list->width + edge, scale), pixelAt(list->y + list->height + edge + 2, scale), (6 + edge) * scale, 0, 0x0A000000);
    fillRound(picture, pixelAt(list->x, scale), pixelAt(list->y, scale), pixelAt(list->x + list->width, scale), pixelAt(list->y + list->height, scale), 6 * scale, 0, 0xFFFFFFFF);
    fillRound(picture, pixelAt(list->x, scale), pixelAt(list->y, scale), pixelAt(list->x + list->width, scale), pixelAt(list->y + list->height, scale), 6 * scale, scale, 0xFFA4ACB8);
    window.left = pixelAt(list->x + 2, scale); window.right = pixelAt(list->x + list->width - 2, scale);
    if (window.left < 0) window.left = 0;
    if (window.right > picture->width) window.right = picture->width;
    for (int index = 0; index < list->visible && list->first + index < list->count; index++) {
        const ChoiceRow *row = &list->rows[list->first + index];
        double y = list->y + 4 + index * CHOICE_ROW;
        int isUnder = list->first + index == list->under && row->option, baseline = pixelAt(y + 15.5, scale);
        uint32_t color = !row->option ? 0xFF67758A : isUnder ? 0xFFFFFFFF : isDisabled(row->option->node) ? 0xFF9AA5B5 : 0xFF1B2433;
        if (isUnder) fillArea(picture, 0, pixelAt(y, scale), picture->width, pixelAt(y + CHOICE_ROW, scale), COLOR_CHOSEN);
        if (row->option && row->option->isOn) {
            paintStroke(picture, list->x + 9, y + 11, list->x + 12, y + 14.5, 1.7, color);
            paintStroke(picture, list->x + 12, y + 14.5, list->x + 18, y + 7, 1.7, color);
        }
        paintLetters(picture, row->option ? &font : &heading, 0, row->text, (int)strlen(row->text), list->x + (row->option ? 24 : 9), baseline, color);
    }
    if (list->count > list->visible) { // how far down it is
        double room = list->height - 8, size = room * list->visible / list->count, at = list->y + 4 + room * list->first / list->count;
        fillRound(picture, pixelAt(list->x + list->width - 8, scale), pixelAt(at, scale), pixelAt(list->x + list->width - 4, scale), pixelAt(at + size, scale), 2 * scale, 0, 0x80606878);
    }
}
