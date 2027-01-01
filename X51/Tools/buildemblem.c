// Runs on the Mac at build time: draws the emblem of the Mach5 and X51, a mothership on its way
// round the globe, with nothing but arithmetic. A FILE that ends in .png becomes a picture for
// the Mac, any other one an icon for X51 (see buildicons.c).
//
//   buildemblem FILE PIXELS MARGIN [named]     MARGIN: around the tile, in thousandths of the width
// With "named" it is what a computer shows when it starts: on black, the emblem and below it "X51 OS".
#include <ImageIO/ImageIO.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double red, green, blue; } Color;

static Color color(uint32_t code) { return (Color){ (code >> 16 & 255) / 255.0, (code >> 8 & 255) / 255.0, (code & 255) / 255.0 }; }
static double limited(double value) { return value < 0 ? 0 : value > 1 ? 1 : value; }
static double smooth(double from, double to, double value) { value = limited((value - from) / (to - from)); return value * value * (3 - 2 * value); }
static Color mixed(Color one, Color other, double portion) {
    portion = limited(portion);
    return (Color){ one.red + (other.red - one.red) * portion, one.green + (other.green - one.green) * portion, one.blue + (other.blue - one.blue) * portion };
}
static Color lit(Color one, Color light, double strength) {     // never quite white, however much light there is
    return (Color){ 1 - (1 - one.red) * (1 - limited(light.red * strength)), 1 - (1 - one.green) * (1 - limited(light.green * strength)), 1 - (1 - one.blue) * (1 - limited(light.blue * strength)) };
}
static Color dimmed(Color one, double portion) { return (Color){ one.red * portion, one.green * portion, one.blue * portion }; }

// MARK: - Irregularity

static double chance(int x, int y, int z) {
    uint32_t value = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2147483647u;
    value = (value ^ value >> 13) * 1274126177u;
    return ((value ^ value >> 16) & 0xFFFFFF) / (double)0xFFFFFF;
}
static double noise(double x, double y, double z) {
    int column = (int)floor(x), row = (int)floor(y), layer = (int)floor(z);
    double sum = 0, a = smooth(0, 1, x - column), b = smooth(0, 1, y - row), c = smooth(0, 1, z - layer);
    for (int corner = 0; corner < 8; corner++)
        sum += chance(column + (corner & 1), row + (corner >> 1 & 1), layer + (corner >> 2)) * (corner & 1 ? a : 1 - a) * (corner & 2 ? b : 1 - b) * (corner & 4 ? c : 1 - c);
    return sum;
}
static double roughness(double x, double y, double z) { // 0 ... 1
    double sum = 0, weight = 0.5;
    for (int octave = 0; octave < 5; octave++, weight /= 2, x *= 2.03, y *= 2.03, z *= 2.03) sum += weight * noise(x, y, z);
    return sum / 0.96875;
}

// MARK: - The globe

#define GLOBE_X 0.5
#define GLOBE_Y 0.615
#define GLOBE_RADIUS 0.315

// Coasts, longitude and latitude in degrees; noise makes them as ragged as coasts are.
static const double northAmerica[] = { -168,66, -156,71, -128,70, -110,68, -95,69, -82,68, -85,64, -94,60, -92,57, -82,55, -80,51, -78,55, -78,62, -70,61, -64,59, -56,52, -65,49, -60,46,
    -66,44, -70,42, -74,40, -76,35, -81,31, -80,25, -82,28, -84,30, -90,29, -97,27, -97,21, -94,18, -90,21, -87,21, -88,16, -83,15, -83,10, -79,9, -77,8, -82,7, -86,11, -92,14, -97,16,
    -105,20, -109,25, -113,31, -115,31, -110,23, -115,29, -118,34, -124,40, -124,48, -132,55, -140,60, -152,59, -160,56, -158,60, -165,62 };
static const double southAmerica[] = { -78,8, -72,12, -62,10, -52,5, -50,0, -44,-3, -35,-6, -39,-14, -41,-22, -48,-26, -54,-34, -58,-38, -65,-42, -68,-50, -69,-55, -74,-50, -73,-40, -71,-30,
    -70,-18, -76,-14, -81,-5, -80,0, -77,4 };
