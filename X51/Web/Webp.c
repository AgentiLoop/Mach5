// WebP: the lossless kind (RFC 9649), and the other, which is one picture of a VP8 film (RFC 6386).
#include <stdlib.h>
#include <string.h>
#include "Bitmap.h"
#include "WebpTables.h"

// MARK: - Lossless

#define LETTERS (256 + 24)          // values of green, and lengths
#define LONGEST_CODE (LETTERS + 2048)
#define DISTANCES 40

typedef struct { PrefixCode codes[5]; uint16_t *symbols; } CodeGroup;       // green or length, red, blue, alpha, distance

static int readLosslessCode(BitReader *in, PrefixCode *code, int count, uint16_t *symbols) {
    static const uint8_t order[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    uint8_t lengths[LONGEST_CODE] = { 0 };
    if (takeBits(in, 1)) { // one or two symbols
        int isPair = (int)takeBits(in, 1), first = (int)takeBits(in, takeBits(in, 1) ? 8 : 1);
        if (first < count) lengths[first] = 1;
        if (isPair) { int second = (int)takeBits(in, 8); if (second < count) lengths[second] = 1; }
        return makeCode(code, lengths, count, symbols, 0);
    }
    uint8_t outer[19] = { 0 };
    uint16_t outerSymbols[19];
    PrefixCode outerCode;
    int outerCount = 4 + (int)takeBits(in, 4), left = count, previous = 8;
    for (int index = 0; index < outerCount; index++) outer[order[index]] = (uint8_t)takeBits(in, 3);
    if (!makeCode(&outerCode, outer, 19, outerSymbols, 0)) return 0;
    if (takeBits(in, 1)) { int bits = 2 + 2 * (int)takeBits(in, 3); left = 2 + (int)takeBits(in, bits); if (left > count) return 0; }
    for (int index = 0; index < count && left--;) {
        int symbol = takeSymbol(in, &outerCode), times;
        if (symbol < 0) return 0;
        if (symbol < 16) { lengths[index++] = (uint8_t)symbol; if (symbol) previous = symbol; continue; }
        times = symbol == 16 ? 3 + (int)takeBits(in, 2) : symbol == 17 ? 3 + (int)takeBits(in, 3) : 11 + (int)takeBits(in, 7);
        if (index + times > count) return 0;
        while (times--) lengths[index++] = (uint8_t)(symbol == 16 ? previous : 0);
    }
    return makeCode(code, lengths, count, symbols, 0);
}

static int takeLong(BitReader *in, int symbol) { // a length or a distance
    if (symbol < 4) return symbol + 1;
    int extra = (symbol - 2) >> 1;
    return ((2 + (symbol & 1)) << extra) + (int)takeBits(in, extra) + 1;
}

static uint32_t *readPixels(BitReader *in, int width, int height, int isWhole);

static int fillPixels(BitReader *in, int width, int height, const CodeGroup *groups, const uint32_t *choice, int choiceBits, uint32_t *cache, int cacheBits, uint32_t *pixels) {
    size_t count = (size_t)width * (size_t)height, place = 0;
    int choiceWidth = choice ? (width + (1 << choiceBits) - 1) >> choiceBits : 0;
    const CodeGroup *group = groups;
    for (int x = 0, y = 0; place < count;) {
        if (choice && (x & ((1 << choiceBits) - 1)) == 0) group = &groups[choice[(size_t)(y >> choiceBits) * (size_t)choiceWidth + (size_t)(x >> choiceBits)] >> 8 & 0xFFFF];
        int symbol = takeSymbol(in, &group->codes[0]);
        size_t from = place;
        if (symbol < 0 || in->missing > 8) return 0;
        if (symbol < 256) {
            uint32_t red = (uint32_t)takeSymbol(in, &group->codes[1]), blue = (uint32_t)takeSymbol(in, &group->codes[2]), alpha = (uint32_t)takeSymbol(in, &group->codes[3]);
            pixels[place++] = (alpha & 255) << 24 | (red & 255) << 16 | (uint32_t)symbol << 8 | (blue & 255);
            x++;
        } else if (symbol < LETTERS) {
            size_t length = (size_t)takeLong(in, symbol - 256);
            int code = takeSymbol(in, &group->codes[4]);
            if (code < 0) return 0;
            int distance = takeLong(in, code);
            if (distance > 120) distance -= 120;
            else { distance = nearPlaces[distance - 1][0] + nearPlaces[distance - 1][1] * width; if (distance < 1) distance = 1; }
            if ((size_t)distance > place || length > count - place) return 0;
            for (; length; length--, place++, x++) pixels[place] = pixels[place - (size_t)distance];
        } else {
            if (symbol - LETTERS >= 1 << cacheBits || !cacheBits) return 0;
            pixels[place++] = cache[symbol - LETTERS];
            x++;
        }
        if (cacheBits) for (; from < place; from++) cache[(0x1E35A7BDu * pixels[from]) >> (32 - cacheBits)] = pixels[from];
        if (x >= width) {
            y += x / width;
            x %= width;
            if (choice && place < count) group = &groups[choice[(size_t)(y >> choiceBits) * (size_t)choiceWidth + (size_t)(x >> choiceBits)] >> 8 & 0xFFFF];
        } else if (choice && place < count) group = &groups[choice[(size_t)(y >> choiceBits) * (size_t)choiceWidth + (size_t)(x >> choiceBits)] >> 8 & 0xFFFF];
    }
    return 1;
}

// To be freed; NULL if it is damaged. `isWhole`: the picture itself, whose parts can have codes of their own.
static uint32_t *readPixels(BitReader *in, int width, int height, int isWhole) {
    int cacheBits = takeBits(in, 1) ? (int)takeBits(in, 4) : 0, choiceBits = 0, groupCount = 1, isGood = 0;
    uint32_t *choice = NULL, *cache = NULL, *pixels = NULL;
    CodeGroup *groups = NULL;
    uint16_t *symbols = NULL;
    if (cacheBits > 11) return NULL;
    if (isWhole && takeBits(in, 1)) {
        choiceBits = 2 + (int)takeBits(in, 3);
        int across = (width + (1 << choiceBits) - 1) >> choiceBits, down = (height + (1 << choiceBits) - 1) >> choiceBits;
        choice = readPixels(in, across, down, 0);
        if (!choice) return NULL;
        for (size_t index = 0; index < (size_t)across * (size_t)down; index++) if ((int)(choice[index] >> 8 & 0xFFFF) >= groupCount) groupCount = (int)(choice[index] >> 8 & 0xFFFF) + 1;
    }
    int greens = LETTERS + (cacheBits ? 1 << cacheBits : 0);
    size_t each = (size_t)greens + 3 * 256 + DISTANCES;
    if (groupCount > 20000) goto done;
    groups = malloc((size_t)groupCount * sizeof *groups);
    symbols = malloc((size_t)groupCount * each * sizeof *symbols);
    pixels = calloc((size_t)width * (size_t)height, sizeof *pixels);
    if (cacheBits) cache = calloc((size_t)1 << cacheBits, sizeof *cache);
    if (!groups || !symbols || !pixels || (cacheBits && !cache)) goto done;
    for (int index = 0; index < groupCount; index++) {
        uint16_t *room = symbols + (size_t)index * each;
        for (int code = 0; code < 5; code++) {
            int count = code == 0 ? greens : code == 4 ? DISTANCES : 256;
            if (in->missing > 8 || !readLosslessCode(in, &groups[index].codes[code], count, room)) goto done;
            room += count;
        }
    }
    isGood = fillPixels(in, width, height, groups, choice, choiceBits, cache, cacheBits, pixels) || isWhole;     // of a damaged one what there is
done:
    free(choice); free(cache); free(groups); free(symbols);
    if (!isGood) { free(pixels); pixels = NULL; }
    return pixels;
}

// Two bytes of each half at a time.
static uint32_t added(uint32_t a, uint32_t b) { return ((a & 0xFF00FF00) + (b & 0xFF00FF00) & 0xFF00FF00) | ((a & 0xFF00FF) + (b & 0xFF00FF) & 0xFF00FF); }
static uint32_t average(uint32_t a, uint32_t b) { return (((a ^ b) & 0xFEFEFEFE) >> 1) + (a & b); }

static uint32_t selected(uint32_t left, uint32_t above, uint32_t corner) {
    int toLeft = 0, toAbove = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        int l = (int)(left >> shift & 255), a = (int)(above >> shift & 255), c = (int)(corner >> shift & 255);
        toLeft += abs(a - c);
        toAbove += abs(l - c);
    }
    return toLeft < toAbove ? left : above;
}

