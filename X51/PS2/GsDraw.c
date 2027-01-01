#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "GsDraw.h"

#define BITS(value, first, count) ((uint32_t)((value) >> (first)) & (uint32_t)((1ull << (count)) - 1))
#define MOST_CORNERS 60000u
#define MOST_AIMS 24
#define MOST_DEPTHS 12
#define MOST_TEXTURES 768
#define MOST_STATES 512
#define PATCHES 64                      // pages that the texture for them has room for, one below the other
#define MOST_TIMES 4                    // pixels for one of the PlayStation's, each way
#define LOOK_FIELDS 60                  // after so many it is looked whether drawing keeps up:
#define MOST_HELD_UP 15                 // if more of them had to wait, there are fewer pixels from then on, or the sound would break off

typedef struct { float x, y, z, s, t, q, fog; uint8_t color[4]; } Corner;
// As the shaders have it. screen: from pixels to -1 to 1, and what is added before; size: from texels to 0 to 1, and the texture's; ends: of what is seen of it;
// way: how texture and color are mixed, whether its alpha counts, whether the corners have texels, and a little more than none; tests: the alpha test and
// what alpha it is about, whether alpha has its highest bit, whether there is fog; blend: how often the color counts for each alpha and besides, whether that
// alpha is a given one, and which; alphas: what goes out as alpha, and which alpha the texture has.
typedef struct { float screen[4], size[4], ends[4], fog[4], way[4], tests[4], blend[4], alphas[4], wraps[4]; } Frame;
typedef struct { uint32_t at, width, height, mark; int isThere; F3Texture color; uint32_t format, seen[GS_PAGES], alphas; } Aim;        // a picture that is drawn into; seen: which version of a page is in it; alphas: one more with each change of its alpha
typedef struct { uint32_t at, width, height, mark; int isThere; F3Texture name; } Depth;
typedef struct { uint64_t tex0, alpha, content; uint32_t table, sum, mark; F3Texture name; } Kept;     // sum: of the versions of its pages; content: of what is in it
typedef struct { uint8_t program, isSmooth, isRepeated, test, writesDepth, blends, source, aim, equation, leaves; } How;
typedef struct { F3Texture name; uint32_t width, height; int isAim; } Seen;      // width and height: in the PlayStation's pixels

struct GsDraw {
    Gs *gs;
    Facet3D *space;
    F3Program patching;                             // pages from the memory into a picture. They all go through one texture: to forget one makes the GPU finish first
    F3State patchState;
    F3Texture patches;
    uint32_t nextPatch, *patchTexels;
    F3Program programs[8], showing;                 // 1: with a texture, 2: some pixels are left out, 4: it depends on the alpha that is there
    F3State showings[2], loading;
    F3Buffer whole;
    struct { How how; F3State name; } states[MOST_STATES];
    int stateCount;
    Aim aims[MOST_AIMS];
    Depth depths[MOST_DEPTHS];
    int8_t owners[GS_PAGES][GS_BLOCKS];             // which picture has what is newest there; -1: the memory
    int8_t wholes[GS_PAGES];                        // the same for a page whose blocks have all the same one; or Mixed
    Kept textures[MOST_TEXTURES];
    int textureCount;
    F3Texture copy; uint32_t copyWidth, copyHeight; // of a picture that is drawn into while it is looked at
    F3Texture under; uint32_t underWidth, underHeight, underAlphas; int underAim;       // of one whose alpha says where may be drawn, as it was at that count of changes
    uint32_t mark;
    int times, mostTimes;                           // mostTimes: that this computer has been fast enough for, at this size
    uint32_t looked, heldUp;                        // fields since the last look, and the count then
    volatile int wantedWidth, wantedHeight, wantedScale, isOriginal;
    int width, height, scale;

    // What is collected: all of it with the same registers.
    Corner *corners;
    uint32_t cornerCount;
    GsContext context;
    uint64_t mode, textureAlpha, fogColor;
    float least[2], most[2], leastT, mostT;         // T: down in the texture, in pixels or in parts of it
    uint32_t tableSum, tableVersion;
    uint32_t *texels;
    GsDrawReport report;
};

// MARK: - Shaders

static const char blockText[] = "layout(std140) uniform Frame { vec4 screen; vec4 size; vec4 ends; vec4 fog; vec4 way; vec4 tests; vec4 blend; vec4 alphas; vec4 wraps; };\n";
static const char cornerText[] = "layout(location = 0) in vec3 place; layout(location = 1) in vec4 look; layout(location = 2) in vec4 color;\n"
    "out vec4 c; out vec4 at;\n"
    "void main() { c = color * 255.0; at = look; gl_Position = vec4((place.xy + screen.zw) * screen.xy - 1.0, place.z * 2.0 - 1.0, 1.0); }\n";
// wraps.z: which alpha there has to be already, with its highest bit or without; 2: any. blend.z: 2: that alpha is what is blended with. The GPU's own
// blending cannot do that: 128 is all of it here.
static const char pixelText[] = "#if HAS_TEXTURE\nuniform sampler2D picture;\n#endif\n#if HAS_UNDER\nuniform sampler2D under;\n#endif\nin vec4 c; in vec4 at; out vec4 o;\n"
    "float turn(float v, float how, float least, float most) { return how < 1.5 ? v : how < 2.5 ? clamp(v, least + 0.5, most + 0.5) : mod(v, least + 1.0) + most; }\n"
    "void main() { vec4 r = floor(c + 0.01);\n"
    "#if HAS_UNDER\n    float there = texelFetch(under, ivec2(gl_FragCoord.xy), 0).a * 255.0 / 128.0; if (wraps.z < 1.5 && (there > 0.999) != (wraps.z > 0.5)) discard;\n#endif\n"
    "#if HAS_TEXTURE\n"
    "    vec2 p = way.z > 0.5 ? at.xy : at.xy / at.z * size.zw; p += way.w; p = vec2(turn(p.x, wraps.x, ends.x, ends.z), turn(p.y, wraps.y, ends.y, ends.w));\n"
    "    vec4 t = texture(picture, p * size.xy) * 255.0;\n"
    "    if (alphas.y > 1.5) t.a = t.a > 127.0 ? alphas.w : alphas.z; else if (alphas.y > 0.5) t.a = alphas.z;\n"
    "    vec4 m = t * r / 128.0;\n"
    "    if (way.x < 0.5) r = vec4(m.rgb, way.y > 0.5 ? m.a : r.a); else if (way.x < 1.5) r = vec4(t.rgb, way.y > 0.5 ? t.a : r.a);\n"
    "    else { float a = r.a; r = vec4(m.rgb + a, way.y < 0.5 ? a : way.x < 2.5 ? t.a + a : t.a); }\n"
    "    r = min(floor(r + 0.02), 255.0);\n#endif\n"
    "    if (tests.w > 0.5) r.rgb = floor(mix(fog.rgb, r.rgb, at.w / 255.0) + 0.02);\n"
    "#if HAS_TEST\n"
    "    float f = tests.x, l = tests.y; bool good = f < 0.5 ? false : f < 1.5 ? true : f < 2.5 ? r.a < l : f < 3.5 ? r.a <= l : f < 4.5 ? r.a == l : f < 5.5 ? r.a >= l : f < 6.5 ? r.a > l : r.a != l;\n"
    "    if (!good) discard;\n#endif\n"
    "    float alpha = blend.z > 0.5 ? blend.w : r.a / 128.0;\n"
    "#if HAS_UNDER\n    if (blend.z > 1.5) alpha = there;\n#endif\n"
    "    if (tests.z > 0.5 && r.a < 128.0) r.a += 128.0;\n"
    "    vec3 out_ = r.rgb / 255.0 * abs(blend.x * alpha + blend.y); if (alphas.x > 1.5) out_ = vec3(alpha);\n"
    "    o = vec4(min(out_, vec3(1.0)), alphas.x > 0.5 ? min(alpha, 1.0) : r.a / 255.0); }\n";
