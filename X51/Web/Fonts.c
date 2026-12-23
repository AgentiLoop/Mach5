// TrueType and OpenType fonts (ISO/IEC 14496-22): which glyph a character has, how wide it is and
// the lines around it, also in any weight for fonts that have one along an axis.
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Web.h"
#include "Fonts.h"

#define TABLE_LIMIT 64
#define AXIS_LIMIT 16
#define POINT_LIMIT 20000       // of one glyph
#define NESTED_LIMIT 6          // glyphs made of others

typedef struct { uint32_t tag, start, length; uint8_t *loaded; int isLost; } Entry;
struct FontFile {
    int file;                   // or -1: all of it is in `bytes`
    uint8_t *bytes;
    size_t length;
    Entry entries[TABLE_LIMIT];
    int entryCount;
    FontFacts facts;
    double unit;
    int metricCount, isLongLoca, mapFormat, hasOutlines, isCompact;
    Table map;
    // The weight axis and what the others are when nobody asks: 0.
    int axisCount, weightAxis, sizeAxis, knownWeight;
    struct { double least, usual, most; } axes[AXIS_LIMIT];
    double place[AXIS_LIMIT];
};

const FontMatrix fontUnmoved = { 1, 0, 0, 1, 0, 0 };
FontMatrix joinedMatrix(FontMatrix a, FontMatrix b) {
    return (FontMatrix){ a.xx * b.xx + a.xy * b.yx, a.yx * b.xx + a.yy * b.yx, a.xx * b.xy + a.xy * b.yy, a.yx * b.xy + a.yy * b.yy, a.xx * b.dx + a.xy * b.dy + a.dx, a.yx * b.dx + a.yy * b.dy + a.dy };
}

const char *fontFolder(void) { const char *folder = getenv("X51_FONTS"); return folder ? folder : "/System/Fonts"; }

// MARK: - The file

static uint32_t tagOf(const char *name) { return (uint32_t)(uint8_t)name[0] << 24 | (uint32_t)(uint8_t)name[1] << 16 | (uint32_t)(uint8_t)name[2] << 8 | (uint8_t)name[3]; }
static Entry *entryOf(FontFile *font, const char *tag) {
    for (int index = 0; index < font->entryCount; index++) if (font->entries[index].tag == tagOf(tag)) return &font->entries[index];
    return NULL;
}

static int readFrom(const FontFile *font, size_t start, void *to, size_t length) {
    if (lseek(font->file, (long)start, SEEK_SET) < 0) return 0;
    for (size_t done = 0; done < length;) {
        ssize_t count = read(font->file, (uint8_t *)to + done, length - done);
        if (count <= 0) return 0;
        done += (size_t)count;
    }
    return 1;
}

Table fontTable(FontFile *font, const char *tag) {
    Entry *entry = entryOf(font, tag);
    if (!entry || entry->isLost) return (Table){ NULL, 0 };
    if (font->bytes) return (Table){ font->bytes + entry->start, entry->length };
    if (!entry->loaded) {
        entry->loaded = malloc(entry->length ? entry->length : 1);
        if (!entry->loaded || !readFrom(font, entry->start, entry->loaded, entry->length)) { free(entry->loaded); entry->loaded = NULL; entry->isLost = 1; return (Table){ NULL, 0 }; }
    }
    return (Table){ entry->loaded, entry->length };
}

static void chooseMap(FontFile *font) {
    Table all = fontTable(font, "cmap");
    int best = 0;
    for (unsigned index = 0; index < wordAt(all, 2) && index < 64; index++) {
        unsigned platform = wordAt(all, 4 + index * 8), kind = wordAt(all, 6 + index * 8);
        Table map = partOfTable(all, longAt(all, 8 + index * 8));
        unsigned format = wordAt(map, 0);
        int worth = format == 12 ? 4 : format == 4 ? (platform == 3 && kind == 0 ? 2 : 3) : format == 6 || format == 0 ? 1 : 0;
        if (platform == 1 && worth > 1) worth = 1;
        if (worth > best) { best = worth; font->map = map; font->mapFormat = (int)format; }
    }
}

static int prepare(FontFile *font) {
    uint8_t head[12 + TABLE_LIMIT * 16];
    Table start = { head, font->length < sizeof head ? font->length : sizeof head };
    if (font->bytes) memcpy(head, font->bytes, start.length); else if (!readFrom(font, 0, head, start.length)) return 0;
    uint32_t kind = longAt(start, 0);
    if (kind != 0x00010000 && kind != 0x74727565 && kind != 0x4F54544F) return 0;
    for (unsigned index = 0; index < wordAt(start, 4) && index < TABLE_LIMIT; index++) {
        Entry entry = { .tag = longAt(start, 12 + index * 16), .start = longAt(start, 20 + index * 16), .length = longAt(start, 24 + index * 16) };
        if (entry.start > font->length || entry.length > font->length - entry.start) continue;
        font->entries[font->entryCount++] = entry;
    }
    Table first = fontTable(font, "head"), across = fontTable(font, "hhea"), most = fontTable(font, "maxp"), other = fontTable(font, "OS/2"), post = fontTable(font, "post"), axes = fontTable(font, "fvar");
    unsigned units = wordAt(first, 18);
    if (units < 16 || units > 16384) return 0;
    font->unit = 1.0 / units;
    font->isLongLoca = wordAt(first, 50) != 0;
    font->metricCount = (int)wordAt(across, 34);
    font->facts.glyphCount = (int)wordAt(most, 4);
    font->facts.ascent = signedAt(across, 4) * font->unit;
    font->facts.descent = -signedAt(across, 6) * font->unit;
    font->facts.gap = signedAt(across, 8) * font->unit;
    if (other.length >= 72 && ((wordAt(other, 62) & 128) || (font->facts.ascent == 0 && font->facts.descent == 0))) {
        font->facts.ascent = signedAt(other, 68) * font->unit; font->facts.descent = -signedAt(other, 70) * font->unit; font->facts.gap = signedAt(other, 72) * font->unit;
    }
    if (!(font->facts.ascent + font->facts.descent > 0.1) || font->facts.ascent + font->facts.descent > 10) { font->facts.ascent = 0.9; font->facts.descent = 0.25; }
    font->facts.isFixed = longAt(post, 12) != 0;
    font->isCompact = entryOf(font, "CFF ") != NULL;
    font->hasOutlines = font->isCompact || (entryOf(font, "glyf") && entryOf(font, "loca"));
    font->facts.isColored = entryOf(font, "COLR") && entryOf(font, "CPAL");
    chooseMap(font);
    font->weightAxis = font->sizeAxis = -1;
    font->facts.leastWeight = font->facts.mostWeight = (int)wordAt(other, 4);
    if (longAt(axes, 0) == 0x10000 && entryOf(font, "gvar")) {
        size_t at = wordAt(axes, 4), size = wordAt(axes, 10);
        font->axisCount = (int)wordAt(axes, 8);
        if (font->axisCount > AXIS_LIMIT || size < 20) font->axisCount = 0;
        for (int axis = 0; axis < font->axisCount; axis++, at += size) {
            font->axes[axis].least = (int32_t)longAt(axes, at + 4) / 65536.0; font->axes[axis].usual = (int32_t)longAt(axes, at + 8) / 65536.0; font->axes[axis].most = (int32_t)longAt(axes, at + 12) / 65536.0;
            if (longAt(axes, at) == tagOf("wght")) { font->weightAxis = axis; font->facts.leastWeight = (int)font->axes[axis].least; font->facts.mostWeight = (int)font->axes[axis].most; font->facts.isVariable = 1; }
            if (longAt(axes, at) == tagOf("opsz")) { font->sizeAxis = axis; font->facts.goesBySize = font->facts.isVariable = 1; }
        }
    }
    font->knownWeight = -1;
    return (font->hasOutlines || font->facts.isColored) && font->map.length > 0 && font->facts.glyphCount > 0;
}