static uint32_t limitedSum(uint32_t a, uint32_t b, uint32_t c, int isHalf) {
    uint32_t result = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        int first = (int)(a >> shift & 255), second = (int)(b >> shift & 255), third = (int)(c >> shift & 255);
        result |= (uint32_t)toByte(isHalf ? first + (first - third) / 2 : first + second - third) << shift;
    }
    return result;
}

static uint32_t foretold(int mode, uint32_t left, const uint32_t *above) {
    switch (mode) {
    case 1: return left;
    case 2: return above[0];
    case 3: return above[1];
    case 4: return above[-1];
    case 5: return average(average(left, above[1]), above[0]);
    case 6: return average(left, above[-1]);
    case 7: return average(left, above[0]);
    case 8: return average(above[-1], above[0]);
    case 9: return average(above[0], above[1]);
    case 10: return average(average(left, above[-1]), average(above[0], above[1]));
    case 11: return selected(left, above[0], above[-1]);
    case 12: return limitedSum(left, above[0], above[-1], 0);
    case 13: return limitedSum(average(left, above[0]), 0, above[-1], 1);
    default: return 0xFF000000;
    }
}

typedef struct { int kind, bits, width; uint32_t *data; } Change;      // made by the writer, to be undone. width: of the picture before

static void undoForetelling(const Change *change, uint32_t *pixels, int height) {
    int width = change->width, across = (width + (1 << change->bits) - 1) >> change->bits;
    for (int y = 0; y < height; y++) {
        uint32_t *row = pixels + (size_t)y * (size_t)width;
        const uint32_t *modes = change->data + (size_t)(y >> change->bits) * (size_t)across;
        row[0] = added(row[0], y ? row[-width] : 0xFF000000);
        // The one above to the right of the last is the first of its own row, which follows in memory.
        for (int x = 1; x < width; x++) row[x] = added(row[x], y ? foretold((int)(modes[x >> change->bits] >> 8 & 15), row[x - 1], row + x - width) : row[x - 1]);
    }
}

static void undoColors(const Change *change, uint32_t *pixels, int height) {
    int width = change->width, across = (width + (1 << change->bits) - 1) >> change->bits;
    for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) {
        uint32_t how = change->data[(size_t)(y >> change->bits) * (size_t)across + (size_t)(x >> change->bits)], *pixel = &pixels[(size_t)y * (size_t)width + (size_t)x];
        int green = (int8_t)(*pixel >> 8), red = (int)(*pixel >> 16 & 255), blue = (int)(*pixel & 255);
        red = (red + (((int8_t)how * green) >> 5)) & 255;
        blue += ((int8_t)(how >> 8) * green) >> 5;
        blue += ((int8_t)(how >> 16) * (int8_t)red) >> 5;
        *pixel = (*pixel & 0xFF00FF00) | (uint32_t)red << 16 | ((uint32_t)blue & 255);
    }
}

