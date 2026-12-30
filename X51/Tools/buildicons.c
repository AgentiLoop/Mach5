// Runs on the Mac at build time: draws X51's own icons from simple shapes and writes one
// file for each, for /System/Icons: 'ICON', width, height, then premultiplied 0xAARRGGBB
// pixels, all big-endian words. NAME2x is the same with twice the pixels each way.
//
//   buildicons DIRECTORY
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SIZE 64             // in points, which is what the shapes are in
#define LARGEST_DENSITY 2
#define SAMPLES 5

typedef struct { double red, green, blue, alpha; } Paint;   // not premultiplied, 0 ... 1
typedef double (*Distance)(const double *shape, double x, double y);    // negative inside

static int density = 1;     // pixels to a point
static double picture[SIZE * LARGEST_DENSITY][SIZE * LARGEST_DENSITY][4];                       // premultiplied

static Paint paint(uint32_t color, double alpha) { return (Paint){ (color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0, alpha }; }

// x, y, width, height, corner radius
static double boxDistance(const double *shape, double x, double y) {
    double dx = fabs(x - shape[0] - shape[2] / 2) - shape[2] / 2 + shape[4], dy = fabs(y - shape[1] - shape[3] / 2) - shape[3] / 2 + shape[4];
    return hypot(fmax(dx, 0), fmax(dy, 0)) + fmin(fmax(dx, dy), 0) - shape[4];
}
// from x, y, to x, y, width
static double lineDistance(const double *shape, double x, double y) {
    double dx = shape[2] - shape[0], dy = shape[3] - shape[1], length = dx * dx + dy * dy;
    double along = length > 0 ? fmin(fmax(((x - shape[0]) * dx + (y - shape[1]) * dy) / length, 0), 1) : 0;
    return hypot(x - shape[0] - along * dx, y - shape[1] - along * dy) - shape[4] / 2;
}
// number of corners, then x, y of each
static double polygonDistance(const double *shape, double x, double y) {
    int corners = (int)shape[0], isInside = 0;
    for (int index = 0, last = corners - 1; index < corners; last = index++) {
        const double *a = shape + 1 + index * 2, *b = shape + 1 + last * 2;
        if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) isInside = !isInside;
    }
    return isInside ? -1 : 1;
}
// center x, y, radius, width, half the angle left open at the top
static double ringDistance(const double *shape, double x, double y) {
    double dx = x - shape[0], dy = y - shape[1];
    if (fabs(atan2(dx, -dy)) < shape[4]) {
        double endX = sin(shape[4]) * shape[2], endY = -cos(shape[4]) * shape[2];
        return hypot(fabs(dx) - endX, dy - endY) - shape[3] / 2;
    }
    return fabs(hypot(dx, dy) - shape[2]) - shape[3] / 2;
}

static void draw(Distance distance, const double *shape, Paint top, Paint bottom) {
    for (int row = 0; row < SIZE * density; row++) for (int column = 0; column < SIZE * density; column++) {
        int inside = 0;
        for (int sample = 0; sample < SAMPLES * SAMPLES; sample++)
            inside += distance(shape, (column + (sample % SAMPLES + 0.5) / SAMPLES) / density, (row + (sample / SAMPLES + 0.5) / SAMPLES) / density) <= 0;
        double portion = row / (SIZE * density - 1.0), coverage = inside / (double)(SAMPLES * SAMPLES);
        double alpha = (top.alpha + (bottom.alpha - top.alpha) * portion) * coverage;
        double color[4] = { top.red + (bottom.red - top.red) * portion, top.green + (bottom.green - top.green) * portion, top.blue + (bottom.blue - top.blue) * portion, 1 };
        for (int channel = 0; channel < 4; channel++) picture[row][column][channel] = color[channel] * alpha + picture[row][column][channel] * (1 - alpha);
    }
}

static void box(double x, double y, double width, double height, double radius, Paint top, Paint bottom) { draw(boxDistance, (double[]){ x, y, width, height, radius }, top, bottom); }
static void line(double fromX, double fromY, double toX, double toY, double width, Paint color) { draw(lineDistance, (double[]){ fromX, fromY, toX, toY, width }, color, color); }
static void ring(double x, double y, double radius, double width, double opening, Paint color) { draw(ringDistance, (double[]){ x, y, radius, width, opening }, color, color); }

