// Drawings made of shapes (SVG): from the elements and their styles to pixels, in whatever size
// they are shown. Everything becomes areas with straight sides, which are filled a part of a
// pixel's height at a time.
//
// Left out so far: light in filters, markers, text along a path, moving things and HTML inside.
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define NESTED_LIMIT 12             // things that are seen in other places in things like that, and layers in layers
#define ELEMENT_LIMIT 60000         // that are drawn for one picture: what repeats itself could go on for ever
#define DOT_LIMIT 2000000           // likewise, corners of shapes
#define FAR 1e7                     // no place is farther away, in pixels
#define LARGEST_DRAWN 4000000.0     // pixels; a larger one is stretched

// MARK: - Places

typedef struct { double x, y; } Dot;
typedef struct { double a, b, c, d, e, f; } Matrix;        // x' = a x + c y + e, y' = b x + d y + f
static const Matrix unmoved = { 1, 0, 0, 1, 0, 0 };

static Matrix joined(Matrix outer, Matrix inner) {
    return (Matrix){ outer.a * inner.a + outer.c * inner.b, outer.b * inner.a + outer.d * inner.b, outer.a * inner.c + outer.c * inner.d, outer.b * inner.c + outer.d * inner.d,
                     outer.a * inner.e + outer.c * inner.f + outer.e, outer.b * inner.e + outer.d * inner.f + outer.f };
}
static Matrix moved(Matrix matrix, double x, double y) { return joined(matrix, (Matrix){ 1, 0, 0, 1, x, y }); }
static Matrix scaled(Matrix matrix, double x, double y) { return joined(matrix, (Matrix){ x, 0, 0, y, 0, 0 }); }
static Dot placed(const Matrix *matrix, Dot dot) { return (Dot){ matrix->a * dot.x + matrix->c * dot.y + matrix->e, matrix->b * dot.x + matrix->d * dot.y + matrix->f }; }
static double scaleOf(const Matrix *matrix) { return sqrt(fabs(matrix->a * matrix->d - matrix->b * matrix->c)); }
static int turnBack(const Matrix *matrix, Matrix *back) {
    double size = matrix->a * matrix->d - matrix->b * matrix->c;
    if (!(fabs(size) > 1e-12) || !(fabs(size) < 1e24)) return 0;
    *back = (Matrix){ matrix->d / size, -matrix->b / size, -matrix->c / size, matrix->a / size, (matrix->c * matrix->f - matrix->d * matrix->e) / size, (matrix->b * matrix->e - matrix->a * matrix->f) / size };
    return 1;
}

// MARK: - Reading numbers

static const char *skipGap(const char *text) { while (isBlank(*text) || *text == ',') text++; return text; }

// The next number, which may follow the last one without a space. 0: there is none.
static int nextNumber(const char **text, double *number) {
    static const double tens[] = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15 };
    const char *at = skipGap(*text);
    int isNegative = *at == '-', digits = 0, behind = 0, exponent = 0;
    double value = 0;
    at += *at == '-' || *at == '+';
    for (; isdigit((unsigned char)*at); at++, digits++) if (value < 1e15) value = value * 10 + (*at - '0'); else exponent++;
    if (*at == '.') for (at++; isdigit((unsigned char)*at); at++, digits++) if (value < 1e15 && behind < 15) { value = value * 10 + (*at - '0'); behind++; }
    if (!digits) return 0;
    if ((*at | 32) == 'e' && (isdigit((unsigned char)at[1]) || ((at[1] == '-' || at[1] == '+') && isdigit((unsigned char)at[2])))) {
        int isSmall = at[1] == '-', stated = 0;
        for (at += 1 + !isdigit((unsigned char)at[1]); isdigit((unsigned char)*at); at++) if (stated < 1000) stated = stated * 10 + (*at - '0');
        exponent += isSmall ? -stated : stated;
    }
    exponent -= behind;
    if (exponent < -40) value = 0;
    for (; exponent > 0 && value < 1e30; exponent -= exponent > 15 ? 15 : exponent) value *= tens[exponent > 15 ? 15 : exponent];
    for (; exponent < 0 && value > 0; exponent += exponent < -15 ? 15 : -exponent) value /= tens[exponent < -15 ? 15 : -exponent];
    *number = isNegative ? -value : value;
    *text = at;
    return 1;
}

// With a unit; percent are of `whole`.
static double lengthFrom(const char *text, double whole, double fontSize, double usual) {
    static const struct { const char *name; double size; } units[] = { { "px", 1 }, { "pt", 4 / 3.0 }, { "pc", 16 }, { "mm", 96 / 25.4 }, { "cm", 96 / 2.54 }, { "in", 96 } };
    double value;
    if (!text || !nextNumber(&text, &value)) return usual;
    if (*text == '%') return value * whole / 100;
    if (strncmp(text, "em", 2) == 0) return value * fontSize;
    if (strncmp(text, "ex", 2) == 0) return value * fontSize / 2;
    if (strncmp(text, "rem", 3) == 0) return value * 16;
    for (size_t index = 0; index < sizeof units / sizeof units[0]; index++) if (strncmp(text, units[index].name, 2) == 0) return value * units[index].size;
    return value;
}

// transform and gradientTransform, and what style sheets say, which has units.
static Matrix readTurn(const char *text) {
    Matrix matrix = unmoved;
    while (text && *text) {
        while (*text && !isalpha((unsigned char)*text)) text++;
        const char *name = text;
        while (isalnum((unsigned char)*text)) text++;
        size_t length = (size_t)(text - name);
        double numbers[16] = { 0 };
        int count = 0;
        while (isBlank(*text)) text++;
        if (*text != '(') break;
        for (text++; *text && *text != ')';) {
            double number;
            if (!nextNumber(&text, &number)) { text++; continue; }
            if (strncmp(text, "turn", 4) == 0) number *= 360; else if (strncmp(text, "rad", 3) == 0) number *= 180 / M_PI; else if (strncmp(text, "grad", 4) == 0) number *= 0.9; else if (*text == '%') number /= 100;
            while (isalpha((unsigned char)*text) || *text == '%') text++;
            if (count < 16) numbers[count++] = number;
        }
        #define IS(word) (length == sizeof word - 1 && memcmp(name, word, length) == 0)
        if (IS("matrix") && count == 6) matrix = joined(matrix, (Matrix){ numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5] });
        else if (IS("matrix3d") && count == 16) matrix = joined(matrix, (Matrix){ numbers[0], numbers[1], numbers[4], numbers[5], numbers[12], numbers[13] });
        else if (IS("translate") || IS("translate3d")) matrix = moved(matrix, numbers[0], count > 1 ? numbers[1] : 0);
        else if (IS("translateX")) matrix = moved(matrix, numbers[0], 0);
        else if (IS("translateY")) matrix = moved(matrix, 0, numbers[0]);
        else if (IS("scale") || IS("scale3d")) matrix = scaled(matrix, numbers[0], count > 1 ? numbers[1] : numbers[0]);
        else if (IS("scaleX")) matrix = scaled(matrix, numbers[0], 1);
        else if (IS("scaleY")) matrix = scaled(matrix, 1, numbers[0]);
        else if (IS("rotate") || IS("rotateZ")) {
            double angle = numbers[0] * M_PI / 180, along = cos(angle), across = sin(angle);
            matrix = moved(joined(moved(matrix, numbers[1], numbers[2]), (Matrix){ along, across, -across, along, 0, 0 }), -numbers[1], -numbers[2]);
        } else if (IS("rotateY")) matrix = scaled(matrix, cos(numbers[0] * M_PI / 180), 1);
        else if (IS("rotateX")) matrix = scaled(matrix, 1, cos(numbers[0] * M_PI / 180));
        else if (IS("skewX")) matrix = joined(matrix, (Matrix){ 1, 0, tan(numbers[0] * M_PI / 180), 1, 0, 0 });
        else if (IS("skewY")) matrix = joined(matrix, (Matrix){ 1, tan(numbers[0] * M_PI / 180), 0, 1, 0, 0 });
        if (*text) text++;
    }
    return matrix;
}

// MARK: - Shapes, as corners with straight lines between them

typedef struct { int start, count, isClosed; } Run;
typedef struct { Dot *dots; Run *runs; int count, runCount; double scale; } Shape;     // scale: pixels to a unit, for how finely bends are cut up

static int dotCount;                // of this picture

#define WORK_LIMIT 4e8              // pixels painted for one, however many are above each other
static double work;
static int isNested;                // it is drawn for another one
static int canUse(double pixels) { work += pixels; return work < WORK_LIMIT; }

static void addDot(Shape *shape, double x, double y) {
    if (!shape->runCount || dotCount > DOT_LIMIT || !(fabs(x) < 1e12) || !(fabs(y) < 1e12)) return;
    Run *run = &shape->runs[shape->runCount - 1];
    shape->dots = growList(shape->dots, shape->count, sizeof *shape->dots);
    shape->dots[shape->count++] = (Dot){ x, y };
    run->count++;
    dotCount++;
}
static void beginRun(Shape *shape, double x, double y) {
    shape->runs = growList(shape->runs, shape->runCount, sizeof *shape->runs);
    shape->runs[shape->runCount++] = (Run){ shape->count, 0, 0 };
    addDot(shape, x, y);
}
static void closeRun(Shape *shape) { if (shape->runCount) shape->runs[shape->runCount - 1].isClosed = 1; }
static void freeShape(Shape *shape) { free(shape->dots); free(shape->runs); memset(shape, 0, sizeof *shape); }

static int stepsFor(double bend) { // for a curve that is so far from straight, in pixels
    double steps = ceil(sqrt(bend * 2.5));
    return !(steps > 1) ? 1 : steps > 200 ? 200 : (int)steps;
}

static void addCurve(Shape *shape, Dot from, Dot one, Dot other, Dot to) {
    double first = hypot(from.x - 2 * one.x + other.x, from.y - 2 * one.y + other.y), second = hypot(one.x - 2 * other.x + to.x, one.y - 2 * other.y + to.y);
    int steps = stepsFor((first > second ? first : second) * 3 * shape->scale);
    for (int step = 1; step < steps; step++) {
        double t = (double)step / steps, s = 1 - t, a = s * s * s, b = 3 * s * s * t, c = 3 * s * t * t, d = t * t * t;
        addDot(shape, a * from.x + b * one.x + c * other.x + d * to.x, a * from.y + b * one.y + c * other.y + d * to.y);
    }
    addDot(shape, to.x, to.y);
}

static void addArc(Shape *shape, Dot from, double wide, double high, double turn, int isLong, int isRight, Dot to) {
    wide = fabs(wide); high = fabs(high);
    if (!(wide > 1e-9) || !(high > 1e-9) || (from.x == to.x && from.y == to.y)) { addDot(shape, to.x, to.y); return; }
    double along = cos(turn * M_PI / 180), across = sin(turn * M_PI / 180), dx = (from.x - to.x) / 2, dy = (from.y - to.y) / 2;
    double x = (along * dx + across * dy) / wide, y = (-across * dx + along * dy) / high, far = x * x + y * y;
    if (far > 1) { double more = sqrt(far); wide *= more; high *= more; x /= more; y /= more; far = 1; }    // it does not reach; as much larger as it must be
    double off = far > 0 ? sqrt((1 - far) / far) * (isLong == isRight ? -1 : 1) : 0, middleX = off * y, middleY = -off * x;
    double start = atan2(y - middleY, x - middleX), sweep = atan2(-y - middleY, -x - middleX) - start;
    if (isRight && sweep < 0) sweep += 2 * M_PI;
    if (!isRight && sweep > 0) sweep -= 2 * M_PI;
    double centerX = along * wide * middleX - across * high * middleY + (from.x + to.x) / 2, centerY = across * wide * middleX + along * high * middleY + (from.y + to.y) / 2;
    int steps = stepsFor((wide > high ? wide : high) * sweep * sweep * shape->scale / 2);
    if (steps < 4) steps = 4;
    for (int step = 1; step < steps; step++) {
        double angle = start + sweep * step / steps, right = wide * cos(angle), down = high * sin(angle);
        addDot(shape, centerX + along * right - across * down, centerY + across * right + along * down);
    }
    addDot(shape, to.x, to.y);
}

static void addOval(Shape *shape, double x, double y, double wide, double high) {
    if (!(wide > 0) || !(high > 0)) return;
    beginRun(shape, x + wide, y);
    addArc(shape, (Dot){ x + wide, y }, wide, high, 0, 0, 1, (Dot){ x - wide, y });
    addArc(shape, (Dot){ x - wide, y }, wide, high, 0, 0, 1, (Dot){ x + wide, y });
    closeRun(shape);
}

static void addBox(Shape *shape, double x, double y, double width, double height, double wide, double high) {
    if (!(width > 0) || !(height > 0)) return;
    if (wide > width / 2) wide = width / 2;
    if (high > height / 2) high = height / 2;
    double right = x + width, bottom = y + height;
    if (wide > 0 && high > 0) {
        beginRun(shape, x + wide, y);
        addDot(shape, right - wide, y); addArc(shape, (Dot){ right - wide, y }, wide, high, 0, 0, 1, (Dot){ right, y + high });
        addDot(shape, right, bottom - high); addArc(shape, (Dot){ right, bottom - high }, wide, high, 0, 0, 1, (Dot){ right - wide, bottom });
        addDot(shape, x + wide, bottom); addArc(shape, (Dot){ x + wide, bottom }, wide, high, 0, 0, 1, (Dot){ x, bottom - high });
        addDot(shape, x, y + high); addArc(shape, (Dot){ x, y + high }, wide, high, 0, 0, 1, (Dot){ x + wide, y });
    } else { beginRun(shape, x, y); addDot(shape, right, y); addDot(shape, right, bottom); addDot(shape, x, bottom); }
    closeRun(shape);
}

static int nextFlag(const char **text, double *flag) { // 0 or 1, also right before a number
    const char *at = skipGap(*text);
    if (*at != '0' && *at != '1') return 0;
    *flag = *at == '1';
    *text = at + 1;
    return 1;
}

