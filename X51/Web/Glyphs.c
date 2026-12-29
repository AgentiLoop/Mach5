// Letters in any size, drawn when they are first needed: from fonts, those of X51 for web pages or a
// page's own, and where there are none from Meridian's strokes.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"
#include "Fonts.h"
#include "Meridian.h"
#include "Widths.h"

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

static int strokesOf(unsigned character) { const char *mark; int isCapital; const char *strokes = strokesFor(character, &mark, &isCapital); return strokes && strokes != unknownLetter; }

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

// MARK: - Meridian's measures

static double strokeWidth(const FontChoice *font) {
    double width = 0.35 + 0.068 * font->size;
    return font->weight >= 600 ? width * 1.55 : width;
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

// Whole points, so that a word looks the same wherever it is.
static double strokeAdvance(const FontChoice *font, unsigned character, int isFixed) {
    double left, right;
    if (isFixed) return floor(font->size * 0.6 + 0.5);
    if (character == 0x2003) return font->size;
    if (character == 0x2002) return font->size / 2;
    if (character >= '0' && character <= '9') character = '0';      // numbers stand under each other
    findReach(character, &left, &right);
    if (right < left) return floor(font->size * 0.29 + 0.5);
    return floor((right - left) * font->size / GRID_PER_EM + strokeWidth(font) + font->size * 0.085 + 0.4 + 0.5);
}

// Puts the segments of a character where they are drawn, `scale` to a point. How thick they are; 0: nothing is seen of it.
static double placeSegments(const FontChoice *font, unsigned character, int isFixed, double scale, int isWhole) {
    if (!findSegments(character)) return 0;
    double unit = font->size / GRID_PER_EM * scale, pen = strokeWidth(font) * scale, left, right, advance = strokeAdvance(font, character, isFixed) * scale;
    if (isFixed) pen = pen < unit * 2.2 ? pen : unit * 2.2;
    findReach(character, &left, &right);
    // Its ink is in the middle of its room.
    double wide = (right - left) * unit, squeeze = isFixed && wide + pen > advance ? (advance - pen) / wide : 1, start = (advance - wide * squeeze) / 2;
    if (isWhole && !isFixed && fabs(start - pen / 2) < scale) start = floor(start - pen / 2 + 0.5) + pen / 2;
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

// MARK: - X51's fonts for web pages

// Their files are in /System/Fonts. Several are as wide as fonts pages ask for, letter by letter.
enum { FileHeros, FileTermes, FileCursor, FileMono, FileArimo, FileTinos, FileCousine, FileInter, FileGelasio, FileDejaVu, FileArabic, FileChinese, FileEmoji, FileCount };
static const struct { const char *name; int isVariable, hasItalic; } files[FileCount] = {
    { "texgyreheros", 0, 1 }, { "texgyretermes", 0, 1 }, { "texgyrecursor", 0, 1 }, { "DejaVuMono", 0, 0 },
    { "Arimo", 1, 1 }, { "Tinos", 0, 1 }, { "Cousine", 0, 1 }, { "Inter", 1, 1 }, { "Gelasio", 1, 1 }, { "DejaVu", 0, 0 }, { "NotoArabic", 1, 0 }, { "NotoChinese", 1, 0 }, { "NotoEmoji", 1, 0 }
};

// The families other computers have, and what is used for them. Lines are as high as they are there.
// isEven: any weight there is; otherwise only normal and bold.
static const struct { const char *names; int file; double ascent, descent, gap, width; int isRaised, isEven; const Widths *widths; } families[] = {
    { "system-ui -apple-system blinkmacsystemfont ui-sans-serif", FileInter, 0.9668, 0.2109, 0, 1, 0, 1, systemWidths[0] },
    { "helvetica sans-serif", FileHeros, 0.77, 0.23, 0, 1, 1, 0, NULL },
    { "helvetica neue", FileArimo, 0.952, 0.213, 0.028, 1, 0, 1, neueWidths },
    { "arial", FileArimo, 0.905, 0.212, 0.033, 1, 0, 0, NULL },
    { "times serif", FileTermes, 0.75, 0.25, 0, 1, 1, 0, NULL },
    { "times new roman", FileTinos, 0.891, 0.216, 0.042, 1, 0, 0, NULL },
    { "ui-serif", FileTinos, 0.952, 0.241, 0, 1, 0, 0, NULL },
    { "georgia", FileGelasio, 0.915, 0.219, 0, 1, 0, 0, NULL },
    { "courier monospace", FileCursor, 0.754, 0.246, 0, 1, 1, 0, NULL },
    { "courier new", FileCousine, 0.833, 0.3, 0, 1, 0, 0, NULL },
    { "menlo", FileMono, 0.928, 0.236, 0, 1.0, 0, 0, NULL },
    { "ui-monospace", FileMono, 0.952, 0.241, 0, 1.0267, 0, 0, NULL },
    { "monaco", FileMono, 1, 0.25, 0.083, 1.0, 0, 0, NULL },
    { "verdana", FileDejaVu, 1.005, 0.21, 0, 1, 0, 0, verdanaWidths }, { "tahoma", FileDejaVu, 1, 0.207, 0, 0.88, 0, 0, tahomaWidths },
    { "trebuchet ms", FileArimo, 0.939, 0.222, 0, 1, 0, 0, trebuchetWidths }, { "lucida grande", FileDejaVu, 0.967, 0.211, 0, 1, 0, 0, grandeWidths },
    { "palatino", FileGelasio, 0.732, 0.283, 0.333, 1, 0, 0, NULL }, { "avenir next", FileInter, 1, 0.366, 0, 1, 0, 1, NULL }, { "avenir", FileInter, 1, 0.366, 0, 1, 0, 1, NULL }
};
#define FAMILY_COUNT (int)(sizeof families / sizeof families[0])


static struct { FontFile *font; int isTried; } opened[FileCount][4];

// One of them, opened when it is first needed. style: 1 bold, 2 slanted.
static FontFile *openedFile(int file, int style) {
    static const char *const endings[4] = { "", "Bold", "Italic", "BoldItalic" }, *const gyres[4] = { "regular", "bold", "italic", "bolditalic" };
    if (files[file].isVariable) style &= ~1;
    if (!files[file].hasItalic) style = 0;
    if (!opened[file][style].isTried) {
        char path[700];
        opened[file][style].isTried = 1;
        if (file <= FileCursor) snprintf(path, sizeof path, "%.500s/%s-%s.otf", fontFolder(), files[file].name, gyres[style]);     // as their makers call them
        else snprintf(path, sizeof path, "%.500s/%s%s.ttf", fontFolder(), files[file].name, endings[style]);
        opened[file][style].font = openFontFile(path);
    }
    return opened[file][style].font;
}

// MARK: - Families by number

static char **familyNames;
static int familyCount;

// Never more than a few dozen of them are ever used, and they stay.
int familyNumber(const char *names) {
    static const char *const usual[] = { "", "system-ui", "monospace" };
    while (familyCount < 3) { familyNames = growList(familyNames, familyCount, sizeof *familyNames); familyNames[familyCount] = strdup(usual[familyCount]); familyCount++; }
    for (int number = 0; number < familyCount; number++) if (strcmp(familyNames[number], names) == 0) return number;
    if (familyCount >= 4000) return 0;
    familyNames = growList(familyNames, familyCount, sizeof *familyNames);
    familyNames[familyCount] = strdup(names);
    return familyNames[familyCount] ? familyCount++ : 0;
}
const char *familyNamed(int number) { return number > 0 && number < familyCount ? familyNames[number] : "Times"; }

// MARK: - Which font it is

typedef struct Face {
    FontFile *font;                 // or NULL: Meridian
    int number;                     // no two have the same one
    int file;                       // which of X51's it is, or -1
    int weight, isBolder, isSlanted;    // isBolder: made so, as the font has no such weight
    double width;                   // times what the font says
    double wide, heavier;           // how much wider its letters are drawn, and how much thicker their strokes, in parts of the size
    WebFont *own;                   // the page's, or NULL
    const Widths *widths;           // that it is to have, or NULL
    const KnownPair *pairs;         // which letters come closer, instead of what the font says; or NULL
    int isLarge;                    // pictures beside the system's letters are larger than beside others
} Face;

#define FACE_LIMIT 15
typedef struct {
    FontChoice choice;              // of which its size does not count
    unsigned change;                // of the page's fonts
    int isUsed, count, isFixed;
    int goesBySize;                 // one of them looks different in each size
    Face faces[FACE_LIMIT];
    double ascent, descent, gap;
    int isRaised;
    struct { unsigned character; int face; unsigned glyph; float advance; } known[256];
} FaceSet;

static WebFont *pageFonts;
static unsigned fontChange = 1;
void useFonts(Document *document) { WebFont *fonts = document ? document->fonts : NULL; unsigned change = document ? document->fontChange : 0; static unsigned known; if (fonts != pageFonts || change != known) { pageFonts = fonts; known = change; fontChange++; } }

unsigned fontsInUse(void) { return fontChange; }

static struct { FontFile *font; int weight, look; } *faces;
static int faceCount;
static void forgetFaces(const FontFile *font) { for (int index = 0; index < faceCount; index++) if (faces[index].font == font) faces[index].look = -1; }   // another may come to the same place
static int nextFaceNumber(FontFile *font, const FontChoice *choice, int isBolder, int isSlanted) { // the same for the same
    int look = isBolder | isSlanted << 1, weight = font && factsOf(font)->isVariable ? choice->weight : 0;
    for (int index = 0; index < faceCount; index++) if (faces[index].font == font && faces[index].weight == weight && faces[index].look == look) return index + 1;
    faces = growList(faces, faceCount, sizeof *faces);
    faces[faceCount].font = font; faces[faceCount].weight = weight; faces[faceCount].look = look;
    return ++faceCount;
}

static void addFace(FaceSet *set, FontFile *font, int file, int weight, int isEven, int isItalicFile, double width, WebFont *own) {
    if (set->count == FACE_LIMIT) return;
    Face *face = &set->faces[set->count++];
    const FontFacts *facts = font ? factsOf(font) : NULL;
    int wanted = isEven ? weight : weight >= 600 ? 700 : 400;
    *face = (Face){ .font = font, .file = file, .weight = wanted, .width = width, .wide = width, .own = own };
    if (facts) {
        int most = facts->isVariable ? facts->mostWeight : own ? own->mostWeight : facts->mostWeight;
        face->isBolder = wanted >= 600 && most < 600;
        face->isSlanted = set->choice.isItalic && !isItalicFile;
        if (facts->goesBySize) { face->weight = withSize(face->weight, set->choice.size); set->goesBySize = 1; }
    }
    FontChoice choice = { .weight = face->weight };
    face->number = nextFaceNumber(font, &choice, face->isBolder, face->isSlanted);
}

static void addFile(FaceSet *set, int file, int isEven, double width, const Widths *widths) {
    int isBold = set->choice.weight >= 600, style = (isBold ? 1 : 0) | (set->choice.isItalic ? 2 : 0);
    FontFile *font = openedFile(file, style);
    if (font) addFace(set, font, file, set->choice.weight, isEven, files[file].hasItalic, width, NULL);
    static const KnownPair *const gyrePairs[2][4] = { { herosPairs, herosBoldPairs, herosPairs, herosBoldPairs }, { termesPairs, termesBoldPairs, termesItalicPairs, termesBoldItalicPairs } };
    if (font && file == FileCursor && !isBold) set->faces[set->count - 1].heavier = 0.015;     // that of the Mac is so
    if (font) set->faces[set->count - 1].pairs = file <= FileTermes ? gyrePairs[file][style] : widths == neueWidths ? neuePairs : NULL;
    if (font) { set->faces[set->count - 1].widths = widths; set->faces[set->count - 1].isLarge = file == FileEmoji && set->faces[0].widths == systemWidths[0]; }
}

static int isFixedName(const char *name) {
    static const char *const fixed[] = { "mono", "courier", "consolas", "menlo", "monaco" };
    for (int index = 0; index < 5; index++) if (strstr(name, fixed[index])) return 1;
    return 0;
}

// How far a page's font is from what is wanted; the least is best.
static int distanceTo(const WebFont *font, const FontChoice *choice) {
    int away = choice->isItalic != font->isItalic ? 100000 : 0, weight = choice->weight;
    if (weight >= font->leastWeight && weight <= font->mostWeight) return away;
    int below = weight > font->mostWeight ? weight - font->mostWeight : 0, over = weight < font->leastWeight ? font->leastWeight - weight : 0;
    // Light ones are looked for first below, bold ones first above.
    if (weight < 400) return away + (below ? below : 1000 + over);
    if (weight > 500) return away + (over ? over : 1000 + below);
    return away + (over && font->leastWeight <= 500 ? over : below ? 200 + below : 1000 + over);
}

static int isIn(const WebFont *font, unsigned character) {
    if (!font->rangeCount) return 1;
    for (int range = 0; range < font->rangeCount; range++) if (character >= font->ranges[range][0] && character <= font->ranges[range][1]) return 1;
    return 0;
}

static void addFamily(FaceSet *set, const char *name) {
    int best = -1;
    for (const WebFont *font = pageFonts; font; font = font->next) if (strcmp(font->family, name) == 0) { int away = distanceTo(font, &set->choice); if (best < 0 || away < best) best = away; }
    if (best >= 0) { // parts of it for different letters are all of the same look
        int before = set->count;
        for (WebFont *font = pageFonts; font; font = font->next) if (strcmp(font->family, name) == 0 && distanceTo(font, &set->choice) == best && set->count < FACE_LIMIT - 8) addFace(set, font->file, -1, set->choice.weight, 1, font->isItalic, 1, font);
        const FontFacts *facts = NULL;
        for (int index = before; index < set->count && !facts; index++) if (set->faces[index].font && isIn(set->faces[index].own, ' ')) facts = factsOf(set->faces[index].font);
        if (facts && set->ascent == 0) { set->ascent = facts->ascent; set->descent = facts->descent; set->gap = facts->gap; set->isFixed = facts->isFixed; }
        return;
    }
    for (int index = 0; index < FAMILY_COUNT; index++) {
        size_t length = strlen(name);
        const char *place = strstr(families[index].names, name);
        int isSpaced = strchr(name, ' ') != NULL || (index != 0 && index != 1 && index != 4 && index != 8);     // the others are lists of names
        if (!place || !length || (isSpaced ? strcmp(families[index].names, name) != 0 : (place != families[index].names && place[-1] != ' ') || (place[length] && place[length] != ' '))) continue;
        if (set->ascent == 0) { set->ascent = families[index].ascent; set->descent = families[index].descent; set->gap = families[index].gap; set->isRaised = families[index].isRaised; set->isFixed = families[index].file == FileCousine || families[index].file == FileCursor || families[index].file == FileMono; }
        addFile(set, families[index].file, families[index].isEven, families[index].width, families[index].widths);
        if (families[index].file == FileTermes) addFile(set, FileTinos, 0, 1, NULL);        // for Greek and Cyrillic
        if (families[index].file == FileCursor || families[index].file == FileMono) addFile(set, FileCousine, 0, 1, NULL);
        return;
    }
}

static FaceSet *setFor(const FontChoice *choice) {
    static FaceSet sets[48];
    static unsigned uses;
    static int last;
    static unsigned used[48];
    #define IS_SAME(set) ((set)->isUsed && (set)->change == fontChange && (set)->choice.family == choice->family && (set)->choice.weight == choice->weight && (set)->choice.isItalic == choice->isItalic && (!(set)->goesBySize || (set)->choice.size == choice->size))
    if (IS_SAME(&sets[last])) return &sets[last];
    int oldest = 0;
    uses++;
    for (int index = 0; index < 48; index++) {
        if (IS_SAME(&sets[index])) { used[index] = uses; last = index; return &sets[index]; }
        if (used[index] < used[oldest]) oldest = index;
    }
    #undef IS_SAME
    FaceSet *set = &sets[oldest];
    used[oldest] = uses;
    last = oldest;
    memset(set, 0, sizeof *set);
    set->choice = *choice;
    set->change = fontChange;
    set->isUsed = 1;
    familyNumber("");
    for (const char *at = familyNamed(choice->family); *at && set->count < FACE_LIMIT - 8;) { // names between commas, some with quotes
        char name[80];
        size_t length = 0;
        while (*at == ' ' || *at == '"' || *at == '\'' || *at == ',') at++;
        for (; *at && *at != ','; at++) if (*at != '"' && *at != '\'' && length + 1 < sizeof name) name[length++] = (char)tolower((unsigned char)*at);
        while (length && name[length - 1] == ' ') length--;
        name[length] = 0;
        if (!set->count && isFixedName(name)) set->isFixed = 1;
        if (length) addFamily(set, name);
    }
    if (set->ascent == 0) addFamily(set, "times");
    if (set->ascent == 0 || !openedFile(FileArimo, 0)) { set->ascent = 0.92; set->descent = 0.27; set->gap = 0; set->isRaised = 0; }  // Meridian's
    addFile(set, FileArimo, 0, 1, NULL);
    addFile(set, FileInter, 0, 1, NULL);
    addFile(set, FileArabic, 0, 1, NULL);
    addFile(set, FileChinese, 0, 1, NULL);
    addFile(set, FileEmoji, 0, 1, NULL);
    addFace(set, NULL, -1, choice->weight, 1, 1, 1, NULL);
    return set;
}

// How far the letters of a font reach above and below their line. Lines that are as high as usual are
// so high as both and the gap are in whole points; everything else is exact.
double ascentOf(const FontChoice *font) {
    const FaceSet *set = setFor(font);
    double ascent = set->ascent * font->size;
    return set->isRaised ? ascent + floor((floor(ascent + 0.5) + floor(set->descent * font->size + 0.5)) * 0.15 + 0.5) : ascent;
}
double descentOf(const FontChoice *font) { return setFor(font)->descent * font->size; }
double usualLineHeight(const FontChoice *font) { return floor(ascentOf(font) + 0.5) + floor(descentOf(font) + 0.5) + floor(setFor(font)->gap * font->size + 0.5); }

// Pictures are larger beside small letters, as elsewhere: how wide one is, in parts of the size.
static double pictureWidth(const Face *face, double size) {
    if (size <= 0) return 1;
    if (face->isLarge) return ceil((size <= 16 ? size * 1.4 : fmax(15 + size / 2, size * 1.125)) - 0.01) / size;
    return size <= 16 ? ceil(size * 1.3125 - 0.1) / size : size < 26 ? ceil(13 + size / 2 - 0.01) / size : 1;
}
static double drawnSize(const Face *face, double size) { return face->file == FileEmoji ? size * pictureWidth(face, size) / 1.2451 : size; }

// How far letters of other fonts than its own in a text reach above and below its line, or 0.
void reachOfText(const FontChoice *font, const char *text, int length, double *above, double *below) {
    const char *start = text, *end = text + length;
    *above = *below = 0;
    while (text < end && (unsigned char)*text < 0xD8) text++;
    int isSystem = setFor(font)->faces[0].widths == systemWidths[0];      // whose lines stay as high as they are
    if (text == end) return;
    for (text = start; text < end;) {
        Letter letter;
        double up = 0, down = 0;
        nextLetter(font, start, &text, end, &letter);
        if (!letter.face || (isSystem && letter.face->file != FileArabic)) continue;
        if (letter.face->file == FileEmoji) { double wide = pictureWidth(letter.face, font->size); up = 0.97 * wide; down = 0.3 * wide; }
        else if (letter.face->file == FileArabic) { up = 0.968; down = isSystem ? 0.28 : 0.4; }
        else if (letter.face->file == FileChinese) { int isSign = letter.character >= 0x3400; up = isSign ? 1.06 : 1.12; down = isSign ? 0.34 : 0.38; }
        else continue;
        up = floor(up * font->size + 0.5); down = floor(down * font->size + 0.5);
        if (up > *above) *above = up;
        if (down > *below) *below = down;
    }
}

int inkOfText(const FontChoice *font, const char *text, double box[4]) {
    double at = 0, above, below;
    int isDrawn = 0;
    const char *start = text, *end = text + strlen(text);
    reachOfText(font, text, (int)(end - text), &above, &below);     // pictures have no lines
    while (text < end) {
        Letter letter;
        LetterLines lines = { NULL, 0 };
        double pen;
        nextLetter(font, start, &text, end, &letter);
        int count = linesOfLetter(font, &letter, &lines, &pen);
        for (int index = 0; index < count; index++) for (int side = 0; side < 2; side++) {
            const LetterLine *line = &lines.list[index];
            double x = at + letter.shift + (side ? line->toX : line->fromX), y = side ? line->toY : line->fromY;
            if (!isDrawn) { box[0] = box[2] = x; box[1] = box[3] = y; isDrawn = 1; }
            box[0] = fmin(box[0], x - pen / 2); box[1] = fmin(box[1], y - pen / 2); box[2] = fmax(box[2], x + pen / 2); box[3] = fmax(box[3], y + pen / 2);
        }
        free(lines.list);
        if (!count && letter.face && letter.face->file == FileEmoji && letter.advance > 0) {
            if (!isDrawn) { box[0] = at; box[1] = -above; box[2] = at; box[3] = below; isDrawn = 1; }
            box[0] = fmin(box[0], at); box[1] = fmin(box[1], -above); box[2] = fmax(box[2], at + letter.advance); box[3] = fmax(box[3], below);
        }
        at += letter.advance;
    }
    return isDrawn;
}

int askForFont(const FontChoice *font, const char *text) {
    int state = 0;
    for (const char *start = text, *end = text + strlen(text); text < end;) {
        Letter letter;
        const char *here = text;
        nextLetter(font, start, &text, end, &letter);      // they are fetched from here on
        const FaceSet *set = setFor(font);
        unsigned character = nextCharacter(&here);
        for (int index = 0; index < set->count; index++) {
            const Face *face = &set->faces[index];
            if (!face->own || !isIn(face->own, character) || face->own->state == FontFailed) continue;
            if (!face->font) return 1;
            state = 2;
            break;
        }
    }
    return state;
}

int isFixedFont(const FontChoice *font) { return setFor(font)->isFixed; }

// MARK: - Which glyph it is

static int isNothing(unsigned character) { return character == 0xAD || (character >= 0x200B && character <= 0x200F) || (character >= 0x2028 && character <= 0x202E) || (character >= 0x2060 && character <= 0x206F) || character == 0xFEFF || (character >= 0xFE00 && character <= 0xFE0F); }

// Those that are pictures unless something else is said.
static int isPicture(unsigned character) {
    static const uint16_t few[] = {
        0x231A, 0x231B, 0x23E9, 0x23EA, 0x23EB, 0x23EC, 0x23F0, 0x23F3, 0x25FD, 0x25FE, 0x2614, 0x2615, 0x267F, 0x2693, 0x26A1, 0x26AA, 0x26AB, 0x26BD, 0x26BE, 0x26C4, 0x26C5, 0x26CE, 0x26D4, 0x26EA, 0x26F2, 0x26F3, 0x26F5, 0x26FA, 0x26FD,
        0x2705, 0x270A, 0x270B, 0x2728, 0x274C, 0x274E, 0x2753, 0x2754, 0x2755, 0x2757, 0x2795, 0x2796, 0x2797, 0x27B0, 0x27BF, 0x2B1B, 0x2B1C, 0x2B50, 0x2B55
    };
    if (character >= 0x1F000) return character == 0x1F004 || character == 0x1F0CF || character == 0x1F18E || (character >= 0x1F191 && character <= 0x1F19A) || (character >= 0x1F1E6 && character <= 0x1F1FF) || character == 0x1F201 || character == 0x1F21A || character == 0x1F22F
        || (character >= 0x1F232 && character <= 0x1F236) || (character >= 0x1F238 && character <= 0x1F23A) || character == 0x1F250 || character == 0x1F251 || (character >= 0x1F300 && character <= 0x1FAFF);
    if (character < 0x231A || character > 0x2B55) return character >= 0x2648 && character <= 0x2653;
    for (size_t index = 0; index < sizeof few / sizeof few[0]; index++) if (few[index] == character) return 1;
    return character >= 0x2648 && character <= 0x2653;
}

static void findGlyph(FaceSet *set, unsigned character, int wantsPicture, int *which, unsigned *glyph, float *advance) {
    unsigned slot = (character ^ character >> 8) & 255;
    if (!wantsPicture && set->known[slot].character == character && character) { *which = set->known[slot].face; *glyph = set->known[slot].glyph; *advance = set->known[slot].advance; return; }
    int found = -1, isComing = 0;
    unsigned number = 0, real = character == 0xA0 ? ' ' : character == 0x2011 ? 0x2010 : character;
    FontFile *emoji = openedFile(FileEmoji, 0);
    for (int pass = 0; pass < 2 && found < 0; pass++) for (int index = 0; index < set->count && found < 0; index++) {
        const Face *face = &set->faces[index];
        if (!pass && wantsPicture && face->font != emoji && !(face->own && face->font && factsOf(face->font)->isColored)) continue;    // first where it is a picture
        if (face->own && !isIn(face->own, real)) continue;
        if (face->own && !face->font) { if (face->own->state == FontUnused) face->own->state = FontWanted; if (face->own->state != FontFailed) isComing = 1; continue; }
        if (!face->font) { found = index; number = character; break; }
        if ((number = glyphOfCharacter(face->font, real))) found = index;
        if (!wantsPicture && pass == 0 && face->font == emoji && character < 0x1F000 && index + 1 < set->count && strokesOf(character)) found = -1;    // as a letter
    }
    const Face *face = &set->faces[found];
    *which = found;
    *glyph = number;
    *advance = face->font ? (float)(glyphAdvance(face->font, number, face->weight) * face->width) : 0;
    if (!wantsPicture && !isComing) { set->known[slot].character = character; set->known[slot].face = found; set->known[slot].glyph = number; set->known[slot].advance = *advance; }
}

static double widthIn(const Widths *widths, int count, int weight, int letter) {
    int next = 1;
    while (next < count - 1 && widths[next].weight < weight) next++;
    double part = (double)(weight - widths[next - 1].weight) / (widths[next].weight - widths[next - 1].weight);
    part = part < 0 ? 0 : part > 1 ? 1 : part;
    return (widths[next - 1].letters[letter] * (1 - part) + widths[next].letters[letter] * part) / 2048;
}

// How wide a letter is to be, whatever the font says, in parts of the size.
static double wantedAdvance(const Face *face, unsigned character, double size, double own) {
    int isKnown = character >= ' ' && character <= '~';
    if (face->widths != systemWidths[0]) return isKnown ? widthIn(face->widths, face->widths == neueWidths ? 4 : 2, face->weight & WEIGHT_MASK, (int)character - ' ') : own;
    enum { SIZE_COUNT = sizeof systemSizes / sizeof systemSizes[0] };
    int next = 1;
    while (next < SIZE_COUNT - 1 && systemSizes[next].size < size) next++;
    double along = (size - systemSizes[next - 1].size) / (systemSizes[next].size - systemSizes[next - 1].size);
    along = along < 0 ? 0 : along > 1 ? 1 : along;
    double part = (systemSizes[next - 1].part * (1 - along) + systemSizes[next].part * along) / 1000, more = (systemSizes[next - 1].more * (1 - along) + systemSizes[next].more * along) / 10000;
    if (!isKnown) return own + more - part * 0.02;
    int letter = (int)character - ' ';
    return widthIn(systemWidths[0], 6, face->weight & WEIGHT_MASK, letter) * (1 - part) + widthIn(systemWidths[1], 6, face->weight & WEIGHT_MASK, letter) * part + more;
}

// Between letters of the system's font, for text and for large ones.
static double systemKerning(int weight, double size, unsigned left, unsigned right) {
    static short changes[2][95][95][2];
    static int isRead;
    if (!isRead) {
        for (size_t index = 0; index < sizeof systemPairsSmall / sizeof systemPairsSmall[0]; index++) { const PairChange *pair = &systemPairsSmall[index]; short *to = changes[0][pair->left - ' '][pair->right - ' ']; to[0] = pair->normal; to[1] = pair->bold; }
        for (size_t index = 0; index < sizeof systemPairsLarge / sizeof systemPairsLarge[0]; index++) { const PairChange *pair = &systemPairsLarge[index]; short *to = changes[1][pair->left - ' '][pair->right - ' ']; to[0] = pair->normal; to[1] = pair->bold; }
        isRead = 1;
    }
    double heavy = (weight - 400) / 300.0, large = (size - 17) / 9;
    heavy = heavy < 0 ? 0 : heavy > 1 ? 1 : heavy;
    large = large < 0 ? 0 : large > 1 ? 1 : large;
    const short *small = changes[0][left - ' '][right - ' '], *big = changes[1][left - ' '][right - ' '];
    return ((small[0] + (small[1] - small[0]) * heavy) * (1 - large) + (big[0] + (big[1] - big[0]) * heavy) * large) / 2048;
}

static double pairChange(const KnownPair *pairs, unsigned left, unsigned right) {
    for (; (unsigned)pairs->left < left || ((unsigned)pairs->left == left && (unsigned)pairs->right < right); pairs++) {}
    return (unsigned)pairs->left == left && (unsigned)pairs->right == right ? pairs->change / 2048.0 : 0;
}

static double kerning(const Face *face, unsigned left, unsigned right, unsigned leftLetter, unsigned rightLetter) {
    static struct { int face; unsigned left, right; float value; } known[1024];
    unsigned slot = (left * 31 + right * 7 + (unsigned)face->number * 131) & 1023;
    if (known[slot].face != face->number || known[slot].left != left || known[slot].right != right) {
        known[slot].face = face->number; known[slot].left = left; known[slot].right = right;
        known[slot].value = (float)(face->pairs ? leftLetter < 127 && rightLetter < 127 ? pairChange(face->pairs, leftLetter, rightLetter) : 0 : kerningBetween(face->font, left, right) * face->width);
    }
    return known[slot].value;
}

// Arabic letters are joined to those beside them. How many forms each has, from the first of them on:
// alone, at the end, at the beginning and in the middle.
static const struct { uint16_t letter, form; uint8_t count; } joining[] = {
    { 0x621, 0xFE80, 1 }, { 0x622, 0xFE81, 2 }, { 0x623, 0xFE83, 2 }, { 0x624, 0xFE85, 2 }, { 0x625, 0xFE87, 2 }, { 0x626, 0xFE89, 4 }, { 0x627, 0xFE8D, 2 }, { 0x628, 0xFE8F, 4 }, { 0x629, 0xFE93, 2 }, { 0x62A, 0xFE95, 4 },
    { 0x62B, 0xFE99, 4 }, { 0x62C, 0xFE9D, 4 }, { 0x62D, 0xFEA1, 4 }, { 0x62E, 0xFEA5, 4 }, { 0x62F, 0xFEA9, 2 }, { 0x630, 0xFEAB, 2 }, { 0x631, 0xFEAD, 2 }, { 0x632, 0xFEAF, 2 }, { 0x633, 0xFEB1, 4 }, { 0x634, 0xFEB5, 4 },
    { 0x635, 0xFEB9, 4 }, { 0x636, 0xFEBD, 4 }, { 0x637, 0xFEC1, 4 }, { 0x638, 0xFEC5, 4 }, { 0x639, 0xFEC9, 4 }, { 0x63A, 0xFECD, 4 }, { 0x641, 0xFED1, 4 }, { 0x642, 0xFED5, 4 }, { 0x643, 0xFED9, 4 }, { 0x644, 0xFEDD, 4 },
    { 0x645, 0xFEE1, 4 }, { 0x646, 0xFEE5, 4 }, { 0x647, 0xFEE9, 4 }, { 0x648, 0xFEED, 2 }, { 0x649, 0xFEEF, 2 }, { 0x64A, 0xFEF1, 4 },
    { 0x67E, 0xFB56, 4 }, { 0x686, 0xFB7A, 4 }, { 0x698, 0xFB8A, 2 }, { 0x6A9, 0xFB8E, 4 }, { 0x6AF, 0xFB92, 4 }, { 0x6CC, 0xFBFC, 4 }, { 0x679, 0xFB66, 4 }, { 0x688, 0xFB88, 2 }, { 0x691, 0xFB8C, 2 }, { 0x6BA, 0xFB9E, 2 }, { 0x6BE, 0xFBAA, 4 }, { 0x6C1, 0xFBA6, 4 }, { 0x6D2, 0xFBAE, 2 }
};
static int isMark(unsigned character) { return (character >= 0x300 && character <= 0x36F) || (character >= 0x591 && character <= 0x5C7) || (character >= 0x610 && character <= 0x61A) || (character >= 0x64B && character <= 0x65F) || character == 0x670 || (character >= 0x6D6 && character <= 0x6ED) || (character >= 0x20D0 && character <= 0x20FF); }
static int formsOf(unsigned character, unsigned *form) {
    if (character == 0x640 || character == 0x200D) return 4;    // a line that only joins
    for (size_t index = 0; index < sizeof joining / sizeof joining[0]; index++) if (joining[index].letter == character) { *form = joining[index].form; return joining[index].count; }
    return 0;
}

static unsigned before(const char *start, const char *at) { // the letter before a place, but for marks; 0: there is none
    while (at > start) {
        do at--; while (at > start && ((unsigned char)*at & 0xC0) == 0x80);
        const char *here = at;
        unsigned character = nextCharacter(&here);
        if (!isMark(character)) return character;
    }
    return 0;
}

static unsigned joinedForm(unsigned character, const char *start, const char *here, const char **text, const char *end) {
    unsigned form = 0, other = 0, last = 0, next = 0;
    int forms = formsOf(character, &form);
    if (!form) return character;
    const char *after = *text, *beyond = after;
    while (after < end) { beyond = after; next = nextCharacter(&beyond); if (!isMark(next)) break; after = beyond; next = 0; }
    last = before(start, here);
    int isAfter = last && formsOf(last, &other) == 4;
    if (character == 0x644 && after == *text && (next == 0x622 || next == 0x623 || next == 0x625 || next == 0x627)) { // two in one
        *text = beyond;
        return (next == 0x622 ? 0xFEF5u : next == 0x623 ? 0xFEF7u : next == 0x625 ? 0xFEF9u : 0xFEFBu) + (unsigned)isAfter;
    }
    int isBefore = forms == 4 && next && formsOf(next, &other) >= 2;
    return form + (forms == 1 ? 0 : isAfter ? (isBefore ? 3 : 1) : isBefore ? 2 : 0);
}

int isRightToLeft(unsigned character) { return (character >= 0x590 && character <= 0x8FF) || (character >= 0xFB1D && character <= 0xFDFF) || (character >= 0xFE70 && character <= 0xFEFF && character != 0xFEFF); }

static unsigned mirrored(unsigned character) {
    static const char pairs[] = "()[]{}<>";
    const char *place = character < 128 && character ? strchr(pairs, (int)character) : NULL;
    return place ? (unsigned char)pairs[(place - pairs) ^ 1] : character == 0xAB ? 0xBB : character == 0xBB ? 0xAB : character;
}

void nextLetter(const FontChoice *font, const char *start, const char **text, const char *end, Letter *letter) {
    FaceSet *set = setFor(font);
    const char *here = *text;
    unsigned character = nextCharacter(text);
    float advance;
    int which;
    letter->character = character;
    letter->isJoined = 0;
    letter->shift = 0;
    if (character == '\t') { const char space[] = " ", *at = space; nextLetter(font, space, &at, space + 1, letter); letter->character = '\t'; letter->advance *= 8; return; }
    if (isNothing(character)) { letter->face = NULL; letter->glyph = 0; letter->advance = 0; return; }
    if (character >= 0x600 && character < 0x700) character = joinedForm(character, start, here, text, end);
    int wantsPicture = isPicture(character);
    if (*text < end && (unsigned char)**text >= 0xC2) { // something may follow that belongs to it
        const char *after = *text;
        unsigned next = nextCharacter(&after);
        if (next == 0xFE0F) wantsPicture = 1; else if (next == 0xFE0E) wantsPicture = 0;
        else if (next == 0x20E3 && ((character >= '0' && character <= '9') || character == '#' || character == '*')) wantsPicture = 1;
    }
    findGlyph(set, character, wantsPicture, &which, &letter->glyph, &advance);
    const Face *face = &set->faces[which];
    unsigned measured = character;      // the one it is to be as wide as
    double own = advance;
    if (font->scale & FONT_TABULAR && character >= '0' && character <= '9' && character != '0') {
        unsigned zero;
        int other;
        findGlyph(set, '0', 0, &other, &zero, &advance);
        measured = '0';
    }
    if (wantsPicture && face->font && factsOf(face->font)->isColored) { // signs that are one picture together
        unsigned glyphs[16];
        const char *ends[16];
        int count = 1;
        glyphs[0] = letter->glyph;
        ends[0] = *text;
        for (const char *at = *text; at < end && count < 16;) {
            unsigned next = nextCharacter(&at), before_ = character;
            int isPart = next == 0x200D || next == 0xFE0F || next == 0x20E3 || (next >= 0x1F3FB && next <= 0x1F3FF) || (next >= 0xE0020 && next <= 0xE007F) || (next >= 0x1F1E6 && next <= 0x1F1FF && before_ >= 0x1F1E6 && before_ <= 0x1F1FF && count == 1);
            if (count > 1 && glyphs[count - 1] == glyphOfCharacter(face->font, 0x200D)) isPart = 1;
            if (!isPart) break;
            if (next == 0xFE0F) { ends[count - 1] = at; if (count == 1) *text = at; continue; }     // the font goes without these
            glyphs[count] = glyphOfCharacter(face->font, next);
            ends[count++] = at;
        }
        unsigned joined;
        int size = count > 1 ? joinGlyphs(face->font, glyphs, count, &joined) : 0;
        if (size > 1) { letter->glyph = joined; *text = ends[size - 1]; letter->isJoined = 1; advance = (float)(glyphAdvance(face->font, joined, face->weight) * face->width); }
    }
    letter->face = face;
    letter->shift = 0;
    if (face->widths) { double wanted = wantedAdvance(face, measured, font->size, advance); letter->shift = (wanted - own * face->wide) / 2 * font->size; advance = (float)wanted; }
    else if (measured != character) letter->shift = (advance - own) / 2 * font->size;
    letter->advance = face->font ? advance * drawnSize(face, font->size) : strokeAdvance(font, character, set->isFixed);
    if (face->font && !set->isFixed && *text < end && !letter->isJoined) { // how close the next one comes
        const char *after = *text;
        unsigned next = nextCharacter(&after), other;
        float unused;
        int nextFace;
        if (next < 0x590 && next > ' ' && character > ' ') { findGlyph(set, next, 0, &nextFace, &other, &unused); if (nextFace == which) letter->advance += (face->widths == systemWidths[0] && next < 127 && character < 127 ? systemKerning(face->weight & WEIGHT_MASK, font->size, character, next) : kerning(face, letter->glyph, other, character, next)) * font->size; }
    }
}

double advanceOf(const FontChoice *font, unsigned character) {
    char text[8];
    Buffer one = { text, 0, sizeof text };
    Letter letter;
    addCharacter(&one, character);
    const char *at = text;
    nextLetter(font, text, &at, text + one.length, &letter);
    return letter.advance;
}

double widthOfText(const FontChoice *font, double letterSpacing, const char *text, int length) {
    double width = 0;
    const char *start = text;
    for (const char *end = text + length; text < end;) {
        Letter letter;
        nextLetter(font, start, &text, end, &letter);
        width += letter.advance + (letter.face ? letterSpacing : 0);
    }
    return width;
}

int isWordRightToLeft(const char *text, int length) {
    for (const char *end = text + length; text < end;) { unsigned character = nextCharacter(&text); if (isRightToLeft(character)) return 1; if (character >= 'A') return 0; }
    return 0;
}

// The letters of a word with where each begins, from its left end, in the order they are drawn.
void placeLetters(const FontChoice *font, double spacing, const char *text, int length, void (*take)(void *context, const Letter *letter, double x), void *context) {
    const char *start = text, *end = text + length;
    int isTurned = isWordRightToLeft(text, length);
    double x = isTurned ? widthOfText(font, spacing, text, length) : 0;
    while (text < end) {
        Letter letter;
        nextLetter(font, start, &text, end, &letter);
        if (!letter.face) continue;
        if (!isTurned) { take(context, &letter, x + letter.shift); x += letter.advance + spacing; continue; }
        if (letter.character >= '0' && letter.character <= '9') { // numbers run the other way in it
            double wide = letter.advance + spacing;
            for (const char *at = text; at < end && *at >= '0' && *at <= '9';) { Letter next; nextLetter(font, start, &at, end, &next); wide += next.advance + spacing; }
            double at = x - wide;
            take(context, &letter, at + letter.shift);
            at += letter.advance + spacing;
            while (text < end && *text >= '0' && *text <= '9') { nextLetter(font, start, &text, end, &letter); take(context, &letter, at + letter.shift); at += letter.advance + spacing; }
            x -= wide;
            continue;
        }
        unsigned other = mirrored(letter.character);
        if (other != letter.character) { char one[8]; Buffer turned = { one, 0, sizeof one }; addCharacter(&turned, other); const char *at = one; nextLetter(font, one, &at, one + turned.length, &letter); }
        x -= letter.advance + spacing;
        take(context, &letter, x + letter.shift);
    }
}

// MARK: - Lines

#define THICKER 0.0065      // of the size, on each side
// Strokes are a little thicker than the font has them, as other browsers on the Mac draw them.
static void thicken(LineList *lines, double by) {
    double area = 0;
    for (int index = 0; index < lines->count; index++) { const Line *line = &lines->list[index]; area += (double)line->fromX * line->toY - (double)line->toX * line->fromY; }
    if (area < 0) by = -by;
    for (int start = 0; start < lines->count;) {
        Line *run = &lines->list[start];
        int count = 1;
        while (start + count < lines->count && run[count].fromX == run[count - 1].toX && run[count].fromY == run[count - 1].toY && !(run[count - 1].toX == run[0].fromX && run[count - 1].toY == run[0].fromY)) count++;
        Line first = run[0];
        double lastX = 0, lastY = 0, firstX = 0, firstY = 0;
        for (int index = 0; index <= count; index++) { // each corner goes outwards between the two sides that meet there
            const Line *side = index < count ? &run[index] : &first;
            const Line *before = index ? &run[index - 1] : &run[count - 1];
            double ax = side->toX - side->fromX, ay = side->toY - side->fromY, bx, by_, long_ = hypot(ax, ay), other;
            if (index) { bx = lastX; by_ = lastY; other = hypot(bx, by_); } else { bx = before->toX - before->fromX; by_ = before->toY - before->fromY; other = hypot(bx, by_); }
            lastX = ax; lastY = ay;
            double nx = (long_ > 0 ? ay / long_ : 0) + (other > 0 ? by_ / other : 0), ny = -(long_ > 0 ? ax / long_ : 0) - (other > 0 ? bx / other : 0), square = nx * nx + ny * ny, reach = square > 0.5 ? 2 / square : 0;
            double moveX = nx * reach * by, moveY = ny * reach * by;
            if (index == 0) { firstX = moveX; firstY = moveY; }
            if (index == count) { moveX = firstX; moveY = firstY; }
            if (index < count) { run[index].fromX += (float)moveX; run[index].fromY += (float)moveY; }
            if (index) { run[index - 1].toX += (float)moveX; run[index - 1].toY += (float)moveY; }
        }
        start += count;
    }
}


int linesOfLetter(const FontChoice *font, const Letter *letter, LetterLines *lines, double *pen) {
    lines->count = 0;
    *pen = 0;
    if (!letter->face) return 0;
    const Face *face = letter->face;
    if (face->font) {
        LineList list = { NULL, 0 };
        FontMatrix matrix = { font->size * face->wide, 0, face->isSlanted ? font->size * 0.25 : 0, -font->size, 0, 0 };
        outlineGlyph(face->font, letter->glyph, face->weight, &matrix, &list);
        thicken(&list, (THICKER + face->heavier) * font->size);
        lines->list = (LetterLine *)(void *)list.list;
        return lines->count = list.count;
    }
    *pen = placeSegments(font, letter->character, setFor(font)->isFixed, 1, 0);
    if (*pen <= 0) return 0;
    lines->list = malloc((size_t)segmentCount * sizeof *lines->list);
    if (!lines->list) return 0;
    for (int index = 0; index < segmentCount; index++) { const Segment *segment = &segments[index]; lines->list[index] = (LetterLine){ (float)segment->fromX, (float)segment->fromY, (float)segment->toX, (float)segment->toY }; }
    return lines->count = segmentCount;
}

// MARK: - Coverage

static void coverStrokes(Glyph *glyph, double pen) {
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
            uint8_t *at = &glyph->coverage[row * glyph->width + column];
            if (strength > *at) *at = strength;
        }
    }
}