static const char wholeText[] = "#version 300 es\nlayout(location = 0) in vec2 place; layout(std140) uniform Part { vec4 aim; vec4 from; vec4 how; }; out vec2 at;\n"
    "void main() { at = from.xy + place * from.zw; gl_Position = vec4(aim.xy + place * aim.zw, 0.0, 1.0); }\n";
static const char patchText[] = "#version 300 es\nlayout(location = 0) in vec4 place; out vec2 at; void main() { at = place.zw; gl_Position = vec4(place.xy, 0.0, 1.0); }\n";
// how: whether alpha is a given one, and which
static const char showText[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; layout(std140) uniform Part { vec4 aim; vec4 from; vec4 how; }; in vec2 at; out vec4 o;\n"
    "void main() { vec4 t = texture(picture, at); o = how.x > 1.5 ? t : vec4(t.rgb, how.x > 0.5 ? how.y : min(t.a * 255.0 / 128.0, 1.0)); }\n";

static F3Program makeProgram(GsDraw *drawer, int kind, char *problem, size_t room) {
    static char texts[2][4000];
    for (int side = 0; side < 2; side++) snprintf(texts[side], sizeof texts[side], "#version 300 es\nprecision highp float;\n#define HAS_TEXTURE %d\n#define HAS_TEST %d\n#define HAS_UNDER %d\n%s%s", kind & 1, kind >> 1 & 1, kind >> 2, blockText, side ? pixelText : cornerText);
    return f3MakeProgram(drawer->space, &(F3ProgramDescription){ .corners = texts[0], .pixels = texts[1], .blocks = { "Frame" }, .textures = { kind & 1 ? "picture" : kind & 4 ? "under" : NULL, (kind & 5) == 5 ? "under" : NULL } }, problem, room);
}
static F3State stateFor(GsDraw *drawer, const How *how) {
    for (int index = 0; index < drawer->stateCount; index++) if (!memcmp(&drawer->states[index].how, how, sizeof *how)) return drawer->states[index].name;
    if (drawer->stateCount == MOST_STATES) { for (int index = 0; index < MOST_STATES; index++) f3ForgetState(drawer->space, drawer->states[index].name); drawer->stateCount = 0; }
    enum F3Wrap across = how->isRepeated & 1 ? F3Repeat : F3Clamp, down = how->isRepeated & 2 ? F3Repeat : F3Clamp;
    F3State made = f3MakeState(drawer->space, &(F3StateDescription){ .program = drawer->programs[how->program],
        .attributes = { { 0, 0, 3, 0, 0, F3Float, offsetof(Corner, x) }, { 0, 1, 4, 0, 0, F3Float, offsetof(Corner, s) }, { 0, 2, 4, 1, 0, F3UnsignedByte, offsetof(Corner, color) } }, .attributeCount = 3, .streams = { { sizeof(Corner), 0 } },
        .looks = { { .isSmooth = how->isSmooth, .across = across, .down = down } }, .depthTest = (enum F3Test)how->test, .writesDepth = how->writesDepth, .blends = how->blends,
        .color = { (enum F3Factor)how->source, (enum F3Factor)how->aim, (enum F3Equation)how->equation }, .alpha = { F3One, F3Zero, F3Add }, .leavesColors = how->leaves });
    drawer->states[drawer->stateCount].how = *how; drawer->states[drawer->stateCount++].name = made;
    return made;
}

// MARK: - Pictures that are drawn into

static uint32_t pageDown(uint32_t format) { return gsBits(format) == 32 ? 32 : 64; }
static uint32_t pageOf(const Aim *aim, uint32_t x, uint32_t y) { return (aim->at / 32 + y / pageDown(aim->format) * aim->width + x / 64) % GS_PAGES; }
static int isLike(uint32_t one, uint32_t other) { return one == other || (gsBits(one) == 32 && gsBits(other) == 32 && one < 2 && other < 2); }

enum { Mixed = -2 };
static void nameWhole(GsDraw *drawer, uint32_t page) {
    const int8_t *owners = drawer->owners[page];
    drawer->wholes[page] = owners[0];
    for (uint32_t block = 1; block < GS_BLOCKS; block++) if (owners[block] != owners[0]) { drawer->wholes[page] = Mixed; return; }
}
static int hasPart(const GsDraw *drawer, uint32_t page, int number) {
    if (drawer->wholes[page] != Mixed) return drawer->wholes[page] == number;
    for (uint32_t block = 0; block < GS_BLOCKS; block++) if (drawer->owners[page][block] == number) return 1;
    return 0;
}
static GsArea areaOf(const Aim *aim) { return (GsArea){ aim->at, aim->width, aim->format, 0, 0, (int)aim->width * 64, (int)aim->height }; }

// What it has that is newer goes back into the memory.
static void bring(GsDraw *drawer, int number) {
    Aim *aim = &drawer->aims[number];
    Gs *gs = drawer->gs;
    uint32_t across = aim->width * 64, times = (uint32_t)drawer->times, down = pageDown(aim->format);
    int isAny = 0;
    for (uint32_t page = 0; page < GS_PAGES && !isAny; page++) isAny = hasPart(drawer, page, number);
    if (!isAny) return;
    uint32_t *texels = malloc((size_t)across * times * aim->height * times * 4), wide, high;
    GsArea all = areaOf(aim);
    gsBlockSize(aim->format, &wide, &high);
    if (texels && f3TakeTexels(drawer->space, aim->color, 0, 0, texels)) {
        drawer->report.brought++;
        for (uint32_t top = 0; top < aim->height; top += down) for (uint32_t left = 0; left < across; left += 64) {
            uint32_t page = pageOf(aim, left, top);
            if (!hasPart(drawer, page, number)) continue;
            for (uint32_t row = top; row < top + down && row < aim->height; row += high) for (uint32_t column = left; column < left + 64; column += wide) {
                if (drawer->owners[page][gsBlock(&all, column, row) % GS_BLOCKS] != number) continue;
                for (uint32_t y = row; y < row + high; y++) for (uint32_t x = column; x < column + wide; x++)
                    gsSetPixel(gs, aim->at, aim->width, aim->format, x, y, gsUncolor(aim->format, texels[(size_t)(y * times + times / 2) * across * times + x * times + times / 2]));
            }
        }
    }
    free(texels);
    for (uint32_t page = 0; page < GS_PAGES; page++) if (hasPart(drawer, page, number)) {
        for (uint32_t block = 0; block < GS_BLOCKS; block++) if (drawer->owners[page][block] == number) drawer->owners[page][block] = -1;
        nameWhole(drawer, page);
        int isSame = aim->seen[page] == gs->versions[page]++;
        if (isSame) aim->seen[page] = gs->versions[page];
    }
}
// Those that have anything of this page bring it back, but for one.
static int bringPage(GsDraw *drawer, uint32_t page, int but) {
    int isAny = 0;
    while (drawer->wholes[page] != -1 && drawer->wholes[page] != but) {
        int other = -1;
        for (uint32_t block = 0; block < GS_BLOCKS && other < 0; block++) if (drawer->owners[page][block] != but) other = drawer->owners[page][block];
        if (other < 0) break;
        bring(drawer, other); isAny = 1;
    }
    return isAny;
}
static void forgetAim(GsDraw *drawer, int number) {
    bring(drawer, number);
    f3ForgetTexture(drawer->space, drawer->aims[number].color);
    drawer->aims[number].isThere = 0;
}
// The pages that were collected, `count` of them, into the picture. Those blocks stay that are newer in it.
static void putPatches(GsDraw *drawer, int number, const uint32_t (*places)[2], uint32_t count) {
    const Aim *aim = &drawer->aims[number];
    const GsArea all = areaOf(aim);
    uint32_t across = aim->width * 64, down = pageDown(aim->format), first, corners = 0;
    if (!count) return;
    f3PutTexels(drawer->space, drawer->patches, 0, 0, (int)drawer->nextPatch * 64, (int)count * 64, drawer->patchTexels);
    f3Target(drawer->space, &(F3Target){ .color = aim->color });
    float (*to)[4] = f3Stream(drawer->space, count * GS_BLOCKS * 6, sizeof *to, &first);
    for (uint32_t index = 0; to && index < count; index++) {
        uint32_t x = places[index][0], y = places[index][1], page = pageOf(aim, x, y), wide = 64, high = down;
        int isMixed = drawer->wholes[page] == Mixed;
        if (isMixed) gsBlockSize(aim->format, &wide, &high);
        for (uint32_t top = 0; top < down; top += high) for (uint32_t left = 0; left < 64; left += wide) {
            if (isMixed && drawer->owners[page][gsBlock(&all, x + left, y + top) % GS_BLOCKS] == number) continue;
            static const uint8_t order[6] = { 0, 1, 2, 2, 1, 3 };
            for (int corner = 0; corner < 6; corner++) {
                uint32_t column = left + (order[corner] & 1 ? wide : 0), row = top + (order[corner] & 2 ? high : 0);
                float *one = to[corners++];
                one[0] = (float)(x + column) * 2 / (float)across - 1; one[1] = (float)(y + row) * 2 / (float)aim->height - 1;
                one[2] = (float)column / 64; one[3] = (float)((drawer->nextPatch + index) * 64 + row) / (PATCHES * 64);
            }
        }
    }
    if (corners) f3Draw(drawer->space, &(F3Draw){ .state = drawer->patchState, .streams = { F3StreamBuffer }, .first = first, .count = corners, .textures = { drawer->patches }, .blocks = { (const float[12]){ [8] = 2 } } });
    drawer->nextPatch += count;
    drawer->aims[number].alphas++;
    drawer->report.loaded += count;
}
// The pages that this area is in are as in the memory, where that is newer.
static void load(GsDraw *drawer, int number, uint32_t start, uint32_t above, uint32_t right, uint32_t bottom) {
    Aim *aim = &drawer->aims[number];
    uint32_t down = pageDown(aim->format), across = aim->width * 64, count = 0, places[PATCHES][2];
    for (uint32_t y = above / down * down; y < bottom && y < aim->height; y += down) for (uint32_t x = start / 64 * 64; x < right && x < across; x += 64) {
        uint32_t page = pageOf(aim, x, y);
        if (drawer->wholes[page] == number) continue;
        bringPage(drawer, page, number);
        if (aim->seen[page] == drawer->gs->versions[page]) continue;
        aim->seen[page] = drawer->gs->versions[page];
        if (drawer->nextPatch + count == PATCHES) { putPatches(drawer, number, places, count); drawer->nextPatch = count = 0; }
        uint32_t *texels = drawer->patchTexels + count * 64 * 64;
        gsPixels(drawer->gs, &(GsArea){ aim->at, aim->width, aim->format, (int)x, (int)y, 64, (int)down }, texels);
        for (uint32_t index = 0; index < down * 64; index++) texels[index] = gsColor(aim->format, texels[index], 0x8000000080ull);
        places[count][0] = x; places[count++][1] = y;
    }
    putPatches(drawer, number, places, count);
}
static int findAim(const GsDraw *drawer, uint32_t at, uint32_t width, uint32_t format) {
    for (int number = 0; number < MOST_AIMS; number++) { const Aim *aim = &drawer->aims[number]; if (aim->isThere && aim->at == at && aim->width == width && isLike(aim->format, format)) return number; }
    return -1;
}
static int aimFor(GsDraw *drawer, uint32_t at, uint32_t width, uint32_t format, uint32_t height) {
    int number = findAim(drawer, at, width, format);
    height = (height + 63) & ~63u;
    if (number >= 0 && drawer->aims[number].height < height) { forgetAim(drawer, number); number = -1; }
    if (number < 0) {
        for (int one = 0; one < MOST_AIMS; one++) if (!drawer->aims[one].isThere) { number = one; break; } else if (number < 0 || drawer->aims[one].mark < drawer->aims[number].mark) number = one;
        Aim *aim = &drawer->aims[number];
        if (aim->isThere) forgetAim(drawer, number);
        if (height < 256) height = 256;
        aim->at = at; aim->width = width; aim->format = format; aim->height = height; aim->isThere = 1;
        aim->color = f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = (int)width * 64 * drawer->times, .height = (int)height * drawer->times, .format = F3Bytes });
        for (uint32_t page = 0; page < GS_PAGES; page++) aim->seen[page] = drawer->gs->versions[page] - 1;
        aim->alphas++;
    }
    drawer->aims[number].mark = ++drawer->mark;
    if (format < 2) drawer->aims[number].format = drawer->aims[number].format == Ct32 ? Ct32 : format;
    return number;
}
static F3Texture depthFor(GsDraw *drawer, uint32_t at, const Aim *aim, int *isNew) {
    Depth *oldest = &drawer->depths[0];
    *isNew = 0;
    for (int number = 0; number < MOST_DEPTHS; number++) {
        Depth *one = &drawer->depths[number];
        if (one->isThere && one->at == at && one->width == aim->width && one->height == aim->height) { one->mark = ++drawer->mark; return one->name; }
        if (!one->isThere) { if (oldest->isThere) oldest = one; } else if (oldest->isThere && one->mark < oldest->mark) oldest = one;
    }
    if (oldest->isThere) f3ForgetTexture(drawer->space, oldest->name);
    *oldest = (Depth){ at, aim->width, aim->height, ++drawer->mark, 1, f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = (int)aim->width * 64 * drawer->times, .height = (int)aim->height * drawer->times, .format = F3Depth }) };
    *isNew = 1;
    return oldest->name;
}

