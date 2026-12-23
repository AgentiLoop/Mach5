// Letters in any size, drawn from Meridian's strokes when they are first needed.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"
#include "Meridian.h"

#define GRID_PER_EM 19.0        // a letter of size 19 is as wide as its grid says, one pixel to a unit
#define UNIT_HEIGHT 1.5
#define BASELINE 11
#define SLANT 0.2
#define SEGMENT_LIMIT 256
#define GLYPH_SLOTS 2048

// MARK: - Which strokes a character has

static const struct { unsigned character; const char *strokes; } others[] = {
    { 0xA1, "454b 4242" }, { 0xA2, "86~8545~0508~0b4b~8b8a 434d" }, { 0xA3, "83~8151~3135~3a0b8b 0666" }, { 0xA5, "014681 464b 0686 0888" }, { 0xA6, "4144 484b" },
    { 0xA7, "72~4111~1444~7578~5847 47~1614~1444 47~7879~7c4c~1c1b" }, { 0xA9, "41~8186~8b4b~0b06~0141 65~4438~4968" }, { 0xAB, "451749 855789" }, { 0xAC, "07878a" },
    { 0xAE, "41~8186~8b4b~0b06~0141 39344464~6646 4669" }, { 0xB0, "31~5133~3533~1531~1133" }, { 0xB1, "424a 0686 0b8b" }, { 0xB2, "12~2151~5235~1656" },
    { 0xB3, "1141~5243~4333~5344~5616" }, { 0xB5, "050e 05~0b4b~8b8885 858b" }, { 0xB6, "8141~0144~0747 414c 717c" }, { 0xB7, "4747" }, { 0xB9, "123136" }, { 0xBB, "054709 458749" },
    { 0xBC, "1131 2126 820a 676989 8587 8b87" }, { 0xBD, "123136 720b 67~8788~896b8b" }, { 0xBE, "1131 2126 820a 676989 8587 8b87" }, { 0xBF, "4444 47~4808~0b4b~8b8a" },
    { 0xD7, "1579 7519" }, { 0xDF, "0b03~0141~7173~7545~8588~8b3b" }, { 0xF7, "0787 4444 4a4a" }, { 0x2010, "1777" }, { 0x2011, "1777" }, { 0x2012, "0787" }, { 0x2013, "0787" },
    { 0x2014, "07d7" }, { 0x2015, "07d7" }, { 0x2018, "51~4144" }, { 0x2019, "41~4434" }, { 0x201A, "4a~4d2d" }, { 0x201C, "31~2124 71~6164" }, { 0x201D, "31~3424 71~7464" },
    { 0x201E, "2a~2d0d 6a~6d4d" }, { 0x2020, "414b 1575" }, { 0x2021, "414b 1474 1878" }, { 0x2022, "4646 4747 4848 3747 4757 3656 3858" }, { 0x2026, "0b0b 5b5b abab" },
    { 0x2032, "5144" }, { 0x2033, "3124 7164" }, { 0x2039, "652769" }, { 0x203A, "256729" }, { 0x20AC, "83~8161~2126~2b6b~8b8a 0555 0857" }, { 0x2190, "0787 340738" },
    { 0x2191, "414b 144174" }, { 0x2192, "0787 548758" }, { 0x2193, "414b 184b78" }, { 0x2194, "0787 240729 648769" }, { 0x2197, "1b82 328287" }, { 0x2212, "0787" }, { 0x2217, "4248 1377 7317" },
    { 0x221A, "073b91" }, { 0x221E, "47~2404~0a47~8a84~6447" }, { 0x2248, "06~2446~6885 09~2749~6b88" }, { 0x2260, "0585 0989 722c" }, { 0x2264, "831688 1b7b" }, { 0x2265, "038608 1b7b" },
    { 0x22C5, "4747" }, { 0x25A0, "15751a7a75 1575 1676 1777 1878 1979 1a7a" }, { 0x25B2, "42018a0a42" }, { 0x25B6, "13771b13" }, { 0x25BA, "13771b13" }, { 0x25BC, "0484 4b04 4b84" }, { 0x25CB, "43~8347~8b4b~0b07~0343" },
    { 0x25CF, "4545 4646 4747 4848 3636 5656 3757 3858 2767" }, { 0x2605, "411b85057b41" }, { 0x2606, "411b85057b41" }, { 0x2665, "4b0644~2204~0106 4b8644~6284~8186" }, { 0x2713, "073b82" }, { 0x2714, "073b82" }, { 0x2715, "027b 720b" },
    { 0x2717, "027b 720b" }, { 0x203B, "027b 720b" }, { 0x276F, "3167 673c" }, { 0x3001, "2a4c" }, { 0x3002, "2b2b" },
    // Greek and Cyrillic letters that are not like a Latin one.
    { 0x393, "0b0181" }, { 0x394, "410b8b41" }, { 0x398, "41~8186~8b4b~0b06~0141 2666" }, { 0x39B, "0b418b" }, { 0x39E, "0181 2666 0b8b" }, { 0x3A0, "0b01818b" }, { 0x3A3, "8101460b8b" },
    { 0x3A6, "414b 43~8386~8949~0906~0343" }, { 0x3A8, "0104~0848~8884~8481 414b" }, { 0x3A9, "0b3b~0906~0141~8186~895b8b" }, { 0x3B1, "85~7b4b~0b08~0545~757b8b" }, { 0x3B2, "0e03~0141~8183~8636 46~8688~8b4b~0b0a" },
    { 0x3B3, "05~2549~4e3e~2e49~4c85" }, { 0x3B4, "72~3123~8588~8b4b~0b08~0545" }, { 0x3B5, "76~7545~0506~0848 48~0809~0b4b~7b7a" }, { 0x3B7, "050b 08~0545~85888e" }, { 0x3B8, "41~8186~8b4b~0b06~0141 0686" }, { 0x3B9, "4549~4b6b" },
    { 0x3BA, "050b 7508 377b" }, { 0x3BB, "11~31368b 460b" }, { 0x3BC, "050e 0508~0b4b~8b8885 858b" }, { 0x3BD, "05~252b~7b85" }, { 0x3C0, "0585 151b 656a~6b8b" }, { 0x3C1, "0e08~0545~8588~8b4b~0b08" }, { 0x3C3, "8545~0508~0b4b~8b88~6555" },
    { 0x3C4, "0585 4549~4b6b" }, { 0x3C6, "424e 45~8588~8b4b~0b08~0545" }, { 0x3C8, "424e 0508~0b4b~8b8885" }, { 0x3C9, "15~0509~0b2b~4b48 48~4b6b~8b89~8575" },
    { 0x411, "81010b4b~8b88~5505" }, { 0x413, "0b0181" }, { 0x414, "0d0b8b8d 1b31717b" }, { 0x416, "414b 0146 8146 460b 468b" }, { 0x417, "02~0141~8183~8636 46~8688~8b4b~0b0a" }, { 0x418, "010b818b" }, { 0x419, "010b818b 20~4260" }, { 0x41B, "0b~2b31818b" },
    { 0x41F, "0b01818b" }, { 0x423, "0146 813c~3b0b" }, { 0x424, "414b 43~8386~8949~0906~0343" }, { 0x426, "010b8b8d 717b" }, { 0x427, "0105~0747~8785 818b" }, { 0x428, "010b8b81 414b" }, { 0x429, "010b8b8d 818b 414b" }, { 0x42A, "01210b" },
    { 0x42B, "010b3b~6b68~5505 818b" }, { 0x42C, "010b4b~8b88~5505" }, { 0x42D, "03~0141~8186~8b4b~0b09 3686" }, { 0x42E, "010b 0636 61~8186~8b6b~3b36~3161" }, { 0x42F, "8b8141~0104~0787 470b" },
    { 0x431, "81~0208 45~8588~8b4b~0b08~0545" }, { 0x432, "0b0545~7576~7848~8889~8b0b 0848" }, { 0x433, "0b0575" }, { 0x434, "0d0b8b8d 1b35757b" }, { 0x436, "454b 0548 8548 480b 488b" }, { 0x437, "06~0545~7576~7838 48~8889~8b4b~0b0a" },
    { 0x438, "050b858b" }, { 0x439, "050b858b 21~4361" }, { 0x43A, "050b 7508 377b" }, { 0x43B, "0b~2b35858b" }, { 0x43C, "0b054a858b" }, { 0x43D, "050b 858b 0888" }, { 0x43F, "0b05858b" }, { 0x442, "0585 454b" }, { 0x444, "424e 45~8588~8b4b~0b08~0545" },
    { 0x446, "050b8b8d 757b" }, { 0x447, "0507~0848~8887 858b" }, { 0x448, "050b8b85 454b" }, { 0x449, "050b8b8d 858b 454b" }, { 0x44A, "05252b5b~8b89~7828" }, { 0x44B, "050b3b~6b69~5808 858b" }, { 0x44C, "050b4b~8b89~7808" }, { 0x44D, "06~0545~8588~8b4b~0b0a 3888" },
    { 0x44E, "050b 0838 65~8588~8b6b~3b38~3565" }, { 0x44F, "8b8545~0506~0888 480b" }
};

