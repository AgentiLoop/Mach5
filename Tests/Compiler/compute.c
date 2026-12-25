// Compute shaders as programs of X51 have them (GLES3/gl31.h). What is not as it should be is said with DIFF. Tests/angle.sh
// runs the same on this Mac with ANGLE, which has to say nothing either.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GLES3/gl31.h>
#ifdef USES_ANGLE
void openAngle(int width, int height, int isLatest);
#else
#include "Space.h"
#endif

#define SIDE 32

static void isSo(const char *name, long got, long wanted) { if (got != wanted) printf("DIFF %s is %ld (0x%lx), not %ld (0x%lx)\n", name, got, got, wanted, wanted); }
static void failed(const char *name, GLenum wanted) { GLenum own = glGetError(); if (own != wanted) printf("DIFF %s gives error 0x%x, not 0x%x\n", name, own, wanted); }

static GLuint shaderOf(GLenum kind, const char *start, const char *text, int isGood) {
    const char *parts[2] = { start, text };
    GLuint shader = glCreateShader(kind);
    GLint isRight = 0;
    glShaderSource(shader, 2, parts, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &isRight);
    if (isRight != isGood) { char problem[400] = "it was compiled"; if (isGood) glGetShaderInfoLog(shader, sizeof problem, NULL, problem); printf("DIFF %s: %s\n", problem, text); }
    return shader;
}
static GLuint linked(GLuint one, GLuint other) {
    GLuint program = glCreateProgram();
    GLint isRight = 0;
    glAttachShader(program, one);
    if (other) glAttachShader(program, other);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &isRight);
    if (!isRight) { char problem[400]; glGetProgramInfoLog(program, sizeof problem, NULL, problem); printf("DIFF %s\n", problem); }
    glUseProgram(program);
    return program;
}
#define LATEST "#version 310 es\nprecision highp float; precision highp int;\n"
static GLuint kernelOf(const char *text) { return linked(shaderOf(GL_COMPUTE_SHADER, LATEST, text, 1), 0); }

// A buffer of so many words at a binding, with those that are given; the others are 0.
static GLuint bufferAt(GLuint binding, int count, const void *words) {
    uint32_t *zeros = calloc((size_t)count, 4);
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, count * 4, words ? words : zeros, GL_DYNAMIC_COPY);
    free(zeros);
    return buffer;
}
static uint32_t got[70000];
static const uint32_t *wordsOf(GLuint buffer, int count) {
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    const void *there = glMapBufferRange(GL_COPY_READ_BUFFER, 0, count * 4, GL_MAP_READ_BIT);
    if (there) memcpy(got, there, (size_t)count * 4); else printf("DIFF nothing is mapped\n");
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    return got;
}
static float floatOf(uint32_t word) { float value; memcpy(&value, &word, 4); return value; }

static void placesOfGroups(void) {
    GLuint buffer = bufferAt(2, 16 * 400, NULL), program = kernelOf("layout(local_size_x = 3, local_size_y = 2, local_size_z = 2) in; const uint all = gl_WorkGroupSize.x * gl_WorkGroupSize.y * gl_WorkGroupSize.z;\n"
        "struct One { uvec3 whole; uint index; uvec3 group; uint inside; uvec3 local; uint counts; }; layout(std430, binding = 2) buffer Out { One list[]; };\n"
        "void main() { uvec3 wide = gl_NumWorkGroups * gl_WorkGroupSize; uint at = gl_GlobalInvocationID.x + wide.x * (gl_GlobalInvocationID.y + wide.y * gl_GlobalInvocationID.z);\n"
        "list[at].whole = gl_GlobalInvocationID; list[at].index = gl_LocalInvocationIndex; list[at].group = gl_WorkGroupID; list[at].inside = all; list[at].local = gl_LocalInvocationID; list[at].counts = gl_NumWorkGroups.x * 100u + gl_NumWorkGroups.y * 10u + gl_NumWorkGroups.z; }");
    GLint size[3]; glGetProgramiv(program, GL_COMPUTE_WORK_GROUP_SIZE, size); isSo("the size of a group", size[0] * 100 + size[1] * 10 + size[2], 322);
    glDispatchCompute(5, 3, 2);
    const uint32_t *words = wordsOf(buffer, 12 * 360);
    int wrong = 0;
    for (uint32_t z = 0; z < 4; z++) for (uint32_t y = 0; y < 6; y++) for (uint32_t x = 0; x < 15; x++, words += 12) {
        const uint32_t wanted[12] = { x, y, z, x % 3 + 3 * (y % 2) + 6 * (z % 2), x / 3, y / 2, z / 2, 12, x % 3, y % 2, z % 2, 532 };
        wrong += memcmp(words, wanted, sizeof wanted) != 0;
    }
    isSo("wrong places", wrong, 0); failed("places", 0); glDeleteBuffers(1, &buffer);
}

