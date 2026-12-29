// Draws for WebGL: looks things up in textures, and makes pixels of corners. Pixels are calculated
// in squares of four, sixteen of them together, so that programs can see how fast things change
// from one pixel to the next.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Together.h"

#define SQUARES (LANES / 4)
#define INPUTS 124                  // numbers that go from a corner to a pixel
#define CORNERS 24                  // of a triangle whose ends are cut off

// MARK: - Textures

static int hasLevels(int filter) { return filter >= GL_NEAREST_MIPMAP_NEAREST; }

Bound boundTo(const Gl *gl, const TextureUse *use, const Word *uniforms) {
    unsigned unit = uniforms[use->slot].u;
    Bound bound = { 0 };
    if (isImageLook(use->kind)) {
        const GlImage *image = unit < IMAGE_UNITS ? &gl->images[unit] : NULL;
        static const int targets[] = { GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_3D, GL_TEXTURE_2D_ARRAY };
        if (!image || !image->texture) return bound;
        bound.texture = image->texture;
        bound.last = image->level;
        bound.layer = image->texture->target == GL_TEXTURE_2D ? 0 : image->isLayered ? -1 : image->layer;
        const Plane *plane = &image->texture->levels[image->texture->target == GL_TEXTURE_CUBE_MAP && bound.layer > 0 ? bound.layer : 0][image->level];
        // All of it for one that has layers, or one of them for one that is flat; and what it says it is.
        bound.isReady = plane->data && plane->format == use->format && image->format == use->format && (use->shape == SamplerFlat ? bound.layer >= 0 : bound.layer < 0 && image->texture->target == targets[use->shape]);
        if (image->texture->target == GL_TEXTURE_CUBE_MAP) bound.isReady &= bound.layer < 6; else bound.isReady &= bound.layer < plane->depth;
        return bound;
    }
    if (unit >= UNITS) return bound;
    bound.texture = use->shape == SamplerFlat ? gl->units[unit].flat : use->shape == SamplerCube ? gl->units[unit].cube : use->shape == SamplerDeep ? gl->units[unit].deep : gl->units[unit].layers;
    if (!bound.texture) return bound;
    bound.looking = gl->units[unit].sampler ? &gl->units[unit].sampler->looking : &bound.texture->looking;
    int base = bound.texture->looking.base, faces = use->shape == SamplerCube ? 6 : 1, last = base;
    if (base >= LEVELS || !bound.texture->levels[0][base].width) return bound;
    const Plane *plane = &bound.texture->levels[0][base];
    for (int face = 0; face < faces; face++) if (bound.texture->levels[face][base].width != plane->width || !bound.texture->levels[face][base].data) return bound;
    int width = plane->width, height = plane->height;
    if (hasLevels(bound.looking->minimum)) while ((width > 1 || height > 1) && last < bound.texture->looking.most && last + 1 < LEVELS) {
        width = width > 1 ? width / 2 : 1; height = height > 1 ? height / 2 : 1;
        for (int face = 0; face < faces; face++) { const Plane *next = &bound.texture->levels[face][last + 1]; if (next->width != width || next->height != height || !next->data) return bound; }     // one is missing
        last++;
    }
    bound.last = last;
    bound.isReady = (plane->store == StoreWholes) == use->isWhole;
    return bound;
}

static inline int wrapped(int place, int size, int way) {
    if ((unsigned)place < (unsigned)size) return place;
    if (way == GL_REPEAT) { place %= size; return place < 0 ? place + size : place; }
    if (way == GL_MIRRORED_REPEAT) { int twice = 2 * size; place %= twice; if (place < 0) place += twice; return place < size ? place : twice - 1 - place; }
    return place < 0 ? 0 : size - 1;
}
static inline float sane(float value) { return value > -1e6f && value < 1e6f ? value : 0; }
static inline int below(float value) { int whole = (int)value; return whole - ((float)whole > value); }

static inline void texelAt(const Plane *plane, size_t place, float color[4]) {
    if (plane->store == StoreFloats) for (int channel = 0; channel < 4; channel++) color[channel] = plane->floats[place * 4 + (size_t)channel];
    else if (plane->store == StoreBytes) unpack(plane, plane->bytes[place], color);
    else { color[0] = plane->floats[place]; color[1] = color[2] = 0; color[3] = 1; }
}

static int isTrue(int function, float left, float right) {
    switch (function) {
    case GL_NEVER: return 0;
    case GL_LESS: return left < right;
    case GL_EQUAL: return left == right;
    case GL_LEQUAL: return left <= right;
    case GL_GREATER: return left > right;
    case GL_NOTEQUAL: return left != right;
    case GL_GEQUAL: return left >= right;
    default: return 1;
    }
}

// One level at a place from 0 to 1. `shadow`: compared with that, or NULL.
static void lookIn(const Plane *plane, const Looking *looking, float u, float v, int layer, int isSmooth, const float *shadow, float color[4]) {
    float x = sane(u) * (float)plane->width, y = sane(v) * (float)plane->height;
    size_t row = (size_t)plane->width, first = (size_t)layer * row * (size_t)plane->height;
    if (!isSmooth) {
        texelAt(plane, first + (size_t)wrapped(below(y), plane->height, looking->wrap[1]) * row + (size_t)wrapped(below(x), plane->width, looking->wrap[0]), color);
        if (shadow) color[0] = (float)isTrue(looking->compareFunction, *shadow, color[0]);
        return;
    }
    x -= 0.5f; y -= 0.5f;
    int left = below(x), low = below(y);
    float across = x - (float)left, up = y - (float)low, corners[4][4];
    size_t columns[2] = { (size_t)wrapped(left, plane->width, looking->wrap[0]), (size_t)wrapped(left + 1, plane->width, looking->wrap[0]) };
    size_t rows[2] = { first + (size_t)wrapped(low, plane->height, looking->wrap[1]) * row, first + (size_t)wrapped(low + 1, plane->height, looking->wrap[1]) * row };
    float a = (1 - across) * (1 - up), b = across * (1 - up), c = (1 - across) * up, d = across * up;
    if (plane->store == StoreFloats) {
        const float *one = plane->floats + (rows[0] + columns[0]) * 4, *two = plane->floats + (rows[0] + columns[1]) * 4, *three = plane->floats + (rows[1] + columns[0]) * 4, *four = plane->floats + (rows[1] + columns[1]) * 4;
        for (int channel = 0; channel < 4; channel++) color[channel] = one[channel] * a + two[channel] * b + three[channel] * c + four[channel] * d;
        return;
    }
    for (int corner = 0; corner < 4; corner++) { texelAt(plane, rows[corner >> 1] + columns[corner & 1], corners[corner]); if (shadow) corners[corner][0] = (float)isTrue(looking->compareFunction, *shadow, corners[corner][0]); }
    for (int channel = 0; channel < 4; channel++) color[channel] = corners[0][channel] * a + corners[1][channel] * b + corners[2][channel] * c + corners[3][channel] * d;
}

// Which side of the cube a direction goes to, and where on it.
static int sideOf(const float way[3], float *u, float *v) {
    float x = way[0], y = way[1], z = way[2], wide = x < 0 ? -x : x, high = y < 0 ? -y : y, deep = z < 0 ? -z : z, most, s, t;
    int side;
    if (wide >= high && wide >= deep) { side = x < 0; most = wide; s = x < 0 ? z : -z; t = -y; }
    else if (high >= deep) { side = 2 + (y < 0); most = high; s = x; t = y < 0 ? -z : z; }
    else { side = 4 + (z < 0); most = deep; s = z < 0 ? -x : x; t = -y; }
    if (!(most > 0)) { *u = *v = 0.5f; return 0; }
    *u = (s / most + 1) * 0.5f;
    *v = (t / most + 1) * 0.5f;
    return side;
}

// Between two sides of a cube, whose colors go over into each other: a corner that is not on this side any more.
static void cornerOfCube(const Bound *bound, int face, int level, int x, int y, float color[4]) {
    const Plane *plane = &bound->texture->levels[face][level];
    int size = plane->width;
    if (x < 0 || y < 0 || x >= size || y >= size) {
        float s = ((float)x + 0.5f) / (float)size * 2 - 1, t = ((float)y + 0.5f) / (float)size * 2 - 1, u, v;
        const float ways[6][3] = { { 1, -t, -s }, { -1, -t, s }, { s, 1, t }, { s, -1, -t }, { s, -t, 1 }, { -s, -t, -1 } };
        plane = &bound->texture->levels[sideOf(ways[face], &u, &v)][level];
        x = wrapped(below(u * (float)size), size, 0);
        y = wrapped(below(v * (float)size), size, 0);
    }
    texelAt(plane, placeIn(plane, x, y, 0), color);
}

static void lookAtLevel(const Bound *bound, enum SamplerShape shape, int face, int level, const float place[3], int isSmooth, const float *shadow, float color[4]) {
    const Plane *plane = &bound->texture->levels[face][level];
    if (shape == SamplerDeep) {
        float z = sane(place[2]) * (float)plane->depth - (isSmooth ? 0.5f : 0), other[4];
        int layer = below(z);
        lookIn(plane, bound->looking, place[0], place[1], wrapped(layer, plane->depth, bound->looking->wrap[2]), isSmooth, NULL, color);
        if (!isSmooth) return;
        lookIn(plane, bound->looking, place[0], place[1], wrapped(layer + 1, plane->depth, bound->looking->wrap[2]), 1, NULL, other);
        for (int channel = 0; channel < 4; channel++) color[channel] += (z - (float)layer) * (other[channel] - color[channel]);
        return;
    }
    if (shape == SamplerCube && isSmooth && !shadow) {
        float x = sane(place[0]) * (float)plane->width - 0.5f, y = sane(place[1]) * (float)plane->height - 0.5f;
        int left = below(x), low = below(y);
        if (left < 0 || low < 0 || left + 1 >= plane->width || low + 1 >= plane->height) {
            float across = x - (float)left, up = y - (float)low, one[4];
            for (int channel = 0; channel < 4; channel++) color[channel] = 0;
            for (int corner = 0; corner < 4; corner++) {
                float share = (corner & 1 ? across : 1 - across) * (corner >> 1 ? up : 1 - up);
                cornerOfCube(bound, face, level, left + (corner & 1), low + (corner >> 1), one);
                for (int channel = 0; channel < 4; channel++) color[channel] += share * one[channel];
            }
            return;
        }
    }
    int layer = shape == SamplerLayers ? below(sane(place[2]) + 0.5f) : 0;
    lookIn(plane, bound->looking, place[0], place[1], layer < 0 ? 0 : layer >= plane->depth ? plane->depth - 1 : layer, isSmooth, shadow, color);
}

