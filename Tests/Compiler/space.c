// OpenGL ES 3.0 as programs of X51 have it (X51/Space). What is not as it should be is said with DIFF. Tests/angle.sh runs
// the same on this Mac with ANGLE, the OpenGL ES of browsers, which has to say nothing either.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GLES3/gl3.h>
#ifdef USES_ANGLE
void openAngle(int width, int height, int isLatest);
#else
#include "Space.h"
// As the screen takes it, with alpha first in memory, whatever the processor.
static long pixelOf(const Surface *surface, int place) { const unsigned char *four = (const unsigned char *)surface->memory + place * 4; return (long)four[0] << 24 | four[1] << 16 | four[2] << 8 | four[3]; }
#endif

#define SIDE 32

static int nearly(int one, int other) { return one - other <= 2 && other - one <= 2; }
static void isSo(const char *name, long got, long wanted) { if (got != wanted) printf("DIFF %s is %ld (0x%lx), not %ld (0x%lx)\n", name, got, got, wanted, wanted); }
static void failed(const char *name, GLenum wanted) { GLenum own = glGetError(); if (own != wanted) printf("DIFF %s gives error 0x%x, not 0x%x\n", name, own, wanted); }
static void seen(const char *name, int x, int y, int red, int green, int blue) {
    unsigned char four[4] = { 1, 2, 3, 4 };
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, four);
    if (!nearly(four[0], red) || !nearly(four[1], green) || !nearly(four[2], blue)) printf("DIFF %s at %d, %d is %d %d %d, not %d %d %d\n", name, x, y, four[0], four[1], four[2], red, green, blue);
}
static long stateOf(GLenum name) { GLint value = -77; glGetIntegerv(name, &value); return value; }

static GLuint shaderOf(GLenum kind, const char *text) {
    const char *parts[3] = { "#version 300 es\n", "precision highp float;\nnever read", text };
    const GLint lengths[3] = { -1, 23, (GLint)strlen(text) };
    GLuint shader = glCreateShader(kind);
    GLint isRight = 0;
    glShaderSource(shader, 3, parts, lengths);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &isRight);
    if (!isRight) { char problem[300]; glGetShaderInfoLog(shader, sizeof problem, NULL, problem); printf("DIFF %s\n", problem); }
    return shader;
}
static GLuint programOf(const char *corners, const char *pixels, int count, const char *const *varyings) {
    GLuint program = glCreateProgram(), shaders[2] = { shaderOf(GL_VERTEX_SHADER, corners), shaderOf(GL_FRAGMENT_SHADER, pixels) };
    GLint isRight = 0;
    for (int side = 0; side < 2; side++) { glAttachShader(program, shaders[side]); glDeleteShader(shaders[side]); }       // they stay as long as they are attached
    glBindAttribLocation(program, 0, "place");
    if (count) glTransformFeedbackVaryings(program, count, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &isRight);
    if (!isRight) { char problem[300]; glGetProgramInfoLog(program, sizeof problem, NULL, problem); printf("DIFF %s\n", problem); }
    glUseProgram(program);
    return program;
}
static const char plain[] = "in vec2 place; out vec2 v; void main() { v = place * 0.5 + 0.5; gl_Position = vec4(place, 0.0, 1.0); }";

