// Namco's Galaxian board of 1979, which others built too and made Pac-Man run on: a Z80 at 3.072 MHz,
// 32 columns of tiles that each scroll by themselves, 8 sprites, 8 shots, stars, and sounds that are
// not a chip's but come from counters, timers, noise and capacitors on the board. Those are
// calculated here from the parts in its drawings.
#include <string.h>
#include "Arcade.h"

#define WIDTH 256
#define HEIGHT 224
#define FIRST_LINE 16               // the first that is shown
#define LINE_COUNT 264
#define CYCLES_PER_LINE 192
#define LEVEL_RATE 96000
#define LEVELS_PER_LINE 6
#define PICTURES_BEFORE_RESET 8
#define STAR_PERIOD 131071          // of the shift register the stars come from: 2^17 - 1

enum { SpritesFromTheirOwnChips, SpritesInTheUpperHalf };       // variants
enum { SoundTimer1, SoundTimer2, SoundTimer3, SoundHit, SoundNothing, SoundFire, SoundLouder1, SoundLouder2 };

typedef struct { double charge; int isRising; } Timer;          // a 555: a capacitor that is charged and emptied in turn

typedef struct {
    Processor processor;
    uint8_t work[0x400], tileNumbers[0x400], objects[0x100];    // objects: columns, sprites, shots
    uint8_t hasInterrupts, hasStars, isMirrored, isTurnedOver;
    int picturesUnwatched;
    uint32_t starPlace;
    uint32_t colors[32], starColors[64];
    uint8_t tiles[256][64], sprites[64][256];
    uint8_t stars[STAR_PERIOD];     // 0, or a color and 128
    // Sound
    uint8_t switches[8], sweep, pitch;
    uint8_t noiseBit;
    uint32_t noise;
    double toneTime, sweepCharge, hitCharge, fireSweep, fireCharge;
    double filterBefore[2], filterAfter[2];
    int toneCount, noiseTime;
    Timer timers[3], fireTimer;
} Galaxian;

static uint8_t readBoard(void *context, uint16_t address) {
    Board *board = context;
    Galaxian *game = board->state;
    switch (address >> 11) {
    case 0x6000 >> 11: return board->ports[0];
    case 0x6800 >> 11: return board->ports[1];
    case 0x7000 >> 11: return board->ports[2];
    case 0x7800 >> 11: game->picturesUnwatched = 0; return 0xFF;
    default: return 0xFF;
    }
}

static void writeBoard(void *context, uint16_t address, uint8_t value) {
    Galaxian *game = ((Board *)context)->state;
    int number = address & 7;
    switch (address >> 11) {
    case 0x6000 >> 11: if (number >= 4) game->sweep = (uint8_t)((game->sweep & ~(1 << (number - 4))) | (value & 1) << (number - 4)); break;
    case 0x6800 >> 11: game->switches[number] = value & 1; break;
    case 0x7000 >> 11:
        if (number == 1) game->hasInterrupts = value & 1;
        else if (number == 4) game->hasStars = value & 1;
        else if (number == 6) game->isMirrored = value & 1;
        else if (number == 7) game->isTurnedOver = value & 1;
        break;
    case 0x7800 >> 11: game->pitch = value; break;
    default: break;
    }
}

static uint8_t readPort(void *context, uint16_t port) { return 0xFF; }
static void writePort(void *context, uint16_t port, uint8_t value) {}