// The pixels are numbers of colors, several in one if there are few. To be freed.
static uint32_t *undoPalette(const Change *change, const uint32_t *pixels, int height) {
    int width = change->width, across = (width + (1 << change->bits) - 1) >> change->bits, size = 8 >> change->bits;
    uint32_t *result = malloc((size_t)width * (size_t)height * sizeof *result);
    if (!result) return NULL;
    for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) {
        uint32_t packed = pixels[(size_t)y * (size_t)across + (size_t)(x >> change->bits)] >> 8 & 255;
        result[(size_t)y * (size_t)width + (size_t)x] = change->data[packed >> ((x & ((1 << change->bits) - 1)) * size) & ((1u << size) - 1)];
    }
    return result;
}

static uint32_t *readLossless(BitReader *in, int width, int height) {
    Change changes[4] = { { 0 } };
    int count = 0, seen = 0, wide = width, isGood = 1;
    uint32_t *pixels = NULL;
    while (isGood && takeBits(in, 1)) {
        int kind = (int)takeBits(in, 2);
        if (seen & 1 << kind) { isGood = 0; break; }
        seen |= 1 << kind;
        Change *change = &changes[count++];
        *change = (Change){ kind, 0, wide, NULL };
        if (kind < 2) {
            change->bits = 2 + (int)takeBits(in, 3);
            change->data = readPixels(in, (wide + (1 << change->bits) - 1) >> change->bits, (height + (1 << change->bits) - 1) >> change->bits, 0);
            isGood = change->data != NULL;
        } else if (kind == 3) {
            int colors = (int)takeBits(in, 8) + 1;
            uint32_t *palette = readPixels(in, colors, 1, 0);
            change->data = calloc(256, sizeof *change->data);
            isGood = palette && change->data;
            for (int index = 0; index < colors && isGood; index++) change->data[index] = added(palette[index], index ? change->data[index - 1] : 0);
            free(palette);
            change->bits = colors <= 2 ? 3 : colors <= 4 ? 2 : colors <= 16 ? 1 : 0;
            wide = (wide + (1 << change->bits) - 1) >> change->bits;
        }
    }
    if (isGood) pixels = readPixels(in, wide, height, 1);
    while (count--) {
        const Change *change = &changes[count];
        if (pixels && change->kind == 0) undoForetelling(change, pixels, height);
        if (pixels && change->kind == 1) undoColors(change, pixels, height);
        if (pixels && change->kind == 2) for (size_t index = 0; index < (size_t)change->width * (size_t)height; index++) pixels[index] = added(pixels[index], (pixels[index] >> 8 & 255) * 0x10001);
        if (pixels && change->kind == 3) { uint32_t *colors = undoPalette(change, pixels, height); free(pixels); pixels = colors; }
        free(change->data);
    }
    return pixels;
}

// MARK: - Chances: numbers of yes and no, packed by how probable each is

typedef struct { const uint8_t *at, *end; uint32_t value, range; int count; } Oracle;     // count: bits in `value` below the 8 that are compared

static void startOracle(Oracle *in, const uint8_t *bytes, const uint8_t *end) { *in = (Oracle){ bytes, end, 0, 255, -8 }; }

static int ask(Oracle *in, int chance) {
    while (in->count < 0) { in->value = in->value << 8 | (in->at < in->end ? *in->at : 0); in->at++; in->count += 8; }
    uint32_t split = 1 + (((in->range - 1) * (uint32_t)chance) >> 8), limit = split << in->count;
    int answer = in->value >= limit;
    if (answer) { in->range -= split; in->value -= limit; } else in->range = split;
    while (in->range < 128) { in->range <<= 1; in->count--; }
    return answer;
}

static int askNumber(Oracle *in, int bits) { int value = 0; while (bits--) value = value * 2 + ask(in, 128); return value; }
static int askSigned(Oracle *in, int bits) { int value = askNumber(in, bits); return ask(in, 128) ? -value : value; }
static int askMaybe(Oracle *in, int bits) { return ask(in, 128) ? askSigned(in, bits) : 0; }

// MARK: - A picture of a film

enum Mode { ModeEven, ModeAlong, ModeDown, ModeAcross, ModeSmall };     // Even: an average; Along: as the changes at the edges go on; Small: every piece has its own
enum SmallMode { SmallEven, SmallAlong, SmallDown, SmallAcross, SmallLeftDown, SmallRightDown, SmallDownRight, SmallDownLeft, SmallRightFall, SmallRightRise };

typedef struct { uint8_t strength, isInside; } Edge4;                   // how the edges of a block are smoothed

typedef struct {
    int width, height, across, down;                // in pixels and in blocks of 16
    uint8_t *planes[3], *memory;                    // each with a row above, a column to the left and four to the right
    int rowBytes[3];
    uint8_t chances[4][8][3][11];
    int hasSegments, changesSegments, isAbsolute, segmentSteps[4], segmentStrengths[4];
    uint8_t segmentChances[3];
    int isSimple, strength, sharpness, hasDeltas, wholeDelta, smallDelta;
    int steps, deltas[5];                           // for: steady, second steady, second other, color steady, color other
    uint16_t factors[4][3][2];                      // for each segment: brightness, its averages, color
    Oracle parts[8];
    int partCount;
    uint8_t *modesAbove, (*countsAbove)[9];         // for each block: modes of its lowest pieces; whether pieces had numbers
    uint8_t modesLeft[4], countsLeft[9];
    Edge4 *edges;
} Film;