static void drawPlainly(void) {
    static const float all[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    static const unsigned char bytes[] = { 0, 1, 2, 2, 1, 3 };
    GLuint array, buffers[2], program = programOf(plain, "in vec2 v; out vec4 o; uniform vec4 colors[3]; uniform int which; uniform mat2 m; void main() { o = colors[which] + vec4(m * vec2(1.0, 0.0), 0.0, 0.0); }", 0, NULL);
    glGenVertexArrays(1, &array); glBindVertexArray(array);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    isSo("the program", stateOf(GL_CURRENT_PROGRAM), (long)program); isSo("the array", stateOf(GL_VERTEX_ARRAY_BINDING), (long)array); isSo("the elements", stateOf(GL_ELEMENT_ARRAY_BUFFER_BINDING), (long)buffers[1]);
    glBindVertexArray(0); glBindBuffer(GL_ARRAY_BUFFER, 0);
    isSo("no elements", stateOf(GL_ELEMENT_ARRAY_BUFFER_BINDING), 0);
    glDeleteBuffers(2, buffers);            // the array still has them
    isSo("no buffer", glIsBuffer(buffers[0]), 0);

    glViewport(0, 0, SIDE, SIDE); glClearColor(0.2f, 0.4f, 0.6f, 1); glClear(GL_COLOR_BUFFER_BIT); seen("cleared", 5, 5, 51, 102, 153);
    GLint colors = glGetUniformLocation(program, "colors"), second = glGetUniformLocation(program, "colors[1]"), which = glGetUniformLocation(program, "which");
    const float some[12] = { 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1 };
    isSo("the first of a list", colors, glGetUniformLocation(program, "colors[0]")); isSo("none", glGetUniformLocation(program, "nothing"), -1);
    glUniform4fv(colors, 3, some); glUniform1i(which, 1);
    glBindVertexArray(array); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, NULL); seen("a square", 20, 20, 0, 255, 0);
    glUniform4f(second, 0.5f, 0, 0.5f, 1); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_BYTE, (void *)3); seen("half of it", 28, 28, 128, 0, 128); seen("the other half", 3, 3, 0, 255, 0);
    const float turned[4] = { 0, 0.5f, 0.25f, 0 };
    glUniform1i(which, 2); glUniformMatrix2fv(glGetUniformLocation(program, "m"), 1, GL_FALSE, turned); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("a matrix", 9, 9, 0, 128, 255);
    glUniformMatrix2fv(glGetUniformLocation(program, "m"), 1, GL_TRUE, turned); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("rows first", 9, 9, 0, 64, 255);
    float back[4]; glGetUniformfv(program, second, back); isSo("what it was set to", (long)(back[0] * 100 + back[2] * 10), 55);
    glUniform1f(which, 1); failed("a number of another kind", GL_INVALID_OPERATION); glUniform1f(-1, 1); failed("nowhere", 0); glUniform2f(second, 1, 1); failed("too few", GL_INVALID_OPERATION); glUniform1iv(which, 2, (GLint[]){ 0, 1 }); failed("more than there are", GL_INVALID_OPERATION);
    GLint size, most; GLenum type; GLsizei length; char name[40];
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &size); isSo("uniforms", size, 3); glGetProgramiv(program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &most); isSo("the longest name", most >= 10, 1);
    GLuint index; const char *wanted = "colors[0]"; glGetUniformIndices(program, 1, &wanted, &index); glGetActiveUniform(program, index, sizeof name, &length, &size, &type, name); isSo("one of them", !strcmp(name, "colors[0]") && length == 9 && size == 3 && type == GL_FLOAT_VEC4, 1);
    glGetActiveUniform(program, index, 4, &length, &size, &type, name); isSo("a short name", !strcmp(name, "col") && length == 3, 1);
    isSo("an attribute", glGetAttribLocation(program, "place"), 0); GLuint attached[4]; glGetAttachedShaders(program, 4, &length, attached); isSo("its shaders", length, 2); isSo("they go with it", glIsShader(attached[0]), 1); glGetShaderiv(attached[0], GL_DELETE_STATUS, &size); isSo("as was asked", size, 1);
    glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 4, 4); glClearColor(1, 1, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST); seen("cut", 3, 3, 255, 255, 255); seen("beside it", 4, 4, 0, 64, 255);
    glDrawArrays(GL_TRIANGLES, 0, -1); failed("fewer than none", GL_INVALID_VALUE); glDrawArrays(99, 0, 3); failed("no such shape", GL_INVALID_ENUM); glEnable(0x1234); failed("no such switch", GL_INVALID_ENUM); glUseProgram(9999); failed("no such program", GL_INVALID_VALUE);
    glDeleteProgram(program); isSo("it is still in use", stateOf(GL_CURRENT_PROGRAM), (long)program); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); failed("and draws", 0);
    glUseProgram(0); isSo("and then not", glIsProgram(program) + glIsShader(attached[0]) + glIsShader(attached[1]), 0); glBindVertexArray(0); glDeleteVertexArrays(1, &array); failed("the end of it", 0);
}

