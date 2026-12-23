// Draws the part of a page that is in sight, on the processor.
#include <math.h>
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
        if (areAlike) { if (widths[0]) fillRound(picture, left, top, right, bottom, radius, widths[0], edgeColor(style, 0)); return; }
    } else fillArea(picture, left, top, right, bottom, background);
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
        if (item->kind == ItemText) paintText(item, top, picture); else paintBox(item, top, picture);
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
