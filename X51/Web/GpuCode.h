// The small programs of WebGL for the processors of a GPU: what Shader.c made of them, in the instructions of
// the VideoCore VII (V3D 7.1) of the Raspberry Pi 5. GpuCode.c only writes them; they are drawn with elsewhere.
#ifndef GPU_CODE_H
#define GPU_CODE_H

#include "Shader.h"

// The numbers a program takes from outside, one after another, each time it wants one. They are put together for
// each drawing: `value` says which one.
enum GpuNumberKind {
    GpuConstant,                    // the bits themselves
    GpuSame, GpuUniform,            // of those prepareShader has made, or of the program's uniforms
    GpuScaleX, GpuScaleY,           // half of the viewport in 64ths of a pixel
    GpuScaleZ, GpuOffsetZ,          // from -1 ... 1 to the range of depths
    // Of the shader's textures; `value` / 16 says which one of them:
    GpuTexture, GpuSampler,         // the address of what GpuTexture.c says about it, and the last four bits
    GpuTextureSize,                 // of its first level; the last four bits: 0 its width, 1 its height, 2 how deep it is
    GpuUniformPlace,                // the address of that one of the uniforms, where all of them are in memory
    GpuAside                        // the address of GPU_ASIDE_BYTES for all programs together, for what does not fit into the registers
};
#define GPU_COLORS 4
#define GPU_ASIDE_SLOTS 128             // 64 bytes each, that a program may put aside
#define GPU_ASIDE_BYTES (64u * 64 * GPU_ASIDE_SLOTS)        // for each of the 64 that can run at the same time
typedef struct { enum GpuNumberKind kind; uint32_t value; } GpuNumber;

typedef struct {
    uint64_t *words;                // the instructions
    int wordCount;
    GpuNumber *numbers;
    int numberCount;
    const char *problem;            // NULL: it can be used
    int isFourWay;                  // four at the same time on each processor, or else two
    int registerCount;              // that it needs
    int isInParts;                  // it lets others go on while it waits for textures
    int writesDepth, readsPoint;    // of pixels: it has to say which depth it has; it gets the place in a point first
    int usesAside, readsUniforms;   // it wants GpuAside, or GpuUniformPlace
    int inputWords, outputWords;    // of corners: what goes in and out, in words
    int readsNumber, readsInstance; // of corners
} GpuCode;

enum GpuTarget { GpuNoTarget, GpuHalfTarget, GpuFloatTarget, GpuWholeTarget };   // what a color is written as: 16 bits a channel, 32, or a whole number

// `links`: for each number that goes from corners to pixels its register in the pixels' program. isFlat: all of a
// triangle have that of its last corner.
GpuCode translatePixels(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const enum GpuTarget *targets, int targetCount);
// `inputs`: for each number of the attributes, in their order, its register or -1. `links`: for each number that goes to
// the pixels its register here or -1. isSorting: only for where the corners are.
GpuCode translateCorners(const Shader *shader, const int *inputs, int inputCount, const int *links, int linkCount, int hasPointSize, int isSorting);
void freeGpuCode(GpuCode *code);

#endif