static void breakStrips(void) { // the largest index is a corner, unless a program says otherwise
    float all[256 * 2] = { -1, -1, 0, -1, -1, 1, 0, 1 };
    static const unsigned char bytes[] = { 0, 1, 2, 255, 0, 1, 2 }, wide[] = { 0, 1, 255 };
    GLuint buffers[2]; GLuint array; all[510] = 1; all[511] = 1;
    programOf(plain, "out vec4 o; void main() { o = vec4(1.0, 1.0, 0.0, 1.0); }", 0, NULL);
    glGenVertexArrays(1, &array); glBindVertexArray(array); glGenBuffers(2, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STREAM_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); glClearColor(0, 0, 0, 1);
#ifndef USES_ANGLE     // which has it the way WebGL wants it
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof wide, wide, GL_STATIC_DRAW); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_BYTE, NULL); seen("a corner numbered 255", 14, 5, 255, 255, 0);
    static float many[65536 * 2] = { -1, -1, 1, -1, -1, 1 }; static const unsigned short shorts[] = { 7, 0, 1, 2, 65535 }; many[131070] = many[131071] = 1; glBufferData(GL_ARRAY_BUFFER, sizeof many, many, GL_STREAM_DRAW); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof shorts, shorts, GL_STATIC_DRAW);
    for (int turn = 0; turn < 2; turn++) { glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLE_STRIP, turn ? 3 : 4, GL_UNSIGNED_SHORT, (void *)2); seen("a strip with a corner numbered 65535", 28, 28, turn ? 0 : 255, turn ? 0 : 255, 0); seen("its beginning", 3, 3, 255, 255, 0); }
    glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STREAM_DRAW);
#endif
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX); isSo("strips break", glIsEnabled(GL_PRIMITIVE_RESTART_FIXED_INDEX), 1);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLE_STRIP, 7, GL_UNSIGNED_BYTE, NULL); seen("a strip", 2, 5, 255, 255, 0); seen("beyond the break", 14, 20, 0, 0, 0); seen("and far from it", 28, 28, 0, 0, 0);
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX); glDeleteBuffers(2, buffers); glDeleteVertexArrays(1, &array); failed("strips", 0);
}

static GLuint square(void) { // bound, with places from -1 to 1
    static const signed char all[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    GLuint buffer; glGenBuffers(1, &buffer); glBindBuffer(GL_ARRAY_BUFFER, buffer); glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_BYTE, GL_FALSE, 2, NULL);
    return buffer;
}

static void useTextures(void) {
    static const unsigned char four[] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 };
    GLuint texture, sampler, frame, deep, buffer = square();
    glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); isSo("a texture", stateOf(GL_TEXTURE_BINDING_2D), (long)texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GLuint program = programOf(plain, "in vec2 v; out vec4 o; uniform sampler2D t; void main() { o = texture(t, v); }", 0, NULL); glUniform1i(glGetUniformLocation(program, "t"), 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("red", 5, 5, 255, 0, 0); seen("green", 28, 5, 0, 255, 0); seen("blue", 5, 28, 0, 0, 255); seen("white", 28, 28, 255, 255, 255);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 2); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 1); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, four); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("a part changed", 5, 5, 0, 255, 0); seen("the row above", 5, 28, 255, 255, 255);
    glGenSamplers(1, &sampler); glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR); glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glBindSampler(0, sampler);
    GLint value; glGetSamplerParameteriv(sampler, GL_TEXTURE_WRAP_S, &value); isSo("a sampler", value, GL_CLAMP_TO_EDGE); glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &value); isSo("the texture's own", value, GL_REPEAT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("smoothly", 16, 1, 0, 255, 0); seen("between two rows", 9, 12, 72, 255, 72); glDeleteSamplers(1, &sampler); isSo("no sampler", stateOf(GL_SAMPLER_BINDING), 0);

    // From a buffer, with levels, and drawn into.
    GLuint pixels; glGenBuffers(1, &pixels); glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pixels); glBufferData(GL_PIXEL_UNPACK_BUFFER, 24, NULL, GL_STREAM_DRAW);
    unsigned char *mapped = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 8, 16, GL_MAP_WRITE_BIT); isSo("it is there", mapped != NULL, 1); if (mapped) for (int index = 0; index < 16; index++) mapped[index] = (unsigned char)(index % 4 == 3 ? 255 : index < 8 ? 100 : 200); isSo("and away", glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER), 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, (void *)8); glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); glGenerateMipmap(GL_TEXTURE_2D); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("a smaller level", 9, 9, 150, 150, 150);
    glGenFramebuffers(1, &frame); glBindFramebuffer(GL_FRAMEBUFFER, frame); glGenTextures(1, &deep); glBindTexture(GL_TEXTURE_2D, deep); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, SIDE, SIDE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    isSo("an empty one", glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE, 1); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, deep, 0); isSo("a whole one", glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &value); isSo("what is in it", value, (long)deep);
    const float color[4] = { 4, -2, 0.5f, 1 }; float got[4]; glClearBufferfv(GL_COLOR, 0, color); glReadPixels(3, 3, 1, 1, GL_RGBA, GL_FLOAT, got); isSo("floats", got[0] == 4 && got[1] == -2 && got[2] == 0.5f, 1);
    glDeleteTextures(1, &deep); isSo("a deleted one is out of it", glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE, 1); glClear(GL_COLOR_BUFFER_BIT); failed("drawing into nothing", GL_INVALID_FRAMEBUFFER_OPERATION);
    // Several samples, a depth, and all of it made one.
    GLuint buffers[2], other; glGenRenderbuffers(2, buffers); glBindRenderbuffer(GL_RENDERBUFFER, buffers[0]); glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, SIDE, SIDE); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, buffers[0]);
    glBindRenderbuffer(GL_RENDERBUFFER, buffers[1]); glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH24_STENCIL8, SIDE, SIDE); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, buffers[1]); glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &value); isSo("samples", value, 4); isSo("with them", glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glClearColor(1, 0, 1, 1); glClearDepthf(0.25f); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDepthFunc(GL_ALWAYS); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 8, 8); glBindTexture(GL_TEXTURE_2D, texture); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glClearDepthf(1);
    glGenFramebuffers(1, &other); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, other); GLuint flat; glGenTextures(1, &flat); glBindTexture(GL_TEXTURE_2D, flat); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIDE, SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, flat, 0);
    glBlitFramebuffer(0, 0, SIDE, SIDE, 0, 0, SIDE, SIDE, GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebuffer(GL_READ_FRAMEBUFFER, other); seen("behind the depth", 20, 20, 255, 0, 255); seen("in front of it", 4, 4, 150, 150, 150);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(2, (GLuint[]){ frame, other }); glDeleteRenderbuffers(2, buffers); glDeleteTextures(2, (GLuint[]){ texture, flat }); glDeleteBuffers(2, (GLuint[]){ buffer, pixels }); glDeleteProgram(program); failed("textures", 0);
    glBindTexture(GL_TEXTURE_2D, texture = 0); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL); isSo("a border", glGetError() != 0, 1);
    glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_3D, texture); glBindTexture(GL_TEXTURE_2D, texture); failed("one of another shape", GL_INVALID_OPERATION); glDeleteTextures(1, &texture);
}