#define polygon(top, bottom, corners, ...) draw(polygonDistance, (double[]){ corners, __VA_ARGS__ }, top, bottom)

// The tile every program's icon stands on.
static void tile(uint32_t top, uint32_t bottom) {
    memset(picture, 0, sizeof picture);
    box(2, 3, 60, 60, 16, paint(0x000000, 0.45), paint(0x000000, 0.6));
    box(2, 1, 60, 60, 16, paint(0xFFFFFF, 0.55), paint(0x000000, 0.5));
    box(3, 2, 58, 58, 15, paint(top, 1), paint(bottom, 1));
}

static void drawTerminal(void) {
    tile(0x3C4A60, 0x10161F);
    box(9, 11, 46, 40, 6, paint(0x0A1018, 1), paint(0x131C28, 1));
    line(17, 22, 26, 30.5, 4, paint(0x7EE0A1, 1));
    line(26, 30.5, 17, 39, 4, paint(0x7EE0A1, 1));
    line(31, 40, 43, 40, 4, paint(0xE8EDF4, 1));
}

static void drawClock(void) {
    tile(0x5FA8EE, 0x1F4E8C);
    ring(32, 31, 11, 23, 0, paint(0x0B111A, 0.55));
    ring(32, 31, 10.5, 21, 0, paint(0xF6F8FB, 1));
    for (int hour = 0; hour < 12; hour++) {
        double x = sin(hour * M_PI / 6), y = -cos(hour * M_PI / 6), inner = hour % 3 ? 17.5 : 15.5;
        line(32 + x * inner, 31 + y * inner, 32 + x * 19, 31 + y * 19, hour % 3 ? 1.2 : 2.2, paint(0x44536A, 1));
    }
    line(32, 31, 24.5, 26, 3.6, paint(0x1B2433, 1));
    line(32, 31, 40.5, 19.5, 2.6, paint(0x1B2433, 1));
    line(32, 31, 32, 31, 6, paint(0xF2A03A, 1));
}

static void drawMonitor(void) {
    static const int heights[] = { 9, 15, 12, 22, 30, 19, 26 };
    tile(0x2FA58F, 0x10453F);
    box(9, 11, 46, 40, 6, paint(0x08201D, 1), paint(0x0D2B27, 1));
    for (int bar = 0; bar < 7; bar++) box(12.5 + bar * 5.7, 47 - heights[bar], 4.4, heights[bar], 1.6, paint(bar == 4 ? 0xFFD98A : 0xA8FFE9, 1), paint(bar == 4 ? 0xF2A03A : 0x35C9A9, 1));
}

static void drawArcade(void) { // a cabinet's lever and buttons under its monitor
    tile(0xF0B53A, 0x9A3D1E);
    box(13, 9, 38, 26, 5, paint(0x0A1018, 1), paint(0x16203A, 1));
    ring(25, 22, 4.2, 8.4, 0, paint(0xFFE03A, 1));
    polygon(paint(0x0E1628, 1), paint(0x0E1628, 1), 3, 25, 22, 35, 16, 35, 28);
    for (int dot = 0; dot < 3; dot++) ring(35 + dot * 5.5, 22, 0.8, 1.6, 0, paint(0xFFD9C2, 1));
    polygon(paint(0x3A1A12, 1), paint(0x1E0C08, 1), 4, 13, 39, 51, 39, 56, 55, 8, 55);
    line(23, 48, 21, 39, 2.8, paint(0xC9D2DE, 1));
    ring(20.8, 37.6, 2.3, 4.6, 0, paint(0xE8483F, 1));
    ring(37, 47, 1.7, 3.4, 0, paint(0x7EE0A1, 1));
    ring(45, 47, 1.7, 3.4, 0, paint(0x7CC0FF, 1));
}

