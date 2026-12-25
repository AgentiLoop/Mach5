// JPEG (ITU T.81): the usual kinds, those that come all at once and those that become sharper
// bit by bit. First all numbers of the picture are gathered, then it is made of them.
#include <stdlib.h>
#include <string.h>
#include "Bitmap.h"
#include "Together.h"

#define JPEG_FAST 9

typedef struct { uint8_t lengths[256], symbols[256]; int32_t limits[18]; int offsets[17]; uint16_t fast[1 << JPEG_FAST]; int isThere; } JpegCode;    // fast: symbol and length

typedef struct {
    int name, across, down, steps;          // how often in a unit of the picture; which table of steps
    int blocksAcross, blocksDown;           // that belong to the picture
    int storedAcross, storedDown;           // with those that fill its last units
    int16_t *numbers;                       // 64 for a block
    int steady;                             // the last average
    const JpegCode *steadyCode, *otherCode;
} Component;

typedef struct {
    const uint8_t *at, *end;
    uint32_t bits;                          // the next ones at the top
    int count, isAtMarker;
    int width, height, isProgressive, componentCount, mostAcross, mostDown;
    Component components[4];
    uint16_t steps[4][64];
    JpegCode codes[2][4];
    int restart, run;                       // units from one new start to the next; blocks with nothing more to come
    int isAdobe, transform, turn;
} Jpeg;

static const uint8_t zigzag[80] = { // and a few more, for damaged ones
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63
};

// MARK: - Bits

static void fill(Jpeg *jpeg) {
    while (jpeg->count <= 24) {
        uint32_t byte = 0;
        if (!jpeg->isAtMarker && jpeg->at < jpeg->end) {
            byte = *jpeg->at;
            if (byte != 0xFF) jpeg->at++;
            else if (jpeg->at + 1 < jpeg->end && jpeg->at[1] == 0) jpeg->at += 2;
            else { jpeg->isAtMarker = 1; byte = 0; }
        } else jpeg->isAtMarker = 1;
        jpeg->bits |= byte << (24 - jpeg->count);
        jpeg->count += 8;
    }
}

static int take(Jpeg *jpeg, int count) {
    if (!count) return 0;
    if (jpeg->count < count) fill(jpeg);
    int value = (int)(jpeg->bits >> (32 - count));
    jpeg->bits <<= count;
    jpeg->count -= count;
    return value;
}

// A number with a sign, of that many bits.
static int takeNumber(Jpeg *jpeg, int count) {
    int value = take(jpeg, count);
    return count && value < 1 << (count - 1) ? value - (1 << count) + 1 : value;
}

static int takeCoded(Jpeg *jpeg, const JpegCode *code) {
    if (jpeg->count < 16) fill(jpeg);
    unsigned known = code->fast[jpeg->bits >> (32 - JPEG_FAST)];
    if (known) { jpeg->bits <<= known & 15; jpeg->count -= known & 15; return (int)(known >> 4); }
    int32_t value = (int32_t)(jpeg->bits >> 16);
    int length = 1;
    while (length <= 16 && value >= code->limits[length]) length++;
    if (length > 16) { jpeg->bits <<= 16; jpeg->count -= 16; return 0; }
    jpeg->bits <<= length;
    jpeg->count -= length;
    return code->symbols[(code->offsets[length] + (value >> (16 - length))) & 255];
}

static void makeJpegCode(JpegCode *code, const uint8_t *counts, const uint8_t *symbols, int symbolCount) {
    memset(code, 0, sizeof *code);
    memcpy(code->symbols, symbols, (size_t)symbolCount);
    code->isThere = 1;
    for (int length = 1, value = 0, place = 0; length <= 16; length++, value *= 2) {
        code->offsets[length] = place - value;
        for (int index = 0; index < counts[length - 1] && place < symbolCount; index++, value++, place++) {
            if (length > JPEG_FAST) continue;
            int first = value << (JPEG_FAST - length), last = first + (1 << (JPEG_FAST - length));
            for (; first < last && first < 1 << JPEG_FAST; first++) code->fast[first] = (uint16_t)(symbols[place] << 4 | length);
        }
        code->limits[length] = value << (16 - length);
    }
}

// MARK: - Numbers of a block

