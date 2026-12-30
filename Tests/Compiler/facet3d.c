// Facet3D, X51's own way to draw in space. What is not as it should be is said with DIFF. It needs an Arm64 computer with a GPU.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X51.h>
#include "Facet3D.h"

#define SIDE 200                    // more than one tile of some GPUs
static Facet3D *space;
static const Surface *shown;

static void countOne(void *count) { ++*(int *)count; }
static int near(int one, int other) { return one - other <= 2 && other - one <= 2; }
static void isSo(const char *name, long got, long wanted) { if (got != wanted) printf("DIFF %s is %ld, not %ld\n", name, got, wanted); }
static void seen(const char *name, int x, int y, int red, int green, int blue) { // y from the top, as a surface has it
    const uint8_t *four = shown ? (const uint8_t *)shown->memory + (size_t)y * shown->bytesPerRow + (size_t)x * 4 : (const uint8_t[]){ 0, 0, 0, 0 };
    if (four[0] != 255 || !near(four[1], red) || !near(four[2], green) || !near(four[3], blue)) printf("DIFF %s at %d, %d is %d %d %d %d, not 255 %d %d %d\n", name, x, y, four[0], four[1], four[2], four[3], red, green, blue);
}
static void finish(void) { uint32_t failed = f3Report(space).failed; f3HandOver(space); shown = f3Show(space, 1); isSo("runs that failed", f3Report(space).failed - failed, 0); }