static void drawGameChanger(void) { // a gamepad
    tile(0xE561A9, 0x561A66);
    for (int side = -1; side <= 1; side += 2) line(32 + side * 14, 32, 32 + side * 18, 44, 15, paint(0x1E0826, 0.5));
    box(9, 20, 46, 24, 12, paint(0x1E0826, 0.5), paint(0x1E0826, 0.5));
    for (int side = -1; side <= 1; side += 2) line(32 + side * 14, 30, 32 + side * 18, 42, 14, paint(0xDCE3EE, 1));
    box(9, 18, 46, 24, 12, paint(0xFFFFFF, 1), paint(0xCBD3E2, 1));
    box(18.2, 22, 5.6, 16, 1.8, paint(0x2B2140, 1), paint(0x2B2140, 1));
    box(13, 27.2, 16, 5.6, 1.8, paint(0x2B2140, 1), paint(0x2B2140, 1));
    ring(43, 24.6, 1.4, 2.8, 0, paint(0xF2A03A, 1));
    ring(43, 35.4, 1.4, 2.8, 0, paint(0x35B98F, 1));
    ring(37.6, 30, 1.4, 2.8, 0, paint(0x4F9BE8, 1));
    ring(48.4, 30, 1.4, 2.8, 0, paint(0xE8483F, 1));
}

static void drawVCS(void) { // a joystick with one button, before the stripes of its time
    static const uint32_t stripes[] = { 0xE8483F, 0xF08A32, 0xF6CF45, 0x58B368, 0x3F86D8 };
    tile(0xC08A5C, 0x855330);
    for (int stripe = 0; stripe < 5; stripe++) box(3, 13 + stripe * 5, 58, 5, 0, paint(stripes[stripe], 1), paint(stripes[stripe], 1));
    polygon(paint(0x000000, 0.4), paint(0x000000, 0.4), 4, 15, 38, 49, 38, 56, 56, 8, 56);
    polygon(paint(0x3A414D, 1), paint(0x14181F, 1), 4, 15, 36, 49, 36, 55, 54, 9, 54);
    line(16, 37, 48, 37, 1.6, paint(0x7C8798, 1));
    ring(34, 44, 4, 8, 0, paint(0x0A0D12, 1));
    line(34, 43, 34, 17, 7, paint(0x0F1319, 1));
    line(34, 15, 34, 21, 10, paint(0x0F1319, 1));
    line(32, 15, 32, 38, 1.6, paint(0x8793A6, 0.8));
    ring(19.5, 43, 1.8, 3.6, 0, paint(0xF0463C, 1));
}

static void drawDcast(void) { // the white console from the front and above, with the lid of its disc and four places for controllers
    tile(0xFFA24A, 0xC4460E);
    box(8, 16, 48, 38, 8, paint(0x5A1A00, 0.45), paint(0x5A1A00, 0.45));
    box(8, 13, 48, 38, 8, paint(0xFFFFFF, 1), paint(0xB9C3D0, 1));
    box(9, 13.8, 46, 28, 7, paint(0xFFFFFF, 1), paint(0xE3E8EF, 1));
    ring(32, 27, 5.5, 11, 0, paint(0x9AA7B8, 1));               // the lid
    ring(32, 26.6, 5.2, 10.4, 0, paint(0xF4F6FA, 1));
    ring(32, 26.6, 6.4, 2, 0, paint(0xC3CDD9, 1));
    polygon(paint(0xF28A2E, 1), paint(0xF28A2E, 1), 3, 32, 23.6, 35, 28.6, 29, 28.6);    // the light that says it is on
    ring(15, 20, 1.2, 2.4, 0, paint(0x9AA7B8, 1));              // its two buttons
    ring(49, 20, 1.2, 2.4, 0, paint(0x9AA7B8, 1));
    for (int port = 0; port < 4; port++) {
        box(13 + port * 10, 43, 8, 5, 1.6, paint(0x39424F, 1), paint(0x39424F, 1));
        box(14.6 + port * 10, 44.4, 4.8, 2, 0.8, paint(0x0E1319, 1), paint(0x0E1319, 1));
    }
}