static float logarithm(float value) { // to the base 2, near enough for choosing a level
    Word word;
    word.f = value;
    if (!(value > 1e-30f)) return -100;
    float whole = (float)((int)(word.u >> 23) - 127);
    word.u = (word.u & 0x7FFFFF) | 0x3F800000;
    return whole + (-0.33333f * word.f + 2) * word.f - 1.66667f;
}

// Most of what is looked up is in flat pictures whose pixels go over into each other. That is done for
// all lanes in short steps, of which the processor can do several at once. `wanted`: which channels.
static void columnsOf(const float *place, int size, int way, int count, int32_t *one, int32_t *other, float *part) {
    float wide = (float)size;
    int last = size - 1;
    for (int lane = 0; lane < count; lane++) {
        float x = sane(place[lane]) * wide - 0.5f;
        int left = (int)x;
        left -= (float)left > x;
        part[lane] = x - (float)left;
        one[lane] = left;
        other[lane] = left + 1;
    }
    if (way == GL_REPEAT && !(size & last)) for (int lane = 0; lane < count; lane++) { one[lane] &= last; other[lane] &= last; }
    else if (way == GL_CLAMP_TO_EDGE) for (int lane = 0; lane < count; lane++) {
        int left = one[lane], right = other[lane];
        left = left < 0 ? 0 : left; right = right < 0 ? 0 : right;
        one[lane] = left > last ? last : left; other[lane] = right > last ? last : right;
    } else for (int lane = 0; lane < count; lane++) { one[lane] = wrapped(one[lane], size, way); other[lane] = wrapped(other[lane], size, way); }
}

static void lookSmoothly(const Plane *plane, const Looking *looking, const float *u, const float *v, int count, unsigned wanted, float (*result)[LANES]) {
    int32_t left[LANES], right[LANES], low[LANES], high[LANES];
    float across[LANES], up[LANES];
    int wide = plane->width;
    columnsOf(u, wide, looking->wrap[0], count, left, right, across);
    columnsOf(v, plane->height, looking->wrap[1], count, low, high, up);
    if (plane->store == StoreFloats) {
        for (int lane = 0; lane < count; lane++) {
            const float *under_ = plane->floats + (size_t)low[lane] * (size_t)wide * 4, *above = plane->floats + (size_t)high[lane] * (size_t)wide * 4;
            const float *one = under_ + left[lane] * 4, *two = under_ + right[lane] * 4, *three = above + left[lane] * 4, *four = above + right[lane] * 4;
            float x = across[lane], y = up[lane], all[4];
            for (int channel = 0; channel < 4; channel++) { float under = one[channel] + (two[channel] - one[channel]) * x, over = three[channel] + (four[channel] - three[channel]) * x; all[channel] = under + (over - under) * y; }
            for (int channel = 0; channel < 4; channel++) result[channel][lane] = all[channel];
        }
        return;
    }
    uint32_t corners[4][LANES];
    for (int lane = 0; lane < count; lane++) {
        const uint32_t *under_ = plane->bytes + (size_t)low[lane] * (size_t)wide, *above = plane->bytes + (size_t)high[lane] * (size_t)wide;
        corners[0][lane] = under_[left[lane]]; corners[1][lane] = under_[right[lane]]; corners[2][lane] = above[left[lane]]; corners[3][lane] = above[right[lane]];
    }
    for (int channel = 0; channel < 4; channel++) {
        int shift = 8 * channel;
        float *to = result[channel];
        if (!(wanted >> channel & 1)) continue;
        if (plane->isCurved && channel < 3) for (int lane = 0; lane < count; lane++) {
            float under = glStraight[corners[0][lane] >> shift & 255], over = glStraight[corners[2][lane] >> shift & 255];
            under += (glStraight[corners[1][lane] >> shift & 255] - under) * across[lane];
            over += (glStraight[corners[3][lane] >> shift & 255] - over) * across[lane];
            to[lane] = under + (over - under) * up[lane];
        } else for (int lane = 0; lane < count; lane++) {
            float one = (float)(int32_t)(corners[0][lane] >> shift & 255), two = (float)(int32_t)(corners[1][lane] >> shift & 255), three = (float)(int32_t)(corners[2][lane] >> shift & 255), four = (float)(int32_t)(corners[3][lane] >> shift & 255);
            float under = one + (two - one) * across[lane], over = three + (four - three) * across[lane];
            to[lane] = (under + (over - under) * up[lane]) * (1 / 255.0f);
        }
    }
}

// 0: it is not one of those.
static int lookFast(const Bound *bound, const TextureUse *use, Word (*registers)[LANES]) {
    const Looking *looking = bound->looking;
    int base = bound->texture->looking.base, minimum = looking->minimum, usesLevels = minimum == GL_LINEAR_MIPMAP_LINEAR;
    const Plane *first = &bound->texture->levels[0][base];
    if (use->shape != SamplerFlat || use->isWhole || use->isShadow || use->offset[0] >= 0 || use->kind == LookTexel || (use->kind == LookSlopes && usesLevels) || looking->magnified != GL_LINEAR || (minimum != GL_LINEAR && !usesLevels) || first->store == StoreDepth) return 0;
    float u[LANES], v[LANES], result[4][LANES], next[4][LANES];
    unsigned wanted = 0;
    for (int channel = 0; channel < 4; channel++) wanted |= (unsigned)(use->to[channel] >= 0) << channel;
    memcpy(u, registers[use->place[0]], sizeof u);
    memcpy(v, registers[use->place[1]], sizeof v);
    if (!usesLevels || bound->last == base) lookSmoothly(first, looking, u, v, LANES, wanted, result);
    else {
        float levels[LANES], wide = (float)first->width, high = (float)first->height;
        if (use->kind == LookAt) memcpy(levels, registers[use->level], sizeof levels);
        else for (int square = 0; square < LANES; square += 4) {
            float x = (u[square + 1] - u[square]) * wide, y = (v[square + 1] - v[square]) * high, a = (u[square + 2] - u[square]) * wide, b = (v[square + 2] - v[square]) * high, level = 0.5f * logarithm(mostOf(x * x + y * y, a * a + b * b));
            for (int part = 0; part < 4; part++) levels[square + part] = level + (use->hasBias ? registers[use->level][square + part].f : 0);
        }
        int from = 0;
        while (from < LANES) { // those beside each other that are between the same two levels
            float most = (float)(bound->last - base);
            int own = 0, end = from;
            for (; end < LANES; end++) {
                float level = levels[end];
                level = level < looking->leastLevel ? looking->leastLevel : level > looking->mostLevel ? looking->mostLevel : level;
                level = level > 0 ? level < most ? level : most : 0;
                int whole = (int)level;
                if (end == from) own = whole; else if (whole != own) break;
                levels[end] = level - (float)whole > 0.004f ? level - (float)whole : 0;       // so that no lane depends on those beside it
            }
            float parts[4][LANES];
            int count = end - from;
            lookSmoothly(&bound->texture->levels[0][base + own], looking, u + from, v + from, count, wanted, parts);
            float share = 0;
            for (int lane = from; lane < end; lane++) share = mostOf(share, levels[lane]);
            if (share > 0 && base + own < bound->last) {
                lookSmoothly(&bound->texture->levels[0][base + own + 1], looking, u + from, v + from, count, wanted, next);
                for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) for (int lane = 0; lane < count; lane++) parts[channel][lane] += (next[channel][lane] - parts[channel][lane]) * levels[from + lane];
            }
            for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) memcpy(result[channel] + from, parts[channel], (size_t)count * sizeof(float));
            from = end;
        }
    }
    for (int channel = 0; channel < 4; channel++) if (wanted >> channel & 1) memcpy(registers[use->to[channel]], result[channel], sizeof result[channel]);
    return 1;
}

// What is outside of it reads as 0 and stays as it is.
static void useImage(const Bound *bound, const TextureUse *use, Word (*registers)[LANES], Word *const to[4]) {
    int isCube = bound->texture && bound->texture->target == GL_TEXTURE_CUBE_MAP;
    for (int lane = 0; lane < LANES; lane++) {
        Word color[4] = { { 0 } };
        Plane *plane = bound->isReady ? (Plane *)&bound->texture->levels[isCube && bound->layer > 0 ? bound->layer : 0][bound->last] : NULL;
        if (use->kind == LookImageSize) { to[0][lane].i = plane ? plane->width : 0; to[1][lane].i = plane ? plane->height : 0; to[2][lane].i = plane ? plane->depth : 0; continue; }
        int x = registers[use->place[0]][lane].i, y = registers[use->place[1]][lane].i, z = use->shape == SamplerFlat ? bound->layer : registers[use->place[2]][lane].i;
        int isIn = plane && x >= 0 && y >= 0 && z >= 0 && x < plane->width && y < plane->height && z < (isCube ? 6 : plane->depth);
        if (isIn && isCube) { plane = (Plane *)&bound->texture->levels[z][bound->last]; z = 0; }
        if (use->kind == LookImage) { if (isIn) texelOf(plane, x, y, z, color); for (int index = 0; index < 4; index++) to[index][lane] = color[index]; continue; }
        if (!isIn || !registers[use->level][lane].u) continue;
        for (int index = 0; index < 4; index++) color[index] = registers[use->slopes[index]][lane];
        putTexel(plane, placeIn(plane, x, y, z), color);
    }
}

