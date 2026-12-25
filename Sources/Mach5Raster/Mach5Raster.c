#include "Mach5Raster.h"
#ifdef __APPLE__
#include <math.h>
#include <string.h>
#include <dispatch/dispatch.h>
#else       // X51's kernel on a computer without a Prism (X51/Kernel/RaspberryPi/Display.c)
void *memcpy(void *destination, const void *source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
#define sqrtf __builtin_sqrtf
#define fminf __builtin_fminf
#define fmaxf __builtin_fmaxf
#endif

#ifdef __APPLE__
#define PIXELS_IN_BAND ((size_t)1 << 16)
#else
#define PIXELS_IN_BAND ((size_t)1 << 15)
#endif
#define LARGEST_BAND_COUNT 32
#define SIDE_WIDTH 256

static inline uint32_t loadPixel(const uint8_t *address) {
    uint32_t value;
    memcpy(&value, address, 4);
    return __builtin_bswap32(value);
}

static inline void storePixel(uint8_t *address, uint32_t pixel) {
    pixel = __builtin_bswap32(pixel);
    memcpy(address, &pixel, 4);
}

// Every channel of `pixel` times scale/255, rounded.
static inline uint32_t scalePixel(uint32_t pixel, uint32_t scale) {
    uint32_t redBlue = (pixel & 0x00FF00FF) * scale + 0x00800080;
    uint32_t alphaGreen = ((pixel >> 8) & 0x00FF00FF) * scale + 0x00800080;
    redBlue = ((redBlue + ((redBlue >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
    alphaGreen = (alphaGreen + ((alphaGreen >> 8) & 0x00FF00FF)) & 0xFF00FF00;
    return redBlue | alphaGreen;
}

static inline uint32_t blendOver(uint32_t source, uint32_t destination) {
    uint32_t alpha = source >> 24;
    if (alpha == 255) return source;
    if (source == 0) return destination;
    return source + scalePixel(destination, 255 - alpha);
}

static uint32_t mixColors(uint32_t first, uint32_t second, uint32_t portion) {
    return scalePixel(first, 255 - portion) + scalePixel(second, portion);
}

// A row of a solid gradient with a white light on it: `opacity` strong at (sourceX, sourceY) of
// the rectangle, fading to nothing sourceWidth pixels away. What lies between two of the 256
// levels is a fine pattern of both, so that no edge shows where one gives way to the next.
static void drawLitRow(uint8_t *destination, const PrismCommand *command, int firstColumn, int count, int row) {
    static const uint8_t pattern[8][8] = {
        { 0, 32, 8, 40, 2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 }, { 12, 44, 4, 36, 14, 46, 6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
        { 3, 35, 11, 43, 1, 33, 9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 }, { 15, 47, 7, 39, 13, 45, 5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 }
    };
    const float portion = command->destinationHeight > 1 ? (float)row / (float)(command->destinationHeight - 1) : 0;
    const float strength = (command->opacity > 255 ? 255 : command->opacity) / 255.0f;
    const float reach = (float)command->sourceWidth, away = (float)(row - command->sourceY) / reach;
    float levels[3];
    for (int channel = 0; channel < 3; channel++) {
        const float first = command->firstColor >> (16 - 8 * channel) & 255, second = command->secondColor >> (16 - 8 * channel) & 255;
        levels[channel] = first + (second - first) * portion;
    }
    uint32_t *pixels = (uint32_t *)destination;
    for (int x = 0; x < count; x++) {
        const int column = firstColumn + x;
        const float across = (float)(column - command->sourceX) / reach, near = 1.0f - across * across - away * away;
        const float light = near > 0 ? near * near * strength : 0;
        const float threshold = (pattern[row & 7][column & 7] + 0.5f) / 64.0f;
        const uint32_t red = (uint32_t)(levels[0] + (255.0f - levels[0]) * light + threshold);
        const uint32_t green = (uint32_t)(levels[1] + (255.0f - levels[1]) * light + threshold);
        const uint32_t blue = (uint32_t)(levels[2] + (255.0f - levels[2]) * light + threshold);
        pixels[x] = __builtin_bswap32(0xFF000000u | red << 16 | green << 8 | blue);
    }
}

// How much of the pixel at (column, row) a rounded rectangle covers, 0 ... 255.
static inline uint32_t cornerCoverage(int column, int row, int width, int height, int radius) {
    int insideColumn = column < radius ? radius - 1 - column : (column >= width - radius ? column - (width - radius) : -1);
    int insideRow = row < radius ? radius - 1 - row : (row >= height - radius ? row - (height - radius) : -1);
    if (insideColumn < 0 || insideRow < 0) return 255;
    float distance = sqrtf((insideColumn + 0.5f) * (insideColumn + 0.5f) + (insideRow + 0.5f) * (insideRow + 0.5f));
    float coverage = (float)radius - distance + 0.5f;
    return coverage <= 0 ? 0 : coverage >= 1 ? 255 : (uint32_t)(coverage * 255.0f + 0.5f);
}

// The shadow's strength: full well inside the rectangle, fading to nothing at its edge.
static inline uint32_t shadowCoverage(int column, int row, int width, int height, int softness) {
    float horizontal = fminf(column + 0.5f, width - column - 0.5f);
    float vertical = fminf(row + 0.5f, height - row - 0.5f);
    float missingX = fmaxf(0, softness - horizontal), missingY = fmaxf(0, softness - vertical);
    float strength = 1.0f - sqrtf(missingX * missingX + missingY * missingY) / (float)softness;
    if (strength <= 0) return 0;
    strength = strength * strength * (3.0f - 2.0f * strength);
    return (uint32_t)(strength * 255.0f + 0.5f);
}

// The same premultiplied colour, 0 ... 255 of it, over a run of pixels. No pixel depends on
// another, so the compiler does several at a time.
static void blendColorOver(uint8_t *destination, int count, uint32_t color) {
    uint32_t *pixels = (uint32_t *)destination;
    const uint32_t remaining = 255 - (color >> 24);
    for (int x = 0; x < count; x++) pixels[x] = __builtin_bswap32(color + scalePixel(__builtin_bswap32(pixels[x]), remaining));
}

// Premultiplied pixels over others. Runs that are wholly clear or wholly solid, which most of
// a window or of the desktop's layer is, are passed over or copied.
static void blendRowOver(uint8_t *restrict destination, const uint8_t *restrict source, int count) {
    enum { RunLength = 16 };
    const uint32_t solid = __builtin_bswap32(0xFF000000u);
    int x = 0;
    for (; x + RunLength <= count; x += RunLength) {
        const uint32_t *from = (const uint32_t *)(source + (size_t)x * 4);
        uint32_t *to = (uint32_t *)(destination + (size_t)x * 4);
        uint32_t any = 0, all = 0xFFFFFFFFu;
        for (int index = 0; index < RunLength; index++) { any |= from[index]; all &= from[index]; }
        if (any == 0) continue;
        if ((all & solid) == solid) { memcpy(to, from, RunLength * 4); continue; }
        for (int index = 0; index < RunLength; index++) {
            uint32_t pixel = __builtin_bswap32(from[index]);
            to[index] = __builtin_bswap32(pixel + scalePixel(__builtin_bswap32(to[index]), 255 - (pixel >> 24)));
        }
    }
    for (; x < count; x++) storePixel(destination + (size_t)x * 4, blendOver(loadPixel(source + (size_t)x * 4), loadPixel(destination + (size_t)x * 4)));
}

// A row of a picture at another size over others: every pixel is mixed of four, two from each of
// two rows. `position` and `step` are 16.16 columns. In short runs, first the pixels and then the
// arithmetic, which the compiler does for several at once.
static void scaleRowOver(uint8_t *restrict destination, const uint8_t *restrict upper, const uint8_t *restrict lower, int count,
                         int64_t position, int64_t step, int columns, uint32_t portionY, uint32_t opacity) {
    enum { RunLength = 64 };
    uint32_t *pixels = (uint32_t *)destination;
    const uint32_t *above = (const uint32_t *)upper, *below = (const uint32_t *)lower;
    uint32_t aboveLeft[RunLength], aboveRight[RunLength], belowLeft[RunLength], belowRight[RunLength], portions[RunLength];
    for (int start = 0; start < count; start += RunLength, pixels += RunLength) {
        const int length = count - start < RunLength ? count - start : RunLength;
        for (int index = 0; index < length; index++, position += step) {
            const int64_t inside = position < 0 ? 0 : position;
            int left = (int)(inside >> 16), right = left + 1;
            if (left >= columns) left = columns - 1;
            if (right >= columns) right = columns - 1;
            portions[index] = (uint32_t)(inside >> 8) & 255;
            aboveLeft[index] = above[left]; aboveRight[index] = above[right];
            belowLeft[index] = below[left]; belowRight[index] = below[right];
        }
        for (int index = 0; index < length; index++) {
            uint32_t first = mixColors(__builtin_bswap32(aboveLeft[index]), __builtin_bswap32(aboveRight[index]), portions[index]);
            uint32_t second = mixColors(__builtin_bswap32(belowLeft[index]), __builtin_bswap32(belowRight[index]), portions[index]);
            uint32_t pixel = scalePixel(mixColors(first, second, portionY), opacity);
            pixels[index] = __builtin_bswap32(blendOver(pixel, __builtin_bswap32(pixels[index])));
        }
    }
}

// Whether rows [firstRow, firstRow + rowCount) of a surface, up to `lastByteInRow`, are in memory.
static int surfaceFits(size_t memorySize, uint32_t address, uint32_t bytesPerRow,
                       int32_t firstRow, int32_t rowCount, uint64_t lastByteInRow) {
    if (firstRow < 0 || rowCount <= 0 || lastByteInRow > bytesPerRow) return 0;
    uint64_t end = (uint64_t)address + (uint64_t)bytesPerRow * (uint64_t)(firstRow + rowCount - 1) + lastByteInRow;
    return end <= memorySize;
}

// Draws rows [top, bottom) of a command that has been checked, between two columns of the
// destination. `isApart`: nothing it reads is written by it.
static void drawRows(uint8_t *memory, const PrismCommand *command, int left, int right, int top, int bottom,
                     int radius, uint32_t opacity, int isApart) {
    const uint32_t operation = command->operation, bytesPerRow = command->destinationBytesPerRow;
    const int width = command->destinationWidth, height = command->destinationHeight, skippedColumns = left - command->destinationX;
    uint8_t *destinationSurface = memory + command->destinationAddress;
    const uint8_t *sourceSurface = memory + command->sourceAddress;
    const uint32_t fillColor = scalePixel(command->firstColor, opacity);
    // 16.16 steps through the source, sampled at pixel centres.
    const int64_t stepX = operation == PrismOperationScaleBlend ? ((int64_t)command->sourceWidth << 16) / width : 0;
    const int64_t stepY = operation == PrismOperationScaleBlend ? ((int64_t)command->sourceHeight << 16) / height : 0;

    uint32_t side[SIDE_WIDTH];      // of a shadow
    int hasSide = 0;
    for (int y = top; y < bottom; y++) {
        uint8_t *destination = destinationSurface + (size_t)y * bytesPerRow + (size_t)left * 4;
        const int row = y - command->destinationY;
        const int rowIsRounded = radius > 0 && (row < radius || row >= height - radius);
        switch (operation) {
        case PrismOperationFill:
        case PrismOperationGradientBlend: {
            if (operation == PrismOperationGradientBlend && command->sourceWidth > 0) {
                drawLitRow(destination, command, left - command->destinationX, right - left, row);
                break;
            }
            uint32_t color = fillColor;
            if (operation == PrismOperationGradientBlend) {
                uint32_t portion = height > 1 ? (uint32_t)((uint32_t)row * 255u / (uint32_t)(height - 1)) : 0;
                color = scalePixel(mixColors(command->firstColor, command->secondColor, portion), opacity);
            }
            const int replaces = operation == PrismOperationFill && opacity == 255;
            if (!rowIsRounded && (replaces || color >> 24 == 255)) {
                uint32_t stored = __builtin_bswap32(color);
                uint32_t *pixels = (uint32_t *)destination;
                for (int x = 0; x < right - left; x++) pixels[x] = stored;
            } else {
                for (int x = left; x < right; x++, destination += 4) {
                    uint32_t coverage = rowIsRounded ? cornerCoverage(x - command->destinationX, row, width, height, radius) : 255;
                    if (coverage == 0) continue;
                    uint32_t pixel = coverage == 255 ? color : scalePixel(color, coverage);
                    storePixel(destination, blendOver(pixel, loadPixel(destination)));
                }
            }
            break;
        }
        case PrismOperationCopy:
            memcpy(destination, sourceSurface + (size_t)(command->sourceY + row) * command->sourceBytesPerRow + (size_t)(command->sourceX + skippedColumns) * 4, (size_t)(right - left) * 4);
            break;
        case PrismOperationBlend: {
            const uint8_t *source = sourceSurface + (size_t)(command->sourceY + row) * command->sourceBytesPerRow
                + (size_t)(command->sourceX + skippedColumns) * 4;
            // Within one surface a pixel may be read after it was written: one at a time then.
            const size_t rowBytes = (size_t)(right - left) * 4;
            if (opacity == 255 && !rowIsRounded && (source + rowBytes <= destination || destination + rowBytes <= source)) {
                blendRowOver(destination, source, right - left);
                break;
            }
            for (int x = left; x < right; x++, destination += 4, source += 4) {
                uint32_t pixel = loadPixel(source);
                if (pixel == 0) continue;
                uint32_t strength = opacity;
                if (rowIsRounded) strength = strength * cornerCoverage(x - command->destinationX, row, width, height, radius) / 255;
                if (strength != 255) pixel = scalePixel(pixel, strength);
                storePixel(destination, blendOver(pixel, loadPixel(destination)));
            }
            break;
        }
        case PrismOperationScaleBlend: {
            int64_t positionY = stepY * row + stepY / 2 - 0x8000;
            if (positionY < 0) positionY = 0;
            int upperRow = (int)(positionY >> 16), lowerRow = upperRow + 1;
            uint32_t portionY = (uint32_t)(positionY >> 8) & 255;
            if (upperRow >= command->sourceHeight) upperRow = command->sourceHeight - 1;
            if (lowerRow >= command->sourceHeight) lowerRow = command->sourceHeight - 1;
            const uint8_t *upper = sourceSurface + (size_t)(command->sourceY + upperRow) * command->sourceBytesPerRow + (size_t)command->sourceX * 4;
            const uint8_t *lower = sourceSurface + (size_t)(command->sourceY + lowerRow) * command->sourceBytesPerRow + (size_t)command->sourceX * 4;
            if (isApart && !rowIsRounded) {
                scaleRowOver(destination, upper, lower, right - left, stepX * skippedColumns + stepX / 2 - 0x8000, stepX, command->sourceWidth, portionY, opacity);
                break;
            }
            const int middleEnd = command->destinationX + width - radius < right ? command->destinationX + width - radius : right;
            for (int x = left; x < right; x++, destination += 4) {
                if (isApart && x >= command->destinationX + radius && x < middleEnd) {     // between the corners
                    scaleRowOver(destination, upper, lower, middleEnd - x, stepX * (x - command->destinationX) + stepX / 2 - 0x8000, stepX, command->sourceWidth, portionY, opacity);
                    destination += (size_t)(middleEnd - x - 1) * 4;
                    x = middleEnd - 1;
                    continue;
                }
                int64_t positionX = stepX * (x - command->destinationX) + stepX / 2 - 0x8000;
                if (positionX < 0) positionX = 0;
                int leftColumn = (int)(positionX >> 16), rightColumn = leftColumn + 1;
                uint32_t portionX = (uint32_t)(positionX >> 8) & 255;
                if (leftColumn >= command->sourceWidth) leftColumn = command->sourceWidth - 1;
                if (rightColumn >= command->sourceWidth) rightColumn = command->sourceWidth - 1;
                uint32_t above = mixColors(loadPixel(upper + leftColumn * 4), loadPixel(upper + rightColumn * 4), portionX);
                uint32_t below = mixColors(loadPixel(lower + leftColumn * 4), loadPixel(lower + rightColumn * 4), portionX);
                uint32_t strength = opacity;
                if (rowIsRounded) strength = strength * cornerCoverage(x - command->destinationX, row, width, height, radius) / 255;
                uint32_t pixel = scalePixel(mixColors(above, below, portionY), strength);
                storePixel(destination, blendOver(pixel, loadPixel(destination)));
            }
            break;
        }
        case PrismOperationTintCoverage: {
            const uint8_t *source = sourceSurface + (size_t)(command->sourceY + row) * command->sourceBytesPerRow
                + (size_t)(command->sourceX + skippedColumns);
            for (int x = left; x < right; x++, destination += 4, source++) {
                if (*source == 0) continue;
                storePixel(destination, blendOver(scalePixel(fillColor, *source), loadPixel(destination)));
            }
            break;
        }
        default: { // PrismOperationSoftShadow
            // Between top and bottom all rows are the same, and a narrow one is worked out once.
            if (right - left <= SIDE_WIDTH && row >= radius && row < height - radius) {
                if (!hasSide) for (int x = left; x < right; x++) side[x - left] = scalePixel(fillColor, shadowCoverage(x - command->destinationX, row, width, height, radius));
                hasSide = 1;
                uint32_t *pixels = (uint32_t *)destination;
                for (int x = 0; x < right - left; x++) pixels[x] = __builtin_bswap32(side[x] + scalePixel(__builtin_bswap32(pixels[x]), 255 - (side[x] >> 24)));
                break;
            }
            // Away from the two ends a row is of one strength.
            const int evenStart = command->destinationX + radius, evenEnd = command->destinationX + width - radius;
            const uint32_t evenColor = evenEnd > evenStart ? scalePixel(fillColor, shadowCoverage(radius, row, width, height, radius)) : 0;
            for (int x = left; x < right; x++, destination += 4) {
                if (x == evenStart || (x == left && x > evenStart)) {
                    int count = (evenEnd < right ? evenEnd : right) - x;
                    if (count > 0) {
                        if (evenColor) blendColorOver(destination, count, evenColor);
                        x += count - 1;
                        destination += (size_t)(count - 1) * 4;
                        continue;
                    }
                }
                uint32_t coverage = shadowCoverage(x - command->destinationX, row, width, height, radius);
                if (coverage == 0) continue;
                storePixel(destination, blendOver(scalePixel(fillColor, coverage), loadPixel(destination)));
            }
            break;
        }
        }
    }
}

#ifndef __APPLE__
typedef struct { uint8_t *memory; const PrismCommand *command; int left, right, top, bottom, radius, count; uint32_t opacity; } Bands;
static void drawBand(void *context, int band) {
    const Bands *all = context;
    const int rows = all->bottom - all->top;
    drawRows(all->memory, all->command, all->left, all->right, all->top + rows * band / all->count, all->top + rows * (band + 1) / all->count, all->radius, all->opacity, 1);
}
#endif

int prismExecute(uint8_t *memory, size_t memorySize, const PrismCommand *command,
                 size_t *firstChangedByte, size_t *changedByteCount) {
    *firstChangedByte = 0;
    *changedByteCount = 0;
    const uint32_t operation = command->operation;
    if (operation < PrismOperationFill || operation > PrismOperationSoftShadow) return 0;
    const int width = command->destinationWidth, height = command->destinationHeight;
    if (width <= 0 || height <= 0 || command->clipWidth <= 0 || command->clipHeight <= 0) return 1;

    // The visible part, in destination coordinates.
    int left = command->destinationX > command->clipX ? command->destinationX : command->clipX;
    int top = command->destinationY > command->clipY ? command->destinationY : command->clipY;
    int right = command->destinationX + width, bottom = command->destinationY + height;
    if (right > command->clipX + command->clipWidth) right = command->clipX + command->clipWidth;
    if (bottom > command->clipY + command->clipHeight) bottom = command->clipY + command->clipHeight;
    if (left >= right || top >= bottom) return 1;
    if (left < 0 || !surfaceFits(memorySize, command->destinationAddress, command->destinationBytesPerRow,
                                 top, bottom - top, (uint64_t)right * 4)) return 0;

    const int usesSource = operation == PrismOperationCopy || operation == PrismOperationBlend
        || operation == PrismOperationScaleBlend || operation == PrismOperationTintCoverage;
    const int sourcePixelBytes = operation == PrismOperationTintCoverage ? 1 : 4;
    const int scales = operation == PrismOperationScaleBlend;
    const int skippedColumns = left - command->destinationX, skippedRows = top - command->destinationY;
    if (usesSource) {
        int firstColumn = command->sourceX, firstRow = command->sourceY, rows = command->sourceHeight, columns = command->sourceWidth;
        if (!scales) { firstColumn += skippedColumns; firstRow += skippedRows; rows = bottom - top; columns = right - left; }
        if (firstColumn < 0 || columns <= 0 || !surfaceFits(memorySize, command->sourceAddress, command->sourceBytesPerRow,
                                            firstRow, rows, (uint64_t)(firstColumn + columns) * sourcePixelBytes)) return 0;
    }

    int radius = (int)(command->cornerRadius > 4096 ? 4096 : command->cornerRadius);
    int largestRadius = (width < height ? width : height) / 2;
    if (radius > largestRadius) radius = largestRadius;
    if (operation == PrismOperationSoftShadow && radius < 1) radius = 1;
    const uint32_t opacity = command->opacity > 255 ? 255 : command->opacity;
    const uint32_t bytesPerRow = command->destinationBytesPerRow;
    *firstChangedByte = command->destinationAddress + (size_t)top * bytesPerRow + (size_t)left * 4;
    *changedByteCount = (size_t)(bottom - top - 1) * bytesPerRow + (size_t)(right - left) * 4;

    int isApart = 1;
    if (usesSource) {
        const int firstRow = command->sourceY + (scales ? 0 : skippedRows), rows = scales ? command->sourceHeight : bottom - top;
        const size_t start = command->sourceAddress + (size_t)firstRow * command->sourceBytesPerRow, end = start + (size_t)rows * command->sourceBytesPerRow;
        isApart = end <= *firstChangedByte || *firstChangedByte + *changedByteCount <= start;
    }

    // Large pictures are drawn by several processors, a band of rows each.
    const size_t pixelCount = (size_t)(right - left) * (size_t)(bottom - top);
    // A copy waits for memory, not for a processor: for a few MB waking others takes longer.
#ifdef __APPLE__
    const size_t smallest = (operation == PrismOperationCopy ? 64 : 4) * PIXELS_IN_BAND;
#else       // on slower processors sooner, but for what is only written
    const size_t smallest = (operation <= PrismOperationCopy ? 8 : 2) * PIXELS_IN_BAND;
#endif
    const int bandCount = pixelCount < smallest || !isApart ? 1 : pixelCount / PIXELS_IN_BAND > LARGEST_BAND_COUNT ? LARGEST_BAND_COUNT : (int)(pixelCount / PIXELS_IN_BAND);
    if (bandCount > 1) {
#ifdef __APPLE__
        const int rows = bottom - top;
        dispatch_apply((size_t)bandCount, DISPATCH_APPLY_AUTO, ^(size_t band) {
            drawRows(memory, command, left, right, top + (int)((int64_t)rows * (int64_t)band / bandCount), top + (int)((int64_t)rows * (int64_t)(band + 1) / bandCount), radius, opacity, 1);
        });
#else
        Bands bands = { memory, command, left, right, top, bottom, radius, bandCount, opacity };
        prismDoBands(drawBand, &bands, bandCount);
#endif
        return 1;
    }

    if (operation == PrismOperationCopy) {     // may be within one surface
        const uint8_t *sourceSurface = memory + command->sourceAddress;
        uint8_t *destinationSurface = memory + command->destinationAddress;
        size_t rowBytes = (size_t)(right - left) * 4;
        int rows = bottom - top;
        const uint8_t *source = sourceSurface + (size_t)(command->sourceY + skippedRows) * command->sourceBytesPerRow
            + (size_t)(command->sourceX + skippedColumns) * 4;
        uint8_t *destination = destinationSurface + (size_t)top * bytesPerRow + (size_t)left * 4;
        int backwards = source < destination;
        for (int step = 0; step < rows; step++) {
            size_t row = (size_t)(backwards ? rows - 1 - step : step);
            memmove(destination + row * bytesPerRow, source + row * command->sourceBytesPerRow, rowBytes);
        }
        return 1;
    }

    drawRows(memory, command, left, right, top, bottom, radius, opacity, isApart);
    return 1;
}