static int readFilmHead(Film *film, const uint8_t *bytes, size_t length, Oracle *in) {
    if (length < 10 || bytes[0] & 1 || memcmp(bytes + 3, "\x9D\x01\x2A", 3) != 0) return 0;
    size_t first = (size_t)(bytes[0] | bytes[1] << 8 | bytes[2] << 16) >> 5;
    const uint8_t *end = bytes + length;
    film->width = (bytes[6] | bytes[7] << 8) & 0x3FFF;
    film->height = (bytes[8] | bytes[9] << 8) & 0x3FFF;
    if (!film->width || !film->height || first > length - 10) return 0;
    film->across = (film->width + 15) / 16;
    film->down = (film->height + 15) / 16;
    startOracle(in, bytes + 10, bytes + 10 + first);
    askNumber(in, 2);
    film->hasSegments = ask(in, 128);
    memset(film->segmentChances, 255, 3);
    if (film->hasSegments) {
        film->changesSegments = ask(in, 128);
        if (ask(in, 128)) {
            film->isAbsolute = ask(in, 128);
            for (int index = 0; index < 4; index++) film->segmentSteps[index] = askMaybe(in, 7);
            for (int index = 0; index < 4; index++) film->segmentStrengths[index] = askMaybe(in, 6);
        }
        if (film->changesSegments) for (int index = 0; index < 3; index++) if (ask(in, 128)) film->segmentChances[index] = (uint8_t)askNumber(in, 8);
    }
    film->isSimple = ask(in, 128);
    film->strength = askNumber(in, 6);
    film->sharpness = askNumber(in, 3);
    film->hasDeltas = ask(in, 128);
    if (film->hasDeltas && ask(in, 128)) for (int index = 0; index < 8; index++) if (ask(in, 128)) {
        int delta = askSigned(in, 6);
        if (index == 0) film->wholeDelta = delta;
        if (index == 4) film->smallDelta = delta;
    }
    film->partCount = 1 << askNumber(in, 2);
    film->steps = askNumber(in, 7);
    for (int index = 0; index < 5; index++) film->deltas[index] = askMaybe(in, 4);
    ask(in, 128);
    memcpy(film->chances, usualChances, sizeof film->chances);
    for (int a = 0; a < 4; a++) for (int b = 0; b < 8; b++) for (int c = 0; c < 3; c++) for (int d = 0; d < 11; d++) if (ask(in, changeChances[a][b][c][d])) film->chances[a][b][c][d] = (uint8_t)askNumber(in, 8);
    // The numbers are in parts of their own, whose lengths are in front of them.
    const uint8_t *sizes = bytes + 10 + first, *at = sizes + 3 * (film->partCount - 1);
    if (at > end) return 0;
    for (int index = 0; index < film->partCount; index++) {
        size_t size = index + 1 < film->partCount ? (size_t)(sizes[index * 3] | sizes[index * 3 + 1] << 8 | sizes[index * 3 + 2] << 16) : (size_t)(end - at);
        if (size > (size_t)(end - at)) size = (size_t)(end - at);
        startOracle(&film->parts[index], at, at + size);
        at += size;
    }
    return 1;
}

static int stepIndex(int index) { return index < 0 ? 0 : index > 127 ? 127 : index; }

static void prepareFactors(Film *film) {
    for (int segment = 0; segment < 4; segment++) {
        int steps = film->hasSegments ? film->segmentSteps[segment] + (film->isAbsolute ? 0 : film->steps) : film->steps;
        uint16_t (*factors)[2] = film->factors[segment];
        int second = otherSteps[stepIndex(steps + film->deltas[2])] * 155 / 100, color = steadySteps[stepIndex(steps + film->deltas[3])];
        factors[0][0] = steadySteps[stepIndex(steps + film->deltas[0])];
        factors[0][1] = otherSteps[stepIndex(steps)];
        factors[1][0] = (uint16_t)(steadySteps[stepIndex(steps + film->deltas[1])] * 2);
        factors[1][1] = (uint16_t)(second < 8 ? 8 : second);
        factors[2][0] = (uint16_t)(color > 132 ? 132 : color);
        factors[2][1] = otherSteps[stepIndex(steps + film->deltas[4])];
    }
}

// The 16 numbers of a piece from `index` on; whether there were any.
static int readNumbers(Oracle *in, uint8_t (*chances)[3][11], int context, int index, const uint16_t factors[2], int16_t *numbers) {
    static const uint8_t bands[17] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0 }, order[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
    static const uint8_t large[4][12] = { { 173, 148, 140, 0 }, { 176, 155, 140, 135, 0 }, { 180, 157, 141, 134, 130, 0 }, { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0 } };
    const uint8_t *chance = chances[bands[index]][context];
    if (!ask(in, chance[0])) return 0;
    for (;;) {
        if (!ask(in, chance[1])) {
            if (++index == 16) return 1;
            chance = chances[bands[index]][0];
            continue;       // after a zero there is always more
        }
        int value;
        if (!ask(in, chance[2])) value = 1;
        else if (!ask(in, chance[3])) value = !ask(in, chance[4]) ? 2 : 3 + ask(in, chance[5]);
        else if (!ask(in, chance[6])) value = !ask(in, chance[7]) ? 5 + ask(in, 159) : 7 + 2 * ask(in, 165);
        else {
            int kind = ask(in, chance[8]);
            kind = kind * 2 + ask(in, chance[9 + kind]);
            value = 0;
            for (const uint8_t *next = large[kind]; *next; next++) value = value * 2 + ask(in, *next);
            value += 3 + (8 << kind);
        }
        if (value == 7 || value == 9) value += ask(in, 145);
        int next = value > 1 ? 2 : 1;
        numbers[order[index]] = (int16_t)((ask(in, 128) ? -value : value) * factors[index > 0]);
        if (++index == 16) return 1;
        chance = chances[bands[index]][next];
        if (!ask(in, chance[0])) return 1;
    }
}

// MARK: Making pixels

