#include <stdlib.h>
#include <string.h>
#include "Gs.h"

#define BITS(value, first, count) ((uint32_t)((value) >> (first)) & (uint32_t)((1ull << (count)) - 1))

// MARK: - Where a pixel is

// A page of 8 KB is 32 blocks, a block four columns, and in all of them pixels lie side by side in an order of their own.
enum { Like32, Like32Z, Like16, Like16S, Like16Z, Like16SZ, Like8, Like4, Layouts };
static uint16_t places[Layouts][128 * 128];     // in a page, counted in pixels
static const uint8_t acrosses[Layouts] = { 6, 6, 6, 6, 6, 6, 7, 7 }, downs[Layouts] = { 5, 5, 6, 6, 6, 6, 6, 7 };

static uint32_t mixed(uint32_t x, uint32_t y, uint32_t count) { uint32_t both = 0; for (uint32_t bit = 0; bit < count; bit++) both |= (x >> bit & 1) << bit * 2 | (y >> bit & 1) << (bit * 2 + 1); return both; }
static void makePlaces(void) {
    if (places[Like32][1]) return;
    for (int layout = 0; layout < Layouts; layout++) for (uint32_t y = 0; y < 1u << downs[layout]; y++) for (uint32_t x = 0; x < 1u << acrosses[layout]; x++) {
        uint32_t block, inside, word, row = y & 1;
        if (layout == Like32 || layout == Like32Z || layout == Like8) {
            uint32_t across = layout == Like8 ? x >> 4 : x >> 3, down = layout == Like8 ? y >> 4 : y >> 3;
            block = mixed(across & 3, down, 2) | (across >> 2) << 4;
        } else {
            uint32_t across = layout == Like4 ? x >> 5 : x >> 4, down = layout == Like4 ? y >> 4 : y >> 3;
            if (layout == Like16S || layout == Like16SZ) block = (down & 1) | (across & 1) << 1 | (down >> 1 & 1) << 3 | (down >> 2 & 1) << 2 | (across >> 1) << 4;
            else block = (down & 1) | (across & 1) << 1 | (down >> 1 & 1) << 2 | (across >> 1) << 3 | (down >> 2) << 4;
        }
        if (layout == Like32Z || layout == Like16Z || layout == Like16SZ) block ^= 0x18;
        uint32_t half = x & 7;
        if (layout == Like8 || layout == Like4) {
            uint32_t column = y >> 2 & 3;
            if ((y >> 1 & 1) ^ (column & 1)) half ^= 4;
            word = (half & 1) | row << 1 | (half >> 1) << 2;
            inside = layout == Like8 ? column * 64 + word * 4 + (x >> 3 & 1) * 2 + (y >> 1 & 1) : column * 128 + word * 8 + (x >> 3 & 3) * 2 + (y >> 1 & 1);
            places[layout][y << acrosses[layout] | x] = (uint16_t)(block * (layout == Like8 ? 256 : 512) + inside);
        } else {
            word = (y >> 1 & 3) * 16 + ((half & 1) | row << 1 | (half >> 1) << 2);
            places[layout][y << 6 | x] = (uint16_t)(layout <= Like32Z ? block * 64 + word : block * 128 + word * 2 + (x >> 3 & 1));
        }
    }
}
static int layoutOf(uint32_t format) {
    switch (format) {
    case Z32: case Z24: return Like32Z;
    case Ct16: return Like16;
    case Ct16S: return Like16S;
    case Z16: return Like16Z;
    case Z16S: return Like16SZ;
    case T8: return Like8;
    case T4: return Like4;
    default: return Like32;
    }
}
int gsBits(uint32_t format) { int layout = layoutOf(format); return layout <= Like32Z ? 32 : layout < Like8 ? 16 : layout == Like8 ? 8 : 4; }
// In pixels of its format from the start of the memory.
static uint32_t placeOf(int layout, uint32_t at, uint32_t width, uint32_t x, uint32_t y) {
    uint32_t across = acrosses[layout], down = downs[layout], shift = layout <= Like32Z ? 6 : layout < Like8 ? 7 : layout == Like8 ? 8 : 9;
    uint32_t pages = across == 7 ? width >> 1 : width, page = (y >> down) * pages + (x >> across);
    if (across == 7 && !pages) page = y >> down;
    return ((at + page * 32) << shift) + places[layout][(y & ((1u << down) - 1)) << across | (x & ((1u << across) - 1))];
}
uint32_t gsPixel(const Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t x, uint32_t y) {
    int layout = layoutOf(format);
    uint32_t place = placeOf(layout, at, width, x, y);
    if (layout <= Like32Z) {
        uint32_t value;
        memcpy(&value, gs->memory + (place * 4 & (GS_MEMORY - 1)), 4);
        switch (format) {
        case Ct24: case Z24: return value & 0xFFFFFF;
        case T8H: return value >> 24;
        case T4HL: return value >> 24 & 15;
        case T4HH: return value >> 28;
        }
        return value;
    }
    if (layout < Like8) { uint16_t value; memcpy(&value, gs->memory + (place * 2 & (GS_MEMORY - 1)), 2); return value; }
    if (layout == Like8) return gs->memory[place & (GS_MEMORY - 1)];
    return gs->memory[place / 2 & (GS_MEMORY - 1)] >> (place & 1) * 4 & 15;
}
// Where the pixels of a line are, from x on, up to the end of the page: `places` says it for each from `base` on.
typedef struct { const uint16_t *places; uint32_t base, count; } Run;
static Run runOf(int layout, uint32_t at, uint32_t width, uint32_t x, uint32_t y) {
    uint32_t across = 1u << acrosses[layout], inside = x & (across - 1);
    const uint16_t *from = &places[layout][(y & ((1u << downs[layout]) - 1)) << acrosses[layout] | inside];
    return (Run){ from, placeOf(layout, at, width, x, y) - *from, across - inside };
}
void gsPixels(const Gs *gs, const GsArea *area, uint32_t *values) {
    int layout = layoutOf(area->format), isPlain = area->format == Ct32 || area->format == Z32 || area->format == Ct24 || area->format == Z24;
    uint32_t mask = area->format == Ct24 || area->format == Z24 ? 0xFFFFFF : 0xFFFFFFFF;
    for (uint32_t row = 0; row < (uint32_t)area->down; row++) for (uint32_t column = 0; column < (uint32_t)area->across;) {
        uint32_t x = (uint32_t)area->x + column, y = (uint32_t)area->y + row, count = (uint32_t)area->across - column;
        Run run = runOf(layout, area->at, area->width, x, y);
        if (count > run.count) count = run.count;
        if (isPlain) for (uint32_t index = 0; index < count; index++) { uint32_t value; memcpy(&value, gs->memory + ((run.base + run.places[index]) * 4 & (GS_MEMORY - 1)), 4); values[index] = value & mask; }
        else if (layout > Like32Z && layout < Like8) for (uint32_t index = 0; index < count; index++) { uint16_t value; memcpy(&value, gs->memory + ((run.base + run.places[index]) * 2 & (GS_MEMORY - 1)), 2); values[index] = value; }
        else if (layout == Like8) for (uint32_t index = 0; index < count; index++) values[index] = gs->memory[(run.base + run.places[index]) & (GS_MEMORY - 1)];
        else for (uint32_t index = 0; index < count; index++) values[index] = gsPixel(gs, area->at, area->width, area->format, x + index, y);
        values += count; column += count;
    }
}
// Whole pixels of an image, as far as this line and this page go; how many bytes that were. 0: they come one by one.
static uint32_t putRun(Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t x, uint32_t y, const uint8_t *bytes, uint32_t most, uint32_t *pixels) {
    int layout = layoutOf(format), size = format == Ct32 || format == Z32 ? 4 : layout > Like32Z && layout < Like8 ? 2 : layout == Like8 ? 1 : 0;
    if (!size || x >= 2048) return 0;
    Run run = runOf(layout, at, width, x, y);
    uint32_t count = *pixels < run.count ? *pixels : run.count;
    if (count > most / (uint32_t)size) count = most / (uint32_t)size;
    if (size == 4) for (uint32_t index = 0; index < count; index++) memcpy(gs->memory + ((run.base + run.places[index]) * 4 & (GS_MEMORY - 1)), bytes + index * 4, 4);
    else if (size == 2) for (uint32_t index = 0; index < count; index++) memcpy(gs->memory + ((run.base + run.places[index]) * 2 & (GS_MEMORY - 1)), bytes + index * 2, 2);
    else for (uint32_t index = 0; index < count; index++) gs->memory[(run.base + run.places[index]) & (GS_MEMORY - 1)] = bytes[index];
    *pixels = count;
    return count * (uint32_t)size;
}
void gsSetPixel(Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t x, uint32_t y, uint32_t value) {
    int layout = layoutOf(format);
    uint32_t place = placeOf(layout, at, width, x, y);
    if (layout <= Like32Z) {
        uint32_t old, *to = (uint32_t *)(void *)(gs->memory + (place * 4 & (GS_MEMORY - 1)));
        memcpy(&old, to, 4);
        switch (format) {
        case Ct24: case Z24: value = (old & 0xFF000000u) | (value & 0xFFFFFF); break;
        case T8H: value = (old & 0xFFFFFF) | value << 24; break;
        case T4HL: value = (old & 0xF0FFFFFFu) | (value & 15) << 24; break;
        case T4HH: value = (old & 0x0FFFFFFFu) | value << 28; break;
        }
        memcpy(to, &value, 4);
    } else if (layout < Like8) { uint16_t half = (uint16_t)value; memcpy(gs->memory + (place * 2 & (GS_MEMORY - 1)), &half, 2); }
    else if (layout == Like8) gs->memory[place & (GS_MEMORY - 1)] = (uint8_t)value;
    else { uint8_t *to = &gs->memory[place / 2 & (GS_MEMORY - 1)]; *to = place & 1 ? (uint8_t)((*to & 0x0F) | value << 4) : (uint8_t)((*to & 0xF0) | (value & 15)); }
}
int gsPages(const GsArea *area, uint32_t *first) {
    int layout = layoutOf(area->format);
    uint32_t across = acrosses[layout], down = downs[layout], pages = across == 7 ? area->width >> 1 : area->width;
    uint32_t start = ((uint32_t)area->y >> down) * pages + ((uint32_t)area->x >> across), end = ((uint32_t)(area->y + area->down - 1) >> down) * pages + ((uint32_t)(area->x + area->across - 1) >> across);
    *first = area->at / 32 + start;
    int count = (int)((area->at + end * 32 + 31) / 32 - *first) + 1;
    return count > (int)GS_PAGES ? (int)GS_PAGES : count;
}
void gsBlockSize(uint32_t format, uint32_t *across, uint32_t *down) {
    int layout = layoutOf(format);
    *across = layout <= Like32Z ? 8 : layout == Like4 ? 32 : 16; *down = layout < Like8 ? 8 : 16;
}
uint32_t gsBlock(const GsArea *area, uint32_t x, uint32_t y) {
    int layout = layoutOf(area->format);
    return (uint32_t)((uint64_t)placeOf(layout, area->at, area->width, x, y) >> (layout <= Like32Z ? 6 : layout < Like8 ? 7 : layout == Like8 ? 8 : 9)) % (GS_PAGES * GS_BLOCKS);
}
static void settle(Gs *gs, const GsArea *area, int isWritten) {
    if (area->across <= 0 || area->down <= 0) return;
    if (gs->drawer.settle) gs->drawer.settle(gs, gs->drawer.context, area, isWritten);
    if (!isWritten) return;
    uint32_t first;
    int count = gsPages(area, &first);
    for (int page = 0; page < count; page++) gs->versions[(first + (uint32_t)page) % GS_PAGES]++;
}

