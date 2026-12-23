// What a terminal shows beyond ASCII: boxes, blocks, dots, signs and letters with accents. Boxes
// and blocks fill their cells to the edge, so that they join; the rest is drawn with Meridian's pen.
#include <math.h>
#include <stddef.h>
#include "Drawing.h"

typedef struct { const Font *font; const Surface *target; int x, y; uint32_t ink; double scale, pen; } Place;

// MARK: - Boxes

// U+2500 ... U+257F: two bits each for the arms up, right, down and left; 1 light, 2 heavy, 3 double. 0: a slope.
static const uint8_t boxes[128] = {
    0x44, 0x88, 0x11, 0x22, 0x44, 0x88, 0x11, 0x22, 0x44, 0x88, 0x11, 0x22, 0x14, 0x18, 0x24, 0x28,
    0x50, 0x90, 0x60, 0xA0, 0x05, 0x09, 0x06, 0x0A, 0x41, 0x81, 0x42, 0x82, 0x15, 0x19, 0x16, 0x25,
    0x26, 0x1A, 0x29, 0x2A, 0x51, 0x91, 0x52, 0x61, 0x62, 0x92, 0xA1, 0xA2, 0x54, 0x94, 0x58, 0x98,
    0x64, 0xA4, 0x68, 0xA8, 0x45, 0x85, 0x49, 0x89, 0x46, 0x86, 0x4A, 0x8A, 0x55, 0x95, 0x59, 0x99,
    0x56, 0x65, 0x66, 0x96, 0x5A, 0xA5, 0x69, 0x9A, 0xA9, 0xA6, 0x6A, 0xAA, 0x44, 0x88, 0x11, 0x22,
    0xCC, 0x33, 0x1C, 0x34, 0x3C, 0xD0, 0x70, 0xF0, 0x0D, 0x07, 0x0F, 0xC1, 0x43, 0xC3, 0x1D, 0x37,
    0x3F, 0xD1, 0x73, 0xF3, 0xDC, 0x74, 0xFC, 0xCD, 0x47, 0xCF, 0xDD, 0x77, 0xFF, 0x14, 0x50, 0x41,
    0x05, 0x00, 0x00, 0x00, 0x40, 0x01, 0x04, 0x10, 0x80, 0x02, 0x08, 0x20, 0x48, 0x21, 0x84, 0x12
};
enum { Light = 1, Heavy = 2, Double = 3 };
#define GAP 2       // from the middle to each of two lines

// A line from `from` to `to`, both included, `across` from the edge the arm runs along.
static void drawBar(const Place *place, int isUpright, int across, int from, int to, int width) {
    if (from > to) { int other = from; from = to; to = other; }
    if (isUpright) fill(place->target, place->x + across, place->y + from, width, to - from + 1, place->ink);
    else fill(place->target, place->x + from, place->y + across, to - from + 1, width, place->ink);
}

static void drawBox(const Place *place, unsigned arms) {
    const int width = place->font->cellWidth, height = place->font->cellHeight;
    for (int arm = 0; arm < 4; arm++) {
        int weight = arms >> arm * 2 & 3, isUpright = !(arm & 1), sign = arm == 0 || arm == 3 ? -1 : 1;    // up, right, down, left
        int before = arms >> (isUpright ? 6 : 0) & 3, after = arms >> (isUpright ? 2 : 4) & 3;      // the arms on either side: left and right, or up and down
        int middle = (isUpright ? height : width) / 2, center = (isUpright ? width : height) / 2;
        int edge = sign < 0 ? 0 : (isUpright ? height : width) - 1;
        if (!weight) continue;
        if (weight == Double) {
            for (int side = -1; side <= 1; side += 2) {
                int near = side < 0 ? before : after, far = side < 0 ? after : before;
                int start = near == Double ? middle + sign * GAP : !near && far == Double ? middle - sign * GAP : middle;
                drawBar(place, isUpright, center + side * GAP, start, edge, 1);
            }
            continue;
        }
        int hasOpposite = (arms >> ((arm + 2) & 3) * 2 & 3) != 0, start = middle;
        if (!hasOpposite && before == Double && after == Double) start = middle + sign * GAP;
        else if (!hasOpposite && (before == Double || after == Double)) start = middle - sign * GAP;
        else if (before == Heavy || after == Heavy) start = middle - sign;
        drawBar(place, isUpright, weight == Heavy ? center - 1 : center, start, edge, weight == Heavy ? 3 : 1);
    }
}

