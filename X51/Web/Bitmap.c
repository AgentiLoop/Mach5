// Pictures: which kind one is, keeping it, and making it the size it is shown in.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Bitmap.h"
#include "Together.h"

#define LARGEST_PICTURE 50000000.0      // pixels
#define MOST_KEPT 2200000.0             // of a larger one several pixels become one

// MARK: - Rows on their way into a bitmap

static struct { int reduction, summed, next; uint32_t *sums; } rows;    // of the one that is being read

int beginBitmap(Bitmap *bitmap, int width, int height) {
    memset(bitmap, 0, sizeof *bitmap);
    if (width < 1 || height < 1 || (double)width * height > LARGEST_PICTURE) return 0;
    memset(&rows, 0, sizeof rows);
    for (rows.reduction = 1; (double)(width / rows.reduction) * (height / rows.reduction) > MOST_KEPT;) rows.reduction++;
    bitmap->width = width;
    bitmap->height = height;
    bitmap->columns = (width + rows.reduction - 1) / rows.reduction;
    bitmap->rows = (height + rows.reduction - 1) / rows.reduction;
    bitmap->isOpaque = 1;
    bitmap->pixels = calloc((size_t)bitmap->columns * (size_t)bitmap->rows, sizeof *bitmap->pixels);
    if (rows.reduction > 1) rows.sums = calloc((size_t)bitmap->columns * 4, sizeof *rows.sums);
    if (bitmap->pixels && (rows.reduction == 1 || rows.sums)) return 1;
    freeBitmap(bitmap);
    return 0;
}

void freeBitmap(Bitmap *bitmap) { free(bitmap->pixels); memset(bitmap, 0, sizeof *bitmap); }

// The colors are kept as strong as they are seen, so that they can be added up.
static uint32_t weakened(uint32_t color) {
    uint32_t alpha = color >> 24, result = alpha << 24;
    if (alpha == 255) return color;
    for (int shift = 0; shift < 24; shift += 8) result |= ((color >> shift & 255) * alpha + 127) / 255 << shift;
    return result;
}

static void finishRow(Bitmap *bitmap) { // that several have been added to
    uint32_t *to = bitmap->pixels + (size_t)(rows.next++) * (size_t)bitmap->columns;
    for (int x = 0; x < bitmap->columns; x++) {
        int across = x + 1 < bitmap->columns ? rows.reduction : bitmap->width - x * rows.reduction;
        uint32_t count = (uint32_t)(across * rows.summed), pixel = 0;
        for (int part = 0; part < 4; part++) pixel |= (rows.sums[x * 4 + part] + count / 2) / count << part * 8;
        to[x] = pixel;
    }
    memset(rows.sums, 0, (size_t)bitmap->columns * 4 * sizeof *rows.sums);
    rows.summed = 0;
}

void addRow(Bitmap *bitmap, const uint32_t *row) {
    if (rows.next >= bitmap->rows) return;
    uint32_t alpha = 0xFF000000;
    if (rows.reduction == 1) {
        uint32_t *to = bitmap->pixels + (size_t)(rows.next++) * (size_t)bitmap->columns;
        for (int x = 0; x < bitmap->width; x++) { alpha &= row[x]; to[x] = weakened(row[x]); }
    } else {
        for (int x = 0; x < bitmap->width; x++) {
            uint32_t color = weakened(row[x]), *sums = rows.sums + x / rows.reduction * 4;
            alpha &= row[x];
            for (int part = 0; part < 4; part++) sums[part] += color >> part * 8 & 255;
        }
        if (++rows.summed == rows.reduction) finishRow(bitmap);
    }
    if (alpha != 0xFF000000) bitmap->isOpaque = 0;
}

void endBitmap(Bitmap *bitmap) {
    if (rows.summed) finishRow(bitmap);
    if (rows.next < bitmap->rows) bitmap->isOpaque = 0;     // what is missing is not black but not there
    free(rows.sums);
    rows.sums = NULL;
}

// MARK: - Bits and codes

