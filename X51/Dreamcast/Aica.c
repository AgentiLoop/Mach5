// The Dreamcast's sound chip. See Aica.h. Registers are of 16 bits, each in four bytes of its own.
#include <math.h>
#include <string.h>
#include "Aica.h"

#define COMMON(place) chip->registers[(place) / 4]
#define MOST_LEVEL (0x3FFu << 16)
enum { Attack, FirstDecay, SecondDecay, Release };
enum { OfSamples = 10, OfTimer = 6, OfSoftware = 5 };           // interrupts by their bits

static float gains[1024 + 1];           // of levels, 96 dB of them
static uint32_t attackSteps[64], decaySteps[64];                // what a rate takes away in a sample

static void makeTables(void) {
    // Milliseconds from all the way down to all the way up, and back, for the first four rates; each four more it is twice as fast.
    static const double up[4] = { 8100, 6900, 6000, 4800 }, down[4] = { 118200, 101300, 88600, 70900 };
    if (gains[0] > 0) return;
    for (int level = 0; level <= 1024; level++) gains[level] = level >= 1023 ? 0 : (float)pow(10, -96.0 * level / 1024 / 20);
    for (int rate = 2; rate < 64; rate++) {
        double faster = (double)(1 << (rate - 2) / 4), samples = up[(rate - 2) & 3] / faster * AICA_RATE / 1000, other = down[(rate - 2) & 3] / faster * AICA_RATE / 1000;
        attackSteps[rate] = rate >= 62 ? MOST_LEVEL : (uint32_t)(65536 * 10 / samples + 1);     // of what is left: e to the tenth is about all of it
        decaySteps[rate] = (uint32_t)(MOST_LEVEL / other + 1);
    }
}

// MARK: - Interrupts and timers

static void lookForInterrupt(Aica *chip) {
    uint32_t asks = COMMON(0x28A0) & COMMON(0x289C) & 0x7FF;
    if (asks && !chip->arm.isAsked) {
        uint32_t bit = 0;
        while (!(asks >> bit & 1)) bit++;
        if (bit > 7) bit = 7;
        COMMON(0x2D00) = (COMMON(0x28A8) >> bit & 1) | (COMMON(0x28AC) >> bit & 1) << 1 | (COMMON(0x28B0) >> bit & 1) << 2;
    }
    chip->arm.isAsked = asks != 0;
}
static void happens(Aica *chip, uint32_t event) { COMMON(0x28A0) |= 1u << event; COMMON(0x28B8) |= 1u << event; }
int aicaAsks(const Aica *chip) { return (COMMON(0x28B8) & COMMON(0x28B4) & 0x7FF) != 0; }

static void bringTimers(Aica *chip) {
    for (uint32_t index = 0; index < 3; index++) {
        uint32_t *timer = &COMMON(0x2890 + index * 4);
        if (++chip->timerRest[index] < 1u << (*timer >> 8 & 7)) continue;
        chip->timerRest[index] = 0;
        if ((*timer & 255) == 255) happens(chip, OfTimer + index);
        *timer = (*timer & ~255u) | ((*timer + 1) & 255);
    }
}

// MARK: - Voices

static uint32_t *registersOf(Aica *chip, int voice) { return chip->registers + voice * 32; }

static uint32_t rateOf(const uint32_t *own, uint32_t rate) { // higher voices may fade faster
    uint32_t scaling = own[5] >> 10 & 15;
    int octave = (int)((own[6] >> 11 & 15) ^ 8) - 8, all = (int)rate * 2;
    if (!rate) return 0;
    if (scaling != 15) all += ((int)scaling + octave) * 2 + (int)(own[6] >> 9 & 1);
    return all < 0 ? 0 : all > 63 ? 63 : (uint32_t)all;
}

