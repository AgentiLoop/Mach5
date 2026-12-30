// Facet3D: X51's own way to draw in space, straight to Facet: the Mac's GPU under a Mach5, or the Raspberry Pi 5's. There is no OpenGL
// in between, and nothing of it to be found out at each draw: what draws have in common is a state that is made once. It is made for
// emulators: one thread says what is to be drawn, another draws it, and a third may show it.
// Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
//
//   Facet3D *space = f3Open(640, 480, 1, F3Smooth);
//   F3Program program = f3MakeProgram(space, &(F3ProgramDescription){ .corners = ..., .pixels = ..., .blocks = { "Frame" }, .textures = { "picture" } }, problem, sizeof problem);
//   F3State state = f3MakeState(space, &(F3StateDescription){ .program = program, .depthTest = F3Less, .writesDepth = 1, ... });
//   each picture:
//       f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .depth = 1 });
//       Corner *corners = f3Stream(space, 3, sizeof *corners, &first);  ... fill them in ...
//       f3Draw(space, &(F3Draw){ .state = state, .streams = { F3StreamBuffer }, .first = first, .count = 3, .blocks = { &frame } });
//       f3HandOver(space);
//   and whoever has the window: placeSurface(X51DrawCopy, f3Show(space, 0), &window->surface, 0, 0);
//
// Shaders are GLSL ES 3.00. All uniforms but samplers are in blocks with layout(std140), and attributes have layout(location = n).
// Places are as in OpenGL: up is more, depths go from -1 to 1. It needs an Arm64 computer with a GPU: there is no drawing by the processor.
//
// One thread at a time says what is drawn; f3Show may be another's.
#ifndef FACET3D_H
#define FACET3D_H

#include <stddef.h>
#include "Drawing.h"

typedef struct Facet3D Facet3D;
typedef uint32_t F3Buffer, F3Texture, F3Program, F3State;      // 0: none

#define F3_ATTRIBUTES 16
#define F3_STREAMS 4                // buffers that corners come from
#define F3_TEXTURES 8
#define F3_BLOCKS 4
#define F3StreamBuffer 0xFFFFFFFFu  // the picture's own, which f3Stream gives room in

// MARK: - The picture

enum { F3Smooth = 1, F3Stencil = 2, F3Kept = 4 };     // F3Smooth: four samples to a pixel; F3Kept: a picture begins with what the one before was
// In points, with `scale` pixels to one. There is always a depth. NULL: this computer has no GPU for it, or no memory.
Facet3D *f3Open(int width, int height, int scale, unsigned options);
void f3Close(Facet3D *space);       // with all that was made in it
int f3Resize(Facet3D *space, int width, int height, int scale);        // 0: there is no memory, and it stays as it was. It waits for what is still drawn
void f3SetSmooth(Facet3D *space, int isSmooth);        // F3Smooth from now on, or not. Before anything is drawn into a picture: what is in it is lost, also with F3Kept

// The picture is said. It goes to the thread that draws, and the next one begins; it only waits if two are waiting already.
void f3HandOver(Facet3D *space);
// The newest picture that is finished, or NULL if there never was one; waits: all that were handed over have to be. It stays as it is until the next f3Show.
const Surface *f3Show(Facet3D *space, int waits);
// `finished` is called by the thread that draws after each picture; it should only wake somebody up. NULL: nobody.
void f3Tell(Facet3D *space, void (*finished)(void *context), void *context);