// MARK: - Textures

static uint32_t tableSum(GsDraw *drawer) {
    if (drawer->tableVersion != drawer->gs->tableVersion || !drawer->tableSum) {
        uint32_t sum = 2166136261u;
        for (int index = 0; index < 512; index++) sum = (sum ^ drawer->gs->table[index]) * 16777619u;
        drawer->tableSum = sum | 1; drawer->tableVersion = drawer->gs->tableVersion;
    }
    return drawer->tableSum;
}
// Whether that picture has something of the area; or any has, and which.
static int ownersOf(const GsDraw *drawer, const GsArea *area, int number, int *which) {
    uint32_t first, wide, high;
    int pages = gsPages(area, &first), isAny = 0;
    for (int page = 0; page < pages && !isAny; page++) isAny = drawer->wholes[(first + (uint32_t)page) % GS_PAGES] != -1;
    if (!isAny) return 0;
    gsBlockSize(area->format, &wide, &high);
    for (uint32_t y = (uint32_t)area->y / high * high; y < (uint32_t)(area->y + area->down); y += high) for (uint32_t x = (uint32_t)area->x / wide * wide; x < (uint32_t)(area->x + area->across); x += wide) {
        uint32_t block = gsBlock(area, x, y);
        int owner = drawer->owners[block / GS_BLOCKS][block % GS_BLOCKS];
        if (owner < 0 || (which == NULL && owner != number)) continue;
        if (which) *which = owner;
        return 1;
    }
    return 0;
}
static int isPaletted(uint32_t format) { return format == T8 || format == T4 || format == T8H || format == T4HL || format == T4HH; }
static Seen textureFor(GsDraw *drawer, uint64_t tex0, uint32_t width, uint32_t height, int aimed) { // aimed: the picture that is drawn into, or -1
    Gs *gs = drawer->gs;
    GsArea area = { BITS(tex0, 0, 14), BITS(tex0, 14, 6), BITS(tex0, 20, 6), 0, 0, (int)width, (int)height };
    if (!area.width) area.width = 1;
    if (area.across > (int)area.width * 64) area.across = (int)area.width * 64;       // it would go on in the next pages, which are others' already
    uint32_t first;
    int pages = gsPages(&area, &first), number = findAim(drawer, area.at, area.width, area.format);
    // A picture that was drawn is looked at where it is.
    if (number >= 0) {
        if (ownersOf(drawer, &area, number, NULL)) {
            Aim *aim = &drawer->aims[number];
            uint32_t bottom = height < aim->height ? height : aim->height;
            load(drawer, number, 0, 0, (uint32_t)area.across, bottom);
            aim->mark = ++drawer->mark;
            if (number != aimed) return (Seen){ aim->color, aim->width * 64, aim->height, 1 };
            if (drawer->copyWidth != aim->width || drawer->copyHeight != aim->height) {
                if (drawer->copy) f3ForgetTexture(drawer->space, drawer->copy);
                drawer->copy = f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = (int)aim->width * 64 * drawer->times, .height = (int)aim->height * drawer->times, .format = F3Bytes });
                drawer->copyWidth = aim->width; drawer->copyHeight = aim->height;
            }
            f3Target(drawer->space, &(F3Target){ .color = drawer->copy });
            f3Draw(drawer->space, &(F3Draw){ .state = drawer->loading, .streams = { drawer->whole }, .count = 6, .textures = { aim->color }, .blocks = { (const float[12]){ -1, -1, 2, 2, 0, 0, 1, 1, 2, 0, 0, 0 } } });
            return (Seen){ drawer->copy, aim->width * 64, aim->height, 1 };
        }
    }
    uint32_t sum = 0, table = isPaletted(area.format) ? tableSum(drawer) : 0;
    uint64_t key = (tex0 & 0x3FFFFFFFFull) | (isPaletted(area.format) ? tex0 & 0x1FF8000000000000ull : 0);
    for (int owner; ownersOf(drawer, &area, -1, &owner);) bring(drawer, owner);
    for (int page = 0; page < pages; page++) sum = sum * 31 + gs->versions[(first + (uint32_t)page) % GS_PAGES];
    Kept *kept = NULL, *oldest = &drawer->textures[0];
    for (int index = 0; index < drawer->textureCount && !kept; index++) {
        Kept *one = &drawer->textures[index];
        if (one->tex0 == key && one->alpha == gs->textureAlpha && one->table == table && one->sum == sum) kept = one;
        if (one->mark < oldest->mark) oldest = one;
    }
    // Programs bring the same textures to the same places again and again: what is there may be known.
    uint64_t content = kept ? 0 : gsContent(gs, area.at, area.width, area.format, (uint32_t)area.across, height);
    for (int index = 0; index < drawer->textureCount && !kept; index++) {
        Kept *one = &drawer->textures[index];
        if (one->tex0 == key && one->alpha == gs->textureAlpha && one->table == table && one->content == content) { kept = one; kept->sum = sum; }
    }
    if (kept) { kept->mark = ++drawer->mark; return (Seen){ kept->name, width, height, 0 }; }
    if (drawer->textureCount < MOST_TEXTURES) kept = &drawer->textures[drawer->textureCount++]; else { kept = oldest; f3ForgetTexture(drawer->space, kept->name); }
    kept->name = f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = (int)width, .height = (int)height, .format = F3Bytes });
    kept->content = content; kept->tex0 = key; kept->alpha = gs->textureAlpha; kept->table = table; kept->sum = sum; kept->mark = ++drawer->mark;
    gsTexture(gs, tex0, width, height, drawer->texels);
    f3PutTexels(drawer->space, kept->name, 0, 0, 0, (int)height, drawer->texels);
    drawer->report.decoded++;
    return (Seen){ kept->name, width, height, 0 };
}

