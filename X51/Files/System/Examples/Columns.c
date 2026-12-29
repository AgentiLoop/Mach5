// Drawing in space with Facet3D, X51's own way to: a flight between columns, with a game controller or the arrow keys. In a Terminal:
//   cd /Home; cp /System/Examples/Columns.c .; cc Columns.c; ./Columns &
// One thread flies and says what is to be seen, as an emulator would; Facet3D draws it in another; and the window shows the newest
// picture. How it is used is in /System/Compiler/Headers/Facet3D.h.
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include "Toolkit.h"
#include "Facet3D.h"

#define COLUMNS 600
#define FIELD 60.0f                     // it goes on for ever, as it begins again after so far
typedef struct { float x, y, z; uint8_t color[4]; } Corner;
typedef struct { float place[4], turn[4], shape[4]; } Eye;

static Facet3D *space;
static F3State state;
static Window *window;
static volatile int wide = 640, high = 400, scale = 1; // the window's, as of when it was drawn last
static volatile uint32_t heldKeys;      // as the buttons of a controller from X51ButtonUp on

static const char corners[] = "#version 300 es\n"
    "layout(location = 0) in vec3 place; layout(location = 1) in vec4 color; layout(std140) uniform Eye { vec4 at; vec4 turn; vec4 shape; };\n"
    "out vec4 shade; void main() {\n"
    "    vec3 p = place - at.xyz; p.xz = mod(p.xz + 30.0, 60.0) - 30.0;\n"
    "    p.xz = vec2(p.x * turn.x + p.z * turn.y, p.z * turn.x - p.x * turn.y); p.xy = vec2(p.x * turn.z + p.y * turn.w, p.y * turn.z - p.x * turn.w);\n"
    "    shade = vec4(mix(color.rgb, vec3(0.10, 0.14, 0.20), clamp(p.z / 28.0, 0.0, 1.0)), 1.0);\n"
    "    gl_Position = vec4(p.x * shape.x, p.y * shape.y, p.z * 1.01 - 0.2, p.z);\n"
    "}\n";
static const char pixels[] = "#version 300 es\nprecision highp float; in vec4 shade; out vec4 o; void main() { o = shade; }\n";

// Every column has places that lie together, so that none is torn where the field begins again: its middle is what counts.
static void addColumn(Corner *to, float x, float z, float wide, float high, const uint8_t *color) {
    static const int order[6] = { 0, 1, 2, 2, 1, 3 };
    for (int side = 0; side < 4; side++) for (int corner = 0; corner < 6; corner++) {
        int own = (side + (order[corner] & 1)) & 3, isHigh = order[corner] >> 1, light = side == 0 ? 255 : side == 2 ? 120 : 190;
        *to++ = (Corner){ x + (own == 1 || own == 2 ? wide : -wide), isHigh ? high : -2, z + (own > 1 ? wide : -wide), { (uint8_t)(color[0] * light / 255), (uint8_t)(color[1] * light / 255), (uint8_t)(color[2] * light / 255), 255 } };
    }
}

