// The Graphics Synthesizer: its registers, its 4 MB, and what goes in and out of them. What it draws is given to a drawer as points,
// lines, triangles and rectangles: in X51 that is GsDraw.c, on Facet3D; Tests/PS2/raster.c is one that is slow and exact.
#ifndef GS_H
#define GS_H

#include <stdint.h>

#define GS_MEMORY (4u << 20)
#define GS_PAGES 512u                   // of 8 KB

enum { Ct32 = 0x00, Ct24 = 0x01, Ct16 = 0x02, Ct16S = 0x0A, T8 = 0x13, T4 = 0x14, T8H = 0x1B, T4HL = 0x24, T4HH = 0x2C, Z32 = 0x30, Z24 = 0x31, Z16 = 0x32, Z16S = 0x3A };

typedef struct { float x, y; uint32_t z; uint8_t color[4]; float s, t, q, u, v; uint8_t fog; } GsVertex;   // color: red, green, blue, and alpha, of which 128 is all; u and v in pixels
typedef struct { uint64_t tex0, clamp, tex1, small[2], offset, scissor, alpha, test, fixes, frame, depth; } GsContext;
typedef struct { uint32_t at, width, format; int x, y, across, down; } GsArea;      // at: in 256 bytes; width: in 64 pixels

typedef struct Gs Gs;
typedef struct GsQueue GsQueue;
typedef struct {
    void *context;
    void (*draw)(Gs *gs, void *context, int corners, const GsVertex *vertices, int isRectangle);
    void (*settle)(Gs *gs, void *context, const GsArea *area, int isWritten);      // the memory there has to be right now; and it is going to be changed
    void (*show)(Gs *gs, void *context);        // a field is over
} GsDrawer;

struct Gs {
    uint8_t *memory;
    uint32_t versions[GS_PAGES];        // one more with each change of a page
    GsDrawer drawer;
    GsContext contexts[2];
    uint64_t primitive, mode, ownMode, textureAlpha, tableOffset, fogColor, dither, ditherMatrix, clamps, checksAlpha, color, place, coordinates;     // clamps: COLCLAMP; checksAlpha: PABE
    uint32_t fog;
    GsVertex queue[3];
    int queued;
    uint16_t table[512];                // the color table that textures use now: low halves, high halves
    uint32_t tableVersion, tableBases[2];
    uint64_t copyPlace, copyFrom, copySize, copyWay;      // BITBLTBUF, TRXPOS, TRXREG, TRXDIR
    int copyX, copyY, isCopying;
    uint8_t rest[16]; uint32_t restCount;       // of a pixel that is not whole yet

    // What the main processor sees.
    uint64_t display[15];               // PMODE to BGCOLOR
    uint64_t showing[15];               // as they were for the field that is shown
    GsQueue *worker;                    // NULL: whoever has something for it does it
    volatile uint32_t heldUp;           // fields that had to wait until earlier ones were drawn
    GsQueue *front;                     // before that, a thread that has the larger vector unit, which also draws; NULL: likewise
    void (*unit)(void *board, const uint32_t *words, uint32_t count);       // what it does with those for the VIF
    uint64_t status, mask, bus, labels;
    void (*interrupt)(void *board);
    void *board;
    uint32_t drawn;                     // primitives, since it was made
};

int gsOpen(Gs *gs);
void gsClose(Gs *gs);
void gsReset(Gs *gs);
void gsWrite(Gs *gs, uint32_t number, uint64_t value);          // a register, but not one of these:
void gsSignal(Gs *gs, uint32_t number, uint64_t value);         // 0x60 to 0x62, SIGNAL, FINISH and LABEL, which are for the main processor
void gsPacked(Gs *gs, uint32_t number, const uint64_t value[2]);
void gsImage(Gs *gs, const uint8_t *bytes, uint32_t count);     // pixels for its memory
void gsDownload(Gs *gs, uint8_t *bytes, uint32_t count);        // and out of it
uint64_t gsReadControl(Gs *gs, uint32_t address);
void gsWriteControl(Gs *gs, uint32_t address, uint64_t value);

// The same as what the GIF has: GsStart is the beginning of a packet (value: PRIM, and bit 63 if there is one), then its registers, with
// their names, from the name-th on, or an image. GsQueue.c.
enum { GsSkip, GsStart, GsPackedRun, GsListRun, GsImageRun, GsShowField, GsUnitWords };
typedef struct { uint32_t kind, quads, name, nameCount; uint64_t names, value; } GsRecord;      // value: of a list, how many registers; for the unit, how many words
void gsDo(Gs *gs, const GsRecord *record, const uint8_t *data);
void gsPass(Gs *gs, const GsRecord *record, const uint8_t *data);       // the same from the vector unit's side
void gsLateSignal(Gs *gs, uint32_t number, uint64_t value);             // gsSignal from there; the main processor's side hears it with gsHearSignals
void gsHearSignals(Gs *gs);
void gsShowField(Gs *gs);
void gsWake(Gs *gs);                    // the threads begin with what there is; gsDo alone only says so now and then
void gsFinish(Gs *gs);                  // all of that is done
int gsStartThreads(Gs *gs, int count);  // 1 or 2, which do it from now on; 0: they could not be made
void gsStopThreads(Gs *gs);

uint64_t gsMode(const Gs *gs);          // PRIM, or PRMODE where that counts
static inline const GsContext *gsNow(const Gs *gs) { return &gs->contexts[gsMode(gs) >> 9 & 1]; }
uint32_t gsPixel(const Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t x, uint32_t y);
void gsPixels(const Gs *gs, const GsArea *area, uint32_t *values);       // as gsPixel says them, line by line
void gsSetPixel(Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t x, uint32_t y, uint32_t value);
uint32_t gsColor(uint32_t format, uint32_t value, uint64_t textureAlpha);       // a pixel as red, green, blue, alpha from the lowest byte on
uint32_t gsUncolor(uint32_t format, uint32_t color);
void gsTexture(const Gs *gs, uint64_t tex0, uint32_t width, uint32_t height, uint32_t *colors);
uint64_t gsContent(const Gs *gs, uint32_t at, uint32_t width, uint32_t format, uint32_t across, uint32_t down);      // a sum of what is there
int gsPages(const GsArea *area, uint32_t *first);       // how many pages it is in, from which on
int gsBits(uint32_t format);
#define GS_BLOCKS 32u                   // in a page, of 256 bytes
void gsBlockSize(uint32_t format, uint32_t *across, uint32_t *down);       // in pixels
uint32_t gsBlock(const GsArea *area, uint32_t x, uint32_t y);       // in which one a pixel is, of all

// What is shown: circuit 0 or 1. 0: it is off.
typedef struct { uint32_t at, width, format, x, y, across, down; int left, top; } GsShown;       // at: in 256 bytes; left and top: on the screen, in pixels of its own
int gsShown(const Gs *gs, int circuit, GsShown *shown);
#endif
