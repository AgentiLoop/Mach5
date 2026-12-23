// What the parts of the painter share: Paint.c has text, pictures and the page, Backdrops.c what is
// behind things: backgrounds, gradients, borders, shadows and masks.
#ifndef PAINT_H
#define PAINT_H

#include "Web.h"

typedef struct { int left, top, right, bottom; } Area;          // in pixels
// A rectangle in pixels whose corners may be round: left above, right above, right below, left below.
typedef struct { double left, top, right, bottom, across[4], down[4]; int isRound; } Shape;

extern Area window;         // nothing is drawn outside of this
extern Area bounds;         // and that is never larger than this: the picture, or the part of it that is there

// A pixel in memory is the bytes alpha, red, green, blue on every processor, as everywhere in X51.
static inline uint32_t inMemory(uint32_t color) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(color);
#else
    return color;
#endif
}
static inline uint32_t *rowAt(const Picture *picture, int y) { return (uint32_t *)((char *)picture->pixels + (intptr_t)y * (intptr_t)picture->bytesPerRow); }
static inline uint32_t mix(uint32_t under, uint32_t color, uint32_t strength) { // 0 to 255
    uint32_t kept = 255 - strength, result = 0xFF000000;
    for (int shift = 0; shift < 24; shift += 8) result |= ((color >> shift & 255) * strength + (under >> shift & 255) * kept + 127) / 255 << shift;
    return result;
}
static inline void openWindow(void) { window = bounds; }
int pixelAt(double place, int scale);
double coverOf(const Shape *shape, double x, double y);         // how much of the pixel around that place is inside, 0 to 1
void fillShape(const Picture *picture, const Shape *shape, const Shape *hole, uint32_t color);      // hole: or NULL

// Paint.c:
void drawImage(const Picture *picture, Image *image, int x, int y, int width, int height, const Shape *shape, unsigned repeat, uint32_t tint);
void paintTextsIn(const Node *node, double scroll, const Picture *picture, uint32_t color);        // all in one color

// Backdrops.c:
Shape shapeOf(const Style *style, double x, double y, double width, double height, int scale);     // of the box with borders
Shape insideShape(const Shape *shape, const double edges[4]);
void paintBox(const Item *item, double scroll, const Picture *picture);
void paintBackdrop(const Node *node, double x, double y, double width, double height, double scroll, const Picture *picture);
double shadowReach(const Style *style);
// The part of a picture that is `area`, as a picture of its own in which everything has the same place. pixels NULL: no memory.
Picture partOf(const Picture *picture, Area area);
void freePart(Picture *part, Area area);
int hasCover(const Style *style);                               // it is not seen everywhere
uint8_t *coverFor(const Item *item, double scroll, const Picture *picture, Area area);      // how much is seen of every pixel, to be freed
void filterPart(const Filter *filters, Picture *black, const Picture *white, Area area, int scale);  // the same thing drawn on both; `black` becomes what is seen of it, premultiplied
double filterReach(const Filter *filters);

#endif
