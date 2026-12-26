// The YM2608, as its makers describe it: a level of each voice at a time.
#include <math.h>
#include <string.h>
#include "SoundChip.h"

enum { StageAttack, StageDecay, StageSustain, StageRelease };
#define QUIETEST 1023
#define SMALLEST_STEP 127
#define LARGEST_STEP 24576

static int16_t sineTable[1024];
static float loudnessTable[2048];       // of a level, and of what lies beyond the quietest

static void makeTables(void) {
    if (loudnessTable[0]) return;
    for (int place = 0; place < 1024; place++) sineTable[place] = (int16_t)(8191 * sin((place * 2 + 1) * 3.14159265358979 / 1024));
    double loudness = 1;                // half as loud every 64 steps
    for (int level = 0; level < 2048; level++, loudness *= 0.98922801319397546) loudnessTable[level] = level < QUIETEST ? (float)loudness : 0;
}

void startSoundChip(SoundChip *chip, const uint8_t *samples, uint32_t sampleBytes) {
    makeTables();
    memset(chip, 0, sizeof *chip);
    chip->samples = samples;
    chip->sampleBytes = sampleBytes;
    chip->noise = 1;
    for (int voice = 0; voice < 6; voice++) {
        chip->voices[voice].isHeard = 1;
        for (int sine = 0; sine < 4; sine++) { chip->voices[voice].sines[sine].level = QUIETEST; chip->voices[voice].sines[sine].stage = StageRelease; }
    }
}

// MARK: Voices of sines

static int keyOf(const Voice *voice) {
    int top = voice->pitch >> 10 & 1, next = voice->pitch >> 7 & 7;
    return voice->octave << 2 | top << 1 | (top ? next != 0 : next == 7);
}

static int speedOf(const Voice *voice, const Sine *sine, int rate) {
    if (!rate) return 0;
    int speed = rate * 2 + (keyOf(voice) >> (3 - sine->scaling));
    return speed > 63 ? 63 : speed;
}

static void moveLevel(const Voice *voice, Sine *sine, uint32_t count) {
    static const uint8_t slow[4] = { 0xAA, 0xBA, 0xEE, 0xFE }, fast[4] = { 0x00, 0x88, 0xAA, 0xEE };    // in which of eight turns it moves, or moves twice as far
    const uint8_t rates[4] = { sine->attack, sine->decay, sine->sustain, (uint8_t)(sine->release * 2 + 1) };
    if (sine->stage == StageAttack && sine->level == 0) sine->stage = StageDecay;
    if (sine->stage == StageDecay && sine->level >= sine->sustainLevel * 32) sine->stage = StageSustain;
    int speed = speedOf(voice, sine, rates[sine->stage]), shift = 11 - (speed >> 2), step;
    if (!speed || (shift > 0 && count & ((1u << shift) - 1))) return;
    if (shift >= 0) step = slow[speed & 3] >> (count >> shift & 7) & 1;
    else step = (1 + (fast[speed & 3] >> (count & 7) & 1)) << (-1 - shift);
    if (sine->stage == StageAttack) { sine->level += (~sine->level * step) >> 4; if (sine->level < 0) sine->level = 0; }
    else { sine->level += step; if (sine->level > QUIETEST) sine->level = QUIETEST; }
}

static void press(const Voice *voice, Sine *sine, int isDown) {
    if (!isDown) { sine->stage = StageRelease; return; }
    if (sine->stage != StageRelease) return;
    sine->stage = StageAttack;
    sine->phase = 0;
    if (speedOf(voice, sine, sine->attack) >= 62) sine->level = 0;
}