// Letters of other alphabets that look like one of ours.
static const uint16_t alike[][2] = {
    { 0x391, 'A' }, { 0x392, 'B' }, { 0x395, 'E' }, { 0x396, 'Z' }, { 0x397, 'H' }, { 0x399, 'I' }, { 0x39A, 'K' }, { 0x39C, 'M' }, { 0x39D, 'N' }, { 0x39F, 'O' }, { 0x3A1, 'P' }, { 0x3A4, 'T' }, { 0x3A5, 'Y' }, { 0x3A7, 'X' },
    { 0x3B6, 'z' }, { 0x3BE, 'x' }, { 0x3BF, 'o' }, { 0x3C2, 's' }, { 0x3C5, 'u' }, { 0x3C7, 'x' }, { 0x410, 'A' }, { 0x412, 'B' }, { 0x415, 'E' }, { 0x41A, 'K' }, { 0x41C, 'M' }, { 0x41D, 'H' }, { 0x41E, 'O' }, { 0x420, 'P' }, { 0x421, 'C' },
    { 0x422, 'T' }, { 0x425, 'X' }, { 0x430, 'a' }, { 0x435, 'e' }, { 0x43E, 'o' }, { 0x440, 'p' }, { 0x441, 'c' }, { 0x443, 'y' }, { 0x445, 'x' }, { 0x405, 'S' }, { 0x406, 'I' }, { 0x408, 'J' }, { 0x455, 's' }, { 0x456, 'i' }, { 0x458, 'j' },
    { 0xD0, 'D' }, { 0xF0, 'd' }, { 0xDE, 'P' }, { 0xFE, 'p' }, { 0x192, 'f' }, { 0x2044, '/' }, { 0x2223, '|' }, { 0x2236, ':' }, { 0x25AA, 0x2022 }, { 0x25B8, 0x25B6 }, { 0x25BE, 0x25BC }, { 0x2715, 0xD7 }, { 0x3008, '<' }, { 0x3009, '>' }
};

