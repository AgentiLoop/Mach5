// How GlCard.c gets at Facet, the computer's part that draws in space: Main.c has it from the
// kernel, and where nobody sets cardHost everything is drawn by the processor.
#ifndef CARD_HOST_H
#define CARD_HOST_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *memory;                // for commands and what belongs to them; there once it is open
    size_t size;
    int (*open)(void);              // 0: there is none
    int (*run)(uint32_t byteCount, uint32_t commandBytes);      // 0: something was not done
    void (*forget)(void *memory, size_t byteCount);             // nobody needs what is in there any more; or NULL
    uint8_t *aim;                   // the memory of a window, which Facet can draw in itself; or NULL
    size_t aimBytes;
    int isDirect;                   // this program has the GPU itself (GpuCard.c): it only draws for canvases, and keeps halves of floats
    int (*canDraw)(const void *command);        // whether it can do this FacetDrawCommand, after all that was run before; or NULL: it can
} CardHost;
extern const CardHost *cardHost;
int openGpu(CardHost *host);        // GpuCard.c: the Raspberry Pi 5's GPU instead of Facet. 0: it is not there

// A picture that is on Facet too.
typedef struct { uint32_t name; int width, height; } CardPicture;      // name 0: it is not
int hasCard(void);
int sendToCard(CardPicture *there, const uint32_t *pixels, size_t rowPixels, int width, int height, int first, int end);     // these rows of it, or all if it was not there; 0: it cannot be there
void forgetCardPicture(CardPicture *there);

#endif