static int sampleAt(Aica *chip, const uint32_t *own, AicaVoice *voice, uint32_t place) {
    static const int16_t faster[8] = { 230, 230, 230, 230, 307, 409, 512, 614 };
    uint32_t start = (own[0] & 0x7F) << 16 | (own[1] & 0xFFFF), kind = own[0] >> 7 & 3;
    if (own[0] >> 10 & 1) { chip->noise = chip->noise * 1103515245 + 12345; return (int16_t)(chip->noise >> 16); }
    if (kind == 0) { int16_t value; memcpy(&value, chip->ram + ((start & ~1u) + place * 2) % 0x200000, 2); return value; }
    if (kind == 1) return (int8_t)chip->ram[(start + place) % 0x200000] * 256;
    // Four bits for each: a sign, and how many eighths of the step it goes, which grows and shrinks with that.
    uint32_t four = chip->ram[(start + place / 2) % 0x200000] >> (place & 1) * 4 & 15, much = four & 7;
    int by = voice->step * (int)(much * 2 + 1) / 8;
    if (by > 32767) by = 32767;
    voice->signal += four & 8 ? -by : by;
    if (voice->signal > 32767) voice->signal = 32767;
    if (voice->signal < -32768) voice->signal = -32768;
    voice->step = voice->step * faster[much] / 256;
    if (voice->step < 127) voice->step = 127;
    if (voice->step > 24576) voice->step = 24576;
    return voice->signal;
}

static void begin(Aica *chip, int number) {
    const uint32_t *own = registersOf(chip, number);
    AicaVoice *voice = &chip->voices[number];
    *voice = (AicaVoice){ .isOn = 1, .level = MOST_LEVEL, .step = 127, .swing = voice->swing };
    if (rateOf(own, own[4] & 31) >= 62) { voice->level = 0; voice->stage = FirstDecay; }
    if (!(own[2] & 0xFFFF)) { voice->loopStep = 127; voice->loopSignal = 0; }
    voice->now = sampleAt(chip, own, voice, 0);
    if ((own[2] & 0xFFFF) == 1) { voice->loopStep = voice->step; voice->loopSignal = voice->signal; }
    voice->next = sampleAt(chip, own, voice, 1);
}
static void keyAll(Aica *chip) { // one voice was told to: every one begins or ends as its own bit says
    for (int number = 0; number < AICA_VOICES; number++) {
        AicaVoice *voice = &chip->voices[number];
        if (registersOf(chip, number)[0] >> 14 & 1) { if (!voice->isOn || voice->stage == Release) begin(chip, number); }
        else if (voice->isOn) voice->stage = Release;
    }
}

static void goOn(Aica *chip, uint32_t *own, AicaVoice *voice) { // to the next sample
    uint32_t loop = own[2] & 0xFFFF, end = own[3] & 0xFFFF;
    voice->now = voice->next;
    voice->place++;
    if (voice->place >= end) {
        voice->hasLooped = 1;
        if (!(own[0] >> 9 & 1)) { // it is over, and its bit is taken back: or it would begin again with the next voice that is told to
            voice->isOn = 0; voice->level = MOST_LEVEL; own[0] &= ~0x4000u;
            return;
        }
        voice->place = loop < end ? loop + (voice->place - end) : 0;
    }
    if (voice->place >= loop && voice->stage == Attack && own[5] >> 14 & 1) voice->stage = FirstDecay;      // it is tied to the loop
    uint32_t next = voice->place + 1;
    if (next >= end && own[0] >> 9 & 1) { // the packed ones begin again as they were there; a long one (kind 3) goes on as it is
        next = loop;
        if ((own[0] >> 7 & 3) == 2) { voice->step = voice->loopStep; voice->signal = voice->loopSignal; }
    }
    if (next == loop && !voice->hasLooped && next > 1) { voice->loopStep = voice->step; voice->loopSignal = voice->signal; }
    voice->next = sampleAt(chip, own, voice, next);
}

static void fade(const uint32_t *own, AicaVoice *voice) {
    uint32_t rate;
    switch (voice->stage) {
    case Attack: {
        rate = rateOf(own, own[4] & 31);
        uint32_t by = (uint32_t)((uint64_t)voice->level * attackSteps[rate] >> 16) + (rate > 1 ? 256 : 0);
        voice->level = by < voice->level ? voice->level - by : 0;
        if (voice->level < 1u << 16) { voice->level = 0; if (!(own[5] >> 14 & 1)) voice->stage = FirstDecay; }
        return;
    }
    case FirstDecay:
        voice->level += decaySteps[rateOf(own, own[4] >> 6 & 31)];
        if (voice->level >> 21 >= (own[5] >> 5 & 31)) voice->stage = SecondDecay;
        break;
    case SecondDecay: voice->level += decaySteps[rateOf(own, own[4] >> 11 & 31)]; break;
    default: voice->level += decaySteps[rateOf(own, own[5] & 31)];
    }
    if (voice->level >= MOST_LEVEL) { voice->level = MOST_LEVEL; if (voice->stage == Release) voice->isOn = 0; }
}

