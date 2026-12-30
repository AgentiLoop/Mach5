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
#define MOST_LAYERS 8                       // of what is transparent, behind each other at one pixel

typedef struct { float x, y, z, depth, u, v; uint8_t color[4], offset[4], how[4]; float reach[4]; } Corner;     // z: 1 / distance, as the chip has it. how: see the shader. depth: 0 is the nearest. reach: the least and the most of u and v that are looked at
typedef struct { uint32_t state, texture; int area[4]; } Look;
typedef struct { uint32_t first, look; float depth; } Triangle;
typedef struct { uint32_t tcw, tsp, stride; uint64_t sum; F3Texture name; uint32_t seen, looked; } Kept;      // looked: when it was last as in the memory (Dreamcast.writes)
struct PowerVR {
    Facet3D *space;
    F3Program program;
    F3Texture white;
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
    uint32_t cornerCount, lookCount, starts[4], counts[4];
    uint32_t texels[1024 * 1024];
};

static const char cornerShader[] = "#version 300 es\n"
    "layout(location = 0) in vec4 place; layout(location = 1) in vec2 at; layout(location = 2) in vec4 color; layout(location = 3) in vec4 offset; layout(location = 4) in vec4 how; layout(location = 5) in vec4 reach;\n"
    "out vec4 c; out vec4 more; out vec4 kind; out vec2 uv; out vec4 ends;\n"
    "void main() { c = color; more = offset; kind = how; uv = at; ends = reach; float w = 1.0 / place.z; gl_Position = vec4((place.x / 320.0 - 1.0) * w, (1.0 - place.y / 240.0) * w, (place.w * 2.0 - 1.0) * w, w); }\n";
