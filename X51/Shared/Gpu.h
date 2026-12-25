// What a program and the driver of the Raspberry Pi 5's GPU (Gpu/gpu.c) say to each other. Each of /dev/gpu0 to
// /dev/gpu7 is for one program at a time and has memory of its own, which the GPU sees at addresses from GPU_PAGE to
// GPU_MEMORY_END; what a program's commands point to outside of that does not exist. A write of one GpuOrder says what
// is to be done; with GpuPut the bytes follow in further writes, with GpuTake reads bring them.
#ifndef GPU_H
#define GPU_H

#include <stdint.h>

#define GPU_CONTEXTS 8
#define GPU_PAGE 4096u
#define GPU_PIECE 65536u                // memory comes and goes in these
#define GPU_MEMORY_END 0x3F000000u      // behind it is what the driver adds while shapes are sorted

#define GPU_AIM 0x40000000u             // where GpuRun has the memory of `aim`, as far into its first page as it is here

enum GpuOrderKind { GpuKeep = 0x47505531, GpuGiveBack, GpuPut, GpuTake, GpuRun };
typedef struct {
    uint32_t kind, address, byteCount;                          // GpuKeep: cleared; GpuKeep and GpuGiveBack: whole pieces
    uint32_t sortStart, sortEnd, tiles, tilesBytes, states;     // GpuRun: the list that sorts shapes into tiles, or none if both are the same
    uint32_t listStart, listEnd;                                // and the one that draws. The write waits for the end
    uint32_t aim, aimBytes;                                     // GpuRun: memory of the program itself, a window's, that it may draw in as well; 0: none
} GpuOrder;

#endif
