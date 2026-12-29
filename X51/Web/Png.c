// PNG (ISO 15948), what it is packed with (RFC 1950 and 1951), and GIF.
#include <stdlib.h>
#include <string.h>
#include "Bitmap.h"

// MARK: - Unpacking

#define WINDOW 32768

typedef struct {
    uint8_t window[WINDOW];
    int place;
    void (*take)(void *context, const uint8_t *bytes, int count);
    void *context;
} Unpacking;

static void putByte(Unpacking *out, uint8_t byte) {
    out->window[out->place++] = byte;
    if (out->place == WINDOW) { out->take(out->context, out->window, WINDOW); out->place = 0; }
}

static int unpackBlock(BitReader *in, Unpacking *out, const PrefixCode *letters, const PrefixCode *distances) {
    static const uint16_t lengthStarts[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint16_t distanceStarts[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    for (;;) {
        int symbol = takeSymbol(in, letters);
        if (symbol < 0 || in->missing > 4) return 0;
        if (symbol < 256) { putByte(out, (uint8_t)symbol); continue; }
        if (symbol == 256) return 1;
        symbol -= 257;
        if (symbol >= 29) return 0;
        int length = lengthStarts[symbol] + (int)takeBits(in, symbol < 8 || symbol == 28 ? 0 : (symbol - 4) / 4);
        symbol = takeSymbol(in, distances);
        if (symbol < 0 || symbol >= 30) return 0;
        int distance = distanceStarts[symbol] + (int)takeBits(in, symbol < 4 ? 0 : (symbol - 2) / 2);
        for (; length; length--) putByte(out, out->window[(out->place - distance) & (WINDOW - 1)]);
    }
}

// The codes of a block, which are packed themselves.
static int readCodes(BitReader *in, PrefixCode *letters, PrefixCode *distances, uint16_t *symbols) {
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lengths[320] = { 0 };
    PrefixCode code;
    int letterCount = (int)takeBits(in, 5) + 257, distanceCount = (int)takeBits(in, 5) + 1, count = (int)takeBits(in, 4) + 4;
    for (int index = 0; index < count; index++) lengths[order[index]] = (uint8_t)takeBits(in, 3);
    if (!makeCode(&code, lengths, 19, symbols, 1)) return 0;
    memset(lengths, 0, sizeof lengths);
    for (int index = 0; index < letterCount + distanceCount;) {
        int symbol = takeSymbol(in, &code), times = 1;
        uint8_t length = (uint8_t)symbol;
        if (symbol < 0 || in->missing > 4) return 0;
        if (symbol == 16) { if (!index) return 0; length = lengths[index - 1]; times = 3 + (int)takeBits(in, 2); }
        if (symbol > 16) { length = 0; times = symbol == 17 ? 3 + (int)takeBits(in, 3) : 11 + (int)takeBits(in, 7); }
        if (index + times > letterCount + distanceCount) return 0;
        while (times--) lengths[index++] = length;
    }
    return makeCode(letters, lengths, letterCount, symbols, 1) && makeCode(distances, lengths + letterCount, distanceCount, symbols + 288, 1);
}

static void unpack(const uint8_t *bytes, size_t length, Unpacking *out) {
    static PrefixCode letters, distances;       // too large for a small stack
    uint16_t symbols[288 + 32];
    BitReader in = { bytes + 2, bytes + length, 0, 0, 0 };
    if (length < 6) return;
    for (int isLast = 0; !isLast && in.missing <= 4;) {
        isLast = (int)takeBits(&in, 1);
        int kind = (int)takeBits(&in, 2), isGood = 0;
        if (kind == 0) { // as it is
            takeBits(&in, in.count & 7);
            unsigned count = takeBits(&in, 16);
            isGood = count == (takeBits(&in, 16) ^ 0xFFFF);
            for (; isGood && count && in.missing <= 4; count--) putByte(out, (uint8_t)takeBits(&in, 8));
        } else if (kind == 1) {
            uint8_t lengths[288 + 32];
            for (int symbol = 0; symbol < 288; symbol++) lengths[symbol] = symbol < 144 ? 8 : symbol < 256 ? 9 : symbol < 280 ? 7 : 8;
            memset(lengths + 288, 5, 32);
            isGood = makeCode(&letters, lengths, 288, symbols, 1) && makeCode(&distances, lengths + 288, 32, symbols + 288, 1) && unpackBlock(&in, out, &letters, &distances);
        } else if (kind == 2) isGood = readCodes(&in, &letters, &distances, symbols) && unpackBlock(&in, out, &letters, &distances);
        if (!isGood) break;
    }
    if (out->place) out->take(out->context, out->window, out->place);
}

typedef struct { uint8_t *to; size_t room, done; } Taken;
static void takeBytes(void *context, const uint8_t *bytes, int count) {
    Taken *taken = context;
    size_t part = (size_t)count < taken->room - taken->done ? (size_t)count : taken->room - taken->done;
    memcpy(taken->to + taken->done, bytes, part);
    taken->done += part;
}
size_t unpackBytes(const uint8_t *bytes, size_t length, uint8_t *to, size_t room) {
    static Unpacking out;       // too large for a small stack
    Taken taken = { to, room, 0 };
    out.place = 0;
    out.take = takeBytes;
    out.context = &taken;
    unpack(bytes, length, &out);
    return taken.done;
}

// MARK: - PNG

enum PngColors { ColorsGray = 0, ColorsRGB = 2, ColorsPalette = 3, ColorsGrayAlpha = 4, ColorsRGBAlpha = 6 };

typedef struct {
    Bitmap *bitmap;
    int width, height, depth, colors, pixelBits, step;      // step: bytes from a value to the same of the pixel before
    uint32_t palette[256];
    int hasClear, clear[3];                                 // the color that is not to be seen
    uint8_t *row, *above;
    int rowBytes, filled, y;                                // the row begins with how it is written
    uint32_t *pixels;                                       // of a row, or of all of an interlaced picture
    int isInterlaced, pass, passWidth, passHeight;
} Png;

static const uint8_t passes[7][4] = { { 0, 0, 8, 8 }, { 4, 0, 8, 8 }, { 0, 4, 4, 8 }, { 2, 0, 4, 4 }, { 0, 2, 2, 4 }, { 1, 0, 2, 2 }, { 0, 1, 1, 2 } };   // from x and y, steps across and down

static void beginPass(Png *png) {
    png->passWidth = png->width;
    png->passHeight = png->height;
    for (; png->isInterlaced && png->pass < 7; png->pass++) {
        const uint8_t *pass = passes[png->pass];
        png->passWidth = (png->width - pass[0] + pass[2] - 1) / pass[2];
        png->passHeight = (png->height - pass[1] + pass[3] - 1) / pass[3];
        if (png->passWidth > 0 && png->passHeight > 0) break;
    }
    png->rowBytes = (int)(((int64_t)png->passWidth * png->pixelBits + 7) / 8);
    png->filled = png->y = 0;
    memset(png->above, 0, (size_t)png->rowBytes + 1);
}

static int nearest(int left, int above, int corner) {
    int guess = left + above - corner, toLeft = abs(guess - left), toAbove = abs(guess - above), toCorner = abs(guess - corner);
    return toLeft <= toAbove && toLeft <= toCorner ? left : toAbove <= toCorner ? above : corner;
}

static void undoFilter(const Png *png) {
    uint8_t *row = png->row + 1;
    const uint8_t *above = png->above + 1;
    for (int index = 0; index < png->rowBytes; index++) {
        int left = index >= png->step ? row[index - png->step] : 0, corner = index >= png->step ? above[index - png->step] : 0;
        switch (png->row[0]) {
        case 1: row[index] = (uint8_t)(row[index] + left); break;
        case 2: row[index] = (uint8_t)(row[index] + above[index]); break;
        case 3: row[index] = (uint8_t)(row[index] + (left + above[index]) / 2); break;
        case 4: row[index] = (uint8_t)(row[index] + nearest(left, above[index], corner)); break;
        default: return;
        }
    }
}

static uint32_t colorAt(const Png *png, int x) {
    const uint8_t *row = png->row + 1;
    if (png->depth < 8) {
        int bit = x * png->depth, value = row[bit / 8] >> (8 - png->depth - bit % 8) & ((1 << png->depth) - 1);
        if (png->colors == ColorsPalette) return png->palette[value];
        uint32_t gray = (uint32_t)(value * 255 / ((1 << png->depth) - 1));
        return (png->hasClear && value == png->clear[0] ? 0 : 0xFF000000) | gray * 0x10101;
    }
    int wide = png->depth / 8;
    const uint8_t *at = row + x * png->pixelBits / 8;
    switch (png->colors) {
    case ColorsPalette: return png->palette[at[0]];
    case ColorsGray: {
        int value = wide == 2 ? at[0] << 8 | at[1] : at[0];
        return (png->hasClear && value == png->clear[0] ? 0 : 0xFF000000) | at[0] * 0x10101u;
    }
    case ColorsGrayAlpha: return (uint32_t)at[wide] << 24 | at[0] * 0x10101u;
    default: break;
    }
    uint32_t color = (uint32_t)at[0] << 16 | (uint32_t)at[wide] << 8 | at[2 * wide];
    if (png->colors == ColorsRGBAlpha) return (uint32_t)at[3 * wide] << 24 | color;
    int isClear = png->hasClear;
    for (int part = 0; part < 3 && isClear; part++) isClear = (wide == 2 ? at[part * 2] << 8 | at[part * 2 + 1] : at[part]) == png->clear[part];
    return isClear ? color : 0xFF000000 | color;
}

static void takePngBytes(void *context, const uint8_t *bytes, int count) {
    Png *png = context;
    while (count && png->pass < 7) {
        int portion = png->rowBytes + 1 - png->filled;
        if (portion > count) portion = count;
        memcpy(png->row + png->filled, bytes, (size_t)portion);
        png->filled += portion; bytes += portion; count -= portion;
        if (png->filled <= png->rowBytes) return;
        undoFilter(png);
        if (png->isInterlaced) {
            const uint8_t *pass = passes[png->pass];
            uint32_t *to = png->pixels + (size_t)(pass[1] + png->y * pass[3]) * (size_t)png->width + pass[0];
            for (int x = 0; x < png->passWidth; x++) to[x * pass[2]] = colorAt(png, x);
        } else {
            for (int x = 0; x < png->width; x++) png->pixels[x] = colorAt(png, x);
            addRow(png->bitmap, png->pixels);
        }
        uint8_t *swap = png->row; png->row = png->above; png->above = swap;
        png->filled = 0;
        if (++png->y < png->passHeight) continue;
        png->pass = png->isInterlaced ? png->pass + 1 : 7;
        if (png->pass < 7) beginPass(png);
    }
}

int readPng(const uint8_t *bytes, size_t length, Bitmap *bitmap) {
    static const uint8_t parts[7] = { 1, 0, 3, 1, 2, 0, 4 };
    Png png = { .bitmap = bitmap };
    Buffer packed = { 0 };
    int isRead = 0;
    for (size_t place = 8; place + 12 <= length;) {
        size_t size = bigWord(bytes + place);
        const uint8_t *kind = bytes + place + 4, *data = kind + 4;
        if (size > length - place - 12) size = length - place - 12;     // it breaks off here
        if (memcmp(kind, "IHDR", 4) == 0 && size >= 13 && !png.width) {
            if (bigWord(data) > 1000000 || bigWord(data + 4) > 1000000) return 0;
            png.width = (int)bigWord(data); png.height = (int)bigWord(data + 4);
            png.depth = data[8]; png.colors = data[9]; png.isInterlaced = data[12] == 1;
            int isSmall = png.depth == 1 || png.depth == 2 || png.depth == 4;
            if (png.colors > 6 || !parts[png.colors] || !(png.depth == 8 || (png.depth == 16 && png.colors != ColorsPalette) || (isSmall && (png.colors == ColorsGray || png.colors == ColorsPalette)))) return 0;
            png.pixelBits = png.depth * parts[png.colors];
            png.step = png.pixelBits < 8 ? 1 : png.pixelBits / 8;
            for (int index = 0; index < 256; index++) png.palette[index] = 0xFF000000;
        } else if (memcmp(kind, "PLTE", 4) == 0) {
            for (size_t index = 0; index < 256 && index * 3 + 2 < size; index++) png.palette[index] = 0xFF000000 | (uint32_t)data[index * 3] << 16 | (uint32_t)data[index * 3 + 1] << 8 | data[index * 3 + 2];
        } else if (memcmp(kind, "tRNS", 4) == 0) {
            if (png.colors == ColorsPalette) for (size_t index = 0; index < 256 && index < size; index++) png.palette[index] = (png.palette[index] & 0xFFFFFF) | (uint32_t)data[index] << 24;
            else if (size >= (png.colors == ColorsRGB ? 6u : 2u)) { png.hasClear = 1; for (size_t part = 0; part < size / 2 && part < 3; part++) png.clear[part] = data[part * 2] << 8 | data[part * 2 + 1]; }
        } else if (memcmp(kind, "IDAT", 4) == 0) addToBuffer(&packed, data, size);
        else if (memcmp(kind, "IEND", 4) == 0) break;
        place += size + 12;
    }
    size_t rowBytes = ((size_t)png.width * (size_t)png.pixelBits + 7) / 8 + 1;
    if (png.width && packed.length && (!png.isInterlaced || (double)png.width * png.height <= LARGEST_CANVAS) && beginBitmap(bitmap, png.width, png.height)) {
        Unpacking *out = calloc(1, sizeof *out);
        png.row = calloc(1, rowBytes);
        png.above = calloc(1, rowBytes);
        png.pixels = calloc((size_t)png.width * (png.isInterlaced ? (size_t)png.height : 1), sizeof *png.pixels);
        if (out && png.row && png.above && png.pixels) {
            out->take = takePngBytes;
            out->context = &png;
            beginPass(&png);
            unpack((const uint8_t *)packed.bytes, packed.length, out);
            if (png.isInterlaced) for (int y = 0; y < png.height; y++) addRow(bitmap, png.pixels + (size_t)y * (size_t)png.width);
            isRead = 1;
        }
        endBitmap(bitmap);
        if (!isRead) freeBitmap(bitmap);
        free(out); free(png.row); free(png.above); free(png.pixels);
    }
    freeBuffer(&packed);
    return isRead;
}

// MARK: - GIF: the first picture of it

typedef struct { const uint8_t *at, *end; int left; uint32_t bits; int count; } GifReader;     // left: of the piece it is in

static int takeCode(GifReader *in, int length) {
    while (in->count < length) {
        if (!in->left) { if (in->at >= in->end || !*in->at) return -1; in->left = *in->at++; }
        if (in->at >= in->end) return -1;
        in->bits |= (uint32_t)*in->at++ << in->count;
        in->count += 8;
        in->left--;
    }
    int code = (int)(in->bits & ((1u << length) - 1));
    in->bits >>= length;
    in->count -= length;
    return code;
}

typedef struct { uint32_t *canvas; int width, height, left, top, wide, high, isInterlaced, x, y, pass, clear; const uint32_t *palette; } Frame;

static int putGifPixel(Frame *frame, int index) { // 0: that was the last
    static const uint8_t starts[4] = { 0, 4, 2, 1 }, steps[4] = { 8, 8, 4, 2 };
    int x = frame->left + frame->x, y = frame->top + frame->y;
    if (x < frame->width && y < frame->height && index != frame->clear) frame->canvas[(size_t)y * (size_t)frame->width + (size_t)x] = frame->palette[index];
    if (++frame->x < frame->wide) return 1;
    frame->x = 0;
    if (!frame->isInterlaced) return ++frame->y < frame->high;
    frame->y += steps[frame->pass];
    while (frame->y >= frame->high) { if (++frame->pass > 3) return 0; frame->y = starts[frame->pass]; }
    return 1;
}

static void unpackGif(GifReader *in, int size, Frame *frame) {
    static uint16_t before[4096];
    static uint8_t last[4096], stack[4097];
    int clear = 1 << size, next = clear + 2, length = size + 1, previous = -1, first = 0;
    for (int code; (code = takeCode(in, length)) >= 0 && code != clear + 1;) {
        if (code == clear) { next = clear + 2; length = size + 1; previous = -1; continue; }
        int depth = 0, here = code;
        if (code > next || (code == next && previous < 0) || (previous < 0 && code >= clear)) return;
        if (code == next) { stack[depth++] = (uint8_t)first; here = previous; }
        for (; here >= clear + 2 && depth < 4096; here = before[here]) stack[depth++] = last[here];
        first = here;
        stack[depth++] = (uint8_t)first;
        while (depth) if (!putGifPixel(frame, stack[--depth])) return;
        if (previous >= 0 && next < 4096) {
            before[next] = (uint16_t)previous;
            last[next++] = (uint8_t)first;
            if (next == 1 << length && length < 12) length++;
        }
        previous = code;
    }
}

static const uint8_t *readPalette(const uint8_t *at, const uint8_t *end, int flags, uint32_t *palette) {
    for (int count = 2 << (flags & 7); count && end - at >= 3; count--, at += 3) *palette++ = 0xFF000000 | (uint32_t)at[0] << 16 | (uint32_t)at[1] << 8 | at[2];
    return at;
}

int hasFirstOfGif(const uint8_t *bytes, size_t length) {
    size_t at = 13;
    if (length < 14 || memcmp(bytes, "GIF8", 4) != 0) return 0;
    if (bytes[10] & 0x80) at += (size_t)3 * (2u << (bytes[10] & 7));
    for (int isPicture = 0; !isPicture; at++) {
        if (at + 10 >= length || (bytes[at] != 0x21 && bytes[at] != 0x2C)) return 0;
        isPicture = bytes[at] == 0x2C;
        if (isPicture) at += 11 + (bytes[at + 9] & 0x80 ? (size_t)3 * (2u << (bytes[at + 9] & 7)) : 0); else at += 2;
        while (at < length && bytes[at]) at += bytes[at] + 1u;
        if (at >= length) return 0;
    }
    return 1;
}

int readGif(const uint8_t *bytes, size_t length, Bitmap *bitmap) {
    const uint8_t *at = bytes + 13, *end = bytes + length;
    uint32_t palette[256] = { 0 };
    int width = bytes[6] | bytes[7] << 8, height = bytes[8] | bytes[9] << 8, clear = -1;
    if (length < 14) return 0;
    if (bytes[10] & 0x80) at = readPalette(at, end, bytes[10], palette);
    while (at < end && *at != 0x3B) {
        if (*at == 0x21) { // something about the picture
            if (end - at > 6 && at[1] == 0xF9) clear = at[3] & 1 ? at[6] : -1;
            for (at += 2; at < end && *at;) at += *at + 1;
            at++;
            continue;
        }
        if (*at != 0x2C || end - at < 12) return 0;
        Frame frame = { .left = at[1] | at[2] << 8, .top = at[3] | at[4] << 8, .wide = at[5] | at[6] << 8, .high = at[7] | at[8] << 8, .isInterlaced = at[9] >> 6 & 1, .clear = clear, .palette = palette };
        if (!width || !height) { width = frame.left + frame.wide; height = frame.top + frame.high; }
        int flags = at[9];
        at += 10;
        if (flags & 0x80) at = readPalette(at, end, flags, palette);
        if (at >= end || *at < 1 || *at > 8 || !frame.wide || !frame.high || (double)width * height > LARGEST_CANVAS || !beginBitmap(bitmap, width, height)) return 0;
        frame.width = width; frame.height = height;
        frame.canvas = calloc((size_t)width * (size_t)height, sizeof *frame.canvas);
        GifReader in = { at + 1, end, 0, 0, 0 };
        if (frame.canvas) {
            unpackGif(&in, *at, &frame);
            for (int y = 0; y < height; y++) addRow(bitmap, frame.canvas + (size_t)y * (size_t)width);
        }
        endBitmap(bitmap);
        free(frame.canvas);
        return 1;
    }
    return 0;
}