// The sine at its place, moved by `shake` 1024ths of a turn; then a step on.
static int playSine(const Voice *voice, Sine *sine, int shake) {
    static const uint8_t detunes[32][4] = {
        { 0, 0, 1, 2 }, { 0, 0, 1, 2 }, { 0, 0, 1, 2 }, { 0, 0, 1, 2 }, { 0, 1, 2, 2 }, { 0, 1, 2, 3 }, { 0, 1, 2, 3 }, { 0, 1, 2, 3 },
        { 0, 1, 2, 4 }, { 0, 1, 3, 4 }, { 0, 1, 3, 4 }, { 0, 1, 3, 5 }, { 0, 2, 4, 5 }, { 0, 2, 4, 6 }, { 0, 2, 4, 6 }, { 0, 2, 5, 7 },
        { 0, 2, 5, 8 }, { 0, 3, 6, 8 }, { 0, 3, 6, 9 }, { 0, 3, 7, 10 }, { 0, 4, 8, 11 }, { 0, 4, 8, 12 }, { 0, 4, 9, 13 }, { 0, 5, 10, 14 },
        { 0, 5, 11, 16 }, { 0, 6, 12, 17 }, { 0, 6, 13, 19 }, { 0, 7, 14, 20 }, { 0, 8, 16, 22 }, { 0, 8, 16, 22 }, { 0, 8, 16, 22 }, { 0, 8, 16, 22 }
    };
    int level = (int)((float)sineTable[((int)(sine->phase >> 10) + shake) & 1023] * loudnessTable[sine->level + sine->loudness * 8]);
    int step = (voice->pitch << voice->octave) >> 1, detune = detunes[keyOf(voice)][sine->detune & 3];
    step = (step + (sine->detune & 4 ? -detune : detune)) & 0x1FFFF;
    sine->phase = (sine->phase + (uint32_t)(sine->multiple ? step * sine->multiple : step >> 1)) & 0xFFFFF;
    return level;
}

static int playVoice(Voice *voice) {
    Sine *sines = voice->sines;
    int first = playSine(voice, &sines[0], voice->feedback ? (voice->last[0] + voice->last[1]) >> (10 - voice->feedback) : 0), before = voice->last[0], second, third, level;
    voice->last[1] = voice->last[0];
    voice->last[0] = first;
    first = before;                     // what the others hear of it is a moment old
    switch (voice->way) {               // who shakes whom, and who is heard
    case 0: second = playSine(voice, &sines[1], first >> 1); third = playSine(voice, &sines[2], second >> 1); level = playSine(voice, &sines[3], third >> 1); break;
    case 1: second = playSine(voice, &sines[1], 0); third = playSine(voice, &sines[2], (first + second) >> 1); level = playSine(voice, &sines[3], third >> 1); break;
    case 2: second = playSine(voice, &sines[1], 0); third = playSine(voice, &sines[2], second >> 1); level = playSine(voice, &sines[3], (first + third) >> 1); break;
    case 3: second = playSine(voice, &sines[1], first >> 1); third = playSine(voice, &sines[2], 0); level = playSine(voice, &sines[3], (second + third) >> 1); break;
    case 4: second = playSine(voice, &sines[1], first >> 1); third = playSine(voice, &sines[2], 0); level = second + playSine(voice, &sines[3], third >> 1); break;
    case 5: second = playSine(voice, &sines[1], first >> 1); third = playSine(voice, &sines[2], first >> 1); level = second + third + playSine(voice, &sines[3], first >> 1); break;
    case 6: second = playSine(voice, &sines[1], first >> 1); third = playSine(voice, &sines[2], 0); level = second + third + playSine(voice, &sines[3], 0); break;
    default: second = playSine(voice, &sines[1], 0); third = playSine(voice, &sines[2], 0); level = first + second + third + playSine(voice, &sines[3], 0); break;
    }
    level = level > 8191 ? 8191 : level < -8192 ? -8192 : level;
    return voice->isHeard ? level : 0;
}