FontFile *openFontFile(const char *path) {
    FontFile *font = calloc(1, sizeof *font);
    if (!font) return NULL;
    font->file = open(path, O_RDONLY | O_CLOEXEC);
    long length = font->file < 0 ? -1 : lseek(font->file, 0, SEEK_END);
    font->length = length > 0 ? (size_t)length : 0;
    if (length <= 0 || !prepare(font)) { closeFontFile(font); return NULL; }
    return font;
}

FontFile *readFontFile(const uint8_t *bytes, size_t length) {
    FontFile *font = calloc(1, sizeof *font);
    if (!font) return NULL;
    font->file = -1;
    if (length > 4 && memcmp(bytes, "wOF", 3) == 0) font->bytes = unpackFont(bytes, length, &font->length);
    else if ((font->bytes = malloc(length ? length : 1))) { memcpy(font->bytes, bytes, length); font->length = length; }
    if (!font->bytes || !prepare(font)) { closeFontFile(font); return NULL; }
    return font;
}

void closeFontFile(FontFile *font) {
    if (!font) return;
    for (int index = 0; index < font->entryCount; index++) free(font->entries[index].loaded);
    if (font->file >= 0) close(font->file);
    free(font->bytes);
    free(font);
}

const FontFacts *factsOf(const FontFile *font) { return &font->facts; }

// MARK: - Characters

unsigned glyphOfCharacter(const FontFile *font, unsigned character) {
    Table map = font->map;
    if (font->mapFormat == 12) {
        uint32_t least = 0, most = longAt(map, 12);
        if (most > map.length / 12) most = (uint32_t)(map.length / 12);
        while (least < most) {
            uint32_t middle = (least + most) / 2, at = 16 + middle * 12;
            if (character < longAt(map, at)) most = middle;
            else if (character > longAt(map, at + 4)) least = middle + 1;
            else return longAt(map, at + 8) + character - longAt(map, at);
        }
        return 0;
    }
    if (character > 0xFFFF) return 0;
    if (font->mapFormat == 0) return byteAt(map, 6 + character);
    if (font->mapFormat == 6) { unsigned first = wordAt(map, 6); return character >= first && character - first < wordAt(map, 8) ? wordAt(map, 10 + (character - first) * 2) : 0; }
    unsigned count = wordAt(map, 6) / 2, least = 0, most = count;
    while (least < most) { unsigned middle = (least + most) / 2; if (wordAt(map, 14 + middle * 2) < character) least = middle + 1; else most = middle; }
    size_t start = 16 + count * 2 + least * 2, change = start + count * 2, offset = change + count * 2;
    if (least >= count || wordAt(map, start) > character) return 0;
    unsigned range = wordAt(map, offset);
    if (!range) return (character + wordAt(map, change)) & 0xFFFF;
    unsigned glyph = wordAt(map, offset + range + (character - wordAt(map, start)) * 2);
    return glyph ? (glyph + wordAt(map, change)) & 0xFFFF : 0;
}

// MARK: - Any weight

static void setWeight(FontFile *font, int weight) {
    if ((font->weightAxis < 0 && font->sizeAxis < 0) || font->knownWeight == weight) return;
    Table bends = fontTable(font, "avar");
    size_t at = 8;
    for (int axis = 0; axis < font->axisCount; axis++) {
        double least = font->axes[axis].least, usual = font->axes[axis].usual, most = font->axes[axis].most, place = 0;
        double value = axis == font->weightAxis ? weight & WEIGHT_MASK : axis == font->sizeAxis && weight >> 10 ? (weight >> 10) / 4.0 : usual;
        value = value < least ? least : value > most ? most : value;
        if (value < usual && usual > least) place = (value - usual) / (usual - least); else if (value > usual && most > usual) place = (value - usual) / (most - usual);
        unsigned count = wordAt(bends, at);
        at += 2;
        for (unsigned index = 1; index < count; index++) {
            double from = signedAt(bends, at + index * 4 - 4) / 16384.0, to = signedAt(bends, at + index * 4) / 16384.0, first = signedAt(bends, at + index * 4 - 2) / 16384.0, last = signedAt(bends, at + index * 4 + 2) / 16384.0;
            if (place >= from && place <= to && to > from) { place = first + (place - from) / (to - from) * (last - first); break; }
        }
        at += count * 4;
        font->place[axis] = place;
    }
    font->knownWeight = weight;
}

static double shareOf(double place, double from, double peak, double to) {
    if (peak == 0 || from > peak || peak > to || (from < 0 && to > 0)) return 1;
    if (place == peak) return 1;
    if (place <= from || place >= to) return 0;
    return place < peak ? (place - from) / (peak - from) : (to - place) / (to - peak);
}

static int isPlain(const FontFile *font) { for (int axis = 0; axis < font->axisCount; axis++) if (font->place[axis] != 0) return 0; return 1; }

