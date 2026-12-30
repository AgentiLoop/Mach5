// The codes are those of ISO/IEC 13818-2, tables B.1 to B.15.
#include <string.h>
#include "Ipu.h"

enum { HasError = 1 << 14, IsAtStart = 1 << 15, OtherScan = 1 << 20, OtherCodes = 1 << 21, CurvedScale = 1 << 22, IsMpeg1 = 1 << 23 };
enum { Bad = -10000 };

// MARK: - Bits

typedef struct { Ipu *ipu; uint32_t at; int isShort; } Bits;
static uint32_t look(Bits *bits, uint32_t count) { // the next ones, without taking them
    uint32_t end = bits->at + count, value = 0;
    if (end > bits->ipu->inCount * 128) { bits->isShort = 1; return 0; }
    for (uint32_t at = bits->at; at < end;) {
        uint32_t left = 8 - (at & 7), some = end - at < left ? end - at : left;
        value = value << some | (uint32_t)(bits->ipu->in[at >> 3] >> (left - some) & ((1u << some) - 1));
        at += some;
    }
    return value;
}
static uint32_t lookFar(Bits *bits, uint32_t count) { // zeros where nothing has come yet: a code may end before
    uint32_t there = bits->ipu->inCount * 128 - bits->at;
    return there >= count ? look(bits, count) : look(bits, there) << (count - there);
}
static uint32_t take(Bits *bits, uint32_t count) { uint32_t value = look(bits, count); bits->at += count; return value; }

// MARK: - Codes

typedef struct { uint16_t code; uint8_t length; int8_t run; int8_t value; } Code;      // of coefficients the sign comes behind it
#define END (-1)
#define ESCAPE (-2)
#define SHARED \
    { 0x1, 6, ESCAPE, 0 }, { 0x1C, 12, 3, 3 }, { 0x12, 12, 4, 3 }, { 0x1E, 12, 6, 2 }, { 0x15, 12, 7, 2 }, { 0x11, 12, 8, 2 }, { 0x1F, 12, 17, 1 }, { 0x1A, 12, 18, 1 }, { 0x19, 12, 19, 1 }, { 0x17, 12, 20, 1 }, { 0x16, 12, 21, 1 }, \
    { 0x16, 13, 1, 6 }, { 0x15, 13, 1, 7 }, { 0x14, 13, 2, 5 }, { 0x13, 13, 3, 4 }, { 0x12, 13, 5, 3 }, { 0x11, 13, 9, 2 }, { 0x10, 13, 10, 2 }, { 0x1F, 13, 22, 1 }, { 0x1E, 13, 23, 1 }, { 0x1D, 13, 24, 1 }, { 0x1C, 13, 25, 1 }, { 0x1B, 13, 26, 1 }, \
    { 0x1F, 14, 0, 16 }, { 0x1E, 14, 0, 17 }, { 0x1D, 14, 0, 18 }, { 0x1C, 14, 0, 19 }, { 0x1B, 14, 0, 20 }, { 0x1A, 14, 0, 21 }, { 0x19, 14, 0, 22 }, { 0x18, 14, 0, 23 }, { 0x17, 14, 0, 24 }, { 0x16, 14, 0, 25 }, { 0x15, 14, 0, 26 }, { 0x14, 14, 0, 27 }, { 0x13, 14, 0, 28 }, { 0x12, 14, 0, 29 }, { 0x11, 14, 0, 30 }, { 0x10, 14, 0, 31 }, \
    { 0x18, 15, 0, 32 }, { 0x17, 15, 0, 33 }, { 0x16, 15, 0, 34 }, { 0x15, 15, 0, 35 }, { 0x14, 15, 0, 36 }, { 0x13, 15, 0, 37 }, { 0x12, 15, 0, 38 }, { 0x11, 15, 0, 39 }, { 0x10, 15, 0, 40 }, { 0x1F, 15, 1, 8 }, { 0x1E, 15, 1, 9 }, { 0x1D, 15, 1, 10 }, { 0x1C, 15, 1, 11 }, { 0x1B, 15, 1, 12 }, { 0x1A, 15, 1, 13 }, { 0x19, 15, 1, 14 }, \
    { 0x13, 16, 1, 15 }, { 0x12, 16, 1, 16 }, { 0x11, 16, 1, 17 }, { 0x10, 16, 1, 18 }, { 0x14, 16, 6, 3 }, { 0x1A, 16, 11, 2 }, { 0x19, 16, 12, 2 }, { 0x18, 16, 13, 2 }, { 0x17, 16, 14, 2 }, { 0x16, 16, 15, 2 }, { 0x15, 16, 16, 2 }, { 0x1F, 16, 27, 1 }, { 0x1E, 16, 28, 1 }, { 0x1D, 16, 29, 1 }, { 0x1C, 16, 30, 1 }, { 0x1B, 16, 31, 1 }