static void layouts(void) {
    static const char body[] = "struct Part { vec3 a; float b; vec2 c; bool d; }; buffer Out { float first; vec3 second; float third[3]; mat2 m; layout(row_major) mat3x2 turned; Part parts[2]; int last; } o;\n"
        "layout(local_size_x = 1) in; void main() { o.first = 1.0; o.second = vec3(2.0, 3.0, 4.0); for (int i = 0; i < 3; i++) o.third[i] = 5.0 + float(i); o.m = mat2(8.0, 9.0, 10.0, 11.0); o.turned = mat3x2(12.0, 13.0, 14.0, 15.0, 16.0, 17.0);\n"
        "for (int i = 0; i < 2; i++) { o.parts[i].a = vec3(20.0) + float(i * 10); o.parts[i].b = o.parts[i].a.x + o.turned[1].y; o.parts[i].c.yx = vec2(1.0, 2.0); o.parts[i].d = o.m[i].x > 9.0; } if (o.parts[1].d && !o.parts[0].d) o.last = o.third.length() * 10 + o.parts.length(); }";
    // Where each number of it is, in words; -1: nothing is there.
    static const float wide[] = { 1, 0, 0, 0, 2, 3, 4, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7, 0, 0, 0, 8, 9, 0, 0, 10, 11, 0, 0, 12, 14, 16, 0, 13, 15, 17, 0, 20, 20, 20, 35, 2, 1, 0, 0, 30, 30, 30, 45, 2, 1, -1, 0, -32 };
    static const float narrow[] = { 1, 0, 0, 0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 0, 12, 14, 16, 0, 13, 15, 17, 0, 20, 20, 20, 35, 2, 1, 0, 0, 30, 30, 30, 45, 2, 1, -1, 0, -32 };
    for (int isNarrow = 0; isNarrow < 2; isNarrow++) {
        const float *wanted = isNarrow ? narrow : wide;
        int count = isNarrow ? (int)(sizeof narrow / 4) : (int)(sizeof wide / 4), wrong = 0;
        GLuint buffer = bufferAt(0, 80, NULL), program = linked(shaderOf(GL_COMPUTE_SHADER, isNarrow ? LATEST "layout(std430) buffer; " : LATEST "layout(std140) buffer; ", body, 1), 0);
        glDispatchCompute(1, 1, 1);
        const uint32_t *words = wordsOf(buffer, count);
        for (int index = 0; index < count; index++) {
            int isWhole = wanted[index] < 0;
            if (isWhole ? wanted[index] == -1 ? !words[index] : words[index] != (uint32_t)-wanted[index] : floatOf(words[index]) != wanted[index]) { if (!wrong++) printf("DIFF %s: word %d is %g (0x%x), not %g\n", isNarrow ? "std430" : "std140", index, floatOf(words[index]), words[index], wanted[index]); }
        }
        isSo("wrong words", wrong, 0); failed("a layout", 0); glDeleteBuffers(1, &buffer); glDeleteProgram(program);
    }
}

static void groupsWork(void) { // together, at barriers: more in a group than go side by side
    GLuint buffer = bufferAt(0, 4 * 200, NULL);
    kernelOf("layout(local_size_x = 200) in; shared int ring[200]; shared uint count; shared struct { vec2 a; int b[3]; } kept; layout(std430, binding = 0) buffer Out { int list[]; };\n"
        "void main() { int me = int(gl_LocalInvocationID.x), sum = 0; atomicAdd(count, 1u); if (me == 7) { kept.a = vec2(3.0, 4.0); kept.b[2] = 5; } ring[me] = me + int(gl_WorkGroupID.x) * 1000; barrier();\n"
        "for (int turn = 0; turn < 60; turn++) { int next = ring[(me + 1) % 200]; barrier(); ring[me] = next; sum += next; memoryBarrierShared(); barrier(); }\n"
        "list[int(gl_WorkGroupID.x) * 200 + me] = count == 200u && kept.a.y == 4.0 && kept.b[2] == 5 ? ring[me] * 10 + (sum & 7) : -1; }");
    glDispatchCompute(4, 1, 1);
    const int *words = (const int *)wordsOf(buffer, 800);
    int wrong = 0;
    for (int index = 0; index < 800; index++) {
        int me = index % 200, group = index / 200, sum = 0;
        for (int turn = 1; turn <= 60; turn++) sum += (me + turn) % 200 + group * 1000;
        if (words[index] != ((me + 60) % 200 + group * 1000) * 10 + (sum & 7) && !wrong++) printf("DIFF in a ring %d is %d\n", index, words[index]);
    }
    isSo("wrong in rings", wrong, 0); failed("groups", 0); glDeleteBuffers(1, &buffer);
}

