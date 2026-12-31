// Textures for the M1's graphics chip. They are in tiles of 16 KB, in which the bits of across and up take turns; the
// small levels are one or more smaller tiles. All of it is what the chip expects, as Mesa has it (src/asahi/layout, MIT license).
#include <string.h>
#include "AgxTexture.h"

#define PAGE_BYTES 0x4000u
static uint32_t upTo(uint32_t value, uint32_t step) { return (value + step - 1) / step * step; }
static uint32_t smaller(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }
static uint32_t nextPower(uint32_t size) { uint32_t power = 1; while (power < size) power *= 2; return power; }
static uint32_t least(uint32_t one, uint32_t other) { return one < other ? one : other; }

AgxLayout layoutAgxTexture(int width, int height, int slices, int levels, int texelBytes) {
    AgxLayout layout = { .width = width, .height = height, .slices = slices, .levels = levels, .texelBytes = texelBytes };
    uint32_t wide = 128, high = 128, offset = 0, first = 0, bytes = (uint32_t)texelBytes;
    for (uint32_t size = 1; size < bytes; size *= 2) if (wide == high) high /= 2; else wide /= 2;
    uint32_t across = ((uint32_t)width + wide - 1) / wide, up = ((uint32_t)height + high - 1) / high;
    while (smaller((uint32_t)width, first) >= wide && smaller((uint32_t)height, first) >= high) first++;      // from here on they are smaller than a tile
    for (uint32_t index = 0; index < (uint32_t)levels; index++) {
        AgxLevel *level = &layout.level[index];
        uint32_t texels;
        level->offset = offset;
        if (index < first) {
            uint32_t rest = (1u << index) - 1, isWider = (across & rest) != 0, isHigher = (up & rest) != 0;
            texels = ((across * up >> 2 * index) + (isWider ? up >> index : 0) + (isHigher ? across >> index : 0) + (isWider && isHigher)) * wide * high;
            level->tileWidth = wide;
            level->tileHeight = high;
        } else {
            texels = smaller(nextPower(smaller((uint32_t)width, first)), index - first) * smaller(nextPower(smaller((uint32_t)height, first)), index - first);
            level->tileWidth = level->tileHeight = nextPower(smaller(least((uint32_t)width, (uint32_t)height), index));
        }
        level->acrossTiles = (smaller((uint32_t)width, index) + level->tileWidth - 1) / level->tileWidth;
        offset = upTo(offset + texels * bytes, 128);
    }
    layout.stride = upTo(offset, PAGE_BYTES);
    layout.bytes = layout.stride * (uint32_t)slices;
    return layout;
}

uint32_t placeOfAgxTexel(const AgxLayout *layout, int which, int slice, int x, int y) {
    const AgxLevel *level = &layout->level[which];
    uint32_t tile = (uint32_t)y / level->tileHeight * level->acrossTiles + (uint32_t)x / level->tileWidth, right = (uint32_t)x % level->tileWidth, above = (uint32_t)y % level->tileHeight, place = 0;
    for (uint32_t bit = 0; bit < 7; bit++) place |= (right >> bit & 1) << 2 * bit | (above >> bit & 1) << (2 * bit + 1);
    return level->offset + (uint32_t)slice * layout->stride + (tile * level->tileWidth * level->tileHeight + place) * (uint32_t)layout->texelBytes;
}

static void putBits(uint64_t *state, uint32_t first, uint32_t count, uint64_t value) {
    for (uint32_t bit = 0; bit < count; bit++) state[(first + bit) / 64] |= (value >> bit & 1) << (first + bit) % 64;
}
static uint32_t channelsOf(enum GpuFormat format) { return format == GpuBytes ? 0x28 : format == GpuHalves ? 0x32 : format == GpuDepths ? 0x21 : 0x38; }
static uint32_t typeOf(enum GpuFormat format, enum HolderKind holds) { return holds == HolderWhole ? 3 : holds == HolderUnsigned ? 2 : format == GpuBytes ? 0 : 4; }

