// Cosmodog's board of 2000 for Namco's anniversaries: Ms. Pac-Man, Pac-Man and Galaga on one Z180 at
// 18.432 MHz, which has a memory of 1 MB, two clocks and more within it. 36 x 28 tiles and 64 sprites
// whose shapes the program writes, Galaga's stars, Pac-Man's three voices, and a byte that is a loudness.
// What is known about it is from MAME's driver by Nicola Salmoria (BSD-3-Clause).
//
// Of 2006 is another with the same parts elsewhere. Its program is in a flash chip, where it also keeps its
// settings, and it brings neither the sprites' colors nor the voices' waves: they are in that board, which
// also counts the sprites' places from 16 points further on. That it asks for this flash
// chip, has the other game's bank, and its ports for the stars and the volume, was found out here with the program.
#include <string.h>
#include "Arcade.h"

#define WIDTH 288
#define HEIGHT 224
#define LINE_COUNT 256
#define CYCLES_PER_LINE 1188
#define CYCLES_PER_LEVEL 192        // both sounds are looked at so often: 96000 times a second
#define VOICE_RATE 96000
#define PICTURES_TO_FILL_STORE 60    // it takes 24
#define PICTURES_BEFORE_RESET 180   // if the program does not say that it is well
#define CYCLES_PER_TICK 20          // of the clocks in the Z180

enum { BoardOfChips, BoardOfFlash };         // variants
// What the board has at 0x40000 and after, where before that is the program; or in the midst of the program in flash.
enum { TilePlaces = 0x4000, SoundRegisters = 0x5040, Waves = 0x5F00, TileShapes = 0x6000, OtherBank = 0x8000, SpriteColors = 0xFF80 };
enum { PortHand, PortSecondHand, PortService, PortStore };
// The Z180's own ports. A clock has four from its first on: its count, and what it begins at again.
enum { InnerSerialState = 0x04, InnerFirstClock = 0x0C, InnerClocks = 0x10, InnerSecondClock = 0x14, InnerInterruptPlace = 0x33, InnerCommonBank = 0x38, InnerBank = 0x39, InnerAreas = 0x3A, InnerPlace = 0x3F, InnerPortCount = 0x40 };

typedef struct {
    uint16_t count, begin;
    uint8_t hasEnded, wasSeen;      // wasSeen: 1 when the program has read the clocks' state, 2 when the count
} Clock;

// The 128 bytes that stay without power, behind three wires.
typedef struct { uint8_t bytes[128], isChosen, clock, output, allowsWrites; uint16_t bits; int bitCount, answer; } Store;

// What the flash chip was told last, which takes several writes at 0xAAA and 0x555.
enum { FlashReads, FlashFirst, FlashReady, FlashErases, FlashErasesFirst, FlashErasesReady, FlashWrites, FlashTellsName };

typedef struct {
    Processor processor;
    uint8_t memory[0x10000];        // everything that can be written, at 0x40000 or 0
    uint32_t base;                  // that
    const uint8_t *spriteShapes, *sprites;
    int spritesBegin;               // the place that is 0 for the sprites
    uint8_t flash;
    int picturesUnwatched;
    uint8_t inner[InnerPortCount];
    Clock clocks[2];
    int cyclesOfTick;
    Store store;
    uint8_t hasInterrupts, isOtherGame, isTurnedOver, stars, volume, loudness;     // volume: of the voices, 16 if usual
    uint16_t starSeed;
    uint32_t voicePlaces[3];
    uint32_t colors[2][0x1000], starColors[64];     // colors: for each of the two games
    uint16_t points[WIDTH * HEIGHT];
} Anniversary;

// MARK: Memory

// Where the Z180 has an address of its 64 KB: in one of three areas, two of which can be moved about in 1 MB.
static uint32_t placeOf(const Anniversary *game, uint16_t address) {
    uint32_t area = address >> 12, bank = area >= game->inner[InnerAreas] >> 4 ? game->inner[InnerCommonBank] : area >= (game->inner[InnerAreas] & 15) ? game->inner[InnerBank] : 0;
    return ((bank << 12) + address) & 0xFFFFF;
}