static void atomics(void) {
    const uint32_t start[12] = { 5, 100, 0, 0xFFFFFFFF, 0, 0xFFFF, (uint32_t)-5, 5, 0, 77 };
    GLuint buffer = bufferAt(1, 12, start), seen = bufferAt(3, 1000, NULL);
    kernelOf("layout(local_size_x = 10, local_size_y = 10) in; layout(std430, binding = 1) buffer Out { uint sum, least, most, bits, some, flips; int low, high; uint swaps, changed; }; layout(binding = 3, std430) buffer Seen { uint times[1000]; };\n"
        "shared uint inside; void main() { uint me = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * 100u; times[atomicAdd(sum, 1u) - 5u]++; atomicMin(least, 50u + me); atomicMax(most, me); atomicAnd(bits, ~(1u << (me % 20u))); atomicOr(some, 1u << (me % 7u)); atomicXor(flips, me);\n"
        "atomicMin(low, -int(me)); atomicMax(high, int(me) - 500); if (atomicCompSwap(changed, 77u, 1000u + me) == 77u) atomicAdd(swaps, 1u); atomicAdd(inside, 2u); barrier(); if (gl_LocalInvocationIndex == 0u && atomicExchange(inside, 1u) != 200u) atomicAdd(swaps, 100u); }");
    glDispatchCompute(10, 1, 1);
    const uint32_t *words = wordsOf(buffer, 12);
    uint32_t flips = 0xFFFF;
    for (uint32_t me = 0; me < 1000; me++) flips ^= me % 100 + me / 100 * 100;
    isSo("a sum", words[0], 1005); isSo("the least", words[1], 50); isSo("the most", words[2], 999); isSo("bits taken away", words[3], 0xFFF00000); isSo("bits put in", words[4], 127); isSo("bits turned", words[5], flips); isSo("the lowest", (int)words[6], -999); isSo("the highest", (int)words[7], 499);
    isSo("one swap", words[8], 1); isSo("by one of them", words[9] >= 1000 && words[9] < 2000, 1);
    words = wordsOf(seen, 1000); int wrong = 0; for (int index = 0; index < 1000; index++) wrong += words[index] != 1; isSo("each number once: wrong", wrong, 0);
    failed("atomics", 0); glDeleteBuffers(2, (GLuint[]){ buffer, seen });
}

static void waysThroughIt(void) { // who has left does not write any more
    GLuint buffer = bufferAt(0, 130, NULL);
    GLuint program = kernelOf("layout(local_size_x = 13) in; layout(std430, binding = 0) buffer Out { int list[]; } o; layout(location = 5) uniform int more[2]; layout(location = 9) uniform float share;\n"
        "void twice(inout int x) { if (x > 40) return; x *= 2; } int early(int x) { if (x % 3 == 0) return -1; o.list[x] += 1000; return x; }\n"
        "void main() { int me = int(gl_GlobalInvocationID.x); o.list[me] = me; twice(o.list[me]); int x = early(me); if (x < 0) { o.list[me]++; return; } int turns = 0; while (true) { if (turns >= me % 5) break; turns++; if (turns == 2) continue; o.list[me] += more[1]; }\n"
        "o.list[me] += me > 100 && o.list[me - 100] > -1 ? int(share * 4.0) : 0; if (me == 129) o.list[me] = o.list.length(); }");
    isSo("a place it said", glGetUniformLocation(program, "more[1]"), 6); glUniform1i(6, 10000); glUniform1f(9, 0.5f);
    glDispatchCompute(10, 1, 1);
    const int *words = (const int *)wordsOf(buffer, 130);
    int wrong = 0;
    for (int me = 0; me < 130; me++) {
        int value = me > 40 ? me : me * 2, turns = me % 5;
        if (me % 3 == 0) value++; else value += 1000 + (turns - (turns >= 2)) * 10000 + (me > 100 ? 2 : 0);
        if (me % 3 && me == 129) value = 130;
        if (words[me] != value && !wrong++) printf("DIFF on its way %d is %d, not %d\n", me, words[me], value);
    }
    isSo("wrong ways", wrong, 0);

    // A loop longer than any that draws, a part of a buffer, and counts from a buffer.
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, buffer, 256, 16);
    GLint64 part[2]; glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, 0, &part[0]); glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, 0, &part[1]); isSo("the part", (long)(part[0] * 1000 + part[1]), 256016);
    kernelOf("layout(local_size_x = 1) in; layout(std430, binding = 0) buffer Out { uint a, b; uint rest[]; }; void main() { uint x = 0u; for (uint i = 0u; i < 100000u; i++) x = x * 5u + (a & 1u) + 1u; atomicAdd(b, gl_WorkGroupID.x + gl_WorkGroupID.y * 10u); if (gl_WorkGroupID.xy == uvec2(0u)) { rest[0] = x; rest[1] = uint(rest.length()); } }");
    const uint32_t counts[5] = { 0, 0, 3, 2, 1 }; GLuint indirect; uint32_t x = 0, zeros[4] = { 0 }; glBufferSubData(GL_SHADER_STORAGE_BUFFER, 256, 16, zeros);
    glGenBuffers(1, &indirect); glDispatchComputeIndirect(0); failed("no counts", GL_INVALID_OPERATION); glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, indirect); glBufferData(GL_DISPATCH_INDIRECT_BUFFER, sizeof counts, counts, GL_STATIC_DRAW); glDispatchComputeIndirect(8);
    for (int turn = 0; turn < 100000; turn++) x = x * 5 + 1;
    const uint32_t *all = wordsOf(buffer, 70); isSo("six groups", all[65], 36); isSo("a long loop", all[66], x); isSo("what is open", all[67], 2); isSo("before the part", (int)all[63], 64);
    glDispatchComputeIndirect(12); failed("counts beyond the end", GL_INVALID_OPERATION); failed("ways", 0); glDeleteBuffers(2, (GLuint[]){ buffer, indirect });
}

