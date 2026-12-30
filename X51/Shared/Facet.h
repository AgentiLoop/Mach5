// Facet, the part of the board that draws in space: what a program writes to /dev/facet, and what
// the machine's side (Sources/Mach5Core/Board/Facet.swift) reads. Only computers with an Arm64
// processor have it, so every word is in that processor's order.
// Created and invented by Todd Bruss: the Mach5 fantasy computer and Mac VM, X51 OS, Facet and Facet3D.
//
// A program puts commands and what belongs to them into a share of main memory, and writes one
// FacetWork that says where they are. They are done in their order. The memory may be used again
// after the write, which only waits for the drawing if something is to be brought back.
#ifndef FACET_H
#define FACET_H

#include <stdint.h>

typedef struct { uint32_t share, byteCount, commandBytes, failed, aim, isLater, over; } FacetWork;    // the commands are at its start; places in them count from there. aim: a share of video memory that FacetShowCanvas may draw in, or 0. isLater: the write does not wait for what comes there; one with commandBytes 0 does. over: another share of video memory, which a FacetCanvasCommand may only read, or 0

#define FACET_LONGEST_WORK (8u << 20)
#define FACET_COLORS 8
#define FACET_TEXTURES 16           // for each of the two shaders
#define FACET_ATTRIBUTES 16

enum FacetFormat { FacetBytes = 1, FacetCurvedBytes, FacetFloats, FacetWholes, FacetDepth, FacetDepthStencil, FacetHalves };      // FacetHalves: floats of which 16 bits are enough; only where cardHost says so
enum FacetShape { FacetFlat, FacetCube, FacetDeep, FacetLayers };       // as SamplerShape in Shader.h

// Of those that bring something back `place` is the last word, where Facet looks for it. Each command begins with these two; wordCount is of all of it. Names are the program's own numbers.
enum FacetCommand {
    FacetMakeTexture = 1, FacetForgetTexture, FacetPutTexels, FacetTakeTexels,
    FacetPutBuffer, FacetForgetBuffer, FacetMakeProgram, FacetForgetProgram,
    FacetClear, FacetDraw, FacetTakePicture, FacetShowLayers, FacetShowCanvas,
    FacetTakeBuffer, FacetMakeKernel, FacetCompute, FacetCopy, FacetUnwanted,
    FacetCountNext, FacetTakeCount, FacetForgetCount, FacetCapture,
    FacetMakeState, FacetForgetState, FacetSetTargets, FacetDrawState,
    FacetVideo, FacetTransfer, FacetAudio
};

// Synchronous bounded AAC-LC decoder, not a host player. Open takes 2/5 ASC bytes;
// Decode takes one access unit (<=65536 bytes), returns 1024 interleaved Int16 frames
// at the source rate. The guest owns timestamps, resampling, volume and /dev/sound.
// Close has no packet/output. All offsets exclude the command and each other;
// replyPlace is 8-byte aligned, outputPlace is 2-byte aligned. No deferred batches.
// At most four sessions per context; context close/reset releases them all.
// status: 0 success, 1 invalid/missing, 2 decoder failure. Other reply words zero on failure.
enum FacetAudioOperation { FacetAudioOpen = 1, FacetAudioDecode, FacetAudioClose };
typedef struct {
    uint32_t command, wordCount, operation, session, packetPlace, packetBytes,
        outputPlace, outputBytes, reserved, replyPlace;
} FacetAudioCommand;
typedef struct { uint32_t status, frames, sampleRate, channels; } FacetAudioReply;

// One transfer per synchronous batch. Export moves a completed video texture out of this context
// and writes a single-use 128-bit handle at replyPlace (8-byte aligned, outside the command).
// Adopt consumes that handle into an unused nonzero texture name in this context. Discard releases
// an unconsumed handle. Closing the exporting context revokes its outstanding handles; adopted
// textures live independently. At most 32 handles may be outstanding on the device.
// Export: token is zero. Adopt: replyPlace is zero. Discard: name and replyPlace are zero.
// No pixel bytes cross the CPU. Export may wait for conversion: use it only on a worker.
enum FacetTransferOperation { FacetTransferExport = 1, FacetTransferAdopt, FacetTransferDiscard };
typedef struct {
    uint32_t command, wordCount, operation, name, token[4], reserved, replyPlace;
} FacetTransferCommand;