static void start(Board *board) {
    static const int weights[3] = { 29, 62, 133 }, blueWeights[2] = { 69, 148 };
    static const uint8_t starLight[4] = { 0, 194, 214, 255 };
    Galaxian *game = board->state;
    Processor *processor = &game->processor;
    int isLarge = board->kind->variant == SpritesInTheUpperHalf;
    const uint8_t *tiles = board->regions[RegionTiles], *sprites = isLarge ? tiles + 64 * 32 : board->regions[RegionMoreTiles];
    uint32_t half = board->regionSizes[RegionTiles] / 2, spriteHalf = isLarge ? half : board->regionSizes[RegionMoreTiles] / 2;
    for (int entry = 0; entry < 32; entry++) game->colors[entry] = colorOfResistors(board->regions[RegionColors][entry], weights, blueWeights);
    for (int color = 0; color < 64; color++) {
        uint32_t red = starLight[(color >> 4 & 1) << 1 | (color >> 5 & 1)], green = starLight[(color >> 2 & 1) << 1 | (color >> 3 & 1)], blue = starLight[(color & 1) << 1 | (color >> 1 & 1)];
        game->starColors[color] = 0xFF000000 | red << 16 | green << 8 | blue;
    }
    for (int tile = 0; tile < 256; tile++) for (int row = 0; row < 8; row++) for (int column = 0; column < 8; column++)
        game->tiles[tile][row * 8 + column] = (uint8_t)((tiles[tile * 8 + row] >> (7 - column) & 1) << 1 | (tiles[half + (uint32_t)(tile * 8 + row)] >> (7 - column) & 1));
    for (int sprite = 0; sprite < 64; sprite++) for (int row = 0; row < 16; row++) for (int column = 0; column < 16; column++) {
        int byte = sprite * 32 + (row & 8) * 2 + (column & 8) + (row & 7);
        game->sprites[sprite][row * 16 + column] = (uint8_t)((sprites[byte] >> (7 - (column & 7)) & 1) << 1 | (sprites[spriteHalf + (uint32_t)byte] >> (7 - (column & 7)) & 1));
    }
    uint32_t bits = 0;
    for (int place = 0; place < STAR_PERIOD; place++) {
        game->stars[place] = (bits & 0x1FE01) == 0x1FE00 ? (uint8_t)(128 | ((~bits & 0x1F8) >> 3)) : 0;
        bits = bits >> 1 | ((bits >> 12 ^ ~bits) & 1) << 16;
    }
    processor->board = board;
    processor->readBoard = readBoard; processor->writeBoard = writeBoard;
    processor->readPort = readPort; processor->writePort = writePort;
    placeMemory(processor, 0, 0x4000, board->regions[RegionProgram], NULL);
    for (uint32_t copy = 0; copy < 0x800; copy += 0x400) {
        placeMemory(processor, 0x4000 + copy, 0x400, game->work, game->work);
        placeMemory(processor, 0x5000 + copy, 0x400, game->tileNumbers, game->tileNumbers);
    }
    for (uint32_t copy = 0; copy < 0x800; copy += 0x100) placeMemory(processor, 0x5800 + copy, 0x100, game->objects, game->objects);
}

static void reset(Board *board) {
    Galaxian *game = board->state;
    resetProcessor(&game->processor);
    game->hasInterrupts = game->hasStars = game->isMirrored = game->isTurnedOver = 0;
    game->picturesUnwatched = 0;
    memset(game->switches, 0, sizeof game->switches);
    game->sweep = 0;
    game->pitch = 0xFF;
}

// MARK: Sound

#define KILO 1000.0
#define MICRO 0.000001
#define STEP (1.0 / LEVEL_RATE)

static double inParallel(double left, double right) { return left * right / (left + right); }

// How far a capacitor gets towards `goal` through a resistor in one step; short enough a step for a straight line.
static double chargeTowards(double charge, double goal, double ohms, double farads) {
    double part = STEP / (ohms * farads);
    return charge + (goal - charge) * (part > 1 ? 1 : part);
}

// The timer turns over at `threshold` and at half of that; whether its output is high.
static int runTimer(Timer *timer, double upperOhms, double lowerOhms, double farads, double threshold) {
    timer->charge = timer->isRising ? chargeTowards(timer->charge, 5, upperOhms + lowerOhms, farads) : chargeTowards(timer->charge, 0, lowerOhms, farads);
    if (timer->charge >= threshold) timer->isRising = 0;
    else if (timer->charge <= threshold / 2) timer->isRising = 1;
    return timer->isRising;
}