void lookIntoTexture(void *context, const TextureUse *use, Word (*registers)[LANES], const Word *uniforms) {
    const Bound *bound = (const Bound *)context + use->number;
    Word *to[4];
    Word unused[LANES];
    for (int index = 0; index < 4; index++) to[index] = use->to[index] >= 0 ? registers[use->to[index]] : unused;
    if (isImageLook(use->kind)) { useImage(bound, use, registers, to); return; }
    if (use->kind == LookSize) {
        for (int lane = 0; lane < LANES; lane++) {
            int level = registers[use->level][lane].i + (bound->texture ? bound->texture->looking.base : 0);
            const Plane *plane = bound->texture && level >= 0 && level < LEVELS ? &bound->texture->levels[0][level] : NULL;
            to[0][lane].i = plane ? plane->width : 0; to[1][lane].i = plane ? plane->height : 0; to[2][lane].i = plane ? plane->depth : 0;
        }
        return;
    }
    if (!bound->isReady) { for (int lane = 0; lane < LANES; lane++) for (int index = 0; index < 4; index++) if (use->isWhole) to[index][lane].i = index == 3; else to[index][lane].f = index == 3; return; }
    if (lookFast(bound, use, registers)) return;
    const Looking *looking = bound->looking;
    int base = bound->texture->looking.base, isDeep = use->shape != SamplerFlat;
    const Plane *first = &bound->texture->levels[0][base];
    if (use->kind == LookTexel || use->isWhole) {
        for (int lane = 0; lane < LANES; lane++) {
            int level = base, x, y, z = 0, face = 0;
            if (use->kind == LookTexel) {
                level += registers[use->level][lane].i;
                x = registers[use->place[0]][lane].i; y = registers[use->place[1]][lane].i;
                if (isDeep) z = registers[use->place[2]][lane].i;
                if (use->offset[0] >= 0) { x += registers[use->offset[0]][lane].i; y += registers[use->offset[1]][lane].i; if (use->offset[2] >= 0) z += registers[use->offset[2]][lane].i; }
            } else {
                float way[3] = { registers[use->place[0]][lane].f, registers[use->place[1]][lane].f, isDeep ? registers[use->place[2]][lane].f : 0 };
                if (use->shape == SamplerCube) { face = sideOf(way, &way[0], &way[1]); way[2] = 0; }
                x = wrapped(below(sane(way[0]) * (float)first->width), first->width, looking->wrap[0]);
                y = wrapped(below(sane(way[1]) * (float)first->height), first->height, looking->wrap[1]);
                z = use->shape == SamplerLayers ? below(sane(way[2]) + 0.5f) : wrapped(below(sane(way[2]) * (float)first->depth), first->depth, looking->wrap[2]);
            }
            const Plane *plane = level >= 0 && level < LEVELS ? &bound->texture->levels[face][level] : NULL;
            Word color[4] = { { 0 } };
            if (plane && plane->data && x >= 0 && y >= 0 && z >= 0 && x < plane->width && y < plane->height && z < plane->depth) texelOf(plane, x, y, z, color);
            for (int index = 0; index < 4; index++) to[index][lane] = color[index];
        }
        return;
    }
    int minimum = looking->minimum, isCompared = use->isShadow && first->store == StoreDepth, usesLevels = hasLevels(minimum), smoothFar = minimum == GL_LINEAR || minimum == GL_LINEAR_MIPMAP_NEAREST || minimum == GL_LINEAR_MIPMAP_LINEAR, smoothNear = looking->magnified == GL_LINEAR, blendsLevels = minimum == GL_NEAREST_MIPMAP_LINEAR || minimum == GL_LINEAR_MIPMAP_LINEAR;
    if (first->store == StoreDepth && !isCompared) smoothFar = smoothNear = 0;
    int needsLevel = usesLevels || smoothFar != smoothNear;
    for (int square = 0; square < LANES; square += 4) {
        float places[4][3], levels[4] = { 0 };
        int faces[4] = { 0 };
        for (int part = 0; part < 4; part++) {
            for (int axis = 0; axis < 2 + isDeep; axis++) places[part][axis] = registers[use->place[axis]][square + part].f;
            if (use->offset[0] >= 0) for (int axis = 0; axis < 2; axis++) places[part][axis] += (float)registers[use->offset[axis]][square + part].i / (float)(axis ? first->height : first->width);
            if (use->shape == SamplerCube) faces[part] = sideOf(places[part], &places[part][0], &places[part][1]);
        }
        if (needsLevel) {
            float wide = (float)first->width, high = (float)first->height;
            if (use->kind == LookAt) for (int part = 0; part < 4; part++) levels[part] = registers[use->level][square + part].f;
            else if (use->kind == LookSlopes) for (int part = 0; part < 4; part++) {
                float most = 0;
                for (int side = 0; side < 2; side++) {
                    float x = registers[use->slopes[side * 3]][square + part].f * wide, y = registers[use->slopes[side * 3 + 1]][square + part].f * high, z = use->slopes[side * 3 + 2] >= 0 && use->shape == SamplerCube ? registers[use->slopes[side * 3 + 2]][square + part].f * wide : 0;
                    most = mostOf(most, x * x + y * y + z * z);
                }
                levels[part] = 0.5f * logarithm(most) - (use->shape == SamplerCube ? 1 : 0);
            } else {
                float most = 0;
                for (int other = 1; other < 3; other++) if (faces[other] == faces[0]) { float x = (places[other][0] - places[0][0]) * wide, y = (places[other][1] - places[0][1]) * high; most = mostOf(most, x * x + y * y); }
                levels[0] = levels[1] = levels[2] = levels[3] = 0.5f * logarithm(most);
                if (use->hasBias) for (int part = 0; part < 4; part++) levels[part] += registers[use->level][square + part].f;
            }
        }
        for (int part = 0; part < 4; part++) {
            float color[4], level = levels[part], shadow = 0;
            if (needsLevel) level = level < looking->leastLevel ? looking->leastLevel : level > looking->mostLevel ? looking->mostLevel : level;
            if (isCompared) shadow = leastOf(1, mostOf(0, registers[use->place[3]][square + part].f));
            const float *compared = isCompared && looking->compares ? &shadow : NULL;
            int isNear = !(level > 0);
            if (isNear || !usesLevels) lookAtLevel(bound, use->shape, faces[part], base, places[part], needsLevel ? isNear ? smoothNear : smoothFar : smoothNear, compared, color);
            else if (!blendsLevels) { int own = base + (int)(level + 0.5f); lookAtLevel(bound, use->shape, faces[part], own > bound->last ? bound->last : own, places[part], smoothFar, compared, color); }
            else {
                int own = base + (int)leastOf(level, LEVELS);
                float share = level - (float)(int)leastOf(level, LEVELS), next[4];
                if (own >= bound->last) { own = bound->last; share = 0; }
                lookAtLevel(bound, use->shape, faces[part], own, places[part], smoothFar, compared, color);
                if (share > 0.004f) { lookAtLevel(bound, use->shape, faces[part], own + 1, places[part], smoothFar, compared, next); for (int channel = 0; channel < 4; channel++) color[channel] += share * (next[channel] - color[channel]); }
            }
            for (int index = 0; index < 4; index++) to[index][square + part].f = color[index];
        }
    }
}

// MARK: - Pixels

typedef struct { float place[4], size, values[]; } Corner;     // in front of the view; size: of a point

typedef struct { double a, b, c; } Slope;       // a x + b y + c

// What one thread needs to draw. Those that draw together have different rows of the picture.
typedef struct {
    Gl *gl;
    GlProgram *program;
    const Shader *shader;
    Word (*registers)[LANES];
    const Word *uniforms;
    Bound *bounds;
    int inputs[INPUTS], isFlat[INPUTS], inputCount;     // the registers they go to
    int area[4], samples, isEarly;                      // isEarly: what is behind something is known before it is calculated
    struct { Plane *plane; int layer, registers[4]; } colors[COLORS];
    int colorCount;
    Plane *depth, *stencil;
    int depthLayer, stencilLayer;
    int squareCount;
    struct { int x, y, isBack; uint32_t mask; float depths[4][4]; } squares[SQUARES];      // mask: four bits for each pixel, one for a sample
    uint32_t passed;
    // Corners that are only made here: of what is cut off, of points and lines, and of the ends of lines.
    _Alignas(16) char cut[CORNERS * (sizeof(Corner) + INPUTS * sizeof(float))], flat[4 * (sizeof(Corner) + INPUTS * sizeof(float))], ends[2][sizeof(Corner) + INPUTS * sizeof(float)];
} Raster;

static const double samplePlaces[4][2] = { { 0.375, 0.125 }, { 0.875, 0.375 }, { 0.125, 0.625 }, { 0.625, 0.875 } };

static uint8_t changedStencil(int how, uint8_t value, int reference) {
    switch (how) {
    case 0: return 0;
    case GL_REPLACE: return (uint8_t)reference;
    case GL_INCR: return value < 255 ? value + 1 : value;
    case GL_DECR: return value ? value - 1 : value;
    case GL_INCR_WRAP: return (uint8_t)(value + 1);
    case GL_DECR_WRAP: return (uint8_t)(value - 1);
    case GL_INVERT: return (uint8_t)~value;
    default: return value;
    }
}

// Which samples of a pixel are seen; what is there now is told of them.
static uint32_t testPixel(Raster *raster, int x, int y, uint32_t mask, const float *depths, int isBack, int writes) {
    const Gl *gl = raster->gl;
    if (gl->stencils && raster->stencil) {
        const Stencil *how = &gl->stencil[isBack];
        uint8_t *stencils = raster->stencil->stencil + placeIn(raster->stencil, x, y, raster->stencilLayer);
        float *old = gl->tests && raster->depth ? raster->depth->floats + placeIn(raster->depth, x, y, raster->depthLayer) : NULL;
        for (int sample = 0; sample < raster->samples; sample++) if (mask >> sample & 1) {
            int isIn = isTrue(how->function, (float)(how->reference & how->reads & 255), (float)(stencils[sample] & how->reads & 255)), isSeen = !old || isTrue(gl->depthFunction, depths[sample], old[sample]);
            if (writes) stencils[sample] = (uint8_t)((stencils[sample] & ~how->writes) | (changedStencil(!isIn ? how->fails : isSeen ? how->passes : how->depthFails, stencils[sample], how->reference) & how->writes));
            if (!isIn || !isSeen) mask &= ~(1u << sample);
            else if (old && writes && gl->writesDepth) old[sample] = depths[sample];
        }
        return mask;
    }
    if (!gl->tests || !raster->depth) return mask;
    float *old = raster->depth->floats + placeIn(raster->depth, x, y, raster->depthLayer);
    for (int sample = 0; sample < raster->samples; sample++) if (mask >> sample & 1) {
        int isSeen = gl->depthFunction == GL_LEQUAL ? depths[sample] <= old[sample] : gl->depthFunction == GL_LESS ? depths[sample] < old[sample] : isTrue(gl->depthFunction, depths[sample], old[sample]);
        if (!isSeen) mask &= ~(1u << sample); else if (writes && gl->writesDepth) old[sample] = depths[sample];
    }
    return mask;
}

// The same for a whole square with four samples in each pixel, all of which are inside; the usual case.
static uint32_t testSquare(Raster *raster, int x, int y, const float *depths, int writes) {
    const Gl *gl = raster->gl;
    uint32_t mask = 0;
    int isLess = gl->depthFunction == GL_LESS;
    for (int row = 0; row < 2; row++, depths += 8) {
        float *old = raster->depth->floats + placeIn(raster->depth, x, y + row, raster->depthLayer);
        uint32_t seen[8], own = 0;
        for (int sample = 0; sample < 8; sample++) seen[sample] = isLess ? depths[sample] < old[sample] : depths[sample] <= old[sample];
        for (int sample = 0; sample < 8; sample++) own |= seen[sample] << sample;
        if (writes) for (int sample = 0; sample < 8; sample++) old[sample] = seen[sample] ? depths[sample] : old[sample];
        mask |= own << 8 * row;
    }
    return mask;
}

