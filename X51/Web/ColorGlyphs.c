// Glyphs in colors (the tables COLR and CPAL), as emoji are: shapes painted over each other, with
// gradients, turned and put together.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Fonts.h"

#define DEEPEST 24
#define PAINT_LIMIT 4000        // of one glyph, so that none takes forever
#define STOP_COUNT 64

typedef struct { int width, height; uint32_t *pixels; } Canvas;     // premultiplied
typedef struct { FontFile *font; Table colors, palette; uint32_t textColor; int painted; } Scene;

static double shareAt(Table table, size_t at) { return signedAt(table, at) / 16384.0; }
static uint32_t threeAt(Table table, size_t at) { return byteAt(table, at) << 16 | wordAt(table, at + 1); }

static uint32_t scaledBy(uint32_t color, unsigned strength) { // 0 to 255
    uint32_t result = 0;
    for (int shift = 0; shift < 32; shift += 8) result |= ((color >> shift & 255) * strength + 127) / 255 << shift;
    return result;
}
static uint32_t over(uint32_t color, uint32_t under) {
    uint32_t kept = 255 - (color >> 24), result = 0;
    for (int shift = 0; shift < 32; shift += 8) { uint32_t part = (color >> shift & 255) + ((under >> shift & 255) * kept + 127) / 255; result |= (part > 255 ? 255 : part) << shift; }
    return result;
}

static uint32_t colorAt(const Scene *scene, unsigned number, double strength) { // premultiplied
    uint32_t color = scene->textColor;
    if (number != 0xFFFF) { // blue, green, red and how strong
        size_t at = longAt(scene->palette, 8) + (size_t)(wordAt(scene->palette, 12) + number) * 4;
        color = byteAt(scene->palette, at + 3) << 24 | byteAt(scene->palette, at + 2) << 16 | byteAt(scene->palette, at + 1) << 8 | byteAt(scene->palette, at);
    }
    uint32_t alpha = (uint32_t)((color >> 24) * fmax(0, fmin(1, strength)) + 0.5);
    return scaledBy(color | 0xFF000000, alpha);
}

static void fill(Canvas *canvas, const uint8_t *clip, uint32_t color) {
    for (size_t index = 0; index < (size_t)canvas->width * (size_t)canvas->height; index++) {
        unsigned strength = clip ? clip[index] : 255;
        if (strength) canvas->pixels[index] = over(strength == 255 ? color : scaledBy(color, strength), canvas->pixels[index]);
    }
}

typedef struct { int count, extend; double places[STOP_COUNT]; uint32_t colors[STOP_COUNT]; } Stops;

static void readStops(const Scene *scene, Table line, int varies, Stops *stops) {
    stops->extend = (int)byteAt(line, 0);
    stops->count = (int)wordAt(line, 1);
    if (stops->count > STOP_COUNT) stops->count = STOP_COUNT;
    for (int index = 0; index < stops->count; index++) {
        size_t at = 3 + (size_t)index * (varies ? 10 : 6);
        double place = shareAt(line, at);
        uint32_t color = colorAt(scene, wordAt(line, at + 2), shareAt(line, at + 4));
        int to = index;
        for (; to > 0 && stops->places[to - 1] > place; to--) { stops->places[to] = stops->places[to - 1]; stops->colors[to] = stops->colors[to - 1]; }
        stops->places[to] = place;
        stops->colors[to] = color;
    }
}

static uint32_t shadeAt(const Stops *stops, double at) {
    double first = stops->places[0], last = stops->places[stops->count - 1], whole = last - first;
    if (whole <= 0) return stops->colors[at < first ? 0 : stops->count - 1];
    if (stops->extend == 1) at = first + (at - first) - floor((at - first) / whole) * whole;
    else if (stops->extend == 2) { at = fmod(fabs(at - first), whole * 2); at = first + (at > whole ? whole * 2 - at : at); }
    if (at <= first) return stops->colors[0];
    if (at >= last) return stops->colors[stops->count - 1];
    int next = 1;
    while (stops->places[next] < at) next++;
    double part = stops->places[next] > stops->places[next - 1] ? (at - stops->places[next - 1]) / (stops->places[next] - stops->places[next - 1]) : 1;
    uint32_t from = stops->colors[next - 1], to = stops->colors[next], result = 0;
    for (int shift = 0; shift < 32; shift += 8) result |= (uint32_t)((from >> shift & 255) * (1 - part) + (to >> shift & 255) * part + 0.5) << shift;
    return result;
}

