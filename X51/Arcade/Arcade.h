// Arcade: arcade boards of around 1980 in portable C. X51/Apps/Arcade.c is the window around them.
//
// A board (PacMan.c, Galaxian.c, WorldCup.c) is made of a Z80 or several (Z80.c), of what is in the
// game's chips, and of what the board does with addresses that are not memory. Which chips a game
// has and which board they belong in is not in here but in a text file, X51/Arcade/Games, which
// Games.c reads: a game for a board that is here already needs no more than its lines there.
#ifndef ARCADE_H
#define ARCADE_H

#include <stddef.h>
#include <stdint.h>

// MARK: The processor (Z80.c)

// In the order an instruction numbers them; there 6 is the byte HL points at, so F can have it here.
enum { RegisterB, RegisterC, RegisterD, RegisterE, RegisterH, RegisterL, RegisterF, RegisterA };

typedef struct Processor {
    uint8_t registers[8], otherRegisters[8];
    uint16_t indexX, indexY, stackPointer, programCounter;
    uint16_t hiddenAddress;                     // what the Z80 last calculated for itself; two flags show some of it
    uint8_t interruptPage, refreshCount, interruptMode;
    uint8_t takesInterrupts, keepsInterrupts;   // IFF1 and IFF2
    uint8_t hasJustAllowedInterrupts, isHalted;
    uint8_t interruptLine;                      // 1: an interrupt is asked for, until the board takes that back
    uint8_t endsInterruptWhenTaken;             // or until the processor has seen it
    uint8_t hasUrgentInterrupt;                 // the one that cannot be refused, once
    uint8_t interruptByte;                      // what the board answers when an interrupt is taken
    int cycles;                                 // still to be spent
    const uint8_t *readPages[256];              // the memory of each 256 bytes, or NULL: the board is asked
    uint8_t *writePages[256];
    void *board;
    uint8_t (*readBoard)(void *board, uint16_t address);
    void (*writeBoard)(void *board, uint16_t address, uint8_t value);
    uint8_t (*readPort)(void *board, uint16_t port);
    void (*writePort)(void *board, uint16_t port, uint8_t value);
} Processor;

void resetProcessor(Processor *processor);
// Goes on for so many cycles; an instruction that takes longer is counted against the next time.
void runProcessor(Processor *processor, int cycles);
// Lets the processor see memory at `address`; either may be NULL. Everything in whole 256 bytes.
void placeMemory(Processor *processor, uint32_t address, uint32_t byteCount, const uint8_t *readable, uint8_t *writable);

// MARK: Boards

#define SOUND_RATE 22050            // samples a second, what /dev/sound plays
#define SOUND_CAPACITY 4096         // samples of one picture's time, with room to spare
#define PORT_COUNT 5                // bytes of levers, buttons and switches a board has at most

enum Region { RegionProgram, RegionSecondProgram, RegionSoundProgram, RegionTiles, RegionMoreTiles, RegionSprites, RegionColors, RegionSound, RegionCount };

typedef struct Board Board;
typedef struct BoardKind {
    const char *name;               // as in the file of games
    const char *title, *parts;      // for people
    int width, height;              // of the picture as the board makes it, before the monitor is turned
    int picturesPerThousandSeconds;
    uint32_t regionSizes[RegionCount];  // of all chips of a kind together
    uint32_t stateSize;
    int variant;                    // for the board's own use
    void (*start)(Board *board);    // once the chips are in
    void (*reset)(Board *board);
    void (*runPicture)(Board *board);   // until the next picture is complete, with its sound
} BoardKind;

struct Board {
    const BoardKind *kind;
    uint8_t *regions[RegionCount];
    uint32_t regionSizes[RegionCount];
    uint8_t ports[PORT_COUNT];      // set before each picture
    uint32_t *picture;              // width * height numbers, 0xFFRRGGBB
    int16_t sound[SOUND_CAPACITY];
    int soundCount;                 // how many of them this picture's time gave
    int64_t soundSum;               // of the levels since the last sample
    int soundLevels, soundPhase, soundRest;
    void *state;
};