static void addWave(const int16_t *in, uint8_t *to, int rowBytes) {
    int middle[16];
#define LESS(value) ((int)((uint32_t)(value) * 35468u) >> 16)     // damaged numbers may run over
#define MORE(value) ((value) + ((int)((uint32_t)(value) * 20091u) >> 16))
    for (int x = 0; x < 4; x++) {
        int a = in[x] + in[8 + x], b = in[x] - in[8 + x], c = LESS(in[4 + x]) - MORE(in[12 + x]), d = MORE(in[4 + x]) + LESS(in[12 + x]);
        middle[x] = a + d; middle[12 + x] = a - d; middle[4 + x] = b + c; middle[8 + x] = b - c;
    }
    for (int y = 0; y < 4; y++, to += rowBytes) {
        const int *row = middle + y * 4;
        int a = row[0] + row[2] + 4, b = row[0] - row[2] + 4, c = LESS(row[1]) - MORE(row[3]), d = MORE(row[1]) + LESS(row[3]);
        to[0] = toByte(to[0] + ((a + d) >> 3)); to[3] = toByte(to[3] + ((a - d) >> 3)); to[1] = toByte(to[1] + ((b + c) >> 3)); to[2] = toByte(to[2] + ((b - c) >> 3));
    }
#undef LESS
#undef MORE
}

static void spreadAverages(const int16_t *in, int16_t *numbers) { // the first number of all 16 pieces
    int middle[16];
    for (int x = 0; x < 4; x++) {
        int a = in[x] + in[12 + x], b = in[4 + x] + in[8 + x], c = in[4 + x] - in[8 + x], d = in[x] - in[12 + x];
        middle[x] = a + b; middle[4 + x] = c + d; middle[8 + x] = a - b; middle[12 + x] = d - c;
    }
    for (int y = 0; y < 4; y++) {
        const int *row = middle + y * 4;
        int a = row[0] + row[3] + 3, b = row[1] + row[2], c = row[1] - row[2], d = row[0] - row[3] + 3;
        numbers[(y * 4) * 16] = (int16_t)((a + b) >> 3); numbers[(y * 4 + 1) * 16] = (int16_t)((c + d) >> 3);
        numbers[(y * 4 + 2) * 16] = (int16_t)((a - b) >> 3); numbers[(y * 4 + 3) * 16] = (int16_t)((d - c) >> 3);
    }
}

static void foretellBlock(uint8_t *to, int rowBytes, int size, int mode, int hasLeft, int hasAbove) {
    const uint8_t *above = to - rowBytes;
    int sum = size, shift = size == 16 ? 4 : 3, level = 128;
    if (mode == ModeEven) {
        if (hasAbove) for (int index = 0; index < size; index++) sum += above[index];
        if (hasLeft) for (int index = 0; index < size; index++) sum += to[index * rowBytes - 1];
        if (hasAbove && hasLeft) level = sum >> (shift + 1); else if (hasAbove || hasLeft) level = (sum - size / 2) >> shift;
    }
    for (int y = 0; y < size; y++, to += rowBytes) {
        if (mode == ModeEven) memset(to, level, (size_t)size);
        else if (mode == ModeDown) memcpy(to, above, (size_t)size);
        else if (mode == ModeAcross) memset(to, to[-1], (size_t)size);
        else for (int x = 0; x < size; x++) to[x] = toByte(to[-1] + above[x] - above[-1]);
    }
}

// `edge` is what is around the piece, from the lowest on its left by the corner, edge[4], to the eighth above it.
static void foretellPiece(uint8_t *to, int rowBytes, int mode, const uint8_t edge[13]) {
#define SMOOTH(place) ((edge[(place) - 1] + 2 * edge[place] + edge[(place) + 1] + 2) >> 2)
#define HALF(place) ((edge[place] + edge[(place) + 1] + 1) >> 1)
#define PUT(x, y, value) to[(y) * rowBytes + (x)] = (uint8_t)(value)
    const uint8_t *above = edge + 5;
    int sum = 4;
    switch (mode) {
    case SmallEven:
        for (int index = 0; index < 4; index++) sum += edge[index] + above[index];
        for (int y = 0; y < 4; y++) memset(to + y * rowBytes, sum >> 3, 4);
        break;
    case SmallAlong: for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) PUT(x, y, toByte(edge[3 - y] + above[x] - edge[4])); break;
    case SmallDown: for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) PUT(x, y, SMOOTH(5 + x)); break;
    case SmallAcross: for (int y = 0; y < 4; y++) memset(to + y * rowBytes, y < 3 ? SMOOTH(3 - y) : (edge[1] + 3 * edge[0] + 2) >> 2, 4); break;
    case SmallLeftDown: for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) PUT(x, y, x + y < 6 ? SMOOTH(6 + x + y) : (above[6] + 3 * above[7] + 2) >> 2); break;
    case SmallRightDown: for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) PUT(x, y, SMOOTH(4 + x - y)); break;
    case SmallDownRight:
        for (int x = 0; x < 4; x++) { PUT(x, 0, HALF(4 + x)); PUT(x, 1, SMOOTH(4 + x)); }
        for (int x = 1; x < 4; x++) { PUT(x, 2, HALF(3 + x)); PUT(x, 3, SMOOTH(3 + x)); }
        PUT(0, 2, SMOOTH(3)); PUT(0, 3, SMOOTH(2));
        break;
    case SmallDownLeft:
        for (int x = 0; x < 4; x++) { PUT(x, 0, HALF(5 + x)); PUT(x, 1, SMOOTH(6 + x)); }
        for (int x = 0; x < 3; x++) { PUT(x, 2, HALF(6 + x)); PUT(x, 3, SMOOTH(7 + x)); }
        PUT(3, 2, SMOOTH(10)); PUT(3, 3, SMOOTH(11));
        break;
    case SmallRightFall:
        for (int y = 0; y < 4; y++) { PUT(0, y, HALF(3 - y)); PUT(1, y, SMOOTH(4 - y)); }
        for (int y = 1; y < 4; y++) { PUT(2, y, HALF(4 - y)); PUT(3, y, SMOOTH(5 - y)); }
        PUT(2, 0, SMOOTH(5)); PUT(3, 0, SMOOTH(6));
        break;
    default:
        PUT(0, 0, HALF(2)); PUT(1, 0, SMOOTH(2)); PUT(2, 0, HALF(1)); PUT(3, 0, SMOOTH(1));
        PUT(0, 1, HALF(1)); PUT(1, 1, SMOOTH(1)); PUT(2, 1, HALF(0)); PUT(3, 1, (edge[1] + 3 * edge[0] + 2) >> 2);
        PUT(0, 2, HALF(0)); PUT(1, 2, (edge[1] + 3 * edge[0] + 2) >> 2); PUT(2, 2, edge[0]); PUT(3, 2, edge[0]);
        for (int x = 0; x < 4; x++) PUT(x, 3, edge[0]);
        break;
    }
