// Whether the computer draws lists as the processor's own code (Sources/Mach5Raster) does: many of any commands, each kind by itself
// and then all in long lists. A pixel may be off by 2 where a root is taken, and by more only where that was drawn over again.
// Says how many are, and how long lists took.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "X51.h"
static float rootOf(float value) { return (float)sqrt(value); }
static float lesserOf(float one, float other) { return one < other ? one : other; }
static float greaterOf(float one, float other) { return one > other ? one : other; }
#define __builtin_sqrtf rootOf
#define __builtin_fminf lesserOf
#define __builtin_fmaxf greaterOf
#include "../../Sources/Mach5Raster/Mach5Raster.c"
void prismDoBands(PrismBandWork *work, void *context, int count) { for (int band = 0; band < count; band++) work(context, band); }

#define WIDTH 512
#define HEIGHT 384
static int width = 512, row = 512 * 4;  // of the pictures; so many bytes as with the largest
#define BYTES (WIDTH * 4 * HEIGHT)
#define MOST 60
static uint32_t shares[3];              // two pictures, and coverage
static uint8_t *there[3], *here;        // `here`: the same three, one behind the other
static uint32_t seed = 12345;
static int some(int most) { seed = seed * 1664525u + 1013904223u; return (int)((seed >> 8) % (uint32_t)most); }
static uint32_t someColor(void) { uint32_t alpha = some(3) ? (uint32_t)some(256) : 255, color = alpha << 24; for (int shift = 0; shift < 24; shift += 8) color |= (uint32_t)some((int)alpha + 1) << shift; return color; }

static void begin(void) {
    for (int which = 0; which < 3; which++) for (int at = 0; at < BYTES; at += 4) {
        uint32_t color = some(8) ? someColor() : 0;
        there[which][at] = (uint8_t)(color >> 24); there[which][at + 1] = (uint8_t)(color >> 16); there[which][at + 2] = (uint8_t)(color >> 8); there[which][at + 3] = (uint8_t)color;
    }
    for (int which = 0; which < 3; which++) memcpy(here + which * BYTES, there[which], BYTES);
}
static struct X51DrawCommand someCommand(int operation, int isApart) {
    struct X51DrawCommand one;
    int to = some(2), from = isApart ? !to : some(2);
    memset(&one, 0, sizeof one);
    one.operation = (uint32_t)operation;
    one.destinationShare = shares[to]; one.destinationBytesPerRow = (uint32_t)row;
    one.destinationWidth = (int16_t)(1 + some(some(2) ? 40 : 400)); one.destinationHeight = (int16_t)(1 + some(some(2) ? 40 : 300));
    one.destinationX = (int16_t)(some(width + 60) - 60); one.destinationY = (int16_t)(some(HEIGHT + 60) - 60);
    if (one.destinationWidth > width) one.destinationWidth = (int16_t)width;
    one.clipX = (int16_t)(some(2) ? 0 : some(width / 5)); one.clipY = (int16_t)some(100); one.clipWidth = (int16_t)(width - (some(2) ? 0 : some(width / 5)) - one.clipX); one.clipHeight = (int16_t)(HEIGHT - some(100) - one.clipY);
    one.firstColor = someColor(); one.secondColor = someColor();
    one.opacity = some(2) ? 255 : (uint32_t)some(256);
    one.cornerRadius = some(2) ? 0 : (uint32_t)some(50);
    if (operation == X51DrawGradient && some(2)) { one.sourceWidth = (int16_t)(1 + some(300)); one.sourceX = (int16_t)some(200); one.sourceY = (int16_t)some(200); one.firstColor |= 0xFF000000; one.secondColor |= 0xFF000000; }
    else if (operation == X51DrawTintCoverage) { one.sourceShare = shares[2]; one.sourceBytesPerRow = 700 + (uint32_t)some(9); one.sourceX = (int16_t)some(200); one.sourceY = (int16_t)some(100); }
    else if (operation == X51DrawCopy || operation == X51DrawBlend || operation == X51DrawScaleBlend) {
        one.sourceShare = shares[from]; one.sourceBytesPerRow = (uint32_t)row;
        one.sourceWidth = operation == X51DrawScaleBlend ? (int16_t)(1 + some(width < 300 ? width : 300)) : one.destinationWidth; one.sourceHeight = operation == X51DrawScaleBlend ? (int16_t)(1 + some(200)) : one.destinationHeight;
        one.sourceX = (int16_t)(width > one.sourceWidth ? some(width - one.sourceWidth) : 0); one.sourceY = (int16_t)some(HEIGHT - one.sourceHeight);
    }
    return one;
}
static int placeOf(uint32_t share) { return share == shares[0] ? 0 : share == shares[1] ? BYTES : 2 * BYTES; }
static void drawHere(const struct X51DrawCommand *one) {
    PrismCommand own;
    size_t first, count;
    memset(&own, 0, sizeof own);
    own.operation = one->operation; own.destinationAddress = (uint32_t)placeOf(one->destinationShare); own.destinationBytesPerRow = one->destinationBytesPerRow;
    own.destinationX = one->destinationX; own.destinationY = one->destinationY; own.destinationWidth = one->destinationWidth; own.destinationHeight = one->destinationHeight;
    own.sourceAddress = one->sourceShare ? (uint32_t)placeOf(one->sourceShare) : 0; own.sourceBytesPerRow = one->sourceBytesPerRow; own.sourceX = one->sourceX; own.sourceY = one->sourceY; own.sourceWidth = one->sourceWidth; own.sourceHeight = one->sourceHeight;
    own.firstColor = one->firstColor; own.secondColor = one->secondColor; own.opacity = one->opacity; own.cornerRadius = one->cornerRadius;
    own.clipX = one->clipX; own.clipY = one->clipY; own.clipWidth = one->clipWidth; own.clipHeight = one->clipHeight;
    if (!prismExecute(here, 3 * BYTES, &own, &first, &count)) printf("DIFF the processor does not draw this\n");
}
static int compare(const char *name, int lists, int allowed) {
    int slight = 0, wrong = 0, worst = 0, at = -1;
    for (int which = 0; which < 2; which++) for (int byte = 0; byte < BYTES; byte += 4) {
        int most = 0;
        for (int part = 0; part < 4; part++) { int off = abs(there[which][byte + part] - here[which * BYTES + byte + part]); if (off > most) most = off; }
        if (most > worst) { worst = most; at = byte / 4; }
        slight += most > 0; wrong += most > allowed;
    }
    printf("%s %s: %d lists; %d pixels differ, %d by more than %d, at most %d", wrong ? "DIFF" : "right", name, lists, slight, wrong, allowed, worst);
    if (at >= 0) printf(" (at %d, %d)", at % width, at / width);
    printf("\n");
    return wrong;
}