// The slow wave: 0 to 255, by its shape.
static uint32_t swingOf(Aica *chip, const uint32_t *own, AicaVoice *voice) {
    static const uint16_t samples[32] = { 1020, 892, 764, 636, 508, 444, 380, 316, 252, 220, 188, 156, 124, 108, 92, 76, 60, 52, 44, 36, 28, 24, 20, 16, 12, 10, 8, 6, 4, 3, 2, 1 };    // for each of its 256 steps
    if (own[7] >> 15 & 1) { voice->swing = voice->swung = 0; return 0; }
    if (++voice->swung >= samples[own[7] >> 10 & 31]) { voice->swung = 0; voice->swing = (voice->swing + 1) & 255; if (!voice->swing) chip->noise = chip->noise * 1103515245 + 12345; }
    return voice->swing;
}
static uint32_t shapeOf(const Aica *chip, uint32_t shape, uint32_t swing) {
    switch (shape) { case 0: return swing; case 1: return swing < 128 ? 0 : 255; case 2: return swing < 128 ? swing * 2 : 511 - swing * 2; }
    return chip->noise >> 16 & 255;
}

static void hear(Aica *chip, int number, float *left, float *right) {
    uint32_t *own = registersOf(chip, number);
    AicaVoice *voice = &chip->voices[number];
    uint32_t swing = swingOf(chip, own, voice), send = own[9] >> 8 & 15, side = own[9] & 31, down = own[10] >> 8 & 255;
    int octave = (int)((own[6] >> 11 & 15) ^ 8) - 8;
    uint32_t pace = 0x400 | (own[6] & 0x3FF);          // 0x400 is as fast as the chip itself
    float value = (float)voice->now + (float)(voice->next - voice->now) * (float)voice->part / 16384;
    // Three decibels for each of its 15 ways to be sent, and to the side; 0: not at all.
    if (send) {
        uint32_t tremble = own[7] & 7 ? shapeOf(chip, own[7] >> 3 & 3, swing) >> (7 - (own[7] & 7)) : 0, level = (voice->level >> 16) + down * 4 + (tremble * 4 >> 1);
        float loud = value * gains[level > 1024 ? 1024 : level] * gains[(15 - send) * 32], less = (side & 15) == 15 ? 0 : gains[(side & 15) * 32];
        *left += side & 16 ? loud : loud * less;
        *right += side & 16 ? loud * less : loud;
    }
    fade(own, voice);
    if (own[7] >> 5 & 7) { // it goes up and down by at most so many hundredths of a half tone
        static const float most[8] = { 0, 3.5f, 7, 13.5f, 27, 55, 112, 230 };
        pace = (uint32_t)((float)pace * (1 + ((float)shapeOf(chip, own[7] >> 8 & 3, swing) / 127.5f - 1) * most[own[7] >> 5 & 7] * 0.000578f) + 0.5f);
    }
    voice->part += octave >= 0 ? pace << 4 << octave : pace << 4 >> -octave;
    while (voice->part >= 16384 && voice->isOn) { voice->part -= 16384; goOn(chip, own, voice); }
}

// MARK: - Registers