static void useOwnMemory(void) { // corners and indices that are in no buffer
    static const struct { float x, y; unsigned char color[4]; } all[] = { { 9, 9, { 0 } }, { -1, -1, { 255, 0, 0, 255 } }, { 1, -1, { 255, 0, 0, 255 } }, { -1, 1, { 255, 0, 0, 255 } }, { 1, 1, { 0, 0, 255, 255 } } }; static const unsigned short order[] = { 2, 4, 3 };
    GLuint program = programOf("in vec2 place; layout(location = 1) in vec4 color; flat out vec4 c; void main() { c = color + vec4(0.0, float(gl_VertexID) * 0.125, 0.0, 0.0); gl_Position = vec4(place, 0.0, 1.0); }", "flat in vec4 c; out vec4 o; void main() { o = c; }", 0, NULL); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof all[0], &all[0].x); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof all[0], all[0].color);
    glDrawArrays(GL_TRIANGLES, 1, 3); seen("from memory", 5, 5, 255, 96, 0); seen("not there", 28, 28, 0, 0, 0); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, order); seen("by numbers in memory", 28, 28, 255, 96, 0);
    GLuint array; glGenVertexArrays(1, &array); glBindVertexArray(array); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, all); failed("in an array that has a name", GL_INVALID_OPERATION); glBindVertexArray(0); glDeleteVertexArrays(1, &array); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, NULL); glDisableVertexAttribArray(0); glDisableVertexAttribArray(1); glDeleteProgram(program); failed("own memory", 0);
}

