// How a texture lies in memory for the VideoCore VII, and the words that tell it about one.
#ifndef GPU_TEXTURE_H
#define GPU_TEXTURE_H

#include "Gl.h"

enum GpuTiling { GpuTiles, GpuOneColumn, GpuTwoColumns, GpuColumns, GpuTurnedColumns };
typedef struct { uint32_t offset, sliceBytes, height; enum GpuTiling tiling; } GpuLevel;    // height: with what is added so that the last block is whole
typedef struct {
    int width, height, depth, slices, levels, texelBytes;       // depth: of a 3D texture; slices: 6 of a cube, or those of an array
    GpuLevel level[LEVELS];
    uint32_t stride, bytes, addedBlocks;                        // stride: from a slice to the next
} GpuLayout;
enum GpuFormat { GpuBytes = 4, GpuHalves = 18, GpuDepths = 23, GpuWords = 31 };     // four bytes, four halves, a float, or four words that cannot go over into each other

GpuLayout layoutTexture(int width, int height, int depth, int slices, int levels, int texelBytes, int isColumns);     // isColumns: the first level too, however small; those of several samples are so
uint32_t blockRows(const GpuLayout *layout, int level);     // how many blocks are above each other
uint32_t placeOfTexel(const GpuLayout *layout, int level, int slice, int x, int y);     // slice: or how deep
// The address has to be a multiple of 4096. Levels count from the texture's first.
void describeTexture(const GpuLayout *layout, uint32_t address, enum GpuFormat format, int isCurved, int base, int last, uint32_t state[6]);
void describeSampler(const Looking *looking, enum SamplerShape shape, uint32_t state[6]);

#endif
