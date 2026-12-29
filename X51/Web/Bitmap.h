// What the readers of the different kinds of pictures share.
#ifndef BITMAP_H
#define BITMAP_H

#include "Web.h"

#define LARGEST_CANVAS 16000000.0       // pixels of a picture that has to be in memory whole, at four bytes each

// Makes room for a picture of that size. 0: it is too large. Then its rows come from the top, as
// 0xAARRGGBB, and endBitmap when there are no more of them, all or not.
int beginBitmap(Bitmap *bitmap, int width, int height);
void addRow(Bitmap *bitmap, const uint32_t *row);
void endBitmap(Bitmap *bitmap);

// Bits that begin at the low end of each byte, as in PNG and lossless WebP. After the last come zeros.
typedef struct { const uint8_t *at, *end; uint32_t bits; int count, missing; } BitReader;
uint32_t takeBits(BitReader *reader, int count);        // up to 24
extern int (*moreBits)(BitReader *reader);              // asked at the end: whether more has come, which it has put there; NULL: that was all

// A prefix code, in which frequent symbols are short: up to 15 bits.
#define FAST_BITS 9
typedef struct { uint16_t fast[1 << FAST_BITS], counts[16]; uint16_t *symbols; } PrefixCode;
// `symbols` has room for `count`. 0: the lengths are those of no code. With a single symbol it takes `oneBit`, or none.
int makeCode(PrefixCode *code, const uint8_t *lengths, int count, uint16_t *symbols, int oneBit);
int takeSymbol(BitReader *reader, const PrefixCode *code);  // -1: there is none like this

// One of the parts a picture in brightness and color consists of; the color parts are often smaller.
typedef struct { const uint8_t *bytes; int width, height, rowBytes; } Plane;
// Row `y` of it, stretched to the picture's width by `across` / `acrossOf`, and likewise down.
void stretchRow(const Plane *plane, int y, int width, int across, int acrossOf, int down, int downOf, uint8_t *row);

size_t unpackBytes(const uint8_t *bytes, size_t length, uint8_t *to, size_t room);     // packed as in PNG; how many there are

static inline uint8_t toByte(int value) { return (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value); }
static inline uint32_t bigWord(const uint8_t *bytes) { return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3]; }

// Each: 1 if there is something to be seen of the picture, even if the rest is damaged or missing.
int readPng(const uint8_t *bytes, size_t length, Bitmap *bitmap);
int readGif(const uint8_t *bytes, size_t length, Bitmap *bitmap);
int hasFirstOfGif(const uint8_t *bytes, size_t length);      // whether all is here that readGif looks at
int readJpeg(const uint8_t *bytes, size_t length, Bitmap *bitmap);
int readWebp(const uint8_t *bytes, size_t length, Bitmap *bitmap);

#endif