static void fillGradient(const Scene *scene, Table paint, const FontMatrix *matrix, Canvas *canvas, const uint8_t *clip) {
    unsigned format = byteAt(paint, 0);
    Stops stops;
    readStops(scene, partOfTable(paint, threeAt(paint, 1)), format & 1, &stops);
    double whole = matrix->xx * matrix->yy - matrix->xy * matrix->yx, n[6];
    if (!stops.count || fabs(whole) < 1e-12) return;
    for (int index = 0; index < 6; index++) n[index] = signedAt(paint, 4 + (size_t)index * 2);
    if ((format & ~1u) == 6) { n[2] = wordAt(paint, 8); n[5] = wordAt(paint, 14); }
    double acrossX = 0, acrossY = 0, length = 0;
    if ((format & ~1u) == 4) { // along the first line, as far as it is not along the second
        double dx = n[2] - n[0], dy = n[3] - n[1], sideX = n[4] - n[0], sideY = n[5] - n[1], square = sideX * sideX + sideY * sideY, part;
        if (square <= 0) return;
        part = (dx * -sideY + dy * sideX) / square;
        acrossX = -sideY * part; acrossY = sideX * part;
        length = acrossX * acrossX + acrossY * acrossY;
        if (length <= 0) return;
    }
    for (int row = 0; row < canvas->height; row++) for (int column = 0; column < canvas->width; column++) {
        size_t index = (size_t)row * (size_t)canvas->width + (size_t)column;
        unsigned strength = clip ? clip[index] : 255;
        if (!strength) continue;
        double px = column + 0.5 - matrix->dx, py = row + 0.5 - matrix->dy, x = (matrix->yy * px - matrix->xy * py) / whole, y = (matrix->xx * py - matrix->yx * px) / whole, at;
        if (length > 0) at = ((x - n[0]) * acrossX + (y - n[1]) * acrossY) / length;
        else if ((format & ~1u) == 6) { // the largest circle between the two that goes through it
            double cx = n[3] - n[0], cy = n[4] - n[1], dr = n[5] - n[2], dx = x - n[0], dy = y - n[1], a = cx * cx + cy * cy - dr * dr, b = dx * cx + dy * cy + n[2] * dr, c = dx * dx + dy * dy - n[2] * n[2];
            if (fabs(a) < 1e-9) { if (fabs(b) < 1e-9) continue; at = c / (2 * b); if (n[2] + at * dr < 0) continue; }
            else {
                double inside = b * b - a * c;
                if (inside < 0) continue;
                double root = sqrt(inside), one = (b + root) / a, other = (b - root) / a;
                at = fmax(one, other);
                if (n[2] + at * dr < 0) at = fmin(one, other);
                if (n[2] + at * dr < 0) continue;
            }
        } else {
            double from = shareAt(paint, 8) * 0.5, to = shareAt(paint, 10) * 0.5, turn = atan2(y - n[1], x - n[0]) / (2 * M_PI);
            turn -= floor(turn);
            if (to <= from) continue;
            at = (turn - from) / (to - from);
        }
        uint32_t color = shadeAt(&stops, at);
        canvas->pixels[index] = over(strength == 255 ? color : scaledBy(color, strength), canvas->pixels[index]);
    }
}

static uint32_t together(uint32_t color, uint32_t under, unsigned how) {
    unsigned alpha = color >> 24, below = under >> 24;
    double parts[4];
    switch (how) {
    case 0: return 0;
    case 1: return color;
    case 2: return under;
    case 3: return over(color, under);
    case 4: return over(under, color);
    case 5: return scaledBy(color, below);
    case 6: return scaledBy(under, alpha);
    case 7: return scaledBy(color, 255 - below);
    case 8: return scaledBy(under, 255 - alpha);
    case 9: return over(scaledBy(color, below), scaledBy(under, 255)) ;
    case 10: return over(scaledBy(under, alpha), color);
    case 11: return over(scaledBy(color, 255 - below), scaledBy(under, 255 - alpha));
    default: break;
    }
    double a = alpha / 255.0, b = below / 255.0;
    for (int index = 0; index < 3; index++) {
        double one = (color >> index * 8 & 255) / 255.0, other = (under >> index * 8 & 255) / 255.0, s = a > 0 ? one / a : 0, d = b > 0 ? other / b : 0, mixed;
        switch (how) {
        case 12: mixed = fmin(1, s + d); break;
        case 13: mixed = s + d - s * d; break;
        case 14: mixed = d <= 0.5 ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d); break;
        case 15: mixed = fmin(s, d); break;
        case 16: mixed = fmax(s, d); break;
        case 17: mixed = d <= 0 ? 0 : s >= 1 ? 1 : fmin(1, d / (1 - s)); break;
        case 18: mixed = d >= 1 ? 1 : s <= 0 ? 0 : 1 - fmin(1, (1 - d) / s); break;
        case 19: mixed = s <= 0.5 ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d); break;
        case 20: { double g = d <= 0.25 ? ((16 * d - 12) * d + 4) * d : sqrt(d); mixed = s <= 0.5 ? d - (1 - 2 * s) * d * (1 - d) : d + (2 * s - 1) * (g - d); break; }
        case 21: mixed = fabs(s - d); break;
        case 22: mixed = s + d - 2 * s * d; break;
        case 23: mixed = s * d; break;
        default: mixed = s; break;
        }
        parts[index] = one * (1 - b) + other * (1 - a) + a * b * mixed;
    }
    parts[3] = a + b - a * b;
    uint32_t result = 0;
    for (int index = 0; index < 4; index++) result |= (uint32_t)(fmax(0, fmin(1, parts[index])) * 255 + 0.5) << index * 8;
    return result;
}