static const double greenland[] = { -55,60, -45,60, -40,65, -22,70, -18,78, -30,83, -60,82, -70,77, -55,70 };
static const double cuba[] = { -85,22, -80,22, -75,19.5, -74,20.5, -80,23.5 };
static const double hispaniola[] = { -74,18, -68.5,18, -69,20, -73,20 };
static const double africa[] = { -17,15, -16,22, -10,30, -6,35, 10,37, 20,32, 32,31, 35,27, 43,12, 51,11, 40,-5, 35,-20, 27,-33, 18,-34, 12,-17, 9,0, 5,5, -8,4 };

static int isInside(const double *corners, size_t size, double x, double y) {
    int inside = 0, count = (int)(size / sizeof corners[0] / 2);
    for (int index = 0, last = count - 1; index < count; last = index++) {
        const double *a = corners + index * 2, *b = corners + last * 2;
        if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) inside = !inside;
    }
    return inside;
}
#define IS_IN(land) isInside(land, sizeof land, longitude, latitude)

static Color globe(double x, double y) {    // from its middle, in radii, y down
    const double sunX = -0.52, sunY = 0.50, sunZ = 0.69, turn = -78 * M_PI / 180, tilt = 6 * M_PI / 180;
    double z = sqrt(fmax(0, 1 - x * x - y * y)), up = -y;
    double north = up * cos(tilt) + z * sin(tilt), toward = z * cos(tilt) - up * sin(tilt);
    double latitude = asin(fmax(-1, fmin(1, north))) * 180 / M_PI, longitude = (atan2(x, toward) + turn) * 180 / M_PI;
    double east = sin(longitude * M_PI / 180) * cos(latitude * M_PI / 180), west = cos(longitude * M_PI / 180) * cos(latitude * M_PI / 180);
    longitude += (roughness(east * 9 + 20, west * 9 + 20, north * 9 + 20) - 0.5) * 9;
    latitude += (roughness(east * 9 + 50, west * 9 + 50, north * 9 + 50) - 0.5) * 9;

    double height = roughness(east * 5 + 9, west * 5 + 9, north * 5 + 9);
    int isIce = IS_IN(greenland) || latitude < -68, isLand = isIce || IS_IN(northAmerica) || IS_IN(southAmerica) || IS_IN(africa) || IS_IN(cuba) || IS_IN(hispaniola);
    Color surface = mixed(color(0x0B3F9E), color(0x1C74D6), height * 1.3 - 0.2);
    if (isLand) {
        double dryness = smooth(0.42, 0.62, height) * smooth(6, 26, fabs(latitude + 2));
        surface = mixed(mixed(color(0x2F9E54), color(0x57B85A), height), color(0xD9B56C), dryness);
        surface = mixed(surface, color(0xE4EEF2), isIce ? 1 : smooth(54, 68, latitude));
    }
    double cloud = smooth(0.53, 0.72, roughness(east * 3.4 + 31, west * 3.4 + 31, north * 7 + 31));
    surface = mixed(surface, color(0xFFFFFF), cloud * 0.8);

    double sun = x * sunX + up * sunY + z * sunZ, day = smooth(-0.22, 0.75, sun);
    Color result = mixed(dimmed(mixed(surface, color(0x0A1C58), 0.7), 0.3), surface, day);
    double glance = pow(fmax(0, 2 * sun * z - sunZ), 26);       // the sun in the water
    if (!isLand) result = lit(result, color(0xBFE6FF), glance * 0.55);
    return lit(result, color(0x58C4FF), pow(1 - z, 2.6) * (0.2 + 0.85 * day));     // the air, thickest at the edge
}

// MARK: - The course and the ship

#define TILT 0.24           // both lean by this, in radians
#define COURSE_WIDTH 0.425
#define COURSE_HEIGHT 0.205
#define SHIP_X 0.545
#define SHIP_Y 0.335
#define SHIP_SIZE 1.12