// Pictures straight into the surfaces that a window shows, so that nobody has to copy them. A surface that was given belongs to `space`, until f3Take
// gives it back with a picture in its middle, the oldest one that is finished; what is around that is not touched. While none is free the
// oldest finished one is drawn over, or else the picture is one for f3Show.
#define F3_GIVEN 8
int f3Give(Facet3D *space, const Surface *surface);         // 0: there are too many
int f3Take(Facet3D *space, Surface *surface);               // 0: none is finished
int f3TakeBack(Facet3D *space, Surface surfaces[F3_GIVEN]);     // all of them, and how many; from then on pictures are for f3Show again, which has none before the next one
typedef struct { uint32_t pictures, draws, merged, failed; uint64_t drawingMicroseconds; } F3Report;     // since f3Open; merged: draws that were done together with the one before; failed: runs of which something was not done, and draws without a state or a block that their program has
F3Report f3Report(Facet3D *space);

// MARK: - What there is

F3Buffer f3MakeBuffer(Facet3D *space, const void *bytes, uint32_t byteCount);
void f3ChangeBuffer(Facet3D *space, F3Buffer buffer, const void *bytes, uint32_t byteCount);        // all of it, also to another size; draws before it still have the old one
void f3ForgetBuffer(Facet3D *space, F3Buffer buffer);

enum F3Format { F3Bytes = 1, F3CurvedBytes, F3Floats, F3Depth = 5, F3DepthStencil };       // red, green, blue, alpha, in bytes, or in floats of 32 bits; curved: sRGB
enum F3Shape { F3Flat, F3Cube, F3Layers = 3 };
typedef struct { int width, height, layers, levels; enum F3Format format; enum F3Shape shape; } F3TextureDescription;      // layers and levels 0: 1. A cube's sides are its layers
F3Texture f3MakeTexture(Facet3D *space, const F3TextureDescription *description);
void f3PutTexels(Facet3D *space, F3Texture texture, int level, int layer, int firstRow, int rowCount, const void *texels);    // whole rows without gaps; row 0 is where a texture's second coordinate is 0
void f3ForgetTexture(Facet3D *space, F3Texture texture);
// What is in it after all that was said until now, a whole level. It waits for the GPU. 0: it could not be had. What f3Stream gave before is used up then.
int f3TakeTexels(Facet3D *space, F3Texture texture, int level, int layer, void *texels);

typedef struct { const char *corners, *pixels; const char *blocks[F3_BLOCKS], *textures[F3_TEXTURES]; int isSorted; } F3ProgramDescription;      // the names of blocks and samplers, in the order in which draws give them; isSorted: for f3Sort, too, with a texture less
F3Program f3MakeProgram(Facet3D *space, const F3ProgramDescription *description, char *problem, size_t room);      // 0: `problem` says why
void f3ForgetProgram(Facet3D *space, F3Program program);

enum F3Kind { F3Float, F3HalfFloat, F3Byte, F3UnsignedByte, F3Short, F3UnsignedShort, F3Int, F3UnsignedInt, F3Packed, F3UnsignedPacked };      // packed: 10, 10, 10 and 2 bits
typedef struct { uint8_t stream, location, size, isNormal, isWhole; enum F3Kind kind; uint32_t offset; } F3Attribute;     // size: how many numbers, 1 to 4; isNormal: whole numbers become -1 to 1 or 0 to 1; isWhole: they stay whole
enum F3Mode { F3Triangles, F3Strip, F3Fan, F3Lines, F3LineStrip, F3Points };
enum F3Test { F3NoTest, F3Never, F3Less, F3Equal, F3LessEqual, F3Greater, F3NotEqual, F3GreaterEqual, F3Always };
enum F3Factor { F3Zero, F3One, F3SourceColor, F3OtherSourceColor, F3SourceAlpha, F3OtherSourceAlpha, F3AimAlpha, F3OtherAimAlpha, F3AimColor, F3OtherAimColor, F3SourceAlphaSaturated };      // other: 1 - that
enum F3Equation { F3Add, F3Subtract, F3SubtractReversed, F3Least, F3Most };
enum F3Change { F3Keep, F3SetZero, F3Replace, F3Increase, F3Decrease, F3Invert, F3IncreaseWrap, F3DecreaseWrap };
enum F3Cull { F3CullNone, F3CullBack, F3CullFront };       // the front is where the corners go round against the clock
enum F3Wrap { F3Repeat, F3Clamp, F3Mirror };
enum F3Levels { F3OneLevel, F3NearestLevel, F3SmoothLevels };
typedef struct { int isSmooth; enum F3Levels levels; enum F3Wrap across, down; enum F3Test compares; } F3Look;      // of a texture; compares: for a shadow sampler
typedef struct { enum F3Test test; uint8_t reference, reads, writes; enum F3Change fails, depthFails, passes; } F3StencilSide;
// All zeros is what is wanted most, where there is a choice.
typedef struct {
    F3Program program;
    enum F3Mode mode;
    F3Attribute attributes[F3_ATTRIBUTES];
    int attributeCount;
    struct { uint32_t stride; int isPerCopy; } streams[F3_STREAMS];
    F3Look looks[F3_TEXTURES];
    enum F3Test depthTest;
    int writesDepth;
    enum F3Cull culls;
    int blends;
    struct { enum F3Factor source, aim; enum F3Equation equation; } color, alpha;
    int leavesColors;               // bits: 1 red, 2 green, 4 blue, 8 alpha are not written
    int hasStencil;
    F3StencilSide front, back;
    float offsetFactor, offsetUnits;    // of depths
} F3StateDescription;
F3State f3MakeState(Facet3D *space, const F3StateDescription *description);        // 0: it makes no sense
void f3ForgetState(Facet3D *space, F3State state);