static const Code usual[] = { SHARED, { 2, 2, END, 0 }, { 3, 2, 0, 1 }, { 3, 3, 1, 1 }, { 4, 4, 0, 2 }, { 5, 4, 2, 1 }, { 5, 5, 0, 3 }, { 7, 5, 3, 1 }, { 6, 5, 4, 1 }, { 6, 6, 1, 2 }, { 7, 6, 5, 1 }, { 5, 6, 6, 1 }, { 4, 6, 7, 1 },
    { 6, 7, 0, 4 }, { 4, 7, 2, 2 }, { 7, 7, 8, 1 }, { 5, 7, 9, 1 }, { 0x26, 8, 0, 5 }, { 0x21, 8, 0, 6 }, { 0x25, 8, 1, 3 }, { 0x24, 8, 3, 2 }, { 0x27, 8, 10, 1 }, { 0x23, 8, 11, 1 }, { 0x22, 8, 12, 1 }, { 0x20, 8, 13, 1 },
    { 0xA, 10, 0, 7 }, { 0xC, 10, 1, 4 }, { 0xB, 10, 2, 3 }, { 0xF, 10, 4, 2 }, { 9, 10, 5, 2 }, { 0xE, 10, 14, 1 }, { 0xD, 10, 15, 1 }, { 8, 10, 16, 1 }, { 0x1D, 12, 0, 8 }, { 0x18, 12, 0, 9 }, { 0x13, 12, 0, 10 }, { 0x10, 12, 0, 11 }, { 0x1B, 12, 1, 5 }, { 0x14, 12, 2, 4 },
    { 0x1A, 13, 0, 12 }, { 0x19, 13, 0, 13 }, { 0x18, 13, 0, 14 }, { 0x17, 13, 0, 15 } };
static const Code others[] = { SHARED, { 6, 4, END, 0 }, { 2, 2, 0, 1 }, { 2, 3, 1, 1 }, { 6, 3, 0, 2 }, { 5, 5, 2, 1 }, { 7, 4, 0, 3 }, { 7, 5, 3, 1 }, { 6, 6, 4, 1 }, { 6, 5, 1, 2 }, { 7, 6, 5, 1 }, { 6, 7, 6, 1 }, { 4, 7, 7, 1 }, { 0x1C, 5, 0, 4 }, { 7, 7, 2, 2 }, { 5, 7, 8, 1 }, { 0x78, 7, 9, 1 },
    { 0x1D, 5, 0, 5 }, { 5, 6, 0, 6 }, { 0x79, 7, 1, 3 }, { 0x26, 8, 3, 2 }, { 0x7A, 7, 10, 1 }, { 0x21, 8, 11, 1 }, { 0x25, 8, 12, 1 }, { 0x24, 8, 13, 1 }, { 4, 6, 0, 7 }, { 0x27, 8, 1, 4 }, { 0xFC, 8, 2, 3 }, { 0xFD, 8, 4, 2 }, { 4, 9, 5, 2 }, { 5, 9, 14, 1 }, { 7, 9, 15, 1 }, { 0xD, 10, 16, 1 },
    { 0x7B, 7, 0, 8 }, { 0x7C, 7, 0, 9 }, { 0x23, 8, 0, 10 }, { 0x22, 8, 0, 11 }, { 0x20, 8, 1, 5 }, { 0xC, 10, 2, 4 }, { 0xFA, 8, 0, 12 }, { 0xFB, 8, 0, 13 }, { 0xFE, 8, 0, 14 }, { 0xFF, 8, 0, 15 } };
