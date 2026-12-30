#include <stdlib.h>
#include <string.h>
#include "Spu2.h"

#define CORE(core, number) spu->registers[((number) >> 1) + (core) * 0x200]
#define MIXER(core, number) spu->registers[(0x760 + (core) * 0x28 + (number)) >> 1]
#define PLACE(high, low) (((uint32_t)(high) << 16 | (low)) & (SPU_MEMORY - 1))
enum { Attack, Decay, Sustain, Release };

int spuOpen(Spu2 *spu) { spu->memory = calloc(SPU_MEMORY, 2); return spu->memory != NULL; }
void spuClose(Spu2 *spu) { free(spu->memory); spu->memory = NULL; }
void spuReset(Spu2 *spu) {
    uint16_t *memory = spu->memory;
    memset(spu, 0, sizeof *spu);
    spu->memory = memory;
    memset(memory, 0, SPU_MEMORY * 2);
    CORE(0, 0x344) = CORE(1, 0x344) = 0x80;
}
static void touch(Spu2 *spu, uint32_t place) { // somebody was there
    for (int core = 0; core < 2; core++) if (CORE(core, 0x19A) & 0x40 && PLACE(CORE(core, 0x19C), CORE(core, 0x19E)) == place) { spu->interrupts |= (uint16_t)(4 << core); spu->hasInterrupt = 1; }
}

uint16_t spuRead(Spu2 *spu, uint32_t address) {
    uint32_t place = address & 0x7FE;
    if (place == 0x7C2) return spu->interrupts;
    if (place >= 0x760) return spu->registers[place >> 1];
    int core = place >> 10 & 1;
    uint32_t number = place & 0x3FE;
    SpuCore *one = &spu->cores[core];
    if (number < 0x180) { // what a voice does now
        const SpuVoice *voice = &one->voices[number >> 4];
        if ((number & 15) == 10) return (uint16_t)voice->level;
    } else if (number >= 0x1C0 && number < 0x2E0) {
        const SpuVoice *voice = &one->voices[(number - 0x1C0) / 12];
        uint32_t which = (number - 0x1C0) % 12;
        if (which == 8) return (uint16_t)(voice->at >> 16);
        if (which == 10) return (uint16_t)voice->at;
    } else if (number == 0x1AC) { uint16_t value = spu->memory[one->transfer]; one->transfer = (one->transfer + 1) & (SPU_MEMORY - 1); return value; }
    else if (number == 0x340) return (uint16_t)one->ends;
    else if (number == 0x342) return (uint16_t)(one->ends >> 16);
    return spu->registers[place >> 1];
}
void spuWrite(Spu2 *spu, uint32_t address, uint16_t value) {
    uint32_t place = address & 0x7FE;
    if (place == 0x7C2) return;
    if (place >= 0x760) { spu->registers[place >> 1] = value; return; }
    int core = place >> 10 & 1;
    uint32_t number = place & 0x3FE;
    SpuCore *one = &spu->cores[core];
    if (number == 0x344) return;
    spu->registers[place >> 1] = value;
    switch (number) {
    case 0x19A:
        if (!(value & 0x40)) spu->interrupts &= (uint16_t)~(4 << core);
        if (!(value & 0x8000)) for (int index = 0; index < 24; index++) { one->voices[index].isOn = 0; one->voices[index].level = 0; }
        break;
    case 0x1A0: case 0x1A2: case 0x1A4: case 0x1A6:
        for (int bit = 0; bit < 16; bit++) if (value >> bit & 1) {
            int index = bit + (number & 2 ? 16 : 0);
            if (index >= 24) break;
            SpuVoice *voice = &one->voices[index];
            if (number >= 0x1A4) { voice->phaseOf = Release; voice->wait = 0; continue; }
            uint32_t from = 0x1C0 + (uint32_t)index * 12;
            *voice = (SpuVoice){ .isOn = 1, .isNew = 1, .phase = 28 << 12 };
            voice->start = voice->at = PLACE(CORE(core, from), CORE(core, from + 2)) & ~7u; voice->repeat = voice->at;
            one->ends &= ~(1u << index);
        }
        spu->registers[place >> 1] = 0;
        break;
    case 0x1A8: case 0x1AA: one->transfer = PLACE(CORE(core, 0x1A8), CORE(core, 0x1AA)); break;
    case 0x1AC: spu->memory[one->transfer] = value; touch(spu, one->transfer); one->transfer = (one->transfer + 1) & (SPU_MEMORY - 1); break;
    case 0x1B0: one->streamAt = 0; one->streamHalf = 0; one->wantsStream = (value & 3) != 0; break;
    case 0x340: case 0x342: one->ends = 0; break;
    }
    if (number >= 0x1C0 && number < 0x2E0 && (number - 0x1C0) % 12 >= 4 && (number - 0x1C0) % 12 < 8) { // where it goes on, said while it is heard
        uint32_t index = (number - 0x1C0) / 12, from = 0x1C0 + index * 12;
        one->voices[index].repeat = PLACE(CORE(core, from + 4), CORE(core, from + 6)) & ~7u;
    }
}
uint32_t spuTransfer(Spu2 *spu, int core, uint16_t *halves, uint32_t count, int isWriting) {
    SpuCore *one = &spu->cores[core];
    if (isWriting && CORE(core, 0x1B0) & (1 << core)) { // a stream: 256 samples of the left side, then as many of the right one
        if (!one->wantsStream) return 0;
        uint32_t base = (core ? 0x2400 : 0x2000) + (one->streamHalf ? 0x100u : 0);
        if (count > 512) count = 512;
        for (uint32_t index = 0; index < count; index++) spu->memory[base + (index < 256 ? index : 0x200 + index - 256)] = halves[index];
        one->streamHalf ^= 1; one->wantsStream = 0;
        return count;
    }
    for (uint32_t index = 0; index < count; index++) {
        if (isWriting) spu->memory[one->transfer] = halves[index]; else halves[index] = spu->memory[one->transfer];
        touch(spu, one->transfer);
        one->transfer = (one->transfer + 1) & (SPU_MEMORY - 1);
    }
    return count;
}