// A change from a store of them, as for widths.
static double storedChange(const FontFile *font, Table store, unsigned outer, unsigned inner) {
    Table regions = partOfTable(store, longAt(store, 2)), data = outer < wordAt(store, 6) ? partOfTable(store, longAt(store, 8 + outer * 4)) : (Table){ NULL, 0 };
    unsigned words = wordAt(data, 2) & 0x7FFF, count = wordAt(data, 4), axes = wordAt(regions, 0);
    int isLong = (wordAt(data, 2) & 0x8000) != 0;
    double sum = 0;
    if (inner >= wordAt(data, 0)) return 0;
    size_t row = (size_t)(isLong ? 2 : 1) * (count + words), at = 6 + count * 2 + inner * row;
    for (unsigned index = 0; index < count; index++) {
        int wide = index < words, change = isLong ? (wide ? (int)longAt(data, at) : signedAt(data, at)) : wide ? signedAt(data, at) : (int8_t)byteAt(data, at);
        at += (size_t)(wide ? 2 : 1) * (isLong ? 2 : 1);
        size_t region = 4 + (size_t)wordAt(data, 6 + index * 2) * axes * 6;
        double share = 1;
        for (unsigned axis = 0; axis < axes && share != 0; axis++) share *= shareOf(axis < (unsigned)font->axisCount ? font->place[axis] : 0, signedAt(regions, region + axis * 6) / 16384.0, signedAt(regions, region + axis * 6 + 2) / 16384.0, signedAt(regions, region + axis * 6 + 4) / 16384.0);
        sum += share * change;
    }
    return sum;
}

// MARK: - Glyphs of points

typedef struct { float x, y; uint8_t isOn, isLast, isKnown; } Point;

static Table glyphData(FontFile *font, unsigned glyph, uint8_t **owned) {
    Table places = fontTable(font, "loca");
    Entry *entry = entryOf(font, "glyf");
    *owned = NULL;
    if (!entry || glyph >= (unsigned)font->facts.glyphCount) return (Table){ NULL, 0 };
    uint32_t from = font->isLongLoca ? longAt(places, glyph * 4) : wordAt(places, glyph * 2) * 2u, to = font->isLongLoca ? longAt(places, glyph * 4 + 4) : wordAt(places, glyph * 2 + 2) * 2u;
    if (to <= from || to > entry->length) return (Table){ NULL, 0 };
    if (font->bytes) return (Table){ font->bytes + entry->start + from, to - from };
    *owned = malloc(to - from);
    if (!*owned || !readFrom(font, entry->start + from, *owned, to - from)) return (Table){ NULL, 0 };
    return (Table){ *owned, to - from };
}

static int readRun(Table data, size_t *at, int count, int isPoints, int *to) { // packed numbers: of points, or changes
    int done = 0, sum = 0;
    while (done < count && *at < data.length) {
        unsigned control = byteAt(data, (*at)++);
        int length = (int)(control & (isPoints ? 0x7F : 0x3F)) + 1;
        for (; length && done < count; length--) {
            int value = 0;
            if (isPoints) { if (control & 0x80) { value = (int)wordAt(data, *at); *at += 2; } else value = (int)byteAt(data, (*at)++); sum += value; value = sum; }
            else if (!(control & 0x80)) { if (control & 0x40) { value = signedAt(data, *at); *at += 2; } else value = (int8_t)byteAt(data, (*at)++); }
            to[done++] = value;
        }
    }
    return done;
}

static double between(double place, double from, double to, double moveFrom, double moveTo) { // of a point nothing is said about
    if (from == to) return moveFrom == moveTo ? moveFrom : 0;
    if (from > to) { double swap = from; from = to; to = swap; swap = moveFrom; moveFrom = moveTo; moveTo = swap; }
    return place <= from ? moveFrom : place >= to ? moveTo : moveFrom + (place - from) / (to - from) * (moveTo - moveFrom);
}

// Moves the points of a glyph to where they are in the chosen weight. The last four are its edges.
static void movePoints(FontFile *font, unsigned glyph, Point *points, int count, int hasLines) {
    if (isPlain(font)) return;
    Table all = fontTable(font, "gvar"), shared = partOfTable(all, longAt(all, 8)), data = partOfTable(all, longAt(all, 16));
    unsigned axes = wordAt(all, 4);
    if (glyph >= wordAt(all, 12) || axes != (unsigned)font->axisCount) return;
    int isLong = wordAt(all, 14) & 1;
    uint32_t from = isLong ? longAt(all, 20 + glyph * 4) : wordAt(all, 20 + glyph * 2) * 2u, to = isLong ? longAt(all, 24 + glyph * 4) : wordAt(all, 22 + glyph * 2) * 2u;
    if (to <= from) return;
    data = partOfTable(data, from);
    if (data.length > to - from) data.length = to - from;
    unsigned tuples = wordAt(data, 0);
    size_t at = wordAt(data, 2), head = 4;
    int *numbers = malloc((size_t)count * 4 * sizeof(int));
    float *moves = calloc((size_t)count * 4, sizeof(float));
    if (!numbers || !moves) { free(numbers); free(moves); return; }
    int *sharedPoints = numbers, *ownPoints = numbers + count, *across = ownPoints + count, *down = across + count, sharedCount = -1;
    #define READ_POINTS(place, points, total) { unsigned size = byteAt(data, place); place++; if (size & 0x80) size = (size & 0x7F) << 8 | byteAt(data, place++); total = size ? readRun(data, &place, (int)size < count ? (int)size : count, 1, points) : -1; }
    if (tuples & 0x8000) READ_POINTS(at, sharedPoints, sharedCount)
    float *sums = moves, *own = moves + count * 2;
    for (unsigned tuple = 0; tuple < (tuples & 0x0FFF); tuple++) {
        unsigned size = wordAt(data, head), index = wordAt(data, head + 2);
        Table peak = index & 0x8000 ? partOfTable(data, head + 4) : partOfTable(shared, (size_t)(index & 0x0FFF) * axes * 2);
        head += 4 + (index & 0x8000 ? axes * 2 : 0);
        double share = 1;
        for (unsigned axis = 0; axis < axes; axis++) {
            double top = signedAt(peak, axis * 2) / 16384.0, first = top < 0 ? top : 0, last = top > 0 ? top : 0;
            if (index & 0x4000) { first = signedAt(data, head + axis * 2) / 16384.0; last = signedAt(data, head + (axes + axis) * 2) / 16384.0; share *= shareOf(font->place[axis], first, top, last); }
            else if (top != 0) { double place = font->place[axis]; share *= place * top <= 0 || fabs(place) > fabs(top) + 1e-6 ? 0 : place / top; }
        }
        if (index & 0x4000) head += axes * 4;
        size_t next = at + size;
        if (share != 0) {
            int total = sharedCount, *which = sharedPoints;
            if (index & 0x2000) { READ_POINTS(at, ownPoints, total) which = ownPoints; }
            int changes = total < 0 ? count : total, isAll = total < 0;
            memset(across, 0, (size_t)count * 2 * sizeof(int));
            readRun(data, &at, changes, 0, across);
            readRun(data, &at, changes, 0, down);
            for (int point = 0; point < count; point++) points[point].isKnown = (uint8_t)isAll;
            memset(own, 0, (size_t)count * 2 * sizeof(float));
            for (int change = 0; change < changes; change++) {
                int point = isAll ? change : which[change];
                if (point < 0 || point >= count) continue;
                own[point * 2] = (float)across[change]; own[point * 2 + 1] = (float)down[change];
                points[point].isKnown = 1;
            }
            // Between two points that move the others move along with them.
            if (hasLines && !isAll) for (int start = 0; start < count - 4;) {
                int end = start, first = -1;
                while (end < count - 4 && !points[end].isLast) end++;
                if (end >= count - 4) break;
                for (int point = start; point <= end && first < 0; point++) if (points[point].isKnown) first = point;
                if (first >= 0) for (int before = first, turns = 0; !turns;) {
                    int after = before;
                    do { after = after == end ? start : after + 1; } while (!points[after].isKnown);
                    for (int point = before == end ? start : before + 1; point != after; point = point == end ? start : point + 1) {
                        own[point * 2] = (float)between(points[point].x, points[before].x, points[after].x, own[before * 2], own[after * 2]);
                        own[point * 2 + 1] = (float)between(points[point].y, points[before].y, points[after].y, own[before * 2 + 1], own[after * 2 + 1]);
                    }
                    before = after;
                    turns = after == first;
                }
                start = end + 1;
            }
            for (int point = 0; point < count * 2; point++) sums[point] += own[point] * (float)share;
        }
        at = next;
    }
    #undef READ_POINTS
    for (int point = 0; point < count; point++) { points[point].x += sums[point * 2]; points[point].y += sums[point * 2 + 1]; }
    free(numbers);
    free(moves);
}