// The d of a <path>: up to where it is wrong.
static void readPath(Shape *shape, const char *text) {
    Dot here = { 0, 0 }, start = here, bend = here;
    char command = 0, before = 0;
    for (;;) {
        double n[7];
        text = skipGap(text);
        if (isalpha((unsigned char)*text)) command = *text++;
        else if (!*text || !command || (command | 32) == 'z') return;
        else if (command == 'M') command = 'L';
        else if (command == 'm') command = 'l';
        int isBeside = islower((unsigned char)command) != 0;
        char kind = (char)toupper((unsigned char)command);
        int wanted = kind == 'M' || kind == 'L' || kind == 'T' ? 2 : kind == 'H' || kind == 'V' ? 1 : kind == 'C' ? 6 : kind == 'S' || kind == 'Q' ? 4 : kind == 'A' ? 7 : 0;
        if (!wanted && kind != 'Z') return;
        for (int index = 0; index < wanted; index++) if (!(kind == 'A' && (index == 3 || index == 4) ? nextFlag(&text, &n[index]) : nextNumber(&text, &n[index]))) return;
        double x = isBeside ? here.x : 0, y = isBeside ? here.y : 0;
        if (!shape->runCount && kind != 'M') return;
        if (kind != 'M' && kind != 'Z' && before == 'Z') beginRun(shape, here.x, here.y);      // it goes on where the last part began
        switch (kind) {
        case 'M': here = start = (Dot){ x + n[0], y + n[1] }; beginRun(shape, here.x, here.y); break;
        case 'L': here = (Dot){ x + n[0], y + n[1] }; addDot(shape, here.x, here.y); break;
        case 'H': here.x = x + n[0]; addDot(shape, here.x, here.y); break;
        case 'V': here.y = y + n[0]; addDot(shape, here.x, here.y); break;
        case 'C': case 'S': {
            int isShort = kind == 'S';
            Dot one = isShort ? (before == 'C' || before == 'S' ? (Dot){ 2 * here.x - bend.x, 2 * here.y - bend.y } : here) : (Dot){ x + n[0], y + n[1] };
            const double *rest = n + (isShort ? 0 : 2);
            Dot to = { x + rest[2], y + rest[3] };
            bend = (Dot){ x + rest[0], y + rest[1] };
            addCurve(shape, here, one, bend, to);
            here = to;
            break;
        }
        case 'Q': case 'T': {
            Dot to = kind == 'Q' ? (Dot){ x + n[2], y + n[3] } : (Dot){ x + n[0], y + n[1] };
            bend = kind == 'Q' ? (Dot){ x + n[0], y + n[1] } : before == 'Q' || before == 'T' ? (Dot){ 2 * here.x - bend.x, 2 * here.y - bend.y } : here;
            addCurve(shape, here, (Dot){ here.x + (bend.x - here.x) * 2 / 3, here.y + (bend.y - here.y) * 2 / 3 }, (Dot){ to.x + (bend.x - to.x) * 2 / 3, to.y + (bend.y - to.y) * 2 / 3 }, to);
            here = to;
            break;
        }
        case 'A': { Dot to = { x + n[5], y + n[6] }; addArc(shape, here, n[0], n[1], n[2], n[3] != 0, n[4] != 0, to); here = to; break; }
        default: closeRun(shape); here = start; break;
        }
        before = kind;
    }
}

// MARK: - Filling

typedef struct { int width, height; uint32_t *pixels; const uint8_t *clip; } Canvas;       // clip: how much of each pixel is let through, or NULL for all

// How something is painted: in one color, or in shades that a place decides.
#define SHADES 256
typedef struct {
    enum { InkPlain, InkAlong, InkRound, InkTiles, InkPicture } kind;     // InkPicture: of a canvas, its pixels going over into each other
    uint32_t color;                 // of InkPlain; of InkPicture how it repeats, and 8 if it does not go over
    uint32_t strength;              // 0 to 255, of all of it
    uint32_t shades[SHADES];        // of a gradient
    enum { SpreadEnds, SpreadAgain, SpreadBack } spread;
    Matrix back;                    // from pixels to where the gradient or the tile is as it was said
    double x, y, reach, focusX, focusY;     // of a round one
    Canvas tile;
} Painter;

typedef struct { int top, bottom, winding; double x, step; } Side;      // in parts of a pixel's height
static struct { Side *list; int count, parts; } sides;

static void beginSides(const Canvas *canvas) { sides.count = 0; sides.parts = canvas->height <= 160 ? 16 : canvas->height <= 700 ? 8 : 4; }

static void addSide(Dot from, Dot to, int height) {
    int winding = 1;
    if (!(fabs(from.x) < FAR) || !(fabs(from.y) < FAR) || !(fabs(to.x) < FAR) || !(fabs(to.y) < FAR)) {
        // It may still pass by; as far away as can be counted.
        if (isnan(from.x + from.y + to.x + to.y)) return;
        Dot *ends[] = { &from, &to };
        for (int end = 0; end < 2; end++) { ends[end]->x = fmax(-FAR, fmin(FAR, ends[end]->x)); ends[end]->y = fmax(-FAR, fmin(FAR, ends[end]->y)); }
    }
    if (from.y > to.y) { Dot swap = from; from = to; to = swap; winding = -1; }
    double top = from.y * sides.parts - 0.5, bottom = to.y * sides.parts - 0.5;
    if (bottom < 0 || top > height * sides.parts) return;
    int first = top <= 0 ? 0 : (int)ceil(top), last = (int)ceil(bottom);
    if (last > height * sides.parts) last = height * sides.parts;
    if (first >= last) return;
    double step = (to.x - from.x) / (to.y - from.y) / sides.parts;
    sides.list = growList(sides.list, sides.count, sizeof *sides.list);
    sides.list[sides.count++] = (Side){ first, last, winding, from.x + (first - top) * step, step };
}

// Of a polygon; with `isUnion` they all go the same way round, so that no two take each other away.
static void addPolygon(const Dot *dots, int count, const Matrix *matrix, int height, int isUnion) {
    if (count < 2) return;
    Dot first = placed(matrix, dots[0]), before = first;
    int isTurned = 0;
    if (isUnion) {
        double area = 0;
        for (int index = 0; index < count; index++) { Dot one = placed(matrix, dots[index]), next = placed(matrix, dots[(index + 1) % count]); area += one.x * next.y - next.x * one.y; }
        isTurned = area < 0;
    }
    for (int index = 1; index <= count; index++) {
        Dot next = index < count ? placed(matrix, dots[index]) : first;
        if (isTurned) addSide(next, before, height); else addSide(before, next, height);
        before = next;
    }
}

static int compareSides(const void *left, const void *right) {
    const Side *one = left, *other = right;
    return one->top < other->top ? -1 : one->top > other->top;
}

static uint32_t weakenedBy(uint32_t color, uint32_t strength) { // 0 to 255; the color is as strong as it is seen
    uint32_t result = 0;
    if (strength >= 255) return color;
    for (int shift = 0; shift < 32; shift += 8) result |= ((color >> shift & 255) * strength + 127) / 255 << shift;
    return result;
}

static uint32_t asSeen(uint32_t color) { return (weakenedBy(color, color >> 24) & 0xFFFFFF) | (color & 0xFF000000); }

static inline uint32_t over(uint32_t under, uint32_t color) {
    uint32_t kept = 255 - (color >> 24), result = 0;
    if (!kept || !under) return color;
    for (int shift = 0; shift < 32; shift += 8) { uint32_t value = (color >> shift & 255) + ((under >> shift & 255) * kept + 127) / 255; result |= (value > 255 ? 255 : value) << shift; }
    return result;
}

// x, y, focusX and focusY are the part of the picture that is there.
static uint32_t pictureAt(const Painter *painter, Dot at) {
    double left = painter->x, top = painter->y, width = painter->focusX - left, height = painter->focusY - top;
    int isSmooth = !(painter->color & 8), edges = painter->color & 4;
    if (!(painter->color & 7) && (at.x < left || at.y < top || at.x >= left + width || at.y >= top + height)) return 0;
    if ((!edges && !(painter->color & 1) && (at.x < left || at.x >= left + width)) || (!edges && !(painter->color & 2) && (at.y < top || at.y >= top + height)) || !(fabs(at.x) < 1e8) || !(fabs(at.y) < 1e8)) return 0;
    double x = at.x - (isSmooth ? 0.5 : 0), y = at.y - (isSmooth ? 0.5 : 0), wholeX = floor(x), wholeY = floor(y), sum[4] = { 0 };
    for (int corner = 0; corner < (isSmooth ? 4 : 1); corner++) {
        double ownX = wholeX + (corner & 1), ownY = wholeY + (corner >> 1), share = isSmooth ? (corner & 1 ? x - wholeX : 1 - x + wholeX) * (corner >> 1 ? y - wholeY : 1 - y + wholeY) : 1;
        if (share <= 0) continue;
        if (painter->color & 1) ownX -= floor((ownX - left) / width) * width;
        if (painter->color & 2) ownY -= floor((ownY - top) / height) * height;
        int column = (int)fmax(floor(left), fmin(ceil(left + width) - 1, ownX)), line = (int)fmax(floor(top), fmin(ceil(top + height) - 1, ownY));
        if (column < 0 || line < 0 || column >= painter->tile.width || line >= painter->tile.height) continue;
        uint32_t color = painter->tile.pixels[(size_t)line * (size_t)painter->tile.width + (size_t)column];
        for (int part = 0; part < 4; part++) sum[part] += share * (color >> 8 * part & 255);
    }
    uint32_t color = 0;
    for (int part = 0; part < 4; part++) color |= (uint32_t)(sum[part] + 0.5) << 8 * part;
    return color;
}

static uint32_t shadeAt(const Painter *painter, int column, int row) {
    Dot at = placed(&painter->back, (Dot){ column + 0.5, row + 0.5 });
    if (painter->kind == InkPicture) return pictureAt(painter, at);
    double part = at.x;
    if (painter->kind == InkTiles) {
        double x = at.x - floor(at.x), y = at.y - floor(at.y);
        int across = (int)(x * painter->tile.width), down = (int)(y * painter->tile.height);
        if (across < 0 || across >= painter->tile.width || down < 0 || down >= painter->tile.height) return 0;
        return painter->tile.pixels[(size_t)down * (size_t)painter->tile.width + (size_t)across];
    }
    if (painter->kind == InkRound) { // the circle through this place, of all between the point in it and the outermost
        double fx = painter->focusX, fy = painter->focusY, dx = at.x - fx, dy = at.y - fy, cx = painter->x - fx, cy = painter->y - fy;
        double a = painter->reach * painter->reach - cx * cx - cy * cy, b = dx * cx + dy * cy, c = dx * dx + dy * dy, root = b * b + a * c;
        part = a > 0 && root >= 0 ? (sqrt(root) - b) / a : 1;
        if (c == 0) part = 0;
        else if (a > 0) part = c / (b + sqrt(root)) ;
    }
    if (isnan(part)) return 0;
    if (painter->spread == SpreadAgain) part -= floor(part);
    else if (painter->spread == SpreadBack) { part = fabs(part - 2 * floor(part / 2)); if (part > 1) part = 2 - part; }
    return painter->shades[part <= 0 ? 0 : part >= 1 ? SHADES - 1 : (int)(part * (SHADES - 1) + 0.5)];
}

// Whether a picture is only moved by whole pixels, as `drawImage` often does: then each is one of its own, not a mixture of four.
static int isStraight(const Painter *painter) {
    const Matrix *back = &painter->back;
    return painter->kind == InkPicture && (painter->color & 7) == 4 && back->a == 1 && back->b == 0 && back->c == 0 && back->d == 1 && fabs(back->e) < 1e6 && fabs(back->f) < 1e6 && back->e == floor(back->e) && back->f == floor(back->f);
}
static uint32_t straightAt(const Painter *painter, int column, int row) { // as pictureAt
    int left = (int)floor(painter->x), top = (int)floor(painter->y), right = (int)ceil(painter->focusX) - 1, bottom = (int)ceil(painter->focusY) - 1;
    column += (int)painter->back.e; row += (int)painter->back.f;
    if (column > right) column = right;
    if (column < left) column = left;
    if (row > bottom) row = bottom;
    if (row < top) row = top;
    if (column < 0 || row < 0 || column >= painter->tile.width || row >= painter->tile.height) return 0;
    return painter->tile.pixels[(size_t)row * (size_t)painter->tile.width + (size_t)column];
}
// Pixels beside each other that are all of the shape, in a plain color or a straight picture.
static void fillWhole(uint32_t *pixels, const Painter *painter, uint32_t plain, int column, int end, int row) {
    if (painter->kind == InkPlain) {
        if (plain >> 24 == 255) for (; column < end; column++) pixels[column] = plain;
        else if (plain) for (; column < end; column++) pixels[column] = over(pixels[column], plain);
        return;
    }
    int shift = (int)painter->back.e, line = row + (int)painter->back.f, first = (int)floor(painter->x) - shift, last = (int)ceil(painter->focusX) - shift;     // where it is not only its edge
    int isIn = line >= floor(painter->y) && line < ceil(painter->focusY) && line >= 0 && line < painter->tile.height && first + shift >= 0 && last + shift <= painter->tile.width;
    const uint32_t *from = painter->tile.pixels + (isIn ? (ptrdiff_t)line * painter->tile.width + shift : 0);
    while (isIn && column >= first && column + 16 <= end && column + 16 <= last) { // often there is nothing under it
        uint32_t under = 0;
        for (int next = 0; next < 16; next++) under |= pixels[column + next];
        if (under) break;
        memcpy(pixels + column, from + column, 64);
        column += 16;
    }
    for (; column < end; column++) {
        uint32_t color = isIn && column >= first && column < last ? from[column] : straightAt(painter, column, row);
        if (color) pixels[column] = color >> 24 == 255 || !pixels[column] ? color : over(pixels[column], color);
    }
}

// Whether a shape is a rectangle of whole pixels, and which: left, top, right, bottom.
static int isRectangle(const CanvasShape *shape, int sides_[4], int width, int height) {
    const double *path = shape->path;
    if (shape->pen || shape->text || shape->count != 13 || path[0] != 0 || path[3] != 1 || path[6] != 1 || path[9] != 1 || path[12] != 3) return 0;
    double left = path[1], top = path[2], right = path[4], bottom = path[8];
    if (path[5] != top || path[7] != right || path[10] != left || path[11] != bottom || !(left < right) || !(top < bottom)) return 0;
    if (left != floor(left) || top != floor(top) || right != floor(right) || bottom != floor(bottom)) return 0;
    sides_[0] = (int)fmax(0, left); sides_[1] = (int)fmax(0, top); sides_[2] = (int)fmin(width, right); sides_[3] = (int)fmin(height, bottom);
    return 1;
}

