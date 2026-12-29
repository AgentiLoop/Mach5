// WebGL without a graphics card: what a canvas's context has, and drawing with it (Gl.c). What
// scripts call is in GlScript.c.
#ifndef GL_H
#define GL_H

#include "Shader.h"
#include "CardHost.h"

// Numbers from the WebGL specification, as far as they are used here.
enum {
    GL_POINTS = 0, GL_LINES, GL_LINE_LOOP, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN,
    GL_DEPTH_BIT = 0x100, GL_STENCIL_BIT = 0x400, GL_COLOR_BIT = 0x4000,
    GL_NEVER = 0x200, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS,
    GL_SRC_COLOR = 0x300, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE,
    GL_FRONT = 0x404, GL_BACK, GL_FRONT_AND_BACK = 0x408,
    GL_INVALID_ENUM = 0x500, GL_INVALID_VALUE, GL_INVALID_OPERATION, GL_OUT_OF_MEMORY = 0x505, GL_INVALID_FRAMEBUFFER_OPERATION,
    GL_CW = 0x900, GL_CCW,
    GL_CULL_FACE = 0xB44, GL_DEPTH_TEST = 0xB71, GL_STENCIL_TEST = 0xB90, GL_BLEND = 0xBE2, GL_SCISSOR_TEST = 0xC11, GL_RASTERIZER_DISCARD = 0x8C89, GL_POLYGON_OFFSET_FILL = 0x8037, GL_SAMPLE_ALPHA_TO_COVERAGE = 0x809E, GL_SAMPLE_COVERAGE = 0x80A0,
    GL_TEXTURE_2D = 0xDE1, GL_TEXTURE_3D = 0x806F, GL_TEXTURE_2D_ARRAY = 0x8C1A, GL_TEXTURE_CUBE_MAP = 0x8513, GL_CUBE_FACES = 0x8515,
    GL_BYTE = 0x1400, GL_UNSIGNED_BYTE, GL_SHORT, GL_UNSIGNED_SHORT, GL_INT, GL_UNSIGNED_INT, GL_FLOAT, GL_HALF_FLOAT = 0x140B, GL_HALF_FLOAT_OES = 0x8D61,
    GL_UNSIGNED_SHORT_4444 = 0x8033, GL_UNSIGNED_SHORT_5551 = 0x8034, GL_UNSIGNED_SHORT_565 = 0x8363, GL_UNSIGNED_INT_2101010 = 0x8368, GL_INT_2101010 = 0x8D9F, GL_UNSIGNED_INT_24_8 = 0x84FA, GL_UNSIGNED_INT_111110F = 0x8C3B, GL_UNSIGNED_INT_5999 = 0x8C3E, GL_FLOAT_32_24_8 = 0x8DAD,
    GL_INVERT = 0x150A, GL_KEEP = 0x1E00, GL_REPLACE, GL_INCR, GL_DECR, GL_INCR_WRAP = 0x8507, GL_DECR_WRAP,
    GL_RED = 0x1903, GL_ALPHA = 0x1906, GL_RGB, GL_RGBA, GL_LUMINANCE, GL_LUMINANCE_ALPHA, GL_DEPTH_COMPONENT = 0x1902, GL_DEPTH_STENCIL = 0x84F9, GL_RG = 0x8227, GL_RG_INTEGER, GL_RED_INTEGER = 0x8D94, GL_RGB_INTEGER = 0x8D98, GL_RGBA_INTEGER,
    GL_NEAREST = 0x2600, GL_LINEAR, GL_NEAREST_MIPMAP_NEAREST = 0x2700, GL_LINEAR_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_LINEAR,
    GL_MAG_FILTER = 0x2800, GL_MIN_FILTER, GL_WRAP_S, GL_WRAP_T, GL_WRAP_R = 0x8072, GL_MIN_LOD = 0x813A, GL_MAX_LOD, GL_BASE_LEVEL, GL_MAX_LEVEL, GL_COMPARE_MODE = 0x884C, GL_COMPARE_FUNC,
    GL_REPEAT = 0x2901, GL_CLAMP_TO_EDGE = 0x812F, GL_MIRRORED_REPEAT = 0x8370,
    GL_CONSTANT_COLOR = 0x8001, GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_FUNC_ADD = 0x8006, GL_MIN, GL_MAX, GL_FUNC_SUBTRACT = 0x800A, GL_FUNC_REVERSE_SUBTRACT,
    GL_ARRAY_BUFFER = 0x8892, GL_ELEMENT_ARRAY_BUFFER, GL_PIXEL_PACK_BUFFER = 0x88EB, GL_PIXEL_UNPACK_BUFFER, GL_UNIFORM_BUFFER = 0x8A11, GL_COPY_READ_BUFFER = 0x8F36, GL_COPY_WRITE_BUFFER, GL_TRANSFORM_BUFFER = 0x8C8E, GL_STORAGE_BUFFER = 0x90D2, GL_INDIRECT_BUFFER = 0x90EE, GL_COMPUTE_SHADER = 0x91B9,
    GL_FRAMEBUFFER = 0x8D40, GL_READ_FRAMEBUFFER = 0x8CA8, GL_DRAW_FRAMEBUFFER, GL_RENDERBUFFER = 0x8D41, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_DEPTH_ATTACHMENT = 0x8D00, GL_STENCIL_ATTACHMENT = 0x8D20, GL_DEPTH_STENCIL_ATTACHMENT = 0x821A
};

