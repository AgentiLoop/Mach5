// Drawing with Prism: surfaces, shapes, pictures and text.
//
// Commands gather in a list and are drawn by finishDrawing, which must come before anyone
// else looks at the surface. Colours are 0xAARRGGBB, premultiplied by alpha.
//
// Everything is measured in points. A surface has `scale` pixels to a point each way; only
// memory, share and bytesPerRow are about pixels.
#ifndef DRAWING_H
#define DRAWING_H

#include <stdint.h>
#include "X51.h"

typedef struct { int x, y, width, height; } Rectangle;
typedef struct Surface {
    uint32_t share, bytesPerRow;
    int width, height, scale;
    void *memory;
    const struct Surface *fine;     // the same picture at scale 2, for surfaces of that scale; or NULL
} Surface;

// Of the display, and of new surfaces: 1 or 2.
extern int displayScale;
// Finds that out; the size it answers with is in points.
struct X51DisplayInformation readDisplay(void);

// memory is NULL when there is no room.
Surface createSurface(int width, int height, int pixelBytes);
Surface createSurfaceAt(int width, int height, int pixelBytes, int scale);
Surface mapSurface(uint32_t share, int width, int height, int scale);   // another program's
void releaseSurface(Surface *surface);

int isEmpty(Rectangle rectangle);
Rectangle intersection(Rectangle left, Rectangle right);
Rectangle unionOf(Rectangle left, Rectangle right);         // an empty one adds nothing

void setClip(Rectangle clip);       // for the commands that follow
void clearClip(void);
struct X51DrawCommand *addCommand(enum X51DrawOperation operation, const Surface *target, int x, int y, int width, int height);
struct X51DrawCommand *fill(const Surface *target, int x, int y, int width, int height, uint32_t color);
struct X51DrawCommand *drawGradient(const Surface *target, int x, int y, int width, int height, uint32_t top, uint32_t bottom);
struct X51DrawCommand *placeSurface(enum X51DrawOperation operation, const Surface *source, const Surface *target, int x, int y);
// 0, or a negated X51Error; then nothing of the list was drawn.
int finishDrawing(void);

// A line drawn by the processor, with round ends and smooth edges.
void drawLine(const Surface *target, double fromX, double fromY, double toX, double toY, double width, uint32_t color);
// The same for a part of a circle, clockwise from one angle to a larger one, at most a whole turn
// on. Angles are in radians from the right, 0 to 2 pi for the first.
void drawArc(const Surface *target, double centerX, double centerY, double radius, double fromAngle, double toAngle, double width, uint32_t color);

typedef struct {
    int cellWidth, cellHeight, firstCharacter, characterCount;
    Surface glyphs;
    uint8_t inkStart[128], inkWidth[128], advance[128];
} Font;

int loadFont(Font *font, const char *path);
// In a cell of the font's own size, as a terminal shows it.
void drawCell(const Font *font, const Surface *target, int x, int y, unsigned character, uint32_t color);
// The same for much that is not in the typeface: boxes, blocks, signs, letters with accents
// (Symbols.c). `paper` is what is under it. 0: nothing was drawn, it does not know the letter.
int drawSymbol(const Font *font, const Surface *target, int x, int y, uint32_t letter, uint32_t ink, uint32_t paper);
// Each letter as wide as it is; the width used.
int drawText(const Font *font, const Surface *target, int x, int y, const char *text, uint32_t color);
int textWidth(const Font *font, const char *text);
// The text itself if it is no wider than that, or as much of it as fits with "..." after it,
// which is there until the next call.
const char *fittedText(const Font *font, const char *text, int width);

// An icon from /System/Icons (X51/Tools/buildicons.c); the plain program's when there is
// none of that name. memory is NULL when neither can be read.
Surface loadIcon(const char *name);

#endif