// Media service requests use the same owned context as drawing. One command per batch, isLater = 0.
// Packet offsets and replyPlace are relative to the work share; neither may overlap this command
// or each other. replyPlace is 8-byte aligned. No packet is supplied except to Open and Submit.
// Open uses an unused nonzero session name (at most four live sessions per context). Closing the
// context closes every session. Seek/format change: Close, then Open with a new configuration.
// Take imports one decoded frame into a nonzero texture; matrix is 601 or 709. It reports the PTS,
// not a presentation deadline: the caller owns the clock and must handle decode-order reordering.
// Other operations require texture and matrix to be zero. Drain waits for decoder output and GPU
// conversions; it does not consume frames. Retry consumes no input. Empty means no output yet.
// Take success means GPU submission; a normal empty Facet batch waits for completion. Import
// failure keeps the frame for retry. Close drops unpresented frames, leaving imported textures.
#define FACET_VIDEO_SESSIONS 4u
#define FACET_VIDEO_REPLY_BYTES 48u
#define FACET_VIDEO_LONGEST_PACKET (FACET_LONGEST_WORK - 128u)
enum FacetVideoOperation { FacetVideoOpen = 1, FacetVideoSubmit, FacetVideoTake, FacetVideoDrain, FacetVideoClose };
enum FacetVideoStatus { FacetVideoOK, FacetVideoRetry, FacetVideoEmpty, FacetVideoInvalid, FacetVideoMissing, FacetVideoFull, FacetVideoFailed };
enum FacetVideoBackend { FacetVideoNoBackend, FacetVideoHardware, FacetVideoSoftware };
typedef struct {
    uint32_t command, wordCount, operation, session, packetPlace, packetBytes, texture, matrix, reserved, replyPlace;
} FacetVideoCommand;
// Every field is little-endian. detail is a native error code for diagnostics only. flags uses
// MediaVideoHasDuration; duration and durationScale are zero when absent. Unused fields are zero.
// Malformed envelopes count as failed Facet commands. A valid envelope always writes a reply;
// operation errors are reported in status, not FacetWork.failed. No support: FacetWork.failed != 0.
typedef struct {
    uint32_t status, backend;
    int32_t detail;
    uint32_t flags;
    int64_t presentationTime, duration;
    uint32_t timescale, durationScale, width, height;
} FacetVideoReply;

typedef struct { uint32_t command, wordCount, name, shape, format, width, height, depth, levels, samples, isWritten; } FacetTextureCommand;     // isWritten: a FacetCompute may have it as an image
typedef struct { uint32_t command, wordCount, name; } FacetForgetCommand;
// All of one level; slice: the side of a cube, or which one of those behind each other. The rows are
// 4 or 16 bytes a texel without gaps, all samples of a texel together; stencils come after all of them.
typedef struct { uint32_t command, wordCount, name, slice, level, firstRow, rowCount, place; } FacetTexelsCommand;
typedef struct { uint32_t command, wordCount, name, size, offset, byteCount, place; } FacetBufferCommand;     // another size: a new buffer

typedef struct { uint32_t command, wordCount, name, offset, byteCount, place; } FacetTakeBufferCommand;

// Whether anything of some draws is seen; only where cardHost says so. FacetCountNext, a FacetForgetCommand like FacetForgetCount, is
// for the next FacetDraw alone; the first with a name makes it. What is taken is one word: 0 if nothing was seen, 1 if something
// was, 2 if the GPU has not come to it yet; with isAwaited it is waited for.
typedef struct { uint32_t command, wordCount, name, isAwaited, place; } FacetTakeCountCommand;

// One of the two shaders: its Steps are at `steps`, and at `tables` first the pairs of numbers for
// `spread` (which one of `same`, and its register), then for each number from corner to pixel its
// register, or -1, and then a FacetLook for each texture.
typedef struct {
    int32_t steps, stepCount, registerCount, uniformCount, sameCount, tables, spreadCount, linkCount, lookCount;
    int32_t place[4], pointSize, depth, discarded, fragPlace[4], isFront, pointPlace[2], number, instance;
    int32_t outputs[FACET_COLORS * 4];      // of a pixel's colors
    int32_t constants, constantCount;       // the first numbers of `same`, which never change
} FacetShader;
// unit: which of the textures of a draw it looks into, or of the images; kind: as LookKind in Shader.h, whose last three are of images: of those hasBias is the format the program says.
typedef struct { int32_t unit, shape, kind, isShadow, hasBias, isWhole, place[4], level, slopes[6], offset[3], to[4]; } FacetLook;
// inputs: for each attribute the registers of its four numbers, or -1. flat: a bit for each link
// that does not go over from corner to corner.
typedef struct { uint32_t command, wordCount, name; FacetShader shaders[2]; int32_t inputs[FACET_ATTRIBUTES][4]; uint32_t flat[4]; } FacetProgramCommand;