extern const BoardKind *const boardKinds[];
extern const int boardKindCount;
const BoardKind *findBoardKind(const char *name);

// The loudness at one of `rate` moments a second, 32767 at most; they become samples.
void addSoundLevel(Board *board, int level, int rate);
// What three or two resistors of 1000, 470 and 220 ohm make of a chip's byte: 0xFFRRGGBB.
uint32_t colorOfResistors(uint8_t bits, const int weights[3], const int blueWeights[2]);

extern const BoardKind pacManKind, pacManLargeKind, piranhaKind, galaxianKind, crazyMazeyKind, worldCupKind;

// MARK: Games (Games.c)

// What a hand can do. Those of the second player come after those of the first in the same order.
enum Action {
    ActionNone, ActionUp, ActionDown, ActionLeft, ActionRight, ActionButton1, ActionButton2, ActionButton3,
    ActionSecondUp, ActionSecondDown, ActionSecondLeft, ActionSecondRight, ActionSecondButton1, ActionSecondButton2, ActionSecondButton3,
    ActionCoin1, ActionCoin2, ActionStart1, ActionStart2, ActionService, ActionCount
};
typedef struct { uint8_t port, mask, action; } Contact;     // which bits turn over while something is held

typedef struct { char *name; uint8_t value; } Setting;
typedef struct { char *title; uint8_t port, mask, usual; int settingCount; Setting *settings; } Switch;

typedef struct Controls {
    char *name;
    uint8_t idle[PORT_COUNT];       // with nothing held and every switch as usual
    int contactCount, switchCount;
    Contact *contacts;
    Switch *switches;
} Controls;

typedef struct {                    // bytes of a chip and where they belong
    char *name;
    uint32_t checksum, from, to, byteCount;
    uint8_t region, step;           // step: 2 when each second byte is another chip's
    int source;                     // its number among the found files, or -1
} Chip;

typedef struct Game {
    char *name, *title, *maker, *year;
    const BoardKind *kind;
    const Controls *controls;
    int turn;                       // of the monitor: 0, 90 or 270
    char *cipher;                   // how the chips are scrambled: "none", "eyes" or "crazy"
    int chipCount, missingCount;
    Chip *chips;
    int *chosen;                    // for each switch the number of its setting
} Game;

typedef struct { char *path, *name; uint32_t checksum, size, packedSize, offset; uint8_t method, isKnown; } FoundFile;  // in an archive: where in it

typedef struct Collection {
    int gameCount, controlsCount, fileCount;
    Game *games;
    Controls **controls;
    FoundFile *files;
    char complaint[160];            // the first thing that was wrong with a file of games, or empty
} Collection;

// Adds the games a text file describes; without the file, none.
void readGames(Collection *collection, const char *path);
// Adds every file in a folder and those within it, and what is in .zip archives there.
void findFiles(Collection *collection, const char *folder);
// Finds out for every game which files are its chips. They are known by what is in them, not by their names.
void matchFiles(Collection *collection);
Game *findGame(Collection *collection, const char *name);
// Puts the chips in and switches it on. NULL: no memory, or a file cannot be read any more.
Board *openBoard(const Collection *collection, const Game *game);
void closeBoard(Board *board);
// Sets the board's ports: `held` has a bit for each Action.
void setPorts(Board *board, const Game *game, uint32_t held);
// The picture's size on the monitor, and one of its rows as it is seen there.
void sizeOnMonitor(const Game *game, int *width, int *height);
void readMonitorRow(const Board *board, const Game *game, int row, uint32_t *pixels);

uint32_t checksumOf(uint32_t before, const uint8_t *bytes, size_t byteCount);   // CRC-32; `before`: 0 to begin
// Deflate, as in .zip archives; whether it gave exactly that many bytes.
int unpack(const uint8_t *packed, size_t packedSize, uint8_t *bytes, size_t byteCount);

#endif
