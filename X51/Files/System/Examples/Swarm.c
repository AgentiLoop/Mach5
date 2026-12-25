// Calculating in space: 20000 sparks that follow the pointer. In a Terminal:
//   cd /Home; cp /System/Examples/Swarm.c .; cc Swarm.c; ./Swarm &
// A compute shader moves them all at once, in a buffer that the corners are then drawn from. What there is for that
// besides OpenGL ES 3.0 is in /System/Compiler/Headers/GLES3/gl31.h.
#include <stdio.h>
#include <stdlib.h>
#include "Toolkit.h"
#include "Space.h"
#include <GLES3/gl31.h>

#define SPARKS 20032            // 313 groups of 64

static Space *space;
static GLuint moving, drawing;
static GLint aimPlace, ratioPlace;
static float aim[2] = { 0.3f, 0.2f };

static const char steps[] = "#version 310 es\n"
    "layout(local_size_x = 64) in; precision highp float;\n"
    "struct Spark { vec2 place, speed; };\n"
    "layout(std430, binding = 0) buffer Sparks { Spark sparks[]; };\n"
    "uniform vec2 aim;\n"
    "void main() {\n"
    "    uint me = gl_GlobalInvocationID.x;\n"
    "    vec2 way = aim - sparks[me].place;\n"
    "    vec2 speed = sparks[me].speed * 0.985 + way * 0.0012 / (dot(way, way) + 0.05);\n"
    "    sparks[me].speed = speed;\n"
    "    sparks[me].place += speed;\n"
    "}\n";
static const char corners[] = "#version 310 es\n"
    "layout(location = 0) in vec4 spark; uniform float ratio; out vec3 color;\n"
    "void main() {\n"
    "    float fast = min(length(spark.zw) * 45.0, 1.0);\n"
    "    color = mix(vec3(0.1, 0.25, 0.6), vec3(0.9, 0.5, 0.2), fast) * 0.6;\n"
    "    gl_Position = vec4(spark.x / ratio, spark.y, 0.0, 1.0);\n"
    "    gl_PointSize = 2.0;\n"
    "}\n";
static const char pixels[] = "#version 310 es\n"
    "precision highp float; in vec3 color; out vec4 result; void main() { result = vec4(color, 1.0); }\n";

static void addShader(GLuint program, GLenum kind, const char *text) {
    GLuint shader = glCreateShader(kind);
    GLint isRight;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &isRight);
    if (!isRight) { char problem[300]; glGetShaderInfoLog(shader, sizeof problem, NULL, problem); fprintf(stderr, "Swarm: %s\n", problem); }
    glAttachShader(program, shader);
    glDeleteShader(shader);
}

static void prepare(void) {
    static float sparks[SPARKS][4];
    GLuint buffer, array;
    for (int index = 0; index < SPARKS; index++) for (int axis = 0; axis < 2; axis++) sparks[index][axis] = (float)(rand() % 2000) / 1000 - 1;
    moving = glCreateProgram();
    addShader(moving, GL_COMPUTE_SHADER, steps);
    glLinkProgram(moving);
    aimPlace = glGetUniformLocation(moving, "aim");
    drawing = glCreateProgram();
    addShader(drawing, GL_VERTEX_SHADER, corners);
    addShader(drawing, GL_FRAGMENT_SHADER, pixels);
    glLinkProgram(drawing);
    ratioPlace = glGetUniformLocation(drawing, "ratio");
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof sparks, sparks, GL_DYNAMIC_COPY);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);          // the same one
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);                    // where many are it is bright
}

static void drawSwarm(Window *window) {
    window->isAnimating = 1;
    if (!space) return;
    glUseProgram(moving);
    glUniform2f(aimPlace, aim[0], aim[1]);
    glDispatchCompute(SPARKS / 64, 1, 1);
    glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
    glUseProgram(drawing);
    glUniform1f(ratioPlace, (float)window->width / (float)window->height);
    glViewport(0, 0, window->width * window->surface.scale, window->height * window->surface.scale);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, SPARKS);
    placeSurface(X51DrawCopy, showSpace(space), &window->surface, 0, 0);
}

static void sizeSwarm(Window *window) {
    if (space) { sizeSpace(space, window->width, window->height, window->surface.scale); return; }
    space = createSpace(window->width, window->height, window->surface.scale, 0);
    if (space) prepare(); else fprintf(stderr, "Swarm: there is no memory for it\n");
}

static void aimAt(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    aim[0] = (float)(2 * x - window->width) / (float)window->height;
    aim[1] = 1 - 2 * (float)y / (float)window->height;
}

int main(void) {
    startApplication(NULL);
    Window *window = createWindow("Swarm", 420, 320, WindowStyleResizable);
    window->draw = drawSwarm;
    window->resized = sizeSwarm;
    window->pointerEvent = aimAt;
    Menu *menu = createMainMenu("Swarm", "Sparks that follow the pointer.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    runApplication();
    return 0;
}
