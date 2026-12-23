// Draws the part of a page that is in sight, on the processor.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

// A pixel in memory is the bytes alpha, red, green, blue on every processor, as everywhere in X51.
static inline uint32_t inMemory(uint32_t color) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(color);
#else
    return color;
#endif
}

// Nothing is drawn outside of this, in pixels.
static struct { int left, top, right, bottom; } window;

static uint32_t *rowAt(const Picture *picture, int y) { return (uint32_t *)((char *)picture->pixels + (uint32_t)y * picture->bytesPerRow); }

static uint32_t mix(uint32_t under, uint32_t color, uint32_t strength) { // 0 to 255
    uint32_t kept = 255 - strength, result = 0xFF000000;
    for (int shift = 0; shift < 24; shift += 8) result |= ((color >> shift & 255) * strength + (under >> shift & 255) * kept + 127) / 255 << shift;
    return result;
}

static uint32_t faded(uint32_t color, double opacity) { return opacity >= 1 ? color : (color & 0xFFFFFF) | (uint32_t)((color >> 24) * (opacity < 0 ? 0 : opacity)) << 24; }

// Places are in pixels of the picture and may be outside it.
static void fillArea(const Picture *picture, int left, int top, int right, int bottom, uint32_t color) {
    uint32_t alpha = color >> 24, solid = inMemory(color);
    if (left < window.left) left = window.left;
    if (top < window.top) top = window.top;
    if (right > window.right) right = window.right;
    if (bottom > window.bottom) bottom = window.bottom;
    if (!alpha) return;
    for (int y = top; y < bottom; y++) {
        uint32_t *row = rowAt(picture, y);
        if (alpha == 255) for (int x = left; x < right; x++) row[x] = solid;
        else for (int x = left; x < right; x++) row[x] = inMemory(mix(inMemory(row[x]), color, alpha));
    }
}

static void openWindow(const Picture *picture) { window.left = window.top = 0; window.right = picture->width; window.bottom = picture->height; }

// How much of a pixel is inside a rounded rectangle, 0 to 1.
static double insideOf(double x, double y, double left, double top, double right, double bottom, double radius) {
    double nearX = x < left + radius ? left + radius : x > right - radius ? right - radius : x, nearY = y < top + radius ? top + radius : y > bottom - radius ? bottom - radius : y;
    double dx = x - nearX, dy = y - nearY;
    if (dx == 0 || dy == 0) return x > left && x < right && y > top && y < bottom;
    double inside = radius + 0.5 - sqrt(dx * dx + dy * dy);
    return inside < 0 ? 0 : inside > 1 ? 1 : inside;
}

// A rounded rectangle, or, with `width`, only its border.
static void fillRound(const Picture *picture, int left, int top, int right, int bottom, double radius, double width, uint32_t color) {
    double most = (right - left < bottom - top ? right - left : bottom - top) / 2.0;
    if (radius > most) radius = most;
    for (int y = top < window.top ? window.top : top; y < bottom && y < window.bottom; y++) {
        uint32_t *row = rowAt(picture, y);
        for (int x = left < window.left ? window.left : left; x < right && x < window.right; x++) {
            double covered = insideOf(x + 0.5, y + 0.5, left, top, right, bottom, radius);
            if (width > 0) covered -= insideOf(x + 0.5, y + 0.5, left + width, top + width, right - width, bottom - width, radius > width ? radius - width : 0);
            uint32_t strength = (uint32_t)(covered * (color >> 24));
            if (covered > 0 && strength) row[x] = inMemory(mix(inMemory(row[x]), color, strength));
        }
    }
}

static int pixelAt(double place, int scale) {
    place = floor(place * scale + 0.5);
    return place > 1e8 ? 100000000 : place < -1e8 ? -100000000 : (int)place;
}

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
    if (width == image->bitmap.columns && height == image->bitmap.rows) return image->bitmap.pixels;
    if (image->shown && image->shownWidth == width && image->shownHeight == height) return image->shown;
    if ((double)width * height > LARGEST_SHOWN) return NULL;
    free(image->shown);
    image->shown = resizedPixels(&image->bitmap, width, height);
    image->shownWidth = width;
    image->shownHeight = height;
    return image->shown;
}