// kind: how texture and color are mixed, whether the texture's alpha counts, and from which alpha on it is seen (0: always)
static const char pixelShader[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; in vec4 c; in vec4 more; in vec4 kind; in vec2 uv; in vec4 ends; out vec4 o;\n"
    "void main() { vec4 t = texture(picture, clamp(uv, ends.xy, ends.zw)); int mix_ = int(kind.x * 255.0 + 0.5); if (kind.y < 0.5) t.a = 1.0;\n"
    "    if (mix_ == 0) o = t; else if (mix_ == 1) o = vec4(c.rgb * t.rgb, t.a); else if (mix_ == 2) o = vec4(mix(c.rgb, t.rgb, t.a), c.a); else o = c * t;\n"
    "    o.rgb = min(o.rgb + more.rgb, vec3(1.0));\n"
    "    if (kind.z > 0.0) { if (o.a < kind.z - 0.001) discard; o.a = 1.0; } }\n";

static const char wholeShader[] = "#version 300 es\nlayout(location = 0) in vec2 place; out vec2 uv; void main() { uv = place * 0.5 + 0.5; gl_Position = vec4(place, 0.0, 1.0); }\n";
// The picture is of so many cells, and each is the middle of four places in it.
static const char gatherShader[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; layout(std140) uniform Cells { vec4 cells; }; in vec2 uv; out vec4 o;\n"
    "void main() { vec2 at = (floor(uv * cells.xy) + 0.5) / cells.xy, by = 0.25 / cells.xy;\n"
    "    o = (texture(picture, at - by) + texture(picture, at + by) + texture(picture, at + vec2(by.x, -by.y)) + texture(picture, at + vec2(-by.x, by.y))) * 0.25; }\n";

PowerVR *pvrOpen(int scale, char *problem, size_t room) {
    PowerVR *chip = calloc(1, sizeof *chip);
    if (chip) { chip->corners = malloc(MOST_CORNERS * sizeof *chip->corners); chip->triangles = malloc(MOST_CORNERS / 3 * sizeof *chip->triangles); chip->spare = malloc(MOST_CORNERS / 3 * sizeof *chip->spare); chip->looks = malloc(MOST_CORNERS / 3 * sizeof *chip->looks); }
    if (!chip || !chip->corners || !chip->triangles || !chip->spare || !chip->looks) { snprintf(problem, room, "There is not enough memory."); pvrClose(chip); return NULL; }
    chip->width = chip->wantedWidth = 640; chip->height = chip->wantedHeight = 480; chip->scale = chip->wantedScale = scale;
    chip->space = f3Open(640, 480, scale, 0);
    if (!chip->space) { snprintf(problem, room, "This computer has no GPU that X51 knows."); pvrClose(chip); return NULL; }
    chip->program = f3MakeProgram(chip->space, &(F3ProgramDescription){ .corners = cornerShader, .pixels = pixelShader, .textures = { "picture" }, .isSorted = 1 }, problem, room);
    if (!chip->program) { pvrClose(chip); return NULL; }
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
    free(chip->corners); free(chip->triangles); free(chip->spare); free(chip->looks); free(chip);
}
Facet3D *pvrSpace(PowerVR *chip) { return chip->space; }
void pvrResize(PowerVR *chip, int width, int height, int scale) {
    if (width == chip->refusedWidth && height == chip->refusedHeight && scale == chip->refusedScale) { if (scale > 1) scale = 1; else { width = chip->width; height = chip->height; scale = chip->scale; } }
    chip->wantedWidth = width; chip->wantedHeight = height; chip->wantedScale = scale;
}

void pvrOptions(PowerVR *chip, unsigned options) { chip->options = options; }

// MARK: - Textures

static uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }       // as the bytes lie in memory
static uint32_t colorOf(uint32_t texel, uint32_t format) { // 0: 1555, 1: 565, 2: 4444, 3: 8888
    uint32_t r, g, b;
    switch (format) {
    case 0: r = texel >> 10 & 31; g = texel >> 5 & 31; b = texel & 31; return rgba(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2, texel >> 15 & 1 ? 255 : 0);
    case 1: r = texel >> 11 & 31; g = texel >> 5 & 63; b = texel & 31; return rgba(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255);
    case 2: return rgba((texel >> 8 & 15) * 17, (texel >> 4 & 15) * 17, (texel & 15) * 17, (texel >> 12 & 15) * 17);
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

static F3Texture textureOf(PowerVR *chip, Dreamcast *machine, uint32_t tsp, uint32_t tcw) {
    uint32_t width = 8u << (tsp >> 3 & 7), height = 8u << (tsp & 7), format = tcw >> 27 & 7, start = (tcw & 0x1FFFFF) << 3, isPacked = tcw >> 30 & 1, isTwisted = format == 5 || format == 6 || !(tcw >> 26 & 1), row = width;
    uint32_t bits = format == 5 ? 4 : format == 6 ? 8 : 16, isSmaller = (uint32_t)hasSmaller(tcw), palette = 0, paletteCount = 0, paletteFormat = GRAPHICS(0x5F8108) & 3, stride = 0;
    if (format == 7 || format == 4) return chip->white;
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

enum { Opaque, PunchThrough, Transparent, KINDS };
static uint32_t stateOf(PowerVR *chip, int kind, uint32_t isp, uint32_t tsp, int isSorted, int hasLevels) {
    static const enum F3Test tests[8] = { F3Never, F3Greater, F3Equal, F3GreaterEqual, F3Less, F3NotEqual, F3LessEqual, F3Always };      // for the chip more is nearer
    static const enum F3Factor factors[2][8] = { { F3Zero, F3One, F3AimColor, F3OtherAimColor, F3SourceAlpha, F3OtherSourceAlpha, F3AimAlpha, F3OtherAimAlpha }, { F3Zero, F3One, F3SourceColor, F3OtherSourceColor, F3SourceAlpha, F3OtherSourceAlpha, F3AimAlpha, F3OtherAimAlpha } };
    uint32_t test = isSorted ? 6 : isp >> 29, writes = !isSorted && !(isp >> 26 & 1), source = tsp >> 29, aim = tsp >> 26 & 7, blends = kind == Transparent, wraps = tsp >> 15 & 15, isSmooth = (tsp >> 13 & 3) != 0;
    uint32_t key = test | writes << 3 | blends << 4 | wraps << 11 | isSmooth << 15 | (uint32_t)hasLevels << 16;
    if (blends) key |= source << 5 | aim << 8;
    for (int index = 0; index < chip->stateCount; index++) if (chip->states[index].key == key) return chip->states[index].name;
    if (chip->stateCount == MOST_STATES) return chip->states[0].name;
    F3State made = f3MakeState(chip->space, &(F3StateDescription){ .program = chip->program,
        .attributes = { { 0, 0, 4, 0, 0, F3Float, 0 }, { 0, 1, 2, 0, 0, F3Float, 16 }, { 0, 2, 4, 1, 0, F3UnsignedByte, 24 }, { 0, 3, 4, 1, 0, F3UnsignedByte, 28 }, { 0, 4, 4, 1, 0, F3UnsignedByte, 32 }, { 0, 5, 4, 0, 0, F3Float, 36 } }, .attributeCount = 6, .streams = { { sizeof(Corner), 0 } },
        .looks = { { .isSmooth = (int)isSmooth, .levels = !hasLevels ? F3OneLevel : isSmooth ? F3SmoothLevels : F3NearestLevel, .across = wraps & 2 ? F3Clamp : wraps & 8 ? F3Mirror : F3Repeat, .down = wraps & 1 ? F3Clamp : wraps & 4 ? F3Mirror : F3Repeat } },
        .depthTest = tests[test], .writesDepth = (int)writes, .blends = (int)blends,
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

typedef struct { uint32_t control, isp, tsp, tcw; int kind, isTextured, isSmooth, hasOffset; uint32_t look; uint8_t how[4]; } Material;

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

static void addTriangle(PowerVR *chip, const Material *material, const Point *a, const Point *b, const Point *c, int isTurned) {
    const Point *three[3] = { a, b, c };
    float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    uint32_t culls = material->isp >> 27 & 3;
    if (isTurned) area = -area;
    if ((culls == 2 && area < 0) || (culls == 3 && area > 0) || !(area == area)) return;
    if (chip->cornerCount + 3 > MOST_CORNERS || !(a->z > 0) || !(b->z > 0) || !(c->z > 0) || isinf(a->z) || isinf(b->z) || isinf(c->z)) return;
    uint32_t number = chip->cornerCount / 3;
    float reach[4];
    setReach(material, three, reach);
    for (int index = 0; index < 3; index++) {
        uint32_t color = (material->isSmooth ? three[index] : c)->color, offset = material->hasOffset ? (material->isSmooth ? three[index] : c)->offset : 0;
        if (!(material->tsp >> 20 & 1)) color |= 0xFF000000u;
        Corner *to = &chip->corners[chip->cornerCount++];
        *to = (Corner){ three[index]->x, three[index]->y, three[index]->z, 0, three[index]->u, three[index]->v, { (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color, (uint8_t)(color >> 24) }, { (uint8_t)(offset >> 16), (uint8_t)(offset >> 8), (uint8_t)offset, 0 }, { 0 }, { 0 } };
        memcpy(to->how, material->how, 4); memcpy(to->reach, reach, sizeof reach);
    }
    chip->triangles[number] = (Triangle){ number * 3, material->look, a->z + b->z + c->z };
}

static void setLook(PowerVR *chip, Dreamcast *machine, Material *material, const int area[4], int isSorted) {
    uint32_t tsp = material->tsp, isSorting = material->kind == Transparent && isSorted;
    Look look = { stateOf(chip, material->kind, material->isp, tsp, (int)isSorting, material->isTextured && chip->drawing & PvrDistant && hasSmaller(material->tcw)), material->isTextured ? textureOf(chip, machine, tsp, material->tcw) : chip->white, { area[0], area[1], area[2], area[3] } };
    if (!chip->lookCount || memcmp(&chip->looks[chip->lookCount - 1], &look, sizeof look) != 0) if (chip->lookCount < MOST_CORNERS / 3) chip->looks[chip->lookCount++] = look;
    material->look = chip->lookCount - 1;
    material->how[0] = material->isTextured ? (uint8_t)(tsp >> 6 & 3) : 3;
    material->how[1] = tsp >> 19 & 1 ? 0 : 255;
    material->how[2] = material->kind == PunchThrough ? (uint8_t)((GRAPHICS(0x5F811C) & 255) ? GRAPHICS(0x5F811C) & 255 : 1) : 0;
}

static void addSprite(PowerVR *chip, const Material *material, const uint32_t w[16], uint32_t color, uint32_t offset) {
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

// All of one kind: they become triangles, in their order.
static void readLists(PowerVR *chip, Dreamcast *machine, int wanted, int isSorted) {
    static const int kinds[8] = { Opaque, -1, Transparent, -1, PunchThrough, -1, -1, -1 };
    int list = -1, isSprite = 0, strip = 0, isVolume = 0, area[4] = { 0, 0, 0, 0 };
    float face[4] = { 1, 1, 1, 1 }, faceOffset[4] = { 0, 0, 0, 0 };
    uint32_t spriteColor = 0, spriteOffset = 0, w[16], tiles[4] = { 0, 0, 39, 14 };
    Material material = { .kind = -1 };
    Point points[3];
    for (uint32_t at = 0; at + 32 <= machine->listBytes; at += 32) {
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
        if (isVolume) continue;
        if (kind != 7) {
            material.control = control; material.isp = w[1]; material.tsp = w[2]; material.tcw = w[3]; material.kind = kinds[list & 7];
            material.isTextured = isTextured; material.isSmooth = isSprite ? 0 : control >> 1 & 1; material.hasOffset = isTextured && control >> 2 & 1;
            if (isSprite) { spriteColor = w[4]; spriteOffset = w[5]; }
            else if (colors == 2) { const uint32_t *from = isLong ? w + 8 : w + 4; for (int index = 0; index < 4; index++) { face[index] = number(from[index]); if (isLong && !isDouble) faceOffset[index] = number(w[12 + index]); } }
            if (material.kind != wanted) continue;
            if ((control >> 16 & 3) == 2) { area[0] = (int)(tiles[0] & 63) * 32; area[1] = 480 - (int)((tiles[3] & 31) + 1) * 32; area[2] = (int)((tiles[2] & 63) + 1) * 32; area[3] = 480 - (int)(tiles[1] & 31) * 32; if (area[1] < 0) area[1] = 0; }
            else area[0] = area[1] = area[2] = area[3] = 0;
            setLook(chip, machine, &material, area, isSorted);
            continue;
        }
        if (material.kind != wanted) continue;
        if (isSprite) { addSprite(chip, &material, w, spriteColor, spriteOffset); continue; }
        Point point = { number(w[1]), number(w[2]), number(w[3]), 0, 0, 0, 0 };
        if (isTextured) {
            if (material.control & 1) { point.u = halfNumber(w[4] >> 16); point.v = halfNumber(w[4] & 0xFFFF); } else { point.u = number(w[4]); point.v = number(w[5]); }
            if (colors == 0) { point.color = w[6]; point.offset = w[7]; }
            else if (colors == 1) { point.color = colorFrom(w + 8); point.offset = colorFrom(w + 12); }
            else { point.color = lit(face, number(w[6])); point.offset = lit(faceOffset, number(w[7])); }
        } else if (colors == 1) point.color = colorFrom(w + 4);
        else point.color = colors == 0 ? w[isDouble ? 4 : 6] : lit(face, number(w[isDouble ? 4 : 6]));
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

// How large it is drawn: 640 x 480 or as it is shown, and twice that each way where four are to become one. 4096 is the most there is; what has nearly
// that many pixels already is left as it is. 0: straight to the picture that is shown.
static int prepareDrawing(PowerVR *chip, int *width, int *height) {
    int shownWidth = chip->width * chip->scale, shownHeight = chip->height * chip->scale;
    *width = chip->drawing & PvrOriginal ? 640 : shownWidth; *height = chip->drawing & PvrOriginal ? 480 : shownHeight;
    if (chip->drawing & PvrSmooth) {
        int longest = *width > *height ? *width : *height;
        if (longest <= 2048) { *width *= 2; *height *= 2; }
        else if (longest <= 3276) { *width = (int)((int64_t)*width * 4096 / longest); *height = (int)((int64_t)*height * 4096 / longest); }
    }
    int isApart = *width != shownWidth || *height != shownHeight;
    if (chip->drawn && (!isApart || *width != chip->drawnWidth || *height != chip->drawnHeight)) {
        f3ForgetTexture(chip->space, chip->drawn); f3ForgetTexture(chip->space, chip->drawnDepth);
        chip->drawn = chip->drawnDepth = 0;
    }
    if (isApart && !chip->drawn) {
        chip->drawn = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = *width, .height = *height, .format = F3Bytes });
        chip->drawnDepth = f3MakeTexture(chip->space, &(F3TextureDescription){ .width = *width, .height = *height, .format = F3Depth });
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

void pvrDraw(Dreamcast *machine, void *context) {
    PowerVR *chip = context;
    int isSorted = !(GRAPHICS(0x5F8098) & 1);
    if (chip->wantedWidth != chip->width || chip->wantedHeight != chip->height || chip->wantedScale != chip->scale) {
        int width = chip->wantedWidth, height = chip->wantedHeight, scale = chip->wantedScale;
        if (f3Resize(chip->space, width, height, scale)) { chip->width = width; chip->height = height; chip->scale = scale; }
        else { chip->refusedWidth = width; chip->refusedHeight = height; chip->refusedScale = scale; pvrResize(chip, width, height, scale); }
    }
    chip->picture++;
    chip->drawing = chip->options;
    chip->cornerCount = chip->lookCount = 0;
    for (int kind = 0; kind < KINDS; kind++) {
        uint32_t first = chip->cornerCount / 3;
        readLists(chip, machine, kind, isSorted);
        chip->starts[kind] = first; chip->counts[kind] = chip->cornerCount / 3 - first;
        if (kind == Transparent && isSorted) sortTriangles(chip, first, chip->counts[kind]);
    }
    if (chip->drawing & PvrPinned && machine->isWide && machine->wideAt) keepShapes(chip);
    // What is behind everything: a polygon of its own in texture memory, of which only the color is taken.
    uint32_t tag = GRAPHICS(0x5F808C), behind = (GRAPHICS(0x5F8020) & 0xF00000) + (tag >> 3 & 0x1FFFFF) * 4, isp = videoWord(machine, behind), color = videoWord(machine, behind + (6 + (isp >> 25 & 1 ? isp >> 22 & 1 ? 1 : 2 : 0)) * 4);
    int layers = isSorted ? countLayers(chip) : 0;
    if (layers > MOST_LAYERS) layers = MOST_LAYERS;
    if ((uint32_t)layers * chip->counts[Transparent] > MOST_SORTING) layers = 0;       // they are in order by their middles (sortTriangles)
    int width, height, isApart = prepareDrawing(chip, &width, &height);
    float across = (float)width / 640, down = (float)height / 480;
    setDepths(chip);
    f3Target(chip->space, &(F3Target){ .color = isApart ? chip->drawn : 0, .depthTexture = isApart ? chip->drawnDepth : 0, .clears = F3ClearColor | F3ClearDepth, .clearColor = { (float)(color >> 16 & 255) / 255, (float)(color >> 8 & 255) / 255, (float)(color & 255) / 255, 1 }, .depth = 1 });
    uint32_t count = chip->cornerCount / 3;
    for (uint32_t index = 0; index < count;) {
        uint32_t last = index + 1, first, end = index < chip->starts[Transparent] ? chip->starts[Transparent] : count;
        if (index == chip->starts[Transparent] && layers > 1) f3Sort(chip->space, layers);
        const Look *look = &chip->looks[chip->triangles[index].look];
        while (last < end && last - index < 1000 && memcmp(&chip->looks[chip->triangles[last].look], look, sizeof *look) == 0) last++;
        Corner *to = f3Stream(chip->space, (last - index) * 3, sizeof *to, &first);
        if (!to) break;
        for (uint32_t one = index; one < last; one++) memcpy(to + (one - index) * 3, chip->corners + chip->triangles[one].first, 3 * sizeof *to);
        f3Draw(chip->space, &(F3Draw){ .state = look->state, .streams = { F3StreamBuffer }, .first = first, .count = (last - index) * 3, .textures = { look->texture }, .area = { (int)((float)look->area[0] * across), (int)((float)look->area[1] * down), (int)((float)look->area[2] * across + 0.99f), (int)((float)look->area[3] * down + 0.99f) } });
        index = last;
    }
    if (isApart) gather(chip);
    f3HandOver(chip->space);
}