// MARK: - Lines

static void addLine(LineList *lines, double fromX, double fromY, double toX, double toY) {
    if (lines->count >= 200000 || !(fabs(fromX) + fabs(fromY) + fabs(toX) + fabs(toY) < 1e6)) return;
    lines->list = growList(lines->list, lines->count, sizeof *lines->list);
    lines->list[lines->count++] = (Line){ (float)fromX, (float)fromY, (float)toX, (float)toY };
}

typedef struct { LineList *lines; const FontMatrix *matrix; double x, y, startX, startY; int isOpen; } Pencil;

static void place(const Pencil *pencil, double x, double y, double *toX, double *toY) { *toX = pencil->matrix->xx * x + pencil->matrix->xy * y + pencil->matrix->dx; *toY = pencil->matrix->yx * x + pencil->matrix->yy * y + pencil->matrix->dy; }
static void lineTo(Pencil *pencil, double x, double y) {
    double atX, atY;
    place(pencil, x, y, &atX, &atY);
    addLine(pencil->lines, pencil->x, pencil->y, atX, atY);
    pencil->x = atX; pencil->y = atY;
}
static void closeLine(Pencil *pencil) {
    if (pencil->isOpen && (pencil->x != pencil->startX || pencil->y != pencil->startY)) addLine(pencil->lines, pencil->x, pencil->y, pencil->startX, pencil->startY);
    pencil->isOpen = 0;
}
static void moveTo(Pencil *pencil, double x, double y) {
    closeLine(pencil);
    place(pencil, x, y, &pencil->x, &pencil->y);
    pencil->startX = pencil->x; pencil->startY = pencil->y;
    pencil->isOpen = 1;
}
static void bendTo(Pencil *pencil, double oneX, double oneY, double otherX, double otherY, double x, double y, int isCubic) {
    double a[2], b[2], c[2], from[2] = { pencil->x, pencil->y }, last[2] = { pencil->x, pencil->y };
    place(pencil, oneX, oneY, &a[0], &a[1]);
    place(pencil, isCubic ? otherX : x, isCubic ? otherY : y, &b[0], &b[1]);
    place(pencil, x, y, &c[0], &c[1]);
    double bend = isCubic ? fmax(fabs(from[0] - 2 * a[0] + b[0]) + fabs(from[1] - 2 * a[1] + b[1]), fabs(a[0] - 2 * b[0] + c[0]) + fabs(a[1] - 2 * b[1] + c[1])) * 3 : fabs(from[0] - 2 * a[0] + c[0]) + fabs(from[1] - 2 * a[1] + c[1]);
    int steps = (int)ceil(sqrt(bend * 1.6));
    if (steps < 1) steps = 1;
    if (steps > 40) steps = 40;
    for (int step = 1; step <= steps; step++) {
        double t = step / (double)steps, u = 1 - t, at[2];
        for (int axis = 0; axis < 2; axis++) at[axis] = isCubic ? u * u * u * from[axis] + 3 * u * u * t * a[axis] + 3 * u * t * t * b[axis] + t * t * t * c[axis] : u * u * from[axis] + 2 * u * t * a[axis] + t * t * c[axis];
        addLine(pencil->lines, last[0], last[1], at[0], at[1]);
        last[0] = at[0]; last[1] = at[1];
    }
    pencil->x = c[0]; pencil->y = c[1];
}

static void drawPoints(const Point *points, int count, const FontMatrix *matrix, LineList *lines) {
    Pencil pencil = { .lines = lines, .matrix = matrix };
    for (int start = 0; start < count;) {
        int end = start;
        while (end < count - 1 && !points[end].isLast) end++;
        int size = end - start + 1, first = -1;
        #define AT(index) points[start + (index) % size]
        for (int index = 0; index < size && first < 0; index++) if (AT(index).isOn) first = index;
        if (size > 1) {
            double x = first < 0 ? (AT(0).x + AT(size - 1).x) / 2 : AT(first).x, y = first < 0 ? (AT(0).y + AT(size - 1).y) / 2 : AT(first).y;
            int from = first < 0 ? 0 : first + 1, left = first < 0 ? size : size - 1;
            moveTo(&pencil, x, y);
            for (int index = 0; index < left; index++) {
                const Point *point = &AT(from + index);
                if (point->isOn) { lineTo(&pencil, point->x, point->y); continue; }
                double toX = x, toY = y;
                if (index + 1 < left) { const Point *next = &AT(from + index + 1); toX = next->isOn ? next->x : (point->x + next->x) / 2; toY = next->isOn ? next->y : (point->y + next->y) / 2; index += next->isOn; }
                bendTo(&pencil, point->x, point->y, 0, 0, toX, toY, 0);
            }
            closeLine(&pencil);
        }
        #undef AT
        start = end + 1;
    }
}

static int drawnParts;      // of the glyph being made, so that none takes forever

static void metricsOf(FontFile *font, unsigned glyph, int *advance, int *left) {
    Table metrics = fontTable(font, "hmtx");
    unsigned count = (unsigned)font->metricCount, index = glyph < count ? glyph : count ? count - 1 : 0;
    *advance = (int)wordAt(metrics, index * 4);
    *left = glyph < count ? signedAt(metrics, glyph * 4 + 2) : signedAt(metrics, count * 4 + (glyph - count) * 2);
}