static void readWhole(Jpeg *jpeg, Component *component, int16_t *block) {
    component->steady += takeNumber(jpeg, takeCoded(jpeg, component->steadyCode) & 15);
    block[0] = (int16_t)component->steady;
    for (int index = 1; index < 64; index++) {
        int symbol = takeCoded(jpeg, component->otherCode), size = symbol & 15, zeros = symbol >> 4;
        if (!size) { if (zeros < 15) break; index += 15; continue; }
        index += zeros;
        block[zigzag[index]] = (int16_t)takeNumber(jpeg, size);
    }
}

static void readFirst(Jpeg *jpeg, Component *component, int16_t *block, int from, int to, int shift) {
    if (!from) {
        component->steady += takeNumber(jpeg, takeCoded(jpeg, component->steadyCode) & 15);
        block[0] = (int16_t)((uint32_t)component->steady << shift);
        return;
    }
    if (jpeg->run) { jpeg->run--; return; }
    for (int index = from; index <= to; index++) {
        int symbol = takeCoded(jpeg, component->otherCode), size = symbol & 15, zeros = symbol >> 4;
        if (!size) {
            if (zeros < 15) { jpeg->run = (1 << zeros) - 1 + take(jpeg, zeros); break; }
            index += 15;
            continue;
        }
        index += zeros;
        block[zigzag[index]] = (int16_t)((uint32_t)takeNumber(jpeg, size) << shift);
    }
}

// One more bit for numbers that are there already.
static void sharpen(Jpeg *jpeg, int16_t *number, int bit) {
    if (take(jpeg, 1) && !(*number & bit)) *number = (int16_t)(*number + (*number < 0 ? -bit : bit));
}

static void readMore(Jpeg *jpeg, Component *component, int16_t *block, int from, int to, int shift) {
    int bit = 1 << shift, index = from;
    if (!from) { if (take(jpeg, 1)) block[0] = (int16_t)(block[0] | bit); return; }
    if (!jpeg->run) {
        for (; index <= to; index++) {
            int symbol = takeCoded(jpeg, component->otherCode), zeros = symbol >> 4, added = 0;
            if (symbol & 15) added = take(jpeg, 1) ? bit : -bit;
            else if (zeros < 15) { jpeg->run = (1 << zeros) + take(jpeg, zeros); break; }
            for (; index <= to; index++) {
                int16_t *number = &block[zigzag[index]];
                if (*number) sharpen(jpeg, number, bit);
                else if (!zeros--) { if (added) *number = (int16_t)added; break; }
            }
        }
    }
    if (jpeg->run) {
        for (; index <= to; index++) if (block[zigzag[index]]) sharpen(jpeg, &block[zigzag[index]], bit);
        jpeg->run--;
    }
}

// MARK: - The parts of the file

static int readFrame(Jpeg *jpeg, const uint8_t *data, size_t size) {
    if (size < 6 || data[0] != 8 || jpeg->componentCount) return 0;
    jpeg->height = data[1] << 8 | data[2];
    jpeg->width = data[3] << 8 | data[4];
    int count = data[5];
    double numbers = 0;
    if ((count != 1 && count != 3 && count != 4) || size < 6 + (size_t)count * 3 || !jpeg->width || !jpeg->height) return 0;
    jpeg->mostAcross = jpeg->mostDown = 1;
    for (int index = 0; index < count; index++) {
        Component *component = &jpeg->components[index];
        const uint8_t *from = data + 6 + index * 3;
        component->name = from[0]; component->across = from[1] >> 4; component->down = from[1] & 15; component->steps = from[2] & 3;
        if (component->across < 1 || component->across > 4 || component->down < 1 || component->down > 4) return 0;
        if (component->across > jpeg->mostAcross) jpeg->mostAcross = component->across;
        if (component->down > jpeg->mostDown) jpeg->mostDown = component->down;
    }
    int unitsAcross = (jpeg->width + jpeg->mostAcross * 8 - 1) / (jpeg->mostAcross * 8), unitsDown = (jpeg->height + jpeg->mostDown * 8 - 1) / (jpeg->mostDown * 8);
    for (int index = 0; index < count; index++) {
        Component *component = &jpeg->components[index];
        component->blocksAcross = ((jpeg->width * component->across + jpeg->mostAcross - 1) / jpeg->mostAcross + 7) / 8;
        component->blocksDown = ((jpeg->height * component->down + jpeg->mostDown - 1) / jpeg->mostDown + 7) / 8;
        component->storedAcross = unitsAcross * component->across;
        component->storedDown = unitsDown * component->down;
        numbers += (double)component->storedAcross * component->storedDown * 64;
    }
    if (numbers > 75e6) return 0;
    for (int index = 0; index < count; index++) {
        Component *component = &jpeg->components[index];
        component->numbers = calloc((size_t)component->storedAcross * (size_t)component->storedDown, 64 * sizeof(int16_t));
        if (!component->numbers) return 0;
    }
    jpeg->componentCount = count;
    return 1;
}

