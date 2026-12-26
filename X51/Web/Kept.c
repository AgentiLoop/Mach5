// What is drawn of elements that are on their way, so that only where it is seen has to be found for
// every picture: as if it were straight and all of it were seen, premultiplied, alpha in the highest byte.
#include <math.h>
#include <stdlib.h>
#include "Paint.h"
#if defined(__clang__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#include <arm_neon.h>
#endif

#define SLOTS 256
#define KEPT_PIXELS 12000000.0      // of all together
#define KEPT_LONG 30                // pictures after which something else may have its room
#define LOST_LIMIT 3                // so often made in vain: it changes all the time
#define LOST_PAUSE 60               // times it is then drawn without

static Kept *slots[SLOTS];
static double pixelCount;
static unsigned pictureCount;

static Kept **placeFor(const Node *node) {
    Kept **place = &slots[((uintptr_t)node >> 4) * 2654435761u >> 8 & (SLOTS - 1)];
    while (*place && (*place)->node != node) place = &(*place)->next;
    return place;
}

static void dropPixels(Kept *kept) {
    if (!kept->picture.pixels) return;
    pixelCount -= (double)(kept->area.right - kept->area.left) * (kept->area.bottom - kept->area.top);
    freePart(&kept->picture, kept->area);
    kept->picture.pixels = NULL;
    forgetCardPicture(&kept->card);
}

void forgetKept(void) {
    for (int slot = 0; slot < SLOTS; slot++) for (Kept *kept = slots[slot], *next; kept; kept = next) { next = kept->next; dropPixels(kept); free(kept); slots[slot] = NULL; }
}

void forgetKeptAround(const Node *node, int isItself) {
    for (const Node *around = isItself ? node : node->parent; around; around = around->parent) {
        Kept *kept = *placeFor(around);
        if (!kept || !kept->picture.pixels) continue;
        kept->lost = kept->uses < 2 ? kept->lost + 1 : 0;
        kept->waited = 0;
        dropPixels(kept);
    }
}

void beginKeeping(void) { pictureCount++; }

Kept *keptOf(const Node *node) {
    Kept **place = placeFor(node), *kept = *place;
    if (!kept) {
        kept = calloc(1, sizeof *kept);
        if (!kept) return NULL;
        kept->node = node;
        *place = kept;
    }
    if (kept->lost >= LOST_LIMIT) { if (++kept->waited < LOST_PAUSE) return NULL; kept->lost--; kept->waited = 0; }
    kept->lastUse = pictureCount;
    return kept;
}

int makeRoomToKeep(Kept *kept, Area area) {
    double pixels = (double)(area.right - area.left) * (area.bottom - area.top);
    dropPixels(kept);
    for (int slot = 0; slot < SLOTS && pixelCount + pixels > KEPT_PIXELS; slot++) for (Kept *one = slots[slot]; one; one = one->next) if (pictureCount - one->lastUse > KEPT_LONG) dropPixels(one);
    return pixelCount + pixels <= KEPT_PIXELS;
}

// The part that has anything in it, and two pixels around that. Texts and shadows have room left for the most they could be.
static Area inkOf(const Picture *picture, Area area) {
    Area ink = { area.right, area.bottom, area.left, area.top };
    for (int row = area.top; row < area.bottom; row++) {
        const uint32_t *line = rowAt(picture, row);
        int first = area.left, end = area.right;
        while (first < end && !line[first]) first++;
        if (first == end) continue;
        while (!line[end - 1]) end--;
        if (first < ink.left) ink.left = first;
        if (end > ink.right) ink.right = end;
        if (ink.top == area.bottom) ink.top = row;
        ink.bottom = row + 1;
    }
    if (ink.left >= ink.right) ink = (Area){ area.left, area.top, area.left + 1, area.top + 1 };
    return (Area){ ink.left - 2 > area.left ? ink.left - 2 : area.left, ink.top - 2 > area.top ? ink.top - 2 : area.top, ink.right + 2 < area.right ? ink.right + 2 : area.right, ink.bottom + 2 < area.bottom ? ink.bottom + 2 : area.bottom };
}

const Kept *keptNow(const Node *node) { const Kept *kept = *placeFor(node); return kept && kept->picture.pixels ? kept : NULL; }