// Paints what is between the sides.
static void fillSides(Canvas *canvas, const Painter *painter, int isEvenOdd) {
    int parts = sides.parts, width = canvas->width, next = 0, activeCount = 0, whole = 256 * parts, isExact = isStraight(painter);
    if (!sides.count) return;
    int *active = malloc((size_t)sides.count * sizeof *active), *covered = calloc((size_t)width + 2, sizeof *covered);
    if (!active || !covered) { free(active); free(covered); return; }
    qsort(sides.list, (size_t)sides.count, sizeof *sides.list, compareSides);
    uint32_t plain = weakenedBy(asSeen(painter->color), painter->strength);
    for (int line = sides.list[0].top; line < canvas->height * parts && (next < sides.count || activeCount);) {
        int row = line / parts, least = width, most = -1;
        for (int end = (row + 1) * parts; line < end; line++) {
            while (next < sides.count && sides.list[next].top <= line) active[activeCount++] = next++;
            int kept = 0;
            for (int index = 0; index < activeCount; index++) if (sides.list[active[index]].bottom > line) active[kept++] = active[index];
            activeCount = kept;
            for (int index = 1; index < activeCount; index++) { // nearly in order from the line before
                int one = active[index], place = index;
                double x = sides.list[one].x;
                while (place > 0 && sides.list[active[place - 1]].x > x) { active[place] = active[place - 1]; place--; }
                active[place] = one;
            }
            int winding = 0;
            for (int index = 0; index < activeCount; index++) {
                Side *side = &sides.list[active[index]];
                int wasIn = isEvenOdd ? winding & 1 : winding != 0;
                winding += side->winding;
                int isIn = isEvenOdd ? winding & 1 : winding != 0;
                if (wasIn != isIn) {
                    int at = side->x <= 0 ? 0 : side->x >= width ? width * 256 : (int)(side->x * 256), column = at >> 8, sign = isIn ? 1 : -1, rest = at & 255;
                    covered[column] += sign * (256 - rest);
                    covered[column + 1] += sign * rest;
                    if (column < least) least = column;
                    if (column > most) most = column;
                }
                side->x += side->step;
            }
        }
        if (!canUse((most > least ? most - least : 0) + activeCount * parts / 2.0)) break;
        if (most < 0) continue;
        uint32_t *pixels = canvas->pixels + (size_t)row * (size_t)width;
        const uint8_t *clip = canvas->clip ? canvas->clip + (size_t)row * (size_t)width : NULL;
        int sum = 0;
        for (int column = least; column < width && column <= most + 1; column++) {
            sum += covered[column];
            if (sum <= 0) continue;
            if (sum >= whole && !clip && painter->strength == 255 && (isExact || painter->kind == InkPlain)) {
                int end = column + 1;
                while (end < width && end <= most + 1 && !covered[end]) end++;
                fillWhole(pixels, painter, plain, column, end, row);
                column = end - 1;
                continue;
            }
            uint32_t strength = sum >= whole ? 255 : (uint32_t)(sum * 255 / whole);
            if (clip) strength = (strength * clip[column] + 127) / 255;
            if (!strength) continue;
            uint32_t color = painter->kind == InkPlain ? plain : weakenedBy(isExact ? straightAt(painter, column, row) : shadeAt(painter, column, row), painter->strength);
            if (color) pixels[column] = over(pixels[column], weakenedBy(color, strength));
        }
        for (int column = least; column <= most + 1 && column < width + 2; column++) covered[column] = 0;
    }
    free(active);
    free(covered);
}

static void fillShape(Canvas *canvas, const Shape *shape, const Matrix *matrix, const Painter *painter, int isEvenOdd) {
    beginSides(canvas);
    for (int index = 0; index < shape->runCount; index++) addPolygon(shape->dots + shape->runs[index].start, shape->runs[index].count, matrix, canvas->height, 0);
    fillSides(canvas, painter, isEvenOdd);
}

// MARK: - Lines around shapes

typedef struct { const Matrix *matrix; double half, miter; enum LineEnd end; enum LineJoin join; int height; double scale; } Pen;

static void addRoundEnd(const Pen *pen, Dot at) {
    Dot dots[48];
    double size = pen->half * pen->scale;
    int count = size > 60 ? 48 : 8 + (int)(sqrt(size) * 5);
    if (count > 48) count = 48;
    for (int index = 0; index < count; index++) { double angle = 2 * M_PI * index / count; dots[index] = (Dot){ at.x + pen->half * cos(angle), at.y + pen->half * sin(angle) }; }
    addPolygon(dots, count, pen->matrix, pen->height, 1);
}

// Where two lines meet: the gap on the outside of the bend.
static void addJoin(const Pen *pen, Dot at, Dot before, Dot after) { // the last two: directions, one long
    double turn = before.x * after.y - before.y * after.x, along = before.x * after.x + before.y * after.y, side = turn > 0 ? -pen->half : pen->half;
    if (fabs(turn) < 1e-6 && along > 0) return;
    if (pen->join == JoinRound && along < 0.95) { addRoundEnd(pen, at); return; }
    Dot dots[4] = { at, { at.x - before.y * side, at.y + before.x * side }, { 0, 0 }, { at.x - after.y * side, at.y + after.x * side } };
    // How far the corner is out, in halves of the width: 1 / cos of half the turn.
    double half = sqrt((1 + along) / 2);
    int count = 3;
    if (pen->join != JoinBevel && half > 1e-6 && 1 / half <= pen->miter) {
        double middleX = -(before.y + after.y) / 2, middleY = (before.x + after.x) / 2, out = side / (half * half);
        dots[2] = (Dot){ at.x + middleX * out, at.y + middleY * out };
        count = 4;
    } else dots[2] = dots[3];
    addPolygon(dots, count, pen->matrix, pen->height, 1);
}

static void strokeRun(const Pen *pen, const Dot *dots, int count, int isClosed) {
    Dot before = { 0, 0 }, first = before, at = dots[0], start = dots[0], last = before;
    int hasLine = 0;
    for (int index = 1; index <= count - !isClosed; index++) {
        Dot to = dots[index % count];
        double dx = to.x - at.x, dy = to.y - at.y, length = hypot(dx, dy);
        if (!(length > 1e-9)) continue;
        Dot way = { dx / length, dy / length };
        double x = -way.y * pen->half, y = way.x * pen->half;
        if (hasLine) addJoin(pen, at, before, way); else { first = way; start = at; }
        Dot box[4] = { { at.x + x, at.y + y }, { to.x + x, to.y + y }, { to.x - x, to.y - y }, { at.x - x, at.y - y } };
        addPolygon(box, 4, pen->matrix, pen->height, 1);
        hasLine = 1;
        before = way;
        last = at = to;
    }
    if (!hasLine) { // a point, which is only there if lines have ends
        if (pen->end == EndRound) addRoundEnd(pen, at);
        if (pen->end == EndSquare) { Dot box[4] = { { at.x - pen->half, at.y - pen->half }, { at.x + pen->half, at.y - pen->half }, { at.x + pen->half, at.y + pen->half }, { at.x - pen->half, at.y + pen->half } }; addPolygon(box, 4, pen->matrix, pen->height, 1); }
        return;
    }
    if (isClosed) { addJoin(pen, start, before, first); return; }
    if (pen->end == EndRound) { addRoundEnd(pen, start); addRoundEnd(pen, last); }
    if (pen->end == EndSquare) for (int index = 0; index < 2; index++) {
        Dot place = index ? last : start, way = index ? before : (Dot){ -first.x, -first.y };
        double x = -way.y * pen->half, y = way.x * pen->half, outX = way.x * pen->half, outY = way.y * pen->half;
        Dot box[4] = { { place.x + x, place.y + y }, { place.x + x + outX, place.y + y + outY }, { place.x - x + outX, place.y - y + outY }, { place.x - x, place.y - y } };
        addPolygon(box, 4, pen->matrix, pen->height, 1);
    }
}

// Cuts a line into its dashes.
static void strokeDashes(const Pen *pen, const Ink *ink, const Dot *dots, int count, int isClosed) {
    double all = 0, least = 0.05 / (pen->scale > 1e-9 ? pen->scale : 1e-9);
    Shape dash = { 0 };
    int part = 0, isOn = 1;
    for (int index = 0; index < ink->dashCount; index++) all += ink->dashes[index];
    double way = 0;
    for (int index = 1; index < count; index++) way += hypot(dots[index].x - dots[index - 1].x, dots[index].y - dots[index - 1].y);
    if (!(all > least) || way / all * ink->dashCount > 20000) { strokeRun(pen, dots, count, isClosed); return; }     // too fine to be seen
    double offset = fmod(ink->dashOffset, all);
    if (offset < 0) offset += all;
    while (offset >= ink->dashes[part] && offset > 0) { offset -= ink->dashes[part]; part = (part + 1) % ink->dashCount; isOn = !isOn; }
    double left = ink->dashes[part] - offset;
    if (isOn) beginRun(&dash, dots[0].x, dots[0].y);
    for (int index = 1; index <= count - !isClosed && dotCount < DOT_LIMIT; index++) {
        Dot from = dots[index - 1], to = dots[index % count];
        double length = hypot(to.x - from.x, to.y - from.y), at = 0;
        while (length - at > left && dotCount < DOT_LIMIT) {
            at += left;
            Dot place = { from.x + (to.x - from.x) * at / length, from.y + (to.y - from.y) * at / length };
            if (isOn) addDot(&dash, place.x, place.y); else beginRun(&dash, place.x, place.y);
            isOn = !isOn;
            part = (part + 1) % ink->dashCount;
            left = ink->dashes[part];
            dotCount++;
        }
        left -= length - at;
        if (isOn) addDot(&dash, to.x, to.y);
    }
    for (int index = 0; index < dash.runCount; index++) if (dash.runs[index].count) strokeRun(pen, dash.dots + dash.runs[index].start, dash.runs[index].count, 0);
    freeShape(&dash);
}

// MARK: - Elements

typedef struct {
    Canvas *canvas;
    Document *document;             // that the element is in
    Document *host;
    Matrix matrix;                  // from its places to pixels
    double width, height;           // of the room percentages are of
    const Style *around;            // NULL: elements have the styles of their own places
    int depth, isCut;               // isCut: it only cuts something out, so there are no colors
    Pool *pool;
} Scene;

static int elementCount;

static void drawElement(const Scene *scene, Node *node);

static const Style *styleIn(const Scene *scene, Node *node) { return scene->around ? styleUnder(node, scene->around, scene->pool) : node->style; }

static double numberOf(const Scene *scene, const Node *node, const char *name, double whole, double usual) {
    const Style *style = node->style;
    return lengthFrom(attributeOf(node, name), whole, style ? style->font.size : 16, usual);
}
static double diagonalOf(const Scene *scene) { return sqrt((scene->width * scene->width + scene->height * scene->height) / 2); }

static const char *referenceOf(const Node *node) { const char *reference = attributeOf(node, "href"); return reference ? reference : attributeOf(node, "xlink:href"); }
static Node *targetIn(Document *document, const char *reference) { return reference && *reference == '#' && reference[1] ? nodeWithIdentity(document, reference + 1) : NULL; }

// What a basic shape consists of; 0: it is something else.
static int makeShape(const Scene *scene, Node *node, Shape *shape) {
    const char *name = node->name;
    if (strcmp(name, "path") == 0) { const char *text = attributeOf(node, "d"); if (text) readPath(shape, text); return 1; }
    if (strcmp(name, "rect") == 0) {
        double wide = numberOf(scene, node, "rx", scene->width, -1), high = numberOf(scene, node, "ry", scene->height, -1);
        if (wide < 0) wide = high;
        if (high < 0) high = wide;
        addBox(shape, numberOf(scene, node, "x", scene->width, 0), numberOf(scene, node, "y", scene->height, 0), numberOf(scene, node, "width", scene->width, 0), numberOf(scene, node, "height", scene->height, 0), wide, high);
        return 1;
    }
    if (strcmp(name, "circle") == 0) { double size = numberOf(scene, node, "r", diagonalOf(scene), 0); addOval(shape, numberOf(scene, node, "cx", scene->width, 0), numberOf(scene, node, "cy", scene->height, 0), size, size); return 1; }
    if (strcmp(name, "ellipse") == 0) { addOval(shape, numberOf(scene, node, "cx", scene->width, 0), numberOf(scene, node, "cy", scene->height, 0), numberOf(scene, node, "rx", scene->width, 0), numberOf(scene, node, "ry", scene->height, 0)); return 1; }
    if (strcmp(name, "line") == 0) {
        beginRun(shape, numberOf(scene, node, "x1", scene->width, 0), numberOf(scene, node, "y1", scene->height, 0));
        addDot(shape, numberOf(scene, node, "x2", scene->width, 0), numberOf(scene, node, "y2", scene->height, 0));
        return 1;
    }
    if (strcmp(name, "polygon") == 0 || strcmp(name, "polyline") == 0) {
        const char *text = attributeOf(node, "points");
        double x, y;
        for (int isFirst = 1; text && nextNumber(&text, &x) && nextNumber(&text, &y); isFirst = 0) if (isFirst) beginRun(shape, x, y); else addDot(shape, x, y);
        if (name[4] == 'g') closeRun(shape);
        return 1;
    }
    return 0;
}

typedef struct { double left, top, right, bottom; } Bounds;
static void addToBounds(Bounds *bounds, const Shape *shape, const Matrix *matrix) {
    for (int index = 0; index < shape->count; index++) {
        Dot dot = placed(matrix, shape->dots[index]);
        if (dot.x < bounds->left) bounds->left = dot.x;
        if (dot.x > bounds->right) bounds->right = dot.x;
        if (dot.y < bounds->top) bounds->top = dot.y;
        if (dot.y > bounds->bottom) bounds->bottom = dot.y;
    }
}

// The room of an element and what is in it, in its own places.
static void findBounds(const Scene *scene, Node *node, const Matrix *matrix, Bounds *bounds) {
    Shape shape = { .scale = 1 };
    if (makeShape(scene, node, &shape)) addToBounds(bounds, &shape, matrix);
    else if (strcmp(node->name, "image") == 0) {
        addBox(&shape, numberOf(scene, node, "x", scene->width, 0), numberOf(scene, node, "y", scene->height, 0), numberOf(scene, node, "width", scene->width, 0), numberOf(scene, node, "height", scene->height, 0), 0, 0);
        addToBounds(bounds, &shape, matrix);
    } else if (isAmong(node->name, "use text")) *bounds = (Bounds){ -FAR, -FAR, FAR, FAR };      // not looked into: it may be anywhere
    else if (isAmong(node->name, "g a svg switch")) for (Node *child = node->first; child; child = child->next) {
        if (child->kind != NodeElement) continue;
        Matrix inner = child->style && child->style->turn ? joined(*matrix, readTurn(child->style->turn)) : *matrix;
        findBounds(scene, child, &inner, bounds);
    }
    freeShape(&shape);
}