// Without `lines` only the edges are wanted, and given in `edges`.
static void drawSimple(FontFile *font, unsigned glyph, const FontMatrix *matrix, LineList *lines, int depth, double *edges) {
    uint8_t *owned;
    Table data = glyphData(font, glyph, &owned);
    int runs = signedAt(data, 0), advance, left;
    size_t at = 10;
    metricsOf(font, glyph, &advance, &left);
    if (++drawnParts > 400) data.length = 0;
    if (data.length && runs >= 0) {
        int count = runs ? (int)wordAt(data, 10 + (size_t)(runs - 1) * 2) + 1 : 0;
        Point *points = count <= POINT_LIMIT ? calloc((size_t)count + 4, sizeof *points) : NULL;
        uint8_t *flags = points ? malloc((size_t)count + 1) : NULL;
        if (flags) {
            for (int run = 0; run < runs; run++) { unsigned last = wordAt(data, at + (size_t)run * 2); if ((int)last < count) points[last].isLast = 1; }
            at += (size_t)runs * 2;
            at += 2 + wordAt(data, at);
            for (int index = 0; index < count;) {
                uint8_t flag = (uint8_t)byteAt(data, at++);
                int times = flag & 8 ? (int)byteAt(data, at++) + 1 : 1;
                while (times-- && index < count) flags[index++] = flag;
            }
            for (int axis = 0; axis < 2; axis++) {
                int value = 0;
                for (int index = 0; index < count; index++) {
                    int isShort = flags[index] >> (1 + axis) & 1, isSame = flags[index] >> (4 + axis) & 1;
                    if (isShort) { int change = (int)byteAt(data, at++); value += isSame ? change : -change; } else if (!isSame) { value += signedAt(data, at); at += 2; }
                    if (axis) points[index].y = (float)value; else points[index].x = (float)value;
                }
            }
            for (int index = 0; index < count; index++) points[index].isOn = flags[index] & 1;
            points[count].x = (float)(signedAt(data, 2) - left);
            points[count + 1].x = points[count].x + (float)advance;
            movePoints(font, glyph, points, count + 4, 1);
            if (edges) { edges[0] = points[count].x; edges[1] = points[count + 1].x; }
            if (lines && count) drawPoints(points, count, matrix, lines);
        }
        free(flags);
        free(points);
    } else if (data.length) { // made of others
        typedef struct { unsigned glyph, flags; FontMatrix matrix; } Part;
        Part parts[64];
        Point places[64 + 4];
        int count = 0;
        memset(places, 0, sizeof places);
        for (unsigned flags = 32; flags & 32 && count < 64 && at < data.length;) {
            Part *part = &parts[count];
            flags = wordAt(data, at);
            *part = (Part){ wordAt(data, at + 2), flags, fontUnmoved };
            at += 4;
            int isPlace = flags & 2;
            double x = flags & 1 ? signedAt(data, at) : (int8_t)byteAt(data, at), y = flags & 1 ? signedAt(data, at + 2) : (int8_t)byteAt(data, at + 1);
            at += flags & 1 ? 4 : 2;
            places[count].x = isPlace ? (float)x : 0; places[count].y = isPlace ? (float)y : 0;     // the others hang on points, which nobody does
            if (flags & 8) { part->matrix.xx = part->matrix.yy = signedAt(data, at) / 16384.0; at += 2; }
            else if (flags & 0x40) { part->matrix.xx = signedAt(data, at) / 16384.0; part->matrix.yy = signedAt(data, at + 2) / 16384.0; at += 4; }
            else if (flags & 0x80) { part->matrix.xx = signedAt(data, at) / 16384.0; part->matrix.yx = signedAt(data, at + 2) / 16384.0; part->matrix.xy = signedAt(data, at + 4) / 16384.0; part->matrix.yy = signedAt(data, at + 6) / 16384.0; at += 8; }
            count++;
        }
        places[count].x = (float)(signedAt(data, 2) - left);
        places[count + 1].x = places[count].x + (float)advance;
        movePoints(font, glyph, places, count + 4, 0);
        if (edges) { edges[0] = places[count].x; edges[1] = places[count + 1].x; }
        if (lines && depth < NESTED_LIMIT) for (int index = 0; index < count; index++) {
            parts[index].matrix.dx = places[index].x; parts[index].matrix.dy = places[index].y;
            FontMatrix inner = joinedMatrix(*matrix, parts[index].matrix);
            drawSimple(font, parts[index].glyph, &inner, lines, depth + 1, NULL);
        }
    } else if (edges) { edges[0] = 0; edges[1] = advance; }
    free(owned);
}

// MARK: - Glyphs of Adobe's compact format (Technical Notes 5176 and 5177)

typedef struct { size_t start, data; unsigned count, size; } Index;      // things one after another
static Index readIndex(Table table, size_t at, size_t *after) {
    Index index = { at + 3, 0, wordAt(table, at), byteAt(table, at + 2) };
    if (!index.count || index.size < 1 || index.size > 4) { index.count = 0; *after = at + 2; return index; }
    index.data = at + 2 + (size_t)(index.count + 1) * index.size;
    uint32_t end = 0;
    for (unsigned part = 0; part < index.size; part++) end = end << 8 | byteAt(table, index.start + (size_t)index.count * index.size + part);
    *after = index.data + end;
    return index;
}
static Table partOfIndex(Table table, const Index *index, unsigned number) {
    uint32_t ends[2] = { 0, 0 };
    if (number >= index->count) return (Table){ NULL, 0 };
    for (int end = 0; end < 2; end++) for (unsigned part = 0; part < index->size; part++) ends[end] = ends[end] << 8 | byteAt(table, index->start + (size_t)(number + (unsigned)end) * index->size + part);
    Table result = partOfTable(table, index->data + ends[0]);
    if (ends[1] < ends[0]) return (Table){ NULL, 0 };
    if (result.length > ends[1] - ends[0]) result.length = ends[1] - ends[0];
    return result;
}