void keep(Kept *kept, Picture picture, Area area, int isAll) {
    kept->drawn = area;
    kept->isAll = isAll;
    Area ink = inkOf(&picture, area);
    Picture own = partOf(&picture, ink);
    if (own.pixels) { copyArea(&own, &picture, ink); freePart(&picture, area); picture = own; area = ink; }
    kept->picture = picture;
    kept->area = area;
    kept->uses = 0;
    pixelCount += (double)(area.right - area.left) * (area.bottom - area.top);
}

// MARK: - Showing it

#define PAIR 0x00FF00FFu            // every second part of a color

static inline uint32_t less(uint32_t color, uint32_t strength) { // 0 to 255
    uint32_t low = (color & PAIR) * strength + 0x00800080, high = (color >> 8 & PAIR) * strength + 0x00800080;
    return ((low + (low >> 8 & PAIR)) >> 8 & PAIR) | ((high + (high >> 8 & PAIR)) & ~PAIR);
}

static inline void put(uint32_t *to, uint32_t color, uint32_t strength) {
    if (!color) return;
    if (strength < 255) color = less(color, strength);
    uint32_t alpha = color >> 24;
    if (alpha == 255) { *to = inMemory(color); return; }
    uint32_t under = less(inMemory(*to) & 0xFFFFFF, 255 - alpha), low = (color & PAIR) + (under & PAIR), middle = (color >> 8 & 255) + (under >> 8 & 255);
    // Rounding may give one too much.
    if (low & 0x100) low = (low & ~0x1FFu) | 255;
    if (low & 0x1000000) low = (low & 0xFFFF) | 0xFF0000;
    *to = inMemory(0xFF000000 | (low & PAIR) | (middle > 255 ? 255 : middle) << 8);
}

__attribute__((unused)) static inline uint32_t between(uint32_t one, uint32_t other, uint32_t share) { // 0 to 255 of 256
    uint32_t low = (one & PAIR) * (256 - share) + (other & PAIR) * share + 0x00800080, high = (one >> 8 & PAIR) * (256 - share) + (other >> 8 & PAIR) * share + 0x00800080;
    return (low >> 8 & PAIR) | (high & ~PAIR);
}

// A color between four, which are two beside each other in each of two rows.
static inline void putBetween(uint32_t *to, const uint32_t *one, const uint32_t *other, uint32_t across, uint32_t below, uint32_t strength) {
#if defined(__clang__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint8x8_t upper = vld1_u8((const uint8_t *)one), lower = vld1_u8((const uint8_t *)other);
    uint8x8_t pair = vrshrn_n_u16(vaddq_u16(vshll_n_u8(upper, 8), vmulq_n_u16(vsubl_u8(lower, upper), (uint16_t)below)), 8), next = vext_u8(pair, pair, 4);
    uint8x8_t color = vrshrn_n_u16(vaddq_u16(vshll_n_u8(pair, 8), vmulq_n_u16(vsubl_u8(next, pair), (uint16_t)across)), 8);
    if (strength < 255) { uint16x8_t part = vmull_u8(color, vdup_n_u8((uint8_t)strength)); color = vraddhn_u16(part, vrshrq_n_u16(part, 8)); }
    uint32_t alpha = vget_lane_u8(color, 3);
    if (alpha < 255) {
        uint16x8_t under = vmull_u8(vrev32_u8(vreinterpret_u8_u32(vdup_n_u32(*to))), vdup_n_u8((uint8_t)(255 - alpha)));
        color = vqadd_u8(color, vraddhn_u16(under, vrshrq_n_u16(under, 8)));
    }
    *to = vget_lane_u32(vreinterpret_u32_u8(vrev32_u8(color)), 0) | 0xFF;
#else
    put(to, between(between(one[0], one[1], across), between(other[0], other[1], across), below), strength);
#endif
}