static Table paintOf(const Scene *scene, unsigned glyph) {
    Table list = partOfTable(scene->colors, longAt(scene->colors, 14));
    if (!wordAt(scene->colors, 0) || !longAt(scene->colors, 14)) return (Table){ NULL, 0 };
    for (uint32_t least = 0, most = longAt(list, 0); least < most;) {
        uint32_t middle = (least + most) / 2;
        size_t at = 4 + (size_t)middle * 6;
        if (at >= list.length || glyph < wordAt(list, at)) most = middle; else if (glyph > wordAt(list, at)) least = middle + 1; else return partOfTable(list, longAt(list, at + 2));
    }
    return (Table){ NULL, 0 };
}

static void paintInto(Scene *scene, Table paint, FontMatrix matrix, Canvas *canvas, const uint8_t *clip, int depth) {
    unsigned format = byteAt(paint, 0), kind = format & 1 && format != 1 && format != 11 ? format - 1 : format;
    size_t count = (size_t)canvas->width * (size_t)canvas->height;
    if (!paint.length || depth > DEEPEST || ++scene->painted > PAINT_LIMIT) return;
    if (kind == 1) {
        Table layers = partOfTable(scene->colors, longAt(scene->colors, 18));
        uint32_t first = longAt(paint, 2);
        for (unsigned index = 0; index < byteAt(paint, 1); index++) paintInto(scene, partOfTable(layers, longAt(layers, 4 + ((size_t)first + index) * 4)), matrix, canvas, clip, depth + 1);
    } else if (kind == 2) fill(canvas, clip, colorAt(scene, wordAt(paint, 1), shareAt(paint, 3)));
    else if (kind == 4 || kind == 6 || kind == 8) fillGradient(scene, paint, &matrix, canvas, clip);
    else if (kind == 10) {
        const FontFacts *facts = factsOf(scene->font);
        double units = 1.0 / wordAt(fontTable(scene->font, "head"), 18);
        FontMatrix whole = joinedMatrix(matrix, (FontMatrix){ 1 / units, 0, 0, 1 / units, 0, 0 });     // outlines are in parts of the size
        LineList lines = { NULL, 0 };
        uint8_t *cover = calloc(count, 1);
        if (cover) {
            outlineGlyph(scene->font, wordAt(paint, 4), facts->isVariable ? 400 : 0, &whole, &lines);
            coverLines(&lines, 0, 0, canvas->width, canvas->height, cover);
            if (clip) for (size_t index = 0; index < count; index++) cover[index] = (uint8_t)((cover[index] * clip[index] + 127) / 255);
            paintInto(scene, partOfTable(paint, threeAt(paint, 1)), matrix, canvas, cover, depth + 1);
        }
        free(lines.list);
        free(cover);
    } else if (kind == 11) paintInto(scene, paintOf(scene, wordAt(paint, 1)), matrix, canvas, clip, depth + 1);
    else if (kind >= 12 && kind < 32) {
        FontMatrix change = fontUnmoved;
        double centerX = 0, centerY = 0;
        if (kind == 12) {
            Table six = partOfTable(paint, threeAt(paint, 4));
            double n[6];
            for (int index = 0; index < 6; index++) n[index] = (int32_t)longAt(six, (size_t)index * 4) / 65536.0;
            change = (FontMatrix){ n[0], n[1], n[2], n[3], n[4], n[5] };
        } else if (kind == 14) { change.dx = signedAt(paint, 4); change.dy = signedAt(paint, 6); }
        else if (kind == 16 || kind == 18) { change.xx = shareAt(paint, 4); change.yy = shareAt(paint, 6); if (kind == 18) { centerX = signedAt(paint, 8); centerY = signedAt(paint, 10); } }
        else if (kind == 20 || kind == 22) { change.xx = change.yy = shareAt(paint, 4); if (kind == 22) { centerX = signedAt(paint, 6); centerY = signedAt(paint, 8); } }
        else if (kind == 24 || kind == 26) { double turn = shareAt(paint, 4) * M_PI; change.xx = change.yy = cos(turn); change.yx = sin(turn); change.xy = -sin(turn); if (kind == 26) { centerX = signedAt(paint, 6); centerY = signedAt(paint, 8); } }
        else { change.xy = tan(-shareAt(paint, 4) * M_PI); change.yx = tan(shareAt(paint, 6) * M_PI); if (kind == 30) { centerX = signedAt(paint, 8); centerY = signedAt(paint, 10); } }
        if (centerX != 0 || centerY != 0) change = joinedMatrix(joinedMatrix((FontMatrix){ 1, 0, 0, 1, centerX, centerY }, change), (FontMatrix){ 1, 0, 0, 1, -centerX, -centerY });
        paintInto(scene, partOfTable(paint, threeAt(paint, 1)), joinedMatrix(matrix, change), canvas, clip, depth + 1);
    } else if (kind == 32) {
        Canvas both[2] = { *canvas, *canvas };
        both[0].pixels = calloc(count, 4); both[1].pixels = calloc(count, 4);
        if (both[0].pixels && both[1].pixels) {
            paintInto(scene, partOfTable(paint, threeAt(paint, 1)), matrix, &both[0], NULL, depth + 1);
            paintInto(scene, partOfTable(paint, threeAt(paint, 5)), matrix, &both[1], NULL, depth + 1);
            for (size_t index = 0; index < count; index++) {
                uint32_t color = together(both[0].pixels[index], both[1].pixels[index], byteAt(paint, 4));
                unsigned strength = clip ? clip[index] : 255;
                if (strength && color) canvas->pixels[index] = over(strength == 255 ? color : scaledBy(color, strength), canvas->pixels[index]);
            }
        }
        free(both[0].pixels);
        free(both[1].pixels);
    }
}