#ifndef USES_ANGLE     // which refuses some of it, and leaves open what comes of the rest
static void useOddCorners(void) { // at places no number should be at, and of another kind than the program has them
    static const char *const varyings[] = { "one", "two" };
    static const struct { GLenum type; int size, bytes, isNormal; const char *name; } kinds[] = { { GL_FLOAT, 3, 4, 0, "floats" }, { GL_HALF_FLOAT, 2, 2, 0, "halves" }, { GL_SHORT, 4, 2, 1, "shorts" }, { GL_UNSIGNED_SHORT, 3, 2, 0, "shorts without a sign" }, { GL_INT, 2, 4, 0, "whole numbers" }, { GL_UNSIGNED_INT, 1, 4, 1, "those without a sign" }, { GL_INT_2_10_10_10_REV, 4, 4, 1, "packed ones" } };
    unsigned char bytes[200]; for (int index = 0; index < 200; index++) bytes[index] = (unsigned char)(index * 7 % 61 + (index % 4 == 3 ? 5 : 0));
    GLuint buffers[3], program = programOf("in vec4 place; layout(location = 1) in vec4 other; out vec4 one, two; void main() { one = place; two = other; gl_Position = vec4(0.0); }", "out vec4 o; void main() { o = vec4(1.0); }", 2, varyings); float even[40], uneven[40];
    glGenBuffers(3, buffers); glEnable(GL_RASTERIZER_DISCARD); glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    for (int kind = 0; kind < 7; kind++) {
        int isPacked = kinds[kind].type == GL_INT_2_10_10_10_REV, own = isPacked ? 4 : kinds[kind].size * kinds[kind].bytes, stride = own + 3; unsigned char moved[200] = { 0 };
        for (int corner = 0; corner < 5; corner++) memcpy(moved + 1 + corner * stride, bytes + corner * own, (size_t)own);     // the same numbers, further apart
        for (int turn = 0; turn < 2; turn++) {
            glBindBuffer(GL_ARRAY_BUFFER, buffers[turn]); glBufferData(GL_ARRAY_BUFFER, turn ? 1 + 5 * stride - 3 : 5 * own, turn ? moved : bytes, GL_STREAM_DRAW);
            for (int index = 0; index < 2; index++) glVertexAttribPointer((GLuint)index, kinds[kind].size, kinds[kind].type, (GLboolean)kinds[kind].isNormal, turn ? stride : 0, (void *)(long)turn);
            glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]); glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof even, NULL, GL_STREAM_READ);
            glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, 5); glEndTransformFeedback(); const float *made = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof even, GL_MAP_READ_BIT); if (made) memcpy(turn ? uneven : even, made, sizeof even); glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER); failed(kinds[kind].name, 0);
        }
        int right = 0, some = 0; for (int index = 0; index < 40; index++) { right += even[index] == uneven[index]; some += even[index] != 0; } if (right != 40 || some < 10) printf("DIFF %s: %d of 40 are the same, %d are not 0\n", kinds[kind].name, right, some);
    }
    glDisable(GL_RASTERIZER_DISCARD); glDisableVertexAttribArray(1); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0); glDeleteProgram(program);

    // Floats for a program that wants whole numbers, and drawn with places at odd bytes.
    static const float all[] = { -1.9f, -1, 1, -1, -1, 1, 1, 1 }; unsigned char odd[1 + sizeof all]; memcpy(odd + 1, all, sizeof all); const short whole[] = { 300, -2, 300, -2, 300, -2, 300, -2 };
    program = programOf("in ivec2 place; layout(location = 1) in ivec2 more; flat out ivec2 m; void main() { m = more; gl_Position = vec4(vec2(place), 0.0, 1.0); }", "flat in ivec2 m; out vec4 o; void main() { o = vec4(m.x == 300 ? 1.0 : 0.0, m.y == -2 ? 1.0 : 0.0, 0.0, 1.0); }", 0, NULL); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof odd, odd, GL_STATIC_DRAW); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)1); glBindBuffer(GL_ARRAY_BUFFER, buffers[1]); glBufferData(GL_ARRAY_BUFFER, sizeof whole, whole, GL_STATIC_DRAW); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, 0, NULL);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); seen("floats made whole", 2, 16, 255, 255, 0); seen("at the other side", 29, 29, 255, 255, 0); glDisableVertexAttribArray(1); glBindBuffer(GL_ARRAY_BUFFER, 0); glDeleteBuffers(3, buffers); glDeleteProgram(program); failed("odd corners", 0);
}