static void bits(void) {
    static const uint32_t in[8] = { 0, 1, 0x80000000, 0xFFFFFFFF, 0x12345678, 0x00F0, 0xFFFFFF00, 40 };
    GLuint from = bufferAt(0, 8, in), to = bufferAt(1, 8 * 12, NULL);
    kernelOf("layout(local_size_x = 8) in; layout(std430, binding = 0) readonly buffer In { uint from[8]; }; layout(std430, binding = 1) writeonly buffer Out { int to[]; };\n"
        "void main() { uint at = gl_LocalInvocationID.x, u = from[at]; int i = int(u); uint o = at * 12u; to[o] = bitCount(u); to[o + 1u] = findLSB(u); to[o + 2u] = findMSB(u); to[o + 3u] = findMSB(i); to[o + 4u] = int(bitfieldReverse(u)); to[o + 5u] = int(bitfieldExtract(u, 4, 8)); to[o + 6u] = bitfieldExtract(i, 24, 8);\n"
        "to[o + 7u] = bitfieldInsert(i, 0x5A5, 8, 12); to[o + 8u] = int(packUnorm4x8(vec4(0.0, 1.0, float(at) / 8.0, -3.0))); to[o + 9u] = int(packSnorm4x8(vec4(-1.0, 1.0, -0.5, 0.25))); to[o + 10u] = int(dot(unpackUnorm4x8(u), vec4(255.0, 25500.0, 2550000.0, 2550.0)) + 0.5); to[o + 11u] = int(ldexp(1.5, ivec2(int(at), 1).x) * 2.0); }");
    glDispatchCompute(1, 1, 1);
    const int *words = (const int *)wordsOf(to, 96);
    int wrong = 0;
    for (int at = 0; at < 8; at++, words += 12) {
        uint32_t u = in[at], turned = 0, m = u >> 31 ? ~u : u;
        int count = 0, low = -1, high = -1, signedHigh = -1;
        for (int bit = 0; bit < 32; bit++) { if (u >> bit & 1) { count++; high = bit; if (low < 0) low = bit; turned |= 1u << (31 - bit); } if (m >> bit & 1) signedHigh = bit; }
        const int wanted[12] = { count, low, high, signedHigh, (int)turned, (int)(u >> 4 & 255), (int)u >> 24, (int)((u & ~0xFFF00u) | 0x5A500), (int)(0xFF00u | (uint32_t)((float)at / 8 * 255 + 0.5f) << 16), (int)0x20C07F81, (int)((u & 255) + (u >> 8 & 255) * 100 + (u >> 16 & 255) * 10000 + (u >> 24) * 10), 3 << at };
        for (int which = 0; which < 12; which++) if (words[which] != wanted[which] && !(which == 9 && words[which] == 0x20C17F81) && !wrong++) printf("DIFF bits %d of 0x%x are 0x%x, not 0x%x\n", which, u, words[which], wanted[which]);
    }
    isSo("wrong bits", wrong, 0); failed("bits", 0); glDeleteBuffers(2, (GLuint[]){ from, to });
}