static void shareOf(int what, const float *own, const float *under, const float *fixed, int isAlpha, float share[4]) {
    for (int channel = isAlpha ? 3 : 0; channel < (isAlpha ? 4 : 3); channel++) switch (what) {
        case 0: share[channel] = 0; break;
        case 1: share[channel] = 1; break;
        case GL_SRC_COLOR: share[channel] = own[channel]; break;
        case GL_ONE_MINUS_SRC_COLOR: share[channel] = 1 - own[channel]; break;
        case GL_SRC_ALPHA: share[channel] = own[3]; break;
        case GL_ONE_MINUS_SRC_ALPHA: share[channel] = 1 - own[3]; break;
        case GL_DST_ALPHA: share[channel] = under[3]; break;
        case GL_ONE_MINUS_DST_ALPHA: share[channel] = 1 - under[3]; break;
        case GL_DST_COLOR: share[channel] = under[channel]; break;
        case GL_ONE_MINUS_DST_COLOR: share[channel] = 1 - under[channel]; break;
        case GL_SRC_ALPHA_SATURATE: share[channel] = isAlpha ? 1 : leastOf(own[3], 1 - under[3]); break;
        case GL_CONSTANT_COLOR: share[channel] = fixed[channel]; break;
        case GL_ONE_MINUS_CONSTANT_COLOR: share[channel] = 1 - fixed[channel]; break;
        case GL_CONSTANT_ALPHA: share[channel] = fixed[3]; break;
        default: share[channel] = 1 - fixed[3]; break;
    }
}

static void blend(const Raster *raster, const float *own, const float *under, float result[4]) {
    const Gl *gl = raster->gl;
    float from[4], to[4];
    for (int isAlpha = 0; isAlpha < 2; isAlpha++) {
        shareOf(gl->blendFrom[isAlpha], own, under, gl->blendColor, isAlpha, from);
        shareOf(gl->blendTo[isAlpha], own, under, gl->blendColor, isAlpha, to);
        for (int channel = isAlpha ? 3 : 0; channel < (isAlpha ? 4 : 3); channel++) {
            float left = own[channel] * from[channel], right = under[channel] * to[channel];
            switch (gl->blendEquation[isAlpha]) {
            case GL_FUNC_SUBTRACT: result[channel] = left - right; break;
            case GL_FUNC_REVERSE_SUBTRACT: result[channel] = right - left; break;
            case GL_MIN: result[channel] = leastOf(own[channel], under[channel]); break;
            case GL_MAX: result[channel] = mostOf(own[channel], under[channel]); break;
            default: result[channel] = left + right; break;
            }
        }
    }
}

static void writeColors(Raster *raster, int which) {
    const Gl *gl = raster->gl;
    Plane *plane = raster->colors[which].plane;
    const Word *parts[4];
    static const Word none[LANES];
    uint32_t bytes[LANES], mask = bytesOfMask(gl->colorMask);
    for (int channel = 0; channel < 4; channel++) parts[channel] = raster->colors[which].registers[channel] >= 0 ? raster->registers[raster->colors[which].registers[channel]] : none;
    int isPlain = plane->store == StoreBytes && !gl->blends;
    if (isPlain) for (int lane = 0; lane < raster->squareCount * 4; lane++) { float color[4] = { parts[0][lane].f, parts[1][lane].f, parts[2][lane].f, parts[3][lane].f }; bytes[lane] = packed(plane, color); }
    for (int square = 0; square < raster->squareCount; square++) for (int part = 0; part < 4; part++) {
        uint32_t seen = raster->squares[square].mask >> 4 * part & 15;
        int lane = square * 4 + part;
        if (!seen) continue;
        size_t place = placeIn(plane, raster->squares[square].x + (part & 1), raster->squares[square].y + (part >> 1), raster->colors[which].layer);
        if (isPlain) {
            uint32_t *to = plane->bytes + place;
            if (seen == 15 && mask == 0xFFFFFFFF && plane->samples == 4) { to[0] = to[1] = to[2] = to[3] = bytes[lane]; continue; }
            for (int sample = 0; sample < plane->samples; sample++) if (seen >> sample & 1) to[sample] = mask == 0xFFFFFFFF ? bytes[lane] : (to[sample] & ~mask) | (bytes[lane] & mask);
            continue;
        }
        float own[4] = { parts[0][lane].f, parts[1][lane].f, parts[2][lane].f, parts[3][lane].f }, under[4], result[4];
        uint32_t before = 0, made = 0;
        int hasMade = 0;
        for (int sample = 0; sample < plane->samples; sample++) {
            if (!(seen >> sample & 1)) continue;
            if (plane->store == StoreBytes) {
                uint32_t *to = plane->bytes + place + sample;
                if (!hasMade || *to != before) { // often all samples of a pixel are the same
                    before = *to;
                    unpack(plane, before, under);
                    for (int channel = 0; channel < 4; channel++) own[channel] = own[channel] > 0 ? leastOf(own[channel], 1) : 0;
                    blend(raster, own, under, result);
                    made = (before & ~mask) | (packed(plane, result) & mask);
                    hasMade = 1;
                }
                *to = made;
                continue;
            }
            Word *to = (Word *)plane->data + (place + (size_t)sample) * 4;
            if (plane->store == StoreFloats && gl->blends) { for (int channel = 0; channel < 4; channel++) under[channel] = to[channel].f; blend(raster, own, under, result); }
            else for (int channel = 0; channel < 4; channel++) { Word word = parts[channel][lane]; result[channel] = word.f; if (plane->store == StoreWholes) { if (channel < plane->channels && gl->colorMask >> channel & 1) to[channel] = word; } }
            if (plane->store == StoreFloats) for (int channel = 0; channel < plane->channels; channel++) if (gl->colorMask >> channel & 1) to[channel].f = result[channel];
        }
    }
}

static void finishSquares(Raster *raster) {
    const Shader *shader = raster->shader;
    Gl *gl = raster->gl;
    if (!raster->squareCount) return;
    // The lanes nobody needs do what the first ones do, not something with numbers from before.
    for (int index = 0; index < raster->inputCount && raster->squareCount < SQUARES; index++) { Word *to = raster->registers[raster->inputs[index]]; for (int lane = raster->squareCount * 4; lane < LANES; lane++) to[lane] = to[lane & 3]; }
    runShader(shader, raster->uniforms, raster->registers, lookIntoTexture, raster->bounds);
    if (raster->isEarly) { // all that is left was looked at already
        if (gl->query) for (int square = 0; square < raster->squareCount; square++) raster->passed += raster->squares[square].mask != 0;
    } else for (int square = 0; square < raster->squareCount; square++) for (int part = 0; part < 4; part++) {
        uint32_t *mask = &raster->squares[square].mask, own = *mask >> 4 * part & 15, seen = own;
        int lane = square * 4 + part;
        if (!own) continue;
        if (shader->discarded >= 0 && raster->registers[shader->discarded][lane].u) seen = 0;
        if (gl->fadesByAlpha && raster->samples == 4 && seen && raster->colorCount) { int from = raster->colors[0].registers[3]; float alpha = from >= 0 ? raster->registers[from][lane].f : 1; seen &= alpha >= 0.875f ? 15 : alpha >= 0.625f ? 7 : alpha >= 0.375f ? 5 : alpha >= 0.125f ? 1 : 0; }
        if (seen && !raster->isEarly) {
            float depths[4];
            for (int sample = 0; sample < raster->samples; sample++) depths[sample] = shader->depth >= 0 ? mostOf(0, leastOf(1, raster->registers[shader->depth][lane].f)) : raster->squares[square].depths[part][sample];
            seen = testPixel(raster, raster->squares[square].x + (part & 1), raster->squares[square].y + (part >> 1), seen, depths, raster->squares[square].isBack, 1);
        }
        *mask = (*mask & ~(15u << 4 * part)) | seen << 4 * part;
        if (seen) raster->passed++;
    }
    for (int which = 0; which < raster->colorCount; which++) writeColors(raster, which);
    raster->squareCount = 0;
}

// Of something whose values at three places are known.
static Slope slopeOf(const double x[3], const double y[3], double less, double one, double two, double three) {
    double a = ((two - one) * (y[2] - y[0]) - (three - one) * (y[1] - y[0])) * less, b = ((three - one) * (x[1] - x[0]) - (two - one) * (x[2] - x[0])) * less;
    return (Slope){ a, b, one - a * x[0] - b * y[0] };
}