enum ThingKind { ThingBuffer = 1, ThingTexture, ThingRenderbuffer, ThingFramebuffer, ThingShader, ThingProgram, ThingArrays, ThingSampler, ThingQuery, ThingSync, ThingPlace, ThingTransform };
typedef struct Thing { enum ThingKind kind; int isGone; void *script; struct Thing *next; } Thing;     // the start of each of these; script: the object scripts have for it, or NULL

typedef struct { Thing thing; int target, usage; uint8_t *bytes; size_t length; uint32_t card; int isSent, isOnCard, isMapped, largest; } GlBuffer;     // card: its name on Facet (GlCard.c), 0: none; isSent: it is the same there; isOnCard: it is newer there; isMapped: somebody writes to it; largest: whether the largest index there can be is anywhere in it, for bytes (1: it was looked for, 2: it is) and for shorts (4, 8), as long as it is the same there

// Pixels are kept in one of a few ways, whichever format was asked for: r, g, b and a as four bytes,
// four floats or four whole numbers; or a depth, with a byte for a stencil.
enum Store { StoreNothing, StoreBytes, StoreFloats, StoreWholes, StoreDepth };
typedef struct {
    int width, height, depth, samples, format;      // depth: how many are behind each other; format: as it was asked for
    enum Store store;
    int channels, isCurved;                         // isCurved: sRGB
    union { uint32_t *bytes; float *floats; int32_t *wholes; void *data; };
    uint8_t *stencil;
    // On Facet: its name, 0: none; which part of that it is; whether it is the same there, or newer.
    uint32_t card;
    int slice, level, isOwner, isSent, isOnCard, uses, isAway;      // uses: how often it was used there since anybody did here; isAway: then the pixels here have been given up
} Plane;

#define LEVELS 15
typedef struct { int minimum, magnified, wrap[3], compares, compareFunction, base, most; float leastLevel, mostLevel; } Looking;       // how a texture is looked at
typedef struct { Thing thing; int target; Looking looking; Plane levels[6][LEVELS]; int fixedLevels, makesLevels; uint32_t card, cardFormat; int cardLevels, cardSize[3], isImage, isCardImage; } GlTexture;     // isImage: programs may write into it; isCardImage: there, too. fixedLevels: by texStorage; 0: it may still get others
typedef struct { Thing thing; Plane plane; int format; } GlRenderbuffer;
typedef struct { Thing thing; Looking looking; } GlSampler;

#define COLORS 8
typedef struct { GlTexture *texture; GlRenderbuffer *buffer; int level, face, layer; } Attachment;
typedef struct { Thing thing; Attachment colors[COLORS], depth, stencil; int draws[COLORS], reads; } GlFramebuffer;    // draws: which color each output goes to, -1: none

typedef struct { Thing thing; int type; char *source; Shader *shader; int isKept; } GlShader;