// A program that only calculates; it is given up like another. group to isThere: registers with the number of the group, the place
// in it, how many groups there are, and all bits; or -1. Its memories are the buffers of a FacetComputeCommand, and after
// FACET_STORAGES what a group has together, which begins as zeros.
#define FACET_STORAGES 8
#define FACET_SHARED_WORDS 8192
#define FACET_LARGEST_GROUP 1024
typedef struct { uint32_t command, wordCount, name; FacetShader shader; int32_t group[3], inGroup[3], groupCounts[3], isThere; uint32_t groupSize[3], sharedWords, storageCount; } FacetKernelCommand;

typedef struct { uint32_t name, slice, level; } FacetTarget;    // name 0: none
// A part of a picture out of another, both colors or both depths; only where cardHost says so. The middle of a pixel of `area` comes
// from `start` + itself * `step`. how: the texel there, the four around it by how near they are, or the four of which it is one a level
// further down. Of several samples a color is what they are together, a depth the first. channels: what `to` is to have; the rest is 0, and alpha 1.
enum FacetHow { FacetNearest, FacetSmooth, FacetHalved };
typedef struct { uint32_t command, wordCount; FacetTarget from, to; int32_t area[4]; float start[2], step[2]; uint32_t how, channels; } FacetCopyCommand;
// Nobody looks at what is there before it is cleared, or all drawn anew; only where cardHost says that it knows FacetCopy.
typedef struct { uint32_t command, wordCount; FacetTarget target; } FacetUnwantedCommand;
typedef struct { uint32_t command, wordCount; FacetTarget target; uint32_t what, area[4], mask; uint32_t color[4]; float depth; uint32_t stencil, stencilMask; } FacetClearCommand;     // what: 1 a color, 2 the depth, 4 the stencil

typedef struct { uint32_t buffer, offset, stride, divisor, type, size, isNormal, isWhole; float fixed[4]; } FacetAttribute;     // buffer 0: `fixed`, the same everywhere. Of the types with all four in one word (2_10_10_10) size says nothing. isWhole: 0 it becomes floats, 1 whole numbers stay as they are, 2 floats become whole numbers after all
typedef struct { uint32_t name, minimum, magnified, wrap[3], compares, compareFunction, base, last; float leastLevel, mostLevel; } FacetTexture;    // WebGL's numbers
typedef struct { uint32_t function, reference, reads, writes, fails, depthFails, passes; } FacetStencil;

typedef struct {
    uint32_t command, wordCount, program;
    uint32_t mode, count, first, elements, elementType, elementOffset, copies;      // elements 0: the corners in their order
    uint32_t breaks;                        // whether the largest index there can be ends a strip; if not, it is a corner like others
    uint32_t uniforms[2], same[2];          // places of their words
    FacetTarget colors[FACET_COLORS], depth, stencil;       // stencil: of another picture than depth only if that has no stencils of its own; the Pi takes any
    int32_t viewport[4], area[4];           // area: left, bottom, right, top; nothing is drawn outside of it
    float depthRange[2], offsetFactor, offsetUnits, blendColor[4];
    uint32_t fromZero;                      // what is seen is as deep as 0 to its w, not -w to w
    uint32_t culls, front, depthFunction, writesDepth, colorMask, blends, offsets, fadesByAlpha;    // culls 0: nothing; depthFunction 0: no test
    uint32_t blendEquation[2], blendFrom[2], blendTo[2];
    uint32_t hasStencil;
    FacetStencil stencils[2];
    FacetAttribute attributes[FACET_ATTRIBUTES];
    FacetTexture textures[2][FACET_TEXTURES];
} FacetDrawCommand;

#define FACET_IMAGES 8
typedef struct { uint32_t name, level, isLayered, layer; } FacetImage;      // one level of a texture that was made with isWritten: all of it, or a layer or side
typedef struct { uint32_t buffer, offset, byteCount; } FacetStorage;     // buffer 0: there is none, so nothing can be read or written
typedef struct { uint32_t command, wordCount, program, uniforms, same, counts[3]; FacetStorage storages[FACET_STORAGES]; FacetTexture textures[FACET_TEXTURES]; FacetImage images[FACET_IMAGES]; } FacetComputeCommand;