// `last`: whose values count where they do not go over into each other. `point`: the middle and the size of one, or NULL.
static void fillTriangle(Raster *raster, const Corner *const corners[3], const Corner *last, const float *point) {
    const Gl *gl = raster->gl;
    const Shader *shader = raster->shader;
    double x[3], y[3], z[3], w[3];
    double halfWide = gl->viewport[2] / 2.0, halfHigh = gl->viewport[3] / 2.0, near = gl->depthRange[0], far = gl->depthRange[1];
    for (int index = 0; index < 3; index++) {
        const float *place = corners[index]->place;
        if (!(place[3] > 1e-12f)) return;
        w[index] = 1.0 / place[3];
        x[index] = floor((place[0] * w[index] * halfWide + halfWide + gl->viewport[0]) * 256 + 0.5) / 256;
        y[index] = floor((place[1] * w[index] * halfHigh + halfHigh + gl->viewport[1]) * 256 + 0.5) / 256;
        z[index] = (gl->fromZero ? place[2] * w[index] : (place[2] * w[index] + 1) / 2) * (far - near) + near;
        if (!(fabs(x[index]) < 1e6) || !(fabs(y[index]) < 1e6)) return;
    }
    double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area == 0) return;
    int isBack = (area > 0) != (gl->front == GL_CCW), order[3] = { 0, 1, 2 };
    if (point) isBack = 0;
    else if (gl->culls && (gl->culled == GL_FRONT_AND_BACK || (gl->culled == GL_BACK) == isBack)) return;
    if (area < 0) { order[1] = 2; order[2] = 1; }
    double less = 1 / area, left = fmin(x[0], fmin(x[1], x[2])), right = fmax(x[0], fmax(x[1], x[2])), low = fmin(y[0], fmin(y[1], y[2])), high = fmax(y[0], fmax(y[1], y[2]));
    int fromY = low < raster->area[1] ? raster->area[1] : (int)low, toY = high > raster->area[3] ? raster->area[3] : (int)ceil(high), fromX = left < raster->area[0] ? raster->area[0] : (int)left, toX = right > raster->area[2] ? raster->area[2] : (int)ceil(right);
    if (fromY >= toY || fromX >= toX) return;
    Slope sides[3], depth = slopeOf(x, y, less, z[0], z[1], z[2]), nearness = slopeOf(x, y, less, w[0], w[1], w[2]), slopes[INPUTS];
    for (int side = 0; side < 3; side++) {
        int from = order[side], to = order[(side + 1) % 3];
        double a = y[from] - y[to], b = x[to] - x[from];
        sides[side] = (Slope){ a, b, -(a * x[from] + b * y[from]) - (a > 0 || (a == 0 && b > 0) ? 0 : 1.0 / (1 << 20)) };       // what lies on a side belongs to one of two
    }
    if (gl->offsets && !point) depth.c += fmax(fabs(depth.a), fabs(depth.b)) * (double)gl->offsetFactor + (double)gl->offsetUnits / 8388608;
    int count = raster->inputCount;
    const Word *lastValues = (const Word *)last->values;
    for (int index = 0; index < count; index++) if (!raster->isFlat[index]) slopes[index] = slopeOf(x, y, less, corners[0]->values[index] * w[0], corners[1]->values[index] * w[1], corners[2]->values[index] * w[2]);
    int samples = raster->samples, isUsual = samples == 4 && gl->tests && raster->depth && !gl->stencils && shader->depth < 0 && (gl->depthFunction == GL_LESS || gl->depthFunction == GL_LEQUAL);
    float deeper[16];               // than at the corner of a square, at each of its samples
    for (int sample = 0; sample < 16; sample++) deeper[sample] = (float)(depth.a * ((sample >> 2 & 1) + (samples == 4 ? samplePlaces[sample & 3][0] : 0.5)) + depth.b * ((sample >> 3) + (samples == 4 ? samplePlaces[sample & 3][1] : 0.5)));
    uint32_t whole = samples == 4 ? 0xFFFF : 0x1111;
    for (int row = fromY & ~1; row < toY; row += 2) {
        // How far the triangle reaches in these two rows.
        double start = fromX, end = toX;
        for (int side = 0; side < 3; side++) {
            const Slope *one = &sides[side];
            double best = one->c + one->b * (row + (one->b > 0 ? 2 : 0));
            if (one->a > 0) start = fmax(start, -best / one->a - 2); else if (one->a < 0) end = fmin(end, best / -one->a + 1); else if (best < 0) end = start;
        }
        if (start >= end) continue;
        for (int column = (int)start & ~1, stop = (int)ceil(end); column < stop; column += 2) {
            uint32_t mask = whole;
            for (int side = 0; side < 3; side++) {
                const Slope *one = &sides[side];
                double value = one->a * column + one->b * row + one->c, least = value + (one->a < 0 ? 2 * one->a : 0) + (one->b < 0 ? 2 * one->b : 0);
                if (least >= 0) continue;
                for (int part = 0; part < 4; part++) for (int sample = 0; sample < samples; sample++) {
                    double placeX = (part & 1) + (samples == 4 ? samplePlaces[sample][0] : 0.5), placeY = (part >> 1) + (samples == 4 ? samplePlaces[sample][1] : 0.5);
                    if (value + one->a * placeX + one->b * placeY < 0) mask &= ~(1u << (part * 4 + sample));
                }
                if (!mask) break;
            }
            if (column < raster->area[0]) mask &= 0xF0F0;
            if (column + 1 >= raster->area[2]) mask &= 0x0F0F;
            if (row < raster->area[1]) mask &= 0xFF00;
            if (row + 1 >= raster->area[3]) mask &= 0x00FF;
            if (!mask) continue;
            float (*depths)[4] = raster->squares[raster->squareCount].depths;
            float corner = (float)(depth.a * column + depth.b * row + depth.c), *flat = &depths[0][0];
            for (int sample = 0; sample < 16; sample++) { float value = corner + deeper[sample]; value = value < 0 ? 0 : value; flat[sample] = value > 1 ? 1 : value; }
            if (isUsual && mask == 0xFFFF) mask = testSquare(raster, column, row, flat, raster->isEarly && gl->writesDepth);
            else for (int part = 0; part < 4; part++) {
                uint32_t own = mask >> 4 * part & 15;
                if (!own) continue;
                // What a program may still leave out or move is only looked at here.
                uint32_t seen = raster->isEarly || (shader->depth < 0 && !gl->stencils) ? testPixel(raster, column + (part & 1), row + (part >> 1), own, depths[part], isBack, raster->isEarly) : own;
                mask = (mask & ~(15u << 4 * part)) | seen << 4 * part;
            }
            if (!mask) continue;
            int square = raster->squareCount, lane = square * 4;
            raster->squares[square].x = column; raster->squares[square].y = row; raster->squares[square].isBack = isBack; raster->squares[square].mask = mask;
            float distance[4], over[4];
            for (int part = 0; part < 4; part++) { over[part] = (float)(nearness.a * (column + (part & 1) + 0.5) + nearness.b * (row + (part >> 1) + 0.5) + nearness.c); distance[part] = 1 / over[part]; }
            for (int index = 0; index < count; index++) {
                Word *to = raster->registers[raster->inputs[index]] + lane;
                if (raster->isFlat[index]) { for (int part = 0; part < 4; part++) to[part] = lastValues[index]; continue; }
                const Slope *one = &slopes[index];
                float value = (float)(one->a * (column + 0.5) + one->b * (row + 0.5) + one->c), across = (float)one->a, up = (float)one->b;
                to[0].f = value * distance[0]; to[1].f = (value + across) * distance[1]; to[2].f = (value + up) * distance[2]; to[3].f = (value + across + up) * distance[3];
            }
            for (int part = 0; part < 4; part++) {
                double middleX = column + (part & 1) + 0.5, middleY = row + (part >> 1) + 0.5;
                if (shader->fragPlace[0] >= 0) raster->registers[shader->fragPlace[0]][lane + part].f = (float)middleX;
                if (shader->fragPlace[1] >= 0) raster->registers[shader->fragPlace[1]][lane + part].f = (float)middleY;
                if (shader->fragPlace[2] >= 0) raster->registers[shader->fragPlace[2]][lane + part].f = (float)(depth.a * middleX + depth.b * middleY + depth.c);
                if (shader->fragPlace[3] >= 0) raster->registers[shader->fragPlace[3]][lane + part].f = over[part];
                if (shader->isFront >= 0) raster->registers[shader->isFront][lane + part].u = isBack ? 0 : 0xFFFFFFFF;
                if (shader->pointPlace[0] >= 0) raster->registers[shader->pointPlace[0]][lane + part].f = point ? (float)((middleX - point[0]) / point[2] + 0.5) : 0;
                if (shader->pointPlace[1] >= 0) raster->registers[shader->pointPlace[1]][lane + part].f = point ? (float)(0.5 - (middleY - point[1]) / point[2]) : 0;
            }
            if (++raster->squareCount == SQUARES) finishSquares(raster);
        }
    }
}

// MARK: - Corners

static size_t cornerSize(const Raster *raster) { return sizeof(Corner) + (size_t)raster->inputCount * sizeof(float); }

static float reachFor(int viewport) { return viewport > 0 && viewport < 16384 ? 16384.0f / (float)viewport : 1; }

// How far a corner is inside of one of the six sides of what is seen. To the left and right there is
// room, as pixels outside are left out anyway.
static int fromZero;                // as in the Gl that is drawn with
static float insideOf(const Corner *corner, int side, float reach) {
    if (side == 4 && fromZero) return corner->place[2];
    float value = corner->place[side >> 1], most = corner->place[3] * (side < 4 ? reach : 1);
    return side & 1 ? most - value : most + value;
}

static void drawTriangle(Raster *raster, const Corner *a, const Corner *b, const Corner *c, const Corner *last, const float *point) {
    const Corner *corners[3] = { a, b, c };
    unsigned all = 0, common = 63;
    float reach[2] = { reachFor(raster->gl->viewport[2]), reachFor(raster->gl->viewport[3]) };
    for (int index = 0; index < 3; index++) {
        unsigned out = 0, outside = 0;
        for (int side = 0; side < 6; side++) { float own = insideOf(corners[index], side, side < 4 ? reach[side >> 1] : 1); if (!(own >= 0)) out |= 1u << side; if (!(insideOf(corners[index], side, 1) >= 0)) outside |= 1u << side; }
        all |= out;
        common &= outside;
    }
    if (common) return;
    if (!all) { fillTriangle(raster, corners, last, point); return; }
    // Cuts off what is outside, one side after another.
    const Corner *list[16] = { a, b, c }, *next[16];
    int count = 3, made = 0;
    for (int side = 0; side < 6 && count >= 3; side++) {
        if (!(all >> side & 1)) continue;
        int kept = 0;
        float way = side < 4 ? reach[side >> 1] : 1;
        for (int index = 0; index < count; index++) {
            const Corner *one = list[index], *other = list[(index + 1) % count];
            float own = insideOf(one, side, way), far = insideOf(other, side, way);
            if (own >= 0 && kept < 15) next[kept++] = one;
            if ((own >= 0) == (far >= 0) || made == CORNERS || kept >= 15) continue;
            Corner *between = (Corner *)(void *)(raster->cut + (size_t)made++ * cornerSize(raster));
            float share = own / (own - far);
            for (int axis = 0; axis < 4; axis++) between->place[axis] = one->place[axis] + share * (other->place[axis] - one->place[axis]);
            for (int index_ = 0; index_ < raster->inputCount; index_++) between->values[index_] = raster->isFlat[index_] ? one->values[index_] : one->values[index_] + share * (other->values[index_] - one->values[index_]);
            next[kept++] = between;
        }
        memcpy(list, next, sizeof list);
        count = kept;
    }
    for (int index = 1; index + 1 < count; index++) fillTriangle(raster, (const Corner *[]){ list[0], list[index], list[index + 1] }, last, point);
}

static Corner *flatCorner(Raster *raster, int number, const Corner *like, float x, float y) { // moved by so many pixels
    Corner *corner = (Corner *)(void *)(raster->flat + (size_t)number * cornerSize(raster));
    memcpy(corner, like, cornerSize(raster));
    corner->place[0] += x * 2 / (float)raster->gl->viewport[2] * like->place[3];
    corner->place[1] += y * 2 / (float)raster->gl->viewport[3] * like->place[3];
    return corner;
}