typedef struct { float x, y, z; uint8_t color[4]; float u, v; } Corner;
typedef struct { float tint[4], move[4]; } Frame;
static const char corners[] = "#version 300 es\nlayout(location = 0) in vec3 place; layout(location = 1) in vec4 color; layout(location = 2) in vec2 at; layout(std140) uniform Frame { vec4 tint; vec4 move; }; out vec4 c; out vec2 uv; void main() { c = color; uv = at; gl_Position = vec4(place + move.xyz, 1.0); }";
static const char plain[] = "#version 300 es\nprecision highp float; layout(std140) uniform Frame { vec4 tint; vec4 move; }; in vec4 c; out vec4 o; void main() { o = c * tint; }";
static const char textured[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; in vec4 c; in vec2 uv; out vec4 o; void main() { o = texture(picture, uv) * c; }";
static const Frame usual = { { 1, 1, 1, 1 }, { 0, 0, 0, 0 } };

static F3Program programOf(const char *pixels) {
    char problem[300];
    F3Program made = f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = pixels, .blocks = { "Frame" }, .textures = { "picture" } }, problem, sizeof problem);
    if (!made) printf("DIFF a program: %s\n", problem);
    return made;
}
static F3StateDescription describe(F3Program program) {
    return (F3StateDescription){ .program = program, .attributes = { { 0, 0, 3, 0, 0, F3Float, 0 }, { 0, 1, 4, 1, 0, F3UnsignedByte, 12 }, { 0, 2, 2, 0, 0, F3Float, 16 } }, .attributeCount = 3, .streams = { { sizeof(Corner), 0 } } };
}
static uint32_t square(float left, float low, float right, float high, float z, uint32_t color) { // six corners; the first one's number. color: 0xRRGGBBAA
    static const uint8_t order[6] = { 0, 1, 2, 2, 1, 3 };
    uint32_t first = 0;
    Corner *to = f3Stream(space, 6, sizeof *to, &first);
    for (int index = 0; to && index < 6; index++) {
        int right_ = order[index] & 1, high_ = order[index] >> 1;
        to[index] = (Corner){ right_ ? right : left, high_ ? high : low, z, { (uint8_t)(color >> 24), (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color }, (float)right_, (float)high_ };
    }
    return first;
}
static void drawSquare(F3State state, float left, float low, float right, float high, float z, uint32_t color, const Frame *frame, F3Texture texture) {
    f3Draw(space, &(F3Draw){ .state = state, .streams = { F3StreamBuffer }, .first = square(left, low, right, high, z, color), .count = 6, .textures = { texture }, .blocks = { frame } });
}

// What can be seen through, sorted at each pixel: planes that lie any way and go through each other, as the GPU mixes them and as it is
// calculated here, one after the other from the back.
typedef struct { float left, low, right, high, z, across, up; uint32_t color; int kind; } Plane;       // z: in its middle, and how much it changes from side to side; kind: 0 over, 1 added, 2 with holes, 3 solid
#define PLANES 60
static Plane planes[PLANES];
static const char holes[] = "#version 300 es\nprecision highp float; layout(std140) uniform Frame { vec4 tint; vec4 move; }; in vec4 c; in vec2 uv; out vec4 o; void main() { if (c.a < 0.3 && fract(uv.x * 4.0) < 0.5) discard; o = c * tint; }";
static uint32_t wild = 5;
static float chance(void) { wild = wild * 1103515245 + 12345; return (float)(wild >> 16 & 0x7FFF) / 32768; }
static uint32_t plane(const Plane *one) {
    uint32_t first = square(one->left, one->low, one->right, one->high, one->z, one->color);
    static const uint8_t order[6] = { 0, 1, 2, 2, 1, 3 };
    Corner *more, *to; uint32_t next;
    more = f3Stream(space, 6, sizeof *more, &next); to = more - 6;
    for (int index = 0; index < 6; index++) to[index].z = one->z + (order[index] & 1 ? one->across : -one->across) + (order[index] >> 1 ? one->up : -one->up);
    return first;
}
static float depthOf(const Plane *one, float x, float y) { // or 9, if it is not there
    if (x < one->left || x > one->right || y < one->low || y > one->high) return 9;
    float across = (x - one->left) / (one->right - one->left), up = (y - one->low) / (one->high - one->low);
    if (one->kind == 2 && across * 4 - (float)(int)(across * 4) < 0.5f) return 9;
    return one->z + (across * 2 - 1) * one->across + (up * 2 - 1) * one->up;
}
static void sorting(F3Program program, F3Texture into, F3Texture depths, int layers, int count, const char *name) {
    F3StateDescription description = describe(program);
    description.depthTest = F3LessEqual; description.writesDepth = 1;
    F3State solid = f3MakeState(space, &description);
    description.writesDepth = 0; description.blends = 1; description.color.source = F3SourceAlpha; description.color.aim = F3OtherSourceAlpha; description.alpha.source = F3Zero; description.alpha.aim = F3One;
    F3State over = f3MakeState(space, &description);
    description.color.aim = F3One;
    F3State added = f3MakeState(space, &description);
    for (int index = 0; index < count; index++) {
        Plane *one = &planes[index];
        one->left = chance() * 1.6f - 1; one->low = chance() * 1.6f - 1; one->right = one->left + 0.2f + chance(); one->high = one->low + 0.2f + chance();
        one->across = (chance() - 0.5f) * 0.3f; one->up = (chance() - 0.5f) * 0.3f; one->z = (chance() - 0.5f) * 1.2f;
        one->kind = index % 10 == 9 ? 3 : (int)(chance() * 3);
        one->color = ((uint32_t)(chance() * 255) << 24 | (uint32_t)(chance() * 255) << 16 | (uint32_t)(chance() * 255) << 8) | (one->kind == 3 ? 255 : one->kind == 2 ? 70 : 80 + (uint32_t)(chance() * 100));
        if (index % 7 == 3) { Plane before = planes[index - 1]; before.kind = one->kind; before.color = one->color; *one = before; }       // as deep as the one before
    }
    f3Target(space, &(F3Target){ .color = into, .depthTexture = depths, .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0.2f, 0.3f, 0.4f, 1 }, .depth = 1 });
    for (int index = 0; index < count; index++) if (planes[index].kind == 3) f3Draw(space, &(F3Draw){ .state = solid, .streams = { F3StreamBuffer }, .first = plane(&planes[index]), .count = 6, .blocks = { &usual } });
    f3Sort(space, layers);
    for (int index = 0; index < count; index++) if (planes[index].kind != 3) f3Draw(space, &(F3Draw){ .state = planes[index].kind == 1 ? added : over, .streams = { F3StreamBuffer }, .first = plane(&planes[index]), .count = 6, .blocks = { &usual } });
    f3ForgetState(space, over); f3ForgetState(space, over); f3ForgetState(space, added); f3ForgetState(space, solid);      // they are still to be drawn with
    static uint32_t taken[SIDE * SIDE];
    if (into) { f3Sort(space, 0); if (!f3TakeTexels(space, into, 0, 0, taken)) printf("DIFF %s cannot be had\n", name); f3Target(space, &(F3Target){ .clears = 0 }); }
    finish();
    int wrong = 0, compared = 0, most = 0;
    for (int row = 0; row < SIDE; row += 3) for (int column = 0; column < SIDE; column += 3) {
        float x = ((float)column + 0.5f) / (SIDE / 2) - 1, y = ((float)row + 0.5f) / (SIDE / 2) - 1, color[3] = { 51, 76.5f, 102 }, solidDepth = 1, last = 8;
        int isClose = 0, there = 0;
        for (int index = 0; index < count; index++) { // too near to an edge or to another plane to say
            const Plane *one = &planes[index];
            float edges[4] = { x - one->left, x - one->right, y - one->low, y - one->high }, along = (x - one->left) / (one->right - one->left) * 8;
            for (int edge = 0; edge < 4; edge++) if (edges[edge] < 0.002f && edges[edge] > -0.002f) isClose = 1;
            if (one->kind == 2 && along > 0 && along < 8 && (along - (float)(int)along < 0.05f || along - (float)(int)along > 0.95f)) isClose = 1;
            float own = depthOf(one, x, y);
            if (one->kind == 3 && own < solidDepth) { solidDepth = own; for (int part = 0; part < 3; part++) color[part] = (float)(one->color >> (24 - part * 8) & 255); }
            for (int other = 0; other < index; other++) { float gap = depthOf(&planes[other], x, y) - own; if (own < 9 && gap < 0.0001f && gap > -0.0001f && gap != 0) isClose = 1; }
        }
        if (isClose) continue;
        for (;;) { // the farthest of those that are left, all that are as deep in their order
            float farthest = -9;
            for (int index = 0; index < count; index++) { float own = depthOf(&planes[index], x, y); if (planes[index].kind != 3 && own < last && own <= solidDepth && own > farthest) farthest = own; }
            if (farthest == -9) break;
            for (int index = 0; index < count; index++) if (planes[index].kind != 3 && (there < layers ? depthOf(&planes[index], x, y) == farthest : depthOf(&planes[index], x, y) <= farthest)) {
                float alpha = (float)(planes[index].color & 255) / 255;
                for (int part = 0; part < 3; part++) { color[part] = (float)(planes[index].color >> (24 - part * 8) & 255) * alpha + color[part] * (planes[index].kind == 1 ? 1 : 1 - alpha); if (color[part] > 255) color[part] = 255; }
            }
            if (there++ == layers) break;
            last = farthest;
        }
        if (there > most) most = there;
        const uint8_t *four = into ? (const uint8_t *)&taken[row * SIDE + column] - 1 : (const uint8_t *)shown->memory + (size_t)(SIDE - 1 - row) * shown->bytesPerRow + (size_t)column * 4;
        compared++;
        for (int part = 0; part < 3; part++) if (four[part + 1] - color[part] > 6 || color[part] - four[part + 1] > 6) { if (!wrong++) printf("DIFF %s at %d, %d: %d %d %d, not %g %g %g, of %d\n", name, column, row, four[1], four[2], four[3], color[0], color[1], color[2], there); break; }
    }
    if (wrong) printf("DIFF %s: %d of %d are wrong\n", name, wrong, compared);
    if (compared < 1000 || most < (layers < 6 ? layers : 6)) printf("DIFF %s says nothing: %d compared, %d behind each other\n", name, compared, most);
}

