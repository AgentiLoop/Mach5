// The Dreamcast's graphics chip, drawn by Facet3D. See PowerVR.h.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "PowerVR.h"

#define GRAPHICS(address) machine->graphics[((address) - 0x5F8000) / 4]
#define MOST_CORNERS 400000
#define MOST_STATES 512
#define MOST_TEXTURES 2048

#define MOST_SORTING 1000                   // triangles times layers, up to which pixels are sorted: each layer draws them all twice
#define MOST_GATHERED 3000                  // transparent triangles
#define MOST_LAYERS 8                       // of what is transparent, behind each other at one pixel

typedef struct { float x, y, z, depth, u, v; uint8_t color[4], offset[4], how[4]; float reach[4]; } Corner;     // z: 1 / distance, as the chip has it. how: see the shader. depth: 0 is the nearest. reach: the least and the most of u and v that are looked at
enum { NeedsSolid = 8, NeedsOffset = 16, NeedsEnds = 32, NeedsKind = 64, NeedsSorting = 128, NEEDS = 256 };      // of a program; how texture and color are mixed is in the lowest bits
typedef struct { uint32_t state, shaded, texture; int area[4]; } Look;      // shaded: the state for what of it is in the shadow; 0: that is nothing else
typedef struct { uint32_t first, look; float depth; } Triangle;
typedef struct { uint32_t tcw, tsp, stride; uint64_t sum; F3Texture name; uint32_t seen, looked; } Kept;      // looked: when it was last as in the memory (Dreamcast.writes)
typedef struct { float far[4], near[4], screen[4]; } Frame;     // as the shaders have it: the fog by distance and its density, the fog by corners; half the size, whether up is more, and how much light there is
// A picture that was drawn to be a texture. It stays with the GPU: two in turns, as the one before may be seen in the next.
typedef struct { int isThere, front, times, isOpaque; uint32_t start, stride, width, height, format, mark, seen, sides[2]; F3Texture colors[2], depth; } Aside;      // stride: texels in a row; mark: Dreamcast.writes then
#define MOST_ASIDES 8
#define MOST_VOLUME 60000                   // corners
#define MOST_SHADED 4096
struct PowerVR {
    Facet3D *space;
    F3Program programs[NEEDS], rich;                // by what they need, made when they are; rich: fog, bumps and shadows, too
    F3Program volumeProgram, darkProgram;
    F3State darkState;                              // makes what is in the shadow darker
    F3State volumeStates[3];                        // whether something is in one; then what the volume says: in it is the shadow, or outside
    F3Texture white, fogs;
    uint32_t fogTable[128];
    Aside asides[MOST_ASIDES];
    int isClear;                                    // no distance has fog in the table
    int isOpaque;                                   // what textureOf found has no alpha
    Corner *volumes;
    uint32_t *volumeKinds, volumeCount;             // of each triangle: what its volume is (0: there is more of it), and the number of its polygon times 4
    struct { uint32_t look, first, count; } shaded[MOST_SHADED];
    int shadedCount;
    struct { uint32_t key; F3State name; } states[MOST_STATES];
    int stateCount;
    int width, height, scale;                       // in points, and pixels to one
    volatile int wantedWidth, wantedHeight, wantedScale;
    int refusedWidth, refusedHeight, refusedScale;  // there was no memory for this
    volatile unsigned options;
    unsigned drawing;                               // the options of this picture
    F3Program gathering;                            // from the picture as it was drawn to the one that is shown, where they are not of one size
    F3State gatherings[2];                          // the second one is smooth
    F3Buffer whole;
    F3Texture drawn, drawnDepth;
    int drawnWidth, drawnHeight;
    Kept textures[MOST_TEXTURES];
    int textureCount;
    uint32_t picture;
    Corner *corners;
    Triangle *triangles, *spare;
    Look *looks;
    uint32_t cornerCount, lookCount, starts[5], counts[5];
    uint32_t texels[1024 * 1024];
};

// Each surface has a program with only what it needs, which is less than half of all for nearly everything: these say what, each 0 or 1, but MIXES, how texture and
// color are mixed (4: there is no texture). What is thrown away by its alpha needs a program of its own above all: a GPU cannot keep the depths of such early.
static const char needsText[] = "#version 300 es\n#define MIXES %u\n#define IS_SOLID %u\n#define HAS_OFFSET %u\n#define HAS_ENDS %u\n#define HAS_KIND %u\n%s";
static const char cornerShader[] =
    "layout(location = 0) in vec4 place; layout(location = 1) in vec2 at; layout(location = 2) in vec4 color; layout(location = 3) in vec4 offset; layout(location = 4) in vec4 how; layout(location = 5) in vec4 reach;\n"
    "layout(std140) uniform Frame { vec4 far; vec4 near; vec4 screen; };\n"
    "out vec4 c;\n#if MIXES != 4\nout vec2 uv;\n#endif\n#if HAS_OFFSET\nout vec4 more;\n#endif\n#if HAS_KIND\nout vec4 kind;\n#endif\n#if HAS_ENDS\nout vec4 ends;\n#endif\n"
    "void main() { c = color;\n#if MIXES != 4\nuv = at;\n#endif\n#if HAS_OFFSET\nmore = offset;\n#endif\n#if HAS_KIND\nkind = how;\n#endif\n#if HAS_ENDS\nends = reach;\n#endif\n"
    "    float w = 1.0 / place.z; gl_Position = vec4((place.x / screen.x - 1.0) * w, (1.0 - place.y / screen.y) * screen.z * w, (place.w * 2.0 - 1.0) * w, w); }\n";
// kind.z: from which alpha on it is seen
static const char pixelShader[] = "precision highp float; in vec4 c; out vec4 o;\n#if MIXES != 4\nuniform sampler2D picture; in vec2 uv;\n#endif\n#if HAS_OFFSET\nin vec4 more;\n#endif\n#if HAS_KIND\nin vec4 kind;\n#endif\n#if HAS_ENDS\nin vec4 ends;\n#endif\n"
    "void main() {\n#if MIXES != 4\n#if HAS_ENDS\nvec4 t = texture(picture, clamp(uv, ends.xy, ends.zw));\n#else\nvec4 t = texture(picture, uv);\n#endif\n#if IS_SOLID\nt.a = 1.0;\n#endif\n#endif\n"
    "#if MIXES == 0\no = t;\n#elif MIXES == 1\no = vec4(c.rgb * t.rgb, t.a);\n#elif MIXES == 2\no = vec4(mix(c.rgb, t.rgb, t.a), c.a);\n#elif MIXES == 3\no = c * t;\n#else\no = c;\n#endif\n"
    "#if HAS_OFFSET\no.rgb = min(o.rgb + more.rgb, vec3(1.0));\n#endif\n#if HAS_KIND\nif (o.a < kind.z - 0.001) discard; o.a = 1.0;\n#endif\n}\n";

// All that there is, for what has fog or bumps, or is drawn again in a shadow. kind.x: MIXES, and 4 more, and the texture has bumps: which way they look. kind.w: 0 no fog, 1 as the corners say, 2 by
// the distance, 3 there is only the fog. Of the fog's 128 numbers there are 16 for each time that something is twice as near.
static const char richShader[] = "precision highp float; uniform sampler2D picture; uniform sampler2D fogs; layout(std140) uniform Frame { vec4 far; vec4 near; vec4 screen; };\n"
    "in vec4 c; in vec4 more; in vec4 kind; in vec2 uv; in vec4 ends; out vec4 o;\n"
    "float fog() { float d = clamp(gl_FragCoord.w * far.w, 1.0, 255.9999), e = floor(log2(d)), m = d / exp2(e) * 16.0 - 16.0, n = floor(m); vec4 t = texelFetch(fogs, ivec2(clamp(int(e * 16.0 + n), 0, 127), 0), 0); return mix(t.r, t.g, m - n); }\n"
    "void main() { vec4 t = texture(picture, clamp(uv, ends.xy, ends.zw)); int mix_ = int(kind.x * 255.0 + 0.5), fog_ = int(kind.w * 255.0 + 0.5); if (kind.y < 0.5) t.a = 1.0;\n"
    "    vec4 b = vec4(c.rgb * screen.w, c.a); vec3 m = more.rgb * screen.w;\n"
    "    if (mix_ > 3) { vec3 n = (t.rgb * 255.0 - 128.0) / 127.0; float q = more.b * 6.2585853; t = vec4(1.0, 1.0, 1.0, clamp(more.a + more.r * n.z + more.g * (n.x * cos(q) + n.y * sin(q)), 0.0, 1.0)); m = vec3(0.0); mix_ -= 4; }\n"
    "    if (mix_ == 0) o = t; else if (mix_ == 1) o = vec4(b.rgb * t.rgb, t.a); else if (mix_ == 2) o = vec4(mix(b.rgb, t.rgb, t.a), b.a); else o = b * t;\n"
    "    o.rgb = min(o.rgb + m, vec3(1.0));\n"
    "    if (fog_ == 1) o.rgb = mix(o.rgb, near.rgb, more.a); else if (fog_ == 2) o.rgb = mix(o.rgb, far.rgb, fog()); else if (fog_ == 3) o = vec4(far.rgb, fog());\n"
    "    if (kind.z > 0.0) { if (o.a < kind.z - 0.001) discard; o.a = 1.0; } }\n";
static const char volumeShader[] = "#version 300 es\nlayout(location = 0) in vec4 place; layout(std140) uniform Frame { vec4 far; vec4 near; vec4 screen; };\n"
    "void main() { float w = 1.0 / place.z; gl_Position = vec4((place.x / screen.x - 1.0) * w, (1.0 - place.y / screen.y) * screen.z * w, (place.w * 2.0 - 1.0) * w, w); }\n";
static const char darkShader[] = "#version 300 es\nprecision highp float; layout(std140) uniform Frame { vec4 far; vec4 near; vec4 screen; }; out vec4 o; void main() { o = vec4(screen.www, 1.0); }\n";
static const char nothingShader[] = "#version 300 es\nprecision mediump float; out vec4 o; void main() { o = vec4(0.0); }\n";

