// Tecmo's World Cup '90 board of 1989, on which somebody made Pac-Man run: two Z80s at 8 MHz that
// share a kilobyte, one at 4 MHz for the sound chip, three pictures of tiles that scroll, and sprites
// of up to 64 x 64 points.
#include <string.h>
#include "Arcade.h"
#include "SoundChip.h"

#define WIDTH 256
#define HEIGHT 224
#define FIRST_LINE 16
#define LINE_COUNT 256
#define CYCLES_PER_LINE 528         // 8 MHz / 59.17 / 256

enum { PortHand, PortSecondHand, PortSwitches, PortMoreSwitches, PortButtons };
enum { LayerText = 1, LayerFront = 2, LayerSprite = 4 };       // what is at a point already

typedef struct {
    Processor first, second, third;
    uint8_t memory[0x8000], shared[0x400];              // of the first, from 0x8000 on
    uint8_t secondMemory[0x3000], soundMemory[0x800];   // from 0xC000 and from 0xF000
    uint8_t scroll[3][4];                               // of the text, the front and the back: down and across, low and high
    uint8_t soundMessage;
    int levelRest;
    uint8_t layers[WIDTH * HEIGHT];
    uint32_t colors[1024];
    SoundChip chip;
} WorldCup;

static uint8_t readFirst(void *context, uint16_t address) {
    static const int8_t ports[8] = { PortHand, -1, PortSecondHand, -1, -1, PortButtons, PortSwitches, PortMoreSwitches };
    Board *board = context;
    int number = address >= 0xFC00 && address < 0xFC08 ? ports[address & 7] : -1;
    return number < 0 ? 0xFF : board->ports[number];
}

static void chooseBank(Board *board, Processor *processor, enum Region region, uint8_t value) {
    placeMemory(processor, 0xF000, 0x800, board->regions[region] + 0x10000 + (value >> 3) * 0x800, NULL);
}

static void writeFirst(void *context, uint16_t address, uint8_t value) {
    Board *board = context;
    WorldCup *game = board->state;
    if (address < 0xFC00) return;
    int place = address - 0xFC00, layer = place >> 5;
    if (layer < 3 && (place & 0x1A) == 2) game->scroll[layer][(place >> 1 & 2) | (place & 1)] = value;
    else if (place == 0xC0) { game->soundMessage = value; game->third.hasUrgentInterrupt = 1; }
    else if (place == 0xE0) chooseBank(board, &game->first, RegionProgram, value);
}

static uint8_t readSecond(void *context, uint16_t address) { return 0xFF; }
static void writeSecond(void *context, uint16_t address, uint8_t value) {
    Board *board = context;
    if (address == 0xFC00) chooseBank(board, &((WorldCup *)board->state)->second, RegionSecondProgram, value);
}

static uint8_t readThird(void *context, uint16_t address) {
    WorldCup *game = ((Board *)context)->state;
    if (address >= 0xF800 && address < 0xF804) return readSoundChip(&game->chip, address & 3);
    return address == 0xFC10 ? game->soundMessage : 0xFF;
}
static void writeThird(void *context, uint16_t address, uint8_t value) {
    WorldCup *game = ((Board *)context)->state;
    if (address >= 0xF800 && address < 0xF804) writeSoundChip(&game->chip, address & 3, value);
}

static uint8_t readPort(void *context, uint16_t port) { return 0xFF; }
static void writePort(void *context, uint16_t port, uint8_t value) {}