static const Code averages[2][12] = { { { 4, 3, 0, 0 }, { 0, 2, 0, 1 }, { 1, 2, 0, 2 }, { 5, 3, 0, 3 }, { 6, 3, 0, 4 }, { 0xE, 4, 0, 5 }, { 0x1E, 5, 0, 6 }, { 0x3E, 6, 0, 7 }, { 0x7E, 7, 0, 8 }, { 0xFE, 8, 0, 9 }, { 0x1FE, 9, 0, 10 }, { 0x1FF, 9, 0, 11 } },
    { { 0, 2, 0, 0 }, { 1, 2, 0, 1 }, { 2, 2, 0, 2 }, { 6, 3, 0, 3 }, { 0xE, 4, 0, 4 }, { 0x1E, 5, 0, 5 }, { 0x3E, 6, 0, 6 }, { 0x7E, 7, 0, 7 }, { 0xFE, 8, 0, 8 }, { 0x1FE, 9, 0, 9 }, { 0x3FE, 10, 0, 10 }, { 0x3FF, 10, 0, 11 } } };
static const Code patterns[] = { { 7, 3, 0, 60 }, { 0xD, 4, 0, 4 }, { 0xC, 4, 0, 8 }, { 0xB, 4, 0, 16 }, { 0xA, 4, 0, 32 }, { 0x13, 5, 0, 12 }, { 0x12, 5, 0, 48 }, { 0x11, 5, 0, 20 }, { 0x10, 5, 0, 40 }, { 0xF, 5, 0, 28 }, { 0xE, 5, 0, 44 }, { 0xD, 5, 0, 52 }, { 0xC, 5, 0, 56 }, { 0xB, 5, 0, 1 }, { 0xA, 5, 0, 61 }, { 9, 5, 0, 2 }, { 8, 5, 0, 62 },
    { 0xF, 6, 0, 24 }, { 0xE, 6, 0, 36 }, { 0xD, 6, 0, 3 }, { 0xC, 6, 0, 63 }, { 0x17, 7, 0, 5 }, { 0x16, 7, 0, 9 }, { 0x15, 7, 0, 17 }, { 0x14, 7, 0, 33 }, { 0x13, 7, 0, 6 }, { 0x12, 7, 0, 10 }, { 0x11, 7, 0, 18 }, { 0x10, 7, 0, 34 },
    { 0x1F, 8, 0, 7 }, { 0x1E, 8, 0, 11 }, { 0x1D, 8, 0, 19 }, { 0x1C, 8, 0, 35 }, { 0x1B, 8, 0, 13 }, { 0x1A, 8, 0, 49 }, { 0x19, 8, 0, 21 }, { 0x18, 8, 0, 41 }, { 0x17, 8, 0, 14 }, { 0x16, 8, 0, 50 }, { 0x15, 8, 0, 22 }, { 0x14, 8, 0, 42 }, { 0x13, 8, 0, 15 }, { 0x12, 8, 0, 51 }, { 0x11, 8, 0, 23 }, { 0x10, 8, 0, 43 },
    { 0xF, 8, 0, 25 }, { 0xE, 8, 0, 37 }, { 0xD, 8, 0, 26 }, { 0xC, 8, 0, 38 }, { 0xB, 8, 0, 29 }, { 0xA, 8, 0, 45 }, { 9, 8, 0, 53 }, { 8, 8, 0, 57 }, { 7, 8, 0, 30 }, { 6, 8, 0, 46 }, { 5, 8, 0, 54 }, { 4, 8, 0, 58 }, { 7, 9, 0, 31 }, { 6, 9, 0, 47 }, { 5, 9, 0, 55 }, { 4, 9, 0, 59 }, { 3, 9, 0, 27 }, { 2, 9, 0, 39 }, { 1, 9, 0, 0 } };
static const Code steps[] = { { 1, 1, 0, 1 }, { 3, 3, 0, 2 }, { 2, 3, 0, 3 }, { 3, 4, 0, 4 }, { 2, 4, 0, 5 }, { 3, 5, 0, 6 }, { 2, 5, 0, 7 }, { 7, 7, 0, 8 }, { 6, 7, 0, 9 }, { 0xB, 8, 0, 10 }, { 0xA, 8, 0, 11 }, { 9, 8, 0, 12 }, { 8, 8, 0, 13 }, { 7, 8, 0, 14 }, { 6, 8, 0, 15 },
    { 0x17, 10, 0, 16 }, { 0x16, 10, 0, 17 }, { 0x15, 10, 0, 18 }, { 0x14, 10, 0, 19 }, { 0x13, 10, 0, 20 }, { 0x12, 10, 0, 21 }, { 0x23, 11, 0, 22 }, { 0x22, 11, 0, 23 }, { 0x21, 11, 0, 24 }, { 0x20, 11, 0, 25 }, { 0x1F, 11, 0, 26 }, { 0x1E, 11, 0, 27 }, { 0x1D, 11, 0, 28 }, { 0x1C, 11, 0, 29 }, { 0x1B, 11, 0, 30 }, { 0x1A, 11, 0, 31 }, { 0x19, 11, 0, 32 }, { 0x18, 11, 0, 33 },
    { 0xF, 11, 0, 34 }, { 8, 11, 0, 35 } };      // 34 fills, 35 is 33 and another code