// Latin letters with a mark, from 0xC0 and from 0x100: the letter, and which mark.
static const char *const markedLetters[2] = {
    "AAAAAA?CEEEEIIIIDNOOOOO?OUUUUYPsaaaaaa?ceeeeiiiidnooooo?ouuuuypy",
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"
};
static const char *const marksOfLetters[2] = {
    "`'^~:o ,`'^:`'^: ~`'^~: /`'^:'  `'^~:o ,`'^:`'^: ~`'^~: /`'^:' :",
    "--uu,,''^^..vvvv  --uu..,,vv^^uu..,,^^  ~~--uu,,.   ^^,, '',,vv..//'',,vv   --uu\"\"  '',,vv''^^,,vv,,vv  ~~--uuoo\"\",,^^^^:''..vv "
};
static const struct { char name; const char *strokes; } marks[] = {
    { '\'', "6143" }, { '`', "2143" }, { '^', "234163" }, { ':', "2222 6262" }, { '~', "13~2142~6371" }, { 'o', "41~6142~6343~2342~2141" }, { 'v', "214361" }, { '-', "2262" }, { 'u', "21~4461" },
    { ',', "4b4d~4e2e" }, { '.', "4242" }, { '"', "4133 7163" }, { '/', "0b85" }
};

#define MARK_RISE 3.5           // of a mark on a capital, in units
static const char unknownLetter[] = "01818b0b01";

