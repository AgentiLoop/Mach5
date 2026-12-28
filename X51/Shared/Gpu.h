// What a program and the driver of the Raspberry Pi 5's GPU (Gpu/gpu.c) say to each other. Each of /dev/gpu0 to
// /dev/gpu7 is for one program at a time and has memory of its own, which the GPU sees at addresses from GPU_PAGE to
// GPU_MEMORY_END; what a program's commands point to outside of that does not exist. A write of one GpuOrder says what
// is to be done.
//
// Best is memory the program has itself: a share, which GpuShow puts there. It is written and read without the driver,
// but the GPU does not look into the processor's caches: what was written has to be settled before the GPU reads it, and
// what the GPU has drawn before the program does. Memory from GpuKeep is only the driver's: with GpuPut the bytes follow
// in further writes, with GpuTake reads bring them.
#ifndef GPU_H
#define GPU_H

#include <stdint.h>

#define GPU_CONTEXTS 8
#define GPU_PAGE 4096u
#define GPU_PIECE 65536u                // memory comes and goes in these
#define GPU_MEMORY_END 0x3F000000u      // behind it is what the driver adds while shapes are sorted

#define GPU_AIM 0x40000000u             // where GpuRun has the memory of `aim`, as far into its first page as it is here

enum GpuOrderKind { GpuKeep = 0x47505531, GpuGiveBack, GpuPut, GpuTake, GpuRun, GpuShow, GpuSettle, GpuCompute, GpuRunLater, GpuAwait };
// GpuAwait waits until the last order with that `aim` is done, but not for others. Until then the program leaves that memory alone.
// GpuRunLater is GpuRun, but the write does not wait: up to GPU_QUEUE of them are done one after the other, and
// every other order waits until they are. So what they look at must stay as it is until then. If one fails the next order says so.
#define GPU_QUEUE 24
#define GPU_SETTLES 6
typedef struct {
    uint32_t kind, address, byteCount;                          // GpuKeep: cleared; GpuKeep, GpuShow and GpuGiveBack: whole pieces, and what was shown at once is given back at once
    uint32_t sortStart, sortEnd, tiles, tilesBytes, states;     // GpuRun: the list that sorts shapes into tiles, or none if both are the same
    uint32_t listStart, listEnd;                                // and the one that draws. The write waits for the end
    uint32_t settles[GPU_SETTLES][2];                           // GpuSettle, and GpuRun before it begins: an address and how many bytes
    // GpuCompute: the seven from sortStart to listEnd are the words that say how many groups there are, how they are put
    // together, and where the program and its numbers are. The write waits for the end.
    uint32_t aim, aimBytes;                                     // GpuShow: where the share is in the program, of whole pieces. GpuRun: memory of the program itself, a window's, that it may draw in as well; 0: none
    uint32_t isApart;                                           // GpuRun, GpuRunLater: its shapes can be sorted while the order before is still drawn, as they need nothing of that; tiles and states have to be others then
} GpuOrder;

// /dev/gpuglass is for the window server alone: a write of one GpuGlassOrder brings parts of a picture into the one that is
// shown, and at the same time to the glass itself, which has the same rows and columns. The kernel's pointer is not drawn
// above them: so none of them may be where that is. The write waits for the end.
// It begins when the monitor will not show the old picture and the new one in one.
#define GPU_GLASS_PARTS 24
typedef struct { uint32_t fromX, fromY, x, y, width, height; } GpuGlassPart;       // in pixels; width 0: there is none
typedef struct { uint32_t source, sourceBytesPerRow, shown, shownBytesPerRow, isUnseen; GpuGlassPart parts[GPU_GLASS_PARTS]; } GpuGlassOrder;     // source, shown: the program's own memory. isUnseen: that is not on the monitor yet, but flipped to later, so nothing goes to the glass and nothing has to wait

#endif