#undef SMOOTH
#undef HALF
#undef PUT
}

static void makeFilmBlock(Film *film, Oracle *in, Oracle *numbersIn, int column, int row, int skipChance) {
    int16_t numbers[25 * 16] = { 0 };       // brightness, two colors, averages
    uint8_t small[16], *modesAbove = film->modesAbove + column * 4, *above = film->countsAbove[column], *left = film->countsLeft;
    int segment = film->changesSegments ? (ask(in, film->segmentChances[0]) ? 2 + ask(in, film->segmentChances[2]) : ask(in, film->segmentChances[1])) : 0;
    int isEmpty = skipChance >= 0 && ask(in, skipChance), mode = ModeSmall;
    if (ask(in, 145)) mode = ask(in, 156) ? (ask(in, 128) ? ModeAlong : ModeAcross) : ask(in, 163) ? ModeDown : ModeEven;
    if (mode == ModeSmall) {
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
            const uint8_t *chance = smallModeChances[modesAbove[x]][film->modesLeft[y]];
            int own = !ask(in, chance[0]) ? SmallEven : !ask(in, chance[1]) ? SmallAlong : !ask(in, chance[2]) ? SmallDown
                : !ask(in, chance[3]) ? (!ask(in, chance[4]) ? SmallAcross : !ask(in, chance[5]) ? SmallRightDown : SmallDownRight)
                : !ask(in, chance[6]) ? SmallLeftDown : !ask(in, chance[7]) ? SmallDownLeft : !ask(in, chance[8]) ? SmallRightFall : SmallRightRise;
            small[y * 4 + x] = modesAbove[x] = film->modesLeft[y] = (uint8_t)own;
        }
    } else { memset(modesAbove, mode, 4); memset(film->modesLeft, mode, 4); }       // the first four are the same for both
    int colorMode = !ask(in, 142) ? ModeEven : !ask(in, 114) ? ModeDown : ask(in, 183) ? ModeAlong : ModeAcross;

    // Numbers
    int hasAny = 0, first = 0, kind = 3;
    uint16_t (*factors)[2] = film->factors[segment];
    if (isEmpty) {
        memset(above, 0, 8); memset(left, 0, 8);
        if (mode != ModeSmall) above[8] = left[8] = 0;
    } else {
        if (mode != ModeSmall) {
            above[8] = left[8] = (uint8_t)readNumbers(numbersIn, film->chances[1], above[8] + left[8], 0, factors[1], numbers + 24 * 16);
            hasAny |= above[8];
            if (above[8]) spreadAverages(numbers + 24 * 16, numbers);
            first = 1;
            kind = 0;
        }
        for (int piece = 0; piece < 16; piece++) {
            uint8_t *up = &above[piece % 4], *beside = &left[piece / 4];
            *up = *beside = (uint8_t)readNumbers(numbersIn, film->chances[kind], *up + *beside, first, factors[0], numbers + piece * 16);
            hasAny |= *up;
        }
        for (int piece = 0; piece < 8; piece++) {
            uint8_t *up = &above[4 + piece / 4 * 2 + piece % 2], *beside = &left[4 + piece / 4 * 2 + piece % 4 / 2];
            *up = *beside = (uint8_t)readNumbers(numbersIn, film->chances[2], *up + *beside, 0, factors[2], numbers + (16 + piece) * 16);
            hasAny |= *up;
        }
    }

    // Pixels
    int rowBytes = film->rowBytes[0];
    uint8_t *to = film->planes[0] + (size_t)row * 16 * (size_t)rowBytes + column * 16;
    if (mode != ModeSmall) foretellBlock(to, rowBytes, 16, mode, column > 0, row > 0);
    for (int piece = 0; piece < 16; piece++) {
        uint8_t *at = to + piece / 4 * 4 * rowBytes + piece % 4 * 4;
        if (mode == ModeSmall) {
            uint8_t edge[13];
            for (int index = 0; index < 4; index++) edge[3 - index] = at[index * rowBytes - 1];
            memcpy(edge + 4, at - rowBytes - 1, 9);
            // Those to the right of the block are not made yet; the ones above it stand for them.
            if (piece % 4 == 3) memcpy(edge + 9, to - rowBytes + 16, 4);
            foretellPiece(at, rowBytes, small[piece], edge);
        }
        if (hasAny) addWave(numbers + piece * 16, at, rowBytes);
    }
    for (int color = 0; color < 2; color++) {
        rowBytes = film->rowBytes[1 + color];
        to = film->planes[1 + color] + (size_t)row * 8 * (size_t)rowBytes + column * 8;
        foretellBlock(to, rowBytes, 8, colorMode, column > 0, row > 0);
        if (hasAny) for (int piece = 0; piece < 4; piece++) addWave(numbers + (16 + color * 4 + piece) * 16, to + piece / 2 * 4 * rowBytes + piece % 2 * 4, rowBytes);
    }

    int strength = film->hasSegments ? film->segmentStrengths[segment] + (film->isAbsolute ? 0 : film->strength) : film->strength;
    if (film->hasDeltas) strength += film->wholeDelta + (mode == ModeSmall ? film->smallDelta : 0);
    film->edges[row * film->across + column] = (Edge4){ (uint8_t)(strength < 0 ? 0 : strength > 63 ? 63 : strength), (uint8_t)(hasAny || mode == ModeSmall) };
}