// MARK: Gradients and patterns

#define LINKS_LIMIT 8
// Gradients can be like others but for what they say themselves.
static const char *saidOf(const Scene *scene, Node *node, const char *name) {
    for (int links = 0; node && links < LINKS_LIMIT; links++) { const char *value = attributeOf(node, name); if (value) return value; node = targetIn(scene->document, referenceOf(node)); }
    return NULL;
}

static double sharesOf(const char *text, double whole, double usual) { // of a gradient whose places are parts of what it paints, `whole` is 1
    return lengthFrom(text, whole, 16, usual);
}

static int findShades(const Scene *scene, Node *node, Painter *painter) {
    Node *owner = node;
    for (int links = 0; owner && links < LINKS_LIMIT; links++) {
        Node *child = owner->first;
        while (child && strcmp(child->name, "stop") != 0) child = child->next;
        if (child) break;
        owner = targetIn(scene->document, referenceOf(owner));
    }
    double before = 0, parts[4] = { 0 };
    int count = 0, next = 0;
    if (!owner) return 0;
    for (Node *stop = owner->first; stop; stop = stop->next) {
        if (strcmp(stop->name, "stop") != 0 || !stop->style) continue;
        double place = lengthFrom(attributeOf(stop, "offset"), 1, 16, 0), now[4];
        uint32_t color = stop->style->stopColor;
        double alpha = (color >> 24) * fmax(0, fmin(1, stop->style->stopOpacity));
        place = fmax(before, fmin(1, place));
        for (int part = 0; part < 3; part++) now[part] = (color >> part * 8 & 255) * alpha / 255;
        now[3] = alpha;
        int end = (int)(place * (SHADES - 1) + 0.5);
        for (; next <= end && next < SHADES; next++) {
            double share = !count || place <= before ? 1 : (next / (double)(SHADES - 1) - before) / (place - before);
            uint32_t shade = 0;
            share = fmax(0, fmin(1, share));
            for (int part = 0; part < 4; part++) shade |= (uint32_t)(parts[part] + (now[part] - parts[part]) * share + 0.5) << part * 8;
            painter->shades[next] = shade;
        }
        if (place <= before && count && next > 0) { // two at one place: the color changes there at once
            uint32_t shade = 0;
            for (int part = 0; part < 4; part++) shade |= (uint32_t)(now[part] + 0.5) << part * 8;
            if (next - 1 > 0 || place == 0) painter->shades[next - 1] = shade;
        }
        memcpy(parts, now, sizeof parts);
        before = place;
        count++;
    }
    if (!count) return 0;
    uint32_t last = 0;
    for (int part = 0; part < 4; part++) last |= (uint32_t)(parts[part] + 0.5) << part * 8;
    for (; next < SHADES; next++) painter->shades[next] = last;
    return 1;
}

static int makeGradient(const Scene *scene, Node *node, const Shape *shape, Painter *painter) {
    const char *units = saidOf(scene, node, "gradientUnits"), *turn = saidOf(scene, node, "gradientTransform"), *spread = saidOf(scene, node, "spreadMethod");
    int isWhole = units && strcmp(units, "userSpaceOnUse") == 0;
    Matrix matrix = scene->matrix;
    double width = isWhole ? scene->width : 1, height = isWhole ? scene->height : 1;
    if (!findShades(scene, node, painter)) return 0;
    if (!isWhole) {
        Bounds bounds = { 1e30, 1e30, -1e30, -1e30 };
        addToBounds(&bounds, shape, &unmoved);
        if (!(bounds.right > bounds.left) || !(bounds.bottom > bounds.top)) return 0;     // a straight line has no room
        matrix = scaled(moved(matrix, bounds.left, bounds.top), bounds.right - bounds.left, bounds.bottom - bounds.top);
    }
    if (turn) matrix = joined(matrix, readTurn(turn));
    painter->spread = spread && strcmp(spread, "repeat") == 0 ? SpreadAgain : spread && strcmp(spread, "reflect") == 0 ? SpreadBack : SpreadEnds;
    if (strcmp(node->name, "linearGradient") == 0) {
        double x = sharesOf(saidOf(scene, node, "x1"), width, 0), y = sharesOf(saidOf(scene, node, "y1"), height, 0);
        double dx = sharesOf(saidOf(scene, node, "x2"), width, width) - x, dy = sharesOf(saidOf(scene, node, "y2"), height, 0) - y;
        painter->kind = InkAlong;
        if (!(hypot(dx, dy) > 1e-9)) { painter->kind = InkPlain; painter->color = 0; return -1; }     // the last color, everywhere
        matrix = joined(matrix, (Matrix){ dx, dy, -dy, dx, x, y });     // so that from 0 to 1 is from its beginning to its end
    } else {
        double whole = isWhole ? diagonalOf(scene) : 1;
        painter->kind = InkRound;
        painter->x = sharesOf(saidOf(scene, node, "cx"), width, width / 2);
        painter->y = sharesOf(saidOf(scene, node, "cy"), height, height / 2);
        painter->reach = sharesOf(saidOf(scene, node, "r"), whole, whole / 2);
        painter->focusX = sharesOf(saidOf(scene, node, "fx"), width, painter->x);
        painter->focusY = sharesOf(saidOf(scene, node, "fy"), height, painter->y);
        if (!(painter->reach > 1e-9)) return -1;
        double off = hypot(painter->focusX - painter->x, painter->focusY - painter->y), most = painter->reach * 0.99;
        if (off > most) { painter->focusX = painter->x + (painter->focusX - painter->x) * most / off; painter->focusY = painter->y + (painter->focusY - painter->y) * most / off; }
    }
    return turnBack(&matrix, &painter->back);
}

static Matrix viewMatrix(const Node *node, double width, double height, double *innerWidth, double *innerHeight);

static int makePattern(const Scene *scene, Node *node, const Shape *shape, Painter *painter) {
    const char *units = saidOf(scene, node, "patternUnits"), *inside = saidOf(scene, node, "patternContentUnits"), *turn = saidOf(scene, node, "patternTransform");
    int isWhole = units && strcmp(units, "userSpaceOnUse") == 0, isShare = inside && strcmp(inside, "objectBoundingBox") == 0;
    Bounds bounds = { 1e30, 1e30, -1e30, -1e30 };
    addToBounds(&bounds, shape, &unmoved);
    double wide = bounds.right - bounds.left, high = bounds.bottom - bounds.top;
    if (scene->depth >= NESTED_LIMIT || (!(isWhole && !isShare) && (!(wide > 0) || !(high > 0)))) return 0;
    double x = sharesOf(saidOf(scene, node, "x"), isWhole ? scene->width : 1, 0), y = sharesOf(saidOf(scene, node, "y"), isWhole ? scene->height : 1, 0);
    double width = sharesOf(saidOf(scene, node, "width"), isWhole ? scene->width : 1, 0), height = sharesOf(saidOf(scene, node, "height"), isWhole ? scene->height : 1, 0);
    if (!isWhole) { x = bounds.left + x * wide; y = bounds.top + y * high; width *= wide; height *= high; }
    if (!(width > 0) || !(height > 0)) return 0;
    Matrix matrix = turn ? joined(scene->matrix, readTurn(turn)) : scene->matrix;
    double across = hypot(matrix.a, matrix.b) * width, down = hypot(matrix.c, matrix.d) * height;
    if (!(across < 1e6) || !(down < 1e6)) return 0;
    double less = across * down > 1e6 ? sqrt(1e6 / (across * down)) : 1;
    Canvas *tile = &painter->tile;
    tile->width = (int)fmax(1, ceil(across * less));
    tile->height = (int)fmax(1, ceil(down * less));
    if ((double)tile->width * tile->height > 2e6) return 0;
    tile->pixels = calloc((size_t)tile->width * (size_t)tile->height, sizeof *tile->pixels);
    if (!tile->pixels) return 0;
    Node *owner = node;
    for (int links = 0; owner && !owner->first && links < LINKS_LIMIT; links++) owner = targetIn(scene->document, referenceOf(owner));
    Scene inner = *scene;
    inner.canvas = tile;
    inner.depth++;
    inner.around = NULL;
    inner.matrix = scaled(unmoved, tile->width / width, tile->height / height);
    if (saidOf(scene, node, "viewBox")) inner.matrix = joined(inner.matrix, viewMatrix(node, width, height, &inner.width, &inner.height));
    else { inner.matrix = moved(inner.matrix, -x, -y); if (isShare) inner.matrix = scaled(moved(inner.matrix, bounds.left, bounds.top), wide, high); }
    for (Node *child = owner ? owner->first : NULL; child; child = child->next) drawElement(&inner, child);
    painter->kind = InkTiles;
    matrix = scaled(moved(matrix, x, y), width, height);
    return turnBack(&matrix, &painter->back);
}

// 0: nothing is painted.
static int makePainter(const Scene *scene, const Style *style, const Paint *paint, double opacity, const Shape *shape, Painter *painter) {
    memset(painter, 0, offsetof(Painter, shades));
    painter->tile = (Canvas){ 0, 0, NULL, NULL };
    painter->spread = SpreadEnds;
    if (paint->kind == PaintNone) return 0;
    if (scene->isCut) { painter->kind = InkPlain; painter->color = 0xFFFFFFFF; painter->strength = 255; return 1; }
    painter->strength = (uint32_t)(fmax(0, fmin(1, opacity)) * 255 + 0.5);
    painter->kind = InkPlain;
    painter->color = paint->kind == PaintText ? style->color : paint->color;
    if (paint->kind == PaintServer) {
        Node *node = nodeWithIdentity(scene->document, paint->server);
        int isMade = 0;
        if (node && isAmong(node->name, "linearGradient radialGradient")) {
            isMade = makeGradient(scene, node, shape, painter);
            if (isMade < 0) { painter->kind = InkAlong; painter->spread = SpreadEnds; painter->back = (Matrix){ 0, 0, 0, 0, 1, 0 }; isMade = 1; }
        } else if (node && strcmp(node->name, "pattern") == 0) isMade = makePattern(scene, node, shape, painter);
        if (!isMade) { free(painter->tile.pixels); painter->tile.pixels = NULL; painter->kind = InkPlain; painter->color = paint->color; }
    }
    return painter->strength && (painter->kind != InkPlain || painter->color >> 24);
}

static const Ink usualInk = { .fill = { PaintColor, 0xFF000000, NULL }, .fillOpacity = 1, .strokeOpacity = 1, .width = 1, .miter = 4 };

static void drawShape(const Scene *scene, const Style *style, const Shape *shape, double opacity) {
    Painter painter;
    const Ink *ink = style->ink ? style->ink : &usualInk;
    Matrix matrix = scene->matrix;
    if (style->isHidden || !shape->count) return;
    if (makePainter(scene, style, scene->isCut && ink->fill.kind == PaintNone ? &usualInk.fill : &ink->fill, ink->fillOpacity * opacity, shape, &painter)) {
        fillShape(scene->canvas, shape, &matrix, &painter, scene->isCut ? ink->clipsEvenOdd : ink->isEvenOdd);
        free(painter.tile.pixels);
    }
    if (scene->isCut || ink->stroke.kind == PaintNone || !(ink->width > 0)) return;
    if (!makePainter(scene, style, &ink->stroke, ink->strokeOpacity * opacity, shape, &painter)) return;
    Pen pen = { &matrix, ink->width / 2, ink->miter, ink->end, ink->join, scene->canvas->height, scaleOf(&matrix) };
    beginSides(scene->canvas);
    for (int index = 0; index < shape->runCount; index++) {
        const Run *run = &shape->runs[index];
        if (!run->count) continue;
        if (ink->dashCount) strokeDashes(&pen, ink, shape->dots + run->start, run->count, run->isClosed); else strokeRun(&pen, shape->dots + run->start, run->count, run->isClosed);
    }
    fillSides(scene->canvas, &painter, 0);
    free(painter.tile.pixels);
}

// MARK: Text

typedef struct { const char *text; int length; const Style *style; double x, y, dx, dy, stretch; int hasX, hasY; } Piece;
typedef struct { Piece *list; int count, endsBlank; } Pieces;

static void collectText(const Scene *scene, Node *node, const Style *style, Pieces *pieces, int depth) {
    Piece start = { .stretch = -1 };
    const char *x = attributeOf(node, "x"), *y = attributeOf(node, "y"), *space = attributeOf(node, "xml:space");
    int isKept = (space && strcmp(space, "preserve") == 0) || style->whiteSpace >= SpacePre;
    start.hasX = x && *x; start.hasY = y && *y;
    start.x = lengthFrom(x, scene->width, style->font.size, 0);
    start.y = lengthFrom(y, scene->height, style->font.size, 0);
    start.dx = lengthFrom(attributeOf(node, "dx"), scene->width, style->font.size, 0);
    start.dy = lengthFrom(attributeOf(node, "dy"), scene->height, style->font.size, 0);
    start.stretch = lengthFrom(attributeOf(node, "textLength"), scene->width, style->font.size, -1);
    if (start.hasX || start.hasY || start.dx != 0 || start.dy != 0 || start.stretch > 0) {
        start.style = style;
        start.text = "";
        pieces->list = growList(pieces->list, pieces->count, sizeof *pieces->list);
        pieces->list[pieces->count++] = start;
    }
    for (Node *child = node->first; child; child = child->next) {
        if (child->kind == NodeElement) {
            if (depth > 20 || !isAmong(child->name, "tspan a textPath")) continue;
            Scene inner = *scene;
            const Style *own = scene->around ? styleUnder(child, style, scene->pool) : child->style;
            if (!own || own->display == DisplayNone) continue;
            if (scene->around) inner.around = own;
            collectText(&inner, child, own, pieces, depth + 1);
            continue;
        }
        char *text = takeFromPool(scene->pool, strlen(child->text) + 1);
        int length = 0;
        for (const char *from = child->text; *from; from++) {
            char letter = isBlank(*from) ? ' ' : *from;
            if (letter == ' ' && !isKept && pieces->endsBlank) continue;
            text[length++] = letter;
            pieces->endsBlank = letter == ' ';
        }
        if (!length) continue;
        pieces->list = growList(pieces->list, pieces->count, sizeof *pieces->list);
        pieces->list[pieces->count++] = (Piece){ .text = text, .length = length, .style = style, .stretch = -1 };
    }
}