// Pixels beside each other.
void putRow(uint32_t *to, const uint32_t *from, int count, uint32_t strength) {
    int place = 0;
#if defined(__clang__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    const uint8x16_t alphas = vreinterpretq_u8_u32(vdupq_n_u32(0x03030303));
    const uint8x16_t fours = vreinterpretq_u8_u32((uint32x4_t){ 0, 0x04040404, 0x08080808, 0x0C0C0C0C }), who = vaddq_u8(alphas, fours);
    for (; place + 4 <= count; place += 4) {
        uint32x4_t colors = vld1q_u32(from + place);
        if (!vmaxvq_u32(colors)) continue;
        uint8x16_t color = vreinterpretq_u8_u32(colors);
        if (strength < 255) {
            uint16x8_t low = vmull_u8(vget_low_u8(color), vdup_n_u8((uint8_t)strength)), high = vmull_u8(vget_high_u8(color), vdup_n_u8((uint8_t)strength));
            color = vcombine_u8(vraddhn_u16(low, vrshrq_n_u16(low, 8)), vraddhn_u16(high, vrshrq_n_u16(high, 8)));
        }
        uint8x16_t kept = vmvnq_u8(vqtbl1q_u8(color, who)), under = vrev32q_u8(vreinterpretq_u8_u32(vld1q_u32(to + place)));
        uint16x8_t low = vmull_u8(vget_low_u8(under), vget_low_u8(kept)), high = vmull_u8(vget_high_u8(under), vget_high_u8(kept));
        color = vqaddq_u8(color, vcombine_u8(vraddhn_u16(low, vrshrq_n_u16(low, 8)), vraddhn_u16(high, vrshrq_n_u16(high, 8))));
        vst1q_u32(to + place, vorrq_u32(vreinterpretq_u32_u8(vrev32q_u8(color)), vdupq_n_u32(0xFF)));
    }
#endif
    for (; place < count; place++) put(&to[place], from[place], strength);
}

// Which of the places from *first to *end, a step apart, are from 0 to under `most`.
static void limitTo(double start, double step, double most, int *first, int *end) {
    if (fabs(step) < 1e-9) { if (start < 0 || start >= most) *end = *first; return; }
    double one = -start / step, other = (most - start) / step, least = fmin(one, other), last = fmax(one, other);
    if (least > *first) *first = least > *end ? *end : (int)ceil(least);
    if (last < *end) *end = last < *first ? *first : (int)ceil(last);
}

// Where a row goes through a rectangle that is seen as `look` says; from there back it is straight, so that is one piece.
static void crossing(const Flat *look, double y, double left, double top, double right, double bottom, double *first, double *end) {
    const double *v = look->v;
    double across = v[1] * y + v[2], down = v[4] * y + v[5], far = v[7] * y + v[8];
    // Each of these is to be more than nothing: how much more in every place, and at the first.
    double limits[5][2] = { { v[6], far - 1e-9 }, { v[0] - left * v[6], across - left * far }, { right * v[6] - v[0], right * far - across }, { v[3] - top * v[6], down - top * far }, { bottom * v[6] - v[3], bottom * far - down } };
    if (left >= right || top >= bottom) { *end = *first; return; }
    for (int limit = 0; limit < 5; limit++) {
        double more = limits[limit][0], start = limits[limit][1];
        if (fabs(more) < 1e-12) { if (start < 0) *end = *first; continue; }
        if (more > 0) *first = fmax(*first, -start / more); else *end = fmin(*end, -start / more);
    }
    if (*end < *first) *end = *first;
}

