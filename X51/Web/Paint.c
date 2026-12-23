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

#define LARGEST_SHOWN 12000000.0    // pixels of a resized picture that are kept to be drawn again

// The picture in that size; NULL: it is too large to be made. Until another size is asked for.
static const uint32_t *pixelsFor(Image *image, int width, int height) {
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

// The picture at a place in pixels, inside of `area`, and again and again beside itself or below if it repeats.
static void drawImage(const Picture *picture, Image *image, int x, int y, int width, int height, Area area, unsigned repeat, double opacity) {
    int left = area.left > window.left ? area.left : window.left, right = area.right < window.right ? area.right : window.right;
    int top = area.top > window.top ? area.top : window.top, bottom = area.bottom < window.bottom ? area.bottom : window.bottom;
    if (width < 1 || height < 1 || opacity <= 0) return;
    if (!(repeat & 1)) { if (x > left) left = x; if (x + (int64_t)width < right) right = x + width; }
    if (!(repeat & 2)) { if (y > top) top = y; if (y + (int64_t)height < bottom) bottom = y + height; }
    if (left >= right || top >= bottom) return;
    const uint32_t *pixels = pixelsFor(image, width, height);
    const Bitmap *bitmap = &image->bitmap;
    uint32_t strength = opacity >= 1 ? 256 : (uint32_t)(opacity * 256);
    double radius = area.radius, most = (area.right - area.left < area.bottom - area.top ? area.right - area.left : area.bottom - area.top) / 2.0;
    if (radius > most) radius = most;
    for (int row = top; row < bottom; row++) {
        uint32_t *to = rowAt(picture, row);
        int from = (int)((((int64_t)row - y) % height + height) % height), column = (int)((((int64_t)left - x) % width + width) % width);
        const uint32_t *line = pixels ? pixels + (size_t)from * (size_t)width : bitmap->pixels + (size_t)((int64_t)from * bitmap->rows / height) * (size_t)bitmap->columns;
        int isRound = radius >= 1 && (row < area.top + radius || row >= area.bottom - radius);
        for (int place = left; place < right; place++) {
            uint32_t color = pixels ? line[column] : line[(int64_t)column * bitmap->columns / width], part = strength;
            if (++column == width) column = 0;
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
    double width = item->width, height = item->height, own[2] = { image->bitmap.width / item->node->density, image->bitmap.height / item->node->density };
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
    drawImage(picture, image, left, top, pixelAt(x + width, scale) - left, pixelAt(y + height, scale) - top, area, 0, style->opacity);
}

static void paintBackPicture(const Node *node, double x, double y, double width, double height, const Picture *picture) {
    const Backdrop *backdrop = &node->style->backdrop;
    Image *image = node->backdrop;
    if (!image || image->state != ImageHere || !backdrop->picture || width <= 0 || height <= 0) return;
    int scale = picture->scale;
    double own[2] = { image->bitmap.width, image->bitmap.height }, size[2] = { own[0], own[1] }, across = width / own[0], down = height / own[1];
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
    drawImage(picture, image, pixelAt(left, scale), pixelAt(top, scale), pixelAt(size[0], scale), pixelAt(size[1], scale), area, backdrop->repeat, node->style->opacity);
}

#define SHADES 512
// All shades of a gradient whose line is `length` points long, from 0 to `most` of it.
static void findShades(const Gradient *gradient, double length, double opacity, uint32_t shades[SHADES], double *most) {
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
        parts[3] *= opacity >= 1 ? 1 : opacity < 0 ? 0 : opacity;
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
    findShades(gradient, length, node->style->opacity, shades, &most);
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
    paintBackPicture(node, x, y, width, height, picture);
    if (backdrop->gradient && backdrop->isGradientAbove) paintGradient(node, x, y, width, height, picture);
}

static uint32_t edgeColor(const Style *style, int side) { return faded(style->borders[side].hasColor ? style->borders[side].color : style->color, style->opacity); }

static void paintBox(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    int scale = picture->scale, left = pixelAt(item->x, scale), right = pixelAt(item->x + item->width, scale), top = pixelAt(item->y - scroll, scale), bottom = pixelAt(item->y + item->height - scroll, scale);
    double radius = pixelsOf(style->radius, item->width) * scale;
    uint32_t background = faded(style->background, style->opacity);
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

static void paintText(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    uint32_t color = faded(style->color, style->opacity);
    int scale = picture->scale, baseline = pixelAt(item->y - scroll, scale);
    double x = item->x;
    for (const char *text = item->text, *end = text + item->length; text < end;) {
        unsigned character = nextCharacter(&text);
        if (character == '\t') { x += 8 * advanceOf(&style->font, ' '); continue; }
        paintGlyph(glyphFor(&style->font, character, scale), picture, pixelAt(x, scale), baseline, color);
        x += advanceOf(&style->font, character) + style->letterSpacing;
    }
    if (!style->decoration) return;
    int left = pixelAt(item->x - item->lead, scale), right = pixelAt(item->x + item->width, scale), thickness = pixelAt(style->font.size / 14, scale);
    if (thickness < 1) thickness = 1;
    int under = baseline + pixelAt(style->font.size / 8, scale), through = baseline - pixelAt(style->font.size * 0.26, scale), over = baseline - pixelAt(style->font.size * 0.9, scale);
    if (style->decoration & DECORATION_UNDER) fillArea(picture, left, under, right, under + thickness, color);
    if (style->decoration & DECORATION_THROUGH) fillArea(picture, left, through, right, through + thickness, color);
    if (style->decoration & DECORATION_OVER) fillArea(picture, left, over, right, over + thickness, color);
}

static void openWindow(const Picture *picture) { window.left = window.top = 0; window.right = picture->width; window.bottom = picture->height; }

void paintPage(const Page *page, double scroll, const Picture *picture) {
    double height = (double)picture->height / picture->scale;
    int scale = picture->scale;
    openWindow(picture);
    fillArea(picture, 0, 0, picture->width, picture->height, 0xFFFFFFFF);
    fillArea(picture, 0, 0, picture->width, picture->height, page->background);
    if (page->backdrop) paintBackdrop(page->backdrop, 0, -scroll, (double)picture->width / scale, page->height > height ? page->height : height, picture);
    for (int index = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        double reach = item->kind == ItemText ? item->style->font.size * 1.5 : 0, top = item->isFixed ? 0 : scroll;
        if (item->kind > ItemText || item->style->isHidden || item->y - reach > top + height || item->y + (item->kind == ItemText ? reach : item->height) < top) continue;
        openWindow(picture);
        if (item->clip) {
            int left = pixelAt(item->clip->left, scale), right = pixelAt(item->clip->right, scale), upper = pixelAt(item->clip->top - top, scale), lower = pixelAt(item->clip->bottom - top, scale);
            if (left > 0) window.left = left;
            if (upper > 0) window.top = upper;
            if (right < window.right) window.right = right;
            if (lower < window.bottom) window.bottom = lower;
        }
        if (item->kind == ItemText) paintText(item, top, picture); else if (item->kind == ItemImage) paintImage(item, top, picture);
        else if (item->kind == ItemScroller) fillRound(picture, pixelAt(item->x, scale), pixelAt(item->y - top + 2, scale), pixelAt(item->x + item->width, scale), pixelAt(item->y - top + item->height - 2, scale), 2.5 * scale, 0, 0x80606878);
        else paintBox(item, top, picture);
    }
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