static int numberIn(Table table, int operator, double *values, int limit) { // of a list of settings; how many it has
    double stack[48];
    int count = 0;
    for (size_t at = 0; at < table.length;) {
        unsigned byte = byteAt(table, at++);
        if (byte <= 21) {
            int code = byte == 12 ? 1200 + (int)byteAt(table, at++) : (int)byte;
            if (code == operator) { for (int index = 0; index < count && index < limit; index++) values[index] = stack[index]; return count < limit ? count : limit; }
            count = 0;
            continue;
        }
        double value = 0;
        if (byte == 28) { value = signedAt(table, at); at += 2; } else if (byte == 29) { value = (int32_t)longAt(table, at); at += 4; }
        else if (byte == 30) {
            char text[40];
            int length = 0;
            for (int isDone = 0; !isDone && at < table.length;) { unsigned pair = byteAt(table, at++); for (int half = 4; half >= 0 && !isDone; half -= 4) { unsigned digit = pair >> half & 15; if (digit == 15) isDone = 1; else if (length < 36) { if (digit == 12) { text[length++] = 'e'; text[length++] = '-'; } else text[length++] = "0123456789.e--"[digit < 14 ? digit : 13]; } } }
            text[length] = 0;
            value = strtod(text, NULL);
        } else value = byte <= 246 ? (int)byte - 139 : byte <= 250 ? ((int)byte - 247) * 256 + (int)byteAt(table, at++) + 108 : -((int)byte - 251) * 256 - (int)byteAt(table, at++) - 108;
        if (count < 48) stack[count++] = value;
    }
    return 0;
}

typedef struct { Table all; Index shared, own; Pencil pencil; double stack[52], x, y; int count, hints, hasWidth, steps, isDone; } Runner;

static void runGlyph(Runner *run, Table code, int depth) {
    #define S run->stack
    #define MOVE(ax, ay) { run->x += (ax); run->y += (ay); }
    #define LINE(ax, ay) { MOVE(ax, ay) lineTo(&run->pencil, run->x, run->y); }
    #define BEND(ax, ay, bx, by, cx, cy) { double oneX = run->x + (ax), oneY = run->y + (ay), otherX = oneX + (bx), otherY = oneY + (by); run->x = otherX + (cx); run->y = otherY + (cy); bendTo(&run->pencil, oneX, oneY, otherX, otherY, run->x, run->y, 1); }
    for (size_t at = 0; at < code.length && !run->isDone && ++run->steps < 100000;) {
        unsigned byte = byteAt(code, at++);
        int count = run->count, from = 0;
        if (byte >= 32 || byte == 28) {
            double value;
            if (byte == 28) { value = signedAt(code, at); at += 2; } else if (byte == 255) { value = (int32_t)longAt(code, at) / 65536.0; at += 4; }
            else value = byte <= 246 ? (int)byte - 139 : byte <= 250 ? ((int)byte - 247) * 256 + (int)byteAt(code, at++) + 108 : -((int)byte - 251) * 256 - (int)byteAt(code, at++) - 108;
            if (run->count < 48) S[run->count++] = value;
            continue;
        }
        switch (byte) {
        case 1: case 3: case 18: case 23: run->hints += count / 2; run->hasWidth = 1; break;
        case 19: case 20: run->hints += count / 2; run->hasWidth = 1; at += (size_t)(run->hints + 7) / 8; break;
        case 21: case 22: case 4: {
            int wanted = byte == 21 ? 2 : 1;
            from = !run->hasWidth && count > wanted;
            run->hasWidth = 1;
            if (count >= wanted + from) { if (byte == 21) MOVE(S[from], S[from + 1]) else if (byte == 22) MOVE(S[from], 0) else MOVE(0, S[from]) }
            moveTo(&run->pencil, run->x, run->y);
            break;
        }
        case 5: for (; from + 1 < count; from += 2) LINE(S[from], S[from + 1]) break;
        case 6: case 7: for (int isDown = byte == 7; from < count; from++, isDown = !isDown) { if (isDown) LINE(0, S[from]) else LINE(S[from], 0) } break;
        case 8: for (; from + 5 < count; from += 6) BEND(S[from], S[from + 1], S[from + 2], S[from + 3], S[from + 4], S[from + 5]) break;
        case 24: for (; from + 7 < count; from += 6) BEND(S[from], S[from + 1], S[from + 2], S[from + 3], S[from + 4], S[from + 5]) if (from + 1 < count) LINE(S[from], S[from + 1]) break;
        case 25: for (; from + 7 < count; from += 2) LINE(S[from], S[from + 1]) if (from + 5 < count) BEND(S[from], S[from + 1], S[from + 2], S[from + 3], S[from + 4], S[from + 5]) break;
        case 26: { double more = count & 1 ? S[from++] : 0; for (; from + 3 < count; from += 4, more = 0) BEND(more, S[from], S[from + 1], S[from + 2], 0, S[from + 3]) break; }
        case 27: { double more = count & 1 ? S[from++] : 0; for (; from + 3 < count; from += 4, more = 0) BEND(S[from], more, S[from + 1], S[from + 2], S[from + 3], 0) break; }
        case 30: case 31: for (int isDown = byte == 30; from + 3 < count; from += 4, isDown = !isDown) {
            double last = count - from == 5 ? S[from + 4] : 0;
            if (isDown) BEND(0, S[from], S[from + 1], S[from + 2], S[from + 3], last) else BEND(S[from], 0, S[from + 1], S[from + 2], last, S[from + 3])
        } break;
        case 10: case 29: {
            if (!count) break;
            const Index *subs = byte == 10 ? &run->own : &run->shared;
            int number = (int)S[count - 1] + (subs->count < 1240 ? 107 : subs->count < 33900 ? 1131 : 32768);
            run->count--;
            if (depth < 10 && number >= 0) runGlyph(run, partOfIndex(run->all, subs, (unsigned)number), depth + 1);
            continue;
        }
        case 11: return;
        case 14: run->isDone = 1; break;
        case 12: {
            unsigned more = byteAt(code, at++);
            if (more == 34 && count >= 7) { BEND(S[0], 0, S[1], S[2], S[3], 0) BEND(S[4], 0, S[5], -S[2], S[6], 0) }
            else if (more == 35 && count >= 12) { BEND(S[0], S[1], S[2], S[3], S[4], S[5]) BEND(S[6], S[7], S[8], S[9], S[10], S[11]) }
            else if (more == 36 && count >= 9) { BEND(S[0], S[1], S[2], S[3], S[4], 0) BEND(S[5], 0, S[6], S[7], S[8], -(S[1] + S[3] + S[7])) }
            else if (more == 37 && count >= 11) {
                double dx = S[0] + S[2] + S[4] + S[6] + S[8], dy = S[1] + S[3] + S[5] + S[7] + S[9];
                int isFlat = fabs(dx) > fabs(dy);
                BEND(S[0], S[1], S[2], S[3], S[4], S[5]) BEND(S[6], S[7], S[8], S[9], isFlat ? S[10] : -dx, isFlat ? -dy : S[10])
            }
            break;
        }
        default: break;
        }
        run->count = 0;
    }
    #undef S
    #undef MOVE
    #undef LINE
    #undef BEND
}