#define ATTRIBUTES 16
typedef struct { const char *name; int location, type, columns, slot; } GlInput;
typedef struct { const char *name; int type, count, words, location; const ShaderField *fields[2]; } GlUniform;    // location: as a program said it, or -1; fields: in each of the two shaders, or NULL
typedef struct { const char *name; int size, binding, numbers[2], firsts[2], isUsed[2]; } GlBlock;     // numbers: -1: not there; firsts: of its list
typedef struct { const char *name; int type, count, words, slot; } GlCapture;               // what goes from corners into buffers; slot: of its first output number
#define SLOT_PLACE -1               // gl_Position
#define SLOT_SIZE -2                // gl_PointSize
#define CAPTURES 4                  // buffers they may go to
#define CAPTURED_WORDS 64           // of one corner
typedef struct Binding { const char *name; int location; struct Binding *next; } Binding;
typedef struct {
    Thing thing;
    GlShader *attached[2];          // of corners, and of pixels; or one that calculates, and nothing
    Shader *shaders[2];             // read again for this program, which has them for itself
    Word *uniforms[2], *same[2];
    void *memory[2];
    Word (*registers[2])[LANES];
    int isLinked;
    const char *problem;
    Pool pool;
    Binding *bindings;
    GlInput *inputs; int inputCount;
    GlUniform *uniformList; int uniformCount;
    GlBlock *blocks; int blockCount;
    const char **wanted; int wantedCount, wantsApart;       // what the next linking is to capture; wantsApart: each into a buffer of its own
    GlCapture *captures; int captureCount, isApart;
    int *sources;                   // for each number that comes to a pixel: which one of a corner it is
    int *isFlat;
    uint32_t card;
    int isRefused;                  // Facet cannot do it
    int capturing;                  // whether Facet can capture its corners: 1 yes, -1 no, 0 not known yet
    uint32_t stateSeen;             // which state of desktop OpenGL its gl_ uniforms are of (../Space/Desktop.c)
} GlProgram;
typedef struct { Thing thing; GlProgram *program; int uniform, element; } GlPlace;

typedef struct { int isOn, size, type, isNormal, isWhole, stride, divisor, isHere; size_t offset; GlBuffer *buffer; } GlArray;      // isHere: it is in no buffer, and offset is an address of the program's own (../Space)
typedef struct { Thing thing; GlArray arrays[ATTRIBUTES]; GlBuffer *elements; } GlArrays;
typedef struct { Thing thing; uint32_t passed; int target; uint32_t card; } GlQuery;       // card: what Facet counts of it, 0: nothing
typedef struct { GlBuffer *buffer; size_t offset, size; } GlPart;        // size 0: all of it
typedef struct { Thing thing; GlPart parts[CAPTURES]; int isActive, isPaused, mode; size_t cornerCount; GlProgram *program; } GlTransform;   // cornerCount: that have been written

#define UNITS 32
#define UNIFORM_BINDINGS 24
#define STORAGE_BINDINGS 16
#define IMAGE_UNITS 8
typedef struct { GlTexture *texture; int level, isLayered, layer, access, format; } GlImage;
typedef struct { int function, reference, reads, writes, fails, depthFails, passes; } Stencil;
typedef struct Gl {
    Document *document;
    Node *canvas;
    int isSecond;                   // WebGL 2
    int breaks;                     // the largest index there can be ends a strip
    int hasAlpha, hasDepth, hasStencil, isSmooth, isWeakened, isKept;       // isWeakened: colors are weakened by alpha
    Thing *things;
    int error, isChanged, isShown;  // isChanged: since it was shown; isShown: the picture is to be empty before anything else is drawn
    Plane color, depth;
    GlFramebuffer *drawn, *read;
    int ownDraw, ownRead;           // of the canvas itself: whether it is drawn to, and read
    GlRenderbuffer *renderbuffer;
    GlBuffer *arrayBuffer, *packBuffer, *unpackBuffer, *uniformBuffer, *copyRead, *copyWrite, *transformBuffer;
    GlPart uniformBindings[UNIFORM_BINDINGS];
    int isLatest;                   // 3.10 is known: only for programs
    int isDesktop;                  // it is desktop OpenGL (../Space/Desktop.c)
    GlBuffer *storageBuffer, *indirectBuffer;
    GlPart storageBindings[STORAGE_BINDINGS];
    GlImage images[IMAGE_UNITS];
    GlTransform *transform, *ownTransform;
    GlArrays *arrays, *ownArrays;
    Word fixed[ATTRIBUTES][4];
    enum BasicKind fixedKinds[ATTRIBUTES];
    GlProgram *program;
    int unit;
    struct { GlTexture *flat, *cube, *deep, *layers; GlSampler *sampler; } units[UNITS];
    GlQuery *query, *countsWritten;     // of pixels, and of what is captured
    int viewport[4], scissor[4];
    int culls, tests, stencils, blends, cuts, offsets, isDropped, fadesByAlpha;
    int culled, front, depthFunction, writesDepth, colorMask;
    int fromZero;                   // what is seen is as deep as 0 to its w, not -w to w: EXT_clip_control
    float depthRange[2], offsetFactor, offsetUnits, clearDepth, clearColor[4], blendColor[4], lineWidth;
    int clearStencil;
    Stencil stencil[2];
    int blendEquation[2], blendFrom[2], blendTo[2];     // of colors, and of alpha
    int unpackAlignment, unpackRow, unpackHeight, unpackSkip[3], packAlignment, packRow, packSkip[2], flips, weakens;
    int packedKinds;                // which packed textures the page has asked for
} Gl;