int colorGlyph(FontFile *font, unsigned glyph, double perEm, uint32_t textColor, uint32_t **pixels, int *x, int *y, int *width, int *height) {
    Scene scene = { font, fontTable(font, "COLR"), fontTable(font, "CPAL"), textColor, 0 };
    const FontFacts *facts = factsOf(font);
    Table paint = paintOf(&scene, glyph);
    unsigned first = 0, count = 0;
    if (!paint.length) for (unsigned least = 0, most = wordAt(scene.colors, 2); least < most;) { // only layers in one color each
        unsigned middle = (least + most) / 2;
        size_t at = longAt(scene.colors, 4) + (size_t)middle * 6;
        if (glyph < wordAt(scene.colors, at)) most = middle; else if (glyph > wordAt(scene.colors, at)) least = middle + 1; else { first = wordAt(scene.colors, at + 2); count = wordAt(scene.colors, at + 4); break; }
    }
    if (!paint.length && !count) return 0;
    double units = 1.0 / wordAt(fontTable(font, "head"), 18), wide = glyphAdvance(font, glyph, 400);
    *x = (int)floor(-0.06 * perEm); *y = (int)floor(-(facts->ascent + 0.06) * perEm);
    *width = (int)ceil((wide + 0.06) * perEm) - *x; *height = (int)ceil((facts->descent + 0.06) * perEm) - *y;
    if (*width < 1 || *height < 1 || *width > 4000 || *height > 4000) return 0;
    Canvas canvas = { *width, *height, calloc((size_t)*width * (size_t)*height, 4) };
    if (!canvas.pixels) return 0;
    FontMatrix matrix = { perEm * units, 0, 0, -perEm * units, -*x, -*y };
    if (paint.length) paintInto(&scene, paint, matrix, &canvas, NULL, 0);
    else for (unsigned layer = first; layer < first + count && layer < first + 200; layer++) {
        size_t at = longAt(scene.colors, 8) + (size_t)layer * 4;
        FontMatrix whole = { perEm, 0, 0, -perEm, -*x, -*y };
        LineList lines = { NULL, 0 };
        uint8_t *cover = calloc((size_t)*width * (size_t)*height, 1);
        if (cover) { outlineGlyph(font, wordAt(scene.colors, at), 400, &whole, &lines); coverLines(&lines, 0, 0, *width, *height, cover); fill(&canvas, cover, colorAt(&scene, wordAt(scene.colors, at + 2), 1)); }
        free(cover);
        free(lines.list);
    }
    *pixels = canvas.pixels;
    return 1;
}