void describeAgxTexture(const AgxLayout *layout, uint64_t address, enum GpuFormat format, enum SamplerShape shape, enum HolderKind holds, int isCurved, int base, int last, uint64_t state[3]) {
    static const uint8_t shapes[] = { [SamplerFlat] = 2, [SamplerCube] = 6, [SamplerDeep] = 5, [SamplerLayers] = 3 };
    memset(state, 0, 24);
    putBits(state, 0, 4, layout->samples > 1 ? 4 : shapes[shape]);
    putBits(state, 64, 1, layout->samples > 1);
    putBits(state, 4, 2, layout->rowBytes ? 0 : 2);     // in rows or tiles
    putBits(state, 6, 7, channelsOf(format));
    putBits(state, 13, 3, typeOf(format, holds));
    putBits(state, 16, 12, format == GpuDepths ? 0 | 5 << 3 | 5 << 6 | 4 << 9 : 0 | 1 << 3 | 2 << 6 | 3 << 9);      // where red, green, blue and alpha come from; 5 and 4 are the numbers 0 and 1
    putBits(state, 28, 14, (uint32_t)layout->width - 1);
    putBits(state, 42, 14, (uint32_t)layout->height - 1);
    putBits(state, 56, 4, (uint32_t)base);
    putBits(state, 60, 4, (uint32_t)last);
    putBits(state, 66, 36, address >> 4);
    putBits(state, 102, 1, layout->levels > 1);
    putBits(state, 108, 1, isCurved != 0);
    if (layout->rowBytes) { putBits(state, 110, 18, (layout->rowBytes - 16) >> 4); return; }
    putBits(state, 110, 14, (uint32_t)(shape == SamplerCube ? 1 : layout->slices) - 1);
    putBits(state, 126, 1, 1);          // slices begin at pages
}

void describeAgxTarget(const AgxLayout *layout, uint64_t address, enum GpuFormat format, enum HolderKind holds, int isCurved, int level, uint64_t state[3]) {
    memset(state, 0, 24);
    putBits(state, 0, 4, layout->samples > 1 ? 4 : 2);
    putBits(state, 56, 1, layout->samples > 1);
    putBits(state, 4, 2, layout->rowBytes ? 0 : 2);
    putBits(state, 6, 7, channelsOf(format));
    putBits(state, 13, 3, typeOf(format, holds));
    putBits(state, 16, 8, 0 | 1 << 2 | 2 << 4 | 3 << 6);
    putBits(state, 24, 14, (uint32_t)layout->width - 1);
    putBits(state, 38, 14, (uint32_t)layout->height - 1);
    putBits(state, 58, 1, layout->levels > 1);
    putBits(state, 64, 36, address >> 4);
    if (layout->rowBytes) { putBits(state, 104, 21, layout->rowBytes - 4); return; }
    putBits(state, 100, 4, (uint32_t)level);
    putBits(state, 104, 4, (uint32_t)layout->levels - 1);
    putBits(state, 124, 1, 1);
    putBits(state, 125, 1, isCurved != 0);
}

static uint64_t wayOf(int wrap) { return wrap == GL_REPEAT ? 1 : wrap == GL_MIRRORED_REPEAT ? 2 : 0; }
static uint64_t levelOf(float level) { return (uint64_t)((level < 0 ? 0 : level > 14 ? 14 : level) * 64); }

uint64_t describeAgxSampler(const Looking *looking, enum SamplerShape shape) {
    static const uint8_t compares[] = { 7, 2, 4, 0, 3, 5, 1, 6 };       // in the order of OpenGL's
    int minimum = looking->minimum, usesLevels = minimum >= GL_NEAREST_MIPMAP_NEAREST;
    int isNearest = minimum == GL_NEAREST || minimum == GL_NEAREST_MIPMAP_NEAREST || minimum == GL_NEAREST_MIPMAP_LINEAR, isBetween = minimum == GL_NEAREST_MIPMAP_LINEAR || minimum == GL_LINEAR_MIPMAP_LINEAR;
    uint64_t state = (usesLevels ? levelOf(looking->leastLevel) : 0) | (usesLevels ? levelOf(looking->mostLevel) : 14 * 64) << 10 | (uint64_t)(looking->magnified != GL_NEAREST) << 23 | (uint64_t)!isNearest << 25
        | (uint64_t)(!usesLevels ? 0 : isBetween ? 2 : 1) << 27 | (uint64_t)compares[looking->compareFunction & 7] << 39 | (uint64_t)(looking->compares != 0) << 42;
    if (shape != SamplerCube) for (int axis = 0; axis < 3; axis++) state |= wayOf(looking->wrap[axis]) << (29 + axis * 3);
    return state;
}