static int within(int value) { return value < -32768 ? -32768 : value > 32767 ? 32767 : value; }
static void nextBlock(Spu2 *spu, SpuCore *one, int index) { // of 16 bytes, with 28 samples
    static const int8_t firsts[5] = { 0, 60, 115, 98, 122 }, seconds[5] = { 0, 0, -52, -55, -60 };
    SpuVoice *voice = &one->voices[index];
    if (!voice->isNew) {
        uint16_t head = spu->memory[(voice->at + SPU_MEMORY - 8) & (SPU_MEMORY - 1)];
        if (head >> 8 & 1) {
            voice->at = voice->repeat; one->ends |= 1u << index;
            if (!(head >> 9 & 1)) { voice->isOn = 0; voice->level = 0; return; }
        }
    }
    voice->isNew = 0;
    uint16_t head = spu->memory[voice->at];
    if (head >> 10 & 1) voice->repeat = voice->at;
    int shift = head & 15, how = head >> 4 & 15;
    if (how > 4) how = 0;
    if (shift > 12) shift = 9;
    memcpy(voice->samples, voice->samples + 28, 3 * sizeof *voice->samples);
    for (uint32_t place = 0; place < 8; place++) touch(spu, voice->at + place);
    for (int number = 0; number < 28; number++) {
        int four = (int16_t)(spu->memory[voice->at + 1 + number / 4] >> number % 4 * 4 << 12), sample = within((four >> shift) + (voice->past[0] * firsts[how] + voice->past[1] * seconds[how] + 32) / 64);
        voice->past[1] = voice->past[0]; voice->past[0] = sample;
        voice->samples[3 + number] = (int16_t)sample;
    }
    voice->at = (voice->at + 8) & (SPU_MEMORY - 1);
}
static void shape(SpuVoice *voice, uint32_t first, uint32_t second) { // how loud it is, over the time
    int rate, isFalling = 0, isCurved, step;
    switch (voice->phaseOf) {
    case Attack: rate = first >> 8 & 0x7F; isCurved = first >> 15; break;
    case Decay: rate = (first >> 4 & 15) * 4; isFalling = isCurved = 1; break;
    case Sustain: rate = second >> 6 & 0x7F; isCurved = second >> 15; isFalling = second >> 14 & 1; break;
    default: rate = (second & 31) * 4; isCurved = second >> 5 & 1; isFalling = 1; break;
    }
    if (voice->wait) { voice->wait--; return; }
    int shift = rate >> 2;
    step = isFalling ? -8 + (rate & 3) : 7 - (rate & 3);
    uint32_t pause = shift > 11 ? 1u << (shift - 11) : 1;
    if (shift < 11) step *= 1 << (11 - shift);
    if (isCurved && !isFalling && voice->level > 0x6000) pause *= 4;
    if (isCurved && isFalling) step = step * voice->level >> 15;
    voice->wait = pause - 1;
    voice->level += step;
    if (voice->level < 0) voice->level = 0;
    if (voice->level > 0x7FFF) voice->level = 0x7FFF;
    if (voice->phaseOf == Attack && voice->level == 0x7FFF) voice->phaseOf = Decay;
    else if (voice->phaseOf == Decay && voice->level <= (int)((first & 15) + 1) * 0x800) voice->phaseOf = Sustain;
    else if (voice->phaseOf == Release && !voice->level) voice->isOn = 0;
}
static int volumeOf(uint16_t value) { return value & 0x8000 ? 0x3FFF : (int16_t)(value << 1) >> 1; }       // those that change by themselves are loud