// The light the ship leaves behind it: from the ship, at the top, to the left, behind the globe
// and out again on the right. `strength` is how bright it is here.
static double trail(double x, double y, int isInFront) {
    double dx = x - GLOBE_X, dy = y - GLOBE_Y, along = dx * cos(TILT) - dy * sin(TILT), across = dx * sin(TILT) + dy * cos(TILT);
    double angle = atan2(-across / COURSE_HEIGHT, along / COURSE_WIDTH);        // a quarter turn is the top, half a turn the left
    double way = angle - M_PI / 2;
    if (way < 0) way += 2 * M_PI;
    way /= 2 * M_PI;                                                            // 0 at the ship, 1 once round
    if ((across <= 0) != isInFront) return 0;
    double fromCenter = hypot(along / COURSE_WIDTH, across / COURSE_HEIGHT);
    double slope = hypot(along / (COURSE_WIDTH * COURSE_WIDTH), across / (COURSE_HEIGHT * COURSE_HEIGHT)) / fmax(fromCenter, 1e-6);
    double distance = fabs(fromCenter - 1) / fmax(slope, 1e-6), width = 0.017 * pow(1 - way, 1.3) + 0.0016;
    double fade = pow(1 - way, 1.15) * (1 - smooth(0.86, 0.97, way));
    double light = (exp(-pow(distance / width, 2)) + 0.4 * exp(-distance / (width * 2.4))) * fade;
    // Ahead of the ship it dies away softly, or its start would be a hard line across the globe.
    const double widest = 0.017 + 0.0016;
    double ahead = isInFront ? smooth(0.90, 1, way) : 0;
    return light + (exp(-pow(distance / widest, 2)) + 0.4 * exp(-distance / (widest * 2.4))) * ahead;
}

static double ellipse(double x, double y, double width, double height) { return hypot(x / width, y / height); }

// Draws over `under`; x to the right along the ship, y up. The ship is seen from a little below.
static Color ship(Color under, double x, double y, double pixel) {
    const Color dark = color(0x1B2540), steel = color(0x8FA2C4), bright = color(0xF4F8FF), cyan = color(0x62E0FF), warm = color(0xFFC46B);
    double discWidth = 0.325, discHeight = 0.082, disc = ellipse(x, y, discWidth, discHeight);
    Color result = under;

    // Light all around it, most where it meets what little air there is.
    result = lit(result, cyan, 0.42 * exp(-fmax(0, disc - 1) * 3.4) * (0.45 + 0.55 * smooth(-0.1, 0.33, x)));

    // The bridge on top.
    double bridgeY = y - 0.112, bridge = ellipse(x, bridgeY, 0.078, 0.052);
    if (bridgeY > -0.02) {
        double z = sqrt(fmax(0, 1 - bridge * bridge)), light = limited(-0.5 * x / 0.078 + 0.62 * bridgeY / 0.052 + 0.55 * z);
        Color glass = lit(mixed(color(0x0E3D78), color(0x5FD2F8), light), color(0xFFFFFF), pow(light, 9) * 0.9);
        result = mixed(result, glass, 1 - smooth(1 - pixel / 0.052, 1 + pixel / 0.052, bridge));
    }
    // The upper hull, a flat cone with steps in it.
    double hullTop = 0.026 + 0.092 * pow(limited(1 - pow(fabs(x) / 0.262, 2.1)), 0.75);
    if (fabs(x) < 0.262 && y > 0) {
        double portion = y / hullTop, light = limited(0.62 - x / 0.262 * 0.42 + (portion - 0.5) * 0.55);
        Color metal = light < 0.5 ? mixed(dark, steel, light * 2) : mixed(steel, bright, light * 2 - 1);
        if (fabs(portion - 0.62) < 0.035 || fabs(portion - 0.9) < 0.03) metal = dimmed(metal, 0.68);
        if (portion > 0.70 && portion < 0.82 && fabs(x) < 0.17 && fabs(fmod(x + 1, 0.026) - 0.013) < 0.0075) metal = warm;     // windows
        result = mixed(result, metal, 1 - smooth(hullTop - pixel, hullTop + pixel, y));
    }

    // The disc from below: a bright rim, plates, lamps, and the engine in the middle.
    if (disc < 1 + pixel / discHeight) {
        double light = limited(0.5 - x / discWidth * 0.30 + y / discHeight * 0.55);
        Color rim = light < 0.45 ? mixed(dark, steel, light / 0.45) : mixed(steel, bright, (light - 0.45) / 0.45);
        rim = lit(rim, cyan, 0.75 * smooth(0.18, 0.325, x));            // glowing at the front, from the speed
        double belly = ellipse(x, y + 0.009, discWidth * 0.90, discHeight * 0.80), angle = atan2((y + 0.009) / (discHeight * 0.80), x / (discWidth * 0.90));
        Color plates = mixed(color(0x3A4A74), color(0x141C34), smooth(0.35, 1, belly));
        if (belly > 0.44 && belly < 0.76) plates = dimmed(plates, 0.80 + 0.30 * smooth(-0.2, 0.2, sin(angle * 20)));
        if (fabs(belly - 0.44) < 0.025 || fabs(belly - 0.76) < 0.022) plates = mixed(plates, steel, 0.75);
        double lamp = fabs(remainder(angle, 2 * M_PI / 18)) / (M_PI / 18), lampDistance = hypot(lamp / 0.42, (belly - 0.88) / 0.062);
        plates = lit(plates, warm, exp(-lampDistance * lampDistance * 0.8) * 1.15);
        plates = lit(plates, cyan, 1.1 * exp(-pow(belly / 0.36, 2.6)));
        plates = lit(plates, color(0xFFFFFF), 1.0 * exp(-pow(belly / 0.20, 2.4)));
        Color whole = mixed(plates, rim, smooth(1 - pixel / discHeight, 1 + pixel / discHeight, belly));
        result = mixed(result, whole, 1 - smooth(1 - pixel / discHeight, 1 + pixel / discHeight, disc));
    }
    return result;
}