int (*moreBits)(BitReader *reader);
static void fillBits(BitReader *reader) {
    while (reader->count <= 24) {
        if (reader->at < reader->end || (moreBits && !reader->missing && moreBits(reader))) reader->bits |= (uint32_t)*reader->at++ << reader->count; else reader->missing++;
        reader->count += 8;
    }
}

uint32_t takeBits(BitReader *reader, int count) {
    if (reader->count < count) fillBits(reader);
    uint32_t bits = reader->bits & ((1u << count) - 1);
    reader->bits >>= count;
    reader->count -= count;
    return bits;
}

int makeCode(PrefixCode *code, const uint8_t *lengths, int count, uint16_t *symbols, int oneBit) {
    int places[16], used = 0, only = 0, left = 1;
    memset(code, 0, sizeof *code);
    code->symbols = symbols;
    for (int symbol = 0; symbol < count; symbol++) if (lengths[symbol]) { code->counts[lengths[symbol]]++; used++; only = symbol; }
    if (used <= 1) {
        if (oneBit) { // the other one bit stands for nothing
            if (!used) return 1;
            symbols[0] = (uint16_t)only;
            for (int bits = 0; bits < 1 << FAST_BITS; bits += 2) code->fast[bits] = (uint16_t)(only << 4 | 1);
            return 1;
        }
        code->counts[0] = 1;                    // no bits at all
        symbols[0] = (uint16_t)only;
        return 1;
    }
    places[0] = places[1] = 0;
    for (int length = 1; length < 16; length++) {
        left = left * 2 - code->counts[length];
        if (left < 0) return 0;
        if (length < 15) places[length + 1] = places[length] + code->counts[length];
    }
    if (left > 0) return 0;
    for (int symbol = 0; symbol < count; symbol++) if (lengths[symbol]) symbols[places[lengths[symbol]]++] = (uint16_t)symbol;
    // Short ones are looked up at once. Their first bit is the lowest that is read.
    for (int length = 1, value = 0, place = 0; length <= FAST_BITS; length++, value *= 2) {
        for (int index = 0; index < code->counts[length]; index++, value++, place++) {
            int turned = 0;
            for (int bit = 0; bit < length; bit++) if (value >> bit & 1) turned |= 1 << (length - 1 - bit);
            for (; turned < 1 << FAST_BITS; turned += 1 << length) code->fast[turned] = (uint16_t)(symbols[place] << 4 | length);
        }
    }
    return 1;
}

int takeSymbol(BitReader *reader, const PrefixCode *code) {
    if (code->counts[0]) return code->symbols[0];
    if (reader->count < 15) fillBits(reader);
    unsigned known = code->fast[reader->bits & ((1 << FAST_BITS) - 1)];
    if (known) { reader->bits >>= known & 15; reader->count -= known & 15; return (int)(known >> 4); }
    for (int length = 1, value = 0, first = 0, place = 0; length < 16; length++) {
        value |= (int)(reader->bits >> (length - 1) & 1);
        int count = code->counts[length];
        if (value - first < count) { reader->bits >>= length; reader->count -= length; return code->symbols[place + value - first]; }
        place += count;
        first = (first + count) * 2;
        value *= 2;
    }
    return -1;
}

// MARK: - Parts in different sizes