static const Code motions[] = { { 1, 1, 0, 0 }, { 1, 2, 0, 1 }, { 1, 3, 0, 2 }, { 1, 4, 0, 3 }, { 3, 6, 0, 4 }, { 5, 7, 0, 5 }, { 4, 7, 0, 6 }, { 3, 7, 0, 7 }, { 0xB, 9, 0, 8 }, { 0xA, 9, 0, 9 }, { 9, 9, 0, 10 }, { 0x11, 10, 0, 11 }, { 0x10, 10, 0, 12 }, { 0xF, 10, 0, 13 }, { 0xE, 10, 0, 14 }, { 0xD, 10, 0, 15 }, { 0xC, 10, 0, 16 } };
// Of a macroblock: 1 it is all its own, 2 it has blocks, 4 it looks backwards, 8 forwards, 16 it has a scale.
static const Code kinds[3][11] = { { { 1, 1, 0, 1 }, { 1, 2, 0, 17 } }, { { 1, 1, 0, 10 }, { 1, 2, 0, 2 }, { 1, 3, 0, 8 }, { 3, 5, 0, 1 }, { 2, 5, 0, 26 }, { 1, 5, 0, 18 }, { 1, 6, 0, 17 } },
    { { 2, 2, 0, 12 }, { 3, 2, 0, 14 }, { 2, 3, 0, 4 }, { 3, 3, 0, 6 }, { 2, 4, 0, 8 }, { 3, 4, 0, 10 }, { 3, 5, 0, 1 }, { 2, 5, 0, 30 }, { 3, 6, 0, 26 }, { 2, 6, 0, 22 }, { 1, 6, 0, 17 } } };

typedef struct { int8_t run, value; uint8_t length; } Entry;
static Entry coefficients[2][65536];            // by the next 16 bits
static void makeEntries(void) {
    if (coefficients[0][0xFFFF].length) return;
    for (int other = 0; other < 2; other++) {
        const Code *table = other ? others : usual;
        size_t count = other ? sizeof others / sizeof others[0] : sizeof usual / sizeof usual[0];
        for (size_t index = 0; index < count; index++) {
            uint32_t rest = 16u - table[index].length;
            for (uint32_t low = 0; low < 1u << rest; low++) coefficients[other][(uint32_t)table[index].code << rest | low] = (Entry){ table[index].run, table[index].value, table[index].length };
        }
    }
}
static int find(Bits *bits, const Code *table, size_t count) {
    uint32_t next = lookFar(bits, 16);
    for (size_t index = 0; index < count && table[index].length; index++) if (next >> (16 - table[index].length) == table[index].code) { take(bits, table[index].length); return table[index].value; }
    if (bits->ipu->inCount * 128 - bits->at < 16) bits->isShort = 1;
    return Bad;
}
#define FIND(bits, table) find(bits, table, sizeof(table) / sizeof((table)[0]))

// MARK: - Blocks