static void drawPoint(Raster *raster, const Corner *corner) {
    const Gl *gl = raster->gl;
    float w = corner->place[3], half = leastOf(corner->size, 1024) / 2;
    if (!(w > 0) || !(half > 0)) return;
    for (int axis = 0; axis < 3; axis++) if (corner->place[axis] < (axis == 2 && gl->fromZero ? 0 : -w) || corner->place[axis] > w) return;
    float point[3] = { (corner->place[0] / w + 1) / 2 * (float)gl->viewport[2] + (float)gl->viewport[0], (corner->place[1] / w + 1) / 2 * (float)gl->viewport[3] + (float)gl->viewport[1], half * 2 };
    const Corner *a = flatCorner(raster, 0, corner, -half, -half), *b = flatCorner(raster, 1, corner, half, -half), *c = flatCorner(raster, 2, corner, half, half), *d = flatCorner(raster, 3, corner, -half, half);
    drawTriangle(raster, a, b, c, corner, point);
    drawTriangle(raster, a, c, d, corner, point);
}

static void drawLine(Raster *raster, const Corner *one, const Corner *other) {
    const Gl *gl = raster->gl;
    const Corner *both[2] = { one, other };
    // The part in front of the view; the rest is left out with its pixels.
    for (int end = 0; end < 2; end++) for (int side = 4; side < 6; side++) {
        const Corner *own = both[end], *far = both[1 - end];
        float a = insideOf(own, side, 1), b = insideOf(far, side, 1);
        if (a >= 0) continue;
        if (b < 0) return;
        Corner *cut = (Corner *)(void *)raster->ends[end];
        float share = a / (a - b);
        for (int axis = 0; axis < 4; axis++) cut->place[axis] = own->place[axis] + share * (far->place[axis] - own->place[axis]);
        for (int index = 0; index < raster->inputCount; index++) cut->values[index] = own->values[index] + share * (far->values[index] - own->values[index]);
        both[end] = cut;
    }
    if (!(both[0]->place[3] > 0) || !(both[1]->place[3] > 0)) return;
    float across = (both[1]->place[0] / both[1]->place[3] - both[0]->place[0] / both[0]->place[3]) * (float)gl->viewport[2], up = (both[1]->place[1] / both[1]->place[3] - both[0]->place[1] / both[0]->place[3]) * (float)gl->viewport[3];
    double length = sqrt((double)across * across + (double)up * up);
    float half = mostOf(1, gl->lineWidth) / 2, x = length > 0 ? (float)(-up / length) * half : half, y = length > 0 ? (float)(across / length) * half : 0, point[3] = { 0, 0, 1 };
    const Corner *a = flatCorner(raster, 0, both[0], -x, -y), *b = flatCorner(raster, 1, both[1], -x, -y), *c = flatCorner(raster, 2, both[1], x, y), *d = flatCorner(raster, 3, both[0], x, y);
    drawTriangle(raster, a, b, c, other, point);
    drawTriangle(raster, a, c, d, other, point);
}

// MARK: - From buffers

static int sizeOfType(int type) { return type == GL_BYTE || type == GL_UNSIGNED_BYTE ? 1 : type == GL_SHORT || type == GL_UNSIGNED_SHORT || type == GL_HALF_FLOAT ? 2 : 4; }

void readAttribute(const GlArray *array, size_t number, Word to[4]) {
    int isPacked = array->type == GL_UNSIGNED_INT_2101010 || array->type == GL_INT_2101010, size = sizeOfType(array->type);
    size_t bytes = isPacked ? 4 : (size_t)(size * array->size), stride = array->stride ? (size_t)array->stride : bytes, at = array->offset + number * stride;
    for (int part = 0; part < 4; part++) if (array->isWhole) to[part].i = part == 3; else to[part].f = part == 3;
    if (!array->buffer || at + bytes > array->buffer->length || at + bytes < at) { for (int part = 0; part < 4; part++) to[part].u = 0; return; }
    const uint8_t *from = array->buffer->bytes + at;
    if (array->type == GL_FLOAT) { memcpy(to, from, bytes); return; }
    if (isPacked) {
        uint32_t all;
        memcpy(&all, from, 4);
        for (int part = 0; part < 4; part++) {
            int width = part < 3 ? 10 : 2;
            uint32_t own = all >> 10 * part & ((1u << width) - 1);
            int32_t value = array->type == GL_INT_2101010 && own >> (width - 1) ? (int32_t)own - (1 << width) : (int32_t)own;
            float most = (float)((1 << (array->type == GL_INT_2101010 ? width - 1 : width)) - 1);
            to[part].f = array->isNormal ? mostOf((float)value / most, -1) : (float)value;
        }
        return;
    }
    for (int part = 0; part < array->size; part++, from += size) {
        uint16_t two = 0;
        Word four = { .u = 0 };
        if (size == 2) memcpy(&two, from, 2);
        if (size == 4) memcpy(&four, from, 4);
        int32_t value = array->type == GL_BYTE ? (int8_t)*from : array->type == GL_UNSIGNED_BYTE ? *from : array->type == GL_SHORT ? (int16_t)two : array->type == GL_UNSIGNED_SHORT ? two : four.i;
        if (array->type == GL_HALF_FLOAT) to[part].f = halfToFloat(two);
        else if (array->isWhole) to[part].i = value;
        else if (!array->isNormal) to[part].f = array->type == GL_UNSIGNED_INT ? (float)four.u : (float)value;
        else to[part].f = array->type == GL_BYTE ? mostOf((float)value / 127, -1) : array->type == GL_UNSIGNED_BYTE ? (float)value / 255 : array->type == GL_SHORT ? mostOf((float)value / 32767, -1) : array->type == GL_UNSIGNED_SHORT ? (float)value / 65535 : array->type == GL_INT ? mostOf((float)(value / 2147483647.0), -1) : (float)(four.u / 4294967295.0);
    }
}

void loadBlocks(Gl *gl, GlProgram *program) {
    for (int side = 0; side < 2; side++) for (const ShaderField *field = program->shaders[side]->uniforms; field; field = field->next) {
        if (field->block < 0 || !field->isUsed) continue;
        int binding = 0;
        for (int index = 0; index < program->blockCount; index++) if (program->blocks[index].numbers[side] == field->block) binding = program->blocks[index].binding;
        GlBuffer *buffer = binding < UNIFORM_BINDINGS ? gl->uniformBindings[binding].buffer : NULL;
        if (buffer) useBufferHere(buffer, 0);
        size_t start = buffer ? gl->uniformBindings[binding].offset : 0, end = buffer ? gl->uniformBindings[binding].size ? start + gl->uniformBindings[binding].size : buffer->length : 0;
        if (buffer && end > buffer->length) end = buffer->length;
        Word *to = program->uniforms[side] + field->slot;
        for (int which = 0; which < field->count; which++) for (int column = 0; column < field->columns; column++) for (int row = 0; row < field->rows; row++, to++) {
            size_t at = start + (size_t)(field->offset + which * field->stride + (field->isTurned ? row * 16 + column * 4 : column * 16 + row * 4));
            if (at + 4 <= end) memcpy(to, buffer->bytes + at, 4); else to->u = 0;
        }
    }
}

Bound *boundsFor(const Gl *gl, const GlProgram *program, int side) {
    const Shader *shader = program->shaders[side];
    Bound *bounds = malloc((size_t)(shader->textureCount + 1) * sizeof *bounds);
    for (int index = 0; bounds && index < shader->textureCount; index++) bounds[index] = boundTo(gl, &shader->textures[index], program->uniforms[side]);
    return bounds;
}

// Calculates the corners with these numbers.
static void shadeCorners(const Raster *raster, Word (*registers)[LANES], const uint32_t *numbers, int count, int copy, const int *outputs, char *corners, Bound *bounds) {
    const Gl *gl = raster->gl;
    const GlProgram *program = raster->program;
    const Shader *shader = program->shaders[0];
    for (int start = 0; start < count; start += LANES) {
        int lanes = count - start < LANES ? count - start : LANES;
        for (int index = 0; index < program->inputCount; index++) {
            const GlInput *input = &program->inputs[index];
            int isWhole = !(input->type == GL_FLOAT || (input->type >= 0x8B50 && input->type <= 0x8B52) || input->columns > 1), rows = 0;
            for (const ShaderField *field = shader->inputs; field; field = field->next) if (field->slot == input->slot) rows = field->rows;
            for (int column = 0; column < input->columns; column++) {
                const GlArray *array = &gl->arrays->arrays[input->location + column];
                for (int lane = 0; lane < LANES; lane++) {
                    Word four[4];
                    if (lane && (array->divisor || !array->isOn || lane >= lanes)) { for (int row = 0; row < rows; row++) { int to = shader->inputRegisters[input->slot + column * rows + row]; if (to >= 0) registers[to][lane] = registers[to][0]; } continue; }
                    if (array->isOn) readAttribute(array, array->divisor ? (size_t)(copy / array->divisor) : numbers[start + lane], four); else memcpy(four, gl->fixed[input->location + column], sizeof four);
                    if (isWhole && !array->isWhole && array->isOn) for (int row = 0; row < 4; row++) four[row].i = (int32_t)four[row].f;
                    for (int row = 0; row < rows; row++) { int to = shader->inputRegisters[input->slot + column * rows + row]; if (to >= 0) registers[to][lane] = four[row]; }
                }
            }
        }
        for (int lane = 0; lane < LANES; lane++) {
            if (shader->number >= 0) registers[shader->number][lane].u = numbers[start + (lane < lanes ? lane : 0)];
            if (shader->instance >= 0) registers[shader->instance][lane].i = copy;
        }
        runShader(shader, program->uniforms[0], registers, lookIntoTexture, bounds);
        for (int lane = 0; lane < lanes; lane++) {
            Corner *corner = (Corner *)(void *)(corners + (size_t)(start + lane) * cornerSize(raster));
            for (int axis = 0; axis < 4; axis++) corner->place[axis] = shader->place[axis] >= 0 ? registers[shader->place[axis]][lane].f : 0;
            corner->size = shader->pointSize >= 0 ? registers[shader->pointSize][lane].f : 1;
            for (int index = 0; index < raster->inputCount; index++) { Word value = { .u = 0 }; if (outputs[index] >= 0) value = registers[outputs[index]][lane]; memcpy(&corner->values[index], &value, 4); }
        }
    }
}

