// The small programs of WebGL for the processors of a GPU: what Shader.c made of them, in the instructions of
// the VideoCore VII (V3D 7.1) of the Raspberry Pi 5. GpuCode.c only writes them; they are drawn with elsewhere.
#ifndef GPU_CODE_H
#define GPU_CODE_H

#include "Shader.h"
#include "GpuTexture.h"

// The numbers a program takes from outside, one after another, each time it wants one. They are put together for
// each drawing: `value` says which one.
enum GpuNumberKind {
    GpuConstant,                    // the bits themselves
    GpuSame, GpuUniform,            // of those prepareShader has made, or of the program's uniforms
    GpuSameInverse,                 // 1 / the first
    GpuScaleX, GpuScaleY,           // half of the viewport in 64ths of a pixel
    GpuScaleZ, GpuOffsetZ,          // from -1 ... 1 to the range of depths
    // Of the shader's textures; `value` / 16 says which one of them:
    GpuTexture, GpuSampler,         // the address of what GpuTexture.c says about it, and the last four bits
    GpuTextureSize,                 // of its first level; the last four bits: 0 its width, 1 its height, 2 how deep it is; and 8: as a float
    GpuUniformPlace,                // the address of that one of the uniforms, where all of them are in memory
    GpuAside,                       // the address of GPU_ASIDE_BYTES for all programs together, for what does not fit into the registers
    // Of one that calculates; the memories are its storages, and after them what a group has together:
    GpuStorage, GpuStorageWords,    // the address of a memory, and how long it is
    GpuNothing,                     // the address of a word that is 0
    GpuGroups,                      // how many groups there are each way
    GpuImage, GpuImageSize          // as GpuTexture and GpuTextureSize, of an image; one that is not there has no size
};
#define GPU_COLORS 8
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
    int hasBarrier;                 // a group's lanes have to run at the same time
    int inputWords, outputWords;    // of corners: what goes in and out, in words
    int readsNumber, readsInstance; // of corners
} GpuCode;

enum GpuTarget { GpuNoTarget, GpuHalfTarget, GpuFloatTarget, GpuWholeTarget };   // what a color is written as: 16 bits a channel, 32, or a whole number

// `links`: for each number that goes from corners to pixels its register in the pixels' program. isFlat: all of a
// triangle have that of its last corner.
GpuCode translatePixels(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const enum GpuTarget *targets, int targetCount, int fades);     // fades: its alpha says how many of four samples are drawn
// `inputs`: for each number of the attributes, in their order, its register or -1; `becomesWhole`: whether it comes as a float and is
// to be a whole number, or NULL. `links`: for each number that goes to
// the pixels its register here or -1. isSorting: only for where the corners are,
// and then `captured`: the registers, or -1, of what goes into buffers; it comes after GPU_PLACE_WORDS others.
#define GPU_PLACE_WORDS 6
GpuCode translateCorners(const Shader *shader, const int *inputs, const uint8_t *becomesWhole, int inputCount, const int *links, int linkCount, int hasPointSize, int isSorting, const int32_t *captured, int capturedCount);
// One that calculates, for groups of at most GPU_GROUP.
#define GPU_GROUP 256
GpuCode translateKernel(const Shader *shader);
int gpuGroupBits(const Shader *shader);         // of the 16 bits that say which lane of which group it is, those for the lane
static inline enum GpuFormat gpuImageFormat(int format) { return format == 0x8058 ? GpuBytes : format == 0x881A || format == 0x8F97 ? GpuHalves : GpuWords; }       // how an image that a program writes has to be kept
void freeGpuCode(GpuCode *code);

#endif