void stretchRow(const Plane *plane, int y, int width, int across, int acrossOf, int down, int downOf, uint8_t *row) {
    // The middle of a pixel, in the plane: between two of its rows, and `weight` of 2 * down from the upper to the lower.
    int place = (2 * y + 1) * downOf - down, upper = place < 0 ? 0 : place / (2 * down), weight = place < 0 ? 0 : place % (2 * down), whole = 2 * down;
    int lower = upper + 1;
    if (upper >= plane->height) upper = plane->height - 1;
    if (lower >= plane->height) lower = plane->height - 1;
    const uint8_t *near = plane->bytes + (size_t)upper * (size_t)plane->rowBytes, *far = plane->bytes + (size_t)lower * (size_t)plane->rowBytes;
    int last = plane->width - 1;
    if (across == acrossOf) {
        if (!weight) { memcpy(row, near, (size_t)width); return; }
        for (int x = 0; x < width; x++) row[x] = (uint8_t)((near[x] * (whole - weight) + far[x] * weight + whole / 2) / whole);
    } else if (across == 2 && acrossOf == 1 && whole <= 4) { // by far the most usual
        int shift = whole == 4 ? 4 : 3, half = 1 << (shift - 1), before = near[0] * (whole - weight) + far[0] * weight;
        for (int x = 0, column = 0; x < width; column++) {
            int next = column < last ? column + 1 : last, after = near[next] * (whole - weight) + far[next] * weight;
            if (x == 0) row[x++] = (uint8_t)((before * 4 + half) >> shift);
            if (x < width) row[x++] = (uint8_t)((before * 3 + after + half - 1) >> shift);
            if (x < width) row[x++] = (uint8_t)((before + after * 3 + half) >> shift);
            before = after;
        }
    } else {
        int all = whole * 2 * across;
        for (int x = 0; x < width; x++) {
            int at = (2 * x + 1) * acrossOf - across, left = at < 0 ? 0 : at / (2 * across), part = at < 0 ? 0 : at % (2 * across), right = left + 1;
            if (left > last) left = last;
            if (right > last) right = last;
            int before = near[left] * (whole - weight) + far[left] * weight, after = near[right] * (whole - weight) + far[right] * weight;
            row[x] = (uint8_t)((before * (2 * across - part) + after * part + all / 2) / all);
        }
    }
}

// MARK: - Reading one

int readBitmap(const uint8_t *bytes, size_t length, Bitmap *bitmap) {
    memset(bitmap, 0, sizeof *bitmap);
    if (length < 12) return 0;
    if (memcmp(bytes, "\x89PNG\r\n\x1A\n", 8) == 0) return readPng(bytes, length, bitmap);
    if (memcmp(bytes, "GIF8", 4) == 0) return readGif(bytes, length, bitmap);
    if (bytes[0] == 0xFF && bytes[1] == 0xD8) return readJpeg(bytes, length, bitmap);
    if (memcmp(bytes, "RIFF", 4) == 0 && memcmp(bytes + 8, "WEBP", 4) == 0) return readWebp(bytes, length, bitmap);
    return 0;
}

// MARK: - Other sizes

// What of `from` pixels goes into each of `to`: a stretch of them, the ones in its middle more than those at its ends.
typedef struct { int *firsts, *counts, most; uint16_t *weights; } Shares;

static int findShares(Shares *shares, int from, int to) {
    double scale = (double)from / to, reach = scale > 1 ? scale : 1;
    shares->most = (int)ceil(reach) * 2 + 1;
    shares->firsts = malloc((size_t)to * sizeof(int));
    shares->counts = malloc((size_t)to * sizeof(int));
    shares->weights = malloc((size_t)to * (size_t)shares->most * sizeof(uint16_t));
    if (!shares->firsts || !shares->counts || !shares->weights) return 0;
    for (int index = 0; index < to; index++) {
        double middle = (index + 0.5) * scale, sum = 0;
        int first = (int)(middle - reach + 0.5), end = (int)(middle + reach + 0.5), given = 0, largest = 0;
        uint16_t *weights = shares->weights + (size_t)index * (size_t)shares->most;
        if (middle - reach + 0.5 < 0) first = 0;
        if (end > from) end = from;
        if (end - first > shares->most) end = first + shares->most;
        if (first >= end) first = end - 1;
        for (int place = first; place < end; place++) { double share = 1 - fabs(place + 0.5 - middle) / reach; if (share > 0) sum += share; }
        for (int place = first; place < end; place++) {
            double share = 1 - fabs(place + 0.5 - middle) / reach;
            int weight = share > 0 && sum > 0 ? (int)(share / sum * 32768 + 0.5) : 0;
            weights[place - first] = (uint16_t)weight;
            given += weight;
            if (weight > weights[largest]) largest = place - first;
        }
        weights[largest] = (uint16_t)(weights[largest] + 32768 - given);    // all of them together are exactly the whole
        shares->firsts[index] = first;
        shares->counts[index] = end - first;
    }
    return 1;
}