static int prepareRaster(Raster *raster, Gl *gl, int *outputs) { // 0: there is nothing to be seen
    GlProgram *program = gl->program;
    const Shader *shader = program->shaders[1];
    memset(raster, 0, sizeof *raster);
    raster->gl = gl;
    fromZero = gl->fromZero;
    raster->program = program;
    raster->shader = shader;
    raster->registers = program->registers[1];
    raster->uniforms = program->uniforms[1];
    for (int index = 0; index < shader->inputWords; index++) if (shader->inputRegisters[index] >= 0) {
        if (raster->inputCount == INPUTS) { glFail(gl, GL_INVALID_OPERATION); return 0; }
        int source = program->sources[index];
        outputs[raster->inputCount] = source >= 0 ? program->shaders[0]->outputRegisters[source] : -1;
        raster->isFlat[raster->inputCount] = program->isFlat[index];
        raster->inputs[raster->inputCount++] = shader->inputRegisters[index];
    }
    int width = 0, height = 0;
    Plane *plane;
    int layer;
    raster->samples = 0;
    for (int which = 0; which < COLORS; which++) {
        if (!drawnPlane(gl, which, &plane, &layer)) continue;
        width = plane->width; height = plane->height; raster->samples = plane->samples;
        if (which * 4 >= shader->outputWords || !gl->colorMask) continue;
        raster->colors[raster->colorCount].plane = plane;
        raster->colors[raster->colorCount].layer = layer;
        for (int channel = 0; channel < 4; channel++) raster->colors[raster->colorCount].registers[channel] = shader->outputRegisters[which * 4 + channel];
        raster->colorCount++;
    }
    if (drawnPlane(gl, -1, &plane, &layer)) { raster->depth = plane; raster->depthLayer = layer; width = plane->width; height = plane->height; if (!raster->samples) raster->samples = plane->samples; }
    if (drawnPlane(gl, -2, &plane, &layer)) { raster->stencil = plane; raster->stencilLayer = layer; width = plane->width; height = plane->height; if (!raster->samples) raster->samples = plane->samples; }
    // All of them have as many samples; if not, the least there are.
    if (raster->depth && raster->depth->samples != raster->samples) { if (raster->samples > 1 || raster->colorCount) { glFail(gl, GL_INVALID_FRAMEBUFFER_OPERATION); return 0; } }
    raster->isEarly = shader->discarded < 0 && shader->depth < 0 && !gl->fadesByAlpha;
    raster->area[2] = width; raster->area[3] = height;
    limitTo(raster->area, gl->viewport);
    if (gl->cuts) limitTo(raster->area, gl->scissor);
    return raster->samples > 0 && raster->area[0] < raster->area[2] && raster->area[1] < raster->area[3];
}

#define NUMBERS_MOST (1u << 24)
#define CAPTURED_TOGETHER 4096

static void useAttributesHere(const Gl *gl, const GlProgram *program) {
    for (int index = 0; index < program->inputCount; index++) for (int column = 0; column < program->inputs[index].columns; column++) {
        const GlArray *array = &gl->arrays->arrays[program->inputs[index].location + column];
        if (array->isOn && array->buffer) useBufferHere(array->buffer, 0);
    }
}

// What corners make goes into buffers (transform feedback), whether they are drawn or not. 0: it cannot, and nothing is drawn.
static int captureCorners(Gl *gl, int mode, int first, int count, int isByElements, int copies) {
    GlTransform *transform = gl->transform;
    GlProgram *program = gl->program;
    int outputs[CAPTURED_WORDS], size = mode == GL_TRIANGLES ? 3 : mode == GL_LINES ? 2 : 1, words = 0, parts = program->isApart ? program->captureCount : 1, wide[CAPTURES] = { 0 };
    if (isByElements || mode != transform->mode || program != transform->program) { glFail(gl, GL_INVALID_OPERATION); return 0; }
    const Shader *shader = program->shaders[0];
    for (int index = 0; index < program->captureCount; index++) {
        const GlCapture *capture = &program->captures[index];
        for (int word = 0; word < capture->words; word++) outputs[words++] = capture->slot == SLOT_PLACE ? shader->place[word] : capture->slot == SLOT_SIZE ? shader->pointSize : shader->outputRegisters[capture->slot + word];
        wide[program->isApart ? index : 0] += capture->words;
    }
    count -= count % size;
    double wanted = (double)transform->cornerCount + (double)count * copies;
    for (int part = 0; part < parts; part++) {
        const GlPart *to = &transform->parts[part];
        size_t room = to->buffer && to->offset < to->buffer->length ? to->buffer->length - to->offset : 0;
        if (to->size && to->size < room) room = to->size;
        if (wanted * wide[part] * 4 > (double)room) { glFail(gl, GL_INVALID_OPERATION); return 0; }
        for (int index = 0; index < program->inputCount; index++) for (int column = 0; column < program->inputs[index].columns; column++) {
            const GlArray *array = &gl->arrays->arrays[program->inputs[index].location + column];
            if (array->isOn && array->buffer == to->buffer) { glFail(gl, GL_INVALID_OPERATION); return 0; }       // it would read what it writes
        }
    }
    if (!count || !copies) return 1;
    Raster own, *raster = &own;
    memset(raster, 0, sizeof *raster);
    raster->gl = gl;
    fromZero = gl->fromZero;
    raster->program = program;
    raster->inputCount = words;
    loadBlocks(gl, program);
    Bound *bounds = boundsFor(gl, program, 0);
    if (bounds) prepareShader(shader, program->uniforms[0], program->same[0], program->registers[0]);
    if (bounds && captureOnCard(gl, first, count, copies, outputs, wide, parts, bounds)) {
        transform->cornerCount += (size_t)count * (size_t)copies;
        if (gl->countsWritten) gl->countsWritten->passed += (uint32_t)(count / size) * (uint32_t)copies;
        free(bounds);
        return 1;
    }
    uint32_t *numbers = malloc(CAPTURED_TOGETHER * sizeof *numbers);
    char *corners = malloc(CAPTURED_TOGETHER * cornerSize(raster));
    int isDone = bounds && numbers && corners;
    if (isDone) {
        for (int index = 0; index < shader->textureCount; index++) if (bounds[index].isReady) useTextureHere((GlTexture *)bounds[index].texture, 0);
        useAttributesHere(gl, program);
        for (int part = 0; part < parts; part++) useBufferHere(transform->parts[part].buffer, 1);
        for (int copy = 0; copy < copies; copy++) for (int from = 0; from < count; from += CAPTURED_TOGETHER) {
            int some = count - from < CAPTURED_TOGETHER ? count - from : CAPTURED_TOGETHER, start = 0;
            for (int index = 0; index < some; index++) numbers[index] = (uint32_t)(first + from + index);
            shadeCorners(raster, program->registers[0], numbers, some, copy, outputs, corners, bounds);
            for (int part = 0; part < parts; start += wide[part++]) {
                size_t bytes = (size_t)wide[part] * 4;
                uint8_t *to = transform->parts[part].buffer->bytes + transform->parts[part].offset + transform->cornerCount * bytes;
                for (int index = 0; index < some; index++) memcpy(to + (size_t)index * bytes, ((const Corner *)(const void *)(corners + (size_t)index * cornerSize(raster)))->values + start, bytes);
            }
            transform->cornerCount += (size_t)some;
        }
        if (gl->countsWritten) gl->countsWritten->passed += (uint32_t)(count / size) * (uint32_t)copies;
    } else glFail(gl, GL_OUT_OF_MEMORY);
    free(bounds); free(numbers); free(corners);
    return isDone;
}

#define BREAK 0xFFFFFFFFu           // where a strip ends and another begins

// Whether the largest index there can be is meant as a corner. A card would end the strip there.
static int usesLargest(const Gl *gl, int elementType, int count, size_t offset) {
    if (!elementType || elementType == GL_UNSIGNED_INT || gl->breaks) return 0;
    useBufferHere(gl->arrays->elements, 0);
    const uint8_t *from = gl->arrays->elements->bytes + offset;
    for (int index = 0; index < count; index++) if (elementType == GL_UNSIGNED_BYTE ? from[index] == 255 : from[index * 2] == 255 && from[index * 2 + 1] == 255) return 1;
    return 0;
}

// A part of what is drawn: some copies, whose corners are calculated and then drawn, both by several threads if that is worth it.
typedef struct {
    int mode, count, cornerCount, firstCopy, copies;
    const uint32_t *order, *numbers;
    const int *outputs;
    char *corners;
    Bound *bounds;                          // of the corners
    Raster *rasters[WORKERS_MOST];          // of each thread; the first one's is always there
    Word (*registers[WORKERS_MOST])[LANES]; // for corners, likewise
    void *memory[WORKERS_MOST];
    int low, high, bandCount;
} Batch;

#define CORNERS_TOGETHER 16384              // of several copies
#define CORNERS_OF_PART 256
#define PIXELS_WORTH 4096                   // from so many on it is worth it to wake others

static void shadePart(void *context, int part, int worker) {
    const Batch *batch = context;
    size_t size = cornerSize(batch->rasters[0]);
    int end = (part + 1) * CORNERS_OF_PART, all = batch->cornerCount * batch->copies;
    if (end > all) end = all;
    for (int from = part * CORNERS_OF_PART, some; from < end; from += some) {
        int start = from % batch->cornerCount;
        some = batch->cornerCount - start < end - from ? batch->cornerCount - start : end - from;
        shadeCorners(batch->rasters[0], batch->registers[worker], batch->numbers + start, some, batch->firstCopy + from / batch->cornerCount, batch->outputs, batch->corners + (size_t)from * size, batch->bounds);
    }
}

static void drawBand(void *context, int band, int worker) {
    const Batch *batch = context;
    Raster *raster = batch->rasters[worker];
    int mode = batch->mode, count = batch->count, area[2] = { raster->area[1], raster->area[3] };
    const uint32_t *order = batch->order;
    size_t size = cornerSize(raster);
    if (batch->bandCount > 1) {           // squares of two rows stay together
        int rows = batch->high - batch->low, from = (batch->low + (int)((int64_t)rows * band / batch->bandCount)) & ~1, to = (batch->low + (int)((int64_t)rows * (band + 1) / batch->bandCount)) & ~1;
        if (band && from > area[0]) raster->area[1] = from;
        if (band < batch->bandCount - 1 && to < area[1]) raster->area[3] = to;
    }
    for (int copy = 0; copy < batch->copies; copy++) {
        const char *corners = batch->corners + (size_t)copy * (size_t)batch->cornerCount * size;
        #define CORNER(index) ((const Corner *)(const void *)(corners + (size_t)order[index] * size))
        for (int from = 0, to; from < count; from = to + 1) { // each part between breaks
            for (to = from; to < count && order[to] != BREAK; to++) {}
            int length = to - from;
            switch (mode) {
            case GL_POINTS: for (int index = 0; index < length; index++) drawPoint(raster, CORNER(from + index)); break;
            case GL_LINES: for (int index = 0; index + 1 < length; index += 2) drawLine(raster, CORNER(from + index), CORNER(from + index + 1)); break;
            case GL_LINE_STRIP: case GL_LINE_LOOP: for (int index = 0; index + 1 < length; index++) drawLine(raster, CORNER(from + index), CORNER(from + index + 1)); if (mode == GL_LINE_LOOP && length > 2) drawLine(raster, CORNER(to - 1), CORNER(from)); break;
            case GL_TRIANGLES: for (int index = 0; index + 2 < length; index += 3) drawTriangle(raster, CORNER(from + index), CORNER(from + index + 1), CORNER(from + index + 2), CORNER(from + index + 2), NULL); break;
            case GL_TRIANGLE_STRIP: for (int index = 0; index + 2 < length; index++) drawTriangle(raster, CORNER(from + index + (index & 1)), CORNER(from + index + 1 - (index & 1)), CORNER(from + index + 2), CORNER(from + index + 2), NULL); break;
            default: for (int index = 1; index + 1 < length; index++) drawTriangle(raster, CORNER(from), CORNER(from + index), CORNER(from + index + 1), CORNER(from + index + 1), NULL); break;
            }
        }
    }
    finishSquares(raster);
    raster->area[1] = area[0]; raster->area[3] = area[1];
}