// MARK: Smoothing the edges of blocks

static int within(int value) { return value < -128 ? -128 : value > 127 ? 127 : value; }

// `step` leads across the edge, `next` along it.
static void smoothEdge(uint8_t *at, int step, int next, int count, int limit, int inner, int high, int isBlock, int isSimple) {
    for (; count; count--, at += next) {
        int p1 = at[-2 * step], p0 = at[-step], q0 = at[0], q1 = at[step];
        if (abs(p0 - q0) * 2 + abs(p1 - q1) / 2 > limit) continue;
        int isHigh = 1;
        if (!isSimple) {
            int p3 = at[-4 * step], p2 = at[-3 * step], q2 = at[2 * step], q3 = at[3 * step];
            if (abs(p3 - p2) > inner || abs(p2 - p1) > inner || abs(p1 - p0) > inner || abs(q3 - q2) > inner || abs(q2 - q1) > inner || abs(q1 - q0) > inner) continue;
            isHigh = abs(p1 - p0) > high || abs(q1 - q0) > high;
        }
        if (isBlock && !isHigh) {
            int w = within(within(p1 - q1) + 3 * (q0 - p0));
            for (int place = 0; place < 3; place++) {
                int change = (w * (27 - 9 * place) + 63) >> 7;
                uint8_t *before = at - (place + 1) * step, *after = at + place * step;
                *before = toByte(*before + change);
                *after = toByte(*after - change);
            }
            continue;
        }
        int change = within((isHigh ? within(p1 - q1) : 0) + 3 * (q0 - p0)), more = within(change + 4) >> 3;
        at[0] = toByte(q0 - more);
        at[-step] = toByte(p0 + (within(change + 3) >> 3));
        if (!isHigh) {
            more = (more + 1) >> 1;
            at[step] = toByte(q1 - more);
            at[-2 * step] = toByte(p1 + more);
        }
    }
}

static void smoothFilm(Film *film) {
    for (int row = 0; row < film->down; row++) for (int column = 0; column < film->across; column++) {
        const Edge4 *edge = &film->edges[row * film->across + column];
        int strength = edge->strength, inner = strength, high = strength >= 40 ? 2 : strength >= 15;
        if (!strength) continue;
        if (film->sharpness) {
            inner >>= film->sharpness > 4 ? 2 : 1;
            if (inner > 9 - film->sharpness) inner = 9 - film->sharpness;
        }
        if (!inner) inner = 1;
        int block = (strength + 2) * 2 + inner, piece = strength * 2 + inner;
        for (int plane = 0; plane < (film->isSimple ? 1 : 3); plane++) {
            int size = plane ? 8 : 16, rowBytes = film->rowBytes[plane];
            uint8_t *at = film->planes[plane] + (size_t)row * (size_t)size * (size_t)rowBytes + column * size;
            if (column) smoothEdge(at, 1, rowBytes, size, block, inner, high, 1, film->isSimple);
            if (edge->isInside) for (int x = 4; x < size; x += 4) smoothEdge(at + x, 1, rowBytes, size, piece, inner, high, 0, film->isSimple);
            if (row) smoothEdge(at, rowBytes, 1, size, block, inner, high, 1, film->isSimple);
            if (edge->isInside) for (int y = 4; y < size; y += 4) smoothEdge(at + y * rowBytes, rowBytes, 1, size, piece, inner, high, 0, film->isSimple);
        }
    }
}

static uint32_t filmColor(int light, int blue, int red) {
    light = (light * 19077) >> 8;
    int r = light + ((red * 26149) >> 8) - 14234, g = light - ((blue * 6419) >> 8) - ((red * 13320) >> 8) + 8708, b = light + ((blue * 33050) >> 8) - 17685;
    return (uint32_t)toByte(r >> 6) << 16 | (uint32_t)toByte(g >> 6) << 8 | toByte(b >> 6);
}

