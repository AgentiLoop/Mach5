// Textures for the VideoCore VII. Their smallest pieces are tiles of 64 bytes, four of which are a block; blocks lie in
// columns of four, one above the other, so that neighbours are in the same page. The small levels are simpler. The
// levels begin with the smallest. All of it is what the hardware expects, as Mesa's driver has it (MIT licence).
#include <string.h>
#include "GpuTexture.h"

#define PAGE_BYTES 4096u
#define BLOCK_BYTES 256u
#define CACHE_ROWS 32u              // of blocks, that all of its page cache has

static uint32_t tileWidth(int texelBytes) { return texelBytes <= 2 ? 8 : texelBytes <= 8 ? 4 : 2; }
static uint32_t tileHeight(int texelBytes) { return texelBytes == 1 ? 8 : texelBytes <= 4 ? 4 : 2; }
static uint32_t upTo(uint32_t value, uint32_t step) { return (value + step - 1) / step * step; }
static uint32_t smaller(uint32_t size, int level) { return size >> level ? size >> level : 1; }
static uint32_t twiceNextPower(uint32_t size) { uint32_t power = 1; while (power < size) power *= 2; return power * 2; }

// Neighbouring columns should not need the same part of the page cache.
static uint32_t blocksToAdd(uint32_t rows) {
    uint32_t beyond = rows % CACHE_ROWS;
    if (!beyond) return 0;
    if (beyond < 6) return rows < CACHE_ROWS ? 0 : 6 - beyond;
    return beyond > CACHE_ROWS - 6 ? CACHE_ROWS - beyond : 0;
}

GpuLayout layoutTexture(int width, int height, int depth, int slices, int levels, int texelBytes, int isColumns) {
    GpuLayout layout = { .width = width, .height = height, .depth = depth, .slices = slices, .levels = levels, .texelBytes = texelBytes };
    uint32_t wide = tileWidth(texelBytes), high = tileHeight(texelBytes), offset = 0;
    uint32_t evenWidth = twiceNextPower(smaller((uint32_t)width, 1)), evenHeight = twiceNextPower(smaller((uint32_t)height, 1)), evenDepth = twiceNextPower(smaller((uint32_t)depth, 1));
    for (int index = levels - 1; index >= 0; index--) {
        GpuLevel *level = &layout.level[index];
        uint32_t across = smaller(index < 2 ? (uint32_t)width : evenWidth, index), up = smaller(index < 2 ? (uint32_t)height : evenHeight, index), deep = smaller(index < 1 ? (uint32_t)depth : evenDepth, index);
        int isFree = index || !isColumns;
        if (isFree && (across <= wide || up <= high)) { level->tiling = GpuTiles; across = upTo(across, wide); up = upTo(up, high); }
        else {
            up = upTo(up, high * 2);
            if (isFree && across <= wide * 2) { level->tiling = GpuOneColumn; across = wide * 2; }
            else if (isFree && across <= wide * 4) { level->tiling = GpuTwoColumns; across = wide * 4; }
            else {
                uint32_t added = blocksToAdd(up / (high * 2));
                across = upTo(across, wide * 8);
                up += added * high * 2;
                level->tiling = up / (high * 2) % CACHE_ROWS ? GpuColumns : GpuTurnedColumns;
                if (!index) layout.addedBlocks = added;
            }
        }
        level->offset = offset;
        level->height = up;
        level->sliceBytes = across * up * (uint32_t)texelBytes;
        uint32_t bytes = level->sliceBytes * deep;
        if (index == 1 && across > wide * 8 && up > (CACHE_ROWS - 6) * high * 2) bytes = upTo(bytes, PAGE_BYTES);
        offset += bytes;
    }
    uint32_t moved = upTo(layout.level[0].offset, PAGE_BYTES) - layout.level[0].offset;
    for (int index = 0; index < levels; index++) layout.level[index].offset += moved;
    layout.bytes = offset + moved;
    if (depth > 1) layout.stride = layout.level[0].sliceBytes;
    else {
        layout.stride = upTo(layout.level[0].offset + layout.level[0].sliceBytes, 64);
        layout.bytes += layout.stride * (uint32_t)(slices - 1);
    }
    return layout;
}