int main(void) {
    static const char *const names[] = { "", "fill", "copy", "blend", "scaled", "gradient", "letters", "shadow" };
    static struct X51DrawCommand list[MOST];
    for (int which = 0; which < 3; which++) if (!(there[which] = x51CreateShare(BYTES, X51ShareVideo, &shares[which]))) { printf("DIFF no memory\n"); return 1; }
    here = malloc(3 * BYTES);
    for (int operation = X51DrawFill; operation <= X51DrawShadow; operation++) {
        begin();
        for (int turn = 0; turn < 40; turn++) { list[0] = someCommand(operation, 1); if (x51Draw(list, 1) < 0) printf("DIFF not drawn\n"); drawHere(&list[0]); }
        compare(names[operation], 40, 2);
    }
    begin();
    for (int turn = 0; turn < 60; turn++) {
        int count = 1 + some(MOST);
        for (int index = 0; index < count; index++) { list[index] = someCommand(1 + some(7), 0); drawHere(&list[index]); }
        if (x51Draw(list, (uint32_t)count) < 0) printf("DIFF not drawn\n");
    }
    compare("all kinds in long lists", 60, 6);
    static const int widths[] = { 511, 510, 509, 508, 500, 474, 230, 125 };
    for (size_t which = 0; which < sizeof widths / sizeof *widths; which++) {
        width = widths[which]; row = width * 4;
        char name[40];
        snprintf(name, sizeof name, "rows of %d", width);
        begin();
        for (int turn = 0; turn < 40; turn++) {
            int count = 1 + some(MOST);
            for (int index = 0; index < count; index++) { list[index] = someCommand(1 + some(7), 0); drawHere(&list[index]); }
            if (x51Draw(list, (uint32_t)count) < 0) printf("DIFF not drawn\n");
        }
        compare(name, 40, 6);
    }
    width = 512; row = 2048;
    begin();
    uint32_t start = x51Milliseconds();
    for (int turn = 0; turn < 500; turn++) { list[0] = someCommand(X51DrawBlend, 1); list[0].destinationX = list[0].destinationY = 10; list[0].destinationWidth = list[0].destinationHeight = 20; list[0].sourceX = list[0].sourceY = 0; x51Draw(list, 1); }
    printf("a small list: %u us\n", (unsigned)((x51Milliseconds() - start) * 1000 / 500));
    printf("chipdraw done\n");
    return 0;
}