static const char wholeShader[] = "#version 300 es\nlayout(location = 0) in vec2 place; out vec2 uv; void main() { uv = place * 0.5 + 0.5; gl_Position = vec4(place, 0.0, 1.0); }\n";
// The picture is of so many cells, and each is the middle of four places in it.
static const char gatherShader[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; layout(std140) uniform Cells { vec4 cells; }; in vec2 uv; out vec4 o;\n"
    "void main() { vec2 at = (floor(uv * cells.xy) + 0.5) / cells.xy, by = 0.25 / cells.xy;\n"
    "    o = (texture(picture, at - by) + texture(picture, at + by) + texture(picture, at + vec2(by.x, -by.y)) + texture(picture, at + vec2(-by.x, by.y))) * 0.25; }\n";

static F3Program makeProgram(PowerVR *chip, uint32_t needs, const char *pixels, char *problem, size_t room) {
    static char texts[2][6000];
    for (int side = 0; side < 2; side++) snprintf(texts[side], sizeof texts[side], needsText, (unsigned)(needs & 7), (unsigned)(needs / NeedsSolid & 1), (unsigned)(needs / NeedsOffset & 1), (unsigned)(needs / NeedsEnds & 1), (unsigned)(needs / NeedsKind & 1), side ? pixels : cornerShader);
    return f3MakeProgram(chip->space, &(F3ProgramDescription){ .corners = texts[0], .pixels = texts[1], .blocks = { "Frame" }, .textures = { "picture", "fogs" }, .isSorted = (needs & NeedsSorting) != 0 }, problem, room);
}
static F3Program programFor(PowerVR *chip, uint32_t needs) {
    char problem[200];
    if (!chip->programs[needs] && !(chip->programs[needs] = makeProgram(chip, needs, pixelShader, problem, sizeof problem))) chip->programs[needs] = chip->rich;      // it can do all
    return chip->programs[needs];
}

PowerVR *pvrOpen(int scale, char *problem, size_t room) {
    PowerVR *chip = calloc(1, sizeof *chip);
    if (chip) { chip->corners = malloc(MOST_CORNERS * sizeof *chip->corners); chip->triangles = malloc(MOST_CORNERS / 3 * sizeof *chip->triangles); chip->spare = malloc(MOST_CORNERS / 3 * sizeof *chip->spare); chip->looks = malloc(MOST_CORNERS / 3 * sizeof *chip->looks); chip->volumes = malloc(MOST_VOLUME * sizeof *chip->volumes); chip->volumeKinds = malloc(MOST_VOLUME / 3 * sizeof *chip->volumeKinds); }
    if (!chip || !chip->corners || !chip->triangles || !chip->spare || !chip->looks || !chip->volumes || !chip->volumeKinds) { snprintf(problem, room, "There is not enough memory."); pvrClose(chip); return NULL; }
    chip->width = chip->wantedWidth = 640; chip->height = chip->wantedHeight = 480; chip->scale = chip->wantedScale = scale;
    chip->space = f3Open(640, 480, scale, F3Stencil);
    if (!chip->space) { snprintf(problem, room, "This computer has no GPU that X51 knows."); pvrClose(chip); return NULL; }
    chip->rich = makeProgram(chip, NeedsOffset | NeedsEnds | NeedsKind | NeedsSorting, richShader, problem, room);
    if (!chip->rich) { pvrClose(chip); return NULL; }
    chip->volumeProgram = f3MakeProgram(chip->space, &(F3ProgramDescription){ .corners = volumeShader, .pixels = nothingShader, .blocks = { "Frame" } }, problem, room);
    if (!chip->volumeProgram) { pvrClose(chip); return NULL; }
    // Of the stencil's bits 128 says that something can be in a shadow, 64 that it has to be drawn again there, 1 that it is, and 2 that it is in the volume of now: that turns with each of its sides before it.
    static const F3StencilSide sides[3] = { { .test = F3Always, .writes = 2, .passes = F3Invert }, { .test = F3LessEqual, .reference = 1, .reads = 3, .writes = 3, .passes = F3Replace }, { .test = F3Equal, .reference = 1, .reads = 3, .writes = 3, .fails = F3SetZero } };
    for (int index = 0; index < 3; index++) chip->volumeStates[index] = f3MakeState(chip->space, &(F3StateDescription){ .program = chip->volumeProgram, .attributes = { { 0, 0, 4, 0, 0, F3Float, 0 } }, .attributeCount = 1, .streams = { { sizeof(Corner), 0 } }, .depthTest = index ? F3NoTest : F3Less, .leavesColors = 15, .hasStencil = 1, .front = sides[index], .back = sides[index] });
    chip->darkProgram = f3MakeProgram(chip->space, &(F3ProgramDescription){ .corners = wholeShader, .pixels = darkShader, .blocks = { "Frame" } }, problem, room);
    if (!chip->darkProgram) { pvrClose(chip); return NULL; }
    const F3StencilSide dark = { .test = F3Equal, .reference = 129, .reads = 193 };
    chip->darkState = f3MakeState(chip->space, &(F3StateDescription){ .program = chip->darkProgram, .attributes = { { 0, 0, 2, 0, 0, F3Float, 0 } }, .attributeCount = 1, .streams = { { 8, 0 } }, .blends = 1, .color = { F3Zero, F3SourceColor, F3Add }, .alpha = { F3Zero, F3One, F3Add }, .leavesColors = 8, .hasStencil = 1, .front = dark, .back = dark });
    chip->fogs = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = 128, .height = 1, .format = F3Bytes });
    f3PutTexels(chip->space, chip->fogs, 0, 0, 0, 1, chip->texels);
    chip->gathering = f3MakeProgram(chip->space, &(F3ProgramDescription){ .corners = wholeShader, .pixels = gatherShader, .blocks = { "Cells" }, .textures = { "picture" } }, problem, room);
    if (!chip->gathering) { pvrClose(chip); return NULL; }
    for (int isSmooth = 0; isSmooth < 2; isSmooth++) chip->gatherings[isSmooth] = f3MakeState(chip->space, &(F3StateDescription){ .program = chip->gathering, .attributes = { { 0, 0, 2, 0, 0, F3Float, 0 } }, .attributeCount = 1, .streams = { { 8, 0 } }, .looks = { { .isSmooth = isSmooth, .across = F3Clamp, .down = F3Clamp } } });
    chip->whole = f3MakeBuffer(chip->space, (const float[]){ -1, -1, 3, -1, -1, 3 }, 24);
    chip->white = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = 1, .height = 1, .format = F3Bytes });
    f3PutTexels(chip->space, chip->white, 0, 0, 0, 1, (const uint8_t[]){ 255, 255, 255, 255 });
    return chip;
}
void pvrClose(PowerVR *chip) {
    if (!chip) return;
    if (chip->space) f3Close(chip->space);
    free(chip->corners); free(chip->triangles); free(chip->spare); free(chip->looks); free(chip->volumes); free(chip->volumeKinds); free(chip);
}
Facet3D *pvrSpace(PowerVR *chip) { return chip->space; }
void pvrResize(PowerVR *chip, int width, int height, int scale) {
    if (width == chip->refusedWidth && height == chip->refusedHeight && scale == chip->refusedScale) { if (scale > 1) scale = 1; else { width = chip->width; height = chip->height; scale = chip->scale; } }
    chip->wantedWidth = width; chip->wantedHeight = height; chip->wantedScale = scale;
}

void pvrOptions(PowerVR *chip, unsigned options) { chip->options = options; }

// MARK: - Textures

static uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }       // as the bytes lie in memory
static uint32_t colorOf(uint32_t texel, uint32_t format) { // 0: 1555, 1: 565, 2: 4444, 3: 8888, 4: bumps
    uint32_t r, g, b;
    switch (format) {
    case 0: r = texel >> 10 & 31; g = texel >> 5 & 31; b = texel & 31; return rgba(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2, texel >> 15 & 1 ? 255 : 0);
    case 1: r = texel >> 11 & 31; g = texel >> 5 & 63; b = texel & 31; return rgba(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255);
    case 2: return rgba((texel >> 8 & 15) * 17, (texel >> 4 & 15) * 17, (texel & 15) * 17, (texel >> 12 & 15) * 17);
    case 4: { // how steep, and where to: kept as the direction in which they look, which can be mixed
        double up = (texel >> 8) * 1.5707963267948966 / 255, round = (texel & 255) * 6.283185307179586 / 256;
        return rgba((uint32_t)(128.5 + 127 * cos(up) * cos(round)), (uint32_t)(128.5 + 127 * cos(up) * sin(round)), (uint32_t)(128.5 + 127 * sin(up)), 255);
    }
    }
    return rgba(texel >> 16 & 255, texel >> 8 & 255, texel & 255, texel >> 24);
}
static uint32_t byteOf(int value) { return value < 0 ? 0 : value > 255 ? 255 : (uint32_t)value; }
static uint32_t filmColor(int y, int u, int v) { u -= 128; v -= 128; return rgba(byteOf(y + v * 11 / 8), byteOf(y - (u * 11 + v * 22) / 32), byteOf(y + u * 110 / 64), 255); }

static uint32_t spread(uint32_t value) { value = (value | value << 8) & 0x00FF00FF; value = (value | value << 4) & 0x0F0F0F0F; value = (value | value << 2) & 0x33333333; return (value | value << 1) & 0x55555555; }
// Where a texel is when they lie twisted: the bits of its two numbers in turn, down first; what is longer has squares side by side.
static uint32_t twisted(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    uint32_t side = width < height ? width : height;
    return spread(y & (side - 1)) | spread(x & (side - 1)) << 1 | (width > height ? x / side : y / side) * side * side;
}

// A mark for what is in the memory, which changes with it.
static uint64_t sumOf(const uint8_t *bytes, uint32_t byteCount) {
    uint64_t sum = 0xCBF29CE484222325u, word;
    for (uint32_t at = 0; at + 8 <= byteCount; at += 8) { memcpy(&word, bytes + at, 8); sum = (sum ^ word) * 0x100000001B3u; sum ^= sum >> 29; }
    return sum;
}