static void *fly(void *nothing) {
    static const uint8_t colors[4][3] = { { 240, 120, 90 }, { 250, 190, 80 }, { 90, 190, 200 }, { 130, 130, 240 } };
    float x = 0, z = 0, way = 0, lean = 0, pace = 0.12f;
    int32_t turned = 0;
    uint32_t known = 0;
    for (;;) {
        struct X51Controller controllers[X51_CONTROLLER_LIMIT];
        int count = window->isFocused ? x51ReadControllers(controllers, X51_CONTROLLER_LIMIT) : 0;
        uint32_t held = heldKeys;
        float turn = 0;
        for (int index = 0; index < count; index++) { // the first pad or lever; or a spinner that was turned
            const struct X51Controller *one = &controllers[index];
            if (one->kind == X51ControllerPad || one->kind == X51ControllerStick) { held |= x51ControllerDirections(one) >> X51ButtonUp; turn = (float)one->axes[X51AxisLeftX] / 32767; if (turn < 0.15f && turn > -0.15f) turn = 0; pace += (float)(one->axes[X51AxisRightTrigger] - one->axes[X51AxisLeftTrigger]) / 32767 * 0.004f; break; }
            if (one->kind == X51ControllerPointer && one->number == known) { way += (float)(one->turned[0] - turned) * 0.004f; turned = one->turned[0]; }
            else if (one->kind == X51ControllerPointer && !known) { known = one->number; turned = one->turned[0]; }
        }
        if (held & 4) turn = -1;
        if (held & 8) turn = 1;
        if (held & 1) pace += 0.003f;
        if (held & 2) pace -= 0.003f;
        pace = pace < 0.02f ? 0.02f : pace > 0.5f ? 0.5f : pace;
        way += turn * 0.03f; lean += (turn * 0.35f - lean) * 0.1f;
        x += (float)sin(way) * pace; z += (float)cos(way) * pace;

        // Nothing here knows how fast the monitor is: f3HandOver waits when two pictures are not drawn yet, and the window for the next one.
        int width = wide, height = high;
        f3Resize(space, width, height, scale);
        f3Target(space, &(F3Target){ .clears = F3ClearColor | F3ClearDepth, .clearColor = { 0.10f, 0.14f, 0.20f, 1 }, .depth = 1 });
        const Eye eye = { { x, 0, z, 0 }, { (float)cos(-way), (float)sin(-way), (float)cos(lean), (float)sin(lean) }, { 1.6f * (float)height / (float)width, 1.6f, 0, 0 } };
        uint32_t random = 7;
        for (int index = 0; index < COLUMNS; index++) { // said one by one, as an emulator hears of them; it becomes one draw
            uint32_t first;
            random = random * 1103515245 + 12345;
            float across = (float)(random >> 8 & 1023) * FIELD / 1024, along = (float)(random >> 18 & 1023) * FIELD / 1024;
            Corner *to = f3Stream(space, 24, sizeof *to, &first);
            if (!to) break;
            addColumn(to, across, along, 0.12f, 0.5f + (float)(random >> 5 & 7) * 0.35f, colors[random >> 28 & 3]);
            f3Draw(space, &(F3Draw){ .state = state, .streams = { F3StreamBuffer }, .first = first, .count = 24, .blocks = { &eye } });
        }
        f3HandOver(space);
        x51Sleep(16);
    }
    return nothing;
}

static void draw(Window *shown) {
    wide = shown->width; high = shown->height; scale = shown->surface.scale;
    const Surface *newest = f3Show(space, 0);
    fill(&shown->surface, 0, 0, shown->width, shown->height, 0xFF1A2433);
    if (newest) placeSurface(X51DrawCopy, newest, &shown->surface, 0, 0);
    shown->isAnimating = 1;
}
static uint32_t bitOf(uint32_t usage) { return usage == 0x52 ? 1 : usage == 0x51 ? 2 : usage == 0x50 ? 4 : usage == 0x4F ? 8 : 0; }
static void press(Window *shown, uint32_t usage, uint32_t modifiers) { heldKeys |= bitOf(usage); }
static void release(Window *shown, uint32_t usage) { heldKeys &= ~bitOf(usage); }

int main(void) {
    char problem[300];
    pthread_t thread;
    startApplication("Columns");
    window = createWindow("Columns", 640, 400, WindowStyleResizable);
    space = f3Open(wide, high, scale, F3Smooth);
    if (!space) { fprintf(stderr, "Columns: this computer has no GPU that X51 knows\n"); return 1; }
    F3Program program = f3MakeProgram(space, &(F3ProgramDescription){ .corners = corners, .pixels = pixels, .blocks = { "Eye" } }, problem, sizeof problem);
    if (!program) { fprintf(stderr, "Columns: %s\n", problem); return 1; }
    state = f3MakeState(space, &(F3StateDescription){ .program = program, .attributes = { { .location = 0, .size = 3, .kind = F3Float }, { .location = 1, .size = 4, .isNormal = 1, .kind = F3UnsignedByte, .offset = 12 } },
        .attributeCount = 2, .streams = { { sizeof(Corner) } }, .depthTest = F3Less, .writesDepth = 1 });
    window->draw = draw; window->keyPressed = press; window->keyReleased = release;
    pthread_create(&thread, NULL, fly, NULL);
    runApplication();
    return 0;
}
