// Runs on the Mac at build time: draws Meridian, X51's own typeface, from its strokes and
// writes it as antialiased coverage for /System/Fonts.
//
//   buildfont OUTPUT SCALE STROKE DENSITY
//
// SCALE 1 gives cells 11 x 23; STROKE is the pen's width in pixels. DENSITY 2
// draws the same with twice the pixels each way.
//
// A glyph is a set of strokes on a grid 8 wide. Points are two hexadecimal digits, x then y:
// capitals reach from y 1 to the baseline at b, small letters start at 5 and tails end at e.
// A point after ~ is not passed through but bends the line towards it.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CELL_WIDTH 11
#define CELL_HEIGHT 23
#define UNIT_HEIGHT 1.5
#define LEFT_MARGIN 1.5
#define TOP_MARGIN 0.5
#define SAMPLES 4
#define FIRST_CHARACTER 32

#define SMALL_BOWL "45~8588~8b4b~0b08~0545"

static const char *const glyphs[95] = {
    "", "4148 4b4b", "2124 6164", "311b 715b 0484 0888", "83~8141~0103~0646~8688~8b4b~0b09 404c",
    "810b 0121230301 69898b6b69", "8b13~1131~5153~0609~0b3b~7b87", "4144", "61~3136~3b6b", "21~5156~5b2b",
    "4248 1377 7317", "434b 0787", "4a4b2d", "1777", "4b4b", "800c",
    "41~8186~8b4b~0b06~0141 2963", "13414b 1b7b", "03~0141~8184~870b8b", "02~0141~8183~8646 2646 46~8688~8b4b~0b0a",
    "6b610888", "810106~0545~8588~8b4b~0b0a", "72~7141~0108 " SMALL_BOWL, "01813b",
    "41~7173~7646~1613~1141 46~8688~8b4b~0b08~0646", "41~8184~8747~0704~0141 84~8b4b~1b1a",
    "4646 4b4b", "4646 4a4b2d", "73177b", "0585 0989", "13771b", "03~0141~8184~864748 4b4b", "7c~0c06~0141~8186~8a6a65 65~2528~2b6a",
    "0b418b 1878", "0b0141~7173~7646 0646~8688~8b4b0b", "83~8141~0106~0b4b~8b89", "0b0131~8186~8b3b0b", "81010b8b 0666",
    "81010b 0666", "83~8141~0106~0b4b~8b8757", "010b 818b 0686", "2161 414b 2b6b", "7178~7b4b~0b08", "010b 8107 358b", "010b8b",
    "0b0147818b", "0b018b81", "41~8186~8b4b~0b06~0141", "0b0141~8184~874707", "41~8186~8b4b~0b06~0141 588c",
    "0b0141~8184~874707 478b", "83~8141~0103~0646~8688~8b4b~0b09", "0181 414b", "0107~0b4b~8b8781", "014b81", "012b446b81",
    "018b 810b", "014681 464b", "01810b8b", "61212c6c", "008c", "21616c2c", "144174", "0d8d", "2143",
    "16~1545~75787b 7838~0809~0b3b~7b78", "010b " SMALL_BOWL, "86~8545~0508~0b4b~8b8a", "818b " SMALL_BOWL,
    "0888~8545~0508~0b4b~8b8a", "71~31343b 1565", SMALL_BOWL " 858c~8e4e~0e0d", "010b 08~0545~85888b", "25454b 1b7b 4242",
    "35656c~6e3e~1e1d 6262", "010b 7509 377b", "21414b 1b7b", "050b 07~0525~45474b 47~4565~85878b", "050b 08~0545~85888b",
    SMALL_BOWL, "050e " SMALL_BOWL, "858e " SMALL_BOWL, "151b 18~1555~7576", "86~8545~0506~0848~8889~8b4b~0b0a",
    "3239~3b5b7b 1575", "0508~0b4b~8b8885 858b", "054b85", "052b476b85", "058b 850b", "054b 852e", "05850b8b",
    "61~4143~4626~4649~4b6b", "404d", "21~4143~4666~4649~4b2b", "08~0547~8986"
};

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
        readStrokes(glyphs[glyph]);
        for (int row = 0; row < cellHeight; row++) for (int column = 0; column < cellWidth; column++) {
            int inked = 0;
            for (int sample = 0; sample < SAMPLES * SAMPLES; sample++)
                inked += isInked(column + (sample % SAMPLES + 0.5) / SAMPLES, row + (sample / SAMPLES + 0.5) / SAMPLES);
            fputc(inked * 255 / (SAMPLES * SAMPLES), file);
        }
    }
    return fclose(file) != 0;
}