static double soundLevel(Galaxian *game) {
    static const double upperOhms[3] = { 100 * KILO, 100 * KILO, 100 * KILO }, lowerOhms[3] = { 470 * KILO, 330 * KILO, 220 * KILO };
    // The tone: a counter from `pitch` to 256 drives one of four bits, three of which are heard.
    if (game->pitch != 0xFF) {
        game->toneTime += 1536000.0 / LEVEL_RATE;
        while (game->toneTime >= 256 - game->pitch) { game->toneTime -= 256 - game->pitch; game->toneCount = (game->toneCount + 1) & 15; }
    }
    double tone1 = game->toneCount & 1 ? 4 : 0, tone4 = game->toneCount & 4 ? 4 : 0, tone8 = game->toneCount & 8 ? 4 : 0;

    // Noise: a shift register, looked at once every two lines.
    game->noise = game->noise >> 1 | ((game->noise >> 12 ^ ~game->noise) & 1) << 16;
    if (++game->noiseTime >= LEVELS_PER_LINE * 2) { game->noiseTime = 0; game->noiseBit = game->noise & 1; }

    // Three timers whose pitch falls while a capacitor is charged; four bits say how fast.
    static const double sweepOhms[4] = { 1000 * KILO, 470 * KILO, 220 * KILO, 100 * KILO };
    double current = 0, conductance = 1 / (330 * KILO) + 1 / (15 * KILO);
    for (int bit = 0; bit < 4; bit++) { conductance += 1 / sweepOhms[bit]; if (game->sweep >> bit & 1) current += 4 / sweepOhms[bit]; }
    current += 4.4 / (15 * KILO);
    double base = current / conductance, charging = (5 - 0.7 - base > 0 ? 5 - 0.7 - base : 0) / (100 * KILO);
    game->sweepCharge += (charging + 0.5 * MICRO) * STEP / (1 * MICRO);
    if (game->sweepCharge > 5.0 * 2 / 3) game->sweepCharge = 5.0 / 3;
    double threshold = game->sweepCharge * 10 / inParallel(10, 23.5) - 5.0 * 10 / 47;
    threshold = threshold < 0.8 ? 0.8 : threshold > 4.5 ? 4.5 : threshold;
    double background = 0;
    for (int timer = 0; timer < 3; timer++) if (game->switches[SoundTimer1 + timer] && runTimer(&game->timers[timer], upperOhms[timer], lowerOhms[timer], 0.01 * MICRO, threshold)) background += 4.5 / 3;

    // A hit: noise that fades with a capacitor of 2.2 uF, through a filter around 470 Hz.
    double strength = game->switches[SoundHit] ? 4 : 0;
    game->hitCharge = strength > game->hitCharge ? chargeTowards(game->hitCharge, strength, 10 * KILO, 2.2 * MICRO) : chargeTowards(game->hitCharge, strength, 150 * KILO, 2.2 * MICRO);
    double burst = game->noiseBit ? game->hitCharge : 0;
    static const double turn = 2 * 3.14159265358979 * 470 / LEVEL_RATE, width = 2 * 3.14159265358979 * 470 / LEVEL_RATE / 2;
    double hit = (width * (burst - game->filterBefore[1]) + (2 - turn * turn) * game->filterAfter[0] - (1 - width) * game->filterAfter[1]) / (1 + width);
    game->filterBefore[1] = game->filterBefore[0]; game->filterBefore[0] = burst;
    game->filterAfter[1] = game->filterAfter[0]; game->filterAfter[0] = hit;

    // A shot: a timer whose pitch the noise shakes and a capacitor of 47 uF lets fall.
    int fires = game->switches[SoundFire];
    game->fireSweep = chargeTowards(game->fireSweep, fires ? 0 : 4, 2.2 * KILO, 47 * MICRO);
    double shake = (game->noiseBit ? 4 / (10 * KILO) : 0) + game->fireSweep / (2.2 * KILO);
    shake *= inParallel(10 * KILO, 2.2 * KILO);
    int isHigh = runTimer(&game->fireTimer, 10 * KILO, 22 * KILO, 0.01 * MICRO, shake < 0.8 ? 0.8 : shake);
    game->fireCharge = chargeTowards(game->fireCharge, fires ? 4 : 0, 100 * KILO, 1 * MICRO);
    double shot = isHigh ? game->fireCharge : 0;

    // All of it meets behind resistors; two switches add two more for the tone.
    double toneCurrent = tone1 / 33 + tone4 / 22 + background / 5.1, toneConductance = 1 / 33.0 + 1 / 22.0 + 1 / 5.1;
    toneConductance += 1 / 10.0 + 1 / 15.0;     // so that what is heard already does not get quieter with them
    if (game->switches[SoundLouder1]) toneCurrent += tone4 / 10;
    if (game->switches[SoundLouder2]) toneCurrent += tone8 / 15;
    return toneCurrent / toneConductance + hit * 0.8 + shot * 0.35;
}

// MARK: Picture

static void drawStars(Board *board) {
    Galaxian *game = board->state;
    game->starPlace = (game->starPlace + (game->isMirrored ? 1 : STAR_PERIOD - 1)) % STAR_PERIOD;
    if (!game->hasStars) return;
    for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) {
        int line = y + FIRST_LINE;
        if (!((line ^ x >> 3) & 1)) continue;
        uint32_t place = (game->starPlace + (uint32_t)(line * 512 + x * 2)) % STAR_PERIOD;
        uint8_t star = game->stars[place] | game->stars[(place + 1) % STAR_PERIOD];
        if (star) board->picture[y * WIDTH + x] = game->starColors[star & 63];
    }
}