// MARK: - Drawing

// Of (A - B) * C + D: what the shader gives, and what the GPU does with it. A second time is needed if the picture's alpha is another than that.
static int asksPicture(uint64_t alpha, uint32_t format) { return BITS(alpha, 4, 2) == 1 && BITS(alpha, 0, 2) != BITS(alpha, 2, 2) && format != Ct24; }        // whether the picture's own alpha is asked for
static void setBlending(GsDraw *drawer, How *how, Frame *frame, uint32_t format, int *needsAlpha) {
    uint64_t alpha = drawer->context.alpha;
    uint32_t a = BITS(alpha, 0, 2), b = BITS(alpha, 2, 2), c = BITS(alpha, 4, 2), d = BITS(alpha, 6, 2);
    int color = (a == 0) - (b == 0), more = d == 0, there = (a == 1) - (b == 1), rest = d == 1, isPictures = asksPicture(alpha, format);
    how->blends = 1;
    frame->blend[0] = (float)color; frame->blend[1] = (float)more;
    frame->blend[2] = isPictures ? 2 : c != 0; frame->blend[3] = c == 1 ? 1 : (float)BITS(alpha, 32, 8) / 128;
    how->source = F3One; how->equation = F3Add;
    if (color < 0 && !more) how->equation = F3SubtractReversed;
    int usesAlpha = 0;
    if (!there) how->aim = rest ? F3One : F3Zero;
    else if (there < 0 && rest) { how->aim = F3OtherSourceAlpha; usesAlpha = 1; }
    else if (there < 0) { how->aim = F3SourceAlpha; how->equation = F3Subtract; usesAlpha = 1; }
    else if (!rest) { how->aim = F3SourceAlpha; usesAlpha = 1; }
    else { how->aim = F3One; if (!color && !more) { how->source = F3AimColor; frame->alphas[0] = 2; } else drawer->report.inexact++; }
    if (usesAlpha) frame->alphas[0] = 1;
    *needsAlpha = frame->alphas[0] != 0 && !(how->leaves & 8);
}
static void flush(GsDraw *drawer) {
    uint32_t count = drawer->cornerCount;
    if (!count) return;
    drawer->cornerCount = 0;
    const GsContext *now = &drawer->context;
    uint32_t at = BITS(now->frame, 0, 9) * 32, width = BITS(now->frame, 16, 6), format = BITS(now->frame, 24, 6), mask = (uint32_t)(now->frame >> 32), test = (uint32_t)now->test;
    uint32_t left = BITS(now->scissor, 0, 11), right = BITS(now->scissor, 16, 11) + 1, top = BITS(now->scissor, 32, 11), bottom = BITS(now->scissor, 48, 11) + 1;
    if (drawer->least[0] > (float)left) left = (uint32_t)drawer->least[0];
    if (drawer->least[1] > (float)top) top = (uint32_t)drawer->least[1];
    if (drawer->most[0] < 0 || drawer->most[1] < 0) return;
    if (drawer->most[0] + 1 < (float)right) right = (uint32_t)drawer->most[0] + 2 < right ? (uint32_t)drawer->most[0] + 2 : right;
    if (drawer->most[1] + 1 < (float)bottom) bottom = (uint32_t)drawer->most[1] + 2 < bottom ? (uint32_t)drawer->most[1] + 2 : bottom;
    if (!width || left >= right || top >= bottom || left >= width * 64) return;
    if (right > width * 64) right = width * 64;
    if (bottom > 1024) bottom = 1024;
    if (format >= Z32) { format = format == Z32 ? Ct32 : format == Z24 ? Ct24 : Ct16; drawer->report.inexact++; }

    int aimed = aimFor(drawer, at, width, format, bottom);
    Frame frame = { .alphas = { 0 } };
    How how = { 0 };
    F3Texture picture = 0;
    if (drawer->mode >> 4 & 1) {
        uint32_t across = BITS(now->tex0, 26, 4), down = BITS(now->tex0, 30, 4), textureFormat = BITS(now->tex0, 20, 6);
        across = 1u << (across > 10 ? 10 : across); down = 1u << (down > 10 ? 10 : down);
        // Programs say larger sizes than there are, and what is behind the texture may be something else.
        uint32_t used = down, tall = BITS(now->tex0, 30, 4), wrapsDown = BITS(now->clamp, 2, 2);
        float scale = drawer->mode >> 8 & 1 ? 1 : (float)down;
        if (down > 256 && wrapsDown < 2 && drawer->leastT * scale >= -0.5f && drawer->mostT * scale <= (float)down) for (tall = 6, used = 64; (float)used < drawer->mostT * scale + 1 && used < down; tall++) used *= 2;
        Seen seen = textureFor(drawer, (now->tex0 & ~0x3C0000000ull) | (uint64_t)tall << 30, across, used, aimed);
        aimed = aimFor(drawer, at, width, format, bottom);
        picture = seen.name;
        how.program |= 1; how.isSmooth = now->tex1 >> 5 & 1;
        frame.size[0] = 1 / (float)seen.width; frame.size[1] = 1 / (float)seen.height; frame.size[2] = (float)across; frame.size[3] = (float)down;
        frame.way[0] = (float)BITS(now->tex0, 35, 2); frame.way[1] = (float)BITS(now->tex0, 34, 1); frame.way[2] = (float)BITS(drawer->mode, 8, 1); frame.way[3] = how.isSmooth ? 0 : 1.0f / 256;
        for (int axis = 0; axis < 2; axis++) {
            uint32_t wrap = BITS(now->clamp, axis * 2, 2), size = axis ? down : across, least = BITS(now->clamp, axis ? 24 : 4, 10), most = BITS(now->clamp, axis ? 34 : 14, 10);
            if (axis && used < down) { wrap = 1; size = used; }
            if (wrap == 1) { wrap = 2; least = 0; most = size - 1; }
            if (wrap == 0 && seen.isAim) { wrap = 3; least = size - 1; most = 0; }
            if (wrap == 0) how.isRepeated |= (uint8_t)(1 << axis);
            frame.wraps[axis] = (float)wrap; frame.ends[axis] = (float)least; frame.ends[axis + 2] = (float)most;
        }
        if (seen.isAim && textureFormat != Ct32) { frame.alphas[1] = textureFormat == Ct24 ? 1 : 2; frame.alphas[2] = (float)BITS(drawer->textureAlpha, 0, 8); frame.alphas[3] = (float)BITS(drawer->textureAlpha, 32, 8); }
    }
    load(drawer, aimed, left, top, right, bottom);
    Aim *aim = &drawer->aims[aimed];
    for (uint32_t y = top / pageDown(format) * pageDown(format); y < bottom; y += pageDown(format)) for (uint32_t x = left / 64 * 64; x < right; x += 64) {
        uint32_t page = pageOf(aim, x, y);
        if (drawer->wholes[page] != aimed) { memset(drawer->owners[page], aimed, GS_BLOCKS); drawer->wholes[page] = (int8_t)aimed; }
    }

    // Where may be drawn, for all of them at once: what they write into alpha themselves counts for the next ones.
    int asksUnder = (test >> 14 & 1 && format != Ct24) || (drawer->mode >> 6 & 1 && asksPicture(now->alpha, format));
    if (asksUnder) {
        if (drawer->underWidth != aim->width || drawer->underHeight != aim->height) {
            if (drawer->under) f3ForgetTexture(drawer->space, drawer->under);
            drawer->under = f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = (int)aim->width * 64 * drawer->times, .height = (int)aim->height * drawer->times, .format = F3Bytes });
            drawer->underWidth = aim->width; drawer->underHeight = aim->height; drawer->underAim = -1;
        }
        if (drawer->underAim != aimed || drawer->underAlphas != aim->alphas) {
            f3Target(drawer->space, &(F3Target){ .color = drawer->under });
            f3Draw(drawer->space, &(F3Draw){ .state = drawer->loading, .streams = { drawer->whole }, .count = 6, .textures = { aim->color }, .blocks = { (const float[12]){ -1, -1, 2, 2, 0, 0, 1, 1, 2, 0, 0, 0 } } });
            drawer->underAim = aimed; drawer->underAlphas = aim->alphas;
        }
        how.program |= 4;
        frame.wraps[2] = test >> 14 & 1 ? (float)(test >> 15 & 1) : 2;
    }
    int isNew, times = drawer->times;
    F3Texture depth = depthFor(drawer, BITS(now->depth, 0, 9) * 32, aim, &isNew);
    f3Target(drawer->space, &(F3Target){ .color = aim->color, .depthTexture = depth, .clears = isNew ? F3ClearDepth : 0, .depth = 0 });
    uint32_t first;
    Corner *to = f3Stream(drawer->space, count, sizeof *to, &first);
    if (!to) return;
    memcpy(to, drawer->corners, count * sizeof *to);

    frame.screen[0] = 2 / ((float)width * 64); frame.screen[1] = 2 / (float)aim->height; frame.screen[2] = frame.screen[3] = (0.5f - 1.0f / 32) / (float)times;
    for (int index = 0; index < 3; index++) frame.fog[index] = (float)BITS(drawer->fogColor, index * 8, 8);
    frame.tests[2] = (float)BITS(now->fixes, 0, 1); frame.tests[3] = (float)BITS(drawer->mode, 5, 1);
    for (int index = 0; index < 4; index++) { uint32_t part = mask >> index * 8 & 255; if (part == 255) how.leaves |= (uint8_t)(1 << index); else if (part) drawer->report.inexact++; }
    if (format == Ct24) how.leaves |= 8;
    static const uint8_t depthTests[4] = { F3Never, F3Always, F3GreaterEqual, F3Greater };
    how.test = test >> 16 & 1 ? depthTests[BITS(test, 17, 2)] : F3Always;
    how.writesDepth = test >> 16 & 1 && !(now->depth >> 32 & 1);
    if (!(how.leaves & 8)) { aim->alphas++; if (asksUnder && count > 6) drawer->report.inexact++; }
    int needsAlpha = 0;
    frame.blend[1] = 1; frame.blend[2] = 1;
    if (drawer->mode >> 6 & 1) setBlending(drawer, &how, &frame, format, &needsAlpha);

    F3Draw draw = { .streams = { F3StreamBuffer }, .first = first, .count = count, .textures = { picture ? picture : asksUnder ? drawer->under : 0, picture && asksUnder ? drawer->under : 0 }, .blocks = { &frame }, .area = { (int)left * times, (int)top * times, (int)right * times, (int)bottom * times } };
    uint32_t condition = test & 1 ? BITS(test, 1, 3) : 1, fails = BITS(test, 12, 2);
    // Those that fail the alpha test may still leave something: they come in a second round, with the opposite test.
    for (int round = 0; round < 2; round++) {
        static const uint8_t opposites[8] = { 1, 0, 5, 6, 7, 2, 3, 4 };
        How one = how;
        uint32_t asks = round ? opposites[condition] : condition;
        if (round && (condition == 1 || !fails)) break;
        if (asks == 0) continue;
        if (round) { if (fails != 2) one.writesDepth = 0; if (fails == 2) one.leaves = 15; if (fails == 3) one.leaves |= 8; }
        if (asks != 1) one.program |= 2;
        frame.tests[0] = (float)asks; frame.tests[1] = (float)BITS(test, 4, 8);
        if ((one.leaves & 7) != 7 || !needsAlpha || one.leaves == 15) {
            How colors = one;
            if (needsAlpha) colors.leaves |= 8;
            if (colors.leaves != 15 || colors.writesDepth) { draw.state = stateFor(drawer, &colors); f3Draw(drawer->space, &draw); }
        }
        if (needsAlpha && !(one.leaves & 8)) {
            Frame alphas = frame;
            How only = one;
            alphas.alphas[0] = 0;
            only.leaves = 7; only.blends = only.source = only.aim = only.equation = 0; only.writesDepth = (one.leaves & 7) == 7 && one.writesDepth;
            if (only.test == F3Greater && one.writesDepth && !only.writesDepth) only.test = F3GreaterEqual;     // its own depth is there already
            draw.blocks[0] = &alphas; draw.state = stateFor(drawer, &only);
            f3Draw(drawer->space, &draw);
            draw.blocks[0] = &frame;
        }
    }
}

