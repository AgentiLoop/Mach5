// Runs on the Mac at build time: draws Meridian, X51's own typeface, from its strokes and
// writes it as antialiased coverage for /System/Fonts.
//
//   buildfont OUTPUT SCALE STROKE DENSITY
//
// SCALE 1 gives cells 11 x 23; STROKE is the pen's width in pixels. DENSITY 2
// draws the same with twice the pixels each way.
//
// The strokes are in X51/Web/Meridian.h.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../Web/Meridian.h"

#define CELL_WIDTH 11
#define CELL_HEIGHT 23
#define UNIT_HEIGHT 1.5
#define LEFT_MARGIN 1.5
#define TOP_MARGIN 0.5
#define SAMPLES 4
#define FIRST_CHARACTER 32

static double scale, strokeWidth;

typedef struct { double x, y; } Point;
static Point segments[512][2];
static int segmentCount;

static void addSegment(Point from, Point to) { segments[segmentCount][0] = from; segments[segmentCount++][1] = to; }

static int digit(char character) { return character <= '9' ? character - '0' : character - 'a' + 10; }

static void readStrokes(const char *text) {
    Point previous = { 0, 0 }, control = { 0, 0 };
    int hasPrevious = 0, hasControl = 0;
    segmentCount = 0;
    while (*text) {
        if (*text == ' ') { hasPrevious = 0; text++; continue; }
        int bends = *text == '~';
        if (bends) text++;
        Point point = { (LEFT_MARGIN + digit(text[0])) * scale, (TOP_MARGIN + digit(text[1]) * UNIT_HEIGHT) * scale };
        text += 2;
        if (bends) { control = point; hasControl = 1; continue; }
        if (hasPrevious && hasControl) {
            Point last = previous;
            for (int step = 1; step <= 12; step++) {
                double t = step / 12.0, a = (1 - t) * (1 - t), b = 2 * t * (1 - t), c = t * t;
                Point next = { a * previous.x + b * control.x + c * point.x, a * previous.y + b * control.y + c * point.y };
                addSegment(last, next);
                last = next;
            }
        } else if (hasPrevious) {
            addSegment(previous, point);
        }
        previous = point;
        hasPrevious = 1;
        hasControl = 0;
    }
}

static int isInked(double x, double y) {
    for (int index = 0; index < segmentCount; index++) {
        Point from = segments[index][0], to = segments[index][1];
        double dx = to.x - from.x, dy = to.y - from.y, length = dx * dx + dy * dy;
        double along = length > 0 ? ((x - from.x) * dx + (y - from.y) * dy) / length : 0;
        along = along < 0 ? 0 : along > 1 ? 1 : along;
        double radius = length > 0 ? strokeWidth / 2 : strokeWidth * 0.7; // a point on its own is a dot
        if (hypot(x - from.x - along * dx, y - from.y - along * dy) <= radius) return 1;
    }
    return 0;
}

static void putWord(FILE *file, uint32_t word) { for (int shift = 24; shift >= 0; shift -= 8) fputc(word >> shift & 255, file); }

int main(int count, char **arguments) {
    FILE *file = count == 5 ? fopen(arguments[1], "wb") : NULL;
    if (!file) { fprintf(stderr, "usage: buildfont OUTPUT SCALE STROKE DENSITY\n"); return 1; }
    scale = atof(arguments[2]);
    const int density = atoi(arguments[4]);
    const int cellWidth = (int)lround(CELL_WIDTH * scale) * density, cellHeight = (int)lround(CELL_HEIGHT * scale) * density;
    scale *= density;
    strokeWidth = atof(arguments[3]) * density;
    putWord(file, 0x464F4E54); // 'FONT'
    putWord(file, (uint32_t)cellWidth); putWord(file, (uint32_t)cellHeight);
    putWord(file, FIRST_CHARACTER); putWord(file, 95);
    for (int glyph = 0; glyph < 95; glyph++) {
        readStrokes(meridianGlyphs[glyph]);
        for (int row = 0; row < cellHeight; row++) for (int column = 0; column < cellWidth; column++) {
            int inked = 0;
            for (int sample = 0; sample < SAMPLES * SAMPLES; sample++)
                inked += isInked(column + (sample % SAMPLES + 0.5) / SAMPLES, row + (sample / SAMPLES + 0.5) / SAMPLES);
            fputc(inked * 255 / (SAMPLES * SAMPLES), file);
        }
    }
    return fclose(file) != 0;
}