static void changeVoice(SoundChip *chip, int bank, int number, uint8_t value) {
    int channel = number & 3;
    if (channel == 3) return;
    Voice *voice = &chip->voices[bank * 3 + channel];
    if (number >= 0xA0) {
        switch (number >> 2 & 7) {
        case 0: voice->pitch = (uint16_t)((voice->pitchLatch & 7) << 8 | value); voice->octave = voice->pitchLatch >> 3 & 7; break;
        case 1: voice->pitchLatch = value; break;
        case 4: voice->way = value & 7; voice->feedback = value >> 3 & 7; break;
        case 5: voice->isHeard = (value & 0xC0) != 0; break;
        default: break;
        }
        return;
    }
    static const uint8_t order[4] = { 0, 2, 1, 3 };
    Sine *sine = &voice->sines[order[number >> 2 & 3]];
    switch (number >> 4) {
    case 3: sine->detune = value >> 4 & 7; sine->multiple = value & 15; break;
    case 4: sine->loudness = value & 127; break;
    case 5: sine->scaling = value >> 6; sine->attack = value & 31; break;
    case 6: sine->decay = value & 31; break;
    case 7: sine->sustain = value & 31; break;
    case 8: sine->sustainLevel = value >> 4 == 15 ? 31 : value >> 4; sine->release = value & 15; break;
    default: break;
    }
}

// MARK: Square waves

// 0 to 31, each step 1.5 dB.
static int squareLoudness(int step) { static const uint8_t parts[4] = { 128, 152, 181, 215 }; return step ? (parts[step & 3] * 32 << (step >> 2)) >> 7 : 0; }

static int playSquares(SoundChip *chip) {
    const uint8_t *registers = chip->registers[0];
    int sum = 0, turns = 0;
    for (chip->squareRest += 250000; chip->squareRest >= SOUND_CHIP_RATE; chip->squareRest -= SOUND_CHIP_RATE, turns++) {
        for (int square = 0; square < 3; square++) {
            int period = registers[square * 2] | (registers[square * 2 + 1] & 15) << 8;
            if (++chip->squareTimes[square] >= period) { chip->squareTimes[square] = 0; chip->squares[square] ^= 1; }
        }
        if (++chip->noiseTime >= (registers[6] & 31) * 2) { chip->noiseTime = 0; chip->noise = chip->noise >> 1 | ((chip->noise ^ chip->noise >> 3) & 1) << 16; }
        if (++chip->shapeTime >= (registers[11] | registers[12] << 8)) {
            chip->shapeTime = 0;
            if (!chip->isShapeDone && ++chip->shapeStep >= 32) {
                int shape = registers[13];
                if (!(shape & 8) || shape & 1) chip->isShapeDone = 1; else chip->shapeStep = shape & 2 ? 32 | (chip->shapeStep & 64) : 0;
                if (!chip->isShapeDone && shape & 2) chip->shapeStep = (chip->shapeStep & 64) ^ 64;
            }
        }
        int shape = registers[13], step = chip->shapeStep & 31, isRising = ((shape >> 2 & 1) ^ (chip->shapeStep >> 6 & 1)) != 0;
        int shaped = chip->isShapeDone ? (shape & 8 && ((shape >> 2 & 1) ^ (shape >> 1 & 1)) ? 31 : 0) : isRising ? step : 31 - step;
        for (int square = 0; square < 3; square++) {
            int isHigh = (chip->squares[square] | (registers[7] >> square & 1)) & ((int)(chip->noise & 1) | (registers[7] >> (square + 3) & 1)), volume = registers[8 + square];
            if (isHigh) sum += squareLoudness(volume & 16 ? shaped : volume & 15 ? (volume & 15) * 2 + 1 : 0);
        }
    }
    return turns ? sum / turns : 0;
}

// MARK: Recorded samples

static void startRecording(SoundChip *chip) {
    const uint8_t *registers = chip->registers[1];
    int shift = registers[1] & 3 ? 5 : 2;       // in what pieces the memory is counted
    Recording *recording = &chip->recording;
    recording->start = (uint32_t)(registers[2] | registers[3] << 8) << shift;
    recording->end = ((uint32_t)(registers[4] | registers[5] << 8) + 1) << shift;
    recording->place = recording->start;
    recording->fraction = 0;
    recording->signal = recording->before = 0;
    recording->step = SMALLEST_STEP;
    recording->isSecondHalf = 0;
    recording->isOn = 1;
}