static void drawsWithIt(void) { // corners, indices and uniforms that were calculated, from a texture
    GLuint texture, buffers[3], array;
    const unsigned char four[] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 };
    glGenVertexArrays(1, &array); glBindVertexArray(array);
    glActiveTexture(GL_TEXTURE3); glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (GLuint index = 0; index < 3; index++) buffers[index] = bufferAt(index, 64, NULL);
    GLuint make = kernelOf("layout(local_size_x = 4) in; layout(binding = 3) uniform sampler2D t; layout(std430, binding = 0) buffer Corners { vec2 places[]; }; layout(std430, binding = 1) buffer Indices { uint order[]; }; layout(std140, binding = 2) buffer Colors { vec4 color; };\n"
        "uniform float side; void main() { uint at = gl_GlobalInvocationID.x; places[at] = vec2(at & 1u, at >> 1u) * side - 1.0; if (at < 4u) order[at] = at; if (at == 0u) color = texelFetch(t, ivec2(0, 1), 0) * 0.5 + texture(t, vec2(0.75, 0.25)) * 0.25; }");
    GLint place = glGetUniformLocation(make, "side");
    GLuint draw = linked(shaderOf(GL_VERTEX_SHADER, LATEST, "layout(location = 0) in vec2 place; void main() { gl_Position = vec4(place, 0.0, 1.0); }", 1), shaderOf(GL_FRAGMENT_SHADER, LATEST, "layout(std140, binding = 4) uniform Colors { vec4 color; }; out vec4 o; void main() { o = color; }", 1));
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); glBindBufferBase(GL_UNIFORM_BUFFER, 4, buffers[2]);
    glViewport(0, 0, SIDE, SIDE); glClearColor(0, 0, 0, 1);
    for (int turn = 1; turn < 3; turn++) { // what was drawn first does not see what is calculated next
        glUseProgram(make); glUniform1f(place, (float)turn); glDispatchCompute(1, 1, 1); glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_ELEMENT_ARRAY_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT);
        glUseProgram(draw); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, NULL);
        unsigned char pixels[2][4]; glReadPixels(5, 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels[0]); glReadPixels(25, 25, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels[1]);
        isSo("green a little", pixels[0][1] >= 62 && pixels[0][1] <= 66, 1); isSo("blue half", pixels[0][2] >= 126 && pixels[0][2] <= 129, 1); isSo("no red", pixels[0][0], 0); isSo("how far it goes", pixels[1][2] > 100, turn == 2);
    }
    const float *places = (const float *)wordsOf(buffers[0], 8); isSo("a corner", places[6] == 1 && places[7] == 1 && places[4] == -1, 1);
    // A program changes it in between.
    const float moved[2] = { 7, 8 }; glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferSubData(GL_ARRAY_BUFFER, 8, 8, moved); places = (const float *)wordsOf(buffers[0], 8); isSo("some of each", places[2] == 7 && places[3] == 8 && places[4] == -1, 1);
    glUseProgram(make); glDrawArrays(GL_TRIANGLES, 0, 3); (void)glGetError(); glUseProgram(draw); glDispatchCompute(1, 1, 1); failed("calculating without", GL_INVALID_OPERATION); glUseProgram(0); glDispatchCompute(1, 1, 1); failed("with nothing", GL_INVALID_OPERATION);
    glUseProgram(make); glDispatchCompute(0, 1, 1); failed("no groups", 0); glDispatchCompute(1000000, 1, 1); failed("too many", GL_INVALID_VALUE);
    glDeleteTextures(1, &texture); glActiveTexture(GL_TEXTURE0); glDeleteBuffers(3, buffers); glDeleteVertexArrays(1, &array); GLint bound; glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0, &bound); isSo("a deleted one is not bound", bound, 0); failed("drawing", 0);
}

