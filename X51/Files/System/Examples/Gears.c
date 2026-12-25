// Desktop OpenGL as programs used it for many years: three gears, with lists, matrices and a light, and no shader at all.
// In a Terminal:
//   cd /Home; cp /System/Examples/Gears.c .; cc Gears.c; ./Gears &
// What there is of it is in /System/Compiler/Headers/GL/gl.h.
#include <math.h>
#include <stdio.h>
#include "Toolkit.h"
#include "Space.h"
#include <GL/gl.h>

#define PI 3.14159265358979

static Space *space;
static GLuint gears[3];
static double angle, across = 20, down = 20;
static int isHeld, heldX, heldY;

// A ring from `inner` to `outer` with teeth around it, `wide` in the direction of its axis.
static void makeGear(double inner, double outer, double wide, int teeth, double deep) {
    double low = outer - deep / 2, high = outer + deep / 2, step = 2 * PI / teeth, half = wide / 2;
    for (int side = 1; side >= -1; side -= 2) {
        glNormal3f(0, 0, side);
        glBegin(GL_QUAD_STRIP);
        for (int part = 0; part <= teeth * 2; part++) { // seen from outside the corners go round to the left
            double a = part * step / 2 * side;
            glVertex3d(inner * cos(a), inner * sin(a), half * side);
            glVertex3d(low * cos(a), low * sin(a), half * side);
        }
        glEnd();
        glBegin(GL_QUADS);
        for (int tooth = 0; tooth < teeth; tooth++) {
            double a = tooth * step;
            const double corners[4][2] = { { low, 0 }, { high, 0.125 }, { high, 0.375 }, { low, 0.5 } };
            for (int corner = 0; corner < 4; corner++) { const double *own = corners[side > 0 ? corner : 3 - corner]; glVertex3d(own[0] * cos(a + own[1] * step), own[0] * sin(a + own[1] * step), half * side); }
        }
        glEnd();
    }
    glShadeModel(GL_FLAT);
    glBegin(GL_QUADS);
    for (int tooth = 0; tooth < teeth; tooth++) for (int part = 0; part < 4; part++) { // around the teeth
        static const double turns[5] = { 0, 0.125, 0.375, 0.5, 1 };
        double a = (tooth + turns[part]) * step, b = (tooth + turns[part + 1]) * step, from = part == 1 || part == 2 ? high : low, to = part < 2 ? high : low;
        double x1 = from * cos(a), y1 = from * sin(a), x2 = to * cos(b), y2 = to * sin(b), length = hypot(x2 - x1, y2 - y1);
        glNormal3d((y2 - y1) / length, (x1 - x2) / length, 0);
        glVertex3d(x1, y1, half); glVertex3d(x1, y1, -half); glVertex3d(x2, y2, -half); glVertex3d(x2, y2, half);
    }
    glEnd();
    glShadeModel(GL_SMOOTH);
    glBegin(GL_QUAD_STRIP);
    for (int part = 0; part <= teeth; part++) { // the hole
        double a = part * step;
        glNormal3d(-cos(a), -sin(a), 0);
        glVertex3d(inner * cos(a), inner * sin(a), -half);
        glVertex3d(inner * cos(a), inner * sin(a), half);
    }
    glEnd();
}

static void prepare(void) {
    static const float light[4] = { 5, 5, 10, 0 }, colors[3][4] = { { 0.8f, 0.15f, 0.1f, 1 }, { 0.1f, 0.7f, 0.25f, 1 }, { 0.2f, 0.35f, 0.95f, 1 } };
    static const struct { double inner, outer, wide; int teeth; } sizes[3] = { { 1, 4, 1, 20 }, { 0.5, 2, 2, 10 }, { 1.3, 2, 0.5, 10 } };
    glLightfv(GL_LIGHT0, GL_POSITION, light);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_NORMALIZE);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glClearColor(0.106f, 0.141f, 0.2f, 1);
    for (int which = 0; which < 3; which++) {
        gears[which] = glGenLists(1);
        glNewList(gears[which], GL_COMPILE);
        glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, colors[which]);
        makeGear(sizes[which].inner, sizes[which].outer, sizes[which].wide, sizes[which].teeth, 0.7);
        glEndList();
    }
}

static void place(int which, double x, double y, double turned) {
    glPushMatrix();
    glTranslated(x, y, 0);
    glRotated(turned, 0, 0, 1);
    glCallList(gears[which]);
    glPopMatrix();
}

static void drawGears(Window *window) {
    if (!isHeld) angle += 1.2;
    window->isAnimating = !isHeld;
    if (!space) return;
    double ratio = (double)window->width / window->height;
    glViewport(0, 0, window->width * window->surface.scale, window->height * window->surface.scale);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-ratio, ratio, -1, 1, 5, 60);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0, 0, -40);
    glRotated(down, 1, 0, 0);
    glRotated(across, 0, 1, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    place(0, -3, -2, angle);
    place(1, 3.1, -2, -2 * angle - 9);
    place(2, -3.1, 4.2, -2 * angle - 25);
    placeSurface(X51DrawCopy, showSpace(space), &window->surface, 0, 0);
}

static void sizeGears(Window *window) {
    if (space) { sizeSpace(space, window->width, window->height, window->surface.scale); return; }
    space = createSpace(window->width, window->height, window->surface.scale, SpaceDepth | SpaceSmooth | SpaceDesktop);
    if (space) prepare(); else fprintf(stderr, "Gears: there is no memory for it\n");
}

static void turnGears(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind == WindowButtonDown) isHeld = 1;
    else if (kind == WindowButtonUp) isHeld = 0;
    else if (isHeld) { across += (x - heldX) * 0.5; down += (y - heldY) * 0.5; }
    else return;
    heldX = x; heldY = y;
    redrawWindow(window);
}

int main(void) {
    startApplication(NULL);
    Window *window = createWindow("Gears", 360, 300, WindowStyleResizable);
    window->draw = drawGears;
    window->resized = sizeGears;
    window->pointerEvent = turnGears;
    Menu *menu = createMainMenu("Gears", "Three gears, with desktop OpenGL.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    runApplication();
    return 0;
}