static void drawCompact(FontFile *font, unsigned glyph, const FontMatrix *matrix, LineList *lines) {
    Table all = fontTable(font, "CFF ");
    size_t at = byteAt(all, 2);
    double values[4] = { 0, 0, 0, 0 };
    readIndex(all, at, &at);
    Index tops = readIndex(all, at, &at);
    Table top = partOfIndex(all, &tops, 0), settings = top;
    readIndex(all, at, &at);
    Runner run = { .all = all, .shared = readIndex(all, at, &at), .pencil = { .lines = lines, .matrix = matrix } };
    size_t after;
    if (!numberIn(top, 17, values, 1)) return;
    Index glyphs = readIndex(all, (size_t)fmax(0, values[0]), &after);
    if (numberIn(top, 1236, values, 1)) { // several sets of settings, and which one a glyph has
        Index sets = readIndex(all, (size_t)fmax(0, values[0]), &after);
        unsigned set = 0;
        if (numberIn(top, 1237, values, 1)) {
            Table choice = partOfTable(all, (size_t)fmax(0, values[0]));
            if (byteAt(choice, 0) == 0) set = byteAt(choice, 1 + glyph);
            else for (unsigned range = 0; range < wordAt(choice, 1) && wordAt(choice, 3 + range * 3) <= glyph; range++) set = byteAt(choice, 5 + range * 3);
        }
        settings = partOfIndex(all, &sets, set);
    }
    if (numberIn(settings, 18, values, 2) == 2) {
        size_t start = (size_t)fmax(0, values[1]);
        Table own = partOfTable(all, start);
        if (own.length > (size_t)fmax(0, values[0])) own.length = (size_t)fmax(0, values[0]);
        if (numberIn(own, 19, values, 1)) run.own = readIndex(all, start + (size_t)fmax(0, values[0]), &after);
    }
    runGlyph(&run, partOfIndex(all, &glyphs, glyph), 0);
    closeLine(&run.pencil);
}

void outlineGlyph(FontFile *font, unsigned glyph, int weight, const FontMatrix *matrix, LineList *lines) {
    FontMatrix inUnits = joinedMatrix(*matrix, (FontMatrix){ font->unit, 0, 0, font->unit, 0, 0 });
    setWeight(font, weight);
    drawnParts = 0;
    if (font->isCompact) drawCompact(font, glyph, &inUnits, lines); else if (font->hasOutlines) drawSimple(font, glyph, &inUnits, lines, 0, NULL);
}

// MARK: - Widths

double glyphAdvance(FontFile *font, unsigned glyph, int weight) {
    int advance, left;
    metricsOf(font, glyph, &advance, &left);
    setWeight(font, weight);
    if (isPlain(font)) return advance * font->unit;
    Table changes = fontTable(font, "HVAR");
    if (changes.length) {
        unsigned outer = 0, inner = glyph;
        uint32_t place = longAt(changes, 8);
        if (place) {
            Table map = partOfTable(changes, place);
            int isLong = byteAt(map, 0) == 1;
            uint32_t count = isLong ? longAt(map, 2) : wordAt(map, 2), index = glyph < count ? glyph : count ? count - 1 : 0, entry = 0;
            unsigned format = byteAt(map, 1), size = (format >> 4 & 3) + 1, bits = (format & 15) + 1;
            for (unsigned part = 0; part < size; part++) entry = entry << 8 | byteAt(map, (isLong ? 6u : 4u) + (size_t)index * size + part);
            outer = entry >> bits;
            inner = entry & ((1u << bits) - 1);
        }
        return (advance + storedChange(font, partOfTable(changes, longAt(changes, 4)), outer, inner)) * font->unit;
    }
    double edges[2] = { 0, advance };
    drawnParts = 0;
    if (font->hasOutlines && !font->isCompact) drawSimple(font, glyph, &fontUnmoved, NULL, 0, edges);
    return (edges[1] - edges[0]) * font->unit;
}

static int placeInCoverage(Table coverage, unsigned glyph) { // -1: it is not there
    unsigned format = wordAt(coverage, 0), least = 0, most = wordAt(coverage, 2);
    while (least < most) {
        unsigned middle = (least + most) / 2;
        size_t at = 4 + middle * (format == 1 ? 2 : 6);
        unsigned first = wordAt(coverage, at), last = format == 1 ? first : wordAt(coverage, at + 2);
        if (glyph < first) most = middle; else if (glyph > last) least = middle + 1; else return format == 1 ? (int)middle : (int)(wordAt(coverage, at + 4) + glyph - first);
    }
    return -1;
}

static unsigned classIn(Table classes, unsigned glyph) {
    if (wordAt(classes, 0) == 1) { unsigned first = wordAt(classes, 2); return glyph >= first && glyph - first < wordAt(classes, 4) ? wordAt(classes, 6 + (glyph - first) * 2) : 0; }
    for (unsigned least = 0, most = wordAt(classes, 2); least < most;) {
        unsigned middle = (least + most) / 2;
        size_t at = 4 + middle * 6;
        if (glyph < wordAt(classes, at)) most = middle; else if (glyph > wordAt(classes, at + 2)) least = middle + 1; else return wordAt(classes, at + 4);
    }
    return 0;
}

static int bitsIn(unsigned value) { int count = 0; for (; value; value &= value - 1) count++; return count; }

// The lookups a feature has, whatever the script; how many.
static int lookupsOf(Table layout, uint32_t feature, unsigned *lookups, int limit) {
    Table features = partOfTable(layout, wordAt(layout, 6));
    int count = 0;
    for (unsigned index = 0; index < wordAt(features, 0) && index < 400; index++) {
        if (longAt(features, 2 + index * 6) != feature) continue;
        Table one = partOfTable(features, wordAt(features, 6 + index * 6));
        for (unsigned part = 0; part < wordAt(one, 2) && part < 64; part++) {
            unsigned lookup = wordAt(one, 4 + part * 2);
            int isNew = 1;
            for (int before = 0; before < count; before++) isNew &= lookups[before] != lookup;
            if (isNew && count < limit) lookups[count++] = lookup;
        }
    }
    return count;
}

static int pairChange(Table pair, unsigned left, unsigned right, int *change) {
    int place = placeInCoverage(partOfTable(pair, wordAt(pair, 2)), left);
    unsigned first = wordAt(pair, 4), second = wordAt(pair, 6), size = (unsigned)(bitsIn(first) + bitsIn(second)) * 2;
    size_t skip = (size_t)bitsIn(first & 3) * 2;
    if (place < 0) return 0;
    if (wordAt(pair, 0) == 1) {
        Table set = partOfTable(pair, wordAt(pair, 10 + (size_t)place * 2));
        for (unsigned least = 0, most = wordAt(set, 0); least < most;) {
            unsigned middle = (least + most) / 2;
            size_t at = 2 + (size_t)middle * (size + 2);
            unsigned other = wordAt(set, at);
            if (right < other) most = middle; else if (right > other) least = middle + 1; else { *change = first & 4 ? signedAt(set, at + 2 + skip) : 0; return 1; }
        }
        return 0;
    }
    if (wordAt(pair, 0) != 2) return 0;
    unsigned leftClass = classIn(partOfTable(pair, wordAt(pair, 8)), left), rightClass = classIn(partOfTable(pair, wordAt(pair, 10)), right);
    if (leftClass >= wordAt(pair, 12) || rightClass >= wordAt(pair, 14)) return 0;
    *change = first & 4 ? signedAt(pair, 16 + ((size_t)leftClass * wordAt(pair, 14) + rightClass) * size + skip) : 0;
    return 1;
}