// MARK: - Colors

uint32_t gsColor(uint32_t format, uint32_t value, uint64_t textureAlpha) {
    if (format == Ct24 || format == Z24) return (value & 0xFFFFFF) | (textureAlpha >> 15 & 1 && !(value & 0xFFFFFF) ? 0 : BITS(textureAlpha, 0, 8) << 24);
    if (format != Ct16 && format != Ct16S && format != Z16 && format != Z16S) return value;
    uint32_t alpha = value & 0x8000 ? BITS(textureAlpha, 32, 8) : textureAlpha >> 15 & 1 && !(value & 0x7FFF) ? 0 : BITS(textureAlpha, 0, 8);
    return (value & 0x1F) << 3 | (value & 0x3E0) << 6 | (value & 0x7C00) << 9 | alpha << 24;
}
uint32_t gsUncolor(uint32_t format, uint32_t color) {
    if (format != Ct16 && format != Ct16S && format != Z16 && format != Z16S) return color;
    return (color >> 3 & 0x1F) | (color >> 6 & 0x3E0) | (color >> 9 & 0x7C00) | (color >> 16 & 0x8000);
}

static void loadTable(Gs *gs, uint64_t tex0) {
    uint32_t base = BITS(tex0, 37, 14), format = BITS(tex0, 51, 4), start = BITS(tex0, 56, 5) * 16, how = BITS(tex0, 61, 3), texture = BITS(tex0, 20, 6);
    if (!how || how > 5) return;
    if (how >= 4 && gs->tableBases[how - 4] == base) return;
    if (how >= 2) gs->tableBases[how & 1] = base;
    uint32_t count = texture == T8 || texture == T8H ? 256 : texture == T4 || texture == T4HL || texture == T4HH ? 16 : 0;
    int isRow = tex0 >> 55 & 1;
    GsArea area = { base, 1, format, 0, 0, count == 16 ? 8 : 16, count == 16 ? 2 : 16 };
    if (isRow) area = (GsArea){ base, BITS(gs->tableOffset, 0, 6), format, (int)BITS(gs->tableOffset, 6, 6) * 16, (int)BITS(gs->tableOffset, 12, 10), (int)count, 1 };
    if (!count) return;
    settle(gs, &area, 0);
    int isDifferent = 0;
    for (uint32_t index = 0; index < count; index++) {
        uint32_t x = isRow ? index : count == 16 ? index & 7 : (index & 7) | (index >> 4 & 1) << 3, y = isRow ? 0 : count == 16 ? index >> 3 : (index >> 5) << 1 | (index >> 3 & 1);
        uint32_t value = gsPixel(gs, base, area.width, format, (uint32_t)area.x + x, (uint32_t)area.y + y), place = (start + index) & (format == Ct32 || format == Ct24 ? 255 : 511);
        isDifferent |= gs->table[place] != (uint16_t)value;
        gs->table[place] = (uint16_t)value;
        if (format == Ct32 || format == Ct24) { isDifferent |= gs->table[place + 256] != value >> 16; gs->table[place + 256] = (uint16_t)(value >> 16); }
    }
    gs->tableVersion += (uint32_t)isDifferent;
}
void gsTexture(const Gs *gs, uint64_t tex0, uint32_t width, uint32_t height, uint32_t *colors) {
    uint32_t at = BITS(tex0, 0, 14), across = BITS(tex0, 14, 6), format = BITS(tex0, 20, 6), tableFormat = BITS(tex0, 51, 4), start = BITS(tex0, 56, 5) * 16, table[256];
    uint32_t count = format == T8 || format == T8H ? 256 : format == T4 || format == T4HL || format == T4HH ? 16 : 0;
    for (uint32_t index = 0; index < count; index++) {
        int isWide = tableFormat == Ct32 || tableFormat == Ct24;
        uint32_t place = (start + index) & (isWide ? 255 : 511);
        table[index] = gsColor(tableFormat, isWide ? gs->table[place] | (uint32_t)gs->table[place + 256] << 16 : gs->table[place], gs->textureAlpha);
    }
    int layout = layoutOf(format);
    for (uint32_t y = 0; y < height; y++) {
        uint32_t *to = colors + (size_t)y * width;
        if (layout == Like8) { for (uint32_t x = 0; x < width; x++) to[x] = table[gs->memory[placeOf(layout, at, across, x, y) & (GS_MEMORY - 1)]]; continue; }
        for (uint32_t x = 0; x < width; x++) { uint32_t value = gsPixel(gs, at, across, format, x, y); to[x] = count ? table[value] : gsColor(format, value, gs->textureAlpha); }
    }
}