// Letters are made for the size they are seen in and then put in the size that was said: Meridian's
// are not the same in all sizes, and the smallest that can be made is far larger than a unit can be.
static FontChoice seenFont(const Style *style, double scale, double *less) {
    FontChoice font = style->font;
    double size = font.size * scale;
    font.size = size < 8 ? 8 : size > 400 ? 400 : floor(size + 0.5);
    *less = font.size > 0 ? style->font.size / font.size : 0;
    return font;
}

static double widthOfPiece(const Piece *piece, double scale) {
    double less;
    FontChoice font = seenFont(piece->style, scale, &less);
    return widthOfText(&font, 0, piece->text, piece->length) * less + piece->style->letterSpacing * piece->length;
}

static void drawText(const Scene *scene, Node *node, const Style *style, double opacity) {
    Pieces pieces = { NULL, 0, 1 };
    double x = 0, y = 0, scale = scaleOf(&scene->matrix);
    collectText(scene, node, style, &pieces, 0);
    for (int index = pieces.count - 1; index >= 0 && pieces.endsBlank; index--) if (pieces.list[index].length) { pieces.list[index].length--; break; }    // the space at the end
    for (int index = 0; index < pieces.count;) {
        int end = index;
        double width = 0, stretch = -1;
        do { // what is placed together, up to the next with a place of its own
            width += widthOfPiece(&pieces.list[end], scale) + (end > index ? pieces.list[end].dx : 0);
            if (pieces.list[end].stretch > 0 && stretch < 0) stretch = pieces.list[end].stretch;
            end++;
        } while (end < pieces.count && !pieces.list[end].hasX);
        const Piece *first = &pieces.list[index];
        const Ink *ink = first->style->ink ? first->style->ink : &usualInk;
        double wider = stretch > 0 && width > 0 ? stretch / width : 1;
        if (first->hasX) x = first->x;
        x += first->dx;
        x -= ink->anchor == AlignCenter ? width * wider / 2 : ink->anchor == AlignRight ? width * wider : 0;
        double start = x;
        for (int part = index; part < end; part++) {
            const Piece *piece = &pieces.list[part];
            double less;
            FontChoice font = seenFont(piece->style, scale, &less);
            if (piece->hasY) y = piece->y;
            y += piece->dy;
            if (part > index) x += piece->dx * wider;
            for (const char *text = piece->text, *last = text + piece->length; text < last;) {
                LetterLines lines = { NULL, 0 };
                Painter painter;
                Letter one;
                double pen = 0;
                nextLetter(&font, piece->text, &text, last, &one);
                int count = less > 0 && !piece->style->isHidden && ++elementCount < ELEMENT_LIMIT ? linesOfLetter(&font, &one, &lines, &pen) : 0;
                if (count) {
                    Scene letter = *scene;
                    Shape room = { .scale = 1 };
                    const Ink *own = piece->style->ink ? piece->style->ink : &usualInk;
                    const Paint *paint = own->fill.kind == PaintNone && !scene->isCut ? &own->stroke : &own->fill;
                    Matrix matrix = scaled(moved(scene->matrix, x + one.shift * less * wider, y), less * wider, less);
                    addBox(&room, start, y - font.size * less, width * wider + 1e-3, font.size * less * 1.3, 0, 0);     // what a gradient goes over
                    if (makePainter(&letter, piece->style, paint, own->fillOpacity * opacity, &room, &painter)) {
                        Pen line = { &matrix, pen / 2, 4, EndRound, JoinRound, scene->canvas->height, scaleOf(&matrix) };
                        beginSides(scene->canvas);
                        for (int part_ = 0; part_ < count; part_++) {
                            const LetterLine *side = &lines.list[part_];
                            Dot ends[2] = { { side->fromX, side->fromY }, { side->toX, side->toY } };
                            if (pen > 0) strokeRun(&line, ends, 2, 0); else addSide(placed(&matrix, ends[0]), placed(&matrix, ends[1]), scene->canvas->height);
                        }
                        fillSides(scene->canvas, &painter, 0);
                        free(painter.tile.pixels);
                    }
                    freeShape(&room);
                }
                free(lines.list);
                x += (one.advance * less + piece->style->letterSpacing) * wider;
            }
        }
        index = end;
    }
    free(pieces.list);
}

// MARK: Rooms with places of their own

// From what is in an element with a viewBox to the room it has.
static Matrix viewMatrix(const Node *node, double width, double height, double *innerWidth, double *innerHeight) {
    const char *text = attributeOf(node, "viewBox"), *how = attributeOf(node, "preserveAspectRatio");
    double box[4], across, down;
    *innerWidth = width;
    *innerHeight = height;
    for (int index = 0; index < 4; index++) if (!text || !nextNumber(&text, &box[index])) return unmoved;
    if (!(box[2] > 0) || !(box[3] > 0)) return unmoved;
    *innerWidth = box[2];
    *innerHeight = box[3];
    across = width / box[2];
    down = height / box[3];
    if (how && strstr(how, "none")) return moved(scaled(unmoved, across, down), -box[0], -box[1]);
    double size = how && strstr(how, "slice") ? fmax(across, down) : fmin(across, down), shareX = how && strstr(how, "xMin") ? 0 : how && strstr(how, "xMax") ? 1 : 0.5, shareY = how && strstr(how, "YMin") ? 0 : how && strstr(how, "YMax") ? 1 : 0.5;
    return moved(scaled(moved(unmoved, (width - box[2] * size) * shareX, (height - box[3] * size) * shareY), size, size), -box[0], -box[1]);
}

// What lets only so much through as both do. It is to be freed; NULL: there is no memory.
static uint8_t *cutBy(const Canvas *canvas, const uint32_t *pixels, int isMask) {
    size_t count = (size_t)canvas->width * (size_t)canvas->height;
    uint8_t *clip = malloc(count);
    for (size_t index = 0; clip && index < count; index++) {
        uint32_t color = pixels[index], share = isMask ? ((color >> 16 & 255) * 54 + (color >> 8 & 255) * 183 + (color & 255) * 19) >> 8 : color >> 24;     // a mask goes by brightness
        clip[index] = (uint8_t)(canvas->clip ? (share * canvas->clip[index] + 127) / 255 : share);
    }
    return clip;
}

// How much of the canvas is let through if nothing outside of a box is seen. NULL: all, or there is no memory.
static uint8_t *boxClip(const Canvas *canvas, const Matrix *matrix, double x, double y, double width, double height) {
    Dot one = placed(matrix, (Dot){ x, y }), other = placed(matrix, (Dot){ x + width, y + height });
    int isStraight = fabs(matrix->b) + fabs(matrix->c) < 1e-9 || fabs(matrix->a) + fabs(matrix->d) < 1e-9;
    if (isStraight && fmin(one.x, other.x) < 0.5 && fmin(one.y, other.y) < 0.5 && fmax(one.x, other.x) > canvas->width - 0.5 && fmax(one.y, other.y) > canvas->height - 0.5) return NULL;     // the canvas ends there anyway
    if (!canUse(canvas->width * (double)canvas->height)) return NULL;
    Canvas layer = { canvas->width, canvas->height, calloc((size_t)canvas->width * (size_t)canvas->height, sizeof(uint32_t)), NULL };
    if (!layer.pixels) return NULL;
    Painter painter;
    Shape box = { .scale = 1 };
    painter.kind = InkPlain;
    painter.color = 0xFFFFFFFF;
    painter.strength = 255;
    addBox(&box, x, y, width, height, 0, 0);
    fillShape(&layer, &box, matrix, &painter, 0);
    freeShape(&box);
    uint8_t *clip = cutBy(canvas, layer.pixels, 0);
    free(layer.pixels);
    return clip;
}

// The room a mask or a filter is for: a little more than the element, if it does not say. NULL: no less than all.
static uint8_t *roomClip(const Scene *scene, Node *node, const Node *owner, const char *unitsName, const Canvas *canvas) {
    const char *units = attributeOf(owner, unitsName);
    int isWhole = units && strcmp(units, "userSpaceOnUse") == 0;
    Bounds bounds = { 0, 0, scene->width, scene->height };
    if (!isWhole) {
        bounds = (Bounds){ 1e30, 1e30, -1e30, -1e30 };
        findBounds(scene, node, &unmoved, &bounds);
        if (!(bounds.right > bounds.left) || !(bounds.bottom > bounds.top)) return NULL;       // of a text, or something seen elsewhere, it is not known
    }
    double wide = bounds.right - bounds.left, high = bounds.bottom - bounds.top, unitX = isWhole ? wide : 1, unitY = isWhole ? high : 1;
    double x = lengthFrom(attributeOf(owner, "x"), unitX, 16, -0.1 * unitX), y = lengthFrom(attributeOf(owner, "y"), unitY, 16, -0.1 * unitY);
    double width = lengthFrom(attributeOf(owner, "width"), unitX, 16, 1.2 * unitX), height = lengthFrom(attributeOf(owner, "height"), unitY, 16, 1.2 * unitY);
    if (!isWhole) { x = bounds.left + x * wide; y = bounds.top + y * high; width *= wide; height *= high; }
    return boxClip(canvas, &scene->matrix, x, y, width, height);
}

// What is left of the canvas for an element with a <clipPath> or a <mask>. NULL: it cannot be made.
static uint8_t *cutFor(const Scene *scene, Node *node, const char *name, int isMask) {
    Node *cutter = nodeWithIdentity(scene->document, name);
    if (!cutter || strcmp(cutter->name, isMask ? "mask" : "clipPath") != 0 || scene->depth >= NESTED_LIMIT || !canUse(scene->canvas->width * (double)scene->canvas->height)) return NULL;
    Canvas layer = { scene->canvas->width, scene->canvas->height, calloc((size_t)scene->canvas->width * (size_t)scene->canvas->height, sizeof(uint32_t)), NULL };
    if (!layer.pixels) return NULL;
    const char *units = attributeOf(cutter, isMask ? "maskContentUnits" : "clipPathUnits");
    Scene inner = *scene;
    inner.canvas = &layer;
    inner.around = NULL;
    inner.depth++;
    inner.isCut = !isMask;
    if (cutter->style && cutter->style->turn) inner.matrix = joined(inner.matrix, readTurn(cutter->style->turn));
    if (units && strcmp(units, "objectBoundingBox") == 0) {
        Bounds bounds = { 1e30, 1e30, -1e30, -1e30 };
        findBounds(scene, node, &unmoved, &bounds);
        if (bounds.right > bounds.left && bounds.bottom > bounds.top && bounds.right < FAR) inner.matrix = scaled(moved(inner.matrix, bounds.left, bounds.top), bounds.right - bounds.left, bounds.bottom - bounds.top);
    }
    uint8_t *room = isMask ? roomClip(scene, node, cutter, "maskUnits", &layer) : NULL;
    layer.clip = room;
    for (Node *child = cutter->first; child; child = child->next) drawElement(&inner, child);
    free(room);
    uint8_t *clip = cutBy(scene->canvas, layer.pixels, isMask);
    free(layer.pixels);
    return clip;
}

// MARK: Filters

// One pass of taking the middle of `size` pixels, along rows or columns; three of them are nearly a blur as it should be.
static void blurLine(uint32_t *pixels, size_t step, int count, int size, int before, uint32_t *line) {
    uint32_t sums[4] = { 0, 0, 0, 0 }, half = (uint32_t)size / 2;
    for (int index = 0; index < count; index++) line[index] = pixels[(size_t)index * step];
    for (int index = -before; index < count; index++) {
        int next = index + size - 1 - before, gone = index - before - 1;
        if (next < count && next >= 0) for (int part = 0; part < 4; part++) sums[part] += line[next] >> part * 8 & 255;
        if (gone >= 0) for (int part = 0; part < 4; part++) sums[part] -= line[gone] >> part * 8 & 255;
        if (index < 0) continue;
        uint32_t color = 0;
        for (int part = 0; part < 4; part++) color |= (sums[part] + half) / (uint32_t)size << part * 8;
        pixels[(size_t)index * step] = color;
    }
}

static void blur(Canvas *canvas, double across, double down) {
    int width = canvas->width, height = canvas->height, left = width, right = -1, top = height, bottom = -1;
    uint32_t *line = malloc((size_t)(width > height ? width : height) * sizeof *line);
    for (int row = 0; row < height; row++) { // only around what there is
        const uint32_t *pixels = canvas->pixels + (size_t)row * (size_t)width;
        int first = 0, last = width - 1;
        while (first < width && !pixels[first]) first++;
        if (first == width) continue;
        while (!pixels[last]) last--;
        if (first < left) left = first;
        if (last > right) right = last;
        if (top == height) top = row;
        bottom = row;
    }
    if (line && right >= left) for (int axis = 0; axis < 2; axis++) {
        double size = axis ? down : across;
        int box = size > 2000 ? 3760 : (int)(size * 3 * sqrt(2 * M_PI) / 4 + 0.5), reach = box * 3 / 2 + 1;
        if (box < 2) continue;
        if (axis) { top = top > reach ? top - reach : 0; bottom = bottom + reach < height ? bottom + reach : height - 1; } else { left = left > reach ? left - reach : 0; right = right + reach < width ? right + reach : width - 1; }
        if (!canUse(6.0 * (right - left + 1) * (bottom - top + 1))) break;
        for (int pass = 0; pass < 3; pass++) {
            // One of an even size is a little beside the middle: the next goes to the other side, and the last is larger.
            int own = box % 2 ? box : pass == 2 ? box + 1 : box, before = own % 2 ? own / 2 : own / 2 - (pass == 1);
            if (axis) for (int column = left; column <= right; column++) blurLine(canvas->pixels + (size_t)top * (size_t)width + column, (size_t)width, bottom - top + 1, own, before, line);
            else for (int row = top; row <= bottom; row++) blurLine(canvas->pixels + (size_t)row * (size_t)width + left, 1, right - left + 1, own, before, line);
        }
    }
    free(line);
}

static void shift(Canvas *canvas, int right, int down) {
    size_t width = (size_t)canvas->width;
    uint32_t *old = canvas->pixels, *fresh = calloc(width * (size_t)canvas->height, sizeof *fresh);
    if (!fresh) return;
    for (int row = 0; row < canvas->height; row++) for (int column = 0; column < canvas->width; column++) {
        int64_t fromRow = (int64_t)row - down, fromColumn = (int64_t)column - right;
        if (fromRow >= 0 && fromRow < canvas->height && fromColumn >= 0 && fromColumn < canvas->width) fresh[(size_t)row * width + (size_t)column] = old[(size_t)fromRow * width + (size_t)fromColumn];
    }
    free(old);
    canvas->pixels = fresh;
}