// Each sample is half a byte: how much further, in steps that grow and shrink with it.
static void nextSample(SoundChip *chip) {
    static const uint8_t growths[8] = { 57, 57, 57, 57, 77, 102, 128, 153 };
    Recording *recording = &chip->recording;
    if (recording->place >= recording->end) {
        if (chip->registers[1][0] & 0x10) startRecording(chip); else { recording->isOn = 0; recording->signal = recording->before = 0; return; }
    }
    uint8_t both = recording->place < chip->sampleBytes ? chip->samples[recording->place] : 0, half = recording->isSecondHalf ? both & 15 : both >> 4;
    int change = ((half & 7) * 2 + 1) * recording->step / 8, signal = recording->signal + (half & 8 ? -change : change);
    recording->before = recording->signal;
    recording->signal = signal > 32767 ? 32767 : signal < -32768 ? -32768 : signal;
    recording->step = recording->step * growths[half & 7] / 64;
    if (recording->step < SMALLEST_STEP) recording->step = SMALLEST_STEP;
    if (recording->step > LARGEST_STEP) recording->step = LARGEST_STEP;
    if (recording->isSecondHalf) recording->place++;
    recording->isSecondHalf = !recording->isSecondHalf;
}

static int playRecording(SoundChip *chip) {
    const uint8_t *registers = chip->registers[1];
    Recording *recording = &chip->recording;
    if (!recording->isOn) return 0;
    recording->fraction += (uint32_t)(registers[9] | registers[10] << 8);
    if (recording->fraction >> 16) { recording->fraction &= 0xFFFF; nextSample(chip); }
    int between = recording->before + (int)((int64_t)(recording->signal - recording->before) * recording->fraction >> 16);
    return registers[1] & 0xC0 ? between * registers[11] / 256 : 0;
}

// MARK: The chip's pins

void writeSoundChip(SoundChip *chip, int address, uint8_t value) {
    int bank = address >> 1 & 1;
    if (!(address & 1)) { chip->selected[bank] = value; return; }
    int number = chip->selected[bank];
    chip->registers[bank][number] = value;
    if (number >= 0x30 && number < 0xB8) changeVoice(chip, bank, number, value);
    else if (bank == 0 && number == 13) { chip->shapeStep = chip->shapeTime = chip->isShapeDone = 0; }
    else if (bank == 0 && number == 0x27) chip->status &= (uint8_t)~(value >> 4 & 3);
    else if (bank == 0 && number == 0x28 && (value & 3) != 3) {
        Voice *voice = &chip->voices[(value & 3) + (value & 4 ? 3 : 0)];
        for (int sine = 0; sine < 4; sine++) press(voice, &voice->sines[sine], value >> (4 + sine) & 1);
    } else if (bank == 1 && number == 0) {
        if (value & 1) chip->recording.isOn = 0; else if (value & 0x80 && value & 0x20) startRecording(chip);
    }
}

uint8_t readSoundChip(const SoundChip *chip, int address) {
    if (address == 0) return chip->status;
    if (address == 2) return (uint8_t)(chip->status | (chip->recording.isOn ? 0x20 : 0));
    return address == 3 ? 0 : chip->selected[0] == 0xFF ? 1 : chip->selected[0] < 16 ? chip->registers[0][chip->selected[0]] : 0;
}

int soundChipInterrupts(const SoundChip *chip) { return chip->status != 0; }

static void runTimers(SoundChip *chip) {
    const uint8_t *registers = chip->registers[0];
    uint8_t mode = registers[0x27];
    if (mode & 1 && ++chip->timerA >= 1024 - (registers[0x24] << 2 | (registers[0x25] & 3))) { chip->timerA = 0; if (mode & 4) chip->status |= 1; }
    if (mode & 2 && ++chip->timerB >= (256 - registers[0x26]) * 16) { chip->timerB = 0; if (mode & 8) chip->status |= 2; }
}

int runSoundChip(SoundChip *chip) {
    int level = 0;
    runTimers(chip);
    if (++chip->riseTime == 3) {
        chip->riseTime = 0;
        chip->riseCount++;
        for (int voice = 0; voice < 6; voice++) for (int sine = 0; sine < 4; sine++) moveLevel(&chip->voices[voice], &chip->voices[voice].sines[sine], chip->riseCount);
    }
    for (int voice = 0; voice < 6; voice++) level += playVoice(&chip->voices[voice]);
    return level + playSquares(chip) + playRecording(chip) / 2;
}