static void start(Board *board) {
    WorldCup *game = board->state;
    Processor *processors[3] = { &game->first, &game->second, &game->third };
    uint8_t (*const readers[3])(void *, uint16_t) = { readFirst, readSecond, readThird };
    void (*const writers[3])(void *, uint16_t, uint8_t) = { writeFirst, writeSecond, writeThird };
    for (int number = 0; number < 3; number++) {
        Processor *processor = processors[number];
        processor->board = board;
        processor->readBoard = readers[number]; processor->writeBoard = writers[number];
        processor->readPort = readPort; processor->writePort = writePort;
    }
    game->first.endsInterruptWhenTaken = game->second.endsInterruptWhenTaken = 1;
    placeMemory(&game->first, 0, 0x8000, board->regions[RegionProgram], NULL);
    placeMemory(&game->first, 0x8000, 0x7000, game->memory, game->memory);
    placeMemory(&game->first, 0xF800, 0x400, game->shared, game->shared);
    placeMemory(&game->second, 0, 0xC000, board->regions[RegionSecondProgram], NULL);
    placeMemory(&game->second, 0xC000, 0x2800, game->secondMemory, game->secondMemory);
    placeMemory(&game->second, 0xF800, 0x400, game->shared, game->shared);
    placeMemory(&game->third, 0, 0xC000, board->regions[RegionSoundProgram], NULL);
    placeMemory(&game->third, 0xF000, 0x800, game->soundMemory, game->soundMemory);
}

static void reset(Board *board) {
    WorldCup *game = board->state;
    resetProcessor(&game->first);
    resetProcessor(&game->second);
    resetProcessor(&game->third);
    game->first.interruptByte = game->second.interruptByte = game->third.interruptByte = 0xFF;
    chooseBank(board, &game->first, RegionProgram, 0);
    chooseBank(board, &game->second, RegionSecondProgram, 0);
    startSoundChip(&game->chip, board->regions[RegionSound], board->regionSizes[RegionSound]);
}

// MARK: Picture

// A point of a tile of 8 x 8, four bits each.
static inline int pointOf(const uint8_t *tile, int x, int y) { return tile[y * 4 + (x >> 1)] >> (x & 1 ? 0 : 4) & 15; }

static void drawLayer(Board *board, const uint8_t *attributes, const uint8_t *scroll, const uint8_t *shapes, int isText, int firstColor, uint8_t mark) {
    WorldCup *game = board->state;
    int across = scroll[2] | scroll[3] << 8, down = scroll[0] | scroll[1] << 8;
    for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) {
        int fromX = x + across, fromY = y + FIRST_LINE + down, point;
        const uint8_t *entry;
        if (isText) {
            entry = attributes + (fromY >> 3 & 31) * 64 + (fromX >> 3 & 63);
            point = pointOf(shapes + (entry[0x800] | (entry[0] & 7) << 8) * 32, fromX & 7, fromY & 7);
        } else {
            entry = attributes + (fromY >> 4 & 31) * 64 + (fromX >> 4 & 63);
            int tile = entry[0x800] | (entry[0] & 3) << 8 | (entry[0] & 8) << 7;
            point = pointOf(shapes + (tile * 4 + (fromY >> 2 & 2) + (fromX >> 3 & 1)) * 32, fromX & 7, fromY & 7);
        }
        if (!point && mark) continue;       // the back has nothing behind it
        board->picture[y * WIDTH + x] = game->colors[firstColor + (entry[0] >> 4) * 16 + point];
        game->layers[y * WIDTH + x] |= mark;
    }
}

// The number of the small tile at (across, down) in a sprite: their bits take turns.
static int partOf(int across, int down) { return (across & 1) | (down & 1) << 1 | (across & 2) << 1 | (down & 2) << 2 | (across & 4) << 2 | (down & 4) << 3; }