static int wholeOf(double value) { return value > 1e6 ? 1000000 : value < -1e6 ? -1000000 : (int)floor(value + 0.5); }

static uint32_t inOtherColors(uint32_t color, const double matrix[20]) {
    double alpha = (color >> 24) / 255.0, parts[4] = { alpha > 0 ? (color >> 16 & 255) / 255.0 / alpha : 0, alpha > 0 ? (color >> 8 & 255) / 255.0 / alpha : 0, alpha > 0 ? (color & 255) / 255.0 / alpha : 0, alpha }, fresh[4];
    for (int row = 0; row < 4; row++) {
        fresh[row] = matrix[row * 5 + 4];
        for (int part = 0; part < 4; part++) fresh[row] += matrix[row * 5 + part] * parts[part];
        fresh[row] = fmax(0, fmin(1, fresh[row]));
    }
    return (uint32_t)(fresh[3] * 255 + 0.5) << 24 | (uint32_t)(fresh[0] * fresh[3] * 255 + 0.5) << 16 | (uint32_t)(fresh[1] * fresh[3] * 255 + 0.5) << 8 | (uint32_t)(fresh[2] * fresh[3] * 255 + 0.5);
}

static void readColorMatrix(const Node *node, double matrix[20]) {
    const char *kind = attributeOf(node, "type"), *values = attributeOf(node, "values");
    double value = 1;
    memset(matrix, 0, 20 * sizeof *matrix);
    for (int index = 0; index < 4; index++) matrix[index * 6] = 1;
    if (!kind || strcmp(kind, "matrix") == 0) {
        double numbers[20];
        for (int index = 0; index < 20; index++) if (!values || !nextNumber(&values, &numbers[index])) return;
        memcpy(matrix, numbers, sizeof numbers);
        return;
    }
    if (values) nextNumber(&values, &value);
    if (strcmp(kind, "luminanceToAlpha") == 0) { memset(matrix, 0, 20 * sizeof *matrix); matrix[15] = 0.2126; matrix[16] = 0.7152; matrix[17] = 0.0722; return; }
    static const double light[3] = { 0.213, 0.715, 0.072 }, sines[3][3] = { { -0.213, -0.715, 0.928 }, { 0.143, 0.14, -0.283 }, { -0.787, 0.715, 0.072 } };
    double along = cos(value * M_PI / 180), across = sin(value * M_PI / 180);
    int isTurn = strcmp(kind, "hueRotate") == 0;
    if (!isTurn && strcmp(kind, "saturate") != 0) return;
    for (int row = 0; row < 3; row++) for (int part = 0; part < 3; part++) matrix[row * 5 + part] = isTurn ? light[part] + along * ((row == part) - light[part]) + across * sines[row][part] : light[part] + value * ((row == part) - light[part]);
}

static const char *saidIn(Pool *pool, const char *own, const char *name) {
    const char *from = strstr(own, name);
    if (!from) return NULL;
    from += strlen(name);
    while (isBlank(*from)) from++;
    return copyToPool(pool, from, strcspn(from, ";"));
}

#define RESULT_LIMIT 24
// What a <filter> makes of a layer. Steps that are not known pass on what they get.
static void applyFilter(const Scene *scene, Node *filter, Canvas *layer) {
    struct { const char *name; uint32_t *pixels; } results[RESULT_LIMIT];
    int count = 0;
    size_t size = (size_t)layer->width * (size_t)layer->height, bytes = size * sizeof(uint32_t);
    const char *units = attributeOf(filter, "primitiveUnits");
    double across = hypot(scene->matrix.a, scene->matrix.b), down = hypot(scene->matrix.c, scene->matrix.d);
    if (units && strcmp(units, "objectBoundingBox") == 0) return;
    for (Node *step = filter->first; step && count < RESULT_LIMIT; step = step->next) {
        if (step->kind != NodeElement || strncmp(step->name, "fe", 2) != 0) continue;
        if (!canUse((double)size)) break;
        const char *wanted[2] = { attributeOf(step, "in"), attributeOf(step, "in2") }, *kind = step->name + 2;
        const uint32_t *in[2] = { count ? results[count - 1].pixels : layer->pixels, count ? results[count - 1].pixels : layer->pixels };
        int isAlpha[2] = { 0, 0 };
        for (int which = 0; which < 2; which++) if (wanted[which]) {
            if (strncmp(wanted[which], "Source", 6) == 0) { in[which] = layer->pixels; isAlpha[which] = strcmp(wanted[which], "SourceAlpha") == 0; }
            for (int index = 0; index < count; index++) if (results[index].name && strcmp(results[index].name, wanted[which]) == 0) { in[which] = results[index].pixels; isAlpha[which] = 0; }
        }
        Canvas made = { layer->width, layer->height, malloc(bytes), NULL };
        if (!made.pixels) break;
        if (isAlpha[0]) for (size_t index = 0; index < size; index++) made.pixels[index] = in[0][index] & 0xFF000000; else memcpy(made.pixels, in[0], bytes);
        double dx = lengthFrom(attributeOf(step, "dx"), 0, 16, 0) * across, dy = lengthFrom(attributeOf(step, "dy"), 0, 16, 0) * down, spread[2] = { 0, 0 };
        const char *deviation = attributeOf(step, "stdDeviation"), *flood = attributeOf(step, "flood-color"), *floodOpacity = attributeOf(step, "flood-opacity"), *own = attributeOf(step, "style");
        if (deviation && nextNumber(&deviation, &spread[0]) && !nextNumber(&deviation, &spread[1])) spread[1] = spread[0];
        uint32_t color = 0xFF000000;
        if (own && !flood) flood = saidIn(scene->pool, own, "flood-color:");       // these are not among the properties that are known
        if (own && !floodOpacity) floodOpacity = saidIn(scene->pool, own, "flood-opacity:");
        if (flood) readColor(flood, &color);
        color = asSeen((color & 0xFFFFFF) | (uint32_t)((color >> 24) * fmax(0, fmin(1, lengthFrom(floodOpacity, 1, 16, 1)))) << 24);
        if (strcmp(kind, "GaussianBlur") == 0) blur(&made, spread[0] * across, spread[1] * down);
        else if (strcmp(kind, "Offset") == 0) shift(&made, wholeOf(dx), wholeOf(dy));
        else if (strcmp(kind, "Flood") == 0) for (size_t index = 0; index < size; index++) made.pixels[index] = color;
        else if (strcmp(kind, "DropShadow") == 0) {
            if (!attributeOf(step, "dx")) dx = 2 * across;
            if (!attributeOf(step, "dy")) dy = 2 * down;
            if (!attributeOf(step, "stdDeviation")) spread[0] = spread[1] = 2;
            blur(&made, spread[0] * across, spread[1] * down);
            shift(&made, wholeOf(dx), wholeOf(dy));
            for (size_t index = 0; index < size; index++) made.pixels[index] = over(weakenedBy(color, made.pixels[index] >> 24), in[0][index]);
        } else if (strcmp(kind, "ColorMatrix") == 0) {
            double matrix[20];
            readColorMatrix(step, matrix);
            for (size_t index = 0; index < size; index++) if (made.pixels[index] || matrix[19] > 0) made.pixels[index] = inOtherColors(made.pixels[index], matrix);
        } else if (strcmp(kind, "Merge") == 0) {
            memset(made.pixels, 0, bytes);
            for (Node *part = step->first; part; part = part->next) {
                const char *name = part->kind == NodeElement ? attributeOf(part, "in") : NULL;
                if (part->kind != NodeElement || strcmp(part->name, "feMergeNode") != 0) continue;
                const uint32_t *pixels = !name && count ? results[count - 1].pixels : layer->pixels;
                int isShade = name && strcmp(name, "SourceAlpha") == 0;
                for (int index = 0; name && index < count; index++) if (results[index].name && strcmp(results[index].name, name) == 0) pixels = results[index].pixels;
                for (size_t index = 0; index < size; index++) if (pixels[index]) made.pixels[index] = over(made.pixels[index], isShade ? pixels[index] & 0xFF000000 : pixels[index]);
            }
        } else if (strcmp(kind, "Blend") == 0 || strcmp(kind, "Composite") == 0) {
            const char *how = attributeOf(step, kind[0] == 'B' ? "mode" : "operator");
            double k[4] = { 0 };
            if (how && strcmp(how, "arithmetic") == 0) { static const char *const names[] = { "k1", "k2", "k3", "k4" }; for (int index = 0; index < 4; index++) k[index] = lengthFrom(attributeOf(step, names[index]), 1, 16, 0); }
            for (size_t index = 0; index < size; index++) {
                uint32_t upper = made.pixels[index], lower = isAlpha[1] ? in[1][index] & 0xFF000000 : in[1][index], a = upper >> 24, b = lower >> 24;
                if (!how || isAmong(how, "over normal")) made.pixels[index] = over(lower, upper);
                else if (strcmp(how, "in") == 0) made.pixels[index] = weakenedBy(upper, b);
                else if (strcmp(how, "out") == 0) made.pixels[index] = weakenedBy(upper, 255 - b);
                else if (strcmp(how, "atop") == 0) made.pixels[index] = weakenedBy(upper, b) + weakenedBy(lower, 255 - a);
                else if (strcmp(how, "xor") == 0) made.pixels[index] = weakenedBy(upper, 255 - b) + weakenedBy(lower, 255 - a);
                else {
                    uint32_t result = 0;
                    for (int shiftBy = 0; shiftBy < 32; shiftBy += 8) {
                        double one = (upper >> shiftBy & 255) / 255.0, other = (lower >> shiftBy & 255) / 255.0, value;
                        if (strcmp(how, "arithmetic") == 0) value = k[0] * one * other + k[1] * one + k[2] * other + k[3];
                        else if (shiftBy == 24) value = one + other - one * other;
                        else if (strcmp(how, "multiply") == 0) value = one * (1 - b / 255.0) + other * (1 - a / 255.0) + one * other;
                        else if (strcmp(how, "screen") == 0) value = one + other - one * other;
                        else value = one + other * (1 - a / 255.0);
                        result |= (uint32_t)(fmax(0, fmin(1, value)) * 255 + 0.5) << shiftBy;
                    }
                    made.pixels[index] = result;
                }
            }
        }
        results[count].name = attributeOf(step, "result");
        results[count++].pixels = made.pixels;
    }
    if (count) memcpy(layer->pixels, results[count - 1].pixels, bytes);
    for (int index = 0; index < count; index++) free(results[index].pixels);
}

static void drawChildren(const Scene *scene, Node *node) { for (Node *child = node->first; child; child = child->next) drawElement(scene, child); }

// An <svg> or <symbol> in the room it is given. What reaches out of it is not seen.
static void drawRoom(const Scene *scene, Node *node, const Style *style, double x, double y, double width, double height) {
    Scene inner = *scene;
    Canvas canvas = *scene->canvas;
    uint8_t *clip = NULL;
    if (!(width > 0) || !(height > 0)) return;
    inner.matrix = moved(scene->matrix, x, y);
    clip = boxClip(&canvas, &inner.matrix, 0, 0, width, height);
    if (clip) canvas.clip = clip;
    inner.canvas = &canvas;
    inner.matrix = joined(inner.matrix, viewMatrix(node, width, height, &inner.width, &inner.height));
    drawChildren(&inner, node);
    free(clip);
}

static void drawUse(const Scene *scene, Node *node, const Style *style) {
    const char *reference = referenceOf(node);
    Scene inner = *scene;
    Node *target = targetIn(scene->document, reference);
    int isBorrowed = 0;
    if (!reference || scene->depth >= NESTED_LIMIT) return;
    if (!target && *reference != '#' && scene->document == scene->host) { // in a file of its own, with many of them
        const char *mark = strchr(reference, '#');
        const Image *file = mark ? imageAt(scene->host, NULL, reference) : NULL;
        if (!file || !file->drawing || file->drawing->document == scene->document) return;
        inner.document = file->drawing->document;
        target = targetIn(inner.document, mark);
        if (target) isBorrowed = borrowSheets(inner.document);
    }
    for (const Node *around = node; target && around; around = around->parent) if (around == target) target = NULL;    // itself
    if (target) {
        inner.around = style;
        inner.depth++;
        inner.matrix = moved(scene->matrix, numberOf(scene, node, "x", scene->width, 0), numberOf(scene, node, "y", scene->height, 0));
        const Style *own = styleIn(&inner, target);
        if (isAmong(target->name, "symbol svg")) {
            double width = numberOf(scene, node, "width", scene->width, -1), height = numberOf(scene, node, "height", scene->height, -1);
            int isRoom = target->name[1] == 'v';
            if (width < 0) width = isRoom ? numberOf(scene, target, "width", scene->width, scene->width) : scene->width;
            if (height < 0) height = isRoom ? numberOf(scene, target, "height", scene->height, scene->height) : scene->height;
            inner.around = own;
            if (own->display != DisplayNone) drawRoom(&inner, target, own, 0, 0, width, height);
        } else drawElement(&inner, target);
    }
    if (isBorrowed) returnSheets();
}