uint64_t gsContent(const Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t across, uint32_t down) {
    int layout = layoutOf(format), bits = gsBits(format);
    uint32_t wide, high;
    gsBlockSize(format, &wide, &high);
    uint64_t sums[4] = { 1, 2, 3, 4 };
    for (uint32_t y = 0; y < down; y += high) for (uint32_t x = 0; x < across; x += wide) { // block by block
        const uint8_t *from = gs->memory + ((uint64_t)placeOf(layout, at, width, x, y) * (uint32_t)bits / 8 & (GS_MEMORY - 256));
        for (uint32_t place = 0; place < 256; place += 32) {
            uint64_t four[4];
            memcpy(four, from + place, 32);
            for (int part = 0; part < 4; part++) { sums[part] = (sums[part] ^ four[part]) * 0x9E3779B97F4A7C15ull; sums[part] ^= sums[part] >> 32; }
        }
    }
    return ((sums[0] * 31 + sums[1]) * 31 + sums[2]) * 31 + sums[3];
}

// MARK: - Copies

static void startCopy(Gs *gs) {
    gs->copyX = gs->copyY = 0; gs->restCount = 0;
    uint32_t way = BITS(gs->copyWay, 0, 2), across = BITS(gs->copySize, 0, 12), down = BITS(gs->copySize, 32, 12);
    gs->isCopying = 0;
    if (way == 3 || !across || !down) return;
    GsArea from = { BITS(gs->copyPlace, 0, 14), BITS(gs->copyPlace, 16, 6), BITS(gs->copyPlace, 24, 6), (int)BITS(gs->copyFrom, 0, 11), (int)BITS(gs->copyFrom, 16, 11), (int)across, (int)down };
    GsArea to = { BITS(gs->copyPlace, 32, 14), BITS(gs->copyPlace, 48, 6), BITS(gs->copyPlace, 56, 6), (int)BITS(gs->copyFrom, 32, 11), (int)BITS(gs->copyFrom, 48, 11), (int)across, (int)down };
    if (way != 0) settle(gs, &from, 0);
    if (way != 1) settle(gs, &to, 1);
    if (way != 2) { gs->isCopying = 1; return; }
    int isLeftwards = gs->copyFrom >> 60 & 1, isUpwards = gs->copyFrom >> 59 & 1;
    for (uint32_t row = 0; row < down; row++) for (uint32_t column = 0; column < across; column++) {
        uint32_t x = isLeftwards ? across - 1 - column : column, y = isUpwards ? down - 1 - row : row;
        gsSetPixel(gs, to.at, to.width, to.format, ((uint32_t)to.x + x) & 2047, ((uint32_t)to.y + y) & 2047, gsPixel(gs, from.at, from.width, from.format, ((uint32_t)from.x + x) & 2047, ((uint32_t)from.y + y) & 2047));
    }
}
static int bitsOf(uint32_t format) { return format == Ct24 || format == Z24 ? 24 : format == T8H ? 8 : format == T4HL || format == T4HH ? 4 : gsBits(format); }
static int nextPixel(Gs *gs) { // 0: that was the last one
    if (++gs->copyX < (int)BITS(gs->copySize, 0, 12)) return 1;
    gs->copyX = 0;
    if (++gs->copyY < (int)BITS(gs->copySize, 32, 12)) return 1;
    gs->isCopying = 0;
    return 0;
}
void gsImage(Gs *gs, const uint8_t *bytes, uint32_t count) {
    if (!gs->isCopying || BITS(gs->copyWay, 0, 2) != 0) return;
    uint32_t at = BITS(gs->copyPlace, 32, 14), width = BITS(gs->copyPlace, 48, 6), format = BITS(gs->copyPlace, 56, 6), left = BITS(gs->copyFrom, 32, 11), top = BITS(gs->copyFrom, 48, 11);
    int bits = bitsOf(format);
    uint32_t size = (uint32_t)bits / 8;
#define PUT(value) gsSetPixel(gs, at, width, format, (left + (uint32_t)gs->copyX) & 2047, (top + (uint32_t)gs->copyY) & 2047, value)
    if (bits == 4) { for (uint32_t index = 0; index < count; index++) { PUT(bytes[index] & 15); if (!nextPixel(gs)) return; PUT(bytes[index] >> 4); if (!nextPixel(gs)) return; } return; }
    for (uint32_t index = 0; index < count;) {
        uint32_t value = 0, pixels = BITS(gs->copySize, 0, 12) - (uint32_t)gs->copyX, passed = gs->restCount ? 0 : putRun(gs, at, width, format, left + (uint32_t)gs->copyX, (top + (uint32_t)gs->copyY) & 2047, bytes + index, count - index, &pixels);
        if (passed) {
            index += passed; gs->copyX += (int)pixels - 1;
            if (!nextPixel(gs)) return;
            continue;
        }
        if (gs->restCount || count - index < size) {
            gs->rest[gs->restCount++] = bytes[index++];
            if (gs->restCount < size) continue;
            memcpy(&value, gs->rest, size); gs->restCount = 0;
        } else { memcpy(&value, bytes + index, size); index += size; }
        PUT(value);
        if (!nextPixel(gs)) return;
    }
}
void gsDownload(Gs *gs, uint8_t *bytes, uint32_t count) {
    gsFinish(gs);
    memset(bytes, 0, count);
    if (!gs->isCopying || BITS(gs->copyWay, 0, 2) != 1) return;
    uint32_t at = BITS(gs->copyPlace, 0, 14), width = BITS(gs->copyPlace, 16, 6), format = BITS(gs->copyPlace, 24, 6), left = BITS(gs->copyFrom, 0, 11), top = BITS(gs->copyFrom, 16, 11), size = (uint32_t)bitsOf(format) / 8;
    for (uint32_t index = 0; index < count;) {
        if (!gs->restCount) {
            uint32_t value = gsPixel(gs, at, width, format, (left + (uint32_t)gs->copyX) & 2047, (top + (uint32_t)gs->copyY) & 2047);
            int goesOn = nextPixel(gs);
            if (!size) { if (goesOn) { value |= gsPixel(gs, at, width, format, (left + (uint32_t)gs->copyX) & 2047, (top + (uint32_t)gs->copyY) & 2047) << 4; nextPixel(gs); } }
            memcpy(gs->rest, &value, 4); gs->restCount = size ? size : 1;
        }
        bytes[index++] = gs->rest[(size ? size : 1) - gs->restCount--];
        if (!gs->isCopying && !gs->restCount) return;
    }
}