static void addCorner(GsDraw *drawer, const GsVertex *from, float x, float y, const GsVertex *colored, float depth) {
    Corner *to = &drawer->corners[drawer->cornerCount++];
    int isPlace = drawer->mode >> 8 & 1;
    *to = (Corner){ x, y, (float)from->z * depth, isPlace ? from->u : from->s, isPlace ? from->v : from->t, from->q != 0 ? from->q : 1, from->fog, { 0 } };
    if (to->z > 1) to->z = 1;
    float t = isPlace ? to->t : to->t / to->q;
    if (!(t >= drawer->leastT)) drawer->leastT = t;
    if (!(t <= drawer->mostT)) drawer->mostT = t;
    memcpy(to->color, colored->color, 4);
    if (x < drawer->least[0]) drawer->least[0] = x;
    if (y < drawer->least[1]) drawer->least[1] = y;
    if (x > drawer->most[0]) drawer->most[0] = x;
    if (y > drawer->most[1]) drawer->most[1] = y;
}
static void drawPrimitive(Gs *gs, void *context, int corners, const GsVertex *v, int isRectangle) {
    GsDraw *drawer = context;
    const GsContext *now = gsNow(gs);
    uint64_t mode = gsMode(gs) & 0x7F8;
    if (!drawer->cornerCount || drawer->cornerCount + 6 > MOST_CORNERS || mode != drawer->mode || gs->textureAlpha != drawer->textureAlpha || gs->fogColor != drawer->fogColor || memcmp(now, &drawer->context, sizeof *now)) {
        flush(drawer);
        drawer->context = *now; drawer->mode = mode; drawer->textureAlpha = gs->textureAlpha; drawer->fogColor = gs->fogColor;
        drawer->least[0] = drawer->least[1] = 1e9f; drawer->most[0] = drawer->most[1] = -1e9f; drawer->leastT = 1e9f; drawer->mostT = -1e9f;
    }
    uint32_t depthFormat = 0x30 | BITS(now->depth, 24, 4);
    float depth = depthFormat == Z32 ? 1.0f / 4294967296.0f : depthFormat == Z24 ? 1.0f / 16777216.0f : 1.0f / 65536.0f;
    const GsVertex *last = &v[corners - 1];
    int isSmooth = mode >> 3 & 1;
    if (corners == 3) { for (int index = 0; index < 3; index++) addCorner(drawer, &v[index], v[index].x, v[index].y, isSmooth ? &v[index] : last, depth); return; }
    GsVertex four[4];
    if (isRectangle) { // the second corner says color, depth and fog
        for (int index = 0; index < 4; index++) {
            const GsVertex *across = &v[index & 1], *down = &v[index >> 1];
            four[index] = v[1];
            four[index].x = across->x; four[index].y = down->y; four[index].u = across->u; four[index].v = down->v; four[index].s = across->s; four[index].t = down->t;
        }
    } else if (corners == 2) { // a line is a strip of a pixel
        float across = v[1].x - v[0].x, down = v[1].y - v[0].y;
        int isLong = (across < 0 ? -across : across) >= (down < 0 ? -down : down);
        for (int index = 0; index < 4; index++) { float side = index >> 1 ? 0.5f : -0.5f; four[index] = v[index & 1]; if (isLong) four[index].y += side; else four[index].x += side; }
    } else for (int index = 0; index < 4; index++) { four[index] = v[0]; four[index].x += index & 1 ? 0.5f : -0.5f; four[index].y += index >> 1 ? 0.5f : -0.5f; }
    static const uint8_t order[6] = { 0, 1, 2, 2, 1, 3 };
    for (int index = 0; index < 6; index++) { const GsVertex *one = &four[order[index]]; addCorner(drawer, one, one->x, one->y, isSmooth && !isRectangle ? one : last, depth); }
}
static void settle(Gs *gs, void *context, const GsArea *area, int isWritten) {
    GsDraw *drawer = context;
    flush(drawer);
    int number;
    if (!isWritten) { while (ownersOf(drawer, area, -1, &number)) bring(drawer, number); return; }
    if (!ownersOf(drawer, area, -1, &number)) return;
    // What is written over whole blocks need not come back first; nor what is around a few pixels, which programs do not look at again.
    uint32_t wide, high, right = (uint32_t)(area->x + area->across), bottom = (uint32_t)(area->y + area->down);
    int isSmall = area->across * area->down <= 64;
    gsBlockSize(area->format, &wide, &high);
    for (uint32_t y = (uint32_t)area->y / high * high; y < bottom; y += high) for (uint32_t x = (uint32_t)area->x / wide * wide; x < right; x += wide) {
        uint32_t block = gsBlock(area, x, y), page = block / GS_BLOCKS;
        int8_t *owner = &drawer->owners[page][block % GS_BLOCKS];
        if (*owner < 0) continue;
        if (!isSmall && (x < (uint32_t)area->x || y < (uint32_t)area->y || x + wide > right || y + high > bottom)) { bring(drawer, *owner); continue; }
        *owner = -1;
        nameWhole(drawer, page);
    }
}