void spuStep(Spu2 *spu) {
    int left = 0, right = 0;
    for (int core = 0; core < 2; core++) {
        SpuCore *one = &spu->cores[core];
        int sums[2] = { 0, 0 };
        uint32_t lefts = CORE(core, 0x188) | (uint32_t)CORE(core, 0x18A) << 16, rights = CORE(core, 0x190) | (uint32_t)CORE(core, 0x192) << 16;
        for (int index = 0; index < 24; index++) {
            SpuVoice *voice = &one->voices[index];
            if (!voice->isOn) continue;
            while (voice->phase >= 28 << 12 && voice->isOn) { voice->phase -= 28 << 12; nextBlock(spu, one, index); }
            if (!voice->isOn) continue;
            uint32_t from = (uint32_t)index * 16, at = voice->phase >> 12, part = voice->phase & 4095, pitch = CORE(core, from + 4);
            int sample = voice->samples[at + 2] + (((int)voice->samples[at + 3] - voice->samples[at + 2]) * (int)part >> 12);
            shape(voice, CORE(core, from + 6), CORE(core, from + 8));
            sample = sample * voice->level >> 15;
            if (lefts >> index & 1) sums[0] += sample * volumeOf(CORE(core, from)) >> 14;
            if (rights >> index & 1) sums[1] += sample * volumeOf(CORE(core, from + 2)) >> 14;
            voice->phase += pitch > 0x4000 ? 0x4000 : pitch;
        }
        if (CORE(core, 0x1B0) & (1 << core)) {
            uint32_t base = core ? 0x2400 : 0x2000;
            sums[0] += (int16_t)spu->memory[base + one->streamAt] * (int16_t)MIXER(core, 12) >> 15;
            sums[1] += (int16_t)spu->memory[base + 0x200 + one->streamAt] * (int16_t)MIXER(core, 14) >> 15;
            one->streamAt = (one->streamAt + 1) & 511;
            if (!(one->streamAt & 255)) one->wantsStream = 1;
        }
        left += within(sums[0]) * volumeOf(MIXER(core, 0)) >> 14; right += within(sums[1]) * volumeOf(MIXER(core, 2)) >> 14;
    }
    if (spu->heardCount == 4096) { spu->heardFirst = (spu->heardFirst + 1) & 4095; spu->heardCount--; }
    int16_t *to = spu->heard[(spu->heardFirst + spu->heardCount++) & 4095];
    to[0] = (int16_t)within(left); to[1] = (int16_t)within(right);
}
uint32_t spuTake(Spu2 *spu, int16_t (*samples)[2], uint32_t most) {
    uint32_t count = spu->heardCount < most ? spu->heardCount : most;
    for (uint32_t index = 0; index < count; index++) memcpy(samples[index], spu->heard[(spu->heardFirst + index) & 4095], 4);
    spu->heardFirst = (spu->heardFirst + count) & 4095; spu->heardCount -= count;
    return count;
}