static GLuint textureOf(GLenum target, GLenum format, int levels, int wide, int high, int deep) {
    GLuint texture; glGenTextures(1, &texture); glBindTexture(target, texture);
    if (deep) glTexStorage3D(target, levels, format, wide, high, deep); else glTexStorage2D(target, levels, format, wide, high);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST); glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return texture;
}
static void images(void) {
    // Written by one, drawn into in between, and read by another, at a smaller level.
    GLuint texture = textureOf(GL_TEXTURE_2D, GL_RGBA8, 3, 40, 24, 0), buffer = bufferAt(0, 400, NULL), frame, make;
    make = kernelOf("layout(local_size_x = 5, local_size_y = 3) in; layout(rgba8, binding = 2) writeonly uniform highp image2D to; void put(writeonly highp image2D there, ivec2 at, vec4 color) { imageStore(there, at, color); }\n"
        "void main() { ivec2 at = ivec2(gl_GlobalInvocationID.xy), size = imageSize(to); if (at.x == 3) return; put(to, at, vec4(vec2(at) / vec2(size), at.x > 9 ? 7.0 : -1.0, 1.0)); imageStore(to, ivec2(-1, at.y), vec4(1.0)); imageStore(to, at + size, vec4(1.0)); }");
    GLint count, type; GLenum kind; char name[20]; glGetActiveUniform(make, 0, sizeof name, NULL, &count, &kind, name); isSo("its type", (long)kind, GL_IMAGE_2D);
    glGenFramebuffers(1, &frame); glBindFramebuffer(GL_FRAMEBUFFER, frame); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 1); glClearColor(1, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glBindImageTexture(2, texture, 1, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8); glDispatchCompute(4, 4, 1); glMemoryBarrier(GL_ALL_BARRIER_BITS);
    unsigned char seen[4]; glReadPixels(12, 6, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seen); isSo("a pixel of it", seen[0] == 153 && seen[1] >= 127 && seen[1] <= 128 && seen[2] == 255, 1); glReadPixels(3, 6, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seen); isSo("one that was left out", seen[0] == 255 && seen[1] == 255 && !seen[2], 1);
    glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 2, 2); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST); glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &frame);
    kernelOf("layout(local_size_x = 20, local_size_y = 12) in; layout(rgba8, binding = 5) readonly uniform highp image2D from; uniform highp sampler2D same; layout(std430, binding = 0) buffer Out { uint list[]; }; void main() { ivec2 at = ivec2(gl_LocalInvocationID.xy); vec4 a = imageLoad(from, at), b = texelFetch(same, at, 1); list[at.y * 20 + at.x] = a == b ? packUnorm4x8(a) : 7u; }");
    glBindImageTexture(5, texture, 1, GL_TRUE, 0, GL_READ_ONLY, GL_RGBA8); glDispatchCompute(1, 1, 1);
    const uint32_t *words = wordsOf(buffer, 240); isSo("what was drawn", words[21], 0xFFFF0000); isSo("beside it", words[2], 0xFF00001A); isSo("left out again", words[3], 0xFF00FFFF); isSo("at the end", words[239] >> 16, 0xFFFF);
    GLint bound; glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 5, &bound); isSo("what is bound", bound, (long)texture); glGetIntegeri_v(GL_IMAGE_BINDING_LEVEL, 5, &bound); isSo("its level", bound, 1); glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, 5, &bound); isSo("its format", bound, GL_RGBA8); glDeleteTextures(1, &texture); glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 5, &bound); isSo("it is gone", bound, 0); failed("an image", 0);

    // Read and written by the same, whole numbers and floats, with barriers.
    GLuint sums = textureOf(GL_TEXTURE_2D, GL_R32UI, 1, 64, 1, 0), heights = textureOf(GL_TEXTURE_2D, GL_R32F, 1, 64, 1, 0); glBindImageTexture(0, sums, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI); glBindImageTexture(1, heights, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
    kernelOf("layout(local_size_x = 64) in; layout(r32ui, binding = 0) coherent uniform highp uimage2D sums; layout(r32f, binding = 1) coherent uniform highp image2D heights; layout(std430, binding = 0) buffer Out { uint list[]; }; void main() { int me = int(gl_LocalInvocationID.x); ivec2 at = ivec2(me, 0); imageStore(sums, at, uvec4(uint(me) + 4000000000u, 9u, 9u, 9u)); imageStore(heights, at, vec4(float(me) * 0.5));\n"
        "for (int turn = 0; turn < 5; turn++) { memoryBarrierImage(); barrier(); uint next = imageLoad(sums, ivec2((me + 1) % 64, 0)).r; memoryBarrierImage(); barrier(); imageStore(sums, at, uvec4(next)); } memoryBarrierImage(); barrier(); uvec4 all = imageLoad(sums, at); vec4 high = imageLoad(heights, ivec2(63 - me, 0)); list[me] = all.r - 4000000000u + (all.gba == uvec3(0u, 0u, 1u) ? 0u : 1000u) + uint(high.x * 2.0) * 10000u + (high.yzw == vec3(0.0, 0.0, 1.0) ? 0u : 1000000u); }");
    glDispatchCompute(1, 1, 1); words = wordsOf(buffer, 64); int wrong = 0; for (int me = 0; me < 64; me++) wrong += words[me] != (uint32_t)((me + 5) % 64 + (63 - me) * 10000); isSo("wrong in an image", wrong, 0); glDeleteTextures(2, (GLuint[]){ sums, heights }); failed("read and written", 0);

    // All shapes, and one layer of each.
    static const struct { const char *name; GLenum target; int deep; } shapes[] = { { "image2DArray", GL_TEXTURE_2D_ARRAY, 6 }, { "image3D", GL_TEXTURE_3D, 6 }, { "imageCube", GL_TEXTURE_CUBE_MAP, 0 } };
    for (int which = 0; which < 3; which++) {
        char text[900]; texture = textureOf(shapes[which].target, GL_RGBA16I, 1, 8, 8, shapes[which].deep); int isCube = which == 2;
        snprintf(text, sizeof text, "layout(local_size_x = 8, local_size_y = 8) in; layout(rgba16i, binding = 1) writeonly uniform highp i%s to; void main() { ivec3 at = ivec3(gl_GlobalInvocationID); %s size = imageSize(to); imageStore(to, at, ivec4(at.x - 4, at.y * 1000, -at.z, size.y)); }", shapes[which].name, isCube ? "ivec2" : "ivec3"); kernelOf(text);
        glBindImageTexture(1, texture, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16I); glDispatchCompute(1, 1, 6);
        snprintf(text, sizeof text, "layout(local_size_x = 8, local_size_y = 8) in; layout(rgba16i, binding = 1) readonly uniform highp i%s from; layout(std430, binding = 0) buffer Out { uint list[]; }; void main() { ivec3 at = ivec3(gl_GlobalInvocationID); if (imageLoad(from, at) == ivec4(at.x - 4, at.y * 1000, -at.z, 8)) atomicAdd(list[300], 1u); }", shapes[which].name); kernelOf(text); GLuint zero = 0; glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer); glBufferSubData(GL_SHADER_STORAGE_BUFFER, 1200, 4, &zero); glDispatchCompute(1, 1, 6); isSo(shapes[which].name, wordsOf(buffer, 301)[300], 384);
        kernelOf("layout(local_size_x = 8, local_size_y = 8) in; layout(rgba16i, binding = 1) readonly uniform highp iimage2D from; layout(std430, binding = 0) buffer Out { int list[]; }; void main() { list[gl_LocalInvocationIndex] = imageLoad(from, ivec2(gl_LocalInvocationID.xy)).z; }"); glBindImageTexture(1, texture, 0, GL_FALSE, 4, GL_READ_ONLY, GL_RGBA16I); glDispatchCompute(1, 1, 1); isSo("one layer", (int)wordsOf(buffer, 64)[63], -4); glDeleteTextures(1, &texture); failed(shapes[which].name, 0);
    }
    static const struct { const char *format, *type, *color; GLenum inside; float wanted[4]; } kinds[] = { { "rgba8_snorm", "image2D", "vec4(-2.0, 0.25, 1.0, -0.25)", GL_RGBA8_SNORM, { -127, 32, 127, -32 } }, { "rgba16f", "image2D", "vec4(-2.0, 0.25, 1000.0, -0.5)", GL_RGBA16F, { -254, 31.75f, 127000, -63.5f } }, { "rgba32f", "image2D", "vec4(1e6, 0.25, -1.0, 0.5)", GL_RGBA32F, { 127e6f, 31.75f, -127, 63.5f } }, { "rgba8ui", "uimage2D", "uvec4(255, 1, 0, 9)", GL_RGBA8UI, { 255 * 127, 127, 0, 9 * 127 } }, { "rgba8i", "iimage2D", "ivec4(-128, 127, 0, -1)", GL_RGBA8I, { -128 * 127, 127 * 127, 0, -127 } }, { "rgba32i", "iimage2D", "ivec4(-70000, 70000, 0, -1)", GL_RGBA32I, { -70000 * 127, 70000 * 127, 0, -127 } } };
    for (size_t which = 0; which < sizeof kinds / sizeof kinds[0]; which++) {
        char text[700]; texture = textureOf(GL_TEXTURE_2D, kinds[which].inside, 1, 2, 2, 0); glBindImageTexture(3, texture, 0, GL_FALSE, 0, GL_READ_WRITE, kinds[which].inside);
        snprintf(text, sizeof text, "layout(local_size_x = 1) in; layout(%s, binding = 3) writeonly uniform highp %s to; void main() { imageStore(to, ivec2(1, 0), %s); }", kinds[which].format, kinds[which].type, kinds[which].color); kernelOf(text); glDispatchCompute(1, 1, 1);
        snprintf(text, sizeof text, "layout(local_size_x = 1) in; layout(%s, binding = 3) readonly uniform highp %s from[1]; layout(std430, binding = 0) buffer Out { vec4 list[]; }; void main() { list[0] = vec4(imageLoad(from[0], ivec2(1, 0))) * 127.0; }", kinds[which].format, kinds[which].type); kernelOf(text); glDispatchCompute(1, 1, 1);
        words = wordsOf(buffer, 4); for (int part = 0; part < 4; part++) if (fabs(floatOf(words[part]) - kinds[which].wanted[part]) > fabs(kinds[which].wanted[part]) * 1e-5 + 0.51) printf("DIFF %s: %d is %g, not %g\n", kinds[which].format, part, floatOf(words[part]), kinds[which].wanted[part]); glDeleteTextures(1, &texture);
    }
    failed("formats", 0);
    texture = textureOf(GL_TEXTURE_2D, GL_RGBA8, 1, 4, 4, 0); glBindImageTexture(5000, texture, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8); failed("no such unit", GL_INVALID_VALUE); glBindImageTexture(0, texture, -1, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8); failed("no such level", GL_INVALID_VALUE); glBindImageTexture(0, texture, 0, GL_FALSE, 0, 7, GL_RGBA8); failed("no such access", GL_INVALID_ENUM); glDeleteTextures(1, &texture);
    glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8); failed("one that may still change", GL_INVALID_OPERATION); glDeleteTextures(1, &texture); glDeleteBuffers(1, &buffer); (void)type;
}