// The strokes, and a mark's; NULL: nothing is seen of it, like a space.
static const char *strokesFor(unsigned character, const char **mark, int *isCapital) {
    *mark = NULL;
    *isCapital = 0;
    if (character <= ' ' || character == 0xA0 || character == 0xAD || (character >= 0x2000 && character <= 0x200F) || character == 0x202F || character == 0x2060 || character == 0xFEFF || (character >= 0xFE00 && character <= 0xFE0F)
        || (character >= 0xE000 && character < 0xF900)) return NULL;      // the last are pictures in fonts of the page's own
    if (character < 127) return meridianGlyphs[character - ' '];
    for (size_t index = 0; index < sizeof alike / sizeof alike[0]; index++) if (alike[index][0] == character) { character = alike[index][1]; break; }
    if (character < 127) return meridianGlyphs[character - ' '];
    for (size_t index = 0; index < sizeof others / sizeof others[0]; index++) if (others[index].character == character) return others[index].strokes;
    int isLater = character >= 0x100;
    unsigned place = character - (isLater ? 0x100 : 0xC0);
    if (character < 0xC0 || place >= (isLater ? 128u : 64u)) return unknownLetter;
    char letter = markedLetters[isLater][place], kind = marksOfLetters[isLater][place];
    for (size_t index = 0; index < sizeof marks / sizeof marks[0]; index++) if (marks[index].name == kind) *mark = marks[index].strokes;
    *isCapital = letter < 'a' && !strchr(",/", kind);
    if (character == 0x131 || (letter == 'i' && *mark && kind != ',')) return "25454b 1b7b";
    if (letter == 'j' && *mark) return "35656c~6e3e~1e1d";
    return meridianGlyphs[letter - ' '];
}

// MARK: - From strokes to lines, in units from the left end of the baseline

typedef struct { double fromX, fromY, toX, toY; } Segment;
static Segment segments[SEGMENT_LIMIT];
static int segmentCount;

static int digit(char character) { return character <= '9' ? character - '0' : character - 'a' + 10; }

static void addSegment(double fromX, double fromY, double toX, double toY) { if (segmentCount < SEGMENT_LIMIT) segments[segmentCount++] = (Segment){ fromX, fromY, toX, toY }; }

static void readStrokes(const char *text, double rise) {
    double lastX = 0, lastY = 0, bendX = 0, bendY = 0;
    int hasLast = 0, bends = 0;
    while (*text) {
        if (*text == ' ') { hasLast = 0; text++; continue; }
        int isBend = *text == '~';
        text += isBend;
        double x = digit(text[0]), y = (digit(text[1]) - BASELINE - rise) * UNIT_HEIGHT;
        text += 2;
        if (isBend) { bendX = x; bendY = y; bends = 1; continue; }
        if (hasLast && bends) {
            double fromX = lastX, fromY = lastY;
            for (int step = 1; step <= 10; step++) {
                double t = step / 10.0, a = (1 - t) * (1 - t), b = 2 * t * (1 - t), c = t * t, nextX = a * lastX + b * bendX + c * x, nextY = a * lastY + b * bendY + c * y;
                addSegment(fromX, fromY, nextX, nextY);
                fromX = nextX; fromY = nextY;
            }
        } else if (hasLast) addSegment(lastX, lastY, x, y);
        lastX = x; lastY = y;
        hasLast = 1;
        bends = 0;
    }
}