static void placeAreas(Board *board) {
    Anniversary *game = board->state;
    const uint8_t *program = board->regions[RegionProgram];
    int isFlash = board->kind->variant == BoardOfFlash;
    for (uint32_t area = 0; area < 16; area++) {
        uint32_t place = placeOf(game, (uint16_t)(area << 12)), here = place - game->base;
        const uint8_t *readable = place < board->regionSizes[RegionProgram] ? program + place : NULL;
        uint8_t *writable = NULL;
        if (here >= TilePlaces && here < 0x10000) {
            int isBank = here == OtherBank || here == OtherBank + 0x1000;
            if (here < TileShapes || here == 0x7000 || (isBank && game->isOtherGame)) readable = game->memory + here;
            else readable = here >= OtherBank ? program + here : NULL;
            if (!isBank) writable = game->memory + here;
        } else if (isFlash && game->flash == FlashTellsName) readable = NULL;
        placeMemory(&game->processor, area << 12, 0x1000, readable, writable);
    }
}

static uint8_t readBoard(void *context, uint16_t address) {
    const Board *board = context;
    if (((const Anniversary *)board->state)->flash != FlashTellsName) return 0;
    return address == 0 ? 0x01 : address == 2 ? 0x3B : 0;       // AMD's 29LV200T, which the program wants
}

static void eraseFlash(uint8_t *program, uint32_t place) {
    static const uint32_t borders[] = { 0, 0x10000, 0x20000, 0x30000, 0x38000, 0x3A000, 0x3C000, 0x40000 };
    int part = 0;
    while (place >= borders[part + 1]) part++;
    memset(program + borders[part], 0xFF, borders[part + 1] - borders[part]);
}

static void writeFlash(Board *board, uint32_t place, uint8_t value) {
    Anniversary *game = board->state;
    uint8_t *program = board->regions[RegionProgram], before = game->flash;
    int isFirst = (place & 0xFFF) == 0xAAA, isSecond = (place & 0xFFF) == 0x555 && value == 0x55;
    game->flash = FlashReads;
    if (before == FlashWrites) program[place] &= value;         // only erasing makes a 0 a 1 again
    else if (isFirst && value == 0xAA && (before == FlashReads || before == FlashErases)) game->flash = before + 1;
    else if (isSecond && (before == FlashFirst || before == FlashErasesFirst)) game->flash = before + 1;
    else if (isFirst && before == FlashReady) game->flash = value == 0x80 ? FlashErases : value == 0x90 ? FlashTellsName : value == 0xA0 ? FlashWrites : FlashReads;
    else if (before == FlashErasesReady && value == 0x30) eraseFlash(program, place);
    if (before == FlashTellsName || game->flash == FlashTellsName) placeAreas(board);
}

// The other game's bank, whose beginning is the tiles' memory too, and the flash.
static void writeBoard(void *context, uint16_t address, uint8_t value) {
    Board *board = context;
    Anniversary *game = board->state;
    uint32_t place = placeOf(game, address), here = place - game->base;
    if (here >= OtherBank && here < OtherBank + 0x2000) {
        if (!game->isOtherGame) return;
        game->memory[here] = value;
        if (here < OtherBank + 0x800) game->memory[here - OtherBank + TilePlaces] = value;
    } else if (board->kind->variant == BoardOfFlash && place < board->regionSizes[RegionProgram]) writeFlash(board, place, value);
}

// MARK: The clocks in the Z180

static void askForClocks(Anniversary *game) {
    game->processor.hasInnerInterrupt = 0;
    for (int number = 1; number >= 0; number--) if (game->clocks[number].hasEnded && game->inner[InnerClocks] >> (4 + number) & 1) {
        game->processor.hasInnerInterrupt = 1;
        game->processor.innerInterruptByte = (uint8_t)((game->inner[InnerInterruptPlace] & 0xE0) + 4 + number * 2);
    }
}