typedef struct { const uint32_t *graphics; const uint8_t *book; uint32_t format, bits, isPacked, isTwisted, palette, paletteFormat; } Kind;
static void readTexels(const Kind *kind, const uint8_t *data, uint32_t width, uint32_t height, uint32_t row, uint32_t *texels) {
    const uint32_t format = kind->format, bits = kind->bits, isPacked = kind->isPacked, isTwisted = kind->isTwisted, palette = kind->palette, paletteFormat = kind->paletteFormat;
    const uint8_t *book = kind->book;
    for (uint32_t y = 0; y < height; y++) for (uint32_t x = 0; x < width; x++) {
        uint32_t texel = 0, *to = &texels[y * width + x];
        const uint8_t *place;
        if (isPacked) place = book + data[isTwisted ? twisted(x / 2, y / 2, width / 2, height / 2) : y / 2 * (row / 2) + x / 2] * 8 + ((x & 1) << 1 | (y & 1)) * 2;
        else {
            uint32_t at = isTwisted ? twisted(x, y, width, height) : y * row + x;
            if (bits == 4) { *to = colorOf(kind->graphics[0x1000 / 4 + palette + (data[at / 2] >> (at & 1) * 4 & 15)], paletteFormat); continue; }
            if (bits == 8) { *to = colorOf(kind->graphics[0x1000 / 4 + palette + data[at]], paletteFormat); continue; }
            place = data + at * 2;
        }
        if (format == 3) { // two texels share their color
            uint32_t mate = x ^ 1, other = 0;
            const uint8_t *second = isPacked ? place + ((x & 1) ? -4 : 4) : data + (isTwisted ? twisted(mate, y, width, height) : y * row + mate) * 2;
            memcpy(&texel, place, 2); memcpy(&other, second, 2);
            uint32_t even = x & 1 ? other : texel, odd = x & 1 ? texel : other;
            *to = filmColor((int)(texel >> 8), (int)(even & 255), (int)(odd & 255));
            continue;
        }
        memcpy(&texel, place, 2);
        *to = colorOf(texel, format);
    }
}

static int hasSmaller(uint32_t tcw) { uint32_t format = tcw >> 27 & 7; return tcw >> 31 && (format == 5 || format == 6 || !(tcw >> 26 & 1)); }
// How many bytes the smaller pictures take that come before the one with that side.
static uint32_t beforeLevel(uint32_t width, uint32_t isPacked, uint32_t bits) {
    uint32_t smaller = 0;
    for (uint32_t side = 1; side < width; side *= 2) smaller += side * side;
    return isPacked ? 1 + (smaller - 1) / 4 : (6 + 2 * smaller) * bits / 16;
}

// MARK: - Pictures that become textures

static uint32_t asideBytes(const Aside *aside) { return aside->stride * aside->height * 2; }
// Whether the program has written over it since. At its ends there may be something else in the same 4 KB.
static int isOverwritten(const Dreamcast *machine, const Aside *aside) {
    for (uint32_t page = (aside->start + 4095) >> 12; page < (aside->start + asideBytes(aside)) >> 12; page++) if (machine->videoMarks[page] > aside->mark) return 1;
    return 0;
}
// Into the texture memory, for whoever wants it in another way than the GPU has it.
static void writeAside(PowerVR *chip, Dreamcast *machine, Aside *aside) {
    uint32_t times = (uint32_t)aside->times, row = aside->sides[0] * times, *texels = malloc((size_t)row * aside->sides[1] * times * 4);
    aside->isThere = 0;
    if (!texels) return;
    if (f3TakeTexels(chip->space, aside->colors[aside->front], 0, 0, texels)) {
        for (uint32_t y = 0; y < aside->height; y++) for (uint32_t x = 0; x < aside->width; x++) {
            uint32_t texel = texels[(y * times + times / 2) * row + x * times + times / 2], r = texel & 255, g = texel >> 8 & 255, b = texel >> 16 & 255, a = texel >> 24;
            uint16_t to = (uint16_t)(aside->format == 1 ? r >> 3 << 11 | g >> 2 << 5 | b >> 3 : aside->format == 2 ? a >> 4 << 12 | r >> 4 << 8 | g >> 4 << 4 | b >> 4 : (aside->isOpaque || a > 127 ? 0x8000u : 0) | r >> 3 << 10 | g >> 3 << 5 | b >> 3);
            memcpy(machine->video + aside->start + (y * aside->stride + x) * 2, &to, 2);
        }
        machine->writes++;
        for (uint32_t page = aside->start >> 12; page <= (aside->start + asideBytes(aside) - 1) >> 12; page++) machine->videoMarks[page] = machine->writes;
    }
    free(texels);
}
// The one that has what a texture is to show; what lies in the way of others is written into the memory, or was written over.
static Aside *asideAt(PowerVR *chip, Dreamcast *machine, uint32_t start, uint32_t byteCount, uint32_t row, uint32_t width, uint32_t height, int format) {
    for (int index = 0; index < MOST_ASIDES; index++) {
        Aside *aside = &chip->asides[index];
        if (!aside->isThere || start >= aside->start + asideBytes(aside) || aside->start >= start + byteCount) continue;
        if (isOverwritten(machine, aside)) { aside->isThere = 0; continue; }
        if (start == aside->start && format == (int)aside->format && row == aside->stride && width == aside->sides[0] && height == aside->sides[1]) { aside->seen = chip->picture; return aside; }
        writeAside(chip, machine, aside);
    }
    return NULL;
}
static uint32_t sideFor(uint32_t count) { uint32_t side = 8; while (side < count) side *= 2; return side; }
// Where the picture of now goes, as the registers say. NULL: it is of a kind that no texture can have.
static Aside *beginAside(PowerVR *chip, Dreamcast *machine) {
    uint32_t control = GRAPHICS(0x5F8048), kind = control & 7, start = GRAPHICS(0x5F8060) & (DC_VIDEO - 4), stride = (GRAPHICS(0x5F804C) & 0x1FF) * 4, width = (GRAPHICS(0x5F8068) >> 16 & 0x7FF) + 1, height = (GRAPHICS(0x5F806C) >> 16 & 0x3FF) + 1;
    if (kind > 3 || !stride || stride > 1024 || start + stride * height * 2 > DC_VIDEO) return NULL;
    uint32_t sides[2] = { sideFor(stride), sideFor(height) };
    int shown = chip->height * chip->scale, times = chip->drawing & PvrOriginal ? 1 : (shown + 240) / 480;
    while (times > 1 && ((uint32_t)times * sides[0] > 4096 || (uint32_t)times * sides[1] > 4096)) times--;
    if (times < 1) times = 1;
    Aside *found = NULL, *oldest = &chip->asides[0];
    for (int index = 0; index < MOST_ASIDES; index++) {
        Aside *one = &chip->asides[index];
        int isSame = one->start == start && one->sides[0] == sides[0] && one->sides[1] == sides[1] && one->times == times && one->colors[0];
        if (isSame) found = one;
        else if (one->isThere && start < one->start + asideBytes(one) && one->start < start + stride * height * 2) one->isThere = 0;
        if (one->seen < oldest->seen) oldest = one;
    }
    if (!found) {
        found = oldest;
        if (found->colors[0]) { for (int index = 0; index < 2; index++) f3ForgetTexture(chip->space, found->colors[index]); f3ForgetTexture(chip->space, found->depth); }
        *found = (Aside){ .start = start, .times = times, .sides = { sides[0], sides[1] } };
        F3TextureDescription made = { .width = (int)sides[0] * times, .height = (int)sides[1] * times, .format = F3Bytes };
        for (int index = 0; index < 2; index++) found->colors[index] = f3MakeTexture(chip->space, &made);
        made.format = F3DepthStencil;
        found->depth = f3MakeTexture(chip->space, &made);
    }
    found->stride = stride; found->width = width < stride ? width : stride; found->height = height;
    found->format = kind == 3 ? 0 : kind;
    found->isOpaque = kind == 1 || (kind == 0 && control >> 15 & 1);
    found->seen = chip->picture;
    return found;
}

// Programs that want no fog leave it on with an empty table, or with a density by which everything is at the table's near end, where there is none.
static int hasNoFog(const Dreamcast *machine) {
    if ((int8_t)(GRAPHICS(0x5F80B8) & 255) > 60 && GRAPHICS(0x5F80B8) & 0xFF00 && !(GRAPHICS(0x5F83FC) & 255)) return 1;
    for (uint32_t index = 0; index < 128; index++) if (GRAPHICS(0x5F8200 + index * 4) & 0xFFFF) return 0;
    return 1;
}

static F3Texture textureOf(PowerVR *chip, Dreamcast *machine, uint32_t tsp, uint32_t tcw) {
    uint32_t width = 8u << (tsp >> 3 & 7), height = 8u << (tsp & 7), format = tcw >> 27 & 7, start = (tcw & 0x1FFFFF) << 3, isPacked = tcw >> 30 & 1, isTwisted = format == 5 || format == 6 || !(tcw >> 26 & 1), row = width;
    uint32_t bits = format == 5 ? 4 : format == 6 ? 8 : 16, isSmaller = (uint32_t)hasSmaller(tcw), palette = 0, paletteCount = 0, paletteFormat = GRAPHICS(0x5F8108) & 3, stride = 0;
    chip->isOpaque = 0;
    if (format == 7 || (format == 4 && !(chip->drawing & PvrBumps))) return chip->white;
    if (isSmaller) height = width;
    if (!isTwisted && tcw >> 25 & 1) { stride = GRAPHICS(0x5F80E4) & 31; if (stride) row = stride * 32; }
    if (format == 5) { palette = (tcw >> 21 & 63) << 4; paletteCount = 16; }
    if (format == 6) { palette = (tcw >> 25 & 3) << 8; paletteCount = 256; }
    uint32_t places = isPacked ? width / 2 * (height / 2) : row * height, before = 0;
    int levels = 1;
    if (isSmaller) { // its smaller pictures come first; the last one, of a single texel, is kept in a way of its own and left out
        before = beforeLevel(width, isPacked, bits);
        while (width >> levels > 1) levels++;
    }
    uint32_t byteCount = isPacked ? 2048 + before + places : before + places * bits / 8;
    if (start + byteCount > DC_VIDEO) return chip->white;
    const uint8_t *from = machine->video + start;
    const Aside *aside = asideAt(chip, machine, start, byteCount, row, width, height, isTwisted || isPacked || isSmaller ? -1 : (int)format);
    if (aside) { chip->isOpaque = aside->isOpaque; return aside->colors[aside->front]; }
    // If nobody has written there since it was looked at, it is the same.
    uint32_t changed = paletteCount ? machine->paletteMark : 0;
    for (uint32_t page = start >> 12; page <= (start + byteCount - 1) >> 12; page++) if (machine->videoMarks[page] > changed) changed = machine->videoMarks[page];
    for (int index = 0; index < chip->textureCount; index++) {
        Kept *one = &chip->textures[index];
        if (one->tcw == tcw && one->tsp == (tsp & 63) && one->stride == stride && one->looked >= changed) { one->seen = chip->picture; return one->name; }
    }
    uint64_t sum = sumOf(from, byteCount);
    if (paletteCount) sum = sum * 31 + sumOf((const uint8_t *)(machine->graphics + 0x1000 / 4 + palette), paletteCount * 4) + paletteFormat;
    Kept *kept = NULL, *oldest = &chip->textures[0];
    for (int index = 0; index < chip->textureCount; index++) {
        Kept *one = &chip->textures[index];
        if (one->tcw == tcw && one->tsp == (tsp & 63) && one->stride == stride && one->sum == sum) { one->seen = chip->picture; one->looked = machine->writes; return one->name; }
        if (one->seen < oldest->seen) oldest = one;
    }
    if (chip->textureCount < MOST_TEXTURES) kept = &chip->textures[chip->textureCount++];
    else { kept = oldest; f3ForgetTexture(chip->space, kept->name); }

    *kept = (Kept){ tcw, tsp & 63, stride, sum, f3MakeTexture(chip->space, &(F3TextureDescription){ .width = (int)width, .height = (int)height, .levels = levels, .format = F3Bytes }), chip->picture, machine->writes };
    const Kind kind = { machine->graphics, from, format, bits, isPacked, isTwisted, palette, paletteFormat };
    const uint8_t *data = from + (isPacked ? 2048 : 0);
    for (int level = 0; level < levels; level++) {
        uint32_t side = width >> level;
        readTexels(&kind, data + (isSmaller ? beforeLevel(side, isPacked, bits) : 0), side, isSmaller ? side : height, isSmaller ? side : row, chip->texels);
        f3PutTexels(chip->space, kept->name, level, 0, 0, (int)(isSmaller ? side : height), chip->texels);
    }
    return kept->name;
}