static void drawBend(const Place *place, unsigned arms) {
    const int width = place->font->cellWidth, height = place->font->cellHeight, middle = width / 2, center = height / 2;
    const int isDown = (arms & 0x10) != 0, isRight = (arms & 0x04) != 0, radius = width - middle - 1;
    double turnX = place->x + middle + 0.5 + (isRight ? radius : -radius), turnY = place->y + center + 0.5 + (isDown ? radius : -radius);
    double from = isDown ? (isRight ? M_PI : 1.5 * M_PI) : isRight ? 0.5 * M_PI : 0;
    drawBar(place, 1, middle, isDown ? center + radius : 0, isDown ? height - 1 : center - radius, 1);
    if (isRight ? middle + radius < width : middle - radius >= 0) drawBar(place, 0, center, isRight ? middle + radius : 0, isRight ? width - 1 : middle - radius, 1);
    drawArc(place->target, turnX, turnY, radius, from, from + 0.5 * M_PI, 1, place->ink);
}

// MARK: - Blocks and dots

static uint32_t mixed(uint32_t ink, uint32_t paper, int quarters) {
    uint32_t result = 0;
    for (int shift = 0; shift < 32; shift += 8) result |= ((ink >> shift & 255) * (uint32_t)quarters + (paper >> shift & 255) * (uint32_t)(4 - quarters)) / 4 << shift;
    return result;
}

static void drawBlock(const Place *place, uint32_t letter, uint32_t paper) {
    static const uint8_t quadrants[10] = { 4, 8, 1, 13, 9, 7, 11, 2, 6, 14 };       // 1: upper left, 2: upper right, 4 and 8 below
    const int x = place->x, y = place->y, width = place->font->cellWidth, height = place->font->cellHeight, middle = width / 2, center = height / 2;
    if (letter == 0x2580) fill(place->target, x, y, width, center, place->ink);
    else if (letter <= 0x2588) { int part = (height * (int)(letter - 0x2580) + 4) / 8; fill(place->target, x, y + height - part, width, part, place->ink); }
    else if (letter <= 0x258F) fill(place->target, x, y, (width * (int)(0x2590 - letter) + 4) / 8, height, place->ink);
    else if (letter == 0x2590) fill(place->target, x + middle, y, width - middle, height, place->ink);
    else if (letter <= 0x2593) fill(place->target, x, y, width, height, mixed(place->ink, paper, (int)(letter - 0x2590)));
    else if (letter == 0x2594) fill(place->target, x, y, width, (height + 4) / 8, place->ink);
    else if (letter == 0x2595) fill(place->target, x + width - (width + 4) / 8, y, (width + 4) / 8, height, place->ink);
    else for (int part = 0; part < 4; part++) {
        if (quadrants[letter - 0x2596] >> part & 1) fill(place->target, part & 1 ? x + middle : x, part & 2 ? y + center : y, part & 1 ? width - middle : middle, part & 2 ? height - center : center, place->ink);
    }
}

static void drawDots(const Place *place, unsigned dots) {
    static const uint8_t columns[8] = { 0, 0, 0, 1, 1, 1, 0, 1 }, rows[8] = { 0, 1, 2, 0, 1, 2, 3, 3 };
    const int width = place->font->cellWidth, height = place->font->cellHeight;
    for (int dot = 0; dot < 8; dot++) if (dots >> dot & 1) fill(place->target, place->x + width * (1 + 2 * columns[dot]) / 4 - 1, place->y + height * (3 + 4 * rows[dot]) / 18, 2, 2, place->ink);
}

// MARK: - Signs, as strokes like Meridian's own (X51/Web/Meridian.h)

