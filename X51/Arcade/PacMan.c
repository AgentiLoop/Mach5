// Namco's Pac-Man board of 1980: a Z80 at 3.072 MHz, 36 x 28 tiles, 8 sprites, and three voices that
// each play one of eight waves of 32 steps. The monitor stands on its side.
#include <string.h>
#include "Arcade.h"

#define WIDTH 288
#define HEIGHT 224
#define LINE_COUNT 264              // 40 of them while nothing is shown
#define CYCLES_PER_LINE 192
#define VOICE_RATE 96000
#define LEVELS_PER_LINE 6
#define PICTURES_BEFORE_RESET 16    // if the game does not say that it is well

enum { ProgramOnce, ProgramLarge, ProgramPiranha };     // variants
enum { PortHand, PortButtons, PortSwitches, PortMoreSwitches };

typedef struct {
    Processor processor;
    uint8_t memory[0x1000];         // tiles, their colors, nothing, and the work memory with the sprites' shapes at its end
    uint8_t spritePlaces[16], soundRegisters[32];
    uint8_t hasInterrupts, hasSound, isTurnedOver;
    int picturesUnwatched;
    uint32_t voicePlaces[3];
    uint32_t colors[256];           // of the 64 groups of four
    uint8_t isClear[256];           // where sprites let through what is behind them
    uint8_t tiles[256][64], sprites[64][256];
} PacMan;

static uint8_t readBoard(void *context, uint16_t address) {
    Board *board = context;
    if (!(address & 0x4000)) return 0xFF;
    if (!(address & 0x1000)) return 0xBF;       // nothing is there
    return board->ports[address >> 6 & 3];
}

static void writeBoard(void *context, uint16_t address, uint8_t value) {
    PacMan *game = ((Board *)context)->state;
    if ((address & 0x5000) != 0x5000) return;
    switch (address >> 6 & 3) {
    case 0:
        switch (address & 7) {
        case 0: game->hasInterrupts = value & 1; if (!game->hasInterrupts) game->processor.interruptLine = 0; break;
        case 1: game->hasSound = value & 1; break;
        case 3: game->isTurnedOver = value & 1; break;
        default: break;                         // lamps and the coin counter
        }
        break;
    case 1:
        if ((address & 0x3F) < 0x20) game->soundRegisters[address & 0x1F] = value & 15;
        else if ((address & 0x3F) < 0x30) game->spritePlaces[address & 15] = value;
        break;
    case 3: game->picturesUnwatched = 0; break;
    default: break;
    }
}

static uint8_t readPort(void *context, uint16_t port) { return 0xFF; }
static void writePort(void *context, uint16_t port, uint8_t value) {
    Board *board = context;
    if (port & 0xFF) return;
    if (board->kind->variant == ProgramPiranha && value == 0xFA) value = 0x78;      // that board's extra card
    ((PacMan *)board->state)->processor.interruptByte = value;
}

// Four points in a row are the high and low halves of a byte.
static uint8_t pointOf(uint8_t bits, int column) { return (uint8_t)((bits >> (7 - column) & 1) << 1 | (bits >> (3 - column) & 1)); }

static void start(Board *board) {
    static const int weights[3] = { 33, 71, 151 }, blueWeights[2] = { 81, 174 };
    static const uint8_t tileParts[2] = { 8, 0 }, spriteParts[4] = { 8, 16, 24, 0 };
    PacMan *game = board->state;
    Processor *processor = &game->processor;
    const uint8_t *program = board->regions[RegionProgram], *shapes = board->regions[RegionTiles], *colors = board->regions[RegionColors];
    for (int entry = 0; entry < 256; entry++) {
        uint8_t color = colors[32 + entry] & 15;
        game->colors[entry] = colorOfResistors(colors[color], weights, blueWeights);
        game->isClear[entry] = color == 0;
    }
    for (int tile = 0; tile < 256; tile++) for (int row = 0; row < 8; row++) for (int column = 0; column < 8; column++)
        game->tiles[tile][row * 8 + column] = pointOf(shapes[tile * 16 + tileParts[column >> 2] + row], column & 3);
    for (int sprite = 0; sprite < 64; sprite++) for (int row = 0; row < 16; row++) for (int column = 0; column < 16; column++)
        game->sprites[sprite][row * 16 + column] = pointOf(shapes[0x1000 + sprite * 64 + (row & 8) * 4 + spriteParts[column >> 2] + (row & 7)], column & 3);
    processor->board = board;
    processor->readBoard = readBoard; processor->writeBoard = writeBoard;
    processor->readPort = readPort; processor->writePort = writePort;
    placeMemory(processor, 0, 0x4000, program, NULL);
    placeMemory(processor, 0x8000, 0x4000, board->kind->variant == ProgramOnce ? program : program + 0x8000, NULL);
    for (uint32_t copy = 0x4000; copy < 0x10000; copy += 0x2000) {      // two of the address's lines lead nowhere
        if (!(copy & 0x4000)) continue;
        placeMemory(processor, copy, 0x800, game->memory, game->memory);
        placeMemory(processor, copy + 0xC00, 0x400, game->memory + 0xC00, game->memory + 0xC00);
    }
}

