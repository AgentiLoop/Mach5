// One drawing for the M1's graphics chip, as its firmware wants to be told of it. Nothing here knows the kernel: whoever
// calls it has the memory, and says where the firmware sees that. Tests/gpujob.sh compares it with m1n1's.
#ifndef X51_GPU_JOB_H
#define X51_GPU_JOB_H

#include <stddef.h>
#include "GpuLayout.h"

// What is drawn: commands and programs that somebody else has made, and pictures.
typedef struct {
    uint32_t width, height;
    uint64_t commands, scissors, depthBiases, counts;       // `counts`: of pixels that were seen; 0: nobody counts
    uint64_t depth, stencil, depthSettings;                 // 0: there is none
    uint64_t color, colorBytes;
    uint32_t begin, beginNeeds, end, endNeeds;              // the programs of each tile, and what they use
    uint32_t resume, resumeNeeds, pause, pauseNeeds;        // the same if there was no room for all shapes at once
    uint32_t mergeX, mergeY, depthClear;                    // the bits of floats; the first two are the tangent of 60 degrees / the size
    uint32_t stencilClear, shapeSettings, sampleSettings;
} GpuPicture;

// Where the firmware sees what stays from job to job,
typedef struct {
    uint32_t context, slot, eventShapes, eventPixels, blocks;
    uint64_t programs;                                      // where addresses of programs are counted from
    uint64_t manager, managerMisc, nothing, shapesQueue, pixelsQueue, control, controlUnknown, shapesStatistics, pixelsStatistics;
    uint64_t shapesStamps[2], pixelsStamps[2], clusters, clustersBytes;
} GpuRenderer;

// and what each has for itself. In the order of `gpuPieces`.
enum { GpuShapes = 0, GpuPixels = 1 };
enum { GpuPieceDescription, GpuPieceDescriptionMore, GpuPieceWait, GpuPieceBegin, GpuPiecePixels, GpuPieceShapes, GpuPiecePixelsSteps, GpuPieceShapesSteps,
       GpuPieceTimes, GpuPieceUserTimes, GpuPieceTiles, GpuPieceHeap, GpuPieceAside, GpuPieceSettle1, GpuPieceSettle2, GpuPieceSettle3, GpuPieceSamplers,
       GpuPieceTiles1, GpuPieceTiles2, GpuPieceTiles3, GpuPieceTiles4, GpuPieceTiles5, GpuPieceDepth, GpuPieceStencil, GPU_PIECES };
typedef struct {
    uint64_t seen[GPU_PIECES];
    void *here[GPU_PIECES];         // of those up to the last steps, and the samplers: cleared before
    uint32_t shapesStamp, pixelsStamp, pixelsStampBefore;
    int isFirst;                    // of this renderer
} GpuJob;

// What stays of a renderer, in one piece of memory that the firmware sees, cleared before.
#define GPU_QUEUE_LENGTH 0x500u
#define APART __attribute__((aligned(128)))
typedef struct {
    APART GpuCommandQueueInfo shapesQueue;
    APART GpuCommandQueueInfo pixelsQueue;
    APART GpuCommandQueuePointers shapesPointers;
    APART GpuCommandQueuePointers pixelsPointers;
    APART GpuBufferManagerInfo manager;
    APART GpuBufferManagerBlockControl blockControl;
    APART GpuBufferManagerCounter counter;
    APART GpuBufferManagerMisc misc;
    APART GpuJobList jobs;
    APART GpuGPUContextData context;
    APART uint8_t nothing[64];
    APART GpuEventControl control;
    APART uint32_t eventCount;
    APART uint32_t shapesStamp;
    APART uint32_t shapesStampToo;
    APART uint32_t pixelsStamp;
    APART uint32_t pixelsStampToo;
    APART uint64_t rings[2][GPU_QUEUE_LENGTH];
    APART uint8_t work[2][0x2C80];
} GpuRendererMemory;

// Shapes in tiles are kept in blocks of memory, which programs' addresses have; pages of them are listed in two lists.
#define GPU_BLOCK_BYTES 0x20000u
#define GPU_PAGE_LIST_BYTES 0x10000u
#define GPU_BLOCK_LIST_BYTES 0x8000u
#define GPU_SHAPES_STAMP 0x7A000000u
#define GPU_PIXELS_STAMP 0x3D000000u

uint32_t gpuPieceBytes(const GpuPicture *picture, uint32_t piece);
uint32_t gpuClustersBytes(const GpuPicture *picture);
// `renderer` has its context, slot, events and `programs` before. `blocks`: the first of so many, all in a row.
void makeGpuRenderer(GpuRenderer *renderer, GpuRendererMemory *here, uint64_t seen, uint32_t *pageList, uint64_t pageListSeen, uint32_t *blockList, uint64_t blockListSeen, uint64_t blocks, uint32_t blockCount);
void makeGpuJob(const GpuJob *job, const GpuRenderer *renderer, const GpuPicture *picture);

#endif
