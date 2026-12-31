// The M1's GPU, one thing more at a time: after one that hangs there is no other. What was to be seen is said each time.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GLES3/gl3.h>
#include "Space.h"

static int side = 256;
static GLuint made(GLenum kind, const char *text) { GLuint shader = glCreateShader(kind); GLint ok; char problem[300]; glShaderSource(shader, 1, &text, NULL); glCompileShader(shader); glGetShaderiv(shader, GL_COMPILE_STATUS, &ok); if (!ok) { glGetShaderInfoLog(shader, 300, NULL, problem); printf("DIFF %s\n", problem); } return shader; }
static GLuint target(GLenum color, GLenum depth) {
    GLuint buffer, stores[2];
    glGenFramebuffers(1, &buffer); glBindFramebuffer(GL_FRAMEBUFFER, buffer); glGenRenderbuffers(2, stores);
    glBindRenderbuffer(GL_RENDERBUFFER, stores[0]); glRenderbufferStorage(GL_RENDERBUFFER, color, side, side); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, stores[0]);
    if (depth) { glBindRenderbuffer(GL_RENDERBUFFER, stores[1]); glRenderbufferStorage(GL_RENDERBUFFER, depth, side, side); glFramebufferRenderbuffer(GL_FRAMEBUFFER, depth == GL_DEPTH24_STENCIL8 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, stores[1]); }
    glViewport(0, 0, side, side);
    return buffer;
}
static void look(const char *name, int inside, int outside) { // red at two places
    unsigned char one[4] = { 9, 9, 9, 9 }, other[4] = { 9, 9, 9, 9 };
    glReadPixels(side / 4, side / 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, one); glReadPixels(side - 2, side - 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, other);
    printf("%s %s: %d %d %d %d and %d %d %d %d\n", abs(one[0] - inside) > 2 || abs(other[0] - outside) > 2 ? "DIFF" : "right", name, one[0], one[1], one[2], one[3], other[0], other[1], other[2], other[3]); fflush(stdout);
}
int main(void) {
    static const float corners[] = { -1, -1, 1, -1, -1, 1 };
    static const unsigned short shorts[] = { 0, 1, 2, 0 };
    static const unsigned char bytes[] = { 0, 1, 2, 0 };
    Space *space = createSpace(64, 64, 1, 0);
    if (!space) { printf("DIFF there is no space\n"); return 1; }
    useSpace(space);
    printf("%s\n", (const char *)glGetString(GL_RENDERER));
    GLuint program = glCreateProgram(), buffers[3], array;
    glAttachShader(program, made(GL_VERTEX_SHADER, "#version 300 es\nin vec2 place; uniform float z; void main() { gl_Position = vec4(place, z, 1.0); }"));
    glAttachShader(program, made(GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float; uniform vec4 c; out vec4 o; void main() { o = c; }"));
    glBindAttribLocation(program, 0, "place"); glLinkProgram(program); glUseProgram(program);
    GLint c = glGetUniformLocation(program, "c"), z = glGetUniformLocation(program, "z");
    glGenVertexArrays(1, &array); glBindVertexArray(array); glGenBuffers(3, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW); glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, 0);
    #define DRAW(red) (glUniform4f(c, (red) / 255.0f, 1, 0, 1), glDrawArrays(GL_TRIANGLES, 0, 3))
    glClearColor(0.2f, 0, 0, 1);
    target(GL_RGBA8, 0); glClear(GL_COLOR_BUFFER_BIT); look("clear", 51, 51);
    DRAW(200); look("a triangle on what was there", 200, 51);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof shorts, shorts, GL_STATIC_DRAW);
    glUniform4f(c, 0.4f, 0, 0, 1); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0); look("by shorts", 102, 51);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[2]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW);
    glUniform4f(c, 0.6f, 0, 0, 1); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_BYTE, 0); look("by bytes", 153, 51);
    side = 32; target(GL_RGBA8, 0); glClear(GL_COLOR_BUFFER_BIT); DRAW(100); look("a small one", 100, 51);
    side = 100; target(GL_RGBA8, 0); glClear(GL_COLOR_BUFFER_BIT); DRAW(110); look("an uneven one", 110, 51);
    side = 256; target(GL_RGBA16F, 0); glClear(GL_COLOR_BUFFER_BIT); DRAW(100); { float four[4] = { 0 }; glReadPixels(64, 64, 1, 1, GL_RGBA, GL_FLOAT, four); printf("halves: %d in thousandths, 392 wanted\n", (int)(four[0] * 1000)); fflush(stdout); }
    { const float color[4] = { 4, -2, 0.5f, 1 }; float four[4] = { 0 }; glClearBufferfv(GL_COLOR, 0, color); glReadPixels(3, 3, 1, 1, GL_RGBA, GL_FLOAT, four); printf("cleared: %d %d %d %d in thousandths, 4000 -2000 500 1000 wanted\n", (int)(four[0] * 1000), (int)(four[1] * 1000), (int)(four[2] * 1000), (int)(four[3] * 1000)); }
    { const float color[4] = { 4, -2, 0.5f, 1 }; float four[4] = { 0 }; GLuint frame, deep; side = 32; glGenFramebuffers(1, &frame); glBindFramebuffer(GL_FRAMEBUFFER, frame); glGenTextures(1, &deep); glBindTexture(GL_TEXTURE_2D, deep); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, 32, 32); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, deep, 0);
      glClearBufferfv(GL_COLOR, 0, color); glReadPixels(3, 3, 1, 1, GL_RGBA, GL_FLOAT, four); printf("a small texture: %d %d %d %d\n", (int)(four[0] * 1000), (int)(four[1] * 1000), (int)(four[2] * 1000), (int)(four[3] * 1000)); side = 256; }
    target(GL_RGBA8, 0); glClear(GL_COLOR_BUFFER_BIT); DRAW(100); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); DRAW(50); glDisable(GL_BLEND); look("blended", 150, 51);
    glColorMask(0, 1, 0, 1); DRAW(20); glColorMask(1, 1, 1, 1); look("without red", 150, 51);
    glEnable(GL_DEPTH_TEST);
    for (int big = 0; big < 3; big++) for (int kind = 0; kind < 2; kind++) {
        char name[60]; side = big == 0 ? 256 : big == 1 ? 32 : 300;
        target(GL_RGBA8, kind ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24); snprintf(name, sizeof name, "%s, %d", kind ? "depth and stencil" : "depth", side);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT); glUniform1f(z, 0); DRAW(100); glUniform1f(z, 0.5f); DRAW(200); look(name, 100, 51);
        glUniform1f(z, 0.2f); DRAW(210); look("behind what was stored", 100, 51); glUniform1f(z, -0.2f); DRAW(220); look("before it", 220, 51);
    }
    printf("agxsteps done\n");
    return 0;
}