Gl *makeGl(Document *document, Node *canvas, int isSecond);
void freeGl(Gl *gl);
void sizeGl(Gl *gl);                // after the canvas has another size
void showGl(Gl *gl);                // puts what was drawn into the canvas's picture
void *addThing(Gl *gl, enum ThingKind kind, size_t size);
void glFail(Gl *gl, int error);
void linkGl(Gl *gl, GlProgram *program);
void forgetProgram(GlProgram *program);
int findFormat(int format, int type, Plane *plane);     // its store, channels and isCurved; 0: it is not known
int makePlane(Gl *gl, Plane *plane, int width, int height, int depth, int samples, int format, int type);
void freePlane(Plane *plane);
void putTexel(Plane *plane, size_t place, const Word color[4]);
size_t texelSize(int format, int type);                 // in bytes, as pages give it; 0: it is not known
int readTexels(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int depth, int format, int type, const uint8_t *bytes, size_t length);
void readPicture(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int format, const uint32_t *pixels, int row);    // 0xAARRGGBB, weakened
void makeLevels(Gl *gl, GlTexture *texture);
int isComplete(const GlFramebuffer *framebuffer);
int drawnPlane(Gl *gl, int which, Plane **plane, int *layer);       // of a color; -1: the depth, -2: the stencil. 0: there is none
int readPlane(Gl *gl, Plane **plane, int *layer);
void invalidateGl(Gl *gl, int target, int attachment);
void clearGl(Gl *gl, int bits);
void clearOne(Gl *gl, int which, const Word color[4], float depth, int stencil, int what);
void texelOf(const Plane *plane, int x, int y, int layer, Word color[4]);       // of several samples what they are together
void copyPart(Gl *gl, Plane *to, int toLayer, int x, int y, const Plane *from, int fromLayer, int fromX, int fromY, int width, int height);
void blitGl(Gl *gl, const int from[4], const int to[4], int bits, int isSmooth);
int writeTexels(Gl *gl, int x, int y, int width, int height, int format, int type, uint8_t *bytes, size_t length);
void drawGl(Gl *gl, int mode, int first, int count, int elementType, size_t offset, int copies);        // elementType 0: the corners in their order

// What scripts and programs both ask for.
static inline const ShaderField *fieldOf(const GlUniform *uniform) { return uniform->fields[0] ? uniform->fields[0] : uniform->fields[1]; }
void *makeGlThing(Gl *gl, enum ThingKind kind, int type);           // type: of a shader
void unbindGlThing(Gl *gl, Thing *thing);                           // it is not used any more, apart from what other things have of it
void endGlThing(Gl *gl, Thing *thing);                              // gives up what it has; the thing itself stays
int *switchFor(Gl *gl, int what);                                   // for glEnable; NULL: there is none. The same for the next two
GlBuffer **bufferFor(Gl *gl, int target);
GlTexture **textureFor(Gl *gl, int target);
int faceFor(int target);
int changeLooking(Looking *looking, int what, double value);        // 0: it is not known
int isCaptured(const Gl *gl, const GlProgram *program);
int findUniform(const GlProgram *program, const char *name, int *element);      // -1: there is none
void setUniform(Gl *gl, const GlPlace *place, const Word *words, int have, int size, enum BasicKind kind);
int glLimit(int what, int *value);                                  // what never changes; 0: it is not one of those

// Packed textures (GlPacked.c): what the page has to ask for before it may use them; 0: the format is none of these.
enum { GL_PACKED_S3TC = 1, GL_PACKED_CURVED = 2, GL_PACKED_RGTC = 4 };
int packedExtension(int format);
int packedFormats(const Gl *gl, double *formats);       // that it may use, at most 12; how many
double packedLength(int format, int width, int height, int depth);      // in bytes
void readPacked(Plane *plane, int x, int y, int z, int width, int height, int depth, const uint8_t *from);     // whole blocks, all of which are there and inside