const Glyph *glyphFor(const FontChoice *font, const Letter *letter, int scale, int part, uint32_t color) {
    static Glyph glyphs[GLYPH_SLOTS];
    static const Glyph nothing;
    const Face *face = letter->face;
    if (!face) return &nothing;
    double size = drawnSize(face, font->size) * scale;
    int isColored = face->font && factsOf(face->font)->isColored;
    if (isColored) part = 0;
    Glyph wanted = { .face = face->number, .glyph = face->font ? letter->glyph : letter->character, .size = (int)(size * 16 + 0.5) * 4 + part, .look = face->font ? (isColored ? color : 0) : (uint32_t)(font->weight >= 600) | (uint32_t)font->isItalic << 1 | (uint32_t)setFor(font)->isFixed << 2 };
    unsigned slot = ((unsigned)wanted.face * 2654435761u ^ wanted.glyph * 40503u ^ (unsigned)wanted.size * 97u ^ wanted.look * 31u) % GLYPH_SLOTS;
    Glyph *glyph = &glyphs[slot];
    if (glyph->isMade && glyph->face == wanted.face && glyph->glyph == wanted.glyph && glyph->size == wanted.size && glyph->look == wanted.look) return glyph;
    free(glyph->coverage);
    free(glyph->colors);
    *glyph = wanted;
    glyph->isMade = 1;
    double least[2] = { 1e9, 1e9 }, most[2] = { -1e9, -1e9 };
    if (face->font) {
        if (isColored && colorGlyph(face->font, letter->glyph, size, color, &glyph->colors, &glyph->left, &glyph->top, &glyph->width, &glyph->height)) return glyph;
        LineList lines = { NULL, 0 };
        FontMatrix matrix = { size * face->wide, 0, face->isSlanted ? size * 0.25 : 0, -size, part / 4.0, 0 };
        outlineGlyph(face->font, letter->glyph, face->weight, &matrix, &lines);
        thicken(&lines, (THICKER + face->heavier) * size + (face->isBolder ? size / 60 : 0));
        for (int index = 0; index < lines.count; index++) {
            const Line *line = &lines.list[index];
            least[0] = fmin(least[0], fmin(line->fromX, line->toX)); most[0] = fmax(most[0], fmax(line->fromX, line->toX));
            least[1] = fmin(least[1], fmin(line->fromY, line->toY)); most[1] = fmax(most[1], fmax(line->fromY, line->toY));
        }
        if (lines.count && most[0] - least[0] < 8000 && most[1] - least[1] < 8000) {
            glyph->left = (int)floor(least[0]); glyph->top = (int)floor(least[1]);
            glyph->width = (int)ceil(most[0]) - glyph->left + 1; glyph->height = (int)ceil(most[1]) - glyph->top + 1;
            glyph->coverage = calloc((size_t)glyph->width * (size_t)glyph->height, 1);
            if (glyph->coverage) coverLines(&lines, glyph->left, glyph->top, glyph->width, glyph->height, glyph->coverage); else glyph->width = glyph->height = 0;
        }
        free(lines.list);
        return glyph;
    }
    double pen = placeSegments(font, letter->character, setFor(font)->isFixed, scale, 1);
    if (pen <= 0) return glyph;
    for (int index = 0; index < segmentCount; index++) {
        const Segment *line = &segments[index];
        const double ends[2][2] = { { line->fromX, line->fromY }, { line->toX, line->toY } };
        for (int end = 0; end < 2; end++) for (int axis = 0; axis < 2; axis++) { if (ends[end][axis] < least[axis]) least[axis] = ends[end][axis]; if (ends[end][axis] > most[axis]) most[axis] = ends[end][axis]; }
    }
    double reach = pen * 0.7 + 1;
    glyph->left = (int)floor(least[0] - reach); glyph->top = (int)floor(least[1] - reach);
    glyph->width = (int)ceil(most[0] + reach) - glyph->left; glyph->height = (int)ceil(most[1] + reach) - glyph->top;
    glyph->coverage = calloc((size_t)glyph->width * (size_t)glyph->height, 1);
    if (glyph->coverage) coverStrokes(glyph, pen); else glyph->width = glyph->height = 0;
    return glyph;
}