typedef struct { uint16_t letter; uint8_t disc; const char *strokes; } Sign;    // disc: tenths of a unit across, in the middle
static const Sign signs[] = {
    { 0xA1, 0, "4242 454b" }, { 0xA2, 0, "86~8545~0508~0b4b~8b8a 434d" }, { 0xA3, 0, "83~8131~2125~282b~0b0b8b 0666" }, { 0xA4, 0, "4555~65~6666~68~5959~29~2828~25~4545 0315 8373 0b19 8b79" },
    { 0xA5, 0, "014681 464b 1777 1979" }, { 0xA6, 0, "4145 484c" }, { 0xA7, 0, "72~2024~2666~8869~6b1a 35~1517~1959 55~7577" }, { 0xA9, 0, "42~0207~0c4c~8c87~8242 65~3337~3b69" },
    { 0xAB, 0, "451749 85578b" }, { 0xAC, 0, "17777a" }, { 0xAE, 0, "42~0207~0c4c~8c87~8242 3a3454~7456~5737 476a" }, { 0xB0, 0, "31~1113~1535~5553~5131" }, { 0xB1, 0, "1676 4349 1b7b" },
    { 0xB2, 0, "11~4041~433555" }, { 0xB3, 0, "1151~5333~5545~1515" }, { 0xB4, 0, "6143" }, { 0xB5, 0, "050e 08~0b4b~8b88 858b" }, { 0xB6, 0, "7b71 51~1113~1656 515b" }, { 0xB7, 24, NULL },
    { 0xB9, 0, "224145" }, { 0xBB, 0, "054709 458749" }, { 0xBF, 0, "4242 45~4707~0b4b~8b8a" }, { 0xC6, 0, "0b3141 8141 414b8b 1747 4676" }, { 0xD0, 0, "010b41 0141~8186~8b4b0b 0646" }, { 0xD7, 0, "1579 1975" },
    { 0xDE, 0, "010b 0343~8346~8a0909" }, { 0xDF, 0, "0b03~0151~7143~4575~897b~5b3a" }, { 0xE6, 0, "05~4547~47~474b 47~0709~0b4a 4888~8545 48~4b8a" }, { 0xF0, 0, "2161 2363 41~8186~8b4b~0b08~0545~7577" },
    { 0xF7, 0, "0787 4343 4b4b" }, { 0xFE, 0, "010e 45~8588~8b4b~0b08~0545" }, { 0x131, 0, "25454b 1b7b" }, { 0x192, 0, "72~4146~4c1e 1666" }, { 0x394, 0, "410b8b41" }, { 0x3A9, 0, "0b2b~0106~0141~8186~8b6b8b" }, { 0x3BB, 0, "11~31467b 460b" },
    { 0x3BC, 0, "050e 08~0b4b~8b88 858b" }, { 0x3C0, 0, "0585 252b 656b" }, { 0x2010, 0, "1777" }, { 0x2011, 0, "1777" }, { 0x2012, 0, "0787" }, { 0x2013, 0, "0787" }, { 0x2014, 0, "0787" }, { 0x2015, 0, "0787" },
    { 0x2018, 0, "5134" }, { 0x2019, 0, "4134" }, { 0x201A, 0, "4a3d" }, { 0x201C, 0, "3114 7154" }, { 0x201D, 0, "2114 6154" }, { 0x201E, 0, "2a1d 6a5d" }, { 0x2020, 0, "414b 1575" }, { 0x2022, 45, NULL }, { 0x2023, 0, "" },
    { 0x2026, 0, "0b0b 4b4b 8b8b" }, { 0x2032, 0, "5134" }, { 0x2039, 0, "632769" }, { 0x203A, 0, "236729" }, { 0x20AC, 0, "82~4126~2b8a 0555 0757" }, { 0x2122, 0, "0141 2126 56517481" },
    { 0x2190, 0, "870734 0739" }, { 0x2191, 0, "4b4114 4174" }, { 0x2192, 0, "078754 8759" }, { 0x2193, 0, "414b18 4b78" }, { 0x2194, 0, "0787 240729 648769" }, { 0x2195, 0, "414b 144174 184b78" },
    { 0x21B5, 0, "828808 3508 3b08" }, { 0x21D2, 0, "0565 0969 538757 5b87" }, { 0x21E7, 0, "4106363b5b568641" }, { 0x2200, 0, "014b81 2666" }, { 0x2205, 0, "42~0207~0c4c~8c87~8242 0c82" },
    { 0x2212, 0, "0787" }, { 0x2217, 0, "4349 1579 1975" }, { 0x2219, 30, NULL }, { 0x221A, 0, "07173b61 6181" }, { 0x221E, 0, "47~2404~0707~0a27~2a47~6484~8787~8a67~6a47" }, { 0x2248, 0, "05~2345~6785 09~2749~6b89" },
    { 0x2260, 0, "0585 0989 622c" }, { 0x2261, 0, "0484 0787 0a8a" }, { 0x2264, 0, "730577 0989" }, { 0x2265, 0, "138517 0989" }, { 0x2318, 0, "2529696525 25~0503~0323~2325 65~6383~8385~8565 69~8989~8b6b~6b69 29~2b2b~0b09~0929" },
    { 0x23CE, 0, "828808 3508 3b08" }, { 0x23F5, 0, "" }, { 0x23F8, 0, "242a 646a" }, { 0x23F9, 0, "" }, { 0x23FA, 75, NULL }, { 0x23BF, 0, "404787" },
    { 0x25A0, 0, "" }, { 0x25A1, 0, "04848a0a04" }, { 0x25AA, 0, "" }, { 0x25AB, 0, "" }, { 0x25B2, 0, "" }, { 0x25B3, 0, "420a8a42" }, { 0x25B6, 0, "" }, { 0x25B7, 0, "13870b13" }, { 0x25B8, 0, "" }, { 0x25BA, 0, "" },
    { 0x25BC, 0, "" }, { 0x25BD, 0, "044c8404" }, { 0x25BE, 0, "" }, { 0x25C0, 0, "" }, { 0x25C1, 0, "73077b73" }, { 0x25C2, 0, "" }, { 0x25C4, 0, "" }, { 0x25C6, 0, "" }, { 0x25C7, 0, "42074c8742" },
    { 0x25CB, 0, "43~0307~0b4b~8b87~8343" }, { 0x25CC, 0, "43~0307~0b4b~8b87~8343" }, { 0x25CF, 75, NULL }, { 0x25E6, 0, "45~2527~2949~6967~6545" }, { 0x25EF, 0, "43~0307~0b4b~8b87~8343" },
    { 0x2605, 0, "412c85056c41 4149 3666" }, { 0x2606, 0, "412c85056c41" }, { 0x2610, 0, "03838b0b03" }, { 0x2611, 0, "03838b0b03 273964" }, { 0x2630, 0, "0484 0787 0a8a" }, { 0x2665, 0, "" },
    { 0x26A0, 0, "410b8b41 4548 4a4a" }, { 0x2713, 0, "083b82" }, { 0x2714, 0, "083b82 093c83" }, { 0x2715, 0, "038b 830b" }, { 0x2716, 0, "038b 830b 048c 840c" }, { 0x2717, 0, "038b 830b" }, { 0x2718, 0, "038b 830b 048c 840c" },
    { 0x2722, 0, "434b 0787" }, { 0x2726, 0, "42~4707~474c~4787~4742 4349 2767" }, { 0x2731, 0, "424c 0484 0a8a 048a 840a" }, { 0x2733, 0, "434b 0787 1379 7319" }, { 0x2736, 0, "424c 0489 8409" }, { 0x273B, 0, "424c 0489 8409 1777" },
    { 0x273D, 0, "424c 0489 8409" }, { 0x2764, 0, "" }, { 0x276E, 0, "72276c" }, { 0x276F, 0, "12671c" }, { 0x279C, 0, "078754 8759" }, { 0x27A4, 0, "138713 1b87 138747 1b47" },
    { 0x2B22, 75, NULL }, { 0, 0, NULL }
};