static void readScan(Jpeg *jpeg, const uint8_t *data, size_t size) {
    int count = size ? data[0] : 0;
    Component *used[4];
    if (count < 1 || count > 4 || size < (size_t)count * 2 + 4) return;
    int from = data[1 + count * 2], to = data[2 + count * 2], shift = data[3 + count * 2] & 15, isMore = data[3 + count * 2] >> 4;
    if (!jpeg->isProgressive) { from = shift = isMore = 0; to = 63; }
    if (from > to || to > 63 || shift > 13 || (from && count > 1)) return;
    for (int index = 0; index < count; index++) {
        used[index] = NULL;
        for (int which = 0; which < jpeg->componentCount; which++) if (jpeg->components[which].name == data[1 + index * 2]) used[index] = &jpeg->components[which];
        if (!used[index]) return;
        used[index]->steadyCode = &jpeg->codes[0][data[2 + index * 2] >> 4 & 3];
        used[index]->otherCode = &jpeg->codes[1][data[2 + index * 2] & 3];
        used[index]->steady = 0;
        if ((!from && !isMore && !used[index]->steadyCode->isThere) || (to && !used[index]->otherCode->isThere)) return;
    }
    jpeg->bits = 0;
    jpeg->count = jpeg->isAtMarker = jpeg->run = 0;
    // One component alone comes block by block, several in units of the picture.
    int isAlone = count == 1, across = isAlone ? used[0]->blocksAcross : used[0]->storedAcross / used[0]->across, down = isAlone ? used[0]->blocksDown : used[0]->storedDown / used[0]->down;
    int untilStart = jpeg->restart;
    for (int unit = 0; unit < across * down; unit++) {
        if (jpeg->restart && !untilStart--) {
            untilStart = jpeg->restart - 1;
            jpeg->bits = 0;
            jpeg->count = jpeg->isAtMarker = jpeg->run = 0;
            if (jpeg->end - jpeg->at >= 2 && jpeg->at[0] == 0xFF && jpeg->at[1] >= 0xD0 && jpeg->at[1] <= 0xD7) jpeg->at += 2;
            for (int index = 0; index < count; index++) used[index]->steady = 0;
        }
        if (jpeg->isAtMarker && jpeg->at >= jpeg->end) return;      // nothing more will come
        for (int index = 0; index < count; index++) {
            Component *component = used[index];
            for (int y = 0; y < (isAlone ? 1 : component->down); y++) for (int x = 0; x < (isAlone ? 1 : component->across); x++) {
                size_t row = (size_t)(isAlone ? unit / across : unit / across * component->down + y), column = (size_t)(isAlone ? unit % across : unit % across * component->across + x);
                int16_t *block = component->numbers + (row * (size_t)component->storedAcross + column) * 64;
                if (!jpeg->isProgressive) readWhole(jpeg, component, block);
                else if (isMore) readMore(jpeg, component, block, from, to, shift);
                else readFirst(jpeg, component, block, from, to, shift);
            }
        }
    }
}

// Which way up a camera was held (Exif).
static int readTurn(const uint8_t *data, size_t size) {
    if (size < 20 || memcmp(data, "Exif\0\0", 6) != 0) return 1;
    data += 6; size -= 6;
    int isLittle = data[0] == 'I';
#define WORD(place) (isLittle ? data[place] | data[(place) + 1] << 8 : data[place] << 8 | data[(place) + 1])
    size_t high = (size_t)WORD(isLittle ? 6 : 4), low = (size_t)WORD(isLittle ? 4 : 6), place = high << 16 | low;
    if (high > 255) return 1;
    if (place + 2 > size) return 1;
    int count = WORD(place);
    for (place += 2; count-- && place + 12 <= size; place += 12) if (WORD(place) == 0x112) { int turn = WORD(place + 8); return turn >= 1 && turn <= 8 ? turn : 1; }
#undef WORD
    return 1;
}