double kerningBetween(FontFile *font, unsigned left, unsigned right) {
    Table layout = fontTable(font, "GPOS");
    if (layout.length) {
        unsigned lookups[32];
        int count = lookupsOf(layout, tagOf("kern"), lookups, 32), sum = 0;
        Table all = partOfTable(layout, wordAt(layout, 8));
        for (int index = 0; index < count; index++) {
            Table lookup = partOfTable(all, wordAt(all, 2 + (size_t)lookups[index] * 2));
            unsigned kind = wordAt(lookup, 0);
            for (unsigned part = 0; part < wordAt(lookup, 4) && part < 256; part++) {
                Table one = partOfTable(lookup, wordAt(lookup, 6 + part * 2));
                unsigned real = kind;
                int change = 0;
                if (kind == 9) { real = wordAt(one, 2); one = partOfTable(one, longAt(one, 4)); }
                if (real == 2 && pairChange(one, left, right, &change)) { sum += change; break; }
            }
        }
        if (count) return sum * font->unit;
    }
    Table old = fontTable(font, "kern");
    if (!old.length || wordAt(old, 0) != 0 || wordAt(old, 8) >> 8 != 0) return 0;
    uint32_t wanted = left << 16 | right;
    for (unsigned least = 0, most = wordAt(old, 10); least < most;) {
        unsigned middle = (least + most) / 2;
        uint32_t pair = longAt(old, 18 + (size_t)middle * 6);
        if (wanted < pair) most = middle; else if (wanted > pair) least = middle + 1; else return signedAt(old, 22 + (size_t)middle * 6) * font->unit;
    }
    return 0;
}

// MARK: - Several characters in one

int joinGlyphs(FontFile *font, const unsigned *glyphs, int count, unsigned *joined) {
    Table layout = fontTable(font, "GSUB"), all = partOfTable(layout, wordAt(layout, 8));
    unsigned lookups[32];
    int found = lookupsOf(layout, tagOf("ccmp"), lookups, 32), best = 0;
    for (int index = 0; index < found; index++) {
        Table lookup = partOfTable(all, wordAt(all, 2 + (size_t)lookups[index] * 2));
        for (unsigned part = 0; part < wordAt(lookup, 4) && part < 256; part++) {
            Table one = partOfTable(lookup, wordAt(lookup, 6 + part * 2));
            unsigned kind = wordAt(lookup, 0);
            if (kind == 7) { kind = wordAt(one, 2); one = partOfTable(one, longAt(one, 4)); }
            if (kind != 4) continue;
            int place = placeInCoverage(partOfTable(one, wordAt(one, 2)), glyphs[0]);
            if (place < 0) continue;
            Table set = partOfTable(one, wordAt(one, 6 + (size_t)place * 2));
            for (unsigned choice = 0; choice < wordAt(set, 0); choice++) {
                Table parts = partOfTable(set, wordAt(set, 2 + choice * 2));
                int size = (int)wordAt(parts, 2), isSame = size > best && size <= count;
                for (int glyph = 1; glyph < size && isSame; glyph++) isSame = wordAt(parts, 4 + (size_t)(glyph - 1) * 2) == glyphs[glyph];
                if (isSame) { best = size; *joined = wordAt(parts, 0); }
            }
        }
    }
    return best;
}

// MARK: - From lines to pixels

// Every line adds, right of it, as much as it is high; what is summed up along a row is how much is inside.
void coverLines(const LineList *lines, double left, double top, int width, int height, uint8_t *coverage) {
    if (width <= 0 || height <= 0) return;
    size_t rowSize = (size_t)width + 2;
    float *sums = calloc(rowSize * (size_t)height, sizeof *sums);
    if (!sums) return;
    for (int index = 0; index < lines->count; index++) {
        const Line *line = &lines->list[index];
        double fromX = line->fromX - left, fromY = line->fromY - top, toX = line->toX - left, toY = line->toY - top, way = 1;
        if (fromY == toY) continue;
        if (fromY > toY) { double swap = fromX; fromX = toX; toX = swap; swap = fromY; fromY = toY; toY = swap; way = -1; }
        if (toY <= 0 || fromY >= height) continue;
        double step = (toX - fromX) / (toY - fromY), x = fromX;
        if (fromY < 0) { x -= fromY * step; fromY = 0; }
        int last = toY > height ? height : (int)ceil(toY);
        for (int row = (int)fromY; row < last; row++) {
            float *sum = sums + (size_t)row * rowSize;
            double high = fmin(row + 1, toY) - fmax(row, fromY), next = x + step * high, amount = high * way, one = fmin(x, next), other = fmax(x, next);
            x = next;
            if (other <= 0) { sum[0] += (float)amount; continue; }
            if (one >= width) continue;
            if (one < 0) one = 0;
            if (other > width) other = width;
            int first = (int)one, end = (int)ceil(other);
            if (end <= first + 1) {
                double middle = (one + other) / 2 - first;
                sum[first] += (float)(amount * (1 - middle));
                sum[first + 1] += (float)(amount * middle);
                continue;
            }
            double each = 1 / (other - one), begins = 1 - (one - first), before = 0.5 * each * begins * begins, done = before;
            sum[first] += (float)(amount * before);
            for (int column = first + 1; column < end; column++) { // how much is inside of this one, less the one before
                double part = other - column, cover = column + 1 < end ? each * (column + 0.5 - one) : each * ((column - one) * part + part * part / 2) + 1 - part;
                sum[column] += (float)(amount * (cover - done));
                done = cover;
            }
            sum[end] += (float)(amount * (1 - done));
        }
    }
    for (int row = 0; row < height; row++) {
        float *sum = sums + (size_t)row * rowSize, inside = 0;
        uint8_t *to = coverage + (size_t)row * (size_t)width;
        for (int column = 0; column < width; column++) {
            inside += sum[column];
            float part = inside < 0 ? -inside : inside;
            int value = to[column] + (int)((part > 1 ? 1 : part) * 255 + 0.5f);
            to[column] = (uint8_t)(value > 255 ? 255 : value);
        }
    }
    free(sums);
}
