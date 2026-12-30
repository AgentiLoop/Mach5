// The PlayStation 2 around its processors: memory, interrupts, timers, DMA, and what lies between the two halves of it. It starts with
// Sony's own ROM, which is a file that its owner has; nothing of that is here.
#ifndef PS2_H
#define PS2_H

#include <stddef.h>
#include "Ee.h"
#include "Gs.h"
#include "Iop.h"
#include "Ipu.h"
#include "Spu2.h"

#define PS2_RAM (32u << 20)
#define PS2_IOP_RAM (2u << 20)
#define PS2_ROM (4u << 20)
#define PS2_CLOCK 294912000u
#define PS2_CARD (16384u * 528u)        // bytes of a memory card
#define PS2_SETTINGS 1024               // bytes that stay while it is off
#define PS2_SLICE 512                   // cycles of the main processor in which nobody looks at the others

// Of a controller, as it says them itself: 0 is pressed there, 1 here.
enum { Ps2Select = 1, Ps2LeftStick = 2, Ps2RightStick = 4, Ps2Start = 8, Ps2Up = 16, Ps2Right = 32, Ps2Down = 64, Ps2Left = 128, Ps2L2 = 256, Ps2R2 = 512, Ps2L1 = 1024, Ps2R1 = 2048, Ps2Triangle = 4096, Ps2Circle = 8192, Ps2Cross = 16384, Ps2Square = 32768 };
typedef struct { int isThere; uint16_t buttons; uint8_t rightX, rightY, leftX, leftY; } Ps2Pad;

typedef struct Ps2Disc Ps2Disc;                 // Disc.c
Ps2Disc *ps2DiscOpen(const char *path, char *problem, size_t room);     // .iso, or .bin with 2352 bytes a sector
void ps2DiscClose(Ps2Disc *disc);
int ps2DiscRead(Ps2Disc *disc, uint32_t sector, uint8_t bytes[2048]);
uint32_t ps2DiscSectors(const Ps2Disc *disc);
int ps2DiscIsCd(const Ps2Disc *disc);
int ps2DiscProgram(Ps2Disc *disc, char *name, size_t room);             // as SYSTEM.CNF names it, "cdrom0:\..."

typedef struct { uint32_t control, place, count, tag, stack[2], inside; int isEnding, isStarted, used, tagLeft; uint32_t tagWords[2]; } Ps2Dma;        // used: words of the quad at `place`
typedef struct { uint32_t mode, count, compare, hold; uint64_t rest; } Ps2Timer;
typedef struct { uint32_t place, size, control, tag, left; int isEnding; } Ps2SideDma;
typedef struct { uint32_t words[64], first, count; } Ps2Queue;
typedef struct { uint64_t names; uint32_t left, name, nameCount, way; int isLast; } GifPath;      // left: loops
typedef struct {
    uint32_t row[4], column[4], mask, cycle, mode, mark, code, itops, itop, base, offset, tops, top, errors, number;
    uint32_t left, address, step, elements, held; int isDoubled, isStopped, wantsStop, isActive;       // of the command that is not over yet
    uint8_t rest[20];
} Vif;