static void readSteps(Jpeg *jpeg, const uint8_t *data, size_t size) {
    while (size >= 65) {
        int isWide = data[0] >> 4, table = data[0] & 3;
        size_t used = isWide ? 129 : 65;
        if (size < used) return;
        for (int index = 0; index < 64; index++) jpeg->steps[table][zigzag[index]] = (uint16_t)(isWide ? data[1 + index * 2] << 8 | data[2 + index * 2] : data[1 + index]);
        data += used; size -= used;
    }
}

static void readJpegCodes(Jpeg *jpeg, const uint8_t *data, size_t size) {
    while (size >= 17) {
        int count = 0;
        for (int index = 0; index < 16; index++) count += data[1 + index];
        if (count > 256 || size < 17 + (size_t)count) return;
        makeJpegCode(&jpeg->codes[data[0] >> 4 & 1][data[0] & 3], data + 1, data + 17, count);
        data += 17 + count; size -= 17 + (size_t)count;
    }
}

// MARK: - From numbers to pixels

// The waves a block consists of, added up: eight at a time, first down and then across. Calculated
// with 13 bits after the point; damaged numbers may run over, which does no harm.
#define FIXED(number) ((uint32_t)(int32_t)((number) * 8192 + ((number) < 0 ? -0.5 : 0.5)))
static void addWaves(const int32_t in[8], uint32_t even[4], uint32_t odd[4]) {
    uint32_t n0 = (uint32_t)in[0], n1 = (uint32_t)in[1], n2 = (uint32_t)in[2], n3 = (uint32_t)in[3], n4 = (uint32_t)in[4], n5 = (uint32_t)in[5], n6 = (uint32_t)in[6], n7 = (uint32_t)in[7];
    uint32_t sum = (n0 + n4) << 13, difference = (n0 - n4) << 13, outer = n2 * FIXED(1.306562965) + n6 * FIXED(0.541196100), inner = n2 * FIXED(0.541196100) - n6 * FIXED(1.306562965);
    even[0] = sum + outer; even[1] = difference + inner; even[2] = difference - inner; even[3] = sum - outer;
    odd[0] = n1 * FIXED(1.387039845) + n3 * FIXED(1.175875602) + n5 * FIXED(0.785694958) + n7 * FIXED(0.275899379);
    odd[1] = n1 * FIXED(1.175875602) - n3 * FIXED(0.275899379) - n5 * FIXED(1.387039845) - n7 * FIXED(0.785694958);
    odd[2] = n1 * FIXED(0.785694958) - n3 * FIXED(1.387039845) + n5 * FIXED(0.275899379) + n7 * FIXED(1.175875602);
    odd[3] = n1 * FIXED(0.275899379) - n3 * FIXED(0.785694958) + n5 * FIXED(1.175875602) - n7 * FIXED(1.387039845);
}

static void makeBlock(const int16_t *numbers, const uint16_t *steps, uint8_t *to, int rowBytes) {
    int32_t middle[64], in[8];
    uint32_t even[4], odd[4];
    int isFlat = 1;
    for (int index = 1; index < 64 && isFlat; index++) isFlat = !numbers[index];
    if (isFlat) {
        uint8_t level = toByte(((numbers[0] * steps[0] + 4) >> 3) + 128);
        for (int y = 0; y < 8; y++) memset(to + y * rowBytes, level, 8);
        return;
    }
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) in[y] = numbers[y * 8 + x] * steps[y * 8 + x];
        addWaves(in, even, odd);
        for (int y = 0; y < 4; y++) {
            middle[y * 8 + x] = (int32_t)(even[y] + odd[y] + 1024) >> 11;
            middle[(7 - y) * 8 + x] = (int32_t)(even[y] - odd[y] + 1024) >> 11;
        }
    }
    for (int y = 0; y < 8; y++, to += rowBytes) {
        addWaves(middle + y * 8, even, odd);
        for (int x = 0; x < 4; x++) {
            to[x] = toByte(((int32_t)(even[x] + odd[x] + (1u << 17)) >> 18) + 128);
            to[7 - x] = toByte(((int32_t)(even[x] - odd[x] + (1u << 17)) >> 18) + 128);
        }
    }
}

