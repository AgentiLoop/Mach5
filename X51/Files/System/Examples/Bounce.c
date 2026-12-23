// A program with a window: a ball that bounces in it. In a Terminal:
//   cd /Home; cp /System/Examples/Bounce.c .; cc Bounce.c; ./Bounce &
// What a window can do is in /System/Compiler/Headers/Toolkit.h, and drawing in Drawing.h beside it.
#include "Toolkit.h"

#define BALL 28

static double x = 40, y = 30, speedX = 2.5, speedY = 0;
static int isResting;

static void drawBall(Window *window) {
    const Surface *surface = &window->surface;
    int floorY = window->height - 24;
    if (!isResting) {
        speedY += 0.35;
        x += speedX;
        y += speedY;
        if (x < 0 || x + BALL > window->width) { speedX = -speedX; x = x < 0 ? 0 : window->width - BALL; }
        if (y + BALL > floorY) { y = floorY - BALL; speedY = -speedY * 0.97; }
    }
    window->isAnimating = !isResting;
    fill(surface, 0, 0, window->width, window->height, COLOR_PAPER);
    fill(surface, 0, floorY, window->width, 1, COLOR_EDGE);
    drawText(&smallFont, surface, 8, floorY + 4, "Click to stop and go", COLOR_INK_QUIET);
    fill(surface, (int)x, (int)y, BALL, BALL, COLOR_ACCENT)->cornerRadius = BALL / 2;
}

static void stopOrGo(Window *window, enum WindowMessageKind kind, int pointerX, int pointerY, uint32_t button) {
    if (kind != WindowButtonDown) return;
    isResting = !isResting;
    redrawWindow(window);
}

int main(void) {
    startApplication(NULL);
    Window *window = createWindow("Bounce", 320, 220, WindowStyleResizable);
    window->draw = drawBall;
    window->pointerEvent = stopOrGo;
    Menu *menu = createMainMenu("Bounce", "A ball in a window.");
    addMenuItem(menu, "Quit", 'q', quitProgram);
    showMainMenu(menu);
    runApplication();
    return 0;
}
