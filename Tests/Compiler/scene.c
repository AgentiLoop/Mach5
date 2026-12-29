// How long one picture like a Dreamcast's takes: 3000 strips of eight triangles from 60 textures in 200 kinds of state, 640 x 480 or another size,
// by Facet3D or, with -gl, by OpenGL ES: scene [-gl] [WIDTH HEIGHT [LAYERS]]. LAYERS: so many of the last 600 strips are sorted at each pixel (f3Sort). The last word is a checksum of the picture's colors, which both have to share nearly.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Facet3D.h"
#include "Space.h"
#include <GLES3/gl3.h>

#define STRIPS 3000
#define TRIANGLES 8
#define TEXTURES 60
#define PICTURES 180
typedef struct { float x, y, z, w; uint32_t color; float u, v; } Corner;       // as such machines have them: on the screen already
static const char corners[] = "#version 300 es\nlayout(location = 0) in vec4 place; layout(location = 1) in vec4 color; layout(location = 2) in vec2 at; layout(std140) uniform Frame { vec4 fog; }; out vec4 c; out vec2 uv; void main() { c = color; uv = at; gl_Position = vec4(place.xyz * place.w, place.w); }";
static const char pixels[] = "#version 300 es\nprecision highp float; uniform sampler2D picture; layout(std140) uniform Frame { vec4 fog; }; in vec4 c; in vec2 uv; out vec4 o; void main() { o = texture(picture, uv) * c; o.rgb = mix(o.rgb, fog.rgb, fog.a * gl_FragCoord.z); }";
static const float fog[4] = { 0.5f, 0.6f, 0.7f, 0.3f };
static uint32_t texels[TEXTURES][64 * 64];
static uint64_t now(void) { struct X51Clock clock; x51ReadUptime(&clock); return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }
static uint32_t random_ = 7;
static uint32_t next(void) { random_ ^= random_ << 13; random_ ^= random_ >> 17; random_ ^= random_ << 5; return random_; }

typedef struct { int texture, blends, clamps; float x, y, z, size; } Strip;
static Strip strips[STRIPS];
static void prepare(void) {
    for (int one = 0; one < TEXTURES; one++) for (int texel = 0; texel < 4096; texel++) texels[one][texel] = 0xFF000000 | ((uint32_t)((texel ^ texel >> 6) & 63) * 0x030201u + (uint32_t)one * 0x010203u);
    for (int index = 0; index < STRIPS; index++) { // neighbours are mostly of one thing, as games have them
        Strip *strip = &strips[index];
        if (index % 15 == 0) *strip = (Strip){ .texture = (int)(next() % TEXTURES), .blends = index > STRIPS * 4 / 5, .clamps = (int)(next() & 1) }; else *strip = strips[index - 1];
        strip->x = (float)(next() % 2000) / 1000 - 1; strip->y = (float)(next() % 2000) / 1000 - 1; strip->z = (float)(next() % 1800) / 1000 - 0.9f; strip->size = (float)(next() % 100) / 1500 + 0.01f;
    }
}
static void makeCorners(Corner *to, const Strip *strip, int turn) {
    float shift = (float)(turn % 60) / 600, w = 1 + (strip->z + 1) * 4;
    for (int index = 0; index < TRIANGLES; index++) for (int corner = 0; corner < 3; corner++) {
        int own = index + (corner == 0 ? 0 : (corner == 1) == !(index & 1) ? 1 : 2);
        *to++ = (Corner){ strip->x + shift + (float)(own / 2) * strip->size, strip->y + (float)(own & 1) * strip->size, strip->z, w, strip->blends ? 0x80FFFFFF : 0xFFFFFFFF, (float)(own / 2) * 0.5f, (float)(own & 1) };
    }
}
static void tell(const char *name, uint64_t said, uint64_t all, const Surface *shown) {
    uint64_t sums[3] = { 0, 0, 0 };
    const uint8_t *pixel = shown->memory;
    uint32_t count = (uint32_t)(shown->width * shown->height);
    for (uint32_t index = 0; index < count; index++, pixel += 4) for (int part = 0; part < 3; part++) sums[part] += pixel[part + 1];
    printf("%s %dx%d: %u.%02u ms a picture, of which the thread that says it %u.%02u ms; mean color %u %u %u (of 25500)\n", name, shown->width, shown->height, (unsigned)(all / PICTURES / 1000), (unsigned)(all / PICTURES % 1000 / 10), (unsigned)(said / PICTURES / 1000), (unsigned)(said / PICTURES % 1000 / 10),
           (unsigned)(sums[0] * 100 / count), (unsigned)(sums[1] * 100 / count), (unsigned)(sums[2] * 100 / count));
}