typedef struct { int left, top, right, bottom; double radius; } Area;      // in pixels

// With a `tint` it is only where that color is to be seen, and how much of it.
// The picture at a place in pixels, inside of `area`, and again and again beside itself or below if it repeats.
static void drawImage(const Picture *picture, Image *image, int x, int y, int width, int height, Area area, unsigned repeat, uint32_t tint) {
    int left = area.left > window.left ? area.left : window.left, right = area.right < window.right ? area.right : window.right;
    int top = area.top > window.top ? area.top : window.top, bottom = area.bottom < window.bottom ? area.bottom : window.bottom;
    if (width < 1 || height < 1) return;
    if (!(repeat & 1)) { if (x > left) left = x; if (x + (int64_t)width < right) right = x + width; }
    if (!(repeat & 2)) { if (y > top) top = y; if (y + (int64_t)height < bottom) bottom = y + height; }
    if (left >= right || top >= bottom) return;
    const uint32_t *pixels = pixelsFor(image, width, height, picture->scale);
    const Bitmap *bitmap = &image->bitmap;
    if (!pixels && !bitmap->pixels) return;
    double radius = area.radius, most = (area.right - area.left < area.bottom - area.top ? area.right - area.left : area.bottom - area.top) / 2.0;
    if (radius > most) radius = most;
    for (int row = top; row < bottom; row++) {
        uint32_t *to = rowAt(picture, row);
        int from = (int)((((int64_t)row - y) % height + height) % height), column = (int)((((int64_t)left - x) % width + width) % width);
        const uint32_t *line = pixels ? pixels + (size_t)from * (size_t)width : bitmap->pixels + (size_t)((int64_t)from * bitmap->rows / height) * (size_t)bitmap->columns;
        int isRound = radius >= 1 && (row < area.top + radius || row >= area.bottom - radius);
        for (int place = left; place < right; place++) {
            uint32_t color = pixels ? line[column] : line[(int64_t)column * bitmap->columns / width], part = 256;
            if (++column == width) column = 0;
            if (tint) {
                uint32_t seen = (color >> 24) * (tint >> 24) * part / (255 * 256);
                if (seen) to[place] = inMemory(mix(inMemory(to[place]), tint, seen));
                continue;
            }
            if (isRound && (place < area.left + radius || place >= area.right - radius)) part = (uint32_t)(part * insideOf(place + 0.5, row + 0.5, area.left, area.top, area.right, area.bottom, radius));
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

static void paintImage(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    Image *image = item->node->image;
    if (!image || image->state != ImageHere || item->width <= 0 || item->height <= 0) return;
    int scale = picture->scale;
    double width = item->width, height = item->height, own[2];
    sizeOfImage(image, item->node->density, &own[0], &own[1]);
    if (style->objectFit != FitFill) {
        double across = width / own[0], down = height / own[1], size = style->objectFit == FitAround ? (across > down ? across : down) : style->objectFit == FitAsIs ? 1 : across < down ? across : down;
        if (style->objectFit == FitSmaller && size > 1) size = 1;
        width = own[0] * size;
        height = own[1] * size;
    }
    double x = item->x + pixelsOf(style->objectPlace[0], item->width - width), y = item->y - scroll + pixelsOf(style->objectPlace[1], item->height - height);
    // The border goes round the picture, so its corners are a little less round.
    double radius = pixelsOf(style->radius, item->width) - (style->borders[SideLeft].isShown ? style->borders[SideLeft].width : 0);
    Area area = { pixelAt(item->x, scale), pixelAt(item->y - scroll, scale), pixelAt(item->x + item->width, scale), pixelAt(item->y - scroll + item->height, scale), radius * scale };
    int left = pixelAt(x, scale), top = pixelAt(y, scale);
    drawImage(picture, image, left, top, pixelAt(x + width, scale) - left, pixelAt(y + height, scale) - top, area, 0, 0);
}

// What is behind an element, or with a `tint` its mask.
static void paintBackPicture(const Node *node, const Backdrop *backdrop, Image *image, double x, double y, double width, double height, uint32_t tint, const Picture *picture) {
    if (!image || image->state != ImageHere || !backdrop->picture || width <= 0 || height <= 0) return;
    int scale = picture->scale;
    double own[2], size[2], across, down;
    const Drawing *drawing = image->drawing;
    sizeOfImage(image, 1, &own[0], &own[1]);
    if (own[0] <= 0 || own[1] <= 0) return;
    if (drawing && drawing->width < 0 && drawing->height < 0 && backdrop->fit == FitOwnSize && backdrop->size[0].isAuto && backdrop->size[1].isAuto) { // without a size of its own it takes all the room
        double by = drawing->ratio > 0 ? fmin(width / own[0], height / own[1]) : 0;
        own[0] = by > 0 ? own[0] * by : width;
        own[1] = by > 0 ? own[1] * by : height;
    } else if (drawing && drawing->ratio <= 0 && backdrop->fit != FitOwnSize) { own[0] = width; own[1] = height; }
    size[0] = own[0]; size[1] = own[1];
    across = width / own[0]; down = height / own[1];
    if (backdrop->fit != FitOwnSize) {
        double by = (backdrop->fit == FitCover) == (across > down) ? across : down;
        size[0] = own[0] * by;
        size[1] = own[1] * by;
    } else {
        int isWide = !backdrop->size[0].isAuto, isHigh = !backdrop->size[1].isAuto;
        if (isWide) size[0] = pixelsOf(backdrop->size[0], width);
        if (isHigh) size[1] = pixelsOf(backdrop->size[1], height);
        if (isWide && !isHigh) size[1] = size[0] * own[1] / own[0];
        if (isHigh && !isWide) size[0] = size[1] * own[0] / own[1];
    }
    double left = x + pixelsOf(backdrop->place[0], width - size[0]), top = y + pixelsOf(backdrop->place[1], height - size[1]);
    Area area = { pixelAt(x, scale), pixelAt(y, scale), pixelAt(x + width, scale), pixelAt(y + height, scale), pixelsOf(node->style->radius, width) * scale };
    drawImage(picture, image, pixelAt(left, scale), pixelAt(top, scale), pixelAt(size[0], scale), pixelAt(size[1], scale), area, backdrop->repeat, tint);
}

#define SHADES 512
// All shades of a gradient whose line is `length` points long, from 0 to `most` of it.
static void findShades(const Gradient *gradient, double length, uint32_t shades[SHADES], double *most) {
    double places[STOP_LIMIT];
    int count = gradient->count;
    for (int index = 0; index < count; index++) {
        const Length *place = &gradient->stops[index].place;
        places[index] = place->isAuto ? -1e9 : length > 0 ? place->pixels / length + place->percent / 100 : 0;
    }
    if (places[0] < -1e8) places[0] = 0;
    if (places[count - 1] < -1e8) places[count - 1] = count > 1 ? 1 : 0;
    double before = places[0];
    for (int index = 1; index < count; index++) {
        if (places[index] < -1e8) { // evenly up to the next that has one
            int next = index;
            while (places[next] < -1e8) next++;
            places[index] = before + (places[next] - before) / (next - index + 1);
        }
        if (places[index] < before) places[index] = before;
        before = places[index];
    }
    *most = gradient->isRepeated && before > 0 ? before : 1;
    for (int shade = 0, stop = 0; shade < SHADES; shade++) {
        double at = *most * shade / (SHADES - 1), parts[4];
        while (stop < count && places[stop] < at) stop++;
        int right = stop < count ? stop : count - 1, left = stop > 0 && stop < count ? stop - 1 : right;
        double part = places[right] > places[left] ? (at - places[left]) / (places[right] - places[left]) : 0;
        uint32_t from = gradient->stops[left].color, to = gradient->stops[right].color, result = 0;
        double fromAlpha = (from >> 24) * (1 - part), toAlpha = (to >> 24) * part;
        parts[3] = fromAlpha + toAlpha;     // the colors count as much as they are seen
        for (int index = 0; index < 3; index++) parts[index] = parts[3] > 0 ? ((from >> index * 8 & 255) * fromAlpha + (to >> index * 8 & 255) * toAlpha) / parts[3] : 0;
        for (int index = 0; index < 4; index++) result |= (uint32_t)(parts[index] + 0.5) << index * 8;
        shades[shade] = result;
    }
}

static void paintGradient(const Node *node, double x, double y, double width, double height, const Picture *picture) {
    const Gradient *gradient = node->style->backdrop.gradient;
    int scale = picture->scale, left = pixelAt(x, scale), top = pixelAt(y, scale), right = pixelAt(x + width, scale), bottom = pixelAt(y + height, scale);
    uint32_t shades[SHADES];
    double acrossX = 0, acrossY = 0, start = 0, length, most, radius = pixelsOf(node->style->radius, width) * scale, largest = (right - left < bottom - top ? right - left : bottom - top) / 2.0;
    double centerX = x + pixelsOf(gradient->center[0], width), centerY = y + pixelsOf(gradient->center[1], height), reachX = 1, reachY = 1;
    if (width <= 0 || height <= 0) return;
    if (gradient->isRound) { // an ellipse through the farthest corner
        reachX = (centerX - x > x + width - centerX ? centerX - x : x + width - centerX) * 1.41421356;
        reachY = (centerY - y > y + height - centerY ? centerY - y : y + height - centerY) * 1.41421356;
        if (reachX < 0.5) reachX = 0.5;
        if (reachY < 0.5) reachY = 0.5;
        length = reachX;
    } else {
        double angle = gradient->angle * M_PI / 180;
        if (gradient->angle < 0) { // the line through the other two corners has one color
            angle = atan2(height, width);
            angle = gradient->angle == -1 ? angle : gradient->angle == -2 ? M_PI - angle : gradient->angle == -3 ? M_PI + angle : 2 * M_PI - angle;
        }
        length = fabs(width * sin(angle)) + fabs(height * cos(angle));
        acrossX = sin(angle) / length;
        acrossY = -cos(angle) / length;
        start = 0.5 - (x + width / 2) * acrossX - (y + height / 2) * acrossY;
    }
    findShades(gradient, length, shades, &most);
    if (radius > largest) radius = largest;
    for (int row = top > window.top ? top : window.top; row < bottom && row < window.bottom; row++) {
        uint32_t *to = rowAt(picture, row);
        double pointY = (row + 0.5) / scale;
        int isRound = radius >= 1 && (row < top + radius || row >= bottom - radius);
        for (int place = left > window.left ? left : window.left; place < right && place < window.right; place++) {
            double pointX = (place + 0.5) / scale, at;
            if (gradient->isRound) { double dx = (pointX - centerX) / reachX, dy = (pointY - centerY) / reachY; at = sqrt(dx * dx + dy * dy); } else at = start + pointX * acrossX + pointY * acrossY;
            at /= most;
            if (gradient->isRepeated) at -= floor(at);
            uint32_t color = shades[at <= 0 ? 0 : at >= 1 ? SHADES - 1 : (int)(at * (SHADES - 1) + 0.5)], strength = color >> 24;
            if (isRound && (place < left + radius || place >= right - radius)) strength = (uint32_t)(strength * insideOf(place + 0.5, row + 0.5, left, top, right, bottom, radius));
            if (strength) to[place] = inMemory(mix(inMemory(to[place]), color, strength));
        }
    }
}

// Behind an element, or all of a page. The room is in points, of the part that is drawn.
static void paintBackdrop(const Node *node, double x, double y, double width, double height, const Picture *picture) {
    const Backdrop *backdrop = &node->style->backdrop;
    if (backdrop->gradient && !backdrop->isGradientAbove) paintGradient(node, x, y, width, height, picture);
    paintBackPicture(node, backdrop, node->backdrop, x, y, width, height, 0, picture);
    if (backdrop->gradient && backdrop->isGradientAbove) paintGradient(node, x, y, width, height, picture);
}

static uint32_t edgeColor(const Style *style, int side) { return style->borders[side].hasColor ? style->borders[side].color : style->color; }

static void paintBox(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    int scale = picture->scale, left = pixelAt(item->x, scale), right = pixelAt(item->x + item->width, scale), top = pixelAt(item->y - scroll, scale), bottom = pixelAt(item->y + item->height - scroll, scale);
    double radius = pixelsOf(style->radius, item->width) * scale;
    uint32_t background = style->background;
    if (item->node->mask) { // only as much of its color is seen as the mask lets through; icons are often made so
        if (background >> 24) paintBackPicture(item->node, style->mask, item->node->mask, item->x, item->y - scroll, item->width, item->height, background, picture);
        return;
    }
    int widths[4], areAlike = 1;
    for (int side = 0; side < 4; side++) {
        const Edge *edge = &style->borders[side];
        widths[side] = edge->isShown && !(side == SideLeft && item->isCutLeft) && !(side == SideRight && item->isCutRight) ? pixelAt(edge->width, scale) : 0;
        if (edge->isShown && edge->width > 0 && !widths[side] && !item->isCutLeft && !item->isCutRight) widths[side] = 1;
        if (widths[side] != widths[0] || edgeColor(style, side) != edgeColor(style, 0)) areAlike = 0;
    }
    if (radius >= 1 && right - left < 4096 && bottom - top < 65536) {
        if (background >> 24) fillRound(picture, left, top, right, bottom, radius, 0, background);
        paintBackdrop(item->node, item->x, item->y - scroll, item->width, item->height, picture);
        if (areAlike) { if (widths[0]) fillRound(picture, left, top, right, bottom, radius, widths[0], edgeColor(style, 0)); return; }
    } else {
        fillArea(picture, left, top, right, bottom, background);
        paintBackdrop(item->node, item->x, item->y - scroll, item->width, item->height, picture);
    }
    if (widths[SideTop]) fillArea(picture, left, top, right, top + widths[SideTop], edgeColor(style, SideTop));
    if (widths[SideBottom]) fillArea(picture, left, bottom - widths[SideBottom], right, bottom, edgeColor(style, SideBottom));
    if (widths[SideLeft]) fillArea(picture, left, top + widths[SideTop], left + widths[SideLeft], bottom - widths[SideBottom], edgeColor(style, SideLeft));
    if (widths[SideRight]) fillArea(picture, right - widths[SideRight], top + widths[SideTop], right, bottom - widths[SideBottom], edgeColor(style, SideRight));
}

static void paintGlyph(const Glyph *glyph, const Picture *picture, int x, int y, uint32_t color) {
    uint32_t alpha = color >> 24;
    x += glyph->left; y += glyph->top;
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

static double paintLetters(const Picture *picture, const FontChoice *font, double spacing, const char *text, int length, double x, int baseline, uint32_t color) {
    for (const char *end = text + length; text < end;) {
        unsigned character = nextCharacter(&text);
        if (character != '\t') paintGlyph(glyphFor(font, character, picture->scale), picture, pixelAt(x, picture->scale), baseline, color);
        x += character == '\t' ? 8 * advanceOf(font, ' ') : advanceOf(font, character) + spacing;
    }
    return x;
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
                if (character != '\t') paintGlyph(glyphFor(&style->font, character, scale), picture, pixelAt(letter, scale), pixelAt(at + up, scale), color);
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

static const Page *paintedPage;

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
        double shift = item->isFixed ? 0 : scroll;
        if (item->x < left) left = item->x;
        if (item->x + item->width > right) right = item->x + item->width;
        if (upper - shift < top) top = upper - shift;
        if (lower - shift > bottom) bottom = lower - shift;
    }
    if (box) { left = box->x; right = box->x + box->width; top = box->y - (box->isFixed ? 0 : scroll); bottom = top + box->height; }
    if (right <= left || bottom <= top) return;
    double radius = box ? pixelsOf(box->style->radius, box->width) + 2 : 4;
    openWindow(picture);
    fillRound(picture, pixelAt(left - 2, scale), pixelAt(top - 2, scale), pixelAt(right + 2, scale), pixelAt(bottom + 2, scale), radius * scale, 2 * scale, COLOR_CHOSEN);
}

static void paintText(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    uint32_t color = style->color;
    int scale = picture->scale, baseline = pixelAt(item->y - scroll, scale);
    if (paintedPage->isSelected && item->number >= 0) paintSelection(item, baseline, picture);
    paintLetters(picture, &style->font, style->letterSpacing, item->text, item->length, item->x, baseline, color);
    if (!style->decoration) return;
    int left = pixelAt(item->x - item->lead, scale), right = pixelAt(item->x + item->width, scale), thickness = pixelAt(style->font.size / 14, scale);
    if (thickness < 1) thickness = 1;
    int under = baseline + pixelAt(style->font.size / 8, scale), through = baseline - pixelAt(style->font.size * 0.26, scale), over = baseline - pixelAt(style->font.size * 0.9, scale);
    if (style->decoration & DECORATION_UNDER) fillArea(picture, left, under, right, under + thickness, color);
    if (style->decoration & DECORATION_THROUGH) fillArea(picture, left, through, right, through + thickness, color);
    if (style->decoration & DECORATION_OVER) fillArea(picture, left, over, right, over + thickness, color);
}

static double reachOf(const Item *item) { return item->kind == ItemText ? item->style->font.size * 1.5 : 0; }      // how far from its line a text can be seen

static int isSeen(const Item *item, double scroll, const Picture *picture) {
    double reach = reachOf(item), top = item->isFixed ? 0 : scroll, height = (double)picture->height / picture->scale;
    return item->kind <= ItemText && !item->style->isHidden && item->y - reach <= top + height && item->y + (item->kind == ItemText ? reach : item->height) >= top;
}

static void paintItem(const Page *page, const Item *item, double scroll, const Picture *picture) {
    double top = item->isFixed ? 0 : scroll;
    int scale = picture->scale;
    openWindow(picture);
    if (item->clip) {
        int left = pixelAt(item->clip->left, scale), right = pixelAt(item->clip->right, scale), upper = pixelAt(item->clip->top - top, scale), lower = pixelAt(item->clip->bottom - top, scale);
        if (left > 0) window.left = left;
        if (upper > 0) window.top = upper;
        if (right < window.right) window.right = right;
        if (lower < window.bottom) window.bottom = lower;
    }
    if (item->kind == ItemText) paintText(item, top, picture); else if (item->kind == ItemImage) paintImage(item, top, picture);
    else if (item->kind == ItemField) paintField(item, top, picture, item->node == page->focus);
    else if (item->kind == ItemScroller) fillRound(picture, pixelAt(item->x, scale), pixelAt(item->y - top + 2, scale), pixelAt(item->x + item->width, scale), pixelAt(item->y - top + item->height - 2, scale), 2.5 * scale, 0, 0x80606878);
    else paintBox(item, top, picture);
}

// The part of the picture some items are in; 0: they are not in it.
static int findArea(const Page *page, int first, int end, double scroll, const Picture *picture, Area *area) {
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
    for (int index = first; index < end; index++) {
        const Item *item = &page->items[index];
        if (!isSeen(item, scroll, picture)) continue;
        double reach = reachOf(item), y = item->y - (item->isFixed ? 0 : scroll);
        left = fmin(left, item->x - item->lead - reach);
        right = fmax(right, item->x + item->width + reach);
        top = fmin(top, y - reach);
        bottom = fmax(bottom, y + (item->kind == ItemText ? reach : item->height));
    }
    int scale = picture->scale;
    area->left = pixelAt(left, scale) - 1; area->right = pixelAt(right, scale) + 1;
    area->top = pixelAt(top, scale) - 1; area->bottom = pixelAt(bottom, scale) + 1;
    if (area->left < 0) area->left = 0;
    if (area->top < 0) area->top = 0;
    if (area->right > picture->width) area->right = picture->width;
    if (area->bottom > picture->height) area->bottom = picture->height;
    return area->left < area->right && area->top < area->bottom;
}

#define VEILS_WITHIN 8      // each other; those further in are not seen through

// What is behind a veil is kept while the items are painted over it, and then put back as far as it is
// seen through them. `veil` is the first that can begin here; gives the first that begins later.
static int paintItems(const Page *page, int first, int end, int veil, int depth, double scroll, const Picture *picture) {
    for (int index = first; index < end; index++) {
        if (veil == page->veilCount || page->veils[veil].first != index) {
            if (isSeen(&page->items[index], scroll, picture)) paintItem(page, &page->items[index], scroll, picture);
            continue;
        }
        const Veil *one = &page->veils[veil++];
        uint32_t strength = (uint32_t)(one->opacity * 255 + 0.5);
        Area area;
        index = one->end - 1;
        if (!strength || !findArea(page, one->first, one->end, scroll, picture, &area)) {
            while (veil < page->veilCount && page->veils[veil].first < one->end) veil++;
            continue;
        }
        int width = area.right - area.left;
        size_t rowSize = (size_t)width * 4;
        uint32_t *behind = depth < VEILS_WITHIN ? malloc(rowSize * (size_t)(area.bottom - area.top)) : NULL;
        if (behind) for (int y = area.top; y < area.bottom; y++) memcpy(behind + (size_t)(y - area.top) * (size_t)width, rowAt(picture, y) + area.left, rowSize);
        veil = paintItems(page, one->first, one->end, veil, depth + 1, scroll, picture);
        if (behind) for (int y = area.top; y < area.bottom; y++) {
            uint32_t *row = rowAt(picture, y) + area.left;
            const uint32_t *old = behind + (size_t)(y - area.top) * (size_t)width;
            for (int x = 0; x < width; x++) if (row[x] != old[x]) row[x] = inMemory(mix(inMemory(old[x]), inMemory(row[x]), strength));
        }
        free(behind);
    }
    return veil;
}

void paintPage(const Page *page, double scroll, const Picture *picture) {
    double height = (double)picture->height / picture->scale;
    int scale = picture->scale;
    paintedPage = page;
    openWindow(picture);
    fillArea(picture, 0, 0, picture->width, picture->height, 0xFFFFFFFF);
    fillArea(picture, 0, 0, picture->width, picture->height, page->background);
    if (page->backdrop) paintBackdrop(page->backdrop, 0, -scroll, (double)picture->width / scale, page->height > height ? page->height : height, picture);
    paintItems(page, 0, page->count, 0, 0, scroll, picture);
    if (page->focus && page->hasRing) paintRing(page, scroll, picture);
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
    openWindow(picture);
    fillRound(picture, picture->width - 9 * scale, pixelAt(scroller.top + 2, scale), picture->width - 3 * scale, pixelAt(scroller.top + scroller.height - 2, scale), 3 * scale, 0, 0x80404858);
}

void paintChoices(const ChoiceList *list, const Picture *picture) {
    static const FontChoice font = { 14, 0, 0, 0 }, heading = { 13, 1, 0, 0 };
    int scale = picture->scale;
    if (!list->rows) return;
    openWindow(picture);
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