static void mistakes(void) {
    #define WRONG(text) shaderOf(GL_COMPUTE_SHADER, LATEST, text, 0)
    WRONG("layout(local_size_x = 0) in; void main() {}"); WRONG("layout(local_size_x = 1) in; readonly buffer B { int a; }; void main() { a = 1; }"); WRONG("layout(local_size_x = 1) in; buffer B { writeonly int a; int b; }; void main() { b = a; }");
    WRONG("layout(local_size_x = 1) in; buffer B { int a[]; int b; }; void main() { b = 1; }"); WRONG("layout(local_size_x = 1) in; buffer B { float a; }; void main() { atomicAdd(a, 1.0); }"); WRONG("layout(local_size_x = 1) in; int a; void main() { atomicAdd(a, 1); }"); WRONG("layout(local_size_x = 1) in; void main() { gl_WorkGroupID.x = 1u; }");
    WRONG("layout(local_size_x = 1) in; layout(rgba8) uniform highp image2D i; void main() {}"); WRONG("layout(local_size_x = 1) in; writeonly uniform highp image2D i; void main() {}"); WRONG("layout(local_size_x = 1) in; layout(rgba8) writeonly uniform highp iimage2D i; void main() {}"); WRONG("layout(local_size_x = 1) in; layout(rgba8) readonly uniform highp image2D i; void main() { imageStore(i, ivec2(0), vec4(0.0)); }");
    WRONG("layout(local_size_x = 1) in; layout(rgba8) writeonly uniform highp image2D i; void main() { vec4 a = imageLoad(i, ivec2(0)); }"); WRONG("layout(local_size_x = 1) in; layout(rgba8) readonly uniform highp image2D i; void main() { vec4 a = texture(i, vec2(0.0)); }"); WRONG("layout(local_size_x = 1) in; layout(rgba8) writeonly uniform highp image2D i; void main() { imageStore(i, ivec3(0), vec4(0.0)); }");
    WRONG("layout(local_size_x = 1) in; layout(local_size_x = 2) in; void main() {}"); WRONG("layout(local_size_x = 1) in; in float a; void main() {}"); shaderOf(GL_COMPUTE_SHADER, "#version 300 es\n", "layout(local_size_x = 1) in; void main() {}", 0); shaderOf(GL_FRAGMENT_SHADER, LATEST, "shared int a; void main() {}", 0);
    shaderOf(GL_VERTEX_SHADER, "#version 300 es\n", "int memoryBarrier(int buffers) { return buffers; } void main() { gl_Position = vec4(memoryBarrier(1)); }", 1); failed("mistakes", 0);
}