static int findSegments(unsigned character) {
    const char *mark;
    int isCapital;
    const char *strokes = strokesFor(character, &mark, &isCapital);
    segmentCount = 0;
    if (!strokes) return 0;
    readStrokes(strokes, 0);
    if (mark) readStrokes(mark, isCapital ? MARK_RISE : 0);
    return segmentCount > 0;
}

// MARK: - Measures

static double strokeWidth(const FontChoice *font) {
    double width = 0.35 + 0.068 * font->size;
    return font->isBold ? width * 1.55 : width;
}

// Where a character's lines begin and end, in units.
static void findReach(unsigned character, double *left, double *right) {
    static struct { unsigned character; float left, right; } known[512];
    unsigned slot = character % 512;
    if (known[slot].character != character || !character) {
        double least = 1000, most = -1000;
        findSegments(character);
        for (int index = 0; index < segmentCount; index++) {
            const Segment *segment = &segments[index];
            if (segment->fromX < least) least = segment->fromX;
            if (segment->toX < least) least = segment->toX;
            if (segment->fromX > most) most = segment->fromX;
            if (segment->toX > most) most = segment->toX;
        }
        known[slot].character = character;
        known[slot].left = (float)least;
        known[slot].right = (float)most;
    }
    *left = known[slot].left;
    *right = known[slot].right;
}

static double fixedAdvance(const FontChoice *font) { return floor(font->size * 0.6 + 0.5); }

// Whole points, so that a word looks the same wherever it is.
double advanceOf(const FontChoice *font, unsigned character) {
    double left, right;
    if (character == 0xAD || (character >= 0x200B && character <= 0x200F) || character == 0x2060 || character == 0xFEFF || (character >= 0xFE00 && character <= 0xFE0F)) return 0;
    if (font->isFixed) return fixedAdvance(font);
    if (character == 0x2003) return font->size;
    if (character == 0x2002) return font->size / 2;
    if (character >= '0' && character <= '9') character = '0';      // numbers stand under each other
    findReach(character, &left, &right);
    if (right < left) return floor(font->size * 0.29 + 0.5);
    double gap = font->size * 0.085 + 0.4;
    return floor((right - left) * font->size / GRID_PER_EM + strokeWidth(font) + gap + 0.5);
}

double widthOfText(const FontChoice *font, double letterSpacing, const char *text, int length) {
    double width = 0;
    for (const char *end = text + length; text < end;) {
        unsigned character = nextCharacter(&text);
        width += character == '\t' ? 8 * advanceOf(font, ' ') : advanceOf(font, character) + letterSpacing;
    }
    return width;
}

double ascentOf(const FontChoice *font) { return floor(font->size * 0.92 + 0.5); }
double descentOf(const FontChoice *font) { return floor(font->size * 0.27 + 0.5); }

// MARK: - Where the lines are

// Puts the segments of a character where they are drawn, `scale` to a point. How thick they are; 0: nothing is seen of it.
static double placeSegments(const FontChoice *font, unsigned character, double scale, int isWhole) {
    if (!findSegments(character)) return 0;
    double unit = font->size / GRID_PER_EM * scale, pen = strokeWidth(font) * scale, left, right, advance = advanceOf(font, character) * scale;
    if (font->isFixed) pen = pen < unit * 2.2 ? pen : unit * 2.2;
    findReach(character, &left, &right);
    // Its ink is in the middle of its room.
    double wide = (right - left) * unit, squeeze = font->isFixed && wide + pen > advance ? (advance - pen) / wide : 1, start = (advance - wide * squeeze) / 2;
    if (isWhole && !font->isFixed && fabs(start - pen / 2) < scale) start = floor(start - pen / 2 + 0.5) + pen / 2;
    findSegments(character);        // again: their reach was found with the same memory
    for (int index = 0; index < segmentCount; index++) {
        double *ends[2] = { &segments[index].fromX, &segments[index].toX };
        for (int end = 0; end < 2; end++) {
            ends[end][1] *= unit;
            ends[end][0] = (ends[end][0] - left) * unit * squeeze + start - (font->isItalic ? ends[end][1] * SLANT : 0);
        }
    }
    return pen;
}