// MARK: - What is shown

static void setSize(GsDraw *drawer) {
    int width = drawer->wantedWidth, height = drawer->wantedHeight, scale = drawer->wantedScale;
    if ((width != drawer->width || height != drawer->height || scale != drawer->scale) && f3Resize(drawer->space, width, height, scale)) { drawer->width = width; drawer->height = height; drawer->scale = scale; drawer->mostTimes = MOST_TIMES; }
    if (++drawer->looked == LOOK_FIELDS) {
        uint32_t heldUp = drawer->gs->heldUp;
        if (heldUp - drawer->heldUp > MOST_HELD_UP && drawer->times > 1) drawer->mostTimes = drawer->times - 1;
        drawer->looked = 0; drawer->heldUp = heldUp;
    }
    int times = drawer->isOriginal ? 1 : (drawer->height * drawer->scale + 300) / 448;
    if (times < 1) times = 1;
    if (times > drawer->mostTimes) times = drawer->mostTimes;
    if (times == drawer->times) return;
    for (int number = 0; number < MOST_AIMS; number++) if (drawer->aims[number].isThere) forgetAim(drawer, number);
    for (int number = 0; number < MOST_DEPTHS; number++) if (drawer->depths[number].isThere) { f3ForgetTexture(drawer->space, drawer->depths[number].name); drawer->depths[number].isThere = 0; }
    if (drawer->copy) f3ForgetTexture(drawer->space, drawer->copy);
    if (drawer->under) f3ForgetTexture(drawer->space, drawer->under);
    drawer->copy = drawer->under = 0; drawer->copyWidth = drawer->copyHeight = drawer->underWidth = drawer->underHeight = 0;
    drawer->times = times;
}
static void show(Gs *gs, void *context) {
    GsDraw *drawer = context;
    GsShown shown[2];
    int is[2] = { gsShown(gs, 0, &shown[0]), gsShown(gs, 1, &shown[1]) }, left = 100000, top = 100000, right = 0, bottom = 0;
    flush(drawer);
    Seen seen[2];
    for (int number = 0; number < 2; number++) if (is[number]) {
        const GsShown *one = &shown[number];
        uint32_t across = 64, down = 64;
        while (across < one->x + one->across && across < 1024) across *= 2;
        while (down < one->y + one->down && down < 1024) down *= 2;
        uint32_t format = one->format == Ct16S || one->format == Ct16 || one->format == Ct24 ? one->format : Ct32, logs[2] = { 0, 0 };
        while (1u << logs[0] < across) logs[0]++;
        while (1u << logs[1] < down) logs[1]++;
        uint64_t before = gs->textureAlpha;
        gs->textureAlpha = 0x8000000080ull;
        seen[number] = textureFor(drawer, one->at | (uint64_t)one->width << 14 | (uint64_t)format << 20 | (uint64_t)logs[0] << 26 | (uint64_t)logs[1] << 30, across, down, -1);
        gs->textureAlpha = before;
        if (one->left < left) left = one->left;
        if (one->top < top) top = one->top;
        if (one->left + (int)one->across > right) right = one->left + (int)one->across;
        if (one->top + (int)one->down > bottom) bottom = one->top + (int)one->down;
    }
    uint32_t mode = (uint32_t)gs->showing[0], back = (uint32_t)gs->showing[14];
    f3Target(drawer->space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .clearColor = { (float)(back & 255) / 255, (float)(back >> 8 & 255) / 255, (float)(back >> 16 & 255) / 255, 1 }, .depth = 1 });
    for (int number = 1; number >= 0; number--) {
        if (!is[number] || (number == 1 && mode >> 7 & 1 && is[0])) continue;
        const GsShown *one = &shown[number];
        float width = (float)(right - left), height = (float)(bottom - top);
        const float part[12] = { (float)(one->left - left) * 2 / width - 1, 1 - (float)(one->top - top) * 2 / height, (float)one->across * 2 / width, (float)one->down * -2 / height,
            (float)one->x / (float)seen[number].width, (float)one->y / (float)seen[number].height, (float)one->across / (float)seen[number].width, (float)one->down / (float)seen[number].height, number ? 1 : mode >> 5 & 1, number ? 1 : (float)(mode >> 8 & 255) / 255, 0, 0 };
        f3Draw(drawer->space, &(F3Draw){ .state = drawer->showings[number == 0], .streams = { drawer->whole }, .count = 6, .textures = { seen[number].name }, .blocks = { part } });
    }
    setSize(drawer);
    f3HandOver(drawer->space);
}