// In how many bands: 1 if it is not worth more. They are only as high as what is drawn.
static int bandsFor(Batch *batch, int workers) {
    const Raster *raster = batch->rasters[0];
    const int *view = raster->gl->viewport;
    int area[4] = { raster->area[0], raster->area[1], raster->area[2], raster->area[3] };
    float left = 1e9f, right = -1e9f, low = 1e9f, high = -1e9f, more = batch->mode == GL_POINTS ? 1 : batch->mode < GL_TRIANGLES ? raster->gl->lineWidth + 1 : 1;
    if (workers == 1) return 1;
    size_t size = cornerSize(raster);
    for (int index = 0; index < batch->cornerCount * batch->copies; index++) {
        const Corner *corner = (const Corner *)(const void *)(batch->corners + (size_t)index * size);
        float w = corner->place[3], x = (corner->place[0] / w + 1) / 2 * (float)view[2] + (float)view[0], y = (corner->place[1] / w + 1) / 2 * (float)view[3] + (float)view[1], room = batch->mode == GL_POINTS ? more + corner->size : more;
        if (!(w > 1e-6f) || !(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f && room < 1e6f)) { left = low = -1e6f; right = high = 1e6f; break; }      // behind the view: it may be anywhere
        left = leastOf(left, x - room); right = mostOf(right, x + room); low = leastOf(low, y - room); high = mostOf(high, y + room);
    }
    if (left > (float)area[0]) area[0] = (int)left;
    if (low > (float)area[1]) area[1] = (int)low;
    if (right < (float)area[2]) area[2] = (int)right + 1;
    if (high < (float)area[3]) area[3] = (int)high + 1;
    if (area[0] >= area[2] || area[1] >= area[3] || (int64_t)(area[2] - area[0]) * (area[3] - area[1]) < PIXELS_WORTH) return 1;
    int rows = area[3] - area[1], bands = 2 * workers;
    batch->low = area[1]; batch->high = area[3];
    return rows / 4 < bands ? rows / 4 < 1 ? 1 : rows / 4 : bands;
}

// What each of these threads has for itself; how many got it.
static int prepareWorkers(Batch *batch, int workers) {
    const GlProgram *program = batch->rasters[0]->program;
    size_t sizes[2] = { (size_t)program->shaders[0]->registerCount * sizeof(Word[LANES]), (size_t)program->shaders[1]->registerCount * sizeof(Word[LANES]) };
    for (int worker = 1; worker < workers; worker++) {
        if (batch->memory[worker]) continue;
        char *memory = malloc(64 + sizes[0] + sizes[1] + sizeof(Raster));
        if (!memory) return worker;
        batch->memory[worker] = memory;
        memory = (char *)(((uintptr_t)memory + 63) & ~(uintptr_t)63);
        batch->registers[worker] = (Word (*)[LANES])(void *)memory;
        memcpy(memory, program->registers[0], sizes[0]);
        memory += sizes[0];
        memcpy(memory, program->registers[1], sizes[1]);
        batch->rasters[worker] = (Raster *)(void *)(memory + sizes[1]);
        *batch->rasters[worker] = *batch->rasters[0];
        batch->rasters[worker]->registers = (Word (*)[LANES])(void *)memory;
        batch->rasters[worker]->passed = 0;
    }
    return workers;
}

static void drawCopies(Batch *batch) {
    int all = batch->cornerCount * batch->copies, parts = (all + CORNERS_OF_PART - 1) / CORNERS_OF_PART, workers = workerCount();
    if (workers > 1 && parts > 1 && prepareWorkers(batch, workers) < workers) workers = 1;
    if (workers > 1) doTogether(shadePart, batch, parts); else for (int part = 0; part < parts; part++) shadePart(batch, part, 0);
    batch->bandCount = bandsFor(batch, workers);
    if (batch->bandCount > 1 && prepareWorkers(batch, workers) < workers) batch->bandCount = 1;
    if (batch->bandCount > 1) doTogether(drawBand, batch, batch->bandCount); else drawBand(batch, 0, 0);
}

void drawGl(Gl *gl, int mode, int first, int count, int elementType, size_t offset, int copies) {
    GlProgram *program = gl->program;
    Raster own, *raster = &own;
    int outputs[INPUTS], size = elementType ? sizeOfType(elementType) : 0;
    const GlBuffer *elements = gl->arrays->elements;
    if (mode < 0 || mode > GL_TRIANGLE_FAN || (elementType && elementType != GL_UNSIGNED_BYTE && elementType != GL_UNSIGNED_SHORT && elementType != GL_UNSIGNED_INT)) { glFail(gl, GL_INVALID_ENUM); return; }
    if (first < 0 || count < 0 || copies < 0) { glFail(gl, GL_INVALID_VALUE); return; }
    if (!program || !program->isLinked || program->shaders[0]->isCompute || (elementType && (!elements || offset % (size_t)size))) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (elementType && (offset > elements->length || (size_t)count * (size_t)size > elements->length - offset)) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (!isComplete(gl->drawn)) { glFail(gl, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    if ((unsigned)count > NUMBERS_MOST) return;
    if (gl->transform->isActive && !gl->transform->isPaused && !captureCorners(gl, mode, first, count, elementType != 0, copies)) return;
    if (!count || !copies || gl->isDropped) return;
    emptyShown(gl);
    if (!prepareRaster(raster, gl, outputs)) return;
    if (!gl->drawn) gl->isChanged = 1;
    Bound *bounds[2] = { NULL, NULL };
    loadBlocks(gl, program);
    for (int side = 0; side < 2; side++) { bounds[side] = boundsFor(gl, program, side); if (!bounds[side]) { free(bounds[0]); glFail(gl, GL_OUT_OF_MEMORY); return; } prepareShader(program->shaders[side], program->uniforms[side], program->same[side], program->registers[side]); }
    if (!usesLargest(gl, elementType, count, offset) && drawOnCard(gl, mode, first, count, elementType, offset, copies, raster->area, bounds)) { free(bounds[0]); free(bounds[1]); return; }
    useAttributesHere(gl, program);
    if (elementType) useBufferHere(gl->arrays->elements, 0);
    for (int which = 0; which < raster->colorCount; which++) useHere(raster->colors[which].plane, 1);
    if (raster->depth) useHere(raster->depth, 1);
    if (raster->stencil) useHere(raster->stencil, 1);
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side]->textureCount; index++) if (bounds[side][index].isReady) useTextureHere((GlTexture *)bounds[side][index].texture, 0);
    // Every corner is only calculated once, whichever triangles share it.
    uint32_t *order = malloc((size_t)count * sizeof *order), *numbers = NULL, least = 0xFFFFFFFF, most = 0;
    int cornerCount = 0;
    int32_t *places = NULL;
    char *corners = NULL;
    if (!order) goto noMemory;
    if (elementType) {
        const uint8_t *from = elements->bytes + offset;
        uint32_t end = size == 1 ? 0xFF : size == 2 ? 0xFFFF : 0xFFFFFFFF;
        for (int index = 0; index < count; index++) {
            uint32_t number = 0;
            if (size == 1) number = from[index]; else if (size == 2) { uint16_t two; memcpy(&two, from + (size_t)index * 2, 2); number = two; } else memcpy(&number, from + (size_t)index * 4, 4);
            if (number == end && gl->breaks) { order[index] = BREAK; continue; }
            order[index] = number;
            if (number < least) least = number;
            if (number > most) most = number;
        }
        if (least > most || most - least > NUMBERS_MOST * 4) goto end;
        places = malloc(((size_t)(most - least) + 1) * sizeof *places);
        numbers = malloc((size_t)count * sizeof *numbers);
        if (!places || !numbers) goto noMemory;
        memset(places, -1, ((size_t)(most - least) + 1) * sizeof *places);
        for (int index = 0; index < count; index++) if (order[index] != BREAK) {
            int32_t *place = &places[order[index] - least];
            if (*place < 0) { numbers[cornerCount] = order[index]; *place = cornerCount++; }
            order[index] = (uint32_t)*place;
        }
    } else {
        numbers = malloc((size_t)count * sizeof *numbers);
        if (!numbers) goto noMemory;
        for (int index = 0; index < count; index++) { numbers[index] = (uint32_t)(first + index); order[index] = (uint32_t)index; }
        cornerCount = count;
    }
    if (!cornerCount) goto end;
    int together = cornerCount < CORNERS_TOGETHER ? CORNERS_TOGETHER / cornerCount : 1;
    if (together > copies) together = copies;
    corners = malloc((size_t)cornerCount * (size_t)together * cornerSize(raster));
    if (!corners) goto noMemory;
    raster->bounds = bounds[1];
    Batch batch = { .mode = mode, .count = count, .cornerCount = cornerCount, .order = order, .numbers = numbers, .outputs = outputs, .corners = corners, .bounds = bounds[0], .rasters = { raster }, .registers = { program->registers[0] } };
    for (int copy = 0; copy < copies; copy += together) {
        batch.firstCopy = copy;
        batch.copies = copies - copy < together ? copies - copy : together;
        drawCopies(&batch);
    }
    for (int worker = 1; worker < WORKERS_MOST; worker++) if (batch.memory[worker]) { raster->passed += batch.rasters[worker]->passed; free(batch.memory[worker]); }
    if (gl->query) gl->query->passed += raster->passed;
    goto end;
noMemory:
    glFail(gl, GL_OUT_OF_MEMORY);
end:
    free(order); free(numbers); free(places); free(corners); free(bounds[0]); free(bounds[1]);
}
