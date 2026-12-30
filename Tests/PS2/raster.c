#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "raster.h"

#define BITS(value, first, count) ((uint32_t)((value) >> (first)) & (uint32_t)((1ull << (count)) - 1))
typedef struct { double z, color[4], s, t, q, fog; } Values;

static int wrapped(int at, uint32_t how, uint32_t least, uint32_t most, int size) {
    switch (how) {
    case 0: return at & (size - 1);
    case 1: return at < 0 ? 0 : at >= size ? size - 1 : at;
    case 2: return at < (int)least ? (int)least : at > (int)most ? (int)most : at;
    }
    return (int)(((uint32_t)at & least) | most);
}
static uint32_t colors[1024 * 1024];
static void readTexture(const Gs *gs, const GsContext *now) {
    static uint64_t tex0, alpha;
    static uint32_t version, seen;
    uint32_t across = 1u << (BITS(now->tex0, 26, 4) > 10 ? 10 : BITS(now->tex0, 26, 4)), down = 1u << (BITS(now->tex0, 30, 4) > 10 ? 10 : BITS(now->tex0, 30, 4)), sum = 1;
    for (int page = 0; page < (int)GS_PAGES; page++) sum = sum * 31 + gs->versions[page];
    if (tex0 == now->tex0 && alpha == gs->textureAlpha && version == gs->tableVersion && seen == sum) return;
    tex0 = now->tex0; alpha = gs->textureAlpha; version = gs->tableVersion; seen = sum;
    gsTexture(gs, tex0, across, down, colors);
}
static uint32_t texel(const GsContext *now, int x, int y) {
    uint32_t across = 1u << (BITS(now->tex0, 26, 4) > 10 ? 10 : BITS(now->tex0, 26, 4)), down = 1u << (BITS(now->tex0, 30, 4) > 10 ? 10 : BITS(now->tex0, 30, 4));
    x = wrapped(x, BITS(now->clamp, 0, 2), BITS(now->clamp, 4, 10), BITS(now->clamp, 14, 10), (int)across);
    y = wrapped(y, BITS(now->clamp, 2, 2), BITS(now->clamp, 24, 10), BITS(now->clamp, 34, 10), (int)down);
    return colors[(uint32_t)(y & (int)(down - 1)) * across + (uint32_t)(x & (int)(across - 1))];
}
static void pixel(Gs *gs, int x, int y, const Values *at) {
    const GsContext *now = gsNow(gs);
    uint64_t mode = gsMode(gs), test = now->test;
    int color[4];
    for (int n = 0; n < 4; n++) { color[n] = (int)at->color[n]; if (color[n] < 0) color[n] = 0; if (color[n] > 255) color[n] = 255; }
    if (mode >> 4 & 1) {
        double u, v;
        if (mode >> 8 & 1) { u = at->s; v = at->t; } else { double q = at->q != 0 ? at->q : 1; u = at->s / q * (1 << BITS(now->tex0, 26, 4)); v = at->t / q * (1 << BITS(now->tex0, 30, 4)); }
        if (!(fabs(u) < 1e7)) u = 0;
        if (!(fabs(v) < 1e7)) v = 0;
        double t[4];
        if (now->tex1 >> 5 & 1) {
            u -= 0.5; v -= 0.5;
            int left = (int)floor(u), top = (int)floor(v);
            double across = u - left, down = v - top;
            uint32_t four[4] = { texel(now, left, top), texel(now, left + 1, top), texel(now, left, top + 1), texel(now, left + 1, top + 1) };
            for (int n = 0; n < 4; n++) t[n] = ((four[0] >> n * 8 & 255) * (1 - across) + (four[1] >> n * 8 & 255) * across) * (1 - down) + ((four[2] >> n * 8 & 255) * (1 - across) + (four[3] >> n * 8 & 255) * across) * down;
        } else { uint32_t one = texel(now, (int)floor(u), (int)floor(v)); for (int n = 0; n < 4; n++) t[n] = one >> n * 8 & 255; }
        uint32_t how = BITS(now->tex0, 35, 2), hasAlpha = now->tex0 >> 34 & 1;
        for (int n = 0; n < 3; n++) color[n] = how == 1 ? (int)t[n] : (int)(t[n] * color[n]) / 128 + (how >= 2 ? color[3] : 0);
        if (hasAlpha) color[3] = how == 0 ? (int)(t[3] * color[3]) / 128 : how == 2 ? (int)t[3] + color[3] : (int)t[3];
        for (int n = 0; n < 4; n++) if (color[n] > 255) color[n] = 255;
    }
    if (mode >> 5 & 1) for (int n = 0; n < 3; n++) color[n] = (int)((color[n] * at->fog + (double)BITS(gs->fogColor, n * 8, 8) * (255 - at->fog)) / 255);
    int keepsColor = 0, keepsDepth = (int)(now->depth >> 32 & 1), keepsAlpha = 0;
    if (test & 1) {
        int limit = (int)BITS(test, 4, 8), a = color[3], isGood = 1;
        switch (BITS(test, 1, 3)) { case 0: isGood = 0; break; case 2: isGood = a < limit; break; case 3: isGood = a <= limit; break; case 4: isGood = a == limit; break; case 5: isGood = a >= limit; break; case 6: isGood = a > limit; break; case 7: isGood = a != limit; break; }
        if (!isGood) switch (BITS(test, 12, 2)) { case 0: return; case 1: keepsDepth = 1; break; case 2: keepsColor = 1; break; case 3: keepsDepth = keepsAlpha = 1; break; }
    }
    uint32_t base = BITS(now->frame, 0, 9) * 32, width = BITS(now->frame, 16, 6), format = BITS(now->frame, 24, 6), mask = (uint32_t)(now->frame >> 32), depthBase = BITS(now->depth, 0, 9) * 32, depthFormat = 0x30 | BITS(now->depth, 24, 4);
    uint32_t old = gsPixel(gs, base, width, format, (uint32_t)x, (uint32_t)y), before = gsColor(format, old, 0x8000000000ull | 0x80 * (format == Ct24));
    if (test >> 14 & 1 && format != Ct24 && (before >> 31) != (test >> 15 & 1)) return;
    if (test >> 16 & 1) {
        uint32_t how = BITS(test, 17, 2), limit = depthFormat == Z32 ? 0xFFFFFFFF : depthFormat == Z24 ? 0xFFFFFF : 0xFFFF, z = at->z > limit ? limit : at->z < 0 ? 0 : (uint32_t)at->z;
        if (how == 0) return;
        uint32_t there = how == 1 && keepsDepth ? 0 : gsPixel(gs, depthBase, width, depthFormat, (uint32_t)x, (uint32_t)y);
        if ((how == 2 && z < there) || (how == 3 && z <= there)) return;
        if (!keepsDepth) gsSetPixel(gs, depthBase, width, depthFormat, (uint32_t)x, (uint32_t)y, z);
    }
    if (keepsColor) return;
    if (mode >> 6 & 1 && !(gs->checksAlpha & 1 && color[3] < 128)) {
        uint32_t a = BITS(now->alpha, 0, 2), b = BITS(now->alpha, 2, 2), c = BITS(now->alpha, 4, 2), d = BITS(now->alpha, 6, 2);
        int factor = c == 0 ? color[3] : c == 1 ? (int)(before >> 24) : (int)BITS(now->alpha, 32, 8);
        for (int n = 0; n < 3; n++) {
            int source = color[n], there = before >> n * 8 & 255, value = (((a == 0 ? source : a == 1 ? there : 0) - (b == 0 ? source : b == 1 ? there : 0)) * factor >> 7) + (d == 0 ? source : d == 1 ? there : 0);
            color[n] = gs->clamps & 1 ? value < 0 ? 0 : value > 255 ? 255 : value : value & 255;
        }
    }
    if (now->fixes & 1) color[3] |= 128;
    uint32_t made = gsUncolor(format, (uint32_t)color[0] | (uint32_t)color[1] << 8 | (uint32_t)color[2] << 16 | (uint32_t)color[3] << 24), kept = gsUncolor(format, mask);
    if (keepsAlpha) kept |= format == Ct32 ? 0xFF000000u : format == Ct24 ? 0 : 0x8000;
    gsSetPixel(gs, base, width, format, (uint32_t)x, (uint32_t)y, (made & ~kept) | (old & kept));
}
static void valuesOf(const Gs *gs, const GsVertex *from, const GsVertex *last, Values *to) {
    int isSmooth = gsMode(gs) >> 3 & 1, isPlace = gsMode(gs) >> 8 & 1;
    to->z = from->z; to->fog = from->fog; to->s = isPlace ? from->u : from->s; to->t = isPlace ? from->v : from->t; to->q = from->q;
    for (int n = 0; n < 4; n++) to->color[n] = (isSmooth ? from : last)->color[n];
}
static void draw(Gs *gs, void *context, int corners, const GsVertex *v, int isRectangle) {
    const GsContext *now = gsNow(gs);
    int left = (int)BITS(now->scissor, 0, 11), right = (int)BITS(now->scissor, 16, 11), top = (int)BITS(now->scissor, 32, 11), bottom = (int)BITS(now->scissor, 48, 11);
    Values one[3], at;
    if (getenv("RT") && gs->drawn > (uint32_t)atoi(getenv("RT"))) printf("D n%d r%d prim %llx tex0 %llx clamp %llx alpha %llx test %llx frame %llx z %llx  (%.1f %.1f %u uv %.1f %.1f st %f %f %f c%02x%02x%02x%02x) (%.1f %.1f uv %.1f %.1f)\n", corners, isRectangle, gsMode(gs), now->tex0, now->clamp, now->alpha, now->test, now->frame, now->depth, v[0].x, v[0].y, v[0].z, v[0].u, v[0].v, v[0].s,v[0].t,v[0].q, v[0].color[0], v[0].color[1], v[0].color[2], v[0].color[3], v[1].x,v[1].y,v[1].u,v[1].v);
    if (gsMode(gs) >> 4 & 1) readTexture(gs, now);
    for (int n = 0; n < corners; n++) valuesOf(gs, &v[n], &v[corners - 1], &one[n]);
    double *to = (double *)&at;
#define VALUES (sizeof(Values) / sizeof(double))
    GsArea area = { BITS(now->frame, 0, 9) * 32, BITS(now->frame, 16, 6), BITS(now->frame, 24, 6), left, top, right - left + 1, bottom - top + 1 };
    uint32_t first;
    int pages = gsPages(&area, &first);
    for (int n = 0; n < pages; n++) gs->versions[(first + (uint32_t)n) % GS_PAGES]++;
    if (corners == 1) { int x = (int)floor((double)v[0].x + 0.5), y = (int)floor((double)v[0].y + 0.5); if (x >= left && x <= right && y >= top && y <= bottom) pixel(gs, x, y, &one[0]); return; }
    if (isRectangle) {
        double width = (double)(v[1].x - v[0].x), height = (double)(v[1].y - v[0].y);
        int x0 = (int)ceil(fmin((double)v[0].x, (double)v[1].x)), x1 = (int)ceil(fmax((double)v[0].x, (double)v[1].x)), y0 = (int)ceil(fmin((double)v[0].y, (double)v[1].y)), y1 = (int)ceil(fmax((double)v[0].y, (double)v[1].y));
        for (int y = y0 > top ? y0 : top; y < y1 && y <= bottom; y++) for (int x = x0 > left ? x0 : left; x < x1 && x <= right; x++) {
            at = one[1];
            at.s = one[0].s + (one[1].s - one[0].s) * (x - (double)v[0].x) / width; at.t = one[0].t + (one[1].t - one[0].t) * (y - (double)v[0].y) / height;
            pixel(gs, x, y, &at);
        }
        return;
    }
    if (corners == 2) {
        double across = (double)(v[1].x - v[0].x), down = (double)(v[1].y - v[0].y);
        int steps = (int)ceil(fmax(fabs(across), fabs(down)));
        for (int n = 0; n < steps; n++) {
            double part = (double)n / steps;
            int x = (int)floor((double)v[0].x + across * part + 0.5), y = (int)floor((double)v[0].y + down * part + 0.5);
            if (x < left || x > right || y < top || y > bottom) continue;
            for (size_t i = 0; i < VALUES; i++) to[i] = ((double *)&one[0])[i] * (1 - part) + ((double *)&one[1])[i] * part;
            pixel(gs, x, y, &at);
        }
        return;
    }
    double x0 = (double)v[0].x, y0 = (double)v[0].y, x1 = (double)v[1].x, y1 = (double)v[1].y, x2 = (double)v[2].x, y2 = (double)v[2].y, all = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (all == 0) return;
    int from = (int)ceil(fmin(x0, fmin(x1, x2))), until = (int)floor(fmax(x0, fmax(x1, x2))), above = (int)ceil(fmin(y0, fmin(y1, y2))), below = (int)floor(fmax(y0, fmax(y1, y2)));
#define EDGE(xa, ya, xb, yb) ((((xb) - (xa)) * (y - (ya)) - ((yb) - (ya)) * (x - (xa))) / all)
#define IS_IN(value, xa, ya, xb, yb) ((value) > 0 || ((value) == 0 && ((yb) == (ya) ? ((xb) - (xa)) * all > 0 : ((yb) - (ya)) * all < 0)))
    for (int y = above > top ? above : top; y <= below && y <= bottom; y++) for (int x = from > left ? from : left; x <= until && x <= right; x++) {
        double a = EDGE(x1, y1, x2, y2), b = EDGE(x2, y2, x0, y0), c = EDGE(x0, y0, x1, y1);
        if (!IS_IN(a, x1, y1, x2, y2) || !IS_IN(b, x2, y2, x0, y0) || !IS_IN(c, x0, y0, x1, y1)) continue;
        for (size_t i = 0; i < VALUES; i++) to[i] = ((double *)&one[0])[i] * a + ((double *)&one[1])[i] * b + ((double *)&one[2])[i] * c;
        for (int n = 0; n < 4; n++) at.color[n] += 1e-6;
        pixel(gs, x, y, &at);
    }
}
void rasterOpen(Gs *gs) { gs->drawer = (GsDrawer){ .draw = draw }; }
int rasterShow(Gs *gs, uint32_t *colors, int most, int *width, int *height) {
    GsShown shown[2];
    int is[2] = { gsShown(gs, 0, &shown[0]), gsShown(gs, 1, &shown[1]) }, left = 10000, top = 10000;
    *width = *height = 0;
    for (int n = 0; n < 2; n++) if (is[n]) { if (shown[n].left < left) left = shown[n].left; if (shown[n].top < top) top = shown[n].top; }
    for (int n = 0; n < 2; n++) if (is[n]) { int across = shown[n].left - left + (int)shown[n].across, down = shown[n].top - top + (int)shown[n].down; if (across > *width) *width = across; if (down > *height) *height = down; }
    if (*width * *height > most || !*width) return 0;
    uint32_t mode = (uint32_t)gs->display[0], back = (uint32_t)gs->display[14] & 0xFFFFFF;
    for (int y = 0; y < *height; y++) for (int x = 0; x < *width; x++) {
        uint32_t two[2] = { 0, back };
        int has[2] = { 0, 0 };
        for (int n = 0; n < 2; n++) if (is[n] && !(n == 1 && mode >> 7 & 1)) {
            int inX = x - shown[n].left + left, inY = y - shown[n].top + top;
            if (inX < 0 || inY < 0 || inX >= (int)shown[n].across || inY >= (int)shown[n].down) continue;
            has[n] = 1;
            two[n] = gsColor(shown[n].format, gsPixel(gs, shown[n].at, shown[n].width, shown[n].format, shown[n].x + (uint32_t)inX, shown[n].y + (uint32_t)inY), 0x8000000080ull);
        }
        uint32_t alpha = mode >> 5 & 1 ? mode >> 8 & 255 : (two[0] >> 24) * 2, color = 0;
        if (alpha > 255) alpha = 255;
        if (!has[0]) alpha = 0;
        for (int n = 0; n < 24; n += 8) color |= ((two[0] >> n & 255) * alpha + (two[1] >> n & 255) * (255 - alpha)) / 255 << n;
        colors[y * *width + x] = color | 0xFF000000u;
    }
    return is[0] + is[1];
}