// MARK: - The drawer

GsDraw *gsDrawOpen(Gs *gs, int width, int height, int scale, char *problem, size_t room) {
    GsDraw *drawer = calloc(1, sizeof *drawer);
    if (drawer) { drawer->corners = malloc(MOST_CORNERS * sizeof *drawer->corners); drawer->texels = malloc(1024 * 1024 * 4); drawer->patchTexels = calloc(PATCHES, 64 * 64 * 4); }
    if (!drawer || !drawer->corners || !drawer->texels || !drawer->patchTexels) { snprintf(problem, room, "There is not enough memory."); gsDrawClose(drawer); return NULL; }
    drawer->gs = gs; drawer->times = 1; drawer->mostTimes = MOST_TIMES;
    drawer->width = drawer->wantedWidth = width; drawer->height = drawer->wantedHeight = height; drawer->scale = drawer->wantedScale = scale;
    memset(drawer->owners, -1, sizeof drawer->owners); memset(drawer->wholes, -1, sizeof drawer->wholes);
    drawer->space = f3Open(width, height, scale, 0);
    if (!drawer->space) { snprintf(problem, room, "This computer has no GPU that X51 knows."); gsDrawClose(drawer); return NULL; }
    for (int kind = 0; kind < 8; kind++) if (!(drawer->programs[kind] = makeProgram(drawer, kind, problem, room))) { gsDrawClose(drawer); return NULL; }
    drawer->showing = f3MakeProgram(drawer->space, &(F3ProgramDescription){ .corners = wholeText, .pixels = showText, .blocks = { "Part" }, .textures = { "picture" } }, problem, room);
    if (drawer->showing) drawer->patching = f3MakeProgram(drawer->space, &(F3ProgramDescription){ .corners = patchText, .pixels = showText, .blocks = { "Part" }, .textures = { "picture" } }, problem, room);
    if (!drawer->patching) { gsDrawClose(drawer); return NULL; }
    drawer->patches = f3MakeTexture(drawer->space, &(F3TextureDescription){ .width = 64, .height = PATCHES * 64, .format = F3Bytes });
    drawer->whole = f3MakeBuffer(drawer->space, (const float[]){ 0, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 1 }, 48);
    F3StateDescription plain = { .program = drawer->showing, .attributes = { { 0, 0, 2, 0, 0, F3Float, 0 } }, .attributeCount = 1, .streams = { { 8, 0 } }, .looks = { { .across = F3Clamp, .down = F3Clamp } } };
    drawer->loading = f3MakeState(drawer->space, &plain);
    F3StateDescription patch = plain;
    patch.program = drawer->patching; patch.attributes[0].size = 4; patch.streams[0].stride = 16;
    drawer->patchState = f3MakeState(drawer->space, &patch);
    plain.looks[0].isSmooth = 1;
    drawer->showings[0] = f3MakeState(drawer->space, &plain);
    plain.blends = 1; plain.color.source = F3SourceAlpha; plain.color.aim = F3OtherSourceAlpha; plain.alpha.source = F3Zero; plain.alpha.aim = F3One;
    drawer->showings[1] = f3MakeState(drawer->space, &plain);
    gs->drawer = (GsDrawer){ drawer, drawPrimitive, settle, show };
    return drawer;
}
void gsDrawClose(GsDraw *drawer) {
    if (!drawer) return;
    if (drawer->gs) gsFinish(drawer->gs);
    if (drawer->gs && drawer->gs->drawer.context == drawer) drawer->gs->drawer = (GsDrawer){ 0 };
    if (drawer->space) f3Close(drawer->space);
    free(drawer->corners); free(drawer->texels); free(drawer->patchTexels); free(drawer);
}
void gsDrawResize(GsDraw *drawer, int width, int height, int scale) { drawer->wantedWidth = width; drawer->wantedHeight = height; drawer->wantedScale = scale; }
void gsDrawOptions(GsDraw *drawer, int isOriginal) { drawer->isOriginal = isOriginal; }
Facet3D *gsDrawSpace(GsDraw *drawer) { return drawer->space; }
void gsDrawSettle(GsDraw *drawer) { flush(drawer); for (int number = 0; number < MOST_AIMS; number++) if (drawer->aims[number].isThere) bring(drawer, number); }
GsDrawReport gsDrawReport(const GsDraw *drawer) { return drawer->report; }