static uint32_t colorFrom(int light, int blue, int red) { // of brightness and two differences of color
    blue -= 128; red -= 128;
    return (uint32_t)toByte(light + ((red * 91881 + 32768) >> 16)) << 16 | (uint32_t)toByte(light - ((blue * 22554 + red * 46802 + 32767) >> 16)) << 8 | toByte(light + ((blue * 116130 + 32768) >> 16));
}

typedef struct { const Component *component; const uint16_t *steps; uint8_t *to; } BlockMaking;
static void makeBlockRows(void *context, int from, int until) {
    const BlockMaking *all = context;
    const Component *component = all->component;
    int rowBytes = component->storedAcross * 8;
    for (int y = from; y < until; y++) for (int x = 0; x < component->blocksAcross; x++)
        makeBlock(component->numbers + ((size_t)y * (size_t)component->storedAcross + (size_t)x) * 64, all->steps, all->to + (size_t)y * 8 * (size_t)rowBytes + x * 8, rowBytes);
}

#define ROWS_TOGETHER 32
typedef struct { const Jpeg *jpeg; const Plane *planes; uint8_t *lines; uint32_t *rows; int first, isRGB; } Coloring;      // first: the row that `lines` and `rows` begin with
static void colorRows(void *context, int from, int until) {
    const Coloring *all = context;
    const Jpeg *jpeg = all->jpeg;
    const Component *parts = jpeg->components;
    int count = jpeg->componentCount, isRGB = all->isRGB;
    for (int y = from; y < until; y++) {
        uint32_t *row = all->rows + (size_t)(y - all->first) * (size_t)jpeg->width;
        uint8_t *lines = all->lines + (size_t)(y - all->first) * (size_t)jpeg->width * 4;
        const uint8_t *first = lines, *second = lines + jpeg->width, *third = second + jpeg->width, *fourth = third + jpeg->width;
        for (int index = 0; index < count; index++) stretchRow(&all->planes[index], y, jpeg->width, jpeg->mostAcross, parts[index].across, jpeg->mostDown, parts[index].down, lines + index * jpeg->width);
        for (int x = 0; x < jpeg->width; x++) {
            uint32_t color = count == 1 ? first[x] * 0x10101u : isRGB || (count == 4 && jpeg->transform != 2) ? (uint32_t)first[x] << 16 | (uint32_t)second[x] << 8 | third[x] : colorFrom(first[x], second[x], third[x]);
            if (count == 4) { // inks for print; Adobe's are written the other way round
                uint32_t black = fourth[x], light = 0;
                if (!jpeg->isAdobe) { color = ~color & 0xFFFFFF; black = 255 - black; }
                for (int shift = 0; shift < 24; shift += 8) light |= ((color >> shift & 255) * black + 127) / 255 << shift;
                color = light;
            }
            row[x] = 0xFF000000 | color;
        }
    }
}

static int makePicture(Jpeg *jpeg, Bitmap *bitmap) {
    Plane planes[4] = { { 0 } };
    uint8_t *memory[4] = { NULL }, *lines = malloc((size_t)jpeg->width * 4 * ROWS_TOGETHER);
    uint32_t *rows = malloc((size_t)jpeg->width * ROWS_TOGETHER * sizeof *rows);
    int count = jpeg->componentCount, isMade = lines && rows;
    for (int index = 0; index < count && isMade; index++) {
        Component *component = &jpeg->components[index];
        int rowBytes = component->storedAcross * 8;
        memory[index] = malloc((size_t)rowBytes * (size_t)component->storedDown * 8);
        if (!memory[index]) { isMade = 0; break; }
        doRows(makeBlockRows, &(BlockMaking){ component, jpeg->steps[component->steps], memory[index] }, 0, component->blocksDown, component->blocksAcross * 200);
        free(component->numbers);
        component->numbers = NULL;
        planes[index] = (Plane){ memory[index], (jpeg->width * component->across + jpeg->mostAcross - 1) / jpeg->mostAcross, (jpeg->height * component->down + jpeg->mostDown - 1) / jpeg->mostDown, rowBytes };
    }
    if (isMade && beginBitmap(bitmap, jpeg->width, jpeg->height)) {
        const Component *parts = jpeg->components;
        int isRGB = count == 3 && ((jpeg->isAdobe && !jpeg->transform) || (!jpeg->isAdobe && parts[0].name == 'R' && parts[1].name == 'G' && parts[2].name == 'B'));
        for (int y = 0; y < jpeg->height; y += ROWS_TOGETHER) {
            int end = y + ROWS_TOGETHER < jpeg->height ? y + ROWS_TOGETHER : jpeg->height;
            doRows(colorRows, &(Coloring){ jpeg, planes, lines, rows, y, isRGB }, y, end, jpeg->width * 6);
            for (int row = y; row < end; row++) addRow(bitmap, rows + (size_t)(row - y) * (size_t)jpeg->width);
        }
        endBitmap(bitmap);
    } else isMade = 0;
    for (int index = 0; index < 4; index++) free(memory[index]);
    free(lines); free(rows);
    return isMade;
}