// MARK: - States

enum { Opaque, PunchThrough, Transparent, KINDS, Second = KINDS, Volumes };       // Second: polygons once more, as they are where a volume is
enum { NoShadow, NeverShaded, CanBeDarker, CanBeShaded, IsShaded };       // where there are volumes: what is marked, the second one for castShadows to make darker all at once; and then what is drawn over the third
static uint32_t stateOf(PowerVR *chip, int kind, uint32_t isp, uint32_t tsp, int isSorted, int hasLevels, int isRich, int shadow, uint32_t needs) {
    static const enum F3Test tests[8] = { F3Never, F3Greater, F3Equal, F3GreaterEqual, F3Less, F3NotEqual, F3LessEqual, F3Always };      // for the chip more is nearer
    static const enum F3Factor factors[2][8] = { { F3Zero, F3One, F3AimColor, F3OtherAimColor, F3SourceAlpha, F3OtherSourceAlpha, F3AimAlpha, F3OtherAimAlpha }, { F3Zero, F3One, F3SourceColor, F3OtherSourceColor, F3SourceAlpha, F3OtherSourceAlpha, F3AimAlpha, F3OtherAimAlpha } };
    uint32_t test = isSorted ? 6 : isp >> 29, writes = !isSorted && !(isp >> 26 & 1), source = tsp >> 29, aim = tsp >> 26 & 7, blends = kind == Transparent, wraps = tsp >> 15 & 15, isSmooth = (tsp >> 13 & 3) != 0;
    uint32_t key = test | writes << 3 | blends << 4 | wraps << 11 | isSmooth << 15 | (uint32_t)hasLevels << 16 | (uint32_t)isRich << 17 | (uint32_t)shadow << 18 | (isRich ? 0 : needs << 21);
    if (blends) key |= source << 5 | aim << 8;
    for (int index = 0; index < chip->stateCount; index++) if (chip->states[index].key == key) return chip->states[index].name;
    if (chip->stateCount == MOST_STATES) return chip->states[0].name;
    const F3StencilSide side = shadow == IsShaded ? (F3StencilSide){ .test = F3Equal, .reference = 193, .reads = 193 } : (F3StencilSide){ .test = F3Always, .reference = shadow == CanBeShaded ? 192 : shadow == CanBeDarker ? 128 : 0, .writes = 255, .passes = F3Replace };
    F3State made = f3MakeState(chip->space, &(F3StateDescription){ .program = isRich ? chip->rich : programFor(chip, needs),
        .attributes = { { 0, 0, 4, 0, 0, F3Float, 0 }, { 0, 1, 2, 0, 0, F3Float, 16 }, { 0, 2, 4, 1, 0, F3UnsignedByte, 24 }, { 0, 3, 4, 1, 0, F3UnsignedByte, 28 }, { 0, 4, 4, 1, 0, F3UnsignedByte, 32 }, { 0, 5, 4, 0, 0, F3Float, 36 } }, .attributeCount = 6, .streams = { { sizeof(Corner), 0 } },
        .looks = { { .isSmooth = (int)isSmooth, .levels = !hasLevels ? F3OneLevel : isSmooth ? F3SmoothLevels : F3NearestLevel, .across = wraps & 2 ? F3Clamp : wraps & 8 ? F3Mirror : F3Repeat, .down = wraps & 1 ? F3Clamp : wraps & 4 ? F3Mirror : F3Repeat } },
        .depthTest = shadow == IsShaded ? F3Equal : tests[test], .writesDepth = writes && shadow != IsShaded, .hasStencil = shadow != NoShadow, .front = side, .back = side, .blends = (int)blends,
        .color = { factors[0][source], factors[1][aim], F3Add }, .alpha = { factors[0][source], factors[1][aim], F3Add } });
    chip->states[chip->stateCount].key = key; chip->states[chip->stateCount++].name = made;
    return made;
}

// MARK: - Lists

typedef struct { float x, y, z, u, v; uint32_t color, offset; } Point;      // colors: 0xAARRGGBB
static float number(uint32_t word) { float value; memcpy(&value, &word, 4); return value; }
static float halfNumber(uint32_t half) { return number(half << 16); }
static uint32_t part(float value) { return value > 0 ? value < 1 ? (uint32_t)(value * 255 + 0.5f) : 255 : 0; }
static uint32_t colorFrom(const uint32_t words[4]) { return part(number(words[0])) << 24 | part(number(words[1])) << 16 | part(number(words[2])) << 8 | part(number(words[3])); }
static uint32_t lit(const float face[4], float light) { light = light > 0 ? light < 1 ? light : 1 : 0; return part(face[0]) << 24 | part(face[1] * light) << 16 | part(face[2] * light) << 8 | part(face[3] * light); }

#define NO_LOOK UINT32_MAX
typedef struct { uint32_t control, isp, tsp, tcw; int kind, isTextured, isSmooth, hasOffset, isSimple; uint32_t looks[2][2][2]; uint8_t how[4]; Look look; uint32_t needs; int hasLevels, isSorting, isRich, shadow, isDarker; } Material;     // looks: whether it is bright, whether it keeps to its texture, and whether anything is added; NO_LOOK: nothing was so yet. isSimple: in the shadow it is darker and nothing else, but for what is bright: more than white, which is made darker before it ends at white

// Pictures are often put together from pieces, each with a texture of its own. At the size they were made for, a pixel is a texel; larger, those at
// the edge of a piece would be mixed with what is beyond it, which is the texture's other side: lines between the pieces. So what lies flat keeps
// to the middle of its outermost texels. What leans may go on beyond.
static void setReach(const Material *material, const Point *const three[3], float reach[4]) {
    float z = three[0]->z, close = z * 0.00001f, half[2] = { 0.5f / (float)(8u << (material->tsp >> 3 & 7)), 0.5f / (float)(8u << (material->tsp & 7)) };
    reach[0] = reach[1] = -1e9f; reach[2] = reach[3] = 1e9f;
    if (!material->isTextured || fabs((double)(three[1]->z - z)) > (double)close || fabs((double)(three[2]->z - z)) > (double)close) return;
    if (material->tcw >> 31 && !(material->tcw >> 26 & 1)) half[1] = half[0];       // with smaller pictures it is a square
    for (int side = 0; side < 2; side++) {
        float least = 1e9f, most = -1e9f;
        for (int index = 0; index < 3; index++) { float at = side ? three[index]->v : three[index]->u; if (at < least) least = at; if (at > most) most = at; }
        float middle = (least + most) / 2;
        reach[side] = most - least > half[side] * 2 ? least + half[side] : middle;
        reach[side + 2] = most - least > half[side] * 2 ? most - half[side] : middle;
    }
}

static uint32_t lookAt(PowerVR *chip, const Look *look) {
    for (uint32_t back = 1; back <= 2 && back <= chip->lookCount; back++) if (memcmp(&chip->looks[chip->lookCount - back], look, sizeof *look) == 0) return chip->lookCount - back;
    if (chip->lookCount < MOST_CORNERS / 3) chip->looks[chip->lookCount++] = *look;
    return chip->lookCount - 1;
}

static uint32_t lookOf(PowerVR *chip, Material *material, int isBright, int hasEnds, int hasOffset) {
    uint32_t *look = &material->looks[isBright][hasEnds][hasOffset], needs = material->needs | (hasEnds ? NeedsEnds : 0) | (hasOffset ? NeedsOffset : 0);
    if (*look != NO_LOOK) return *look;
    int isAgain = material->isDarker && (isBright || !material->isSimple);
    Look made = material->look;
    made.state = stateOf(chip, material->kind, material->isp, material->tsp, material->isSorting, material->hasLevels, material->isRich, isAgain ? CanBeShaded : material->isDarker ? CanBeDarker : material->shadow, needs);
    if (isAgain) made.shaded = stateOf(chip, material->kind, material->isp, material->tsp, 0, material->hasLevels, 1, IsShaded, 0);
    return *look = lookAt(chip, &made);
}