static void useDepthsOf(int size, int samples) { // the depth in one picture, the stencil in another; larger ones are more than one tile of some GPUs
    GLuint frames[2], pictures[4], buffer = square(), program = programOf("in vec2 place; uniform float deep; void main() { gl_Position = vec4(place, deep, 1.0); }", "uniform vec4 color; out vec4 o; void main() { o = color; }", 0, NULL); GLint deep = glGetUniformLocation(program, "deep"), color = glGetUniformLocation(program, "color");
    int one = size * 9 / 32, other = size * 25 / 32; glViewport(0, 0, size, size);
    glGenFramebuffers(2, frames); glGenRenderbuffers(4, pictures); static const GLenum formats[] = { GL_RGBA8, GL_DEPTH_COMPONENT24, GL_DEPTH24_STENCIL8, GL_RGBA8 }, places[] = { GL_COLOR_ATTACHMENT0, GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT, GL_COLOR_ATTACHMENT0 };
    for (int index = 0; index < 4; index++) { glBindFramebuffer(GL_FRAMEBUFFER, frames[index == 3]); glBindRenderbuffer(GL_RENDERBUFFER, pictures[index]); glRenderbufferStorageMultisample(GL_RENDERBUFFER, index == 3 ? 0 : samples, formats[index], size, size); glFramebufferRenderbuffer(GL_FRAMEBUFFER, places[index], GL_RENDERBUFFER, pictures[index]); }
    glBindFramebuffer(GL_FRAMEBUFFER, frames[0]);
    #define DRAWN(z, red, green, blue) glUniform1f(deep, z); glUniform4f(color, red, green, blue, 1); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4)
    #define SEEN(name, x, y, red, green, blue) glBindFramebuffer(GL_DRAW_FRAMEBUFFER, frames[1]); glBlitFramebuffer(0, 0, size, size, 0, 0, size, size, GL_COLOR_BUFFER_BIT, GL_NEAREST); glBindFramebuffer(GL_READ_FRAMEBUFFER, frames[1]); seen(name, x, y, red, green, blue); glBindFramebuffer(GL_FRAMEBUFFER, frames[0])
    glClearColor(0, 0, 0, 1); glClearDepthf(0.5f); glClearStencil(0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
    DRAWN(0.5f, 1, 0, 0); SEEN("behind the depth of its own", one, one, 0, 0, 0); DRAWN(-0.5f, 1, 0, 0); SEEN("in front of it", one, one, 255, 0, 0); glDisable(GL_DEPTH_TEST);
    glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, size / 2, size); DRAWN(-0.5f, 1, 0, 0); glDisable(GL_SCISSOR_TEST); glStencilFunc(GL_EQUAL, 1, 255); DRAWN(-0.5f, 0, 1, 0); SEEN("where the stencil is", one, one, 0, 255, 0); SEEN("where it is not", other, one, 255, 0, 0);
    glEnable(GL_DEPTH_TEST); DRAWN(0, 0, 0, 1); SEEN("both, behind", one, one, 0, 255, 0); DRAWN(-0.75f, 0, 0, 1); SEEN("both, in front", one, one, 0, 0, 255); SEEN("and outside", other, one, 255, 0, 0); glDisable(GL_STENCIL_TEST); DRAWN(-0.6f, 1, 1, 1); SEEN("the depth afterwards", one, one, 0, 0, 255); SEEN("and beside it", other, one, 255, 255, 255);
    // Both change in one drawing, and then each is asked alone. Behind: 1 more, in front: 5.
    glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 5, 255); glStencilOp(GL_KEEP, GL_INCR, GL_REPLACE); DRAWN(-0.7f, 1, 1, 0); SEEN("only in front", other, other, 255, 255, 0); SEEN("not behind", one, other, 0, 0, 255); glDisable(GL_DEPTH_TEST); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 2, 255); DRAWN(0, 0, 1, 1); SEEN("1 more", one, other, 0, 255, 255); SEEN("not there", other, other, 255, 255, 0); glStencilFunc(GL_EQUAL, 5, 255); DRAWN(0, 1, 0, 1); SEEN("5", other, other, 255, 0, 255); SEEN("and not there", one, other, 0, 255, 255);
    // One of them is cleared between two that use both.
    glEnable(GL_DEPTH_TEST); glClearStencil(3); glClear(GL_STENCIL_BUFFER_BIT); glStencilFunc(GL_EQUAL, 3, 255); DRAWN(-0.72f, 0.2f, 0.2f, 0.2f); SEEN("after a clear", other, one, 51, 51, 51); SEEN("its depth is still there", one, one, 0, 255, 255); glClear(GL_DEPTH_BUFFER_BIT); DRAWN(-0.1f, 0.4f, 0.4f, 0.4f); SEEN("the depth cleared", one, one, 102, 102, 102); glStencilFunc(GL_EQUAL, 2, 255); DRAWN(-0.9f, 1, 0, 0); SEEN("the stencil still there", other, other, 102, 102, 102);
    glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST); glClearDepthf(1); glClearStencil(0); glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(2, frames); glDeleteRenderbuffers(4, pictures); glDeleteBuffers(1, &buffer); glDeleteProgram(program); glViewport(0, 0, SIDE, SIDE); failed("depths apart", 0);
}
static void useDepthsApart(void) { useDepthsOf(SIDE, 0); useDepthsOf(SIDE, 4); useDepthsOf(201, 0); useDepthsOf(320, 4); }
#else
static void useOddCorners(void) {}
static void useDepthsApart(void) {}
#endif