static void timed(void) { // the forces of 2048 on each other, which a processor alone takes long for
    static float places[2048 * 4];
    for (int index = 0; index < 2048 * 4; index++) places[index] = index % 4 == 3 ? 1 : (float)((index * 7919) % 1000) / 1000;
    GLuint buffers[2] = { bufferAt(0, 2048 * 4, places), bufferAt(1, 2048 * 4, NULL) };
    kernelOf("layout(local_size_x = 64) in; layout(std430, binding = 0) readonly buffer A { vec4 places[]; }; layout(std430, binding = 1) buffer B { vec4 forces[]; }; void main() { vec3 me = places[gl_GlobalInvocationID.x].xyz, sum = vec3(0.0); for (int i = 0; i < places.length(); i++) { vec3 way = places[i].xyz - me; float d = dot(way, way) + 0.01; sum += way / (d * sqrt(d)); } forces[gl_GlobalInvocationID.x] = vec4(sum, 1.0); }");
    glDispatchCompute(32, 1, 1);
    const float *forces = (const float *)wordsOf(buffers[1], 2048 * 4);
    double x = 0, wanted = 0;
    for (int index = 0; index < 2048; index++) { double a = places[index * 4] - places[400], b = places[index * 4 + 1] - places[401], c = places[index * 4 + 2] - places[402], d = a * a + b * b + c * c + 0.01; wanted += a / (d * sqrt(d)); }
    x = forces[400]; isSo("a force", fabs(x - wanted) < fabs(wanted) * 0.001 + 0.05, 1); failed("forces", 0); glDeleteBuffers(2, buffers);
}

static void useAll(void) { placesOfGroups(); layouts(); groupsWork(); atomics(); waysThroughIt(); bits(); drawsWithIt(); images(); mistakes(); timed(); }

int main(void) {
#ifdef USES_ANGLE
    openAngle(SIDE, SIDE, 1);
    useAll();
#else
    Space *space = createSpace(SIDE, SIDE, 1, SpaceDepth);
    if (!space) { printf("DIFF there is no space\n"); return 1; }
    printf("%s\n", (const char *)glGetString(GL_RENDERER));
    useAll();
    // What is outside of a buffer reads as 0 and cannot be changed.
    const uint32_t some[4] = { 1, 2, 3, 4 }; GLuint buffer = bufferAt(0, 4, some);
    kernelOf("layout(local_size_x = 1) in; uniform int far; layout(std430, binding = 0) buffer B { int a[4]; }; layout(std430, binding = 7) buffer None { int b[]; }; void main() { a[far] = 9; a[-far] = 9; b[far] = 9; a[1] = a[far * 100000] + b[0] + b.length() + 5; }");
    GLint own; glGetIntegerv(GL_CURRENT_PROGRAM, &own); glUniform1i(glGetUniformLocation((GLuint)own, "far"), 50); glDispatchCompute(1, 1, 1);
    const uint32_t *words = wordsOf(buffer, 4); isSo("outside", words[0] * 1000 + words[1] * 100 + words[2] * 10 + words[3], 1534); failed("outside", 0);
    releaseSpace(space);
#endif
    printf("compute done\n");
    return 0;
}