static void addTriangle(PowerVR *chip, Material *material, const Point *a, const Point *b, const Point *c, int isTurned) {
    const Point *three[3] = { a, b, c };
    float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    uint32_t culls = material->isp >> 27 & 3;
    if (isTurned) area = -area;
    if ((culls == 2 && area < 0) || (culls == 3 && area > 0) || !(area == area)) return;
    if (chip->cornerCount + 3 > MOST_CORNERS || !(a->z > 0) || !(b->z > 0) || !(c->z > 0) || isinf(a->z) || isinf(b->z) || isinf(c->z)) return;
    uint32_t number = chip->cornerCount / 3;
    int isBright = 0;
    uint32_t added = 0;
    float reach[4];
    setReach(material, three, reach);
    for (int index = 0; index < 3; index++) {
        uint32_t color = (material->isSmooth ? three[index] : c)->color, offset = material->hasOffset ? (material->isSmooth ? three[index] : c)->offset : 0;
        if (!(material->tsp >> 20 & 1)) color |= 0xFF000000u;
        added |= offset & 0xFFFFFF;
        for (int shift = 0; shift < 24; shift += 8) isBright |= (color >> shift & 255) + (offset >> shift & 255) > 255;
        Corner *to = &chip->corners[chip->cornerCount++];
        *to = (Corner){ three[index]->x, three[index]->y, three[index]->z, 0, three[index]->u, three[index]->v, { (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color, (uint8_t)(color >> 24) }, { (uint8_t)(offset >> 16), (uint8_t)(offset >> 8), (uint8_t)offset, (uint8_t)(offset >> 24) }, { 0 }, { 0 } };
        memcpy(to->how, material->how, 4); memcpy(to->reach, reach, sizeof reach);
    }
    chip->triangles[number] = (Triangle){ number * 3, lookOf(chip, material, isBright && material->isSimple, reach[0] > -1e8f, added != 0), a->z + b->z + c->z };
}

static void setLook(PowerVR *chip, Dreamcast *machine, Material *material, const int area[4], int isSorted, int isSecond) {
    uint32_t tsp = material->tsp, isSorting = material->kind == Transparent && isSorted, fog = tsp >> 22 & 3, hasFog = chip->drawing & PvrFog && fog != 2 && (fog != 1 || material->hasOffset) && (fog || !chip->isClear), hasBumps = material->isTextured && (material->tcw >> 27 & 7) == 4 && chip->drawing & PvrBumps;
    int shadow = !chip->volumeCount || material->kind == Transparent ? NoShadow : isSecond ? IsShaded : material->control >> 7 & 1 ? CanBeShaded : NeverShaded, isDarker = shadow == CanBeShaded && GRAPHICS(0x5F8074) >> 8 & 1;
    int hasLevels = material->isTextured && chip->drawing & PvrDistant && hasSmaller(material->tcw), isRich = hasFog || hasBumps;
    material->isSimple = isDarker && !isRich && (!material->isTextured || tsp >> 6 & 1);        // the color times the texture
    chip->isOpaque = 0;
    material->look = (Look){ 0, 0, material->isTextured ? textureOf(chip, machine, tsp, material->tcw) : chip->white, { area[0], area[1], area[2], area[3] } };
    material->hasLevels = hasLevels; material->isSorting = (int)isSorting; material->isRich = isRich; material->shadow = shadow; material->isDarker = isDarker;
    material->needs = (material->isTextured ? (tsp >> 6 & 3) | (tsp >> 19 & 1 || chip->isOpaque ? NeedsSolid : 0) : 4) | (material->kind == PunchThrough ? NeedsKind : 0) | (isSorting ? NeedsSorting : 0);
    memset(material->looks, 0xFF, sizeof material->looks);
    material->how[0] = (uint8_t)((material->isTextured ? tsp >> 6 & 3 : 3) + (hasBumps ? 4 : 0));
    material->how[1] = tsp >> 19 & 1 || chip->isOpaque ? 0 : 255;
    material->how[2] = material->kind == PunchThrough ? (uint8_t)((GRAPHICS(0x5F811C) & 255) ? GRAPHICS(0x5F811C) & 255 : 1) : 0;
    material->how[3] = (uint8_t)(!hasFog ? 0 : fog == 0 ? 2 : fog);
}

static void addSprite(PowerVR *chip, Material *material, const uint32_t w[16], uint32_t color, uint32_t offset) {
    Point p[4];
    for (int index = 0; index < 3; index++) p[index] = (Point){ number(w[1 + index * 3]), number(w[2 + index * 3]), number(w[3 + index * 3]), halfNumber(w[13 + index] >> 16), halfNumber(w[13 + index] & 0xFFFF), color, offset };
    // The fourth lies in the plane of the others.
    float x = number(w[10]), y = number(w[11]), ax = p[0].x - p[1].x, ay = p[0].y - p[1].y, cx = p[2].x - p[1].x, cy = p[2].y - p[1].y, area = ax * cy - ay * cx, s, t;
    if (area == 0) return;
    s = ((x - p[1].x) * cy - (y - p[1].y) * cx) / area; t = (ax * (y - p[1].y) - ay * (x - p[1].x)) / area;
    #define PLANE(field) (p[1].field + s * (p[0].field - p[1].field) + t * (p[2].field - p[1].field))
    p[3] = (Point){ x, y, PLANE(z), PLANE(u), PLANE(v), color, offset };
    addTriangle(chip, material, &p[0], &p[1], &p[2], 0);
    addTriangle(chip, material, &p[0], &p[2], &p[3], 0);
}

// A side of a volume. Where it goes on for ever its distance has no end.
static void addVolumeSide(PowerVR *chip, const uint32_t w[16], uint32_t kind) {
    if (chip->volumeCount + 3 > MOST_VOLUME) return;
    Corner *three = chip->volumes + chip->volumeCount;
    for (int index = 0; index < 3; index++) {
        float x = number(w[1 + index * 3]), y = number(w[2 + index * 3]), z = number(w[3 + index * 3]);
        if (!(fabs((double)x) < 1e9) || !(fabs((double)y) < 1e9) || !(z < 1e9f)) return;
        three[index] = (Corner){ .x = x, .y = y, .z = z > 0.000001f ? z : 0.000001f };
    }
    chip->volumeKinds[chip->volumeCount / 3] = kind;
    chip->volumeCount += 3;
}

// All of one kind: they become triangles, in their order. isSecond: only those that are something else where a volume is, as they are there. Volumes: the solid things'.
static void readLists(PowerVR *chip, Dreamcast *machine, int wanted, int isSorted, int isSecond) {
    static const int kinds[8] = { Opaque, -1, Transparent, -1, PunchThrough, -1, -1, -1 };
    int list = -1, isSprite = 0, strip = 0, isVolume = 0, area[4] = { 0, 0, 0, 0 };
    float face[4] = { 1, 1, 1, 1 }, faceOffset[4] = { 0, 0, 0, 0 };
    uint32_t spriteColor = 0, spriteOffset = 0, volume = 0, w[16], tiles[4] = { 0, 0, 39, 14 };
    Material material = { .kind = -1 };
    Point points[3];
    for (uint32_t at = wanted == Volumes ? machine->volumesAt : 0, end = wanted == Volumes ? machine->volumesEnd : machine->listBytes; at + 32 <= end; at += 32) {
        memcpy(w, machine->list + at, 32);
        uint32_t control = w[0], kind = control >> 29;
        int isLong = 0, colors = control >> 4 & 3, isTextured = control >> 3 & 1, isDouble = control >> 6 & 1;
        if (kind == 0) { list = -1; strip = 0; continue; }
        if (kind == 1) { memcpy(tiles, w + 4, 16); continue; }
        if (kind == 4 || kind == 5) {
            if (list < 0) list = control >> 24 & 7;
            isVolume = list == 1 || list == 3; isSprite = kind == 5; strip = 0;
            isLong = kind == 4 && !isVolume && colors == 2 && (isDouble || (isTextured && control >> 2 & 1));
        } else if (kind == 7) { // as its polygon says
            colors = material.control >> 4 & 3; isTextured = material.control >> 3 & 1; isDouble = material.control >> 6 & 1;
            isLong = isSprite || isVolume || (isTextured && (colors == 1 || isDouble));
        } else continue;
        if (isLong) { at += 32; if (at + 32 > machine->listBytes) return; memcpy(w + 8, machine->list + at, 32); }
        if (isVolume) {
            if (wanted != Volumes || list != 1) continue;
            if (kind == 4) volume = ((volume >> 2) + 1) << 2 | (w[1] >> 29 & 3); else if (kind == 7) addVolumeSide(chip, w, volume);
            continue;
        }
        if (wanted == Volumes) continue;
        if (kind != 7) {
            material.control = control; material.isp = w[1]; material.tsp = w[2]; material.tcw = w[3]; material.kind = kinds[list & 7];
            int isOther = isSecond && isDouble && !isSprite;
            if (isOther) { material.tsp = w[4]; material.tcw = w[5]; }
            material.isTextured = isTextured; material.isSmooth = isSprite ? 0 : control >> 1 & 1; material.hasOffset = isTextured && control >> 2 & 1;
            if (isSprite) { spriteColor = w[4]; spriteOffset = w[5]; }
            else if (colors == 2) { const uint32_t *from = isOther ? w + 12 : isLong ? w + 8 : w + 4; for (int index = 0; index < 4; index++) { face[index] = number(from[index]); if (isLong && !isDouble) faceOffset[index] = number(w[12 + index]); } }
            if (isSecond && (!isOther || !(control >> 7 & 1))) material.kind = -1;
            if (material.kind != wanted) continue;
            if ((control >> 16 & 3) == 2) { area[0] = (int)(tiles[0] & 63) * 32; area[1] = 480 - (int)((tiles[3] & 31) + 1) * 32; area[2] = (int)((tiles[2] & 63) + 1) * 32; area[3] = 480 - (int)(tiles[1] & 31) * 32; }
            else area[0] = area[1] = area[2] = area[3] = 0;
            setLook(chip, machine, &material, area, isSorted, isSecond);
            continue;
        }
        if (material.kind != wanted) continue;
        if (isSprite) { addSprite(chip, &material, w, spriteColor, spriteOffset); continue; }
        Point point = { number(w[1]), number(w[2]), number(w[3]), 0, 0, 0, 0 };
        const uint32_t *own = isSecond ? w + 8 : w + 4;
        if (isTextured) {
            if (material.control & 1) { point.u = halfNumber(own[0] >> 16); point.v = halfNumber(own[0] & 0xFFFF); } else { point.u = number(own[0]); point.v = number(own[1]); }
            if (colors == 0) { point.color = own[2]; point.offset = own[3]; }
            else if (colors == 1) { point.color = colorFrom(w + 8); point.offset = colorFrom(w + 12); }
            else { point.color = lit(face, number(own[2])); point.offset = lit(faceOffset, number(own[3])); }
        } else if (colors == 1) point.color = colorFrom(w + 4);
        else { uint32_t word = w[isSecond ? 5 : isDouble ? 4 : 6]; point.color = colors == 0 ? word : lit(face, number(word)); }
        points[strip < 2 ? strip : 2] = point;
        if (++strip >= 3) { addTriangle(chip, &material, &points[0], &points[1], &points[2], !(strip & 1)); points[0] = points[1]; points[1] = points[2]; }
        if (control >> 28 & 1) strip = 0;
    }
}

// The farthest first; those as far as each other stay in their order.
static void sortTriangles(PowerVR *chip, uint32_t first, uint32_t count) {
    Triangle *from = chip->triangles + first, *to = chip->spare;
    for (uint32_t run = 1; run < count; run *= 2) {
        for (uint32_t start = 0; start < count; start += run * 2) {
            uint32_t a = start, middle = start + run < count ? start + run : count, b = middle, end = start + run * 2 < count ? start + run * 2 : count, at = start;
            while (a < middle || b < end) to[at++] = b >= end || (a < middle && from[a].depth <= from[b].depth) ? from[a++] : from[b++];
        }
        Triangle *one = from; from = to; to = one;
    }
    if (from != chip->triangles + first) memcpy(chip->triangles + first, from, count * sizeof *from);
}

// Depths have to lie between 0 and 1. Whatever shows a score is often a thousand times nearer than all the rest, and flat: what is nearer than
// the nearest that leans shares a tenth, so that the rest is not crowded together at the far end.
static void setDepths(PowerVR *chip) {
    float knee = 0;
    int isFar = 0;
    for (uint32_t at = 0; at < chip->cornerCount; at += 3) {
        const Corner *three = chip->corners + at;
        float most = three[0].z > three[1].z ? three[0].z : three[1].z;
        if (three[2].z > most) most = three[2].z;
        if ((three[0].z != three[1].z || three[1].z != three[2].z) && most > knee) knee = most;
    }
    for (uint32_t at = 0; at < chip->cornerCount; at++) if (chip->corners[at].z > knee) isFar = 1;
    if (knee == 0) for (uint32_t at = 0; at < chip->cornerCount; at++) if (chip->corners[at].z < 2 && chip->corners[at].z > knee) knee = chip->corners[at].z;     // all is flat
    if (knee == 0) { isFar = 0; for (uint32_t at = 0; at < chip->cornerCount; at++) if (chip->corners[at].z > knee) knee = chip->corners[at].z; }                  // and near
    for (uint32_t at = 0; at < chip->cornerCount; at++) {
        Corner *corner = &chip->corners[at];
        float near = corner->z <= knee ? corner->z / knee * (isFar ? 0.9f : 0.999f) : 0.9f + (1 - knee / corner->z) * 0.099f;
        corner->depth = 1 - near;
    }
}

// How many transparent triangles are behind each other somewhere, at most: of what is around them, on a coarse grid.
static int countLayers(const PowerVR *chip) {
    static uint16_t cells[15][20];
    int most = 0;
    memset(cells, 0, sizeof cells);
    for (uint32_t index = chip->starts[Transparent]; index < chip->starts[Transparent] + chip->counts[Transparent]; index++) {
        const Corner *three = chip->corners + chip->triangles[index].first;
        float least[2] = { 639, 479 }, last[2] = { 0, 0 };
        for (int corner = 0; corner < 3; corner++) {
            float x = three[corner].x, y = three[corner].y;
            if (x < least[0]) least[0] = x;
            if (x > last[0]) last[0] = x;
            if (y < least[1]) least[1] = y;
            if (y > last[1]) last[1] = y;
        }
        if (last[0] <= 0 || last[1] <= 0 || least[0] >= 639 || least[1] >= 479) continue;
        int left = least[0] > 0 ? (int)least[0] / 32 : 0, right = last[0] < 639 ? (int)last[0] / 32 : 19, top = least[1] > 0 ? (int)least[1] / 32 : 0, bottom = last[1] < 479 ? (int)last[1] / 32 : 14;
        for (int y = top; y <= bottom; y++) for (int x = left; x <= right; x++) if (cells[y][x] < 60000 && ++cells[y][x] > most) most = cells[y][x];
    }
    return most;
}

// Whether two triangles have no point of the picture in common but at their edges: then one side of one of them has the other one behind it.
static int areApart(const Corner *one, const Corner *other) {
    for (int turn = 0; turn < 2; turn++) {
        const Corner *a = turn ? other : one, *b = turn ? one : other;
        for (int index = 0; index < 3; index++) {
            const Corner *from = &a[index], *to = &a[(index + 1) % 3], *last = &a[(index + 2) % 3];
            float x = to->x - from->x, y = to->y - from->y, inside = x * (last->y - from->y) - y * (last->x - from->x);
            int isBehind = inside != 0;
            for (int corner = 0; corner < 3 && isBehind; corner++) { float side = x * (b[corner].y - from->y) - y * (b[corner].x - from->x); isBehind = inside > 0 ? side <= 0 : side >= 0; }
            if (isBehind) return 1;
        }
    }
    return 0;
}
// What is transparent is in order by its middles. Where each is behind all that come after it and are at the same place, that order is right for every pixel already:
// so it is for what is flat, as menus are, which are as large as the picture and would take the longest to be sorted by pixels.
static int isInOrder(const PowerVR *chip) {
    const Triangle *triangles = chip->triangles + chip->starts[Transparent];
    uint32_t count = chip->counts[Transparent];
    float nearest = -1;                 // of those before
    for (uint32_t index = 0; index < count; index++) {
        const Corner *three = chip->corners + triangles[index].first;
        float least = three[0].z < three[1].z ? three[0].z : three[1].z, most = three[0].z > three[1].z ? three[0].z : three[1].z;
        if (three[2].z < least) least = three[2].z;
        if (three[2].z > most) most = three[2].z;
        if (least < nearest) for (uint32_t before = 0; before < index; before++) {
            const Corner *other = chip->corners + triangles[before].first;
            if ((other[0].z > least || other[1].z > least || other[2].z > least) && !areApart(three, other)) return 0;
        }
        if (most > nearest) nearest = most;
    }
    return 1;
}

// From back to front nearly each transparent triangle looks different from the one before, and each change is a draw of its own, which costs a GPU more than such a
// triangle. So each goes to those before it that look the same, if it has no pixel in common with any that it passes on its way: then nobody can see that.
#define MOST_PASSED 64                      // groups
typedef struct { float left, top, right, bottom; uint32_t look, first, last; } Group;      // first and last: of its triangles, in `follows`
static uint32_t knownLook(const PowerVR *chip, uint32_t number, uint32_t turn) { // the first one that is the same. turn: another number for each picture
    static struct { uint32_t turn, look; } places[4096];
    const Look *look = &chip->looks[number];
    uint32_t place = (look->state * 31 + look->texture * 17 + (uint32_t)look->area[0] + (uint32_t)look->area[1] * 7) & 4095;
    for (; places[place].turn == turn; place = (place + 1) & 4095) if (memcmp(&chip->looks[places[place].look], look, sizeof *look) == 0) return places[place].look;
    places[place].turn = turn; places[place].look = number;
    return number;
}
static void gatherAlike(PowerVR *chip) {
    static Group groups[MOST_GATHERED];
    static float boxes[MOST_GATHERED][4];
    static uint32_t follows[MOST_GATHERED], turn;
    Triangle *triangles = chip->triangles + chip->starts[Transparent];
    uint32_t count = chip->counts[Transparent], groupCount = 0, before = UINT32_MAX, known = 0, to = 0;
    if (count > MOST_GATHERED) return;
    turn++;
    for (uint32_t index = 0; index < count; index++) {
        const Corner *three = chip->corners + triangles[index].first;
        float *box = boxes[index];
        box[0] = box[2] = three->x; box[1] = box[3] = three->y;
        for (int corner = 1; corner < 3; corner++) {
            if (three[corner].x < box[0]) box[0] = three[corner].x;
            if (three[corner].y < box[1]) box[1] = three[corner].y;
            if (three[corner].x > box[2]) box[2] = three[corner].x;
            if (three[corner].y > box[3]) box[3] = three[corner].y;
        }
        if (triangles[index].look != before) known = knownLook(chip, before = triangles[index].look, turn);
        Group *found = NULL;
        for (uint32_t back = 1; back <= groupCount && back <= MOST_PASSED && !found; back++) {
            Group *group = &groups[groupCount - back];
            if (group->look == known) { found = group; break; }
            if (box[0] > group->right || group->left > box[2] || box[1] > group->bottom || group->top > box[3]) continue;
            int isFree = 1;
            for (uint32_t one = group->first; isFree; one = follows[one]) {
                const float *other = boxes[one];
                isFree = box[0] > other[2] || other[0] > box[2] || box[1] > other[3] || other[1] > box[3] || areApart(three, chip->corners + triangles[one].first);
                if (one == group->last) break;
            }
            if (!isFree) break;
        }
        if (found) {
            follows[found->last] = index; found->last = index;
            if (box[0] < found->left) found->left = box[0];
            if (box[1] < found->top) found->top = box[1];
            if (box[2] > found->right) found->right = box[2];
            if (box[3] > found->bottom) found->bottom = box[3];
        } else groups[groupCount++] = (Group){ box[0], box[1], box[2], box[3], known, index, index };
    }
    for (uint32_t number = 0; number < groupCount; number++) for (uint32_t one = groups[number].first;; one = follows[one]) {
        chip->spare[to++] = triangles[one];
        if (one == groups[number].last) break;
    }
    memcpy(triangles, chip->spare, count * sizeof *triangles);
}

// MARK: - Score and text in a wide picture

#define SCORE_DEPTH 3.4f                // what is flat and as near as this is the score; the scene ends at 3.34
#define MOST_PIECES 512
typedef struct { float left, top, right, bottom; uint32_t triangle; int group, stays; } Piece;
static Piece pieceOf(const Corner *three, uint32_t triangle) {
    Piece piece = { three->x, three->y, three->x, three->y, triangle, 0, 0 };
    for (int index = 1; index < 3; index++) {
        if (three[index].x < piece.left) piece.left = three[index].x;
        if (three[index].x > piece.right) piece.right = three[index].x;
        if (three[index].y < piece.top) piece.top = three[index].y;
        if (three[index].y > piece.bottom) piece.bottom = three[index].y;
    }
    return piece;
}
static int isFlat(const Corner *three) { return three[0].z == three[1].z && three[1].z == three[2].z; }
static int coversAll(const Piece *piece) { return piece->left <= 0 && piece->right >= 639 && piece->top <= 0 && piece->bottom >= 479; }
static void narrow(Corner *three, float middle) { for (int index = 0; index < 3; index++) three[index].x = middle + (three[index].x - middle) * 0.75f; }

// While something is played, which the gear at the right below says: what is above and below, and small text, goes to the side that it is nearer to,
// all pieces that touch each other together; the rest, as signs over somebody in the scene, stays where it is. All of a table is in the middle. What covers everything, as when it gets dark, still does.
static void pinScore(PowerVR *chip) {
    static Piece pieces[MOST_PIECES];
    uint32_t first = chip->starts[Transparent], end = first + chip->counts[Transparent];
    int count = 0, isPlayed = 0;
    for (uint32_t index = first; index < end && !isPlayed; index++) {
        const Corner *three = chip->corners + chip->triangles[index].first;
        if (!isFlat(three) || three->z < SCORE_DEPTH) continue;
        Piece piece = pieceOf(three, index);
        isPlayed = piece.top > 360 && piece.left > 427 && piece.right <= 640 && piece.bottom <= 480 && piece.right - piece.left >= 50 && piece.bottom - piece.top >= 50;     // letters are smaller
    }
    for (uint32_t index = first; index < end; index++) {
        Corner *three = chip->corners + chip->triangles[index].first;
        if (!isFlat(three) || three->z < SCORE_DEPTH) continue;
        Piece piece = pieceOf(three, index);
        float middle = (piece.top + piece.bottom) / 2;
        if (coversAll(&piece)) continue;
        if (!isPlayed || piece.right - piece.left > 300 || count == MOST_PIECES) { narrow(three, 320); continue; }
        piece.group = count; piece.stays = middle >= 120 && middle <= 360 && piece.bottom - piece.top > 24;
        pieces[count++] = piece;
    }
    for (int one = 0; one < count; one++) for (int other = 0; other < one; other++) {
        const Piece *a = &pieces[one], *b = &pieces[other];
        if (a->group == b->group || a->left > b->right + 8 || b->left > a->right + 8 || a->top > b->bottom + 8 || b->top > a->bottom + 8) continue;
        int from = a->group, to = b->group;
        for (int index = 0; index <= one; index++) if (pieces[index].group == from) pieces[index].group = to;
    }
    for (int one = 0; one < count; one++) {
        float left = 1e9f, right = -1e9f;
        int stays = 0;
        for (int other = 0; other < count; other++) if (pieces[other].group == pieces[one].group) {
            if (pieces[other].left < left) left = pieces[other].left;
            if (pieces[other].right > right) right = pieces[other].right;
            stays |= pieces[other].stays;
        }
        float middle = (left + right) / 2;
        narrow(chip->corners + chip->triangles[pieces[one].triangle].first, right - left > 400 ? 320 : stays ? middle : middle < 213 ? 0 : middle > 427 ? 640 : 320);
    }
}
// A menu is as on a television, in the middle, with nothing of it beside that; the scene in it has that shape already.
static void centerMenu(PowerVR *chip, int hasScene) {
    uint32_t count = chip->cornerCount / 3, before = UINT32_MAX, cut = 0;
    for (uint32_t index = 0; index < count; index++) {
        Triangle *triangle = &chip->triangles[index];
        Corner *three = chip->corners + triangle->first;
        Piece piece = pieceOf(three, index);
        if (coversAll(&piece) && chip->looks[triangle->look].texture == chip->white) continue;
        if (isFlat(three) && (!hasScene || index >= chip->starts[Transparent])) narrow(three, 320);
        if (triangle->look != before) {
            if (chip->lookCount == MOST_CORNERS / 3) return;
            Look look = chip->looks[before = triangle->look];
            int isWhole = !(look.area[0] | look.area[1] | look.area[2] | look.area[3]);
            look.area[0] = isWhole ? 80 : 80 + look.area[0] * 3 / 4; look.area[2] = isWhole || look.area[2] > 640 ? 560 : 80 + look.area[2] * 3 / 4;
            if (isWhole) look.area[3] = 480;
            chip->looks[cut = chip->lookCount++] = look;
        }
        triangle->look = cut;
    }
}
static void keepShapes(PowerVR *chip) {
    uint32_t leaning = 0, isMenu = 0;
    for (uint32_t index = 0; index < chip->cornerCount / 3; index++) {
        const Corner *three = chip->corners + chip->triangles[index].first;
        if (!isFlat(three)) leaning++; else if (index >= chip->starts[Transparent] && three->z == 1) isMenu = 1;        // the line that says which buttons there are
    }
    if (leaning < 50 || isMenu) centerMenu(chip, leaning >= 50); else pinScore(chip);
}

static uint32_t videoWord(const Dreamcast *machine, uint32_t address) { uint32_t word; memcpy(&word, machine->video + dcVideoPlace(address & (DC_VIDEO - 4)), 4); return word; }

// How large it is drawn: 640 x 480 or as it is shown. Smooth is what has four samples to a pixel, for which its program runs once. What is sorted by pixels cannot
// have those, and what is shown larger than it is drawn has none: that is drawn twice as large each way, and four become one. 4096 is the most there is. What has
// nearly that many pixels already is left as it is, both ways: a Raspberry Pi 5 takes 27 ms for 3840 x 2160, and 37 with samples. 0: straight to the picture that is shown.
static int prepareDrawing(PowerVR *chip, int isSortedByPixels, int *width, int *height) {
    int shownWidth = chip->width * chip->scale, shownHeight = chip->height * chip->scale;
    int isSampled = chip->drawing & PvrSmooth && !(chip->drawing & PvrOriginal) && shownWidth <= 3276 && shownHeight <= 3276;
    f3SetSmooth(chip->space, isSampled);
    *width = chip->drawing & PvrOriginal ? 640 : shownWidth; *height = chip->drawing & PvrOriginal ? 480 : shownHeight;
    if (isSampled && !isSortedByPixels) return 0;           // what others are sorted in stays, for the next one of them
    if (chip->drawing & PvrSmooth) {
        int longest = *width > *height ? *width : *height;
        if (longest <= 2048) { *width *= 2; *height *= 2; }
        else if (longest <= 3276) { *width = (int)((int64_t)*width * 4096 / longest); *height = (int)((int64_t)*height * 4096 / longest); }
    }
    int isApart = isSampled || *width != shownWidth || *height != shownHeight;
    if (chip->drawn && (!isApart || *width != chip->drawnWidth || *height != chip->drawnHeight)) {
        f3ForgetTexture(chip->space, chip->drawn); f3ForgetTexture(chip->space, chip->drawnDepth);
        chip->drawn = chip->drawnDepth = 0;
    }
    if (isApart && !chip->drawn) {
        chip->drawn = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = *width, .height = *height, .format = F3Bytes });
        chip->drawnDepth = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = *width, .height = *height, .format = F3DepthStencil });
        chip->drawnWidth = *width; chip->drawnHeight = *height;
    }
    return isApart;
}
static void gather(PowerVR *chip) {
    int isOriginal = chip->drawing & PvrOriginal, wide = isOriginal ? 640 : chip->width * chip->scale, high = isOriginal ? 480 : chip->height * chip->scale;
    const float cells[4] = { (float)wide, (float)high };
    f3Target(chip->space, &(F3Target){ 0 });
    f3Draw(chip->space, &(F3Draw){ .state = chip->gatherings[chip->drawnWidth % wide != 0 || chip->drawnHeight % high != 0], .streams = { chip->whole }, .count = 3, .textures = { chip->drawn }, .blocks = { cells } });
}