static void drawPS2(void) { // the black console standing on its foot, its ribbed side towards the light
    tile(0x5C8DFF, 0x14207A);
    box(11, 50, 42, 7, 3.5, paint(0x040823, 0.5), paint(0x040823, 0.5));
    box(13, 48, 38, 6, 2.5, paint(0x4A9BFF, 1), paint(0x2A62E0, 1));                   // the foot
    polygon(paint(0x39404F, 1), paint(0x171B25, 1), 4, 31, 9, 48, 12, 48, 47, 31, 50);  // the side
    for (int rib = 0; rib < 4; rib++) {
        double x = 34.4 + rib * 3.6, in = (x - 31) * 3 / 17;
        line(x, 12.5 + in, x, 46.5 - in, 1.5, paint(0x090B11, 1));
    }
    box(15, 9, 17, 41, 1.6, paint(0x232936, 1), paint(0x0B0D13, 1));                    // the front
    box(15, 9, 1.2, 41, 0.6, paint(0x8A97AE, 1), paint(0x39424F, 1));
    box(18.4, 12.5, 4.2, 25, 1, paint(0x05070B, 1), paint(0x05070B, 1));                // where the disc goes in
    box(20, 13.8, 1, 22.4, 0.5, paint(0x4B566A, 1), paint(0x4B566A, 1));
    box(25.6, 12.5, 4, 12, 1, paint(0x3E4859, 1), paint(0x3E4859, 1));                  // two places for controllers, and for cards
    box(25.6, 26, 4, 12, 1, paint(0x3E4859, 1), paint(0x3E4859, 1));
    box(26.8, 14, 1.6, 9, 0.8, paint(0x05070B, 1), paint(0x05070B, 1));
    box(26.8, 27.5, 1.6, 9, 0.8, paint(0x05070B, 1), paint(0x05070B, 1));
    ring(20.5, 44, 1.3, 2.6, 0, paint(0x5DF0A0, 1));                                    // it is on
    ring(27.6, 44, 1.3, 2.6, 0, paint(0x63B4FF, 1));
}

static void drawPower(void) {
    tile(0xE5383B, 0x8E0F1C);
    ring(32, 32, 14, 4.6, 0.62, paint(0xFFFFFF, 1));
    line(32, 14.5, 32, 29, 4.6, paint(0xFFFFFF, 1));
}

static void drawProgram(void) {
    tile(0x8E7BD8, 0x3A2C74);
    for (int side = 0; side < 4; side++) {
        double x = side % 2 ? 33.5 : 16.5, y = side / 2 ? 32.5 : 15.5;
        box(x, y, 14, 14, 4, paint(0xFFFFFF, side == 1 ? 1 : 0.62), paint(0xFFFFFF, side == 1 ? 1 : 0.62));
    }
}

static void drawFolder(void) {
    memset(picture, 0, sizeof picture);
    box(5, 13, 54, 43, 7, paint(0x000000, 0.35), paint(0x000000, 0.45));
    box(5, 9, 25, 20, 6, paint(0xF2B95A, 1), paint(0xC9822C, 1));       // the tab
    box(5, 14, 54, 40, 6, paint(0x2F6E92, 1), paint(0x1D4A68, 1));
    box(9, 17, 46, 26, 3, paint(0xF6F8FB, 1), paint(0xCBD5E2, 1));      // a sheet inside
    box(5, 22, 54, 32, 6, paint(0x7CC3E6, 1), paint(0x2B7199, 1));
    box(8, 23, 48, 1.4, 0.7, paint(0xFFFFFF, 0.6), paint(0xFFFFFF, 0.6));
}

static void drawLayer(void) { // slabs, one on another
    static const uint32_t tops[] = { 0x3B6FA8, 0x4FA59A, 0xF2B95A }, bottoms[] = { 0x244A75, 0x2F6F68, 0xC07F2A };
    memset(picture, 0, sizeof picture);
    for (int slab = 0; slab < 3; slab++) {
        double y = 43 - slab * 13;
        polygon(paint(0x000000, 0.35), paint(0x000000, 0.35), 6, 32, y - 12, 61, y + 2, 61, y + 7, 32, y + 21, 3, y + 7, 3, y + 2);
        polygon(paint(bottoms[slab], 1), paint(bottoms[slab], 1), 6, 32, y - 13, 60, y, 60, y + 5, 32, y + 18, 4, y + 5, 4, y);
        polygon(paint(tops[slab], 1), paint(tops[slab], 1), 4, 32, y - 13, 60, y, 32, y + 13, 4, y);
    }
}