// MARK: - What is drawn

uint64_t gsMode(const Gs *gs) { return gs->mode & 1 ? gs->primitive : (gs->primitive & 7) | (gs->ownMode & 0x7F8); }

static void addVertex(Gs *gs, uint64_t place, int hasFog, int isDrawn) {
    static const uint8_t needs[8] = { 1, 2, 2, 3, 3, 3, 2, 0 };
    uint32_t kind = gs->primitive & 7, needed = needs[kind];
    const GsContext *now = gsNow(gs);
    if (!needed) return;
    float q;
    uint32_t bits = (uint32_t)(gs->color >> 32), s = (uint32_t)gs->coordinates, t = (uint32_t)(gs->coordinates >> 32);
    GsVertex *one = &gs->queue[gs->queued++];
    one->x = (float)((int32_t)BITS(place, 0, 16) - (int32_t)BITS(now->offset, 0, 16)) / 16; one->y = (float)((int32_t)BITS(place, 16, 16) - (int32_t)BITS(now->offset, 32, 16)) / 16;
    one->z = hasFog ? BITS(place, 32, 24) : (uint32_t)(place >> 32);
    one->fog = hasFog ? (uint8_t)(place >> 56) : (uint8_t)gs->fog;
    for (int index = 0; index < 4; index++) one->color[index] = (uint8_t)(gs->color >> index * 8);
    memcpy(&q, &bits, 4); memcpy(&one->s, &s, 4); memcpy(&one->t, &t, 4);
    one->q = q;
    one->u = (float)BITS(gs->place, 0, 14) / 16; one->v = (float)BITS(gs->place, 16, 14) / 16;
    if (gs->queued < (int)needed) return;
    if (isDrawn) { gs->drawn++; if (gs->drawer.draw) gs->drawer.draw(gs, gs->drawer.context, (int)needed, gs->queue, kind == 6); }
    switch (kind) {
    case 2: gs->queue[0] = gs->queue[1]; gs->queued = 1; break;
    case 4: gs->queue[0] = gs->queue[1]; gs->queue[1] = gs->queue[2]; gs->queued = 2; break;
    case 5: gs->queue[1] = gs->queue[2]; gs->queued = 2; break;
    default: gs->queued = 0; break;
    }
}