static void drawTiles(Board *board) {
    Galaxian *game = board->state;
    for (int column = 0; column < 32; column++) {
        int scroll = game->objects[column * 2];
        const uint32_t *colors = game->colors + (game->objects[column * 2 + 1] & 7) * 4;
        for (int y = 0; y < HEIGHT; y++) {
            int line = y + FIRST_LINE, across = game->isMirrored ? 31 - column : column;
            int from = ((game->isTurnedOver ? 255 - line : line) + scroll) & 255;
            const uint8_t *points = game->tiles[game->tileNumbers[(from >> 3) * 32 + column]] + (from & 7) * 8;
            uint32_t *pixels = board->picture + y * WIDTH + across * 8;
            for (int x = 0; x < 8; x++) { int point = points[game->isMirrored ? 7 - x : x]; if (point) pixels[x] = colors[point]; }
        }
    }
}

static void drawSprites(Board *board) {
    Galaxian *game = board->state;
    int first = game->isMirrored ? 0 : 17, last = game->isMirrored ? WIDTH - 18 : WIDTH - 1;     // the rest is cut off
    for (int number = 7; number >= 0; number--) {
        const uint8_t *object = game->objects + 0x40 + number * 4, *points = game->sprites[object[1] & 63];
        int top = (uint8_t)(240 - (object[0] - (number < 3))), left = (uint8_t)(object[3] + 1), flipsAcross = object[1] >> 6 & 1, flipsDown = object[1] >> 7;
        if (game->isMirrored) { left = (uint8_t)(240 - left); flipsAcross = !flipsAcross; }
        if (game->isTurnedOver) { top = (uint8_t)(240 - top); flipsDown = !flipsDown; }
        for (int row = 0; row < 16; row++) for (int column = 0; column < 16; column++) {
            int x = left + column, y = top + row - FIRST_LINE, point = points[(flipsDown ? 15 - row : row) * 16 + (flipsAcross ? 15 - column : column)];
            if (point && x >= first && x <= last && y >= 0 && y < HEIGHT) board->picture[y * WIDTH + x] = game->colors[(object[2] & 7) * 4 + point];
        }
    }
}

static void drawShots(Board *board) {
    Galaxian *game = board->state;
    const uint8_t *shots = game->objects + 0x60;
    for (int y = 0; y < HEIGHT; y++) {
        int line = y + FIRST_LINE, chosen[2] = { -1, -1 };      // one white, and the yellow one
        for (int number = 0; number < 8; number++) {
            int counted = number < 3 ? line - 1 : line;
            if ((uint8_t)(shots[number * 4 + 1] + (game->isTurnedOver ? counted ^ 255 : counted)) == 255) chosen[number == 7] = number;
        }
        for (int which = 0; which < 2; which++) {
            if (chosen[which] < 0) continue;
            int left = 255 - shots[chosen[which] * 4 + 3] - 4;
            for (int x = left; x < left + 4; x++) if (x >= 0 && x < WIDTH) board->picture[y * WIDTH + x] = which ? 0xFFFFFF00 : 0xFFFFFFFF;
        }
    }
}

static void runPicture(Board *board) {
    Galaxian *game = board->state;
    for (int line = 0; line < LINE_COUNT; line++) {
        if (line == FIRST_LINE + HEIGHT) {
            for (int pixel = 0; pixel < WIDTH * HEIGHT; pixel++) board->picture[pixel] = 0xFF000000;
            drawStars(board);
            drawTiles(board);
            drawSprites(board);
            drawShots(board);
            if (++game->picturesUnwatched >= PICTURES_BEFORE_RESET) reset(board);
            if (game->hasInterrupts) game->processor.hasUrgentInterrupt = 1;
        }
        runProcessor(&game->processor, CYCLES_PER_LINE);
        for (int moment = 0; moment < LEVELS_PER_LINE; moment++) addSoundLevel(board, (int)(soundLevel(game) * 9000), LEVEL_RATE);
    }
}

#define GALAXIAN_BOARD(NAME, TITLE, TILE_BYTES, VARIANT) { .name = NAME, .title = TITLE, .parts = "Z80 at 3.072 MHz, sounds from timers and noise, 8 sprites", .width = WIDTH, .height = HEIGHT, \
    .picturesPerThousandSeconds = 60606, .regionSizes = { [RegionProgram] = 0x4000, [RegionTiles] = TILE_BYTES, [RegionMoreTiles] = 0x1000, [RegionColors] = 0x20 }, \
    .stateSize = sizeof(Galaxian), .variant = VARIANT, .start = start, .reset = reset, .runPicture = runPicture }

const BoardKind galaxianKind = GALAXIAN_BOARD("galaxian", "Namco Galaxian", 0x1000, SpritesFromTheirOwnChips);
const BoardKind crazyMazeyKind = GALAXIAN_BOARD("crazymazey", "Namco Galaxian with larger chips", 0x2000, SpritesInTheUpperHalf);