uint32_t blockRows(const GpuLayout *layout, int level) { return layout->level[level].height / (tileHeight(layout->texelBytes) * 2); }

uint32_t placeOfTexel(const GpuLayout *layout, int which, int slice, int x, int y) {
    const GpuLevel *level = &layout->level[which];
    uint32_t wide = tileWidth(layout->texelBytes), high = tileHeight(layout->texelBytes), column = (uint32_t)x / wide, row = (uint32_t)y / high;
    uint32_t place = level->offset + (uint32_t)slice * (layout->depth > 1 ? level->sliceBytes : layout->stride) + (((uint32_t)y % high) * wide + (uint32_t)x % wide) * (uint32_t)layout->texelBytes;
    if (level->tiling == GpuTiles) return place + 64 * (column + row);
    place += (column & 1) * 64 + (row & 1) * 128;
    column /= 2;
    row /= 2;
    if (level->tiling == GpuOneColumn) return place + BLOCK_BYTES * row;
    if (level->tiling == GpuTwoColumns) return place + BLOCK_BYTES * (row * 2 + column);
    if (level->tiling == GpuTurnedColumns && column / 4 & 1) row ^= CACHE_ROWS / 2;
    return place + BLOCK_BYTES * (column / 4 * (level->height / (high * 2)) * 4 + column % 4 + row * 4);
}

void describeTexture(const GpuLayout *layout, uint32_t address, enum GpuFormat format, int isCurved, int base, int last, uint32_t state[6]) {
    uint32_t width = (uint32_t)layout->width, height = (uint32_t)layout->height, depth = (uint32_t)(layout->depth > 1 ? layout->depth : layout->slices);
    uint32_t colors = format == GpuDepths ? 2 | 1 << 9 : 2 | 3 << 3 | 4 << 6 | 5 << 9;      // where red, green, blue and alpha come from; 0 and 1 are the numbers
    int isColumns = layout->level[0].tiling >= GpuColumns;
    memset(state, 0, 24);
    state[0] = (address + layout->level[0].offset) | (isCurved ? 1u << 2 : 0);
    state[1] = layout->stride / 64 << 1 | width << 26;
    state[2] = width >> 6 | height << 8 | depth << 22;
    state[3] = depth >> 10 | (uint32_t)format << 4 | colors << 12 | (uint32_t)last << 24 | (uint32_t)base << 28;
    state[4] = isColumns ? layout->addedBlocks | (uint32_t)(layout->level[0].tiling == GpuTurnedColumns) << 4 | 1u << 6 : 0;
}

static uint32_t wayOf(int wrap) { return wrap == GL_REPEAT ? 0 : wrap == GL_MIRRORED_REPEAT ? 2 : 1; }
static uint32_t levelOf(float level) { return (uint32_t)((level < 0 ? 0 : level > 15 ? 15 : level) * 256); }

void describeSampler(const Looking *looking, enum SamplerShape shape, uint32_t state[6]) {
    int minimum = looking->minimum, usesLevels = minimum >= GL_NEAREST_MIPMAP_NEAREST;
    uint32_t least = usesLevels ? levelOf(looking->leastLevel) : 0, most = usesLevels ? levelOf(looking->mostLevel) : 1;     // 1: enough to tell smaller from larger
    memset(state, 0, 24);
    state[0] = (uint32_t)(looking->magnified == GL_NEAREST) | (uint32_t)(minimum == GL_NEAREST || minimum == GL_NEAREST_MIPMAP_NEAREST || minimum == GL_NEAREST_MIPMAP_LINEAR) << 1
        | (uint32_t)(minimum != GL_NEAREST_MIPMAP_LINEAR && minimum != GL_LINEAR_MIPMAP_LINEAR) << 2 | (uint32_t)(looking->compareFunction & 7) << 4 | least << 8 | most << 20;
    if (shape == SamplerCube) state[1] = 1u << 16 | 1u << 19 | 1u << 22;
    else for (int axis = 0; axis < 3; axis++) state[1] |= wayOf(looking->wrap[axis]) << (16 + axis * 3);
}