// How pixels are kept (Gl.c, and GlDraw.c, which draws).
extern float glStraight[256];       // of an sRGB byte
extern uint8_t glCurved[4097];
static inline uint32_t byteOf(float value) { return (uint32_t)((value > 0 ? value < 1 ? value : 1 : 0) * 255 + 0.5f); }
static inline uint32_t curvedByte(float value) { return glCurved[(int)((value > 0 ? value < 1 ? value : 1 : 0) * 4096 + 0.5f)]; }
static inline uint32_t packed(const Plane *plane, const float *color) {
    uint32_t all = plane->isCurved ? curvedByte(color[0]) | curvedByte(color[1]) << 8 | curvedByte(color[2]) << 16 : byteOf(color[0]) | byteOf(color[1]) << 8 | byteOf(color[2]) << 16;
    all |= byteOf(color[3]) << 24;
    if (plane->channels < 4) all = (all & ((1u << 8 * plane->channels) - 1)) | 0xFF000000;
    return all;
}
static inline void unpack(const Plane *plane, uint32_t bytes, float *color) {
    if (plane->isCurved) for (int channel = 0; channel < 3; channel++) color[channel] = glStraight[bytes >> 8 * channel & 255];
    else for (int channel = 0; channel < 3; channel++) color[channel] = (float)(bytes >> 8 * channel & 255) * (1 / 255.0f);
    color[3] = (float)(bytes >> 24) * (1 / 255.0f);
}

static inline size_t placeIn(const Plane *plane, int x, int y, int layer) { return (((size_t)layer * (size_t)plane->height + (size_t)y) * (size_t)plane->width + (size_t)x) * (size_t)plane->samples; }

typedef struct { const GlTexture *texture; const Looking *looking; int last, isReady, layer; } Bound;      // of one look into a texture; last: the smallest level, or of an image the only one; layer: of an image, or -1: all of them

// What GlDraw.c and GlCompute.c both need.
void loadBlocks(Gl *gl, GlProgram *program);        // uniforms from buffers
Bound *boundsFor(const Gl *gl, const GlProgram *program, int side);     // to be freed; NULL: there is no memory
TextureLook lookIntoTexture;
Bound boundTo(const Gl *gl, const TextureUse *use, const Word *uniforms);
void readAttribute(const GlArray *array, size_t number, Word to[4]);
void computeGl(Gl *gl, const uint32_t counts[3]);   // so many groups of the program in use
static inline const GlPart *storageOf(const Gl *gl, const Shader *shader, int index) { int binding = shader->storages[index].binding; return binding < STORAGE_BINDINGS ? &gl->storageBindings[binding] : NULL; }

// Facet, where the computer has it (GlCard.c). Those that are not void: 0: it has to be done here.
void useHere(Plane *plane, int isChanged);          // before a picture is read, or changed, by the processor
void useTextureHere(GlTexture *texture, int isChanged);
void useBufferHere(GlBuffer *buffer, int isChanged);
int computeOnCard(Gl *gl, const uint32_t counts[3], const Bound *bounds);
void forgetOnCard(uint32_t name, int isBuffer);
void forgetProgramOnCard(GlProgram *program);
void forgetCountOnCard(GlQuery *query);
int isPassed(Gl *gl, GlQuery *query);               // whether anything was seen, here or there
int clearOnCard(Gl *gl, int which, const Word color[4], float depth, int stencil, int what);
int copyOnCard(Gl *gl, Plane *to, int toLayer, Plane *from, int fromLayer, const int area[4], const double start[2], const double step[2], int isSmooth);     // the middle of a pixel in `area` comes from start + itself * step
void leaveOnCard(Gl *gl, Plane *plane, int layer);      // what is there may be lost
int levelsOnCard(Gl *gl, GlTexture *texture, int base, int end);        // all sides and layers, from the level before
int showOnCard(Gl *gl, uint32_t *pixels, int width, int height);
int showStraight(Gl *gl);          // all of it into cardHost's aim, as the pixels of a surface, without the processor
int captureOnCard(Gl *gl, int first, int count, int copies, const int *outputs, const int *wide, int parts, const Bound *bounds);      // outputs: the registers of all words of a corner, wide: how many go to each part; into gl->transform from its cornerCount on
int drawOnCard(Gl *gl, int mode, int first, int count, int elementType, size_t offset, int copies, const int area[4], Bound *const bounds[2]);

void emptyShown(Gl *gl);
void limitTo(int area[4], const int part[4]);       // left, bottom, right, top; and x, y, width, height
uint32_t bytesOfMask(int mask);

#endif