int main(void) {
    space = f3Open(SIDE, SIDE, 1, F3Stencil);
    if (!space) { printf("there is no GPU here\nfacet3d done\n"); return 0; }
    char problem[300] = "";
    isSo("no picture yet", f3Show(space, 0) == NULL, 1);
    finish();
    seen("an empty picture", 100, 100, 0, 0, 0);

    // Wrong programs say why.
    isSo("a wrong one", f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = "#version 300 es\nprecision highp float; out vec4 o; void main() { o = nothing; }", .blocks = { "Frame" } }, problem, sizeof problem), 0);
    isSo("and why", strncmp(problem, "Pixels: ", 8), 0);
    isSo("a block nobody named", f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = plain }, problem, sizeof problem), 0);
    isSo("and why", strstr(problem, "Frame") != NULL, 1);
    F3Program program = programOf(plain), looking = programOf(textured);

    // Depths, whatever the order; and draws that follow each other become one.
    F3StateDescription description = describe(program);
    F3State flat = f3MakeState(space, &description);
    description.depthTest = F3Less; description.writesDepth = 1;
    F3State deep = f3MakeState(space, &description);
    isSo("a state without a stream", f3MakeState(space, &(F3StateDescription){ .program = program, .attributes = { { 0, 0, 3, 0, 0, F3Float, 0 } }, .attributeCount = 1 }), 0);
    F3Report before = f3Report(space);
    f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0, 0, 1, 1 }, .depth = 1 });
    drawSquare(deep, -1, -1, 0, 1, 0.2f, 0xFF0000FF, &usual, 0);
    drawSquare(deep, -1, -1, 1, 0, 0.5f, 0x00FF00FF, &usual, 0);
    drawSquare(deep, -0.2f, -0.2f, 0.2f, 0.2f, -0.5f, 0xFFFFFFFF, &usual, 0);
    finish();
    seen("the left", 30, 30, 255, 0, 0); seen("in front of the lower", 30, 170, 255, 0, 0); seen("the lower", 170, 170, 0, 255, 0); seen("the middle", 100, 100, 255, 255, 255); seen("nothing", 170, 30, 0, 0, 255);
    F3Report after = f3Report(space);
    isSo("draws", after.draws - before.draws, 3); isSo("of which merged", after.merged - before.merged, 2);

    // Blocks: another one is another draw, the same bytes at another place are not; and each draw keeps its own.
    Frame half = { { 0.5f, 0.5f, 0.5f, 1 }, { 0, 0, 0, 0 } }, moved = { { 1, 1, 0, 1 }, { 1, 0, 0, 0 } };
    before = f3Report(space);
    drawSquare(flat, -1, -1, 0, 1, 0, 0xFFFFFFFF, &half, 0);
    Frame same = half; half.tint[0] = 9;
    drawSquare(flat, -1, -0.1f, 0, 0.1f, 0, 0x808080FF, &same, 0);
    drawSquare(flat, -1, -1, 0, 1, 0, 0xFFFFFFFF, &moved, 0);
    finish();
    seen("half", 50, 50, 128, 128, 128); seen("half of a half", 50, 100, 64, 64, 64); seen("moved", 150, 50, 255, 255, 0);
    isSo("merged by what is in them", f3Report(space).merged - before.merged, 1);

    // A texture, given in parts; blending, and what is cut off.
    uint32_t texels[4] = { 0xFF0000FF, 0xFF00FF00, 0xFFFF0000, 0xFFFFFFFF };       // red, green, blue, white, as they lie in memory
    F3Texture picture = f3MakeTexture(space, &(F3TextureDescription){ .width = 2, .height = 2, .format = F3Bytes });
    f3PutTexels(space, picture, 0, 0, 0, 1, texels); f3PutTexels(space, picture, 0, 0, 1, 1, texels + 2);
    description = describe(looking);
    F3State pictured = f3MakeState(space, &description);
    description.looks[0].isSmooth = 1; description.looks[0].across = description.looks[0].down = F3Clamp;
    F3State smooth = f3MakeState(space, &description);
    description = describe(program); description.blends = 1; description.color.source = F3SourceAlpha; description.color.aim = F3OtherSourceAlpha; description.alpha.source = F3One;
    F3State blended = f3MakeState(space, &description);
    drawSquare(pictured, -1, -1, 1, 1, 0, 0xFFFFFFFF, &usual, picture);
    f3Draw(space, &(F3Draw){ .state = blended, .streams = { F3StreamBuffer }, .first = square(-1, -1, 1, 1, 0, 0x00000080), .count = 6, .blocks = { &usual }, .area = { 0, 0, 100, 100 } });
    finish();
    seen("red, half seen", 50, 150, 127, 0, 0); seen("green", 150, 150, 0, 255, 0); seen("blue", 50, 50, 0, 0, 255); seen("white", 150, 50, 255, 255, 255);
    drawSquare(smooth, -1, -1, 1, 1, 0, 0xFFFFFFFF, &usual, picture);
    finish();
    seen("between all four", 100, 100, 127, 127, 127);

    // Into a texture and out of it again, also to the processor; both within one picture.
    F3Texture small = f3MakeTexture(space, &(F3TextureDescription){ .width = 64, .height = 32, .format = F3Bytes }), depths = f3MakeTexture(space, &(F3TextureDescription){ .width = 64, .height = 32, .format = F3Depth });
    f3Target(space, &(F3Target){ .color = small, .depthTexture = depths, .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0, 1, 1, 1 }, .depth = 0.5f });
    drawSquare(deep, -1, -1, 0, 0, -0.5f, 0xFF8000FF, &usual, 0);
    drawSquare(deep, 0, 0, 1, 1, 0.5f, 0xFF8000FF, &usual, 0);
    static uint32_t taken[64 * 32]; static float deepness[64 * 32];
    isSo("it can be had", f3TakeTexels(space, small, 0, 0, taken), 1); isSo("depths too", f3TakeTexels(space, depths, 0, 0, deepness), 1);
    isSo("low and left", taken[64 * 5 + 5], 0xFF0080FF); isSo("behind the depth", taken[64 * 25 + 50], 0xFFFFFF00); isSo("its depth", (long)(deepness[64 * 5 + 5] * 1000 + 0.5f), 250); isSo("and beside it", (long)(deepness[64 * 25 + 50] * 1000 + 0.5f), 500);
    f3Target(space, &(F3Target){ .clears = F3ClearColor, .clearColor = { 1, 1, 1, 1 } });
    drawSquare(pictured, -0.5f, -0.5f, 0.5f, 0.5f, 0, 0xFFFFFFFF, &usual, small);
    finish();
    seen("the picture in the picture", 60, 140, 255, 128, 0); seen("its other corner", 140, 60, 0, 255, 255); seen("around it", 20, 20, 255, 255, 255);

    // A volume that darkens what is in it, by the stencil: count its sides in front of what is there.
    description = describe(program); description.depthTest = F3Less; description.leavesColors = 15; description.hasStencil = 1;
    description.front = description.back = (F3StencilSide){ F3Always, 0, 255, 255, F3Keep, F3Keep, F3Invert };
    F3State volume = f3MakeState(space, &description);
    description.depthTest = F3NoTest; description.leavesColors = 0; description.front = description.back = (F3StencilSide){ F3NotEqual, 0, 255, 0, F3Keep, F3Keep, F3Keep };
    F3State shade = f3MakeState(space, &description);
    drawSquare(deep, -1, -1, 1, 1, 0, 0xFFFFFFFF, &usual, 0);
    drawSquare(volume, -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0xFFFFFFFF, &usual, 0);
    drawSquare(volume, -0.5f, 0, 0.5f, 0.5f, 0.5f, 0xFFFFFFFF, &usual, 0);
    drawSquare(volume, 0, -0.5f, 0.5f, 0.5f, -0.2f, 0xFFFFFFFF, &usual, 0);
    drawSquare(shade, -1, -1, 1, 1, 0, 0x404040FF, &usual, 0);
    finish();
    seen("in the shadow", 70, 100, 64, 64, 64); seen("in and out again", 130, 100, 255, 255, 255); seen("beside it", 20, 100, 255, 255, 255);

    // Buffers with indices of both kinds, a strip that breaks, copies; a buffer that is changed between two draws.
    static const float line[] = { -1, -1, 0, -0.5f, -1, 0, -1, 1, 0, -0.5f, 1, 0, 0.5f, -1, 0, 1, -1, 0, 0.5f, 1, 0, 1, 1, 0 };
    static const uint16_t narrow[] = { 0, 1, 2, 3, 0xFFFF, 4, 5, 6, 7 }; static const uint32_t wide[] = { 9, 0, 1, 2, 2, 1, 3 };
    static const float copies[] = { 0, 0, 0, 1, 1, 0, 0, 1, 0.5f, 0, 0, 0, 0, 1, 1, 1 };        // how far, and a color
    static const char copied[] = "#version 300 es\nlayout(location = 0) in vec3 place; layout(location = 3) in vec4 far; layout(location = 4) in vec4 color; out vec4 c; void main() { c = color; gl_Position = vec4(place + far.xyz, 1.0); }", colored[] = "#version 300 es\nprecision highp float; in vec4 c; out vec4 o; void main() { o = c; }";
    F3Buffer places = f3MakeBuffer(space, line, sizeof line), breaking = f3MakeBuffer(space, narrow, sizeof narrow), all = f3MakeBuffer(space, wide, sizeof wide), each = f3MakeBuffer(space, copies, sizeof copies);
    F3Program many = f3MakeProgram(space, &(F3ProgramDescription){ .corners = copied, .pixels = colored }, problem, sizeof problem);
    if (!many) printf("DIFF copies: %s\n", problem);
    F3StateDescription strips = { .program = many, .mode = F3Strip, .attributes = { { 0, 0, 3, 0, 0, F3Float, 0 }, { 1, 3, 4, 0, 0, F3Float, 0 }, { 1, 4, 4, 0, 0, F3Float, 16 } }, .attributeCount = 3, .streams = { { 12, 0 }, { 32, 1 } } };
    F3State strip = f3MakeState(space, &strips);
    strips.mode = F3Triangles;
    F3State triangles = f3MakeState(space, &strips);
    f3Draw(space, &(F3Draw){ .state = strip, .streams = { places, each }, .indices = breaking, .count = 9 });
    f3Draw(space, &(F3Draw){ .state = triangles, .streams = { places, each }, .indices = all, .hasWideIndices = 1, .indexOffset = 4, .count = 6, .copies = 2 });
    finish();
    seen("a strip", 170, 100, 255, 0, 0); seen("where it breaks", 130, 100, 0, 0, 0); seen("the first copy", 20, 100, 255, 0, 0); seen("the second", 70, 100, 0, 255, 255);
    static float later[24]; memcpy(later, line, sizeof later); for (int index = 0; index < 24; index += 3) later[index] += 0.5f;
    f3Draw(space, &(F3Draw){ .state = triangles, .streams = { places, each }, .indices = all, .hasWideIndices = 1, .indexOffset = 4, .count = 6 });
    f3ChangeBuffer(space, places, later, sizeof later);
    f3Draw(space, &(F3Draw){ .state = triangles, .streams = { places, each }, .offsets = { 0, 32 - 32 }, .indices = all, .hasWideIndices = 1, .indexOffset = 4, .count = 3 });
    finish();
    seen("before it was changed", 20, 20, 255, 0, 0); seen("after it", 60, 150, 255, 0, 0); seen("not there", 90, 20, 0, 0, 0);

    f3Draw(space, &(F3Draw){ .state = flat, .streams = { places }, .count = 3 }); f3HandOver(space); f3Show(space, 1); isSo("a draw without its block is told of", f3Report(space).failed, 1);

    // What can be seen through.
    F3Program sorted = f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = holes, .blocks = { "Frame" }, .isSorted = 1 }, problem, sizeof problem);
    if (!sorted) printf("DIFF a program that sorts: %s\n", problem);
    isSo("one with too many textures", f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = holes, .blocks = { "Frame" }, .textures = { [F3_TEXTURES - 1] = "x" }, .isSorted = 1 }, problem, sizeof problem), 0);
    sorting(sorted, 0, 0, 24, PLANES, "planes that are sorted");
    sorting(sorted, 0, 0, 24, 20, "others");
    sorting(sorted, 0, 0, 3, PLANES, "with fewer layers than there are");
    F3Texture side = f3MakeTexture(space, &(F3TextureDescription){ .width = SIDE, .height = SIDE, .format = F3Bytes }), deepSide = f3MakeTexture(space, &(F3TextureDescription){ .width = SIDE, .height = SIDE, .format = F3Depth });
    sorting(sorted, side, deepSide, 24, 40, "in a texture");
    description = describe(sorted); description.blends = 1; description.color.source = F3SourceAlpha; description.color.aim = F3OtherSourceAlpha; description.depthTest = F3LessEqual;
    F3State thin = f3MakeState(space, &description);
    f3Sort(space, 6);
    drawSquare(thin, -1, -1, 0, 1, -1, 0xFF000080, &usual, 0);          // at the very front, alone and before another; and at the very back
    drawSquare(thin, -0.5f, -1, 0.5f, 1, 0, 0x00FF0080, &usual, 0);
    drawSquare(thin, 0.6f, -1, 1, 1, 1, 0x0000FF80, &usual, 0);
    finish();
    seen("the very front", 25, 100, 128, 0, 0); seen("before another", 75, 100, 128, 64, 0); seen("the other", 125, 100, 0, 128, 0); seen("the very back", 180, 100, 0, 0, 128);
    before = f3Report(space);
    f3Sort(space, 4); drawSquare(flat, -1, -1, 1, 1, 0, 0xFFFFFFFF, &usual, 0); f3HandOver(space); shown = f3Show(space, 1);
    isSo("one that cannot be sorted", f3Report(space).failed - before.failed, 1); seen("is not drawn", 100, 100, 0, 0, 0);

    // Indices from the stream; those that follow each other are one draw.
    before = f3Report(space);
    for (int turn = 0; turn < 3; turn++) {
        uint32_t corner = square(-1 + (float)turn * 0.6f, -1, -0.6f + (float)turn * 0.6f, 1, 0, 0x00FFFFFF);
        (void)corner;
    }
    static const uint16_t some[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 };
    F3Buffer rest = f3MakeBuffer(space, some, sizeof some);
    for (int turn = 0; turn < 3; turn++) f3Draw(space, &(F3Draw){ .state = flat, .streams = { F3StreamBuffer }, .indices = rest, .indexOffset = (uint32_t)turn * 12, .count = 6, .blocks = { &usual } });
    finish();
    isSo("draws with indices that are merged", f3Report(space).merged - before.merged, 2); seen("the first of them", 20, 100, 0, 255, 255); seen("between", 50, 100, 0, 0, 0); seen("the last", 140, 100, 0, 255, 255);

    // One with nothing in it after one with something, larger than a few tiles: the Raspberry Pi 5's GPU once hung there.
    isSo("a larger size", f3Resize(space, 640, 480, 1), 1);
    for (int turn = 0; turn < 12; turn++) {
        uint32_t failed = f3Report(space).failed;
        f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0, (float)turn / 255, 0, 1 }, .depth = 1 });
        for (int index = 0; index < 50 && turn % 3 == 0; index++) drawSquare(deep, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f - (float)index / 200, 0xFF0000FF, &usual, 0);
        f3HandOver(space); shown = f3Show(space, 1);
        isSo("a picture with nothing in it", f3Report(space).failed - failed, 0);
        seen("in it", 320, 240, turn % 3 ? 0 : 255, turn % 3 ? turn : 0, 0); seen("at its edge", 5, 5, 0, turn, 0);
    }
    isSo("the size from before", f3Resize(space, SIDE, SIDE, 1), 1);

    // Many pictures, one after another, each its own; a new size; things given back; and two of them.
    for (int turn = 0; turn < 40; turn++) { f3Target(space, &(F3Target){ .clears = F3ClearColor, .clearColor = { (float)turn / 255, 0, 0, 1 } }); f3HandOver(space); }
    shown = f3Show(space, 1); seen("the last of many", 100, 100, 39, 0, 0);
    isSo("another size", f3Resize(space, 60, 30, 2), 1); isSo("one that is too large", f3Resize(space, 9000, 10, 1), 0);
    drawSquare(flat, 0, 0, 1, 1, 0, 0x00FF00FF, &usual, 0);
    finish(); isSo("as large as that", shown->width * 100 + shown->scale, 6002); seen("drawn there", 100, 10, 0, 255, 0); seen("and not", 20, 50, 0, 0, 0);
    // Into surfaces of somebody else, larger than the picture, whose edges stay: 60 x 30 points in 100 x 50, at 2 pixels to a point. The oldest comes first;
    // where none is free the oldest that is finished is drawn over, and where none is there at all the picture is one for f3Show.
    Surface lent[3], got, back[F3_GIVEN];
    static int told;
    f3Tell(space, countOne, &told);
    for (int index = 0; index < 3; index++) { lent[index] = createSurfaceAt(100, 50, 4, 2); memset(lent[index].memory, 0xFF, (size_t)lent[index].bytesPerRow * 100); }
    isSo("nothing to take", f3Take(space, &got), 0);
    isSo("given", f3Give(space, &lent[0]) + f3Give(space, &lent[1]), 2);
    for (int turn = 1; turn < 4; turn++) { f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .depth = 1, .clearColor = { (float)turn / 255 * 40, 0, 0, 1 } }); drawSquare(flat, 0, 0, 1, 1, 0, 0x00FF00FF, &usual, 0); f3HandOver(space); }
    f3Show(space, 1); x51Sleep(50); isSo("told of each", told, 3);
    for (int turn = 2; turn < 4; turn++) {
        isSo("one that was given", f3Take(space, &got), 1); shown = &got;
        seen("the older first", 45, 75, turn * 40, 0, 0); seen("its first corner", 40, 20, turn * 40, 0, 0); seen("its last corner", 159, 79, turn * 40, 0, 0); seen("what is drawn in it", 120, 30, 0, 255, 0);
        seen("left of it", 39, 50, 255, 255, 255); seen("right of it", 160, 50, 255, 255, 255); seen("above it", 100, 19, 255, 255, 255); seen("under it", 100, 80, 255, 255, 255);
    }
    isSo("no more", f3Take(space, &got), 0);
    f3Target(space, &(F3Target){ .clears = F3ClearColor, .clearColor = { 0, 0, 1, 1 } }); finish(); seen("nobody's", 60, 30, 0, 0, 255);
    isSo("given again", f3Give(space, &lent[2]) + f3Give(space, &lent[1]), 2); f3HandOver(space); f3Show(space, 1); x51Sleep(50);
    isSo("all back", f3TakeBack(space, back), 2); isSo("none is left", f3Take(space, &got), 0);
    isSo("and none to show", f3Show(space, 0) == NULL, 1);
    f3Tell(space, NULL, NULL); f3Target(space, &(F3Target){ .clears = F3ClearColor, .clearColor = { 0, 1, 1, 1 } }); finish(); seen("its own again", 60, 30, 0, 255, 255); isSo("nobody is told", told, 5);
    for (int index = 0; index < 3; index++) releaseSurface(&lent[index]);
    f3ForgetTexture(space, small); f3ForgetTexture(space, small); f3ForgetState(space, deep); f3ForgetProgram(space, looking); f3ForgetBuffer(space, all);
    Facet3D *first = space, *other = f3Open(16, 16, 1, F3Smooth | F3Kept);
    isSo("a second one", other != NULL, 1);
    for (int turn = 0; other && turn < 50; turn++) { F3Texture made = f3MakeTexture(other, &(F3TextureDescription){ .width = 64, .height = 64, .format = F3Bytes }); f3ForgetTexture(other, made); f3HandOver(other); }
    space = other; f3Target(space, &(F3Target){ .clears = F3ClearColor, .clearColor = { 1, 0, 1, 1 } }); finish(); seen("the second one's", 8, 8, 255, 0, 255);
    finish(); seen("which is kept", 8, 8, 255, 0, 255);
    space = first; finish(); seen("the first one's", 100, 10, 0, 0, 0);
    f3Close(other); drawSquare(flat, -1, -1, 1, 1, 0, 0xFFFF00FF, &usual, 0); finish(); seen("without the second", 60, 30, 255, 255, 0);
    f3Close(space);
    printf("facet3d done\n");
    return 0;
}