typedef struct Ps2 {
    Ee ee;
    Iop iop;
    Vu vu[2];
    Gs gs;
    Spu2 spu;
    uint8_t *ram, *iopRam, *rom, *scratch, *vuMemory;        // vuMemory: VU0's program and data, 4 KB each, and VU1's, 16 KB each
    uint8_t *moreRoms[2];               // rom1 and rom2, 4 MB each; NULL: not there
    uint8_t *reads[65536], *writes[65536];

    uint32_t interrupts, interruptMask, dmaControl, dmaStatus, dmaPriority, dmaSkip, dmaRingSize, dmaRing, dmaStall, dmaHeld;
    Ps2Dma dma[10];
    Ps2Timer timers[4];
    uint64_t timersAt;
    uint32_t memorySetup, memoryAnswer, memoryDevices;       // the RDRAM's, that the ROM looks for
    GifPath gif[3];
    int gifActive, isGifMasked;         // gifActive: the path whose packet is not over, 1 to 3
    uint32_t gifMode, gifControl;
    Vif vif[2], behind;                 // behind: the second one as its thread has it, where there is one (Gs.front)
    GifPath kicked;                     // the vector unit's packet
    Ipu ipu;

    // Between both halves.
    uint32_t mainMessage, sideMessage, mainFlags, sideFlags, sifControl;
    Ps2Queue sif[2];                    // to the main processor, and from it

    // The IOP's half (Side.c).
    uint32_t sideInterrupts, sideMask, sideIsOn;
    uint32_t sideDmaPriority[2], sideDmaStatus[2], sideDmaOn;
    Ps2SideDma sideDma[13];
    Ps2Timer sideTimers[6];
    uint64_t sideTimersAt;
    uint32_t sideRegisters[0x800];      // what is only kept: of 1F801000 to 1F802FFF
    uint8_t scratchSide[1024];
    struct { uint32_t orders[16], ways[8], control, answers[3], state; uint8_t in[1024], out[1024]; uint32_t inCount, outCount, outAt, chunk; } sio;
    struct { uint8_t isConfiguring, isAnalog, hasPressure, isLocked, motors[6]; } padStates[2];
    Ps2Pad pads[2];
    uint8_t *card;                      // the memory card in the first slot (Card.c); whoever has it in a file puts it here
    uint32_t cardChanges;
    int hasCard;                        // it is in the slot
    struct { uint32_t at; uint8_t ending; } cardState;

    // The disc drive (Drive.c).
    Ps2Disc *disc;
    struct {
        uint8_t command, answer, state, error, reason, settings[16], given[16], sideCommand, sideGiven[32], sideAnswer[32];
        uint32_t givenCount, sideGivenCount, sideAnswerCount, sideAnswerAt, sector, sectorsLeft, sectorSize;
        uint64_t due; int isReading, configWay, configArea, configLeft, configAt;
        uint8_t bytes[2340]; uint32_t bytesAt, bytesCount;
    } drive;
    uint8_t settings[PS2_SETTINGS];
    uint32_t settingChanges;
    int64_t clock;                      // seconds since 1970, for its calendar; set by whoever knows

    const uint8_t *program;             // an ELF that is started in place of the browser; it stays its owner's
    size_t programSize;
    int hasStarted, startsDisc;
    int isPal, line, isOddField;
    uint32_t fields, unknownCount, unknownAddress;
    void (*said)(void *context, char letter);           // what programs print
    void *context;
} Ps2;

Ps2 *ps2Open(void);                                     // NULL: there is not enough memory
void ps2Close(Ps2 *machine);
int ps2SetRom(Ps2 *machine, const uint8_t *bytes, size_t size, char *problem, size_t room);     // before the first reset
int ps2SetMoreRom(Ps2 *machine, int number, const uint8_t *bytes, size_t size);         // 0: rom1, 1: rom2
int ps2SetProgram(Ps2 *machine, const uint8_t *bytes, size_t size, char *problem, size_t room);
void ps2Reset(Ps2 *machine);
void ps2CardFormat(uint8_t *card);                      // PS2_CARD bytes, with no files
void ps2RunField(Ps2 *machine);
uint32_t ps2FieldLength(const Ps2 *machine);            // in microseconds

// Between the files here.
void ps2Unknown(Ps2 *machine, uint32_t address);
void ps2Interrupt(Ps2 *machine, int number);            // the main processor's
void ps2LookAtInterrupts(Ps2 *machine);
uint32_t ps2DmaRead(Ps2 *machine, uint32_t address);
void ps2DmaWrite(Ps2 *machine, uint32_t address, uint32_t value);
void ps2RunDma(Ps2 *machine, uint32_t quads);
uint32_t ps2Gif(Ps2 *machine, int path, const uint8_t *quads, uint32_t count);          // how many it took
void ps2Kick(void *machine, uint32_t place);
void ps2UnitWords(void *machine, const uint32_t *words, uint32_t count);
uint32_t ps2Vif(Ps2 *machine, int number, const uint32_t *words, uint32_t count);
uint32_t ps2VifRead(Ps2 *machine, uint32_t address);
void ps2VifWrite(Ps2 *machine, uint32_t address, uint32_t value);
int ps2QueuePut(Ps2Queue *queue, uint32_t word);
uint32_t ps2QueueTake(Ps2Queue *queue);
uint32_t sideRead(void *machine, uint32_t address, int size);
void sideWrite(void *machine, uint32_t address, uint32_t value, int size);
const uint8_t *sideProgram(void *machine, uint32_t address);
void sideReset(Ps2 *machine);
void sideInterrupt(Ps2 *machine, int number);
void sideDmaDone(Ps2 *machine, int channel);
void sideRun(Ps2 *machine);                             // what is not its processor, for a slice
void sideLine(Ps2 *machine);                            // a line of the picture is over
void cardAnswer(Ps2 *machine, const uint8_t *in, uint32_t size, uint8_t *out);
void driveReset(Ps2 *machine);
void driveRun(Ps2 *machine);
uint32_t driveRead(Ps2 *machine, uint32_t address);
void driveWrite(Ps2 *machine, uint32_t address, uint8_t value);
#endif