static void raise(Gs *gs, uint32_t bit) {
    gs->status |= bit;
    if (!(gs->mask >> 8 & bit) && gs->interrupt) gs->interrupt(gs->board);
}
void gsWrite(Gs *gs, uint32_t number, uint64_t value) {
    GsContext *one = &gs->contexts[number & 1];
    switch (number) {
    case 0x00: gs->primitive = value & 0x7FF; gs->queued = 0; break;
    case 0x01: gs->color = value; break;
    case 0x02: gs->coordinates = value; break;
    case 0x03: gs->place = value; break;
    case 0x04: addVertex(gs, value, 1, 1); break;
    case 0x05: addVertex(gs, value, 0, 1); break;
    case 0x06: case 0x07: one->tex0 = value; loadTable(gs, value); break;
    case 0x08: case 0x09: one->clamp = value; break;
    case 0x0A: gs->fog = (uint32_t)(value >> 56); break;
    case 0x0C: addVertex(gs, value, 1, 0); break;
    case 0x0D: addVertex(gs, value, 0, 0); break;
    case 0x14: case 0x15: one->tex1 = value; break;
    case 0x16: case 0x17: { const uint64_t changed = 0xFFFFFFE003F00000ull; one->tex0 = (one->tex0 & ~changed) | (value & changed); loadTable(gs, one->tex0); break; }
    case 0x18: case 0x19: one->offset = value; break;
    case 0x1A: gs->mode = value; break;
    case 0x1B: gs->ownMode = value; break;
    case 0x1C: gs->tableOffset = value; break;
    case 0x34: case 0x35: one->small[0] = value; break;
    case 0x36: case 0x37: one->small[1] = value; break;
    case 0x3B: gs->textureAlpha = value; break;
    case 0x3D: gs->fogColor = value; break;
    case 0x40: case 0x41: one->scissor = value; break;
    case 0x42: case 0x43: one->alpha = value; break;
    case 0x44: gs->ditherMatrix = value; break;
    case 0x45: gs->dither = value; break;
    case 0x46: gs->clamps = value; break;
    case 0x47: case 0x48: gs->contexts[number - 0x47].test = value; break;
    case 0x49: gs->checksAlpha = value; break;
    case 0x4A: case 0x4B: one->fixes = value; break;
    case 0x4C: case 0x4D: one->frame = value; break;
    case 0x4E: case 0x4F: one->depth = value; break;
    case 0x50: gs->copyPlace = value; break;
    case 0x51: gs->copyFrom = value; break;
    case 0x52: gs->copySize = value; break;
    case 0x53: gs->copyWay = value; startCopy(gs); break;
    case 0x54: gsImage(gs, (const uint8_t *)&value, 8); break;
    }
}
void gsSignal(Gs *gs, uint32_t number, uint64_t value) {
    switch (number) {
    case 0x60: { uint32_t mask = (uint32_t)(value >> 32); gs->labels = (gs->labels & ~(uint64_t)mask) | ((uint32_t)value & mask); raise(gs, 1); break; }
    case 0x61: raise(gs, 2); break;
    case 0x62: { uint64_t mask = value & 0xFFFFFFFF00000000ull; gs->labels = (gs->labels & ~mask) | (value << 32 & mask); break; }
    }
}
void gsPacked(Gs *gs, uint32_t number, const uint64_t value[2]) {
    uint64_t low = value[0], high = value[1];
    switch (number) {
    case 0x0: gsWrite(gs, 0, low); break;
    case 0x1: gs->color = (gs->color & 0xFFFFFFFF00000000ull) | (low & 0xFF) | (low >> 24 & 0xFF00) | (high & 0xFF) << 16 | (high >> 32 & 0xFF) << 24; break;
    case 0x2: gs->coordinates = low; gs->color = (gs->color & 0xFFFFFFFFu) | high << 32; break;
    case 0x3: gs->place = (low & 0x3FFF) | (low >> 32 & 0x3FFF) << 16; break;
    case 0x4: case 0xC: addVertex(gs, (low & 0xFFFF) | (low >> 32 & 0xFFFF) << 16 | (high >> 4 & 0xFFFFFF) << 32 | (high >> 36 & 0xFF) << 56, 1, number == 4 && !(high >> 47 & 1)); break;
    case 0x5: case 0xD: addVertex(gs, (low & 0xFFFF) | (low >> 32 & 0xFFFF) << 16 | high << 32, 0, number == 5 && !(high >> 47 & 1)); break;
    case 0xA: gs->fog = (uint32_t)(high >> 36) & 0xFF; break;
    case 0xE: gsWrite(gs, (uint32_t)high & 0xFF, low); break;
    case 0xF: break;
    default: gsWrite(gs, number, low); break;
    }
}