static const uint8_t zigzag[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const uint8_t alternate[64] = { 0, 8, 16, 24, 1, 9, 2, 10, 17, 25, 32, 40, 48, 56, 57, 49, 41, 33, 26, 18, 3, 11, 4, 12, 19, 27, 34, 42, 50, 58, 35, 43, 51, 59, 20, 28, 5, 13, 6, 14, 21, 29, 36, 44, 52, 60, 37, 45, 53, 61, 22, 30, 7, 15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63 };

static void turnLine(const float *from, int step, float *to, int toStep) { // eight cosines, whose even and odd ones are added up apart
    static const float even[4][4] = { { 0.35355339f, 0.46193977f, 0.35355339f, 0.19134172f }, { 0.35355339f, 0.19134172f, -0.35355339f, -0.46193977f }, { 0.35355339f, -0.19134172f, -0.35355339f, 0.46193977f }, { 0.35355339f, -0.46193977f, 0.35355339f, -0.19134172f } };
    static const float odd[4][4] = { { 0.49039264f, 0.41573481f, 0.27778512f, 0.09754516f }, { 0.41573481f, -0.09754516f, -0.49039264f, -0.27778512f }, { 0.27778512f, -0.49039264f, 0.09754516f, 0.41573481f }, { 0.09754516f, -0.27778512f, 0.41573481f, -0.49039264f } };
    for (int n = 0; n < 4; n++) {
        float one = 0, other = 0;
        for (int k = 0; k < 4; k++) { one += from[2 * k * step] * even[n][k]; other += from[(2 * k + 1) * step] * odd[n][k]; }
        to[n * toStep] = one + other; to[(7 - n) * toStep] = one - other;
    }
}
static void turn(int *block, int isOwn) { // from frequencies to pixels
    float in[64], half[64], out[64];
    for (int index = 0; index < 64; index++) in[index] = (float)block[index];
    for (int row = 0; row < 8; row++) turnLine(in + row * 8, 1, half + row * 8, 1);
    for (int column = 0; column < 8; column++) turnLine(half + column, 8, out + column, 8);
    int least = isOwn ? 0 : -256;
    for (int index = 0; index < 64; index++) { int value = (int)(out[index] + 4096.5f) - 4096; block[index] = value < least ? least : value > 255 ? 255 : value; }
}
static int readBlock(Bits *bits, int number, int isOwn, int *block) { // 0: that is none
    Ipu *ipu = bits->ipu;
    const uint8_t *scan = ipu->control & OtherScan ? alternate : zigzag, *weights = ipu->weights[!isOwn];
    int at = 0, sum = 0, isOther = isOwn && ipu->control & OtherCodes, isFirst = !isOwn;
    memset(block, 0, 64 * sizeof *block);
    if (isOwn) {
        int color = number < 4 ? 0 : number - 3, size = find(bits, averages[color != 0], 12), precision = (int)(ipu->control >> 16 & 3);
        if (size == Bad) return 0;
        if (size) { int value = (int)take(bits, (uint32_t)size); ipu->before[color] += value >> (size - 1) ? value : value - (1 << size) + 1; }
        block[0] = ipu->before[color] * (8 >> precision);
        sum = block[0]; at = 1;
    }
    for (;;) {
        uint32_t next = lookFar(bits, 16);
        Entry entry;
        if (isFirst && next >> 15) entry = (Entry){ 0, 1, 1 }; else entry = coefficients[isOther][next];      // the first one of a difference cannot be the end
        isFirst = 0;
        if (!entry.length) { if (ipu->inCount * 128 - bits->at < 16) bits->isShort = 1; return 0; }
        take(bits, entry.length);
        if (entry.run == END) break;
        int run = entry.run, level, isNegative;
        if (run == ESCAPE) {
            run = (int)take(bits, 6);
            if (ipu->control & IsMpeg1) {
                level = (int)(int8_t)take(bits, 8);
                if (level == 0) level = (int)take(bits, 8); else if (level == -128) level = (int)take(bits, 8) - 256;
            } else level = (int)(take(bits, 12) << 20) >> 20;
            isNegative = level < 0;
            if (isNegative) level = -level;
        } else { level = entry.value; isNegative = (int)take(bits, 1); }
        if (bits->isShort) return 0;
        at += run;
        if (at > 63) return 0;
        int place = scan[at++], value = (isOwn ? 2 * level : 2 * level + 1) * weights[place] * (int)ipu->scale / 32;
        if (ipu->control & IsMpeg1 && value && !(value & 1)) value--;
        if (value > 2047 + isNegative) value = 2047 + isNegative;
        block[place] = isNegative ? -value : value;
        sum += block[place];
    }
    if (bits->isShort) return 0;
    if (!(ipu->control & IsMpeg1) && !(sum & 1)) block[63] ^= 1;
    turn(block, isOwn);
    return 1;
}
// Six blocks: pixels line by line, the brightness and then both colors.
static int readMacroblock(Bits *bits, uint32_t which, int isOwn, int isByFields, int16_t *to) {
    memset(to, 0, 384 * sizeof *to);
    for (int number = 0; number < 6; number++) {
        int block[64];
        if (!(which >> (5 - number) & 1)) continue;
        if (!readBlock(bits, number, isOwn, block)) return 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            int row = isByFields ? y * 2 + number / 2 : y + number / 2 * 8;
            to[number < 4 ? row * 16 + (number & 1) * 8 + x : 256 + (number - 4) * 64 + y * 8 + x] = (int16_t)block[y * 8 + x];
        }
    }
    return 1;
}

// MARK: - What goes out