typedef struct { const Picture *picture; const Shape *shape; const Flat *look; const double *v; const uint32_t *pixels; size_t rowLength; Area from; Area area; int step; int wide; int high; uint32_t strength; double across; double down; double part; } ShadowShowing;
static void showShadowRows(void *context, int from_, int until_) {
    const ShadowShowing *all = context;
    const Picture *picture = all->picture;
    const Shape *shape = all->shape;
    const Flat *look = all->look;
    const double *v = all->v;
    const uint32_t *pixels = all->pixels;
    const size_t rowLength = all->rowLength;
    const Area from = all->from;
    const Area area = all->area;
    const int step = all->step;
    const int wide = all->wide;
    const int high = all->high;
    const uint32_t strength = all->strength;
    const double across = all->across;
    const double down = all->down;
    const double part = all->part;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5, first = area.left, end = area.right, near = first, nearEnd = end, whole = first, wholeEnd = end, other = first, otherEnd = end;
        crossing(look, y, (from.left + 0.5) * step, (from.top + 0.5) * step, (from.right - 0.51) * step, (from.bottom - 0.51) * step, &first, &end);
        crossing(look, y, shape->left - 1, shape->top - 1, shape->right + 1, shape->bottom + 1, &near, &nearEnd);
        // All of a pixel is in the shape in one of these, and so it is between them.
        crossing(look, y, shape->left + across + 1, shape->top + 1, shape->right - across - 1, shape->bottom - 1, &whole, &wholeEnd);
        crossing(look, y, shape->left + 1, shape->top + down + 1, shape->right - 1, shape->bottom - down - 1, &other, &otherEnd);
        if (wholeEnd <= whole) { whole = other; wholeEnd = otherEnd; } else if (otherEnd > other) { whole = fmin(whole, other); wholeEnd = fmax(wholeEnd, otherEnd); }
        int skip = (int)ceil(whole), skipEnd = (int)floor(wholeEnd) - 1, last = (int)floor(end), isLevel = v[6] == 0;
        double level = 1 / (v[7] * y + v[8]);
        for (int place = (int)ceil(first); place < last; place++) {
            if (place == skip && skipEnd > skip) { place = skipEnd - 1; continue; }
            double x = place + 0.5, w = v[6] * x + v[7] * y + v[8];
            if (!(w > 1e-9)) continue;
            double back = isLevel ? level : 1 / w, inX = (v[0] * x + v[1] * y + v[2]) * back, inY = (v[3] * x + v[4] * y + v[5]) * back, atX = inX * part - 0.5 - from.left, atY = inY * part - 0.5 - from.top;
            if (!(atX >= 0) || !(atY >= 0) || atX >= wide - 1 || atY >= high - 1) continue;
            uint32_t seen = strength;
            if (x > near && x < nearEnd) { seen = (uint32_t)(strength * (1 - coverOf(shape, inX, inY)) + 0.5); if (!seen) continue; }
            int column = (int)atX, line = (int)atY;
            const uint32_t *one = pixels + (size_t)line * rowLength + column, *below = one + rowLength;
            if (one[0] | one[1] | below[0] | below[1]) putBetween(&to[place], one, below, (uint32_t)((atX - column) * 256), (uint32_t)((atY - line) * 256), seen);
        }
    }
}

void showShadow(const Picture *shadow, Area from, int step, const Shape *shape, const Flat *look, Area area, uint32_t strength, const Picture *picture) {
    const double *v = look->v;
    int wide = from.right - from.left, high = from.bottom - from.top;
    size_t rowLength = (size_t)wide;
    const uint32_t *pixels = rowAt(shadow, from.top) + from.left;
    double across = 0, down = 0, part = 1.0 / step;
    for (int corner = 0; corner < 4; corner++) { across = fmax(across, shape->across[corner]); down = fmax(down, shape->down[corner]); }
    doRows(showShadowRows, &(ShadowShowing){ picture, shape, look, v, pixels, rowLength, from, area, step, wide, high, strength, across, down, part }, area.top, area.bottom, (area.right - area.left) * 8);
}

int isStraight(const Flat *look) {
    const double *v = look->v;
    return v[6] == 0 && v[7] == 0 && fabs(v[0] / v[8] - 1) < 1e-7 && fabs(v[4] / v[8] - 1) < 1e-7 && fabs(v[1] / v[8]) < 1e-7 && fabs(v[3] / v[8]) < 1e-7;
}

typedef struct { const Picture *picture; const uint32_t *pixels; size_t rowLength; Area area; int left; int top; uint32_t strength; } StraightShowing;
static void showStraightRows(void *context, int from_, int until_) {
    const StraightShowing *all = context;
    const Picture *picture = all->picture;
    const uint32_t *pixels = all->pixels;
    const size_t rowLength = all->rowLength;
    const Area area = all->area;
    const int left = all->left;
    const int top = all->top;
    const uint32_t strength = all->strength;
    for (int row = from_; row < until_; row++) {
        const uint32_t *line = pixels + (size_t)(row + top) * rowLength;
        uint32_t *to = rowAt(picture, row);
        if (area.left < area.right) putRow(to + area.left, line + area.left + left, area.right - area.left, strength);
    }
}