static void drawDocument(void) {
    memset(picture, 0, sizeof picture);
    box(11, 4, 42, 57, 5, paint(0x000000, 0.35), paint(0x000000, 0.45));
    polygon(paint(0xFFFFFF, 1), paint(0xD5DDE8, 1), 5, 12, 3, 39, 3, 52, 16, 52, 58, 12, 58);
    polygon(paint(0x9FB0C6, 1), paint(0xB9C7D9, 1), 3, 39, 3, 52, 16, 39, 16);
    for (int row = 0; row < 6; row++) line(19, 24 + row * 5.4, row == 5 ? 33 : row % 2 ? 42 : 45, 24 + row * 5.4, 2, paint(0x7B8CA4, 1));
    line(19, 14, 31, 14, 3, paint(0x4F9BE8, 1));
}

static void drawBasket(int isFull) {
    memset(picture, 0, sizeof picture);
    box(12, 54, 40, 7, 3.5, paint(0x000000, 0.4), paint(0x000000, 0.4));
    if (isFull) {
        polygon(paint(0xFFFFFF, 1), paint(0xDCE4EE, 1), 5, 16, 20, 20, 6, 33, 3, 38, 12, 34, 22);
        polygon(paint(0xFFE3A8, 1), paint(0xE9B75B, 1), 4, 31, 22, 35, 7, 49, 9, 47, 22);
    }
    polygon(paint(0x9DB0C9, 1), paint(0x4A5C78, 1), 4, 10, 18, 54, 18, 48, 58, 16, 58);
    for (int rib = 0; rib < 4; rib++) line(18 + rib * 9.4, 24, 20.5 + rib * 7.7, 53, 2.4, paint(0x2F3D54, 0.75));
    box(7, 15, 50, 7, 3.5, paint(0xDCE6F3, 1), paint(0x8FA3BE, 1));
}
static void drawEmptyBasket(void) { drawBasket(0); }
static void drawFullBasket(void) { drawBasket(1); }

static void drawEditor(void) {
    tile(0xE8685F, 0x7E2530);
    box(12, 9, 34, 45, 4, paint(0x2A0A0E, 0.4), paint(0x2A0A0E, 0.4));
    box(11, 8, 34, 45, 4, paint(0xFFFFFF, 1), paint(0xDDE4EE, 1));
    for (int row = 0; row < 6; row++) line(17, 17 + row * 5.6, row == 5 ? 25 : row % 2 ? 35 : 39, 17 + row * 5.6, 2, paint(0x8A99AE, 1));
    line(51.5, 18.5, 33.5, 43.5, 7.6, paint(0x3A1206, 0.55));
    line(51, 17, 34.5, 40, 6.4, paint(0xF2B95A, 1));
    line(51, 17, 49.4, 19.2, 6.4, paint(0x4F9BE8, 1));
    polygon(paint(0xFFE9CC, 1), paint(0xFFE9CC, 1), 3, 31.6, 38.4, 37.2, 42.4, 30.2, 46);
    line(31, 44.8, 31.4, 44.2, 1.8, paint(0x1B2433, 1));
}

static void drawSettings(void) {
    static const double places[] = { 41, 22, 34 };
    tile(0x7C8CA3, 0x2C3646);
    for (int row = 0; row < 3; row++) {
        double y = 18 + row * 13.5;
        line(14, y, 50, y, 4.6, paint(0x131A26, 0.8));
        line(14, y, places[row], y, 3.2, paint(row == 1 ? 0x7CC0FF : 0x9FB3EA, 1));
        box(places[row] - 5.5, y - 5, 11, 11.5, 5, paint(0x000000, 0.4), paint(0x000000, 0.4));
        box(places[row] - 5, y - 5.4, 10, 10.6, 5, paint(0xFFFFFF, 1), paint(0xD5DEEA, 1));
    }
}

static void drawBrowser(void) { // a globe seen through a ship's window
    tile(0x57C1D6, 0x14466B);
    ring(32, 31.5, 11.5, 23, 0, paint(0x061C2E, 0.6));
    ring(32, 31, 10, 20, 0, paint(0x2B8FD0, 1));
    for (int side = -1; side <= 1; side += 2) for (int step = 0; step < 12; step++) {
        double from = -M_PI / 2 + step * M_PI / 12, to = from + M_PI / 12;
        line(32 + side * 9 * cos(from), 31 + 19 * sin(from), 32 + side * 9 * cos(to), 31 + 19 * sin(to), 1.8, paint(0xDFF6FF, 1));
    }
    line(32, 12, 32, 50, 1.8, paint(0xDFF6FF, 1));
    line(13, 31, 51, 31, 1.8, paint(0xDFF6FF, 1));
    line(16, 21.5, 48, 21.5, 1.8, paint(0xDFF6FF, 1));
    line(16, 40.5, 48, 40.5, 1.8, paint(0xDFF6FF, 1));
    ring(32, 31, 20.5, 4, 0, paint(0xF2B95A, 1));
}

