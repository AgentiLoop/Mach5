// How a texture lies in memory for the M1's graphics chip, and the words that tell it about one.
#ifndef AGX_TEXTURE_H
#define AGX_TEXTURE_H

#include "GpuTexture.h"

typedef struct { uint32_t offset, tileWidth, tileHeight, acrossTiles; } AgxLevel;       // tiles: in texels
typedef struct {
    int width, height, slices, levels, texelBytes;      // slices: 6 of a cube, those of an array, or how deep it is
    AgxLevel level[LEVELS];
    uint32_t rowBytes;                                  // of one level that lies in rows, as a window does, or 0: tiles
    int samples;                                        // of each texel, one after the other; texelBytes is for all of them
    uint32_t stride, bytes;                             // stride: from a slice, with all its levels, to the next
} AgxLayout;

AgxLayout layoutAgxTexture(int width, int height, int slices, int levels, int texelBytes);
uint32_t placeOfAgxTexel(const AgxLayout *layout, int level, int slice, int x, int y);
void describeAgxTexture(const AgxLayout *layout, uint64_t address, enum GpuFormat format, enum SamplerShape shape, enum HolderKind holds, int isCurved, int base, int last, uint64_t state[3]);
void describeAgxTarget(const AgxLayout *layout, uint64_t address, enum GpuFormat format, enum HolderKind holds, int isCurved, int level, uint64_t state[3]);     // of one slice, whose address it is
uint64_t describeAgxSampler(const Looking *looking, enum SamplerShape shape);

#endif