// MARK: - All of it

static const double stars[][3] = { { 0.10,0.20,1.0 }, { 0.20,0.09,0.7 }, { 0.33,0.14,0.5 }, { 0.90,0.11,0.8 }, { 0.71,0.08,0.6 }, { 0.93,0.62,0.6 }, { 0.07,0.48,0.6 },
    { 0.08,0.80,0.8 }, { 0.92,0.86,0.9 }, { 0.17,0.92,0.5 }, { 0.80,0.94,0.5 }, { 0.46,0.06,0.8 }, { 0.055,0.33,0.5 }, { 0.95,0.30,0.5 } };

static Color scene(double x, double y, double pixel) {  // 0 ... 1 across the tile
    Color result = mixed(color(0x070B22), color(0x1D2F78), y * 0.95);
    result = lit(result, color(0x6A46D8), 0.42 * exp(-pow(hypot(x - 0.12, y - 0.10) / 0.42, 2)));
    result = lit(result, color(0x1F8BD0), 0.30 * exp(-pow(hypot(x - 0.95, y - 0.30) / 0.38, 2)));
    for (size_t index = 0; index < sizeof stars / sizeof stars[0]; index++) {
        double distance = hypot(x - stars[index][0], y - stars[index][1]), size = 0.0034 * (0.5 + stars[index][2]);
        result = lit(result, color(0xE8F1FF), stars[index][2] * exp(-pow(distance / size, 2)));
    }
    const Color wake = color(0x7FE9FF), white = color(0xFFFFFF);
    double behind = trail(x, y, 0);
    result = lit(lit(result, wake, behind), white, behind * behind * 0.5);

    double globeX = (x - GLOBE_X) / GLOBE_RADIUS, globeY = (y - GLOBE_Y) / GLOBE_RADIUS, reach = hypot(globeX, globeY);
    double sunny = limited(0.62 + 0.45 * (-globeX * 0.7 - globeY * 0.7) / fmax(reach, 1e-6));
    result = lit(result, color(0x46B4FF), 0.75 * sunny * exp(-fmax(0, reach - 1) * 11));
    double shipX = (x - SHIP_X) * cos(TILT) - (y - SHIP_Y) * sin(TILT), shipY = -((x - SHIP_X) * sin(TILT) + (y - SHIP_Y) * cos(TILT));
    shipX /= SHIP_SIZE; shipY /= SHIP_SIZE;
    if (reach < 1 + pixel / GLOBE_RADIUS) {
        Color ground = reach < 1 ? globe(globeX, globeY) : globe(globeX / reach, globeY / reach);
        ground = dimmed(ground, 1 - 0.62 * exp(-pow(ellipse(shipX + 0.01, shipY + 0.10, 0.31, 0.085), 2)));   // the ship's shadow
        result = mixed(result, ground, 1 - smooth(1 - pixel / GLOBE_RADIUS, 1 + pixel / GLOBE_RADIUS, reach));
    }
    double front = trail(x, y, 1);
    result = lit(lit(result, wake, front), white, front * front * 0.8);
    return ship(result, shipX, shipY, pixel / SHIP_SIZE);
}