// What the corners of a program that draws make goes into buffers (transform feedback). outputs: the registers
// of the words of a corner, or -1 for 0: first those for the first part, partWords[0] of them, and so on. Each part gets its words of
// all corners of the first copy, then those of the next. byteCount: exactly that much. No part is a buffer that is read here.
#define FACET_CAPTURES 4
#define FACET_CAPTURED_WORDS 64
typedef struct { uint32_t command, wordCount, program, uniforms, same, first, count, copies; int32_t outputs[FACET_CAPTURED_WORDS]; uint32_t partWords[FACET_CAPTURES]; FacetStorage parts[FACET_CAPTURES]; FacetAttribute attributes[FACET_ATTRIBUTES]; FacetTexture textures[FACET_TEXTURES]; } FacetCaptureCommand;

// What draws have in common, said once (Facet3D). A state is a draw that lacks what each has of its own: where `buffer` of an attribute is
// n, it is the draw's stream n - 1, and its offset is added to that one's; where `name` of a texture is n, the draw's texture n - 1, from
// its first level to its last if `last` is FACET_ALL_LEVELS. What FacetSetTargets says holds for each FacetDrawState until it is said again.
#define FACET_STREAMS 4
#define FACET_SLOTS 8
#define FACET_ALL_LEVELS 0xFFFFFFFFu
typedef struct { uint32_t command, wordCount, name; FacetDrawCommand draw; } FacetStateCommand;
typedef struct { uint32_t command, wordCount; FacetTarget colors[FACET_COLORS], depth, stencil; int32_t viewport[4]; } FacetTargetsCommand;
typedef struct {
    uint32_t command, wordCount, state, count, first, copies, elements, elementOffset, elementType;
    uint32_t uniforms[2], same[2], streams[FACET_STREAMS], offsets[FACET_STREAMS], textures[FACET_SLOTS];
    int32_t area[4];
} FacetDrawStateCommand;

// The picture of a canvas as a page has it: rows from the top, 0xAARRGGBB, colors weakened by alpha.
// `width` and `height` are those it is shown in; of that only some rows, to have room for a large one.
// isLast: before anything else is drawn there it will be cleared, and its depths too.
typedef struct { uint32_t command, wordCount, name, hasAlpha, isWeakened, width, height, firstRow, rowCount, isLast, place; } FacetPictureCommand;

// What moves on a page: a part of what is behind it, on that the first one's shadow, and on that all of them, one after the other.
// `ground` has the pixels of a window (alpha, red, green, blue in memory), and so has the result; the other
// two are words 0xAARRGGBB, weakened by alpha. A look goes from the middles of the result's pixels to
// those of a texture, or for the shadow to the shape it is of, inside of which it is not drawn.
#define FACET_LAYERS 8
typedef struct {
    uint32_t command, wordCount, ground, shadow, keptCount, kept[FACET_LAYERS];     // shadow 0: it has none
    int32_t groundPlace[2];
    uint32_t width, height, rowPixels;                      // of the result
    int32_t keptArea[FACET_LAYERS][4], shadowArea[4];       // of the result; nothing of them is seen outside of these
    float keptLook[FACET_LAYERS][9], shadowLook[9];
    float shape[2], across[4], down[4];                     // its size and corners; it begins at 0, 0
    float shadowPlace[2], shadowPart;                       // where that is in the shadow's texture, and how much of a pixel there is one of the shape's
    float strength[FACET_LAYERS];
    uint32_t isAim, place;                                  // place: in the aim, or else in the work
} FacetLayersCommand;

// A canvas on what is behind it, as the pixels of a window: straight in the window's own memory.
typedef struct {
    uint32_t command, wordCount, name, ground, hasAlpha, isWeakened;
    uint32_t shownWidth, shownHeight;       // of all of the canvas
    int32_t groundPlace[2], canvasPlace[2]; // where the result's first pixel is in each of them
    int32_t clip[4];                        // of the result; nothing of the canvas is seen outside
    uint32_t width, height, rowPixels;      // of the result
    uint32_t isLast;                        // as above
    uint32_t groundColor;                   // 0xAARRGGBB, all there is behind it if `ground` is 0; the canvas is then all of the result, in its size or a larger one
    uint32_t overRow, overPlace;            // what is over all of the result, 0xAARRGGBB weakened by alpha: pixels in a row, or 0 if there is nothing; and where it begins in `over`. On the Pi (GpuCard.c): 1, and row << 16 | column
    uint32_t isAim, place;                  // place: in the aim, or else in the work
} FacetCanvasCommand;

#endif