// MARK: - The main processor's side

uint64_t gsReadControl(Gs *gs, uint32_t address) {
    switch (address & 0x13F0) {
    case 0x1000: return (gs->status & 0x301F) | 0x551B4000;
    case 0x1010: return gs->mask;
    case 0x1080: return gs->labels;
    }
    return (address & 0x1000) == 0 && (address >> 4 & 0xF) < 15 ? gs->display[address >> 4 & 0xF] : 0;
}
void gsWriteControl(Gs *gs, uint32_t address, uint64_t value) {
    switch (address & 0x13F0) {
    case 0x1000: gs->status &= ~(value & 0x1F); if (value & 0x200) { gsFinish(gs); gsReset(gs); } return;
    case 0x1010: {
        uint64_t before = gs->mask;
        gs->mask = value & 0x7F00;
        if (gs->status & 0x1F & before >> 8 & ~(gs->mask >> 8) && gs->interrupt) gs->interrupt(gs->board);
        return;
    }
    case 0x1040: gs->bus = value; return;
    case 0x1080: gs->labels = value; return;
    }
    if (!(address & 0x1000) && (address >> 4 & 0xF) < 15) gs->display[address >> 4 & 0xF] = value;
}
int gsShown(const Gs *gs, int circuit, GsShown *shown) {
    uint64_t frame = gs->showing[circuit ? 9 : 7], place = gs->showing[circuit ? 10 : 8];
    if (!(gs->showing[0] >> circuit & 1)) return 0;
    uint32_t across = BITS(place, 23, 4) + 1, down = BITS(place, 27, 2) + 1;
    *shown = (GsShown){ .at = BITS(frame, 0, 9) * 32, .width = BITS(frame, 9, 6), .format = BITS(frame, 15, 5), .x = BITS(frame, 32, 11), .y = BITS(frame, 43, 11), .across = (BITS(place, 32, 12) + 1) / across, .down = (BITS(place, 44, 11) + 1) / down, .left = (int)(BITS(place, 0, 12) / across), .top = (int)(BITS(place, 12, 11) / down) };
    if ((gs->showing[2] & 3) == 3) { shown->down /= 2; shown->top /= 2; }      // each field has all of the lines that there are
    return shown->width && shown->across && shown->down;
}

void gsReset(Gs *gs) {
    memset(gs->contexts, 0, sizeof gs->contexts);
    gs->primitive = gs->ownMode = gs->textureAlpha = gs->tableOffset = gs->fogColor = gs->dither = gs->checksAlpha = gs->color = gs->place = gs->coordinates = 0;
    gs->mode = gs->clamps = 1; gs->fog = 0; gs->queued = 0;
    gs->copyWay = 3; gs->isCopying = 0; gs->restCount = 0;
    gs->status &= 0x2000; gs->mask = 0x7F00; gs->bus = gs->labels = 0;
}
int gsOpen(Gs *gs) {
    makePlaces();
    gs->memory = calloc(1, GS_MEMORY);
    if (!gs->memory) return 0;
    gs->tableBases[0] = gs->tableBases[1] = 0xFFFFFFFFu;
    gsReset(gs);
    return 1;
}
void gsClose(Gs *gs) { gsStopThreads(gs); free(gs->memory); gs->memory = NULL; }
