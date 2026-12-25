// Drawing in space: a cube that turns, and can be turned with the pointer. In a Terminal:
//   cd /Home; cp /System/Examples/Cube.c .; cc Cube.c; ./Cube &
// It is OpenGL ES 3.0; how the picture comes into the window is in /System/Compiler/Headers/Space.h.
#include <math.h>
#include <stdio.h>
#include "Toolkit.h"
#include "Space.h"
#include <GLES3/gl3.h>

static Space *space;
static GLint turnPlace, ratioPlace;
static double across = 0.6, down = 0.5;
static int isHeld, heldX, heldY;

static const char corners[] = "#version 300 es\n"
    "layout(location = 0) in vec3 place; layout(location = 1) in vec3 way; layout(location = 2) in vec3 color;\n"
    "uniform mat3 turn; uniform float ratio; out vec3 shade;\n"
    "void main() {\n"
    "    vec3 p = turn * place;\n"
    "    float light = max(dot(turn * way, normalize(vec3(0.4, 0.7, 0.9))), 0.0);\n"
    "    shade = color * (0.25 + 0.75 * light);\n"
    "    gl_Position = vec4(p.x * 1.6 / ratio, p.y * 1.6, -p.z * 1.02 + 2.8, 4.0 - p.z);\n"
    "}\n";
static const char pixels[] = "#version 300 es\n"
    "precision highp float; in vec3 shade; out vec4 color;\n"
    "void main() { color = vec4(shade, 1.0); }\n";

static GLuint shaderOf(GLenum kind, const char *text) {
    GLuint shader = glCreateShader(kind);
    GLint isRight;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &isRight);
    if (!isRight) { char problem[300]; glGetShaderInfoLog(shader, sizeof problem, NULL, problem); fprintf(stderr, "Cube: %s\n", problem); }
    return shader;
}

static void prepare(void) {
    static const float colors[6][3] = { { 0.95f, 0.35f, 0.3f }, { 0.95f, 0.7f, 0.25f }, { 0.35f, 0.8f, 0.45f }, { 0.3f, 0.75f, 0.85f }, { 0.35f, 0.5f, 0.95f }, { 0.75f, 0.45f, 0.9f } };
    static const int order[6] = { 0, 1, 2, 2, 1, 3 };
    float all[36][9], *to = all[0];
    for (int side = 0; side < 6; side++) for (int corner = 0; corner < 6; corner++) {
        int axis = side / 2, own = order[corner];
        float sign = side & 1 ? -1 : 1, place[3], way[3] = { 0, 0, 0 };
        way[axis] = place[axis] = sign;
        place[(axis + 1) % 3] = (own & 1 ? 1 : -1) * sign;      // so that all sides go round the same way, seen from outside
        place[(axis + 2) % 3] = own & 2 ? 1 : -1;
        for (int part = 0; part < 3; part++) *to++ = place[part];
        for (int part = 0; part < 3; part++) *to++ = way[part];
        for (int part = 0; part < 3; part++) *to++ = colors[side][part];
    }
    GLuint array, buffer, program = glCreateProgram();
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STATIC_DRAW);
    for (GLuint index = 0; index < 3; index++) {
        glEnableVertexAttribArray(index);
        glVertexAttribPointer(index, 3, GL_FLOAT, GL_FALSE, sizeof all[0], (void *)(index * 3 * sizeof(float)));
    }
    glAttachShader(program, shaderOf(GL_VERTEX_SHADER, corners));
    glAttachShader(program, shaderOf(GL_FRAGMENT_SHADER, pixels));
    glLinkProgram(program);
    glUseProgram(program);
    turnPlace = glGetUniformLocation(program, "turn");
    ratioPlace = glGetUniformLocation(program, "ratio");
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glClearColor(0.106f, 0.141f, 0.2f, 1);
}

static void drawCube(Window *window) {
    if (!isHeld) across += 0.02;
    window->isAnimating = !isHeld;
    if (!space) return;
    float sideways = (float)sin(across), forward = (float)cos(across), up = (float)sin(down), level = (float)cos(down);
    const float turn[9] = { forward, up * sideways, -level * sideways, 0, level, up, sideways, -up * forward, level * forward };
    glViewport(0, 0, window->width * window->surface.scale, window->height * window->surface.scale);
    glUniformMatrix3fv(turnPlace, 1, GL_FALSE, turn);
    glUniform1f(ratioPlace, (float)window->width / (float)window->height);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    placeSurface(X51DrawCopy, showSpace(space), &window->surface, 0, 0);
}

static void sizeCube(Window *window) {
    if (space) { sizeSpace(space, window->width, window->height, window->surface.scale); return; }
    space = createSpace(window->width, window->height, window->surface.scale, SpaceDepth | SpaceSmooth);
    if (space) prepare(); else fprintf(stderr, "Cube: there is no memory for it\n");
}

static void turnCube(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind == WindowButtonDown) isHeld = 1;
    else if (kind == WindowButtonUp) isHeld = 0;
    else if (isHeld) { across += (x - heldX) * 0.01; down += (y - heldY) * 0.01; }
    else return;
    heldX = x; heldY = y;
    redrawWindow(window);
}

int main(void) {
    startApplication(NULL);
    Window *window = createWindow("Cube", 360, 300, WindowStyleResizable);
    window->draw = drawCube;
    window->resized = sizeCube;
    window->pointerEvent = turnCube;
    Menu *menu = createMainMenu("Cube", "A cube, drawn in space.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    runApplication();
    return 0;
}
