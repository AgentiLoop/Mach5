// Font files: TrueType and OpenType, also packed for the web (WOFF, WOFF2). They come from anybody,
// so nothing in them is believed: whatever is outside of a table is 0.
#ifndef FONTS_H
#define FONTS_H

#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *data; size_t length; } Table;
static inline unsigned byteAt(Table table, size_t at) { return at < table.length ? table.data[at] : 0; }
static inline unsigned wordAt(Table table, size_t at) { return at + 2 <= table.length && at + 2 > at ? (unsigned)table.data[at] << 8 | table.data[at + 1] : 0; }
static inline int signedAt(Table table, size_t at) { return (int16_t)wordAt(table, at); }
static inline uint32_t longAt(Table table, size_t at) { return wordAt(table, at) << 16 | wordAt(table, at + 2); }
static inline Table partOfTable(Table table, size_t at) { return at < table.length ? (Table){ table.data + at, table.length - at } : (Table){ NULL, 0 }; }

typedef struct FontFile FontFile;
FontFile *openFontFile(const char *path);                   // NULL: it is not there, or cannot be used
FontFile *readFontFile(const uint8_t *bytes, size_t length); // makes its own copy
void closeFontFile(FontFile *font);
Table fontTable(FontFile *font, const char *tag);

typedef struct { double ascent, descent, gap; int isFixed, isVariable, leastWeight, mostWeight, isColored, glyphCount, goesBySize; } FontFacts;     // parts of the size
const FontFacts *factsOf(const FontFile *font);

unsigned glyphOfCharacter(const FontFile *font, unsigned character);     // 0: it has none
// All in parts of the size, up is positive. The weight counts for fonts that can have any; for those
// that also look different in each size (goesBySize) that is in it too.
#define WEIGHT_MASK 1023
static inline int withSize(int weight, double size) { return (weight & WEIGHT_MASK) | (int)((size < 1 ? 1 : size > 1000 ? 1000 : size) * 4 + 0.5) << 10; }
double glyphAdvance(FontFile *font, unsigned glyph, int weight);
double kerningBetween(FontFile *font, unsigned left, unsigned right);

// The lines around a glyph, bends already in pieces, `perEm` to the size and down is positive.
typedef struct { float fromX, fromY, toX, toY; } Line;
typedef struct { Line *list; int count; } LineList;
typedef struct { double xx, yx, xy, yy, dx, dy; } FontMatrix;       // x' = xx x + xy y + dx, as in fonts
void outlineGlyph(FontFile *font, unsigned glyph, int weight, const FontMatrix *matrix, LineList *lines);
extern const FontMatrix fontUnmoved;
FontMatrix joinedMatrix(FontMatrix outer, FontMatrix inner);

// How much of each pixel is inside of lines, 0 to 255, added to `coverage`, which has width x height.
void coverLines(const LineList *lines, double x, double y, int width, int height, uint8_t *coverage);

// Several characters that have one picture, as flags and families have: how many of the glyphs that one takes.
int joinGlyphs(FontFile *font, const unsigned *glyphs, int count, unsigned *joined);

// ColorGlyphs.c: a picture in colors, premultiplied 0xAARRGGBB, whose upper left corner is x, y pixels from the pen. 0: it has none.
int colorGlyph(FontFile *font, unsigned glyph, double perEm, uint32_t textColor, uint32_t **pixels, int *x, int *y, int *width, int *height);

// Woff.c: the tables of a packed font, as an ordinary one. To be freed; NULL: it is none, or damaged.
uint8_t *unpackFont(const uint8_t *bytes, size_t length, size_t *unpackedLength);
const char *fontFolder(void);
size_t unpackBrotli(const uint8_t *bytes, size_t length, uint8_t *to, size_t room);   // how much there is of it
// The same where nobody has said how much that will be. To be freed; NULL: it is damaged, not all there, or more than `most`.
uint8_t *unpackAllBrotli(const uint8_t *bytes, size_t length, size_t most, size_t *unpacked);
// The same while it comes: the source waits for more, and gives 0 at the end; the sink gets what can be read by then, and 1 from it ends all. 1: it was whole.
typedef long PieceSource(void *context, uint8_t *bytes, size_t capacity);
typedef int PieceSink(void *context, const uint8_t *bytes, size_t count);
int passBrotliOn(PieceSource *source, PieceSink *sink, void *context, size_t most);
int knowsBrotliWords(void);     // which it needs for text; they are in a file

#endif