static void turnPicture(Bitmap *bitmap, int turn) {
    int columns = bitmap->columns, rows = bitmap->rows, isLying = turn > 4, wide = isLying ? rows : columns, high = isLying ? columns : rows;
    uint32_t *turned = turn > 1 ? malloc((size_t)columns * (size_t)rows * sizeof *turned) : NULL;
    if (!turned) return;
    int fromRight = turn == 2 || turn == 3 || turn == 7 || turn == 8, fromBottom = turn == 3 || turn == 4 || turn == 6 || turn == 7;
    for (int y = 0; y < high; y++) for (int x = 0; x < wide; x++) {
        int column = isLying ? y : x, row = isLying ? x : y;
        if (fromRight) column = columns - 1 - column;
        if (fromBottom) row = rows - 1 - row;
        turned[(size_t)y * (size_t)wide + (size_t)x] = bitmap->pixels[(size_t)row * (size_t)columns + (size_t)column];
    }
    free(bitmap->pixels);
    bitmap->pixels = turned;
    bitmap->columns = wide; bitmap->rows = high;
    if (isLying) { int width = bitmap->width; bitmap->width = bitmap->height; bitmap->height = width; }
}

int readJpeg(const uint8_t *bytes, size_t length, Bitmap *bitmap) {
    Jpeg *jpeg = calloc(1, sizeof *jpeg);
    int isRead = 0, hasScan = 0;
    if (!jpeg) return 0;
    jpeg->at = bytes + 2;
    jpeg->end = bytes + length;
    jpeg->turn = 1;
    while (jpeg->end - jpeg->at >= 4) {
        if (jpeg->at[0] != 0xFF || jpeg->at[1] == 0 || jpeg->at[1] == 0xFF || (jpeg->at[1] >= 0xD0 && jpeg->at[1] <= 0xD8)) { jpeg->at++; continue; }     // to the next marker
        int marker = jpeg->at[1];
        if (marker == 0xD9) break;
        size_t size = (size_t)(jpeg->at[2] << 8 | jpeg->at[3]);
        const uint8_t *data = jpeg->at + 4;
        if (size < 2 || size > (size_t)(jpeg->end - jpeg->at) - 2) break;
        jpeg->at += size + 2;
        size -= 2;
        if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) { jpeg->isProgressive = marker == 0xC2; if (!readFrame(jpeg, data, size)) break; }
        else if (marker == 0xC4) readJpegCodes(jpeg, data, size);
        else if (marker > 0xC2 && marker < 0xD0 && marker != 0xC8 && marker != 0xCC) break;        // kinds nobody uses
        else if (marker == 0xDB) readSteps(jpeg, data, size);
        else if (marker == 0xDD && size >= 2) jpeg->restart = data[0] << 8 | data[1];
        else if (marker == 0xE1) { if (jpeg->turn == 1) jpeg->turn = readTurn(data, size); }
        else if (marker == 0xEE && size >= 12 && memcmp(data, "Adobe", 5) == 0) { jpeg->isAdobe = 1; jpeg->transform = data[11]; }
        else if (marker == 0xDA && jpeg->componentCount) { readScan(jpeg, data, size); hasScan = 1; }
    }
    if (hasScan) isRead = makePicture(jpeg, bitmap);
    if (isRead) turnPicture(bitmap, jpeg->turn);
    for (int index = 0; index < 4; index++) free(jpeg->components[index].numbers);
    free(jpeg);
    return isRead;
}