// Whether nothing of it can be in the picture.
static int isOutside(const Corner *three, float wide, float high) {
    return (three[0].x <= 0 && three[1].x <= 0 && three[2].x <= 0) || (three[0].y <= 0 && three[1].y <= 0 && three[2].y <= 0)
        || (three[0].x >= wide && three[1].x >= wide && three[2].x >= wide) || (three[0].y >= high && three[1].y >= high && three[2].y >= high);
}
// Triangles in their order; as many as look the same at once.
static void drawTriangles(PowerVR *chip, const Frame *frame, uint32_t index, uint32_t end, float across, float down) {
    while (index < end) {
        uint32_t last = index + 1, first, number = chip->triangles[index].look;
        const Look *look = &chip->looks[number];
        while (last < end && last - index < 1000 && memcmp(&chip->looks[chip->triangles[last].look], look, sizeof *look) == 0) last++;
        Corner *to = f3Stream(chip->space, (last - index) * 3, sizeof *to, &first);
        if (!to) return;
        uint32_t count = 0;
        for (uint32_t one = index; one < last; one++) {
            const Corner *three = chip->corners + chip->triangles[one].first;
            if (isOutside(three, frame->screen[0] * 2, frame->screen[1] * 2)) continue;
            memcpy(to + count, three, 3 * sizeof *to);
            count += 3;
        }
        index = last;
        if (!count) continue;
        F3Draw draw = { .state = look->state, .streams = { F3StreamBuffer }, .first = first, .count = count, .textures = { look->texture, chip->fogs }, .blocks = { frame } };
        int bottom = look->area[1], top = look->area[3];
        if (frame->screen[2] < 0) { bottom = 480 - look->area[3]; top = 480 - look->area[1]; }
        if (look->area[2] > 0) { draw.area[0] = (int)((float)look->area[0] * across); draw.area[1] = bottom > 0 ? (int)((float)bottom * down) : 0; draw.area[2] = (int)((float)look->area[2] * across + 0.99f); draw.area[3] = (int)((float)top * down + 0.99f); }
        f3Draw(chip->space, &draw);
        if (look->shaded && chip->shadedCount < MOST_SHADED) { chip->shaded[chip->shadedCount].look = number; chip->shaded[chip->shadedCount].first = first; chip->shaded[chip->shadedCount++].count = count; }
    }
}

