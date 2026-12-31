// What the M1's graphics chip reads to draw something: which programs, with what in their uniform registers, and how
// the shapes become pixels. The words are as Mesa has them (src/asahi/genxml/cmdbuf.xml, MIT license).
#ifndef AGX_LIST_H
#define AGX_LIST_H

#include "AgxCode.h"

typedef struct { uint8_t *here; uint64_t seen; uint32_t used, room; } AgxPiece;      // memory that the chip sees at `seen`
void *takeAgx(AgxPiece *piece, uint32_t bytes, uint32_t step, uint64_t *seen);          // NULL: there is no room

typedef struct {
    const AgxCode *code;
    uint64_t place;                     // of its instructions, where programs have to be
    uint64_t numbers;                   // of its addresses, and behind them its numbers
    uint64_t textures, samplers;        // what is said about them, 24 and 8 bytes each; AGX_TEXEL_SAMPLER comes before the others
    int textureCount;
} AgxProgram;
typedef struct { uint32_t reference, reads, writes, function, fails, depthFails, passes; } AgxStencil;    // OpenGL's numbers
typedef struct {
    AgxProgram corners, pixels;
    const uint8_t *isFlat;              // of each link; those that are come last
    float viewport[4], depthMiddle, depthHalf;      // viewport: its middle and half of its size, each way
    uint32_t width, height;             // of the picture
    uint32_t scissor, bias;             // which one of the picture's
    int cutsArea, isBiased;             // whether those are looked at
    uint32_t mode, count, first, copies, elementBytes;     // mode: OpenGL's. elementBytes 0: the corners in their order
    uint64_t elements;
    uint32_t elementsBytes, breakIndex;
    int samples, pixelBytes, isPartly, breaks, hasPointSize, culls, isFrontRight, writesDepth, depthFunction, hasStencil, seesColor;   // pixelBytes: of a tile, 8 or 16; isPartly: some colors stay what they were; culls: 1 the front, 2 the back; isFrontRight: it goes round clockwise; depthFunction: OpenGL's
    AgxStencil stencils[2];
} AgxDrawing;

uint32_t *beginAgxList(uint32_t *to, AgxPiece *data);                                      // each returns where it goes on, or NULL
uint32_t *addAgxDrawing(uint32_t *to, const AgxDrawing *drawing, AgxPiece *programs, AgxPiece *data);      // `programs`: memory where programs have to be
uint32_t *endAgxList(uint32_t *to);
uint32_t agxTileSettings(int pixelBytes, int samples);                                     // the same; pixelBytes: of each sample
uint64_t putAgxTileProgram(const AgxProgram *program, int pixelBytes, int samples, int isEnd, AgxPiece *programs, uint32_t *needs);     // for GpuPicture in Shared/AgxGpu.h; 0: there is no room
#define AGX_DRAWING_WORDS 24            // of `to`, at most

#endif
