// Original VCS prototype; no emulator implementation is imported.
#ifndef VCS_H
#define VCS_H
#include <stddef.h>
#include <stdint.h>

enum { VCSWidth = 160, VCSHeight = 192 };
enum { VCSCarry = 1, VCSZero = 2, VCSInterrupt = 4, VCSDecimal = 8,
       VCSBreak = 16, VCSUnused = 32, VCSOverflow = 64, VCSNegative = 128 };
typedef struct {
    uint8_t cartridge[8192], ram[128], tia[64], collisions[8];
    uint8_t accumulator, x, y, stack, status, bus;
    uint16_t programCounter, stoppedAt;
    uint8_t stoppedOpcode;
    int stopped, cartridgeSize, cartridgeBank;
    uint64_t cycles;
    unsigned horizontal, line, frames;
    int waitsForSync;
    uint8_t timer, timerFlag, portA, directionA, portB, directionB;
    unsigned timerInterval, timerRemaining;
    uint8_t joystick, switches, triggers[2], latchedTriggers[2];
    int hasPaddles;
    uint8_t paddles[4];                 // how far each is turned: 0 is all the way to the right
    uint64_t chargedSince;
    int position[5];
    uint8_t delayedPlayers[2], delayedBall;
    uint8_t picture[VCSWidth * VCSHeight]; // TIA color codes, not host byte order
    unsigned audioClock, sampleClock, soundCount;
    struct {
        unsigned divider, divideThree, divide31;
        uint16_t polynomial4, polynomial5, polynomial9;
        uint8_t output;
    } audio[2];
    int sampleTotal, sampleCycles, soundFilter;
    int16_t sound[1024]; // 22050 Hz mono, native byte order; consumer clears soundCount
} VCS;

// Flat 2 KB / 4 KB and 8 KB F8 cartridges. Failure leaves the previous machine untouched.
int vcsLoad(VCS *machine, const uint8_t *cartridge, size_t size);
void vcsReset(VCS *machine);
void vcsStep(VCS *machine);
// Bounded even when a cartridge never generates VSYNC. Returns zero on unsupported opcode.
int vcsRunFrame(VCS *machine);
// One bus cycle each; reads honor WSYNC. Also used by the hardware regression tests.
uint8_t vcsRead(VCS *machine, uint16_t address);
void vcsWrite(VCS *machine, uint16_t address, uint8_t value);
#endif