static void give(Ipu *ipu, const void *bytes, uint32_t quads) {
    for (uint32_t index = 0; index < quads && ipu->outCount < IPU_OUT; index++) memcpy(ipu->out + (ipu->outFirst + ipu->outCount++) % IPU_OUT * 16, (const uint8_t *)bytes + index * 16, 16);
}
static uint32_t within(float value) { return value < 0 ? 0 : value > 255 ? 255 : (uint32_t)value; }
static uint32_t shortColor(uint32_t color) { return (color >> 3 & 0x1F) | (color >> 6 & 0x3E0) | (color >> 9 & 0x7C00) | ((color >> 24) == 0x40 ? 0x8000 : 0); }
static void giveColors(Ipu *ipu, const int16_t *from) {
    uint32_t colors[256];
    uint16_t shorts[256];
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        float light = (float)(from[y * 16 + x] - 16) * 1.164f + 0.5f, blue = (float)(from[256 + y / 2 * 8 + x / 2] - 128), red = (float)(from[320 + y / 2 * 8 + x / 2] - 128);
        uint32_t r = within(light + 1.596f * red), g = within(light - 0.391f * blue - 0.813f * red), b = within(light + 2.018f * blue), most = r > g ? r : g;
        if (b > most) most = b;
        uint32_t alpha = most < ipu->limits[0] ? 0 : most < ipu->limits[1] ? 0x40 : 0x80, color = r | g << 8 | b << 16;
        if (ipu->command >> 28 == 1 && ipu->command >> 25 & 1) color ^= 0x808080;
        colors[y * 16 + x] = color | alpha << 24;
        shorts[y * 16 + x] = (uint16_t)shortColor(colors[y * 16 + x]);
    }
    if (ipu->command >> 27 & 1) give(ipu, shorts, 32); else give(ipu, colors, 64);
}

// MARK: - Commands