static int digit(char character) { return character <= '9' ? character - '0' : character - 'a' + 10; }

static void drawStrokes(const Place *place, const char *text) {
    double lastX = 0, lastY = 0, bendX = 0, bendY = 0;
    int hasLast = 0, hasBend = 0;
    while (*text) {
        if (*text == ' ') { hasLast = 0; text++; continue; }
        int bends = *text == '~';
        if (bends) text++;
        double x = place->x + (1.5 + digit(text[0])) * place->scale, y = place->y + (0.5 + digit(text[1]) * 1.5) * place->scale;
        text += 2;
        if (bends) { bendX = x; bendY = y; hasBend = 1; continue; }
        if (!hasLast && (!*text || *text == ' ')) drawLine(place->target, x, y, x, y, place->pen * 1.4, place->ink);
        else if (hasLast && hasBend) {
            double fromX = lastX, fromY = lastY;
            for (int step = 1; step <= 6; step++) {
                double t = step / 6.0, a = (1 - t) * (1 - t), b = 2 * t * (1 - t), c = t * t, nextX = a * lastX + b * bendX + c * x, nextY = a * lastY + b * bendY + c * y;
                drawLine(place->target, fromX, fromY, nextX, nextY, place->pen, place->ink);
                fromX = nextX; fromY = nextY;
            }
        } else if (hasLast) drawLine(place->target, lastX, lastY, x, y, place->pen, place->ink);
        lastX = x; lastY = y;
        hasLast = 1;
        hasBend = 0;
    }
}

