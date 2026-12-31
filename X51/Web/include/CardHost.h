// How GlCard.c gets at Facet, the computer's part that draws in space: CardHost.c has it from the
// kernel, and where nobody sets cardHost everything is drawn by the processor.
#ifndef CARD_HOST_H
#define CARD_HOST_H

#include <stddef.h>
#include <stdint.h>

#define OVER_CELL 64
#define OVER_CELLS 128                // of them in a row, and rows

typedef struct {
    uint8_t *memory;                // for commands and what belongs to them; there once it is open
    size_t size;
    int (*open)(void);              // 0: there is none
    int (*run)(uint32_t byteCount, uint32_t commandBytes);      // 0: something was not done
    void (*forget)(void *memory, size_t byteCount);             // nobody needs what is in there any more; or NULL
    uint8_t *aim;                   // the memory of a window, which Facet can draw in itself; or NULL
    size_t aimBytes;
    int isDirect;                   // this program has the GPU itself (GpuCard.c): it only draws for canvases, and keeps halves of floats
    int canCopy;                                // it knows FacetCopy
    int canCount;                               // it knows FacetCountNext
    int showsLater;                             // a canvas may still be on its way into the aim when it is said to be done,
    int (*awaitCanvas)(void);                    // until this has been called; it says whether there was one
    uint8_t *(*makeOver)(size_t byteCount);     // so much memory it can read while it shows a canvas, `over`, instead of what it was; NULL: there is none
    uint8_t *over;
    const uint8_t (*overCells)[OVER_CELLS]; // for each OVER_CELL pixels both ways, rows first: 0 where nothing is above the canvas; NULL: not known
    int (*putOver)(int width, int height, const int part[4]);   // from left and top to right and bottom of it something is another now; all of it the first time. NULL: that need not be said. 0: it cannot be shown
    // A canvas on the GPU is as it will be shown: its pass can begin while the page still paints what is above it. NULL: that is not done.
    void (*beginCanvas)(uint32_t name);
    int (*canDraw)(const void *command);        // whether it can do this FacetDrawCommand, after all that was run before; or NULL: it can
    const char *name;               // as OpenGL says it; or NULL
    // Moves what is in a picture in the aim up by so many rows, or down if that is negative. The rows that come free stay as they were. 0: it
    // has to be done here. NULL: the GPU does not do that.
    int (*moveRows)(void *pixels, uint32_t bytesPerRow, int width, int height, int rows);
} CardHost;
extern const CardHost *cardHost;
int openGpu(CardHost *host);        // GpuCard.c: the Raspberry Pi 5's GPU instead of Facet. 0: it is not there
int openAgx(CardHost *host);        // AgxCard.c: the same of Apple's M1

// CardHost.c, in X51: whatever the computer has, from the first drawing on. X51_NO_FACET in the environment: nothing.
void useFacet(void);
int presentationFacet(void);        // borrowed descriptor of the already-open Facet context, or -1; never opens or waits
extern CardHost facet;
extern uint32_t facetAim;           // the share of the window that `aim` is

// A picture that is on Facet too.
typedef struct { uint32_t name; int width, height; } CardPicture;      // name 0: it is not
int hasCard(void);
uint32_t reserveCardNames(uint32_t count); // browser thread only; unused consecutive names on an already-open card, or 0; never opens or waits
int sendToCard(CardPicture *there, const uint32_t *pixels, size_t rowPixels, int width, int height, int first, int end);     // these rows of it, or all if it was not there; 0: it cannot be there
int takeCardPicture(uint32_t name, uint32_t *pixels, int width, int height); // opaque texture readback into numeric ARGB pixels; 0 on failure
void forgetCardPicture(CardPicture *there);

#endif