// How far outside the tile, whose corners are rounded as the Mac's are; negative inside.
static double tileDistance(double x, double y) {
    const double radius = 0.235;
    double dx = fmax(0, fabs(x - 0.5) - 0.5 + radius) / radius, dy = fmax(0, fabs(y - 0.5) - 0.5 + radius) / radius;
    double corner = pow(pow(dx, 2.4) + pow(dy, 2.4), 1 / 2.4);
    return dx > 0 || dy > 0 ? (corner - 1) * radius : fmax(fabs(x - 0.5), fabs(y - 0.5)) - 0.5;
}

static void drawPixel(int column, int row, int pixels, double margin, uint8_t result[4]) {
    int samples = pixels >= 512 ? 3 : pixels >= 128 ? 5 : 8;
    double sum[4] = { 0 }, width = 1 - 2 * margin, pixel = 0.6 / samples / pixels / width;
    for (int sample = 0; sample < samples * samples; sample++) {
        double x = ((column + (sample % samples + 0.5) / samples) / pixels - margin) / width, y = ((row + (sample / samples + 0.5) / samples) / pixels - margin) / width;
        double outside = tileDistance(x, y);
        if (outside > 0) { sum[3] += 0.42 * exp(-pow(fmax(0, tileDistance(x, y - 0.012)) / 0.022, 1.5)); continue; }
        Color seen = scene(x, y, pixel);
        seen = lit(seen, color(0xFFFFFF), 0.34 * smooth(-0.009, -0.004, outside) * (1 - y) + 0.07 * smooth(-0.009, -0.004, outside));  // the edge
        sum[0] += seen.red; sum[1] += seen.green; sum[2] += seen.blue; sum[3] += 1;
    }
    for (int channel = 0; channel < 4; channel++) result[channel] = (uint8_t)lround(limited(sum[channel] / (samples * samples)) * 255);
}

// MARK: - With the name below it

// The letters are lines with cut corners, 1 high, y down; they lean to the right, as if they flew. A line ends at a negative x.
#define LINE_END { -1, 0 }
#define LETTER_LINE 0.19            // how thick
#define LETTER_GAP 0.36
#define LETTER_LEAN 0.20
typedef struct { double width, lines[16][2]; } Letter;
static const Letter name[] = {
    { 0.92, { { 0,0 }, { 0.92,1 }, LINE_END, { 0.92,0 }, { 0.65,0.294 }, LINE_END, { 0.27,0.706 }, { 0,1 }, LINE_END, LINE_END } },     // the second line is broken where the first crosses it
    { 0.84, { { 0.84,0 }, { 0,0 }, { 0,0.44 }, { 0.64,0.44 }, { 0.84,0.62 }, { 0.84,0.82 }, { 0.64,1 }, { 0,1 }, LINE_END, LINE_END } },
    { 0.28, { { 0,0.18 }, { 0.28,0 }, { 0.28,1 }, LINE_END, LINE_END } },
    { 0.30, { LINE_END } },         // a space
    { 0.98, { { 0.2,0 }, { 0.78,0 }, { 0.98,0.2 }, { 0.98,0.8 }, { 0.78,1 }, { 0.2,1 }, { 0,0.8 }, { 0,0.2 }, { 0.2,0 }, LINE_END, LINE_END } },
    { 0.84, { { 0.84,0 }, { 0.2,0 }, { 0,0.17 }, { 0,0.33 }, { 0.2,0.5 }, { 0.64,0.5 }, { 0.84,0.67 }, { 0.84,0.83 }, { 0.64,1 }, { 0,1 }, LINE_END, LINE_END } },
};
#define NAME_LENGTH (sizeof name / sizeof name[0])

static double nameWidth(void) {
    double width = -LETTER_GAP;
    for (size_t index = 0; index < NAME_LENGTH; index++) width += name[index].width + LETTER_GAP;
    return width;
}
static double nameDistance(double x, double y) {    // to the middle of the nearest line
    double nearest = 1e9;
    x -= LETTER_LEAN * (0.5 - y);
    for (size_t index = 0; index < NAME_LENGTH; x -= name[index++].width + LETTER_GAP) {
        const double (*line)[2] = name[index].lines;
        for (; line[0][0] >= 0; line += 2) for (; line[1][0] >= 0; line++) {
            double dx = line[1][0] - line[0][0], dy = line[1][1] - line[0][1];
            double along = limited(((x - line[0][0]) * dx + (y - line[0][1]) * dy) / (dx * dx + dy * dy));
            nearest = fmin(nearest, hypot(x - line[0][0] - along * dx, y - line[0][1] - along * dy));
        }
    }
    return nearest;
}