static void runClocks(Anniversary *game, int cycles) {
    game->cyclesOfTick += cycles;
    for (; game->cyclesOfTick >= CYCLES_PER_TICK; game->cyclesOfTick -= CYCLES_PER_TICK) for (int number = 0; number < 2; number++) {
        Clock *clock = &game->clocks[number];
        if (!(game->inner[InnerClocks] >> number & 1)) continue;
        if (clock->count) clock->count--; else { clock->count = clock->begin; clock->hasEnded = 1; }
    }
    askForClocks(game);
}

// An end is over once both the state and the count have been read.
static void seeClock(Anniversary *game, int number, uint8_t what) {
    Clock *clock = &game->clocks[number];
    if (!clock->hasEnded) return;
    clock->wasSeen |= what;
    if (clock->wasSeen == 3) { clock->hasEnded = clock->wasSeen = 0; askForClocks(game); }
}

static uint8_t readInner(Anniversary *game, int port) {
    int number = port >= InnerSecondClock;
    if (port == InnerClocks) {
        uint8_t value = (uint8_t)(game->inner[port] | game->clocks[0].hasEnded << 6 | game->clocks[1].hasEnded << 7);
        seeClock(game, 0, 1); seeClock(game, 1, 1);
        return value;
    }
    if ((port & ~3) == InnerFirstClock || (port & ~3) == InnerSecondClock) {
        Clock *clock = &game->clocks[number];
        uint16_t value = port & 2 ? clock->begin : clock->count;
        if (!(port & 2)) seeClock(game, number, 2);
        return (uint8_t)(port & 1 ? value >> 8 : value);
    }
    if ((port & ~1) == InnerSerialState) return 2;      // nobody listens, so whatever is said is gone at once
    return game->inner[port];
}

static void writeInner(Board *board, int port, uint8_t value) {
    Anniversary *game = board->state;
    if (port == InnerClocks) {
        for (int number = 0; number < 2; number++) if (value & ~game->inner[port] & 1 << number) game->clocks[number].count = game->clocks[number].begin;
        game->inner[port] = value & 0x3F;
        askForClocks(game);
        return;
    }
    if ((port & ~3) == InnerFirstClock || (port & ~3) == InnerSecondClock) {
        Clock *clock = &game->clocks[port >= InnerSecondClock];
        uint16_t *part = port & 2 ? &clock->begin : &clock->count;
        *part = (uint16_t)(port & 1 ? (*part & 0xFF) | value << 8 : (*part & 0xFF00) | value);
        return;
    }
    game->inner[port] = value;
    if (port == InnerInterruptPlace) askForClocks(game);
    if (port >= InnerCommonBank && port <= InnerAreas) placeAreas(board);
}

// MARK: The bytes that stay

// A 93C46: a 1, two bits that say what is wanted, seven of a place, and eight of a byte to write.
static void turnStore(Store *store, uint8_t wires) {
    int isChosen = wires >> 5 & 1, clock = wires >> 6 & 1, bit = wires >> 7, rises = clock && !store->clock;
    store->clock = (uint8_t)clock;
    if (!isChosen || !store->isChosen) { store->bits = 0; store->bitCount = 0; store->answer = -1; store->output = 1; }
    store->isChosen = (uint8_t)isChosen;
    if (!isChosen || !rises) return;
    if (store->answer >= 0) {       // the next bit of what was asked for, and then of the byte after it
        store->output = store->bytes[store->answer >> 3 & 127] >> (7 - (store->answer & 7)) & 1;
        store->answer++;
        return;
    }
    if (!store->bitCount && !bit) return;
    store->bits = (uint16_t)(store->bits << 1 | bit);
    store->bitCount++;
    if (store->bitCount != 10 && store->bitCount != 18) return;
    int isWhole = store->bitCount == 18;
    uint16_t request = isWhole ? store->bits >> 8 : store->bits;
    int wanted = request >> 7 & 3, place = request & 127, special = place >> 5;
    if (!isWhole) {
        if (wanted == 2) { store->answer = place * 8; store->output = 0; }
        else if (wanted == 3 && store->allowsWrites) store->bytes[place] = 0xFF;
        else if (wanted == 0 && (special == 0 || special == 3)) store->allowsWrites = special == 3;
        else if (wanted == 0 && special == 2 && store->allowsWrites) memset(store->bytes, 0xFF, sizeof store->bytes);
        return;
    }
    if (!store->allowsWrites) return;
    if (wanted == 1) store->bytes[place] = (uint8_t)store->bits;
    else if (wanted == 0 && special == 1) memset(store->bytes, store->bits & 0xFF, sizeof store->bytes);
}