static void showVoice(Aica *chip) { // of the one that is asked about: how loud it is, where it is
    uint32_t number = COMMON(0x280C) >> 8 & 63;
    AicaVoice *voice = &chip->voices[number];
    uint32_t level = voice->isOn ? voice->level >> 16 << 3 : 0x1FFF;
    COMMON(0x2810) = (uint32_t)voice->hasLooped << 15 | (uint32_t)voice->stage << 13 | (level > 0x1FF8 ? 0x1FFF : level);
    COMMON(0x2814) = voice->place & 0xFFFF;
}
uint32_t aicaRead(Aica *chip, uint32_t place, int size) {
    if ((place & ~3u) == 0x2810 || (place & ~3u) == 0x2814) showVoice(chip);
    uint32_t value = COMMON(place & 0xFFFC);
    if ((place & ~3u) == 0x2800) value = (value & 0xFF0F) | 0x10;          // which chip it is
    if ((place & ~3u) == 0x2808) value = 0x0900;            // no music comes in, all has gone out
    if ((place & ~3u) == 0x2810) chip->voices[COMMON(0x280C) >> 8 & 63].hasLooped = 0;
    value >>= (place & 3) * 8;
    return size == 1 ? value & 255 : size == 2 ? value & 65535 : value;
}
void aicaWrite(Aica *chip, uint32_t place, uint32_t value, int size) {
    uint32_t *own = &COMMON(place & 0xFFFC), mask = (size == 1 ? 0xFFu : 0xFFFFu) << (place & 3) * 8 & 0xFFFF, before = *own;
    value = (before & ~mask) | (value << (place & 3) * 8 & mask);
    switch (place & 0xFFFC) {
    case 0x2810: case 0x2814: case 0x2D00: return;
    case 0x2890: case 0x2894: case 0x2898: chip->timerRest[((place & 0xFFFC) - 0x2890) / 4] = 0; break;
    case 0x28A0: value = before | (value & mask & 1 << OfSoftware); break;       // only this one can be asked for
    case 0x28A4: COMMON(0x28A0) &= ~(value & mask); value = 0; chip->arm.isAsked = 0; break;
    case 0x28B8: value = before | (value & mask & 1 << OfSoftware); break;
    case 0x28BC: COMMON(0x28B8) &= ~(value & mask); value = 0; break;
    case 0x2C00: if (before & 1 && !(value & 1)) arm7Reset(&chip->arm); break;
    case 0x2D04: if (value & mask & 1) chip->arm.isAsked = 0; break;
    }
    *own = value;
    if (place < 0x2000 && (place & 0x7C) == 0 && value >> 15 & 1) { *own &= 0x7FFF; keyAll(chip); }
    if (place >= 0x2800) lookForInterrupt(chip);
}

static uint32_t armRead(void *context, uint32_t address, int size) { return address < 0x810000 ? aicaRead(context, address & 0xFFFF, size) : 0; }
static void armWrite(void *context, uint32_t address, uint32_t value, int size) { if (address < 0x810000) aicaWrite(context, address & 0xFFFF, value, size); }

// MARK: - All of it

void aicaReset(Aica *chip, uint8_t *ram) {
    makeTables();
    memset(chip, 0, sizeof *chip);
    chip->ram = ram; chip->noise = 1;
    chip->arm.ram = ram; chip->arm.ramMask = 0x1FFFFF; chip->arm.board = chip; chip->arm.read = armRead; chip->arm.write = armWrite;
    arm7Reset(&chip->arm);
    COMMON(0x2C00) = 1;                 // the ARM7 waits until it is let go
}

void aicaRun(Aica *chip, uint32_t samples) {
    for (; samples; samples--) {
        float left = 0, right = 0, loud = COMMON(0x2800) & 15 ? gains[(15 - (COMMON(0x2800) & 15)) * 32] : 0;
        if (!(COMMON(0x2C00) & 1)) arm7Run(&chip->arm, AICA_ARM_STEPS);
        for (int number = 0; number < AICA_VOICES; number++) if (chip->voices[number].isOn) hear(chip, number, &left, &right);
        left *= loud; right *= loud;
        if (chip->made - chip->taken < AICA_ROOM) {
            int16_t *to = chip->sound[chip->made++ % AICA_ROOM];
            to[0] = (int16_t)(left > 32767 ? 32767 : left < -32768 ? -32768 : left); to[1] = (int16_t)(right > 32767 ? 32767 : right < -32768 ? -32768 : right);
        }
        bringTimers(chip);
        happens(chip, OfSamples);
        lookForInterrupt(chip);
        chip->samples++;
    }
}
uint32_t aicaTake(Aica *chip, int16_t (*to)[2], uint32_t most) {
    uint32_t count = 0;
    for (; count < most && chip->taken != chip->made; count++, chip->taken++) memcpy(to[count], chip->sound[chip->taken % AICA_ROOM], 4);
    return count;
}