static int readFilm(const uint8_t *bytes, size_t length, const uint8_t *alpha, int alphaWidth, int alphaHeight, Bitmap *bitmap) {
    Film *film = calloc(1, sizeof *film);
    Oracle in;
    int isRead = 0;
    uint8_t *lines = NULL;
    uint32_t *line = NULL;
    if (!film) return 0;
    if (!readFilmHead(film, bytes, length, &in)) { free(film); return 0; }
    int skipChance = ask(&in, 128) ? askNumber(&in, 8) : -1;
    prepareFactors(film);
    size_t sizes[3], blocks = (size_t)film->across * (size_t)film->down;
    for (int plane = 0; plane < 3; plane++) {
        int size = plane ? 8 : 16;
        film->rowBytes[plane] = film->across * size + 8;
        sizes[plane] = (size_t)film->rowBytes[plane] * ((size_t)film->down * (size_t)size + 1);
    }
    film->memory = malloc(sizes[0] + sizes[1] + sizes[2]);
    film->edges = calloc(blocks, sizeof *film->edges);
    film->modesAbove = calloc((size_t)film->across, 4);
    film->countsAbove = calloc((size_t)film->across, sizeof *film->countsAbove);
    lines = malloc((size_t)film->width * 3);
    line = malloc((size_t)film->width * sizeof *line);
    if (film->memory && film->edges && film->modesAbove && film->countsAbove && lines && line && beginBitmap(bitmap, film->width, film->height)) {
        uint8_t *memory = film->memory;
        for (int plane = 0; plane < 3; plane++) { // what is above the picture and to the left of it
            int size = plane ? 8 : 16, rowBytes = film->rowBytes[plane];
            memset(memory, 127, (size_t)rowBytes);
            film->planes[plane] = memory + rowBytes + 1;
            for (int y = 0; y < film->down * size; y++) film->planes[plane][y * rowBytes - 1] = 129;
            memory += sizes[plane];
        }
        for (int row = 0; row < film->down; row++) {
            memset(film->modesLeft, 0, 4);
            memset(film->countsLeft, 0, 9);
            for (int column = 0; column < film->across; column++) makeFilmBlock(film, &in, &film->parts[row & (film->partCount - 1)], column, row, skipChance);
            uint8_t *end = film->planes[0] + (size_t)(row * 16 + 15) * (size_t)film->rowBytes[0] + film->across * 16;
            memset(end, end[-1], 4);
        }
        smoothFilm(film);
        Plane planes[3];
        for (int plane = 0; plane < 3; plane++) planes[plane] = (Plane){ film->planes[plane], plane ? (film->width + 1) / 2 : film->width, plane ? (film->height + 1) / 2 : film->height, film->rowBytes[plane] };
        for (int y = 0; y < film->height; y++) {
            const uint8_t *light = film->planes[0] + (size_t)y * (size_t)film->rowBytes[0], *clear = alpha && y < alphaHeight ? alpha + (size_t)y * (size_t)alphaWidth : NULL;
            for (int color = 0; color < 2; color++) stretchRow(&planes[1 + color], y, film->width, 2, 1, 2, 1, lines + color * film->width);
            for (int x = 0; x < film->width; x++) line[x] = filmColor(light[x], lines[x], lines[film->width + x]) | (uint32_t)(clear && x < alphaWidth ? clear[x] : 255) << 24;
            addRow(bitmap, line);
        }
        endBitmap(bitmap);
        isRead = 1;
    }
    free(film->memory); free(film->edges); free(film->modesAbove); free(film->countsAbove);
    free(film); free(lines); free(line);
    return isRead;
}

// MARK: - The file

// How much is seen of each pixel, for the kind that is not lossless. To be freed.
static uint8_t *readAlpha(const uint8_t *bytes, size_t length, int width, int height) {
    size_t count = (size_t)width * (size_t)height;
    uint8_t *alpha = length > 1 ? malloc(count) : NULL;
    if (!alpha) return NULL;
    if ((bytes[0] & 3) == 0) { memset(alpha, 255, count); memcpy(alpha, bytes + 1, length - 1 < count ? length - 1 : count); }
    else {
        BitReader in = { bytes + 1, bytes + length, 0, 0, 0 };
        uint32_t *pixels = readLossless(&in, width, height);
        if (!pixels) { free(alpha); return NULL; }
        for (size_t index = 0; index < count; index++) alpha[index] = (uint8_t)(pixels[index] >> 8);
        free(pixels);
    }
    int filter = bytes[0] >> 2 & 3;
    for (int y = 0; filter && y < height; y++) for (int x = 0; x < width; x++) {
        uint8_t *at = alpha + (size_t)y * (size_t)width + x;
        int left = x ? at[-1] : 0, above = y ? at[-width] : 0;
        int guess = !x ? above : !y || filter == 1 ? left : filter == 2 ? above : toByte(left + above - at[-width - 1]);
        *at = (uint8_t)(*at + guess);
    }
    return alpha;
}

static uint32_t littleWord(const uint8_t *bytes) { return (uint32_t)bytes[3] << 24 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[1] << 8 | bytes[0]; }

int readWebp(const uint8_t *bytes, size_t length, Bitmap *bitmap) {
    uint8_t *alpha = NULL;
    int width = 0, height = 0, isRead = 0;
    for (size_t place = 12; place + 8 <= length && !isRead;) {
        size_t size = littleWord(bytes + place + 4);
        const uint8_t *kind = bytes + place, *data = kind + 8;
        if (size > length - place - 8) size = length - place - 8;
        if (memcmp(kind, "VP8X", 4) == 0 && size >= 10) {
            width = (int)(littleWord(data + 3) >> 8) + 1;
            height = (data[7] | data[8] << 8 | data[9] << 16) + 1;
        } else if (memcmp(kind, "ANMF", 4) == 0 && size >= 16) { // the first picture of a moving one
            width = (int)(littleWord(data + 5) >> 8) + 1;
            height = (data[9] | data[10] << 8 | data[11] << 16) + 1;
            place += 24;
            continue;
        } else if (memcmp(kind, "ALPH", 4) == 0 && !alpha && width && (double)width * height <= LARGEST_CANVAS) alpha = readAlpha(data, size, width, height);
        else if (memcmp(kind, "VP8 ", 4) == 0) { isRead = readFilm(data, size, alpha, width, height, bitmap); break; }
        else if (memcmp(kind, "VP8L", 4) == 0) {
            if (size < 5 || data[0] != 0x2F) break;
            BitReader in = { data + 1, data + size, 0, 0, 0 };
            int wide = (int)takeBits(&in, 14) + 1, high = (int)takeBits(&in, 14) + 1, hasAlpha = (int)takeBits(&in, 1);
            if (takeBits(&in, 3) || (double)wide * high > LARGEST_CANVAS) break;
            uint32_t *pixels = readLossless(&in, wide, high);
            if (pixels && beginBitmap(bitmap, wide, high)) {
                if (!hasAlpha) for (size_t index = 0; index < (size_t)wide * (size_t)high; index++) pixels[index] |= 0xFF000000;
                for (int y = 0; y < high; y++) addRow(bitmap, pixels + (size_t)y * (size_t)wide);
                endBitmap(bitmap);
                isRead = 1;
            }
            free(pixels);
            break;
        }
        place += 8 + size + (size & 1);
    }
    free(alpha);
    return isRead;
}