// MARK: Ports

// The Z180's own ports can be moved up by 0x40, 0x80 or 0xC0.
static int isInner(const Anniversary *game, uint16_t port) { return (port & 0xFFC0) == (game->inner[InnerPlace] & 0xC0); }

static uint8_t readPort(void *context, uint16_t port) {
    Board *board = context;
    Anniversary *game = board->state;
    if (isInner(game, port)) return readInner(game, port % InnerPortCount);
    switch (port & 0xFF) {
    case 0x80: return board->ports[PortHand];
    case 0x81: return board->ports[PortSecondHand];
    case 0x82: return board->ports[PortService];
    case 0x87: return board->kind->variant == BoardOfFlash ? 0xFF : (uint8_t)((board->ports[PortStore] & 0x7F) | game->store.output << 7);
    default: return 0;             // also where the Z180's own would be: the program looks there for a trap before it moves them
    }
}

static void writePort(void *context, uint16_t port, uint8_t value) {
    Board *board = context;
    Anniversary *game = board->state;
    if (isInner(game, port)) { writeInner(board, port % InnerPortCount, value); return; }
    switch (port & 0xFF) {
    case 0x80: game->picturesUnwatched = 0; break;
    case 0x82: game->hasInterrupts = value & 1; if (!game->hasInterrupts) game->processor.interruptLine = 0; break;
    case 0x85: game->starSeed = (uint16_t)((game->starSeed & 0xFF00) | value); break;
    case 0x86: game->starSeed = (uint16_t)((game->starSeed & 0xFF) | value << 8); break;
    case 0x87: turnStore(&game->store, value); break;
    case 0x88: if (game->isOtherGame != (value & 1)) { game->isOtherGame = value & 1; placeAreas(board); } break;
    case 0x89: game->loudness = value; break;
    case 0x8A: if (board->kind->variant == BoardOfFlash) game->volume = value & 31; else game->stars = value; break;
    case 0x8B: game->isTurnedOver = value & 1; break;
    case 0x8C: if (board->kind->variant == BoardOfFlash) game->stars = value; break;
    default: break;                 // the coin counter and others
    }
}

static void reset(Board *board) {
    Anniversary *game = board->state;
    resetProcessor(&game->processor);
    game->processor.interruptByte = 0xFF;
    game->processor.endsInterruptWhenTaken = 1;
    memset(game->inner, 0, sizeof game->inner);
    game->inner[InnerAreas] = 0xF0;
    for (int number = 0; number < 2; number++) game->clocks[number] = (Clock){ .count = 0xFFFF, .begin = 0xFFFF };
    game->hasInterrupts = game->isOtherGame = game->isTurnedOver = game->stars = 0;
    game->volume = 16;
    game->loudness = 0x80;
    game->flash = FlashReads;
    game->picturesUnwatched = 0;
    placeAreas(board);
}

// MARK: Sound

static void playLevel(Board *board) {
    Anniversary *game = board->state;
    const uint8_t *registers = game->memory + SoundRegisters;
    int isFlash = board->kind->variant == BoardOfFlash, level = 0;
    const uint8_t *waves = isFlash ? board->regions[RegionSound] + game->isOtherGame * 0x100 : game->memory + Waves;
    for (int voice = 0; voice < 3; voice++) {
        const uint8_t *step = registers + 0x11 + voice * 5;
        const uint8_t *wave = waves + (registers[5 + voice * 5] & 7) * 32;
        level += ((wave[game->voicePlaces[voice] >> 15 & 31] & 15) - 8) * (step[4] & 15);
        game->voicePlaces[voice] += (uint32_t)((step[0] & 15) << 4 | (step[1] & 15) << 8 | (step[2] & 15) << 12 | (step[3] & 15) << 16) + (voice ? 0 : registers[0x10] & 15);
    }
    // With flash the program has the volume in its recorded sounds already, which halves them at the usual one.
    addSoundLevel(board, level * 60 * game->volume / 16 + (game->loudness - 0x80) * (isFlash ? 360 : 180), VOICE_RATE);
}