#define EMBLEM_PART 0.76            // of the picture's width
#define NAME_PART 0.84
#define NAME_TOP 0.815

static void drawNamedPixel(int column, int row, int pixels, double margin, uint8_t result[4]) {
    int emblem = (int)lround(pixels * EMBLEM_PART), left = (pixels - emblem) / 2;
    const int samples = 6;
    double size = NAME_PART / nameWidth(), sum[3] = { 0 };
    memset(result, 0, 4);
    if (column >= left && column < left + emblem && row < emblem) drawPixel(column - left, row, emblem, margin, result);
    result[3] = 255;                // the emblem's shadow is black on black
    for (int sample = 0; sample < samples * samples; sample++) {
        double x = ((column + (sample % samples + 0.5) / samples) / pixels - (1 - NAME_PART) / 2) / size, y = ((row + (sample / samples + 0.5) / samples) / pixels - NAME_TOP) / size;
        double outside = nameDistance(x, y) - LETTER_LINE / 2;
        Color seen = { result[0] / 255.0, result[1] / 255.0, result[2] / 255.0 };
        if (outside <= 0) seen = y < 0.5 ? mixed(color(0xFFFFFF), color(0x8DEBFF), y * 2) : mixed(color(0x8DEBFF), color(0x3A86FF), y * 2 - 1);
        else seen = lit(seen, color(0x2F8BFF), 0.45 * exp(-outside * 9) * smooth(-0.55, -0.15, y));
        sum[0] += seen.red; sum[1] += seen.green; sum[2] += seen.blue;
    }
    for (int channel = 0; channel < 3; channel++) result[channel] = (uint8_t)lround(limited(sum[channel] / (samples * samples)) * 255);
}

static void putWord(FILE *file, uint32_t word) { for (int shift = 24; shift >= 0; shift -= 8) fputc(word >> shift & 255, file); }

static int writeIcon(const char *path, uint8_t *picture, int pixels) {
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    putWord(file, 0x49434F4E); putWord(file, (uint32_t)pixels); putWord(file, (uint32_t)pixels);
    for (const uint8_t *pixel = picture; pixel < picture + pixels * pixels * 4; pixel += 4) putWord(file, (uint32_t)pixel[3] << 24 | (uint32_t)pixel[0] << 16 | (uint32_t)pixel[1] << 8 | pixel[2]);
    return fclose(file) == 0;
}

static int writePicture(const char *path, uint8_t *picture, int pixels) {
    CGColorSpaceRef colors = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(picture, (size_t)pixels, (size_t)pixels, 8, (size_t)pixels * 4, colors, kCGImageAlphaPremultipliedLast);
    CGImageRef image = CGBitmapContextCreateImage(context);
    CFURLRef place = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), 0);
    CGImageDestinationRef file = CGImageDestinationCreateWithURL(place, CFSTR("public.png"), 1, NULL);
    if (!file) return 0;
    CGImageDestinationAddImage(file, image, NULL);
    return CGImageDestinationFinalize(file);
}

int main(int count, char **arguments) {
    int isNamed = count == 5 && strcmp(arguments[4], "named") == 0, pixels = count == 4 || isNamed ? atoi(arguments[2]) : 0;
    if (pixels < 1 || pixels > 4096) { fprintf(stderr, "usage: buildemblem FILE PIXELS MARGIN [named]\n"); return 1; }
    double margin = atof(arguments[3]) / 1000;
    uint8_t *picture = malloc((size_t)pixels * (size_t)pixels * 4);
    if (!picture) { perror("buildemblem"); return 1; }
    for (int row = 0; row < pixels; row++) for (int column = 0; column < pixels; column++) (isNamed ? drawNamedPixel : drawPixel)(column, row, pixels, margin, picture + (row * pixels + column) * 4);
    const char *ending = strrchr(arguments[1], '.');
    if (!(ending && strcmp(ending, ".png") == 0 ? writePicture : writeIcon)(arguments[1], picture, pixels)) { perror(arguments[1]); return 1; }
    return 0;
}