static void freeShares(Shares *shares) { free(shares->firsts); free(shares->counts); free(shares->weights); }

typedef struct { const Bitmap *bitmap; const Shares *across_; const Shares *down_; uint32_t *result; int width; int *hasFailed; } Resizing;
static void resizeRows(void *context, int from_, int until_) {
    const Resizing *all = context;
    const Bitmap *bitmap = all->bitmap;
    const Shares *across_ = all->across_;
    const Shares *down_ = all->down_;
    uint32_t *result = all->result;
    const int width = all->width;
    int *hasFailed = all->hasFailed;
    const Shares across = *across_, down = *down_;
    size_t wide = (size_t)width * 4;
    uint32_t *sums = malloc(wide * sizeof *sums);
    uint16_t *kept = malloc(wide * (size_t)down.most * sizeof *kept);       // rows of the bitmap that have their new width already
    int *keptRows = malloc((size_t)down.most * sizeof *keptRows);
    if (!sums || !kept || !keptRows) { *hasFailed = 1; free(sums); free(kept); free(keptRows); return; }
    for (int slot = 0; slot < down.most; slot++) keptRows[slot] = -1;
    for (int y = from_; y < until_; y++) {
        memset(sums, 0, wide * sizeof *sums);
        for (int index = 0; index < down.counts[y]; index++) {
            int from = down.firsts[y] + index, slot = from % down.most;
            uint16_t *row = kept + (size_t)slot * wide;
            uint32_t weight = down.weights[(size_t)y * (size_t)down.most + (size_t)index];
            if (keptRows[slot] != from) {
                const uint32_t *pixels = bitmap->pixels + (size_t)from * (size_t)bitmap->columns;
                keptRows[slot] = from;
                for (int x = 0; x < width; x++) {
                    const uint16_t *weights = across.weights + (size_t)x * (size_t)across.most;
                    const uint32_t *pixel = pixels + across.firsts[x];
                    uint32_t parts[4] = { 0, 0, 0, 0 };
                    for (int count = across.counts[x]; count; count--, pixel++, weights++) {
                        uint32_t color = *pixel, part = *weights;
                        parts[0] += (color & 255) * part; parts[1] += (color >> 8 & 255) * part; parts[2] += (color >> 16 & 255) * part; parts[3] += (color >> 24) * part;
                    }
                    for (int part = 0; part < 4; part++) row[x * 4 + part] = (uint16_t)(parts[part] >> 7);
                }
            }
            for (size_t place = 0; place < wide; place++) sums[place] += row[place] * weight;
        }
        uint32_t *to = result + (size_t)y * (size_t)width;
        for (int x = 0; x < width; x++) {
            uint32_t pixel = 0;
            for (int part = 0; part < 4; part++) { uint32_t value = (sums[x * 4 + part] + (1u << 22)) >> 23; pixel |= (value > 255 ? 255 : value) << part * 8; }
            to[x] = pixel;
        }
    }
    free(sums); free(kept); free(keptRows);
}

uint32_t *resizedPixels(const Bitmap *bitmap, int width, int height) {
    Shares across = { 0 }, down = { 0 };
    uint32_t *result = NULL;
    int failed = 0, *hasFailed = &failed;
    if (width >= 1 && height >= 1 && findShares(&across, bitmap->columns, width) && findShares(&down, bitmap->rows, height)) result = malloc((size_t)width * (size_t)height * sizeof *result);
    if (result) doRows(resizeRows, &(Resizing){ bitmap, &across, &down, result, width, hasFailed }, 0, height, width * (int)fmin(1000, down.most * (across.most + 2)));
    if (failed) { free(result); result = NULL; }
    freeShares(&across); freeShares(&down);
    return result;
}