// MARK: - Drawing

enum { F3ClearColor = 1, F3ClearDepth = 2, F3ClearStencil = 4 };
// Where draws go from now on: with both textures 0 the picture itself, which is what each picture begins with. viewport: left, bottom, width
// and height, or all 0: all of it.
typedef struct { F3Texture color, depthTexture; int level, layer; unsigned clears; float clearColor[4], depth; int stencil, viewport[4]; } F3Target;
void f3Target(Facet3D *space, const F3Target *target);

// Room for so many corners of `stride` bytes, to be filled in before the next f3HandOver; the first one's number, as F3Draw wants it, for a
// state whose stream has that stride. Several of these one after the other lie one after the other. NULL: there is no memory.
void *f3Stream(Facet3D *space, uint32_t count, uint32_t stride, uint32_t *first);

typedef struct {
    F3State state;
    F3Buffer streams[F3_STREAMS];
    uint32_t offsets[F3_STREAMS];
    F3Buffer indices;               // 0: the corners in their order
    int hasWideIndices;             // of 32 bits, not 16. The largest there can be ends a strip or a fan
    uint32_t indexOffset;           // in bytes
    uint32_t first, count, copies;  // copies 0: 1
    F3Texture textures[F3_TEXTURES];
    const void *blocks[F3_BLOCKS];  // as large as the program says; they are copied
    int area[4];                    // left, bottom, right and top: nothing is drawn outside; all 0: everywhere
} F3Draw;
// Draws of the same with other corners, or indices, that follow the ones before, triangles, lines or points, become one.
void f3Draw(Facet3D *space, const F3Draw *draw);

// What can be seen through: from here on draws are kept, and with f3Sort(space, 0), or another target, or the end of the picture, they are
// drawn so that at every pixel they come from back to front, whatever their order was. Where some are equally deep, their order counts. layers:
// how many behind each other are sorted, up to 32; if there are more at a pixel, the nearest ones come last, in the order of the draws.
// Each layer costs that everything is drawn twice more. The programs need isSorted. What is nearer has a lesser depth: of a state's tests
// only that is done, against the target's depths, which do not change; its stencil and its offset are not looked at. The target has a depth, not one with
// four samples (F3Smooth), and textures are flat and drawn into at level 0. Buffers and textures that are changed meanwhile change
// for all these draws. A draw that cannot be sorted is not done, and told as failed.
void f3Sort(Facet3D *space, int layers);

#endif