// MARK: Picture

// A point is a number of 12 bits: the upper eight say which color of which tile, the lower four which of a sprite.
static void drawTiles(Anniversary *game) {
    for (int place = 0; place < 0x400; place++) {
        // The middle 32 columns lie in memory row by row, the two at each side column by column.
        int isSide = place < 0x40 || place >= 0x3C0, row = (isSide ? place & 31 : place >> 5) - 2;
        int column = isSide ? (place >> 5) + (place < 0x40 ? 34 : -30) : (place & 31) + 2;
        if (row < 0 || row > 27) continue;
        const uint8_t *shape = game->memory + TileShapes + game->memory[TilePlaces + place] * 16;
        int group = (game->memory[TilePlaces + 0x400 + place] & 63) << 2;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            uint8_t bits = shape[x < 4 ? y + 8 : y];
            int color = (bits >> (7 - (x & 3)) & 1) << 1 | (bits >> (3 - (x & 3)) & 1);
            int pictureX = column * 8 + x, pictureY = row * 8 + y;
            if (game->isTurnedOver) { pictureX = WIDTH - 1 - pictureX; pictureY = HEIGHT - 1 - pictureY; }
            if (color) game->points[pictureY * WIDTH + pictureX] = (uint16_t)((group | color) << 4);
        }
    }
}

static void drawSprite(Anniversary *game, const uint8_t *colors, int number, int flips, int left, int top) {
    for (int row = 0; row < 16; row++) for (int column = 0; column < 16; column++) {
        int x = left + column, y = top + row, shapeRow = flips & 2 ? 15 - row : row, shapeColumn = flips & 1 ? 15 - column : column;
        if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) continue;
        // Two sprites lie beside each other in memory, a row of 4 bytes of one and then of the other.
        const uint8_t *shape = game->spriteShapes + (number & 126) * 64 + shapeRow * 8 + (number & 1) * 4;
        int color = colors[shape[shapeColumn >> 2] >> (6 - (shapeColumn & 3) * 2) & 3] & 15;
        uint16_t *point = &game->points[y * WIDTH + x];
        if (color) *point = (uint16_t)((*point & 0x1000 ? 0 : *point & 0xFF0) | color);
    }
}

static void drawSprites(Board *board) {
    Anniversary *game = board->state;
    const uint8_t *colors = board->kind->variant == BoardOfFlash ? board->regions[RegionSprites] + game->isOtherGame * 0x80 : game->memory + SpriteColors;
    for (int number = 63; number >= 0; number--) {      // the first is in front
        const uint8_t *shape = game->sprites + number * 2, *place = shape + 0x80, *more = shape + 0x100;
        int flips = more[0] & 3, isWide = more[0] >> 2 & 1, isHigh = more[0] >> 3 & 1;
        int left = place[1] - 41 + (more[1] & 3) * 256, top = ((257 + game->spritesBegin - place[0] - 16 * isHigh) & 255) - 32;
        if (game->isOtherGame && game->isTurnedOver) flips ^= 3;
        for (int y = 0; y <= isHigh; y++) for (int x = 0; x <= isWide; x++)
            drawSprite(game, colors + (shape[1] & 31) * 4, shape[0] + (y ^ (isHigh & flips >> 1)) * 2 + (x ^ (isWide & flips)), flips, left + x * 16, top + y * 16);
    }
}

// Galaga's: a register of 16 bits is turned once for each point, and where most of it is alike there is a star.
static void drawStars(Anniversary *game) {
    uint16_t bits = game->starSeed, sets[2] = { (uint16_t)(0x3FC0 | (game->stars & 8) << 11), (uint16_t)(0x3FC0 | (game->stars & 16) << 11) };
    int fed = game->stars >> 6 & 1;
    if (!(game->stars & 32)) return;
    for (int point = 0; point < WIDTH * HEIGHT; point++) {
        int next = (bits >> 4 ^ fed ^ 1) & 1;
        fed = bits >> 15;
        bits = (uint16_t)(bits << 1 | next);
        if ((bits & 0xFFC0) == sets[0] || (bits & 0xFFC0) == sets[1]) game->points[point] = 0x1000 | (bits & 63);
    }
}

