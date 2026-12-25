// What the processor draws and calculates in space, with all the threads it has: a sum of what came out, which has
// to be the same however many there are, and how long it took.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef __APPLE__
#include <sys/time.h>
#else
#include "X51.h"
#endif
#include "Space.h"
#include <GLES3/gl31.h>

#define WIDTH 640
#define HEIGHT 400
static uint8_t pixels[WIDTH * HEIGHT * 4];
static uint32_t seed = 1;
static float some(void) { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.0f; }
#ifdef __APPLE__
static double now(void) { struct timeval moment; gettimeofday(&moment, NULL); return moment.tv_sec * 1000.0 + moment.tv_usec / 1000.0; }
#else
static double now(void) { return x51Milliseconds(); }
#endif

static GLuint made(const char *const *texts, const GLenum *kinds, int count) {
    GLuint program = glCreateProgram();
    for (int index = 0; index < count; index++) {
        GLuint shader = glCreateShader(kinds[index]);
        glShaderSource(shader, 1, &texts[index], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint isRight = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &isRight);
    if (!isRight) { char log[400] = ""; glGetProgramInfoLog(program, sizeof log, NULL, log); printf("DIFF: %s\n", log); }
    glUseProgram(program);
    return program;
}
static uint32_t sumOf(const void *memory, size_t count) { const uint8_t *bytes = memory; uint32_t sum = 2166136261u; for (size_t index = 0; index < count; index++) sum = (sum ^ bytes[index]) * 16777619u; return sum; }

static void draw(void) {
    static const char *const texts[2] = {
        "#version 300 es\nlayout(location=0) in vec3 at; layout(location=1) in vec3 color; out vec3 between; uniform float turn; void main() { float c = cos(turn + float(gl_InstanceID)), s = sin(turn + float(gl_InstanceID)); gl_Position = vec4(mat2(c, s, -s, c) * at.xy, at.z, 1.0); between = color; }",
        "#version 300 es\nprecision highp float; in vec3 between; out vec4 color; void main() { vec3 light = between; for (int i = 0; i < 8; i++) light = fract(light * 1.7 + sin(light.yzx * 3.0) * 0.1); color = vec4(light, 0.75); }" };
    made(texts, (GLenum[]){ GL_VERTEX_SHADER, GL_FRAGMENT_SHADER }, 2);
    static float corners[3000][6];
    for (int index = 0; index < 3000; index++) {
        static float x, y;
        if (index % 3 == 0) { x = some() * 2 - 1; y = some() * 2 - 1; }
        float size = index < 30 ? 2 : 0.1f;
        corners[index][0] = x + (some() - 0.5f) * size; corners[index][1] = y + (some() - 0.5f) * size; corners[index][2] = some() * 2 - 1;
        for (int part = 3; part < 6; part++) corners[index][part] = some();
    }
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    for (int index = 0; index < 2; index++) { glVertexAttribPointer((GLuint)index, 3, GL_FLOAT, 0, 24, (void *)(uintptr_t)(index * 12)); glEnableVertexAttribArray((GLuint)index); }
    glViewport(0, 0, WIDTH, HEIGHT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    double start = now();
    for (int time = 0; time < 5; time++) { glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glDrawArraysInstanced(GL_TRIANGLES, 0, 3000, 4); }
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    fprintf(stderr, "drawing: %d ms\n", (int)(now() - start));
    printf("drawing: %08x, error %x\n", (unsigned)sumOf(pixels, sizeof pixels), (unsigned)glGetError());
}

#define GROUPS 32
static void calculate(void) {
    static const char *const text[1] = {
        "#version 310 es\nlayout(local_size_x = 16, local_size_y = 16) in;\n"
        "layout(std430, binding = 0) buffer Out { uint all, most; uint counts[16]; uint sums[]; };\n"
        "shared uint row[16]; shared uint together;\n"
        "void main() {\n"
        "    uint own = gl_LocalInvocationIndex + gl_WorkGroupID.x * 256u + gl_WorkGroupID.y * 8192u, x = own;\n"
        "    for (int i = 0; i < 40; i++) x = x * 1664525u + 1013904223u;\n"
        "    if (gl_LocalInvocationID.y == 0u) row[gl_LocalInvocationID.x] = x;\n"
        "    atomicAdd(together, x & 255u);\n"
        "    barrier();\n"
        "    atomicAdd(all, 1u); atomicMax(most, x); atomicAdd(counts[x >> 28], 1u);\n"
        "    sums[own] = row[(gl_LocalInvocationID.x + 1u) & 15u] ^ together ^ x;\n"
        "}\n" };
    made(text, (GLenum[]){ GL_COMPUTE_SHADER }, 1);
    size_t bytes = (18 + GROUPS * GROUPS * 256) * 4;
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    void *empty = calloc(1, bytes);
    glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)bytes, empty, GL_DYNAMIC_COPY);
    free(empty);
    double start = now();
    glDispatchCompute(GROUPS, GROUPS, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const uint32_t *result = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
    fprintf(stderr, "calculating: %d ms\n", (int)(now() - start));
    if (!result) { printf("DIFF: no result, error %x\n", (unsigned)glGetError()); return; }
    if (result[0] != GROUPS * GROUPS * 256) printf("DIFF: %u were there\n", (unsigned)result[0]);
    printf("calculating: %08x, error %x\n", (unsigned)sumOf(result, bytes), (unsigned)glGetError());
}

int main(void) {
    Space *space = createSpace(WIDTH, HEIGHT, 1, SpaceDepth | SpaceSmooth);
    if (!space) { printf("DIFF: no space\n"); return 1; }
    draw();
    calculate();
    releaseSpace(space);
    return 0;
}