static void reset(Board *board) {
    PacMan *game = board->state;
    resetProcessor(&game->processor);
    game->processor.interruptByte = 0xFF;
    game->hasInterrupts = game->hasSound = game->isTurnedOver = 0;
    game->picturesUnwatched = 0;
    memset(game->soundRegisters, 0, sizeof game->soundRegisters);
}

// MARK: Sound

static void playLine(Board *board) {
    PacMan *game = board->state;
    const uint8_t *waves = board->regions[RegionSound], *registers = game->soundRegisters;
    uint32_t steps[3];
    const uint8_t *shapes[3];
    int loudness[3];
    for (int voice = 0; voice < 3; voice++) {
        const uint8_t *step = registers + 0x11 + voice * 5;
        steps[voice] = (uint32_t)(step[0] << 4 | step[1] << 8 | step[2] << 12 | step[3] << 16) + (voice ? 0 : registers[0x10]);
        shapes[voice] = waves + (registers[5 + voice * 5] & 7) * 32;
        loudness[voice] = game->hasSound ? step[4] : 0;
    }
    for (int moment = 0; moment < LEVELS_PER_LINE; moment++) {
        int level = 0;
        for (int voice = 0; voice < 3; voice++) {
            level += ((shapes[voice][game->voicePlaces[voice] >> 15 & 31] & 15) - 8) * loudness[voice];
            game->voicePlaces[voice] += steps[voice];
        }
        addSoundLevel(board, level * 60, VOICE_RATE);
    }
}

// MARK: Picture

static void drawTiles(Board *board) {
    PacMan *game = board->state;
    for (int row = 0; row < 28; row++) for (int column = 0; column < 36; column++) {
        // The middle 32 columns lie in memory row by row, the two at each side column by column.
        int across = column - 2, down = row + 2, place = across & 32 ? down + ((across & 31) << 5) : across + (down << 5);
        const uint8_t *points = game->tiles[game->memory[place]];
        const uint32_t *colors = game->colors + (game->memory[0x400 + place] & 31) * 4;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            int pictureX = column * 8 + x, pictureY = row * 8 + y;
            if (game->isTurnedOver) { pictureX = WIDTH - 1 - pictureX; pictureY = HEIGHT - 1 - pictureY; }
            board->picture[pictureY * WIDTH + pictureX] = colors[points[y * 8 + x]];
        }
    }
}

static void drawSprite(Board *board, const uint8_t *points, int group, int flips, int left, int top) {
    const PacMan *game = board->state;
    for (int row = 0; row < 16; row++) for (int column = 0; column < 16; column++) {
        int x = left + column, y = top + row;
        if (x < 16 || x >= WIDTH - 16 || y < 0 || y >= HEIGHT) continue;
        int entry = group * 4 + points[(flips & 2 ? 15 - row : row) * 16 + (flips & 1 ? 15 - column : column)];
        if (!game->isClear[entry]) board->picture[y * WIDTH + x] = game->colors[entry];
    }
}

static void drawSprites(Board *board) {
    PacMan *game = board->state;
    const uint8_t *shapes = game->memory + 0xFF0;
    for (int number = 7; number >= 0; number--) {       // the first is in front
        const uint8_t *shape = shapes + number * 2, *place = game->spritePlaces + number * 2;
        int left = 272 - place[1], top = place[0] - 31 + (number < 3);
        drawSprite(board, game->sprites[shape[0] >> 2], shape[1] & 31, shape[0] & 3, left, top);
        drawSprite(board, game->sprites[shape[0] >> 2], shape[1] & 31, shape[0] & 3, left - 256, top);
    }
}

static void runPicture(Board *board) {
    PacMan *game = board->state;
    for (int line = 0; line < LINE_COUNT; line++) {
        if (line == HEIGHT) {
            drawTiles(board);
            drawSprites(board);
            if (++game->picturesUnwatched >= PICTURES_BEFORE_RESET) reset(board);
            if (game->hasInterrupts) game->processor.interruptLine = 1;
        }
        runProcessor(&game->processor, CYCLES_PER_LINE);
        playLine(board);
    }
}

#define PAC_MAN_BOARD(NAME, TITLE, PARTS, VARIANT) { .name = NAME, .title = TITLE, .parts = PARTS, .width = WIDTH, .height = HEIGHT, \
    .picturesPerThousandSeconds = 60606, .regionSizes = { [RegionProgram] = 0xC000, [RegionTiles] = 0x2000, [RegionColors] = 0x120, [RegionSound] = 0x200 }, \
    .stateSize = sizeof(PacMan), .variant = VARIANT, .start = start, .reset = reset, .runPicture = runPicture }
#define PAC_MAN_PARTS "Z80 at 3.072 MHz, 3 voices of 32 steps, 8 sprites"

const BoardKind pacManKind = PAC_MAN_BOARD("pacman", "Namco Pac-Man", PAC_MAN_PARTS, ProgramOnce);
const BoardKind pacManLargeKind = PAC_MAN_BOARD("pacman32k", "Namco Pac-Man, 32 KB of program", PAC_MAN_PARTS, ProgramLarge);
const BoardKind piranhaKind = PAC_MAN_BOARD("piranha", "Namco Pac-Man with GL's card", PAC_MAN_PARTS, ProgramPiranha);