// What is solid is there. The GPU finds what of it is in the volumes. Most of that is made darker all at once; the rest is drawn again, from the same corners, or as the polygons say for there.
static void castShadows(PowerVR *chip, const Dreamcast *machine, const Frame *frame, float across, float down) {
    uint32_t first, count = chip->counts[Volumes];
    Corner *to = f3Stream(chip->space, count * 3, sizeof *to, &first);
    if (!to) return;
    memcpy(to, chip->corners + chip->starts[Volumes] * 3, (size_t)count * 3 * sizeof *to);
    float least[2] = { 1e9f, 1e9f }, most[2] = { 0, 0 };        // where they are
    for (uint32_t index = 0; index < count * 3; index++) {
        if (to[index].x < least[0]) least[0] = to[index].x;
        if (to[index].x > most[0]) most[0] = to[index].x;
        if (to[index].y < least[1]) least[1] = to[index].y;
        if (to[index].y > most[1]) most[1] = to[index].y;
    }
    for (uint32_t index = 0, last; index < count; index = last) {
        for (last = index + 1; last < count && (!(chip->volumeKinds[last - 1] & 3) || chip->volumeKinds[last] == chip->volumeKinds[last - 1]); last++) {}
        F3Draw draw = { .state = chip->volumeStates[0], .streams = { F3StreamBuffer }, .first = first + index * 3, .count = (last - index) * 3, .blocks = { frame } };
        f3Draw(chip->space, &draw);
        draw.state = chip->volumeStates[(chip->volumeKinds[last - 1] & 3) == 2 ? 2 : 1];
        f3Draw(chip->space, &draw);
    }
    Frame darker = *frame;
    darker.screen[3] = (float)(GRAPHICS(0x5F8074) & 255) / 256;
    float wide = frame->screen[0] * 2, high = frame->screen[1] * 2;
    int isSeen = most[0] > 0 && most[1] > 0 && least[0] < wide && least[1] < high;
    if (isSeen && GRAPHICS(0x5F8074) >> 8 & 1) {
        for (int side = 0; side < 2; side++) { float end = side ? high : wide; least[side] = least[side] > 1 ? least[side] - 1 : 0; most[side] = most[side] < end ? most[side] + 1 : end; }
        float bottom = frame->screen[2] < 0 ? least[1] : high - most[1], top = frame->screen[2] < 0 ? most[1] : high - least[1];
        f3Draw(chip->space, &(F3Draw){ .state = chip->darkState, .streams = { chip->whole }, .count = 3, .blocks = { &darker }, .area = { (int)(least[0] * across), bottom > 0 ? (int)(bottom * down) : 0, (int)(most[0] * across) + 1, (int)(top * down) + 1 } });
    }
    if (isSeen) for (int index = 0; index < chip->shadedCount; index++) {
        const Look *look = &chip->looks[chip->shaded[index].look];
        int bottom = look->area[1], top = look->area[3];
        if (frame->screen[2] < 0) { bottom = 480 - look->area[3]; top = 480 - look->area[1]; }
        F3Draw draw = { .state = look->shaded, .streams = { F3StreamBuffer }, .first = chip->shaded[index].first, .count = chip->shaded[index].count, .textures = { look->texture, chip->fogs }, .blocks = { &darker } };
        if (look->area[2] > 0) { draw.area[0] = (int)((float)look->area[0] * across); draw.area[1] = bottom > 0 ? (int)((float)bottom * down) : 0; draw.area[2] = (int)((float)look->area[2] * across + 0.99f); draw.area[3] = (int)((float)top * down + 0.99f); }
        f3Draw(chip->space, &draw);
    }
    drawTriangles(chip, frame, chip->starts[Second], chip->starts[Second] + chip->counts[Second], across, down);
}