static int byFacet3D(int width, int height, int layers) {
    char problem[300];
    Facet3D *space = f3Open(width, height, 1, 0);
    if (!space) { printf("no GPU\n"); return 1; }
    F3Program program = f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = pixels, .blocks = { "Frame" }, .textures = { "picture" }, .isSorted = layers > 0 }, problem, sizeof problem);
    if (!program) { printf("%s\n", problem); return 1; }
    F3State states[2][2];
    F3Texture textures[TEXTURES];
    for (int blends = 0; blends < 2; blends++) for (int clamps = 0; clamps < 2; clamps++) states[blends][clamps] = f3MakeState(space, &(F3StateDescription){ .program = program, .attributes = { { 0, 0, 4, 0, 0, F3Float, 0 }, { 0, 1, 4, 1, 0, F3UnsignedByte, 16 }, { 0, 2, 2, 0, 0, F3Float, 20 } }, .attributeCount = 3,
        .streams = { { sizeof(Corner), 0 } }, .looks = { { .isSmooth = 1, .across = clamps ? F3Clamp : F3Repeat, .down = clamps ? F3Clamp : F3Repeat } }, .depthTest = F3LessEqual, .writesDepth = !blends, .blends = blends, .color = { F3SourceAlpha, F3OtherSourceAlpha, F3Add }, .alpha = { F3One, F3OtherSourceAlpha, F3Add } });
    for (int one = 0; one < TEXTURES; one++) { textures[one] = f3MakeTexture(space, &(F3TextureDescription){ .width = 64, .height = 64, .format = F3Bytes }); f3PutTexels(space, textures[one], 0, 0, 0, 64, texels[one]); }
    f3HandOver(space); f3Show(space, 1);
    uint64_t start = 0, said = 0;
    for (int turn = -20; turn < PICTURES; turn++) {
        if (turn == 0) { f3Show(space, 1); start = now(); said = 0; }
        uint64_t before = now();
        f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0.2f, 0.3f, 0.4f, 1 }, .depth = 1 });
        for (int index = 0; index < STRIPS; index++) {
            const Strip *strip = &strips[index];
            uint32_t first;
            if (layers && strip->blends && !strips[index - 1].blends) f3Sort(space, layers);
            Corner *to = f3Stream(space, TRIANGLES * 3, sizeof *to, &first);
            if (!to) return 1;
            makeCorners(to, strip, turn + 20);
            f3Draw(space, &(F3Draw){ .state = states[strip->blends][strip->clamps], .streams = { F3StreamBuffer }, .first = first, .count = TRIANGLES * 3, .textures = { textures[strip->texture] }, .blocks = { fog } });
        }
        said += now() - before;
        f3HandOver(space);
    }
    const Surface *shown = f3Show(space, 1);
    uint64_t all = now() - start;
    F3Report report = f3Report(space);
    tell("Facet3D", said, all, shown);
    printf("  %u draws, %u of them merged, %u failed; the drawing thread was busy %u.%02u ms a picture\n", (unsigned)report.draws, (unsigned)report.merged, (unsigned)report.failed, (unsigned)(report.drawingMicroseconds / report.pictures / 1000), (unsigned)(report.drawingMicroseconds / report.pictures % 1000 / 10));
    f3Close(space);
    return 0;
}

static GLuint shaderOf(GLenum kind, const char *text) { GLuint made = glCreateShader(kind); glShaderSource(made, 1, &text, NULL); glCompileShader(made); return made; }
static int byOpenGL(int width, int height) { // as such a program is usually written: one buffer a picture, and what changes is said before each draw
    Space *space = createSpace(width, height, 1, SpaceDepth);
    if (!space) { printf("no space\n"); return 1; }
    GLuint program = glCreateProgram(), textures[TEXTURES], buffers[2], array;
    glAttachShader(program, shaderOf(GL_VERTEX_SHADER, corners)); glAttachShader(program, shaderOf(GL_FRAGMENT_SHADER, pixels)); glLinkProgram(program); glUseProgram(program);
    glGenTextures(TEXTURES, textures);
    for (int one = 0; one < TEXTURES; one++) { glBindTexture(GL_TEXTURE_2D, textures[one]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels[one]); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); }
    glGenVertexArrays(1, &array); glBindVertexArray(array); glGenBuffers(2, buffers);
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[1]); glBufferData(GL_UNIFORM_BUFFER, sizeof fog, fog, GL_STATIC_DRAW); glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[1]); glUniformBlockBinding(program, glGetUniformBlockIndex(program, "Frame"), 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, 0, sizeof(Corner), 0); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, 1, sizeof(Corner), (void *)16); glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, 0, sizeof(Corner), (void *)20);
    glViewport(0, 0, width, height); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glClearColor(0.2f, 0.3f, 0.4f, 1); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    static Corner all_[STRIPS * TRIANGLES * 3];
    uint64_t start = 0, said = 0;
    const Surface *shown = NULL;
    for (int turn = -20; turn < PICTURES; turn++) {
        if (turn == 0) { start = now(); said = 0; }
        uint64_t before = now();
        for (int index = 0; index < STRIPS; index++) makeCorners(all_ + index * TRIANGLES * 3, &strips[index], turn + 20);
        glBufferData(GL_ARRAY_BUFFER, sizeof all_, all_, GL_STREAM_DRAW);
        glDepthMask(1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (int index = 0; index < STRIPS; index++) {
            const Strip *strip = &strips[index];
            if (strip->blends) glEnable(GL_BLEND); else glDisable(GL_BLEND);
            glDepthMask(!strip->blends);
            glBindTexture(GL_TEXTURE_2D, textures[strip->texture]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, strip->clamps ? GL_CLAMP_TO_EDGE : GL_REPEAT); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, strip->clamps ? GL_CLAMP_TO_EDGE : GL_REPEAT);
            glDrawArrays(GL_TRIANGLES, index * TRIANGLES * 3, TRIANGLES * 3);
        }
        said += now() - before;
        shown = showSpace(space);
    }
    tell("OpenGL ES", said, now() - start, shown);
    releaseSpace(space);
    return 0;
}

int main(int count, char **arguments) {
    int isGl = count > 1 && strcmp(arguments[1], "-gl") == 0, at = 1 + isGl;
    int width = count > at + 1 ? atoi(arguments[at]) : 640, height = count > at + 1 ? atoi(arguments[at + 1]) : 480;
    prepare();
    return isGl ? byOpenGL(width, height) : byFacet3D(width, height, count > at + 2 ? atoi(arguments[at + 2]) : 0);
}