typedef struct { const Picture *picture; const double *v; const uint32_t *pixels; size_t rowLength; Area from; Area area; int wide; int high; uint32_t strength; } KeptShowing;
static void showKeptRows(void *context, int from_, int until_) {
    const KeptShowing *all = context;
    const Picture *picture = all->picture;
    const double *v = all->v;
    const uint32_t *pixels = all->pixels;
    const size_t rowLength = all->rowLength;
    const Area from = all->from;
    const Area area = all->area;
    const int wide = all->wide;
    const int high = all->high;
    const uint32_t strength = all->strength;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5;
        if (v[6] == 0) { // all of the row is as far away, as in whatever is not turned to a side
            double far = v[7] * y + v[8];
            if (!(far > 1e-9)) continue;
            double stepX = v[0] / far, stepY = v[3] / far, startX = (v[0] * 0.5 + v[1] * y + v[2]) / far - 0.5 - from.left, startY = (v[3] * 0.5 + v[4] * y + v[5]) / far - 0.5 - from.top;
            int first = area.left, end = area.right;
            limitTo(startX, stepX, wide - 1.001, &first, &end);
            limitTo(startY, stepY, high - 1.001, &first, &end);
            if (first >= end) continue;
            // In parts of 65536 from here on; so far apart are the steps' mistakes that none is seen.
            int64_t atX = (int64_t)((startX + stepX * first) * 4294967296.0), atY = (int64_t)((startY + stepY * first) * 4294967296.0), moveX = (int64_t)(stepX * 4294967296.0), moveY = (int64_t)(stepY * 4294967296.0);
            for (int place = first; place < end; place++, atX += moveX, atY += moveY) {
                int column = (int)(atX >> 32), line = (int)(atY >> 32);
                if ((unsigned)column >= (unsigned)(wide - 1) || (unsigned)line >= (unsigned)(high - 1)) continue;
                const uint32_t *one = pixels + (size_t)line * rowLength + column, *other = one + rowLength;
                if (!(one[0] | one[1] | other[0] | other[1])) continue;
                uint32_t across = (uint32_t)(atX >> 24) & 255, below = (uint32_t)(atY >> 24) & 255;
                putBetween(&to[place], one, other, across, below, strength);
            }
            continue;
        }
        for (int place = area.left; place < area.right; place++) {
            double x = place + 0.5, w = v[6] * x + v[7] * y + v[8];
            if (!(w > 1e-9)) continue;
            double atX = (v[0] * x + v[1] * y + v[2]) / w - 0.5 - from.left, atY = (v[3] * x + v[4] * y + v[5]) / w - 0.5 - from.top;
            if (!(atX >= 0) || !(atY >= 0) || atX >= wide - 1 || atY >= high - 1) continue;
            int column = (int)atX, line = (int)atY;
            const uint32_t *one = pixels + (size_t)line * rowLength + column, *other = one + rowLength;
            if (!(one[0] | one[1] | other[0] | other[1])) continue;
            uint32_t across = (uint32_t)((atX - column) * 256), below = (uint32_t)((atY - line) * 256);
            putBetween(&to[place], one, other, across, below, strength);
        }
    }
}

void showKept(const Kept *kept, const Flat *look, int right, int down, Area area, uint32_t strength, const Picture *picture) {
    const Area from = { kept->area.left + right, kept->area.top + down, kept->area.right + right, kept->area.bottom + down };
    const double *v = look->v;
    int wide = from.right - from.left, high = from.bottom - from.top;
    size_t rowLength = (size_t)wide;
    const uint32_t *pixels = rowAt(&kept->picture, kept->area.top) + kept->area.left;
    if (isStraight(look)) { // only moved: as sharp as it is
        int left = (int)floor(v[2] / v[8] + 0.5) - from.left, top = (int)floor(v[5] / v[8] + 0.5) - from.top;
        if (area.left < -left) area.left = -left;
        if (area.top < -top) area.top = -top;
        if (area.right > wide - left) area.right = wide - left;
        if (area.bottom > high - top) area.bottom = high - top;
        doRows(showStraightRows, &(StraightShowing){ picture, pixels, rowLength, area, left, top, strength }, area.top, area.bottom, area.right - area.left);
        return;
    }
    doRows(showKeptRows, &(KeptShowing){ picture, v, pixels, rowLength, from, area, wide, high, strength }, area.top, area.bottom, (area.right - area.left) * 6);
}
