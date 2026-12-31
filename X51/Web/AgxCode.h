// The small programs of WebGL for the graphics chip of Apple's M1 (AGX G13): what Shader.c made of them, in its
// instructions. AgxCode.c only writes them; they are drawn with elsewhere. The instructions are as Mesa's compiler for
// that chip has them (src/asahi/compiler, by Alyssa Rosenzweig and others, MIT license).
#ifndef AGX_CODE_H
#define AGX_CODE_H

#include "GpuCode.h"

// The numbers that come from outside are kept in one piece of memory; the first AGX_BOUND of them, and before them some
// addresses of 8 bytes, are to be in the chip's uniform registers, of 32 bits here.
enum { AgxNumbersPlace, AgxUniformsPlace, AgxMemoryPlace, AgxAttributePlaces };     // addresses: of those numbers, of all the program's uniforms, of what AgxMemoryTarget writes, and for corners then one for each attribute
enum { AgxBlendColor = 100, AgxMemoryRow, AgxLastCorner, AgxClearColor };     // more kinds of GpuNumber: one channel of the color for blending; pixels in a row for AgxMemoryTarget; of an attribute the last corner it has; of agxTileBegin, 4 for each color

#define AGX_TEXTURES 15                 // the first of the chip's 16 samplers is for single texels: AGX_TEXEL_SAMPLER, which has 0 for what is outside
#define AGX_TEXEL_SAMPLER 0x1B680E0000ull

enum AgxFormat { AgxWords = 2, AgxHalves = 3, AgxBytes = 4, AgxCurvedBytes = 10 };     // how a color is kept in a tile
typedef struct {
    int isThere, format, offset, mask, isMemory;        // offset: in bytes, of the pixel's part of the tile; isMemory: four words go to AgxMemoryPlace instead (for tests)
    int blends, equation[2], from[2], to[2];            // OpenGL's numbers: for the colors, and for alpha
} AgxTarget;
typedef struct { int registers[4], type, size, isNormal, isWhole, stride, divisor; } AgxAttribute;    // as FacetAttribute in Shared/Facet.h; registers: -1 for those nobody wants

typedef struct {
    uint8_t *bytes;
    int byteCount;
    GpuNumber *numbers;
    int numberCount, boundCount, firstNumber;   // boundCount: how many of them are in uniform registers, from firstNumber on
    const char *problem;                // NULL: it can be used
    int registerCount;                  // of 32 bits
    int readsUniforms, writesDepth, discards, readsTile;
    int linkCount, pointLink, depthLink;        // of pixels: 1 / w comes first, then the links, and there what the place in a point and the depth are, or -1
    int outputCount;                    // of corners: 4 for the place, the links, and the size of a point
} AgxCode;

AgxCode agxPixels(const Shader *shader, const int *links, const uint8_t *isFlat, int linkCount, const AgxTarget *targets, int targetCount);
AgxCode agxCorners(const Shader *shader, const AgxAttribute *attributes, int attributeCount, const int *links, int linkCount, int hasPointSize);
// What is done for each tile before anything is drawn, and after all is. loads: a bit for each color that comes out of a texture, one
// after the other; the others are cleared. Behind it each color goes into a texture, one after the other.
AgxCode agxTileBegin(const AgxTarget *targets, int targetCount, uint32_t loads);
AgxCode agxTileEnd(const AgxTarget *targets, int targetCount);
void freeAgxCode(AgxCode *code);

#endif
