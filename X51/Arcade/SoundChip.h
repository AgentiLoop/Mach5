// Yamaha's sound chip YM2608 (SoundChip.c): six voices that four sines each make by shaking each
// other's pitch, three square waves with noise, and one voice of recorded samples. Its rhythm
// instruments, which are in a ROM of the chip itself, and its slow trembling are not here.
#ifndef SOUND_CHIP_H
#define SOUND_CHIP_H
#include <stdint.h>

#define SOUND_CHIP_RATE 55555       // levels a second at 8 MHz

typedef struct {
    uint32_t phase;                 // 20 bits; the upper ten say where in the sine
    int level;                      // how quiet: 0 to 1023, each 3/32 dB
    int stage;                      // of its rise and fall
    uint8_t detune, multiple, loudness, scaling, attack, decay, sustain, release, sustainLevel;
} Sine;
typedef struct { Sine sines[4]; int last[2]; uint16_t pitch; uint8_t octave, pitchLatch, way, feedback, isHeard; } Voice;
typedef struct { uint32_t start, end, place, fraction; int signal, before, step, isOn, isSecondHalf; } Recording;

typedef struct SoundChip {
    const uint8_t *samples;
    uint32_t sampleBytes;
    uint8_t selected[2], registers[2][256];
    uint8_t status;                 // 1 and 2: the timers have run out
    int timerA, timerB;
    Voice voices[6];
    int riseTime;
    uint32_t riseCount;
    int squareTimes[3], squares[3], noiseTime, shapeTime, shapeStep, isShapeDone;
    uint32_t noise;
    int squareRest;
    Recording recording;
} SoundChip;

void startSoundChip(SoundChip *chip, const uint8_t *samples, uint32_t sampleBytes);
void writeSoundChip(SoundChip *chip, int address, uint8_t value);   // 0 to 3, as its pins
uint8_t readSoundChip(const SoundChip *chip, int address);
int runSoundChip(SoundChip *chip);              // for one level's time; the level
int soundChipInterrupts(const SoundChip *chip); // whether its timers ask for an interrupt

#endif