// For tests on another computer: where the fonts are.
void useFontFolder(const char *folder) {
    setenv("X51_FONTS", folder, 1);
    memset(opened, 0, sizeof opened);       // those that are open stay so; it is done once or twice
    fontChange++;
}

// MARK: - A page's own fonts

int beginFonts(Document *document) {
    int count = 0;
    for (WebFont *font = document->fonts; font; font = font->next) {
        if (font->state != FontWanted) continue;
        if (font->tried == font->addressCount) { font->state = FontFailed; continue; }
        font->source = (ScriptFile){ .address = font->addresses[font->tried++], .state = FileWanted };
        font->state = FontLoading;
        count++;
        if (strncmp(font->source.address, "data:", 5) == 0) {
            Buffer inside = { 0 };
            decodeInside(font->source.address, &inside);
            font->source.text = inside.bytes; font->source.length = inside.length;
            font->source.state = inside.bytes ? FileHere : FileFailed;
        }
    }
    return count;
}

int takeFonts(Document *document) {
    int isChanged = 0;
    for (WebFont *font = document->fonts; font; font = font->next) {
        if (font->state != FontLoading || (font->source.state != FileHere && font->source.state != FileFailed)) continue;
        if (font->source.state == FileHere) font->file = readFontFile((const uint8_t *)font->source.text, font->source.length);
        free((char *)font->source.text);
        font->source.text = NULL;
        font->state = font->file ? FontHere : font->tried < font->addressCount ? FontWanted : FontFailed;
        if (font->state != FontWanted) { isChanged = 1; document->fontChange++; }
    }
    if (isChanged) document->wantsLayout = 1;
    return isChanged;
}

void freeFonts(Document *document) {
    for (WebFont *font = document->fonts; font; font = font->next) {
        if (font->file) { forgetFaces(font->file); closeFontFile(font->file); }
        if (font->state == FontLoading) free((char *)font->source.text);
    }
    if (pageFonts == document->fonts) { pageFonts = NULL; fontChange++; }
    document->fonts = NULL;
}