static void drawStrataSphere(void) { // a globe made of layers, with one more around it
    static const struct { double top, bottom; uint32_t color; } strata[] = {
        { -19, -11, 0xFFF1D6 }, { -11, -4, 0xF7C873 }, { -4, 4, 0xEE8E4A }, { 4, 11, 0xC9506B }, { 11, 19, 0x7A3E8E }
    };
    tile(0x6B5BC8, 0x1D1747);
    ring(32, 32, 10, 20, 0, paint(0x0B0826, 0.55));
    for (int layer = 0; layer < 5; layer++) { // across on the right side, down it, and back up on the left
        double shape[1 + 2 * 26] = { 26 };
        for (int step = 0; step < 13; step++) {
            double y = strata[layer].top + (strata[layer].bottom - strata[layer].top) * step / 12, x = sqrt(fmax(0, 19 * 19 - y * y));
            shape[1 + step * 2] = 32 + x; shape[2 + step * 2] = 31 + y;
            shape[1 + (25 - step) * 2] = 32 - x; shape[2 + (25 - step) * 2] = 31 + y;
        }
        draw(polygonDistance, shape, paint(strata[layer].color, 1), paint(strata[layer].color, 1));
    }
    ring(25, 24, 3.2, 6.4, 0, paint(0xFFFFFF, 0.3));
    for (int step = 0; step < 40; step++) { // the part of it behind the globe is not seen
        double from = -0.35 + step * (M_PI + 0.7) / 40, to = from + (M_PI + 0.7) / 40;
        line(32 + 26 * cos(from), 31 + 7 * sin(from) - 5 * cos(from), 32 + 26 * cos(to), 31 + 7 * sin(to) - 5 * cos(to), 2.4, paint(0xDFF6FF, 1));
    }
}

static const struct { const char *name; void (*draw)(void); } icons[] = {
    { "Browser", drawBrowser }, { "StrataSphere", drawStrataSphere }, { "Editor", drawEditor }, { "Settings", drawSettings },
    { "Folder", drawFolder }, { "Layer", drawLayer }, { "Document", drawDocument },
    { "Basket", drawEmptyBasket }, { "FullBasket", drawFullBasket },
    { "Terminal", drawTerminal }, { "Clock", drawClock }, { "Monitor", drawMonitor }, { "Arcade", drawArcade }, { "GameChanger", drawGameChanger }, { "VCS", drawVCS }, { "Dcast", drawDcast }, { "PS2", drawPS2 }, { "Power", drawPower }, { "Program", drawProgram }
};

static void putWord(FILE *file, uint32_t word) { for (int shift = 24; shift >= 0; shift -= 8) fputc(word >> shift & 255, file); }

int main(int count, char **arguments) {
    if (count != 2) { fprintf(stderr, "usage: buildicons DIRECTORY\n"); return 1; }
    for (density = 1; density <= LARGEST_DENSITY; density++) for (size_t index = 0; index < sizeof icons / sizeof icons[0]; index++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s%s", arguments[1], icons[index].name, density == 2 ? "2x" : "");
        FILE *file = fopen(path, "wb");
        if (!file) { perror(path); return 1; }
        icons[index].draw();
        putWord(file, 0x49434F4E);
        putWord(file, (uint32_t)(SIZE * density)); putWord(file, (uint32_t)(SIZE * density));
        for (int row = 0; row < SIZE * density; row++) for (int column = 0; column < SIZE * density; column++) {
            const double *pixel = picture[row][column];
            putWord(file, (uint32_t)lround(pixel[3] * 255) << 24 | (uint32_t)lround(pixel[0] * 255) << 16 | (uint32_t)lround(pixel[1] * 255) << 8 | (uint32_t)lround(pixel[2] * 255));
        }
        if (fclose(file) != 0) { perror(path); return 1; }
    }
    return 0;
}