// A GPU's code for a program is made when something is first drawn with it, which can take longer than a picture has. So the usual ones have one triangle without
// a size each, one in a picture, while the first pictures are shown.
static void warmUp(PowerVR *chip, const Frame *frame) {
    uint32_t number = chip->picture - 1, first;
    if (number >= 28) return;
    int kind = number < 8 ? Opaque : Transparent;
    uint32_t bits = kind == Opaque ? number | 8 : number - 8, needs = number >= 24 ? (number - 24 < 2 ? 4 : 2) : (bits & 1 ? 3 : 1) | (bits & 8 ? NeedsSolid : 0);
    needs |= (bits & 2 ? NeedsOffset : 0) | (bits & 4 && number < 24 ? NeedsEnds : 0) | (kind == Transparent ? NeedsSorting : 0);
    Corner *to = f3Stream(chip->space, 3, sizeof *to, &first);
    if (!to) return;
    for (int index = 0; index < 3; index++) to[index] = (Corner){ .x = -10, .y = -10, .z = 1, .depth = 0.5f };
    F3Draw draw = { .state = stateOf(chip, kind, 6u << 29, kind == Opaque ? 1u << 29 : 4u << 29 | 5u << 26, 0, 0, 0, NoShadow, needs), .streams = { F3StreamBuffer }, .first = first, .count = 3, .textures = { chip->white, chip->fogs }, .blocks = { frame } };
    f3Draw(chip->space, &draw);
}

static void setColor(float to[4], uint32_t color) { to[0] = (float)(color >> 16 & 255) / 255; to[1] = (float)(color >> 8 & 255) / 255; to[2] = (float)(color & 255) / 255; }
static void setFrame(PowerVR *chip, const Dreamcast *machine, const Aside *aside, Frame *frame) {
    uint32_t density = GRAPHICS(0x5F80B8);
    *frame = (Frame){ .screen = { 320, 240, 1, 1 } };
    if (aside) { frame->screen[0] = (float)aside->sides[0] / 2; frame->screen[1] = (float)aside->sides[1] / 2; frame->screen[2] = -1; }      // a texture's first row is its lowest
    setColor(frame->far, GRAPHICS(0x5F80B0)); setColor(frame->near, GRAPHICS(0x5F80B4));
    frame->far[3] = (float)ldexp((double)(density >> 8 & 255) / 128, (int8_t)(density & 255));
    if (!(chip->drawing & PvrFog) || memcmp(chip->fogTable, &GRAPHICS(0x5F8200), sizeof chip->fogTable) == 0) return;
    memcpy(chip->fogTable, &GRAPHICS(0x5F8200), sizeof chip->fogTable);
    uint32_t texels[128];
    for (int index = 0; index < 128; index++) texels[index] = (chip->fogTable[index] >> 8 & 255) | (chip->fogTable[index] & 255) << 8;
    f3PutTexels(chip->space, chip->fogs, 0, 0, 0, 1, texels);
}

void pvrDraw(Dreamcast *machine, void *context) {
    PowerVR *chip = context;
    int isSorted = !(GRAPHICS(0x5F8098) & 1), isAside = GRAPHICS(0x5F8060) >> 24 & 1;
    if (isAside && !(chip->options & PvrAsides)) return;       // it is nothing that is shown
    if (chip->wantedWidth != chip->width || chip->wantedHeight != chip->height || chip->wantedScale != chip->scale) {
        int width = chip->wantedWidth, height = chip->wantedHeight, scale = chip->wantedScale;
        if (f3Resize(chip->space, width, height, scale)) { chip->width = width; chip->height = height; chip->scale = scale; }
        else { chip->refusedWidth = width; chip->refusedHeight = height; chip->refusedScale = scale; pvrResize(chip, width, height, scale); }
    }
    chip->picture++;
    chip->drawing = chip->options;
    chip->cornerCount = chip->lookCount = chip->volumeCount = 0;
    chip->shadedCount = 0;
    chip->isClear = hasNoFog(machine);
    if (chip->drawing & PvrShadows) readLists(chip, machine, Volumes, isSorted, 0);
    for (int kind = 0; kind < KINDS; kind++) {
        uint32_t first = chip->cornerCount / 3;
        readLists(chip, machine, kind, isSorted, 0);
        chip->starts[kind] = first; chip->counts[kind] = chip->cornerCount / 3 - first;
        if (kind == Transparent && isSorted) sortTriangles(chip, first, chip->counts[kind]);
    }
    if (chip->drawing & PvrPinned && machine->isWide && machine->wideAt && !isAside) keepShapes(chip);
    chip->starts[Second] = chip->cornerCount / 3;
    if (chip->volumeCount && !(GRAPHICS(0x5F8074) >> 8 & 1)) for (int kind = Opaque; kind <= PunchThrough; kind++) readLists(chip, machine, kind, isSorted, 1);
    chip->starts[Volumes] = chip->cornerCount / 3; chip->counts[Second] = chip->starts[Volumes] - chip->starts[Second];
    chip->counts[Volumes] = chip->cornerCount + chip->volumeCount <= MOST_CORNERS ? chip->volumeCount / 3 : 0;
    memcpy(chip->corners + chip->cornerCount, chip->volumes, (size_t)chip->counts[Volumes] * 3 * sizeof *chip->volumes);
    chip->cornerCount += chip->counts[Volumes] * 3;
    // What is behind everything: a polygon of its own in texture memory, of which only the color is taken.
    uint32_t tag = GRAPHICS(0x5F808C), behind = (GRAPHICS(0x5F8020) & 0xF00000) + (tag >> 3 & 0x1FFFFF) * 4, isp = videoWord(machine, behind), color = videoWord(machine, behind + (6 + (isp >> 25 & 1 ? isp >> 22 & 1 ? 1 : 2 : 0)) * 4);
    int layers = isSorted ? countLayers(chip) : 0;
    if (layers > MOST_LAYERS) layers = MOST_LAYERS;
    if ((uint32_t)layers * chip->counts[Transparent] > MOST_SORTING) layers = 0;       // they are in order by their middles (sortTriangles)
    if (layers > 1 && isInOrder(chip)) layers = 0;
    gatherAlike(chip);
    Aside *aside = isAside ? beginAside(chip, machine) : NULL;
    if (isAside && !aside) return;
    int width, height, isApart = 0;
    if (aside) { width = 640 * aside->times; height = 480 * aside->times; } else isApart = prepareDrawing(chip, layers > 1, &width, &height);
    float across = (float)width / 640, down = (float)height / 480;
    Frame frame;
    setFrame(chip, machine, aside, &frame);
    setDepths(chip);
    f3Target(chip->space, &(F3Target){ .color = aside ? aside->colors[!aside->front] : isApart ? chip->drawn : 0, .depthTexture = aside ? aside->depth : isApart ? chip->drawnDepth : 0, .clears = F3ClearColor | F3ClearDepth | F3ClearStencil, .clearColor = { (float)(color >> 16 & 255) / 255, (float)(color >> 8 & 255) / 255, (float)(color & 255) / 255, aside ? (float)(color >> 24) / 255 : 1 }, .depth = 1 });
    drawTriangles(chip, &frame, 0, chip->starts[Transparent], across, down);
    warmUp(chip, &frame);
    if (chip->counts[Volumes]) castShadows(chip, machine, &frame, across, down);
    if (layers > 1) f3Sort(chip->space, layers);
    drawTriangles(chip, &frame, chip->starts[Transparent], chip->starts[Transparent] + chip->counts[Transparent], across, down);
    if (aside) { aside->front = !aside->front; aside->mark = machine->writes; aside->isThere = 1; return; }       // it goes to the GPU with the next picture that is shown
    if (isApart) gather(chip);
    f3HandOver(chip->space);
}