static void drawPicture(const Scene *scene, Node *node, double opacity) {
    const char *reference = referenceOf(node), *how = attributeOf(node, "preserveAspectRatio");
    // A file has what it shows in itself: it may not ask for others.
    if (!reference || scene->isCut || scene->depth >= NESTED_LIMIT || (scene->document != scene->host && strncmp(reference, "data:", 5) != 0)) return;
    Image *image = imageAt(scene->host, NULL, reference);
    double x = numberOf(scene, node, "x", scene->width, 0), y = numberOf(scene, node, "y", scene->height, 0), own[2];
    if (!image || image->state != ImageHere) return;
    sizeOfImage(image, 1, &own[0], &own[1]);
    double width = numberOf(scene, node, "width", scene->width, own[0]), height = numberOf(scene, node, "height", scene->height, own[1]);
    if (!(width > 0) || !(height > 0) || !(own[0] > 0) || !(own[1] > 0)) return;
    double shown[4] = { x, y, width, height };
    if (!how || !strstr(how, "none")) {
        double across = width / own[0], down = height / own[1], size = how && strstr(how, "slice") ? fmax(across, down) : fmin(across, down);
        double shareX = how && strstr(how, "xMin") ? 0 : how && strstr(how, "xMax") ? 1 : 0.5, shareY = how && strstr(how, "YMin") ? 0 : how && strstr(how, "YMax") ? 1 : 0.5;
        shown[2] = own[0] * size; shown[3] = own[1] * size;
        shown[0] = x + (width - shown[2]) * shareX; shown[1] = y + (height - shown[3]) * shareY;
    }
    double wide = hypot(scene->matrix.a, scene->matrix.b) * shown[2], high = hypot(scene->matrix.c, scene->matrix.d) * shown[3];
    if (!(wide > 0) || !(high > 0) || !(wide * high < LARGEST_DRAWN * 4)) return;
    Painter painter;
    Matrix matrix = scaled(moved(scene->matrix, shown[0], shown[1]), shown[2], shown[3]);
    memset(&painter, 0, offsetof(Painter, shades));
    painter.kind = InkTiles;
    painter.spread = SpreadEnds;
    painter.strength = (uint32_t)(fmax(0, fmin(1, opacity)) * 255 + 0.5);
    painter.tile = (Canvas){ (int)fmax(1, ceil(wide - 0.01)), (int)fmax(1, ceil(high - 0.01)), NULL, NULL };
    if (!turnBack(&matrix, &painter.back)) return;
    Matrix back = painter.back;
    Canvas tile = painter.tile;
    uint32_t strength = painter.strength;
    if (image->drawing) { // which uses all of this memory itself
        int dots = dotCount, elements = elementCount;
        if (image->drawing->document == scene->document || scene->depth > 2) return;
        isNested++;
        tile.pixels = isNested < 4 ? drawnPixels(image->drawing, tile.width, tile.height, shown[2], shown[3]) : NULL;
        isNested--;
        dotCount += dots; elementCount += elements;
    } else tile.pixels = resizedPixels(&image->bitmap, tile.width, tile.height);
    if (!tile.pixels) return;
    memset(&painter, 0, offsetof(Painter, shades));
    painter.kind = InkTiles; painter.spread = SpreadEnds; painter.strength = strength; painter.back = back; painter.tile = tile;
    Shape box = { .scale = 1 };
    addBox(&box, fmax(x, shown[0]), fmax(y, shown[1]), fmin(width, shown[2]), fmin(height, shown[3]), 0, 0);
    fillShape(scene->canvas, &box, &scene->matrix, &painter, 0);
    freeShape(&box);
    free(tile.pixels);
}

static void drawElement(const Scene *scene, Node *node) {
    static const char drawn[] = "g a svg switch use path rect circle ellipse line polyline polygon text image";
    if (node->kind != NodeElement || ++elementCount > ELEMENT_LIMIT || !isAmong(node->name, drawn)) return;
    const Style *style = styleIn(scene, node);
    if (!style || style->display == DisplayNone || (style->opacity <= 0 && !scene->isCut)) return;
    Scene inner = *scene;
    Canvas canvas = *scene->canvas, below;
    uint8_t *clips[3] = { NULL, NULL, NULL };
    int isGroup = isAmong(node->name, "g a svg switch use"), isLayer = 0;
    double opacity = style->opacity > 1 ? 1 : style->opacity;
    if (scene->around) { inner.around = style; elementCount += 5; }     // its style was made for this
    if (style->turn) inner.matrix = joined(scene->matrix, readTurn(style->turn));
    inner.canvas = &canvas;
    if (style->cut && (clips[0] = cutFor(&inner, node, style->cut, 0))) canvas.clip = clips[0];
    if (style->mask.count && style->mask.list[0].picture && style->mask.list[0].picture[0] == '#' && !scene->isCut && (clips[1] = cutFor(&inner, node, style->mask.list[0].picture + 1, 1))) canvas.clip = clips[1];
    Node *filter = style->filter && !scene->isCut && scene->depth < NESTED_LIMIT ? nodeWithIdentity(scene->document, style->filter) : NULL;
    if (filter && strcmp(filter->name, "filter") != 0) filter = NULL;
    if ((filter || (isGroup && opacity < 1)) && !scene->isCut && scene->depth < NESTED_LIMIT && canUse(canvas.width * (double)canvas.height)) { // it is made on its own first, and then seen through as one
        uint32_t *pixels = calloc((size_t)canvas.width * (size_t)canvas.height, sizeof *pixels);
        if (pixels) { below = canvas; canvas.pixels = pixels; canvas.clip = NULL; isLayer = 1; inner.depth++; }
    }
    if (strcmp(node->name, "use") == 0) drawUse(&inner, node, style);
    else if (strcmp(node->name, "svg") == 0) drawRoom(&inner, node, style, numberOf(&inner, node, "x", scene->width, 0), numberOf(&inner, node, "y", scene->height, 0), numberOf(&inner, node, "width", scene->width, scene->width), numberOf(&inner, node, "height", scene->height, scene->height));
    else if (strcmp(node->name, "switch") == 0) { // the first that is known
        Node *child = node->first;
        while (child && (child->kind != NodeElement || !isAmong(child->name, drawn) || attributeOf(child, "requiredExtensions") || (attributeOf(child, "systemLanguage") && strncmp(attributeOf(child, "systemLanguage"), "en", 2) != 0))) child = child->next;
        if (child) drawElement(&inner, child);
    } else if (isGroup) drawChildren(&inner, node);
    else if (strcmp(node->name, "text") == 0) drawText(&inner, node, style, isLayer ? 1 : opacity);
    else if (strcmp(node->name, "image") == 0) drawPicture(&inner, node, isLayer ? 1 : opacity);
    else {
        Shape shape = { .scale = scaleOf(&inner.matrix) };
        makeShape(&inner, node, &shape);
        drawShape(&inner, style, &shape, isLayer ? 1 : opacity);
        freeShape(&shape);
    }
    if (isLayer) {
        if (filter) {
            applyFilter(&inner, filter, &canvas);
            clips[2] = roomClip(&inner, node, filter, "filterUnits", &below);
            if (clips[2]) below.clip = clips[2];
        }
        uint32_t strength = (uint32_t)(opacity * 255 + 0.5);
        for (size_t index = 0, count = (size_t)canvas.width * (size_t)canvas.height; index < count; index++) if (canvas.pixels[index]) below.pixels[index] = over(below.pixels[index], weakenedBy(canvas.pixels[index], below.clip ? strength * below.clip[index] / 255 : strength));
        free(canvas.pixels);
    }
    free(clips[0]);
    free(clips[1]);
    free(clips[2]);
}

// MARK: - Drawn before

// A page makes the same small drawings again and again: the digits of a clock, the marks of a list. What one looks like is
// written down here, with all that it comes from, and what was drawn is kept with it. What needs more than shapes and colors is not kept.
#define KEPT_DRAWINGS 64
#define KEPT_PIXELS (1 << 18)       // of one
#define KEPT_LONGEST (1 << 16)      // what is written about one
static struct { Buffer says; uint32_t sum, *pixels; int width, height; unsigned used; } drawnBefore[KEPT_DRAWINGS];
static unsigned drawnCount;

static void sayWord(Buffer *to, const char *word) { if (word) addToBuffer(to, word, strlen(word) + 1); else addToBuffer(to, "\1", 2); }

static int sayStyle(Buffer *to, const Style *style) { // 0: it needs something else of the page
    if (!style) { sayWord(to, NULL); return 1; }
    const Ink *ink = style->ink ? style->ink : &usualInk;
    if (style->cut || style->filter || style->mask.count || ink->fill.kind == PaintServer || ink->stroke.kind == PaintServer) return 0;
    const double numbers[] = { style->color, style->font.size, style->isHidden, style->display, style->opacity, ink->fill.kind, ink->fill.color, ink->stroke.kind, ink->stroke.color, ink->fillOpacity, ink->strokeOpacity,
        ink->width, ink->miter, ink->dashOffset, ink->dashCount, ink->isEvenOdd, ink->end, ink->join };
    addToBuffer(to, numbers, sizeof numbers);
    if (ink->dashCount) addToBuffer(to, ink->dashes, (size_t)ink->dashCount * sizeof *ink->dashes);
    sayWord(to, style->turn);
    return 1;
}

static int sayElement(Buffer *to, Document *document, const Node *node, int depth) {
    if (depth > 12 || to->length > KEPT_LONGEST || !isAmong(node->name, "svg g a symbol defs title desc path rect circle ellipse line polyline polygon use")) return 0;
    sayWord(to, node->name);
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) { sayWord(to, attribute->name); sayWord(to, attribute->value); }
    sayWord(to, NULL);
    if (!sayStyle(to, node->style)) return 0;
    if (strcmp(node->name, "use") == 0) {
        const char *reference = referenceOf(node);
        const Node *target = targetIn(document, reference);
        if ((reference && *reference != '#') || (target && !sayElement(to, document, target, depth + 1))) return 0;
    }
    for (const Node *child = node->first; child; child = child->next) if (child->kind == NodeElement && !sayElement(to, document, child, depth + 1)) return 0;
    sayWord(to, NULL);
    return 1;
}

uint64_t drawingSum(const Drawing *drawing) {
    static Buffer says;
    const double numbers[] = { drawing->width, drawing->height, drawing->ratio, sheetReadings };
    says.length = 0;
    addToBuffer(&says, numbers, sizeof numbers);
    if (drawing->document != drawing->host || !sayElement(&says, drawing->document, drawing->root, 0)) return 0;
    uint64_t sum = 0xCBF29CE484222325u;
    for (size_t index = 0; index < says.length; index++) sum = (sum ^ (uint8_t)says.bytes[index]) * 0x100000001B3u;
    return sum | 1;
}

static uint32_t *drawnAnew(const Drawing *drawing, int width, int height, double across, double down);

uint32_t *drawnPixels(const Drawing *drawing, int width, int height, double across, double down) {
    static Buffer says;
    size_t bytes = (size_t)width * (size_t)height * sizeof(uint32_t);
    const double numbers[] = { width, height, across, down, sheetReadings };
    int oldest = 0;
    says.length = 0;
    if (isNested || width < 1 || height < 1 || (double)width * height > KEPT_PIXELS || drawing->document != drawing->host) return drawnAnew(drawing, width, height, across, down);
    addToBuffer(&says, numbers, sizeof numbers);
    if (!sayElement(&says, drawing->document, drawing->root, 0)) return drawnAnew(drawing, width, height, across, down);
    uint32_t sum = 0;
    for (size_t index = 0; index < says.length; index++) sum = (sum ^ (uint8_t)says.bytes[index]) * 0x01000193u;
    for (int index = 0; index < KEPT_DRAWINGS; index++) {
        if (drawnBefore[index].used < drawnBefore[oldest].used) oldest = index;
        if (!drawnBefore[index].pixels || drawnBefore[index].sum != sum || drawnBefore[index].says.length != says.length || memcmp(drawnBefore[index].says.bytes, says.bytes, says.length) != 0) continue;
        uint32_t *copy = malloc(bytes);
        if (copy) memcpy(copy, drawnBefore[index].pixels, bytes);
        drawnBefore[index].used = ++drawnCount;
        return copy;
    }
    uint32_t *pixels = drawnAnew(drawing, width, height, across, down), *copy = pixels ? malloc(bytes) : NULL;
    if (!copy) return pixels;
    memcpy(copy, pixels, bytes);
    free(drawnBefore[oldest].pixels);
    drawnBefore[oldest].pixels = copy;
    drawnBefore[oldest].sum = sum;
    drawnBefore[oldest].used = ++drawnCount;
    drawnBefore[oldest].says.length = 0;
    addToBuffer(&drawnBefore[oldest].says, says.bytes, says.length);
    return pixels;
}

// MARK: - The whole of it

static uint32_t *drawnAnew(const Drawing *drawing, int width, int height, double across, double down) {
    Canvas canvas = { width, height, NULL, NULL };
    Pool pool = { 0 };
    Node *root = drawing->root;
    if (width < 1 || height < 1 || !root->style) return NULL;
    canvas.pixels = calloc((size_t)width * (size_t)height, sizeof *canvas.pixels);
    if (!canvas.pixels) return NULL;
    across /= root->style->zoom; down /= root->style->zoom;
    Scene scene = { .canvas = &canvas, .document = drawing->document, .host = drawing->host, .matrix = scaled(unmoved, width / across, height / down), .pool = &pool };
    dotCount = elementCount = 0;
    if (!isNested) work = 0;
    int isBorrowed = borrowSheets(drawing->document);       // in case something in it is seen in another place
    if (drawing->document != drawing->host && !attributeOf(root, "viewBox") && drawing->width > 0 && drawing->height > 0) { // a file without a view is as large as it says
        scene.matrix = scaled(scene.matrix, across / drawing->width, down / drawing->height);
        across = drawing->width;
        down = drawing->height;
    }
    scene.width = across;
    scene.height = down;
    drawRoom(&scene, root, root->style, 0, 0, across, down);
    if (isBorrowed) returnSheets();
    emptyPool(&pool);
    if (sides.count > 20000) { free(sides.list); sides.list = NULL; }
    sides.count = 0;
    return canvas.pixels;
}

// MARK: - Pictures that are drawings

