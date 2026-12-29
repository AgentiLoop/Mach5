// Prism, the Mach5 drawing engine: the pixel work behind each draw command.
// Pixels are 32-bit words in guest (big-endian) order, 0xAARRGGBB, colour premultiplied by alpha.
#ifndef MACH5_RASTER_H
#define MACH5_RASTER_H

#include <stddef.h>
#include <stdint.h>
#include "../../../X51/Shared/Facet.h"     // for Mach5Core
#include "../../../X51/Shared/MediaVideo.h"

enum PrismOperation {
    PrismOperationFill = 1,           // destination = colour
    PrismOperationCopy = 2,           // destination = source, overlap allowed
    PrismOperationBlend = 3,          // source over destination, times opacity
    PrismOperationScaleBlend = 4,     // the same, resampling the source to the destination size
    PrismOperationGradientBlend = 5,  // vertical gradient, first to second colour, over destination;
                                      // with a sourceWidth: solid, and lit (see drawLitRow)
    PrismOperationTintCoverage = 6,   // 8-bit coverage source painted in one colour over destination
    PrismOperationSoftShadow = 7      // a rounded rectangle whose edge fades over `cornerRadius`
};

// One command, decoded to host order. Rectangles are signed: they may start off the surface.
typedef struct PrismCommand {
    uint32_t operation;
    uint32_t destinationAddress, destinationBytesPerRow;
    int32_t destinationX, destinationY, destinationWidth, destinationHeight;
    uint32_t sourceAddress, sourceBytesPerRow;
    int32_t sourceX, sourceY, sourceWidth, sourceHeight;
    uint32_t firstColor, secondColor;
    uint32_t opacity;       // 0 ... 255
    uint32_t cornerRadius;  // pixels; rounds fills, blends and gradients
    int32_t clipX, clipY, clipWidth, clipHeight;
} PrismCommand;

// Runs one command against guest memory. Returns 1, or 0 when any pixel it names would lie
// outside memory or the command makes no sense; then nothing is drawn. The bytes that may
// have changed are reported as a range.
int prismExecute(uint8_t *memory, size_t memorySize, const PrismCommand *command,
                 size_t *firstChangedByte, size_t *changedByteCount);

#ifndef __APPLE__
// Outside of macOS whoever has this drawing code shares large pictures out: all of `count` bands are done on
// return, by one processor or several, in any order.
typedef void PrismBandWork(void *context, int band);
void prismDoBands(PrismBandWork *work, void *context, int count);
#endif

#endif