static void setScale(Ipu *ipu, uint32_t number) {
    static const uint8_t curved[32] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20, 22, 24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112 };
    ipu->scale = ipu->control & CurvedScale ? curved[number & 31] : (number & 31) * 2;
}
static void resetAverages(Ipu *ipu) { ipu->before[0] = ipu->before[1] = ipu->before[2] = 128 << (ipu->control >> 16 & 3); }
static int endPicture(Bits *bits) { // what comes next; eight zeros are the beginning of a start code
    uint32_t next = look(bits, 8);
    if (bits->isShort) return 0;
    if (!next) { bits->at = (bits->at + 7) & ~7u; bits->ipu->control |= IsAtStart; }
    bits->ipu->top = lookFar(bits, 32);
    return 1;
}
// Does as much as there are bits for. `at` only moves over what is finished. 0: it needs more of them; -1: nobody has taken what is finished.
static int go(Ipu *ipu) {
    uint32_t command = ipu->command, option = command & 0x3F;
    Bits bits = { ipu, ipu->at, 0 };
    int16_t pixels[384];
    uint8_t bytes[384];
#define SKIP do { if (!ipu->step) { if (option) take(&bits, option); if (bits.isShort) return 0; ipu->at = bits.at; ipu->step = 1; } } while (0)
    switch (command >> 28) {
    case 1:         // macroblocks that are all their own, as colors
        SKIP;
        while (ipu->step < 100) {
            if (ipu->outCount + 64 > IPU_OUT) return -1;
            int before[3];
            uint32_t scale = ipu->scale;
            memcpy(before, ipu->before, sizeof before);
            bits = (Bits){ ipu, ipu->at, 0 };
            if (ipu->step == 2) { // how many macroblocks further the next one is
                uint32_t next = look(&bits, 8);
                if (bits.isShort) return 0;
                int step = next ? FIND(&bits, steps) : Bad;
                if (bits.isShort) return 0;
                if (step == Bad) { ipu->step = 100; break; }
                ipu->at = bits.at;
                if (step >= 34) continue;
                if (step > 1) resetAverages(ipu);
                ipu->step = 1;
                continue;
            }
            int kind = find(&bits, kinds[0], 2), isByFields = kind != Bad && command >> 24 & 1 ? (int)take(&bits, 1) : 0;
            if (kind == 17) setScale(ipu, take(&bits, 5));
            if (kind == Bad || !readMacroblock(&bits, 63, 1, isByFields, pixels)) {
                memcpy(ipu->before, before, sizeof before); ipu->scale = scale;
                if (bits.isShort) return 0;
                ipu->control |= HasError; ipu->step = 100;
                break;
            }
            giveColors(ipu, pixels);
            ipu->at = bits.at; ipu->step = 2;
        }
        bits = (Bits){ ipu, ipu->at, 0 };
        if (!endPicture(&bits)) return 0;
        ipu->at = bits.at;
        return 1;
    case 2: {       // one macroblock, as numbers
        int isOwn = command >> 27 & 1, before[3];
        SKIP;
        memcpy(before, ipu->before, sizeof before);
        if (ipu->step == 1) {
            if (command >> 26 & 1) resetAverages(ipu);
            setScale(ipu, command >> 16);
            int which = isOwn ? 63 : FIND(&bits, patterns);
            if (which == Bad || !readMacroblock(&bits, (uint32_t)which, isOwn, command >> 25 & 1, pixels)) {
                memcpy(ipu->before, before, sizeof before);
                if (bits.isShort) return 0;
                ipu->control |= HasError;
                return 1;
            }
            ipu->control = (ipu->control & ~0x3F00u) | (uint32_t)which << 8;
            give(ipu, pixels, 48);
            ipu->at = bits.at; ipu->step = 2;
        }
        if (!endPicture(&bits)) return 0;
        ipu->at = bits.at;
        return 1;
    }
    case 3: {       // one code
        int value = 0;
        SKIP;
        uint32_t start = bits.at;
        switch (command >> 26 & 3) {
        case 0: value = FIND(&bits, steps); break;
        case 1: { uint32_t kind = ipu->control >> 24 & 7; value = kind == 4 ? (int)take(&bits, 1) : kind >= 1 && kind <= 3 ? find(&bits, kinds[kind - 1], 11) : Bad; break; }
        case 2: value = FIND(&bits, motions); if (value > 0 && take(&bits, 1)) value = -value; break;
        case 3: if (take(&bits, 1)) value = take(&bits, 1) ? -1 : 1; break;
        }
        if (value == Bad && !bits.isShort) { ipu->data = 0; ipu->control |= HasError; return 1; }
        uint32_t end = bits.at;
        look(&bits, 32);
        if (bits.isShort) return 0;
        ipu->data = ((uint32_t)value & 0xFFFF) | (end - start) << 16; ipu->top = look(&bits, 32);
        ipu->at = end;
        return 1;
    }
    case 4:         // the next bits
        SKIP;
        ipu->data = look(&bits, 32);
        if (bits.isShort) return 0;
        ipu->top = ipu->data;
        return 1;
    case 5:         // weights, in the order in which a block's numbers come
        SKIP;
        for (int index = 0; index < 64; index++) bytes[index] = (uint8_t)take(&bits, 8);
        if (bits.isShort) return 0;
        for (int index = 0; index < 64; index++) ipu->weights[command >> 27 & 1][zigzag[index]] = bytes[index];
        ipu->at = bits.at;
        return 1;
    case 6:         // colors for pictures of 16
        for (int index = 0; index < 32; index++) bytes[index] = (uint8_t)take(&bits, 8);
        if (bits.isShort) return 0;
        memcpy(ipu->colors, bytes, 32);
        ipu->at = bits.at;
        return 1;
    case 7:         // macroblocks from brightness and color to red, green and blue
        while (ipu->step < (int)(command & 0x7FF)) {
            if (ipu->outCount + 64 > IPU_OUT) return -1;
            bits = (Bits){ ipu, ipu->at, 0 };
            for (int index = 0; index < 384; index++) pixels[index] = (int16_t)take(&bits, 8);
            if (bits.isShort) return 0;
            giveColors(ipu, pixels);
            ipu->at = bits.at; ipu->step++;
        }
        return 1;
    case 8:         // from 32 bits to 16, or to 16 colors
        while (ipu->step < (int)(command & 0x7FF)) {
            uint16_t shorts[256];
            uint8_t fours[128];
            if (ipu->outCount + 32 > IPU_OUT) return -1;
            bits = (Bits){ ipu, ipu->at, 0 };
            memset(fours, 0, sizeof fours);
            for (int index = 0; index < 256; index++) {
                uint32_t color = take(&bits, 8); color |= take(&bits, 8) << 8; color |= take(&bits, 8) << 16; color |= take(&bits, 8) << 24;
                shorts[index] = (uint16_t)shortColor(color);
                int nearest = 0, least = 1 << 30;
                for (int number = 0; number < 16; number++) {
                    int far = 0;
                    for (int part = 0; part < 15; part += 5) { int apart = (ipu->colors[number] >> part & 31) - (shorts[index] >> part & 31); far += apart * apart; }
                    if (far < least) { least = far; nearest = number; }
                }
                fours[index / 2] |= (uint8_t)(nearest << (index & 1) * 4);
            }
            if (bits.isShort) return 0;
            if (command >> 27 & 1) give(ipu, shorts, 32); else give(ipu, fours, 8);
            ipu->at = bits.at; ipu->step++;
        }
        return 1;
    }
    return 1;
}
static int goOn(Ipu *ipu) { // whether the command is done
    if (!ipu->isBusy) return 0;
    int result = go(ipu), isDone = result > 0;
    ipu->reached = result ? ipu->at : ipu->inCount ? (ipu->inCount - 1) * 128 : 0;
    if (ipu->reached < ipu->at) ipu->reached = ipu->at;
    uint32_t old = ipu->at / 128;
    if (old && old <= ipu->inCount) { memmove(ipu->in, ipu->in + old * 16, (ipu->inCount - old) * 16); ipu->inCount -= old; ipu->at -= old * 128; ipu->reached -= old * 128; }
    if (isDone) ipu->isBusy = 0;
    return isDone;
}

