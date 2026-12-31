// What a program and the kernel's driver of the M1's graphics chip (Kernel/AppleSilicon/Gpu.c) say to each other. Each of
// /dev/agx0 to /dev/agx3 is for one program at a time and has addresses of its own: what a program's commands point to
// outside of the memory it has shown there does not exist for the graphics chip.
//
// A write of one AgxOrder says what is to be done, and waits until it is. The chip looks into the processor's caches, so
// memory that was shown can be written and read as any other, but not while something is drawn.
#ifndef AGX_GPU_H
#define AGX_GPU_H

#include <stdint.h>

#define AGX_CONTEXTS 4
#define AGX_PAGE 0x4000u
#define AGX_PROGRAMS 0x1100000000ull        // 4 GB that programs for the chip have to be in; commands count their addresses from here
#define AGX_START 0x10000000ull             // memory can be shown from here
#define AGX_END 0x6000000000ull             // to here
#define AGX_AIM 0x6200000000ull             // where a drawing has a window's memory: here, or up to three times AGX_AIM_STEP further on
#define AGX_AIM_STEP 0x10000000ull
#define AGX_AIMS 4u
#define AGX_LARGEST 16384u                  // pixels each way

// What is drawn: commands and programs, and pictures. Addresses are the chip's.
typedef struct {
    uint32_t width, height;
    uint64_t commands, scissors, depthBiases, counts;       // `counts`: of pixels that were seen; 0: nobody counts
    uint64_t depth, stencil, depthSettings;                 // 0: there is none
    uint64_t color, colorBytes;
    uint32_t begin, beginNeeds, end, endNeeds;              // the programs of each tile, and what they use
    uint32_t resume, resumeNeeds, pause, pauseNeeds;        // the same if there was no room for all shapes at once
    uint32_t mergeX, mergeY, depthClear;                    // the bits of floats; the first two are the tangent of 60 degrees / the size
    uint32_t stencilClear, shapeSettings, sampleSettings;   // sampleSettings: where the samples of a pixel are, 4 bits each way
    uint32_t tileSettings, samples;                         // how large a tile is, and the samples of a pixel: 1 or 4
} GpuPicture;

// AgxDrawLater does not wait: drawings are done one after the other, each when the one before is there. AgxAwait waits until no more
// than `byteCount` of those given last are left.
enum AgxOrderKind { AgxShow = 0x41475831, AgxHide, AgxDraw, AgxDrawLater, AgxAwait };
typedef struct {
    uint32_t kind, byteCount;       // AgxShow: whole pages of a share, from its beginning. AgxDraw: the same of one that is at `address`, one of the AGX_AIMs, for this drawing alone, or 0
    uint64_t memory, address;       // AgxShow, AgxDraw: where the program has it. AgxShow: where the chip is to; AgxHide: `address`, as it was shown
    GpuPicture picture;             // AgxDraw
} AgxOrder;

// /dev/agxtimes says in one line how long the chip was at work since the start, and how long that is ago, both in microseconds, how many
// drawings that were, and how often a wait ended by the chip's word and by the clock.

#endif