static void useTheRest(void) {
    // What corners give to a buffer, with uniforms from another.
    static const char *const varyings[] = { "sum" };
    GLuint program = programOf("in vec2 place; out float sum; layout(std140) uniform More { float first; vec2 list[2]; }; void main() { sum = place.x + place.y * 10.0 + first + list[1].y + float(gl_InstanceID) * 100.0; gl_Position = vec4(0.0); }", "out vec4 o; void main() { o = vec4(1.0); }", 1, varyings), buffers[3], transform, query;
    const float places[] = { 1, 2, 3, 4 }, more[12] = { 1000, 0, 0, 0, 1, 2, 0, 0, 3, 4000 };
    glGenBuffers(3, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof places, places, GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL); glBindBuffer(GL_ARRAY_BUFFER, 0);
    GLint value; GLuint block = glGetUniformBlockIndex(program, "More"); glUniformBlockBinding(program, block, 3); glGetActiveUniformBlockiv(program, block, GL_UNIFORM_BLOCK_DATA_SIZE, &value); isSo("a block", value, 48); isSo("no such block", (long)glGetUniformBlockIndex(program, "Less"), (long)GL_INVALID_INDEX);
    glBindBufferBase(GL_UNIFORM_BUFFER, 3, buffers[1]); glBufferData(GL_UNIFORM_BUFFER, sizeof more, more, GL_DYNAMIC_DRAW); glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 3, &value); isSo("where it is", value, (long)buffers[1]);
    glGenTransformFeedbacks(1, &transform); glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, transform); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]); glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 16, NULL, GL_STREAM_READ); glGenQueries(1, &query);
    glEnable(GL_RASTERIZER_DISCARD); glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, query); glBeginTransformFeedback(GL_POINTS); glDrawArraysInstanced(GL_POINTS, 0, 2, 2); glDrawArrays(GL_TRIANGLES, 0, 3); failed("another shape", GL_INVALID_OPERATION); glEndTransformFeedback(); glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN); glDisable(GL_RASTERIZER_DISCARD);
    GLuint count = 77; glGetQueryObjectuiv(query, GL_QUERY_RESULT, &count); isSo("points", count, 4);
    const float *sums = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 16, GL_MAP_READ_BIT); if (sums) for (int index = 0; index < 4; index++) isSo("a sum", (long)sums[index], (long[]){ 5021, 5043, 5121, 5143 }[index]); else printf("DIFF nothing is mapped\n"); glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0); glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0); glDeleteTransformFeedbacks(1, &transform); glDeleteQueries(1, &query); glDeleteBuffers(3, buffers); glDeleteProgram(program); failed("transform feedback", 0);

    // Whether something was seen; what is set.
    GLuint buffer = square(); program = programOf(plain, "out vec4 o; void main() { o = vec4(1.0, 0.0, 0.0, 0.25); }", 0, NULL); glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glGenQueries(1, &query); glBeginQuery(GL_ANY_SAMPLES_PASSED, query); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glEndQuery(GL_ANY_SAMPLES_PASSED); glGetQueryObjectuiv(query, GL_QUERY_RESULT, &count); isSo("it was seen", count, 1); glDeleteQueries(1, &query);
    glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDisable(GL_BLEND); seen("seen through", 9, 9, 64, 191, 0); isSo("how", stateOf(GL_BLEND_DST_ALPHA), GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 1, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 16, SIDE); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDisable(GL_SCISSOR_TEST); glClear(GL_COLOR_BUFFER_BIT); glStencilFunc(GL_EQUAL, 1, 255); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); glDisable(GL_STENCIL_TEST); seen("through a stencil", 9, 9, 255, 0, 0); seen("and outside of it", 25, 9, 0, 255, 0);
    GLint area[4]; glViewport(1, 2, 3, 4); glGetIntegerv(GL_VIEWPORT, area); isSo("four numbers", area[0] * 1000 + area[1] * 100 + area[2] * 10 + area[3], 1234); GLfloat color[4]; glGetFloatv(GL_COLOR_CLEAR_VALUE, color); isSo("floats of it", color[0] == 0 && color[1] == 1, 1); GLboolean masks[4]; glColorMask(1, 0, 1, 0); glGetBooleanv(GL_COLOR_WRITEMASK, masks); isSo("truths", masks[0] * 1000 + masks[1] * 100 + masks[2] * 10 + masks[3], 1010); glColorMask(1, 1, 1, 1);
    isSo("the version", stateOf(GL_MAJOR_VERSION), 3); isSo("in words", !strncmp((const char *)glGetString(GL_VERSION), "OpenGL ES 3.", 12), 1); isSo("samplers enough", stateOf(GL_MAX_TEXTURE_IMAGE_UNITS) >= 16 && stateOf(GL_MAX_VERTEX_ATTRIBS) >= 16 && stateOf(GL_NUM_EXTENSIONS) > 0, 1); failed("what is set", 0); glGetIntegerv(0x1234, area); failed("no such number", GL_INVALID_ENUM);
    glVertexAttrib3f(2, 1, 2, 3); glGetVertexAttribfv(2, GL_CURRENT_VERTEX_ATTRIB, color); isSo("a fixed one", (long)(color[0] * 1000 + color[1] * 100 + color[2] * 10 + color[3]), 1231);
    GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); GLenum how = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000); isSo("a fence", how == GL_ALREADY_SIGNALED || how == GL_CONDITION_SATISFIED, 1); glDeleteSync(sync); glDeleteBuffers(1, &buffer); glDeleteProgram(program); failed("the rest", 0);
}