static void drawSprites(Board *board) {
    static const uint8_t hiddenBy[4] = { 0, LayerText, LayerText | LayerFront, LayerText | LayerFront };
    WorldCup *game = board->state;
    for (int place = 0x800 - 16; place >= 0; place -= 16) {
        const uint8_t *sprite = game->secondMemory + 0x1000 + place;
        if (!(sprite[0] & 4)) continue;
        int code = sprite[2] | sprite[3] << 8, left = sprite[8] | (sprite[9] & 3) << 8, top = ((sprite[6] + 16) & 255) - (sprite[7] & 1) * 256;
        int width = 8 << (sprite[4] & 3), height = 8 << (sprite[4] >> 2 & 3);
        const uint32_t *colors = game->colors + (sprite[4] >> 4) * 16;
        uint8_t hidden = (uint8_t)(hiddenBy[sprite[0] >> 4 & 3] | LayerSprite);
        if (left >= 0x300) left -= 0x400;
        for (int row = 0; row < height; row++) for (int column = 0; column < width; column++) {
            int x = left + column, y = top + row - FIRST_LINE;
            if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) continue;
            int fromX = sprite[0] & 1 ? width - 1 - column : column, fromY = sprite[0] & 2 ? height - 1 - row : row;
            uint32_t tile = (uint32_t)(code + partOf(fromX >> 3, fromY >> 3)) * 32 % board->regionSizes[RegionSprites];
            int point = pointOf(board->regions[RegionSprites] + tile, fromX & 7, fromY & 7);
            if (!point || game->layers[y * WIDTH + x] & hidden) continue;
            board->picture[y * WIDTH + x] = colors[point];
            game->layers[y * WIDTH + x] |= LayerSprite;
        }
    }
}

static void drawPicture(Board *board) {
    WorldCup *game = board->state;
    const uint8_t *colors = game->secondMemory + 0x2000;
    for (int entry = 0; entry < 1024; entry++) {
        uint32_t blue = colors[entry * 2] & 15, red = colors[entry * 2 + 1] >> 4, green = colors[entry * 2 + 1] & 15;
        game->colors[entry] = 0xFF000000 | red * 17 << 16 | green * 17 << 8 | blue * 17;
    }
    memset(game->layers, 0, sizeof game->layers);
    drawLayer(board, game->memory + 0x4000, game->scroll[2], board->regions[RegionMoreTiles] + 0x40000, 0, 0x300, 0);
    drawLayer(board, game->memory + 0x2000, game->scroll[1], board->regions[RegionMoreTiles], 0, 0x200, LayerFront);
    drawLayer(board, game->memory + 0x6000, game->scroll[0], board->regions[RegionTiles], 1, 0x100, LayerText);
    drawSprites(board);
}

static void runPicture(Board *board) {
    WorldCup *game = board->state;
    SoundChip *chip = &game->chip;
    for (int line = 0; line < LINE_COUNT; line++) {
        if (line == FIRST_LINE + HEIGHT) {
            drawPicture(board);
            game->first.interruptLine = game->second.interruptLine = 1;
        }
        // In pieces, so that one does not wait long for what another leaves in the shared memory. The
        // third goes first: it must have begun when the first message to it comes.
        for (int piece = 0; piece < 4; piece++) {
            game->third.interruptLine = (uint8_t)soundChipInterrupts(chip);
            runProcessor(&game->third, CYCLES_PER_LINE / 8);
            runProcessor(&game->first, CYCLES_PER_LINE / 4);
            runProcessor(&game->second, CYCLES_PER_LINE / 4);
        }
        for (game->levelRest += SOUND_CHIP_RATE * 100; game->levelRest >= 5917 * LINE_COUNT; game->levelRest -= 5917 * LINE_COUNT) addSoundLevel(board, runSoundChip(chip), SOUND_CHIP_RATE);
    }
}

const BoardKind worldCupKind = { .name = "worldcup", .title = "Tecmo World Cup '90", .parts = "Two Z80s at 8 MHz, one at 4 MHz, YM2608 sound chip", .width = WIDTH, .height = HEIGHT,
    .picturesPerThousandSeconds = 59170, .regionSizes = { [RegionProgram] = 0x20000, [RegionSecondProgram] = 0x20000, [RegionSoundProgram] = 0x10000, [RegionTiles] = 0x10000, [RegionMoreTiles] = 0x80000, [RegionSprites] = 0x80000, [RegionSound] = 0x20000 },
    .stateSize = sizeof(WorldCup), .start = start, .reset = reset, .runPicture = runPicture };