// Those that are filled: rows of the cell's points, as wide as the shape is there.
static int drawFilled(const Place *place, uint32_t letter) {
    const int width = place->font->cellWidth, height = place->font->cellHeight, size = width - 2;
    const int isSmall = letter == 0x25AA || letter == 0x25AB || letter == 0x25B8 || letter == 0x2023 || letter == 0x25BE || letter == 0x25C2, side = isSmall ? size * 2 / 3 : size;
    const int left = place->x + (width - side) / 2, top = place->y + (height - side + 1) / 2;
    for (int row = 0; row < side; row++) {
        int fromMiddle = 2 * row + 1 > side ? 2 * row + 1 - side : side - 2 * row - 1, from = 0, wide = side;    // fromMiddle: twice the distance
        switch (letter) {
        case 0x25A0: case 0x23F9: case 0x25AA: case 0x25AB: break;
        case 0x25B2: wide = row + 1; from = (side - wide) / 2; break;
        case 0x25BC: case 0x25BE: wide = side - row; from = (side - wide) / 2; break;
        case 0x25B6: case 0x23F5: case 0x2023: case 0x25B8: case 0x25BA: wide = side - fromMiddle; break;
        case 0x25C0: case 0x25C2: case 0x25C4: wide = side - fromMiddle; from = side - wide; break;
        case 0x25C6: wide = side - fromMiddle; from = (side - wide) / 2; break;
        case 0x2665: case 0x2764: if (row >= side / 3) { wide = side - (row - side / 3) * 3 / 2; from = (side - wide) / 2; } break;
        default: return 0;
        }
        if (wide > 0) fill(place->target, left + from, top + row, wide, 1, place->ink);
    }
    return 1;
}

// MARK: - Letters with accents