static void makeAndForget(void) { // no name lasts longer than its thing, and memory comes back
    static unsigned char pixels[256 * 256 * 4];
    for (int turn = 0; turn < 300; turn++) {
        GLuint texture, buffer; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glGenBuffers(1, &buffer); glBindBuffer(GL_ARRAY_BUFFER, buffer); glBufferData(GL_ARRAY_BUFFER, sizeof pixels, pixels, GL_STATIC_DRAW); glDeleteTextures(1, &texture); glDeleteBuffers(1, &buffer);
    }
    isSo("nothing is bound", stateOf(GL_TEXTURE_BINDING_2D) + stateOf(GL_ARRAY_BUFFER_BINDING), 0); failed("many things", 0);
}

static void useAll(void) { drawPlainly(); breakStrips(); useTextures(); useOwnMemory(); useOddCorners(); useDepthsApart(); useTheRest(); makeAndForget(); }

int main(void) {
#ifdef USES_ANGLE
    openAngle(SIDE, SIDE, 0);
    useAll();
#else
    glClear(GL_COLOR_BUFFER_BIT); isSo("nothing without a space", (long)glGetError(), 0);
    Space *space = createSpace(SIDE / 2, SIDE / 2, 2, SpaceDepth | SpaceStencil), *smooth = createSpace(20, 10, 1, SpaceSmooth | SpaceSeeThrough);
    if (!space || !smooth) { printf("DIFF there is no space\n"); return 1; }
    printf("%s\n", (const char *)glGetString(GL_RENDERER));
    useSpace(space); useAll();
    // The picture is upside down from the numbers of gl: the first row of a surface is the highest.
    glViewport(0, 0, SIDE, SIDE); glClearColor(1, 0, 0, 0.5f); glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 4, 4); glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST);
    const Surface *surface = showSpace(space); isSo("its size", surface->width * 100 + surface->scale, 1602); isSo("its top", pixelOf(surface, 0), 0xFFFF0000L); isSo("its bottom", pixelOf(surface, SIDE * (SIDE - 1)), 0xFF0000FFL); isSo("further up", pixelOf(surface, SIDE * (SIDE - 5)), 0xFFFF0000L);
    glEnable(GL_SCISSOR_TEST); glScissor(8, 8, 2, 2); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST); isSo("the next one began empty", pixelOf(showSpace(space), 0), 0xFF000000L); isSo("the same again", pixelOf(showSpace(space), SIDE * (SIDE - 9) + 8), 0xFF0000FFL);
    isSo("another size", sizeSpace(space, 50, 20, 1), 1); glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT); surface = showSpace(space); isSo("it is that large", surface->width * 100 + surface->height, 5020); isSo("and green", pixelOf(surface, 50 * 20 - 1), 0xFF00FF00L);
    isSo("one that is too large", sizeSpace(space, 30000, 30000, 1), 0); isSo("it stays", space && showSpace(space)->width == 50, 1); glClear(GL_COLOR_BUFFER_BIT); seen("and draws", 49, 19, 0, 255, 0);
    useSpace(smooth); isSo("the other has nothing of it", glIsBuffer(1) + stateOf(GL_CURRENT_PROGRAM), 0); glClearColor(0.5f, 0, 0, 0.5f); glClear(GL_COLOR_BUFFER_BIT); isSo("with alpha", pixelOf(showSpace(smooth), 7), 0x80800000L); isSo("samples of it", stateOf(GL_SAMPLES), 4);
    releaseSpace(space); releaseSpace(smooth); glClear(GL_COLOR_BUFFER_BIT); isSo("nothing any more", (long)glGetError(), 0);
#endif
    printf("space done\n");
    return 0;
}