void ipuReset(Ipu *ipu) {
    makeEntries();
    ipu->command = ipu->control = ipu->data = ipu->top = 0; ipu->isBusy = ipu->step = 0;
    ipu->inCount = ipu->at = ipu->reached = ipu->outFirst = ipu->outCount = 0;
    ipu->scale = 2; resetAverages(ipu);
}
static uint32_t waiting(const Ipu *ipu) { uint32_t passed = ipu->reached / 128; return ipu->inCount > passed ? ipu->inCount - passed : 0; }
int ipuWrite(Ipu *ipu, uint32_t address, uint32_t value) {
    if ((address & 0xF0) == 0x10) {
        if (value >> 30 & 1) { ipuReset(ipu); return 0; }
        ipu->control = (ipu->control & 0xFFFF) | (value & 0x07F30000);
        return 0;
    }
    if (address & 0xF0 || ipu->isBusy) return 0;
    ipu->command = value; ipu->step = 0;
    ipu->control &= ~(uint32_t)(HasError | IsAtStart);
    switch (value >> 28) {
    case 0: ipu->inCount = 0; ipu->at = ipu->reached = value & 0x7F; return 1;
    case 1: resetAverages(ipu); setScale(ipu, value >> 16); break;
    case 9: ipu->limits[0] = value & 0x1FF; ipu->limits[1] = value >> 16 & 0x1FF; return 1;
    }
    if (value >> 28 > 9) return 1;
    ipu->isBusy = 1;
    return goOn(ipu);
}
uint64_t ipuRead(const Ipu *ipu, uint32_t address) {
    uint32_t count = waiting(ipu), inside = count < 2 ? count : 2, out = ipu->outCount < 8 ? ipu->outCount : 8;
    uint64_t busy = (uint64_t)ipu->isBusy << 63;
    switch (address & 0xF0) {
    case 0x00: return ipu->data | busy;
    case 0x10: return ipu->control | (count - inside) | out << 4 | (uint32_t)ipu->isBusy << 31;
    case 0x20: return (ipu->at & 127) | (count - inside) << 8 | inside << 16;
    case 0x30: return ipu->top | busy;
    }
    return 0;
}
uint32_t ipuPut(Ipu *ipu, const uint8_t *quads, uint32_t count, int *isDone) {
    uint32_t used = 0;
    *isDone = 0;
    while (used < count && waiting(ipu) < IPU_WAITING && ipu->inCount < IPU_WORDS) {
        uint32_t some = IPU_WAITING - waiting(ipu);
        if (some > count - used) some = count - used;
        if (some > IPU_WORDS - ipu->inCount) some = IPU_WORDS - ipu->inCount;
        memcpy(ipu->in + ipu->inCount * 16, quads + used * 16, some * 16);
        ipu->inCount += some; used += some;
        *isDone |= goOn(ipu);
    }
    return used;
}
uint32_t ipuTake(Ipu *ipu, uint8_t *quads, uint32_t count, int *isDone) {
    if (count > ipu->outCount) count = ipu->outCount;
    for (uint32_t index = 0; index < count; index++) { memcpy(quads + index * 16, ipu->out + ipu->outFirst * 16, 16); ipu->outFirst = (ipu->outFirst + 1) % IPU_OUT; }
    ipu->outCount -= count;
    *isDone = count && goOn(ipu);       // it may have waited for room
    return count;
}