static const char latin[] = "AAAAAA?CEEEEIIII?NOOOOO?OUUUUY??aaaaaa?ceeeeiiii?nooooo?ouuuuy?y";
static const char latinAccents[] = "`'^~:o?,`'^:`'^:?~`'^~:?/`'^:'??`'^~:o?,`'^:`'^:?~`'^~:?/`'^:'?:";
static const char extended[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static const char extendedAccents[] = "--uu;;''^^..vvvv//--uu..;;vv^^uu..,,^^//~~--uu;;.   ^^,, '',,vv  //'',,vv   --uu\"\"  '',,vv''^^,,vv,,vv//~~--uuoo\"\";;^^^^:''..vv ";

static void drawAccent(const Place *place, char accent, int isTall) {
    const double scale = place->scale, middle = place->x + 5.5 * scale, top = place->y + (isTall ? 0.3 : 3.2) * scale, low = top + 2.4 * scale, pen = place->pen * (isTall ? 0.85 : 1);
    const Surface *target = place->target;
    const uint32_t ink = place->ink;
    switch (accent) {
    case '`': drawLine(target, middle - 1.6 * scale, top, middle + 0.8 * scale, low, pen, ink); break;
    case '\'': drawLine(target, middle + 1.6 * scale, top, middle - 0.8 * scale, low, pen, ink); break;
    case '"': drawLine(target, middle, top, middle - 1.6 * scale, low, pen, ink); drawLine(target, middle + 3 * scale, top, middle + 1.4 * scale, low, pen, ink); break;
    case '^': drawLine(target, middle - 2.2 * scale, low, middle, top, pen, ink); drawLine(target, middle, top, middle + 2.2 * scale, low, pen, ink); break;
    case 'v': case 'u': drawLine(target, middle - 2.2 * scale, top, middle, low, pen, ink); drawLine(target, middle, low, middle + 2.2 * scale, top, pen, ink); break;
    case '~':
        drawLine(target, middle - 2.8 * scale, low - 0.4 * scale, middle - 1.2 * scale, top + 0.5 * scale, pen, ink);
        drawLine(target, middle - 1.2 * scale, top + 0.5 * scale, middle + 1.2 * scale, low - 0.5 * scale, pen, ink);
        drawLine(target, middle + 1.2 * scale, low - 0.5 * scale, middle + 2.8 * scale, top + 0.4 * scale, pen, ink);
        break;
    case ':': drawLine(target, middle - 2 * scale, top + scale, middle - 2 * scale, top + scale, pen * 1.4, ink); drawLine(target, middle + 2 * scale, top + scale, middle + 2 * scale, top + scale, pen * 1.4, ink); break;
    case '.': drawLine(target, middle, top + scale, middle, top + scale, pen * 1.4, ink); break;
    case '-': drawLine(target, middle - 2 * scale, top + scale, middle + 2 * scale, top + scale, pen, ink); break;
    case 'o': drawArc(target, middle, top + 1.1 * scale, 1.4 * scale, 0, 2 * M_PI, pen * 0.8, ink); break;
    case '/': drawLine(target, middle - 3.4 * scale, place->y + 17 * scale, middle + 3.4 * scale, place->y + (isTall ? 2 : 8) * scale, pen, ink); break;
    case ',': case ';': drawLine(target, middle + (accent == ';' ? 2.5 : 0.4) * scale, place->y + 17 * scale, middle + (accent == ';' ? 1.8 : -0.8) * scale, place->y + 20.5 * scale, pen, ink); break;
    default: break;
    }
}

int drawSymbol(const Font *font, const Surface *target, int x, int y, uint32_t letter, uint32_t ink, uint32_t paper) {
    const Place place = { font, target, x, y, ink, font->cellWidth / 11.0, font->cellWidth * 0.155 };
    if (letter >= 0x2500 && letter < 0x2580) {
        unsigned arms = boxes[letter - 0x2500];
        if (letter >= 0x256D && letter <= 0x2570) drawBend(&place, arms);
        else if (arms) drawBox(&place, arms);
        else {
            if (letter != 0x2572) drawLine(target, x + 0.5, y + font->cellHeight - 0.5, x + font->cellWidth - 0.5, y + 0.5, 1, ink);
            if (letter != 0x2571) drawLine(target, x + 0.5, y + 0.5, x + font->cellWidth - 0.5, y + font->cellHeight - 0.5, 1, ink);
        }
        return 1;
    }
    if (letter >= 0x2580 && letter < 0x25A0) { drawBlock(&place, letter, paper); return 1; }
    if (letter >= 0x2800 && letter < 0x2900) { drawDots(&place, letter & 0xFF); return 1; }
    if (letter == 0xA0 || (letter >= 0x2000 && letter <= 0x200A) || letter == 0x202F) return 1;     // spaces
    for (const Sign *sign = signs; sign->letter; sign++) {
        if (sign->letter != letter) continue;
        if (sign->disc) { double middle = x + font->cellWidth / 2.0, center = y + 11 * place.scale; drawLine(target, middle, center, middle, center, sign->disc / 10.0 * place.scale, ink); }
        else if (!*sign->strokes) drawFilled(&place, letter);
        else drawStrokes(&place, sign->strokes);
        return 1;
    }
    char base = 0, accent = ' ';
    if (letter >= 0xC0 && letter < 0x100) { base = latin[letter - 0xC0]; accent = latinAccents[letter - 0xC0]; }
    else if (letter >= 0x100 && letter < 0x180) { base = extended[letter - 0x100]; accent = extendedAccents[letter - 0x100]; }
    if (!base || base == '?') return 0;
    if (base == 'i' && accent != ';') drawStrokes(&place, "25454b 1b7b"); else drawCell(font, target, x, y, (unsigned char)base, ink);
    int isTall = base < 'a' || base == 'b' || base == 'd' || base == 'f' || base == 'h' || base == 'k' || base == 'l' || base == 't';
    drawAccent(&place, accent, isTall);
    return 1;
}
