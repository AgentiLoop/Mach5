// The Dreamcast's sound chip, the AICA: 64 voices, timers, and the interrupts of the ARM7 beside it (Arm7.c).
// Not here yet: its signal processor, with which some games make an echo; filters; and what is played from a disc of music.
#ifndef AICA_H
#define AICA_H

#include "Arm7.h"

#define AICA_VOICES 64
#define AICA_RATE 44100
#define AICA_ARM_STEPS 128              // instructions of the ARM7 for each sample
#define AICA_ROOM 8192                  // samples that wait to be taken, a power of two

typedef struct {
    int isOn, stage, isLooped, hasLooped;   // stage: attack, first and second decay, release
    uint32_t level;                     // how much is taken away, in 1/1024 of 96 dB and 65536ths of that
    uint32_t place, part;               // the sample that is heard, and how far to the next, in 16384ths
    int now, next;                      // both, 16 bits
    int step, signal;                   // of the packed ones (ADPCM): what the next is reckoned from
    int loopStep, loopSignal;           // the same where it begins again
    uint32_t swing, swung;              // of the slow wave that bends it
} AicaVoice;

typedef struct {
    uint8_t *ram;                       // 2 MB
    uint32_t registers[0x10000 / 4];
    AicaVoice voices[AICA_VOICES];
    Arm7 arm;
    uint32_t timerRest[3], noise;
    int16_t sound[AICA_ROOM][2];        // left and right
    uint32_t made, taken;
    uint64_t samples;
} Aica;

void aicaReset(Aica *chip, uint8_t *ram);
uint32_t aicaRead(Aica *chip, uint32_t place, int size);        // place: from 0 to 0xFFFF
void aicaWrite(Aica *chip, uint32_t place, uint32_t value, int size);
void aicaRun(Aica *chip, uint32_t samples);
int aicaAsks(const Aica *chip);         // whether it wants the SH-4's attention
uint32_t aicaTake(Aica *chip, int16_t (*to)[2], uint32_t most);     // how many samples there were

#endif