static void drawPicture(Board *board) {
    Anniversary *game = board->state;
    const uint32_t *colors = game->colors[game->isOtherGame];
    memset(game->points, 0, sizeof game->points);
    drawStars(game);
    drawTiles(game);
    drawSprites(board);
    for (int point = 0; point < WIDTH * HEIGHT; point++) board->picture[point] = game->points[point] & 0x1000 ? game->starColors[game->points[point] & 63] : colors[game->points[point]];
}

static void runPicture(Board *board) {
    Anniversary *game = board->state;
    for (int cycles = 0; cycles < LINE_COUNT * CYCLES_PER_LINE; cycles += CYCLES_PER_LEVEL) {
        if (cycles == HEIGHT * CYCLES_PER_LINE) {
            drawPicture(board);
            if (++game->picturesUnwatched >= PICTURES_BEFORE_RESET) reset(board);
            if (game->hasInterrupts) game->processor.interruptLine = 1;
        }
        runProcessor(&game->processor, CYCLES_PER_LEVEL);
        runClocks(game, CYCLES_PER_LEVEL);
        playLevel(board);
    }
}

// MARK: Switching on

static void start(Board *board) {
    static const int weights[3] = { 0x21, 0x47, 0x97 }, blueWeights[2] = { 0x47, 0x97 };
    static const uint8_t starLevels[4] = { 0, 0x47, 0x97, 0xDE };
    Anniversary *game = board->state;
    Processor *processor = &game->processor;
    int isFlash = board->kind->variant == BoardOfFlash;
    for (int color = 0; color < 0x2000; color++) game->colors[color >> 12][color & 0xFFF] = colorOfResistors(board->regions[RegionColors][color], weights, blueWeights);
    for (int color = 0; color < 64; color++) game->starColors[color] = 0xFF000000 | (uint32_t)starLevels[color & 3] << 16 | (uint32_t)starLevels[color >> 2 & 3] << 8 | starLevels[color >> 4];
    memset(game->store.bytes, 0xFF, sizeof game->store.bytes);
    processor->isZ180 = 1;
    processor->board = board;
    processor->readBoard = readBoard; processor->writeBoard = writeBoard;
    processor->readPort = readPort; processor->writePort = writePort;
    game->base = isFlash ? 0 : 0x40000;
    game->spriteShapes = game->memory + (isFlash ? 0xA000 : 0xC000);
    game->sprites = game->memory + (isFlash ? 0x7000 : 0xE000);
    game->spritesBegin = isFlash ? 16 : 0;
    if (isFlash) return;
    // With nothing in its store the program puts its usual settings there, says so and waits to be switched off and on.
    reset(board);
    for (int picture = 0; picture < PICTURES_TO_FILL_STORE; picture++) runPicture(board);
    board->soundCount = board->soundLevels = board->soundPhase = board->soundRest = 0;
    board->soundSum = 0;
}

#define ANNIVERSARY_BOARD(NAME, TITLE, VARIANT) { .name = NAME, .title = TITLE, .parts = "Z180 at 18.432 MHz, 3 voices of 32 steps and recorded sound, 64 sprites, stars", \
    .width = WIDTH, .height = HEIGHT, .picturesPerThousandSeconds = 60606, .regionSizes = { [RegionProgram] = 0x40000, [RegionSprites] = 0x100, [RegionColors] = 0x8000, [RegionSound] = 0x200 }, \
    .stateSize = sizeof(Anniversary), .variant = VARIANT, .start = start, .reset = reset, .runPicture = runPicture }

const BoardKind anniversaryKind = ANNIVERSARY_BOARD("anniversary", "Cosmodog's anniversary board", BoardOfChips);
const BoardKind anniversaryFlashKind = ANNIVERSARY_BOARD("anniversaryflash", "Cosmodog's anniversary board with flash", BoardOfFlash);
