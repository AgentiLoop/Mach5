// What the parts of the painter share: Paint.c has text, pictures and the page, Backdrops.c what is
// behind things: backgrounds, gradients, borders, shadows and masks.
#ifndef PAINT_H
#define PAINT_H

#include "Web.h"
#include "Together.h"
#include "CardHost.h"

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
    // Red and blue at once, each in half of a number; (n + 1 + n / 256) / 256 is n / 255 for all there can be.
    uint32_t kept = 255 - strength, outer = (color & 0xFF00FF) * strength + (under & 0xFF00FF) * kept + 0x7F007F, middle = (color >> 8 & 255) * strength + (under >> 8 & 255) * kept + 127;
    return 0xFF000000 | ((outer + 0x10001 + (outer >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF) | ((middle + 1 + (middle >> 8)) & 0xFF00);
}
static inline void openWindow(void) { window = bounds; }
int pixelAt(double place, int scale);
void straightPart(const Shape *shape, double y, double *from, double *to);      // the places in a row where it may be less than whole: before the first, and from the second on
double coverOf(const Shape *shape, double x, double y);         // how much of the pixel around that place is inside, 0 to 1
void fillPart(const Picture *part, Area area, uint32_t color);      // all of the area, wherever the window is; the color without alpha
void copyArea(const Picture *to, const Picture *from, Area area);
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
extern const Node *withoutShadow;                               // its shadow is not drawn with it, but by the next; or NULL
// Something's shadow, seen as `look` says: from the picture to where its shape is, in pixels too. Nothing is drawn where the shape is.
void paintOtherShadow(const Style *style, const Shape *shape, const Flat *look, Area area, uint32_t strength, const Picture *picture);
typedef struct { Picture picture; Area area; int step; Shape shape; } OtherShadow;     // coarse: a pixel of it is `step` large; the shape in which it is not drawn
int makeOtherShadow(const Style *style, const Shape *shape, const Flat *look, Area area, const Picture *picture, OtherShadow *shadow);      // 0: there is none. The picture is to be freed
// The part of a picture that is `area`, as a picture of its own in which everything has the same place. pixels NULL: no memory.
Picture partOf(const Picture *picture, Area area);
void freePart(Picture *part, Area area);
int hasCover(const Style *style);                               // it is not seen everywhere
uint8_t *coverFor(const Item *item, double scroll, const Picture *picture, Area area);      // how much is seen of every pixel, to be freed
const uint8_t *softText(const uint8_t *letters, int width, int height, double softness);
void filterPart(const Filter *filters, Picture *black, const Picture *white, Area area, int scale);  // the same thing drawn on both; `black` becomes what is seen of it, premultiplied
double filterReach(const Filter *filters);

// Kept.c:
typedef struct Kept {
    const Node *node;
    Picture picture;                // pixels NULL: there is nothing now
    Area area;                      // what of it has anything in it, in pixels of the window when it was drawn,
    Area drawn;                     // and what was drawn: around that there is nothing
    int isAll;                      // that is all of it
    double x, y, down;              // where its first item was then, and how far the page was scrolled for it
    int uses, lost, waited;
    unsigned lastUse;
    CardPicture card;
    struct Kept *next;
} Kept;
void beginKeeping(void);                                        // for every picture
Kept *keptOf(const Node *node);                                 // NULL: it is not worth it
int makeRoomToKeep(Kept *kept, Area area);                      // 0: there is none
void keep(Kept *kept, Picture picture, Area area, int isAll);   // a part of a picture, which belongs to it from now on
const Kept *keptNow(const Node *node);                          // NULL: there is no picture of it
// look: from the picture to where that is drawn straight; right, down: how far that is from where it was when it was kept.
int isStraight(const Flat *look);                               // it is only moved; then by whole pixels, to be as sharp as it is
// The same for a shadow, of which each pixel is `step` large, but not where the shape is.
void showShadow(const Picture *shadow, Area from, int step, const Shape *shape, const Flat *look, Area area, uint32_t strength, const Picture *picture);
void putRow(uint32_t *to, const uint32_t *from, int count, uint32_t strength);      // pixels beside each other, weakened by alpha, over what is there
void showKept(const Kept *kept, const Flat *look, int right, int down, Area area, uint32_t strength, const Picture *picture);

// GlCard.c: the last step for what moves, done by Facet, in a window itself if that is where the picture is. The areas are of the window; looks go
// from its pixels to where the thing, and the shape of its shadow, are if they are straight. 0: it has to be done here.
typedef struct { const CardPicture *kept; Area area, seen; Flat look; uint32_t strength; } Layer;      // area: where that would be if it were straight
#define LAYERS_MOST 8                                           // FACET_LAYERS
typedef struct { const CardPicture *ground; Area groundArea, area, shadowSeen; Flat shadowLook; const OtherShadow *shadow; Layer list[LAYERS_MOST]; int count; } Layers;    // the shadow is the first one's
int showLayersOnCard(const Layers *layers, const Picture *picture);
// GlCard.c: a canvas with what is behind it, as Facet puts them together: the straight parts in the window itself, and one
// aside, on which something else is still to be drawn. All in pixels of the window; width and height: of all of the canvas.
int needsNoGround(const Image *image, int width, int height);     // whether Facet can show it in that size with one color behind it
int isSeenThrough(const Image *image);
int isInSpace(const Image *image);        // a canvas that is drawn on in space
typedef struct { const Image *image; const CardPicture *ground;     /* NULL: needsNoGround, it is all there is, and behind it is only groundColor */ Area groundArea, clip; int left, top, width, height; const uint32_t *over; int overRow; uint32_t groundColor; } CanvasPlace;    // over: what is above all of the result, or NULL

// Over.c:
#define OVER_PARTS 32
#define OVER_BAND 8
typedef struct { uint32_t *pixels; int width, height, scale; double scroll; const Node *node; const Document *document; int isAll, count; Area list[OVER_PARTS]; const Node *canvases[4]; int canvasCount; struct { int left, right; } unsent[1024]; uint8_t cells[OVER_CELLS][OVER_CELLS]; } Over;    // node: the canvas; list: what of it is old, or isAll; canvases: those above it that were drawn on; unsent: what the GPU has not been given, of OVER_BAND rows each; cells: CardHost.h
extern Over over;
int canShowCanvas(const Image *image);
int showCanvasOnCard(const CanvasPlace *canvas, const Area *straight, int count, Area aside, const Picture *picture, const Picture *part);     // 0: it has to be done here

#endif