int linesOfLetter(const FontChoice *font, unsigned character, double (*lines)[4], int limit, double *pen) {
    *pen = placeSegments(font, character, 1, 0);
    if (*pen <= 0) return 0;
    int count = segmentCount < limit ? segmentCount : limit;
    for (int index = 0; index < count; index++) { const Segment *segment = &segments[index]; lines[index][0] = segment->fromX; lines[index][1] = segment->fromY; lines[index][2] = segment->toX; lines[index][3] = segment->toY; }
    return count;
}

// MARK: - Coverage

const Glyph *glyphFor(const FontChoice *font, unsigned character, int scale) {
    static Glyph glyphs[GLYPH_SLOTS];
    static const Glyph nothing;
    uint64_t key = (uint64_t)character << 32 | (uint64_t)(uint32_t)(font->size * 16 + 0.5) << 8 | (uint64_t)scale << 3 | (uint64_t)font->isBold << 2 | (uint64_t)font->isItalic << 1 | (uint64_t)font->isFixed;
    Glyph *glyph = &glyphs[(key ^ key >> 13 ^ key >> 29) % GLYPH_SLOTS];
    if (glyph->key == key) return glyph;
    double pen = placeSegments(font, character, scale, 1), least[2] = { 1e9, 1e9 }, most[2] = { -1e9, -1e9 };
    if (pen <= 0) return &nothing;
    for (int index = 0; index < segmentCount; index++) {
        const Segment *line = &segments[index];
        const double ends[2][2] = { { line->fromX, line->fromY }, { line->toX, line->toY } };
        for (int end = 0; end < 2; end++) for (int axis = 0; axis < 2; axis++) { if (ends[end][axis] < least[axis]) least[axis] = ends[end][axis]; if (ends[end][axis] > most[axis]) most[axis] = ends[end][axis]; }
    }
    double reach = pen * 0.7 + 1;
    glyph->key = key;
    glyph->left = (int)floor(least[0] - reach); glyph->top = (int)floor(least[1] - reach);
    glyph->width = (int)ceil(most[0] + reach) - glyph->left; glyph->height = (int)ceil(most[1] + reach) - glyph->top;
    free(glyph->coverage);
    glyph->coverage = calloc((size_t)glyph->width * (size_t)glyph->height, 1);
    if (!glyph->coverage) { glyph->key = 0; return &nothing; }
    for (int index = 0; index < segmentCount; index++) {
        const Segment *line = &segments[index];
        double dx = line->toX - line->fromX, dy = line->toY - line->fromY, length = dx * dx + dy * dy, radius = length > 0 ? pen / 2 : pen * 0.65, away = radius + 1;
        int first = (int)floor((line->fromX < line->toX ? line->fromX : line->toX) - away) - glyph->left, last = (int)ceil((line->fromX > line->toX ? line->fromX : line->toX) + away) - glyph->left;
        int top = (int)floor((line->fromY < line->toY ? line->fromY : line->toY) - away) - glyph->top, bottom = (int)ceil((line->fromY > line->toY ? line->fromY : line->toY) + away) - glyph->top;
        if (first < 0) first = 0;
        if (top < 0) top = 0;
        if (last > glyph->width) last = glyph->width;
        if (bottom > glyph->height) bottom = glyph->height;
        for (int row = top; row < bottom; row++) for (int column = first; column < last; column++) {
            double x = column + glyph->left + 0.5 - line->fromX, y = row + glyph->top + 0.5 - line->fromY, along = length > 0 ? (x * dx + y * dy) / length : 0;
            along = along < 0 ? 0 : along > 1 ? 1 : along;
            x -= along * dx; y -= along * dy;
            double covered = x * x + y * y >= away * away ? 0 : radius + 0.5 - sqrt(x * x + y * y);
            uint8_t strength = covered <= 0 ? 0 : covered >= 1 ? 255 : (uint8_t)(covered * 255);
            uint8_t *place = &glyph->coverage[row * glyph->width + column];
            if (strength > *place) *place = strength;
        }
    }
    return glyph;
}