int looksLikeDrawing(const char *bytes, size_t length) {
    size_t at = length >= 3 && memcmp(bytes, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0;
    while (at < length && isBlank(bytes[at])) at++;
    if (at >= length || bytes[at] != '<') return 0;
    for (; at + 4 < length && at < 65536; at++) if (memcmp(bytes + at, "<svg", 4) == 0 && (isBlank(bytes[at + 4]) || bytes[at + 4] == '>')) return 1;
    return 0;
}

void measureDrawing(Image *image) {
    Drawing *drawing = image->drawing;
    const Node *root = drawing->root;
    double width, height;
    int isFile = drawing->document != drawing->host;
    const char *across = isFile ? attributeOf(root, "width") : NULL, *down = isFile ? attributeOf(root, "height") : NULL;     // for one in the page they are its style
    drawing->width = across && !strchr(across, '%') ? lengthFrom(across, 0, 16, -1) : -1;
    drawing->height = down && !strchr(down, '%') ? lengthFrom(down, 0, 16, -1) : -1;
    if (drawing->width > 1e5) drawing->width = 1e5;
    if (drawing->height > 1e5) drawing->height = 1e5;
    viewMatrix(root, -1, -1, &width, &height);
    const char *how = attributeOf(root, "preserveAspectRatio");
    drawing->ratio = how && strstr(how, "none") ? 0 : width > 0 && height > 0 ? width / height : drawing->width > 0 && drawing->height > 0 ? drawing->width / drawing->height : 0;
    if (!(drawing->ratio > 1e-4 && drawing->ratio < 1e4)) drawing->ratio = 0;
    sizeOfImage(image, 1, &width, &height);
    image->bitmap.width = (int)(width + 0.5);
    image->bitmap.height = (int)(height + 0.5);
}

int openDrawing(Document *host, Image *image, const char *bytes, size_t length) {
    Document *document = readDrawingFile(bytes, length);
    Node *root = document->root;
    while (root && strcmp(root->name, "svg") != 0) root = nodeAfter(root, document->root);
    if (!root) { freeDocument(document); return 0; }
    styleDrawing(document);
    image->drawing = takeFromPool(&host->pool, sizeof *image->drawing);
    *image->drawing = (Drawing){ .document = document, .host = host, .root = root };
    measureDrawing(image);
    image->state = ImageHere;
    forgetDrawings(host, 1);
    return 1;
}

void forgetDrawings(Document *document, int hasNewPicture) {
    for (int isFile = 0; isFile <= hasNewPicture; isFile++) for (Image **place = isFile ? &document->images : &document->drawings, *image; (image = *place);) {
        if (image->drawing) {
            free(image->shown);
            image->shown = NULL;
            free(image->bitmap.pixels);
            image->bitmap.pixels = NULL;
        }
        // Scripts make new ones all the time, as the digits of a clock.
        if (!isFile && image->drawing && !isInDocument(document, image->drawing->root)) { image->isAway = 1; *place = image->next; } else place = &image->next;
    }
}

void sizeOfImage(const Image *image, double density, double *width, double *height) {
    const Drawing *drawing = image->drawing;
    if (!drawing) { *width = image->bitmap.width / density; *height = image->bitmap.height / density; return; }
    *width = drawing->width >= 0 ? drawing->width : drawing->ratio > 0 ? (drawing->height >= 0 ? drawing->height * drawing->ratio : fmin(300, 150 * drawing->ratio)) : 300;
    *height = drawing->height >= 0 ? drawing->height : drawing->ratio > 0 ? *width / drawing->ratio : 150;
}

// MARK: - Drawing by scripts

static Matrix matrixOf(const double *numbers) { return (Matrix){ numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5] }; }

static void readCanvasPath(const CanvasShape *from, Shape *shape) { // its places are in pixels already
    Dot here = { 0, 0 }, start = here;
    int isClosed = 1;
    for (int index = 0; index < from->count;) {
        const double *numbers = from->path + index;
        int kind = (int)numbers[0], count = kind == 2 ? 6 : kind == 3 ? 0 : 2;
        if (index + 1 + count > from->count) break;
        index += 1 + count;
        if (kind == 3) { closeRun(shape); here = start; isClosed = 1; continue; }
        Dot to = { numbers[count - 1], numbers[count] };
        if (kind == 0) { beginRun(shape, to.x, to.y); start = to; }
        else {
            if (isClosed) { beginRun(shape, here.x, here.y); start = here; }
            if (kind == 1) addDot(shape, to.x, to.y); else addCurve(shape, here, (Dot){ numbers[1], numbers[2] }, (Dot){ numbers[3], numbers[4] }, to);
        }
        here = to;
        isClosed = 0;
    }
}

static int canvasPainter(const CanvasPaint *paint, double alpha, Painter *painter) { // 0: nothing is seen
    Matrix matrix = matrixOf(paint->matrix);
    const double *numbers = paint->numbers;
    memset(painter, 0, sizeof *painter);
    painter->strength = (uint32_t)(fmax(0, fmin(1, alpha)) * 255 + 0.5);
    painter->color = paint->color;
    if (paint->kind == CanvasColor) return painter->strength && paint->color >> 24;
    if (paint->kind == CanvasPicture) {
        painter->kind = InkPicture;
        painter->color = paint->repeat | (paint->isPicked ? 8 : 0);
        painter->x = numbers[0]; painter->y = numbers[1]; painter->focusX = numbers[2]; painter->focusY = numbers[3];
        painter->tile = (Canvas){ paint->picture->columns, paint->picture->rows, paint->picture->pixels, NULL };
        return painter->tile.pixels && numbers[2] > numbers[0] && numbers[3] > numbers[1] && turnBack(&matrix, &painter->back);
    }
    if (!paint->stopCount) return 0;
    double from = 0, to = 1;        // where between 0 and 1 the first color and the last one are
    if (paint->kind == CanvasLine) {
        double dx = numbers[2] - numbers[0], dy = numbers[3] - numbers[1];
        painter->kind = InkAlong;
        matrix = joined(matrix, (Matrix){ dx, dy, -dy, dx, numbers[0], numbers[1] });
    } else { // the circles between the two are cuts through a cone, which begins at a point
        double first = numbers[2], last = numbers[5], x = numbers[0], y = numbers[1], endX = numbers[3], endY = numbers[4];
        int isInward = first > last;
        if (first == last) return 0;
        if (isInward) { double swap = first; first = last; last = swap; swap = x; x = endX; endX = swap; swap = y; y = endY; endY = swap; }
        double part = first / (last - first);
        painter->kind = InkRound;
        painter->x = endX; painter->y = endY; painter->reach = last;
        painter->focusX = x - (endX - x) * part; painter->focusY = y - (endY - y) * part;
        from = first / last;
        if (isInward) { to = from; from = 1; }
    }
    for (int index = 0; index < SHADES; index++) {
        double place = (index / (double)(SHADES - 1) - from) / (to - from), share = 0;
        int next = 0;
        while (next < paint->stopCount && paint->stops[next].place <= place) next++;
        uint32_t left = paint->stops[next ? next - 1 : 0].color, right = paint->stops[next < paint->stopCount ? next : next - 1].color, color = 0;
        if (next && next < paint->stopCount) share = (place - paint->stops[next - 1].place) / (paint->stops[next].place - paint->stops[next - 1].place);
        for (int shift = 0; shift < 32; shift += 8) color |= (uint32_t)((left >> shift & 255) + ((double)(right >> shift & 255) - (left >> shift & 255)) * share + 0.5) << shift;
        painter->shades[index] = asSeen(color);
    }
    return painter->strength && turnBack(&matrix, &painter->back);
}

static void addCanvasShape(Canvas *canvas, const CanvasShape *from) {
    Matrix matrix = matrixOf(from->matrix), back;
    Ink dashes = { 0 };
    Pen pen = { &matrix, 0, 10, EndFlat, JoinMiter, canvas->height, scaleOf(&matrix) };
    dotCount = 0;
    beginSides(canvas);
    if (from->pen) {
        pen.half = from->pen->width / 2; pen.miter = from->pen->miter; pen.end = (enum LineEnd)from->pen->end; pen.join = (enum LineJoin)from->pen->join;
        dashes.dashes = from->pen->dashes; dashes.dashCount = from->pen->dashCount; dashes.dashOffset = from->pen->dashOffset;
        if (!turnBack(&matrix, &back)) return;
    }
    if (from->text) {
        double x = from->x, scale = scaleOf(&matrix), size = from->font->size * scale;
        FontChoice font = *from->font;
        font.size = size < 8 ? 8 : size > 400 ? 400 : floor(size + 0.5);
        double less = from->font->size / font.size;
        for (const char *text = from->text, *last = text + strlen(text); text < last;) {
            LetterLines lines = { NULL, 0 };
            Letter one;
            double stroke = 0;
            nextLetter(&font, from->text, &text, last, &one);
            int count = linesOfLetter(&font, &one, &lines, &stroke);
            Matrix place = scaled(moved(matrix, x + one.shift * less * from->stretch, from->y), less * from->stretch, less);
            Pen line = pen;
            line.matrix = &place;
            line.scale = scaleOf(&place);
            line.half = from->pen ? pen.half / less : stroke / 2;
            if (!from->pen) { line.end = EndRound; line.join = JoinRound; }
            for (int index = 0; index < count; index++) {
                const LetterLine *side = &lines.list[index];
                Dot ends[2] = { { side->fromX, side->fromY }, { side->toX, side->toY } };
                if (from->pen || stroke > 0) { line.end = EndRound; strokeRun(&line, ends, 2, 0); } else addSide(placed(&place, ends[0]), placed(&place, ends[1]), canvas->height);
            }
            free(lines.list);
            x += one.advance * less * from->stretch;
        }
        return;
    }
    Shape shape = { .scale = 1 };
    readCanvasPath(from, &shape);
    for (int index = 0; index < shape.runCount; index++) {
        const Run *run = &shape.runs[index];
        Dot *dots = shape.dots + run->start;
        if (!run->count) continue;
        if (!from->pen) { addPolygon(dots, run->count, &unmoved, canvas->height, 0); continue; }
        for (int dot = 0; dot < run->count; dot++) dots[dot] = placed(&back, dots[dot]);
        if (dashes.dashCount) strokeDashes(&pen, &dashes, dots, run->count, run->isClosed); else strokeRun(&pen, dots, run->count, run->isClosed);
    }
    freeShape(&shape);
}

// How two colors, as strong as they are seen, become one, if the new one is not only put above the old.
static uint32_t composed(const char *how, uint32_t under, uint32_t own) {
    uint32_t alpha = own >> 24, below = under >> 24, result = 0;
    static const struct { const char *name; int own, under; } ways[] = { { "source-in", 2, 0 }, { "source-out", 3, 0 }, { "source-atop", 2, 5 }, { "destination-over", 3, 1 }, { "destination-in", 0, 4 }, { "destination-out", 0, 5 }, { "destination-atop", 3, 4 }, { "xor", 3, 5 }, { "lighter", 1, 1 }, { "copy", 1, 0 } };
    const uint32_t shares[] = { 0, 255, below, 255 - below, alpha, 255 - alpha };
    for (size_t index = 0; index < sizeof ways / sizeof ways[0]; index++) if (strcmp(ways[index].name, how) == 0) {
        for (int shift = 0; shift < 32; shift += 8) { uint32_t value = ((own >> shift & 255) * shares[ways[index].own] + (under >> shift & 255) * shares[ways[index].under] + 127) / 255; result |= (value > 255 ? 255 : value) << shift; }
        return result;
    }
    for (int shift = 0; shift < 24; shift += 8) { // these mix the colors where both are
        double s = own >> shift & 255, d = under >> shift & 255, a = alpha, b = below, both = 0;
        if (strcmp(how, "multiply") == 0) both = s * d;
        else if (strcmp(how, "screen") == 0) both = s * b + d * a - s * d;
        else if (strcmp(how, "darken") == 0) both = fmin(s * b, d * a);
        else if (strcmp(how, "lighten") == 0) both = fmax(s * b, d * a);
        else if (strcmp(how, "difference") == 0) both = fabs(s * b - d * a);
        else if (strcmp(how, "exclusion") == 0) both = s * b + d * a - 2 * s * d;
        else if (strcmp(how, "overlay") == 0) both = 2 * d <= b ? 2 * s * d : a * b - 2 * (b - d) * (a - s);
        else if (strcmp(how, "hard-light") == 0) both = 2 * s <= a ? 2 * s * d : a * b - 2 * (b - d) * (a - s);
        else both = s * b;
        double value = (both + s * (255 - b) + d * (255 - a)) / 255;
        result |= (uint32_t)(fmax(0, fmin(255, value)) + 0.5) << shift;
    }
    return result | (alpha + below - (alpha * below + 127) / 255) << 24;
}

void drawOnCanvas(const Bitmap *bitmap, const CanvasShape *shape, const CanvasPaint *paint, double alpha, const char *how, const uint8_t *clip) {
    static Painter painter;
    size_t count = (size_t)bitmap->width * (size_t)bitmap->height;
    Canvas canvas = { bitmap->width, bitmap->height, bitmap->pixels, clip }, layer = canvas;
    int isOver = !how || strcmp(how, "source-over") == 0;
    if (!count || !bitmap->pixels) return;
    if (!canvasPainter(paint, alpha, &painter)) { if (isOver) return; painter.kind = InkPlain; painter.color = 0; painter.strength = 0; }
    int straight[4];
    if (!clip && painter.strength == 255 && isRectangle(shape, straight, canvas.width, canvas.height)) {
        if (isOver && (painter.kind == InkPlain || isStraight(&painter))) {
            uint32_t plain = asSeen(painter.color);
            for (int row = straight[1]; row < straight[3]; row++) if (straight[0] < straight[2]) fillWhole(canvas.pixels + (size_t)row * (size_t)canvas.width, &painter, plain, straight[0], straight[2], row);
            return;
        }
        if (!isOver && strcmp(how, "destination-out") == 0 && painter.kind == InkPlain && painter.color >> 24 == 255) { // clearRect
            for (int row = straight[1]; row < straight[3]; row++) if (straight[0] < straight[2]) memset(canvas.pixels + (size_t)row * (size_t)canvas.width + straight[0], 0, (size_t)(straight[2] - straight[0]) * 4);
            return;
        }
    }
    if (!isOver) { layer.clip = NULL; layer.pixels = calloc(count, sizeof *layer.pixels); if (!layer.pixels) return; }
    work = 0;
    addCanvasShape(&layer, shape);
    fillSides(&layer, &painter, !shape->pen && shape->isEvenOdd);
    if (isOver) return;
    int isOut = strcmp(how, "destination-out") == 0;     // as clearRect does: the same as `composed`, without looking its name up for each
    for (size_t index = 0; index < count; index++) {
        uint32_t strength = clip ? clip[index] : 255, under = bitmap->pixels[index];
        if (!strength) continue;
        uint32_t gone = layer.pixels[index] >> 24, made = isOut ? gone == 255 ? 0 : weakenedBy(under, 255 - gone) : composed(how, under, layer.pixels[index]);
        bitmap->pixels[index] = strength == 255 ? made : weakenedBy(made, strength) + weakenedBy(under, 255 - strength);
    }
    free(layer.pixels);
}

uint8_t *clipOnCanvas(const Bitmap *bitmap, const CanvasShape *shape, const uint8_t *clip) {
    size_t count = (size_t)bitmap->width * (size_t)bitmap->height;
    Canvas layer = { bitmap->width, bitmap->height, calloc(count + 1, sizeof(uint32_t)), clip };
    uint8_t *made = malloc(count + 1);
    static Painter painter;
    memset(&painter, 0, sizeof painter);
    painter.color = 0xFFFFFFFF; painter.strength = 255;
    if (layer.pixels && made) {
        work = 0;
        addCanvasShape(&layer, shape);
        fillSides(&layer, &painter, shape->isEvenOdd);
        for (size_t index = 0; index < count; index++) made[index] = (uint8_t)(layer.pixels[index] >> 24);
    }
    free(layer.pixels);
    return made;
}
