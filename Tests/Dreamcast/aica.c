// The Dreamcast's sound chip and the ARM7 beside it (X51/Dreamcast/Aica.c, Arm7.c). ArmCode.h is armcode.c for the ARM7.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Aica.h"
#include "ArmCode.h"
#include "armcode.c"

static int bad;
static Aica chip;
static uint8_t *ram;
static void isSo(const char *name, int64_t got, int64_t least, int64_t most) { if (got < least || got > most) { bad++; printf("DIFF %s is %lld, not %lld to %lld\n", name, (long long)got, (long long)least, (long long)most); } }
static void put(uint32_t place, uint32_t value) { memcpy(ram + place, &value, 4); }
static uint32_t get(uint32_t place) { uint32_t value; memcpy(&value, ram + place, 4); return value; }
static void begin(void) { memset(ram, 0, 2 << 20); aicaReset(&chip, ram); aicaWrite(&chip, 0x2800, 15, 4); }

static void processor(void) {
    Arm7 *cpu = &chip.arm;
    // Programs that a compiler made.
    for (uint32_t seed = 1; seed < 400; seed++) {
        uint32_t room[64];
        begin();
        memcpy(ram + 0x1000, armCode, sizeof armCode);
        cpu->r[0] = seed * 2654435761u; cpu->r[1] = 0x20000; cpu->r[2] = 8 + seed % 56; cpu->r[13] = 0x30000; cpu->r[14] = 0x100; cpu->r[15] = 0x1000;
        put(0x100, 0xEAFFFFFE);
        for (int turn = 0; turn < 2000 && cpu->r[15] != 0x100; turn++) arm7Run(cpu, 100);
        uint32_t wanted = work(seed * 2654435761u, room, 8 + seed % 56);
        if (cpu->r[0] != wanted || memcmp(ram + 0x20000, room, (8 + seed % 56) * 4)) { bad++; printf("DIFF of the compiled program %u: %x, not %x\n", seed, cpu->r[0], wanted); break; }
    }
    // A fast interrupt: registers of its own, and the way back. mov r8,#1; b .; and at 0x1C: mov r8,#5; mov r0,r14; subs pc,r14,#4
    begin();
    put(0, 0xE3A08001); put(4, 0xEAFFFFFE); put(0x1C, 0xE3A08005); put(0x20, 0xE1A0000E); put(0x24, 0xE25EF004);
    cpu->cpsr = 0x13; arm7Run(cpu, 2); cpu->isAsked = 1; arm7Run(cpu, 1);
    isSo("its mode", cpu->cpsr & 0xFF, 0xD1, 0xD1); isSo("its own r8", cpu->r[8], 5, 5);
    cpu->isAsked = 0; arm7Run(cpu, 2);
    isSo("the mode from before", cpu->cpsr & 0xFF, 0x13, 0x13); isSo("r8 from before", cpu->r[8], 1, 1); isSo("where it was, 4 further on", cpu->r[0], 8, 8); isSo("and goes on", cpu->r[15], 4, 4);
    // ldr r0,[r1] at an odd place: turned. swi, and stmia r1,{r13,r14}^ from there: the user's.
    begin();
    put(0x100, 0x44332211); put(0, 0xE5910001); put(4, 0xEF000000); put(8, 0xE8C16000);
    cpu->cpsr = 0x1F; cpu->r[1] = 0x100; cpu->r[13] = 77; cpu->r[14] = 88; arm7Run(cpu, 1); isSo("a turned word", cpu->r[0], 0x11443322, 0x11443322);
    arm7Run(cpu, 1); isSo("supervisor", cpu->cpsr & 0x1F, 0x13, 0x13); isSo("back to", cpu->r[14], 8, 8); arm7Run(cpu, 1); isSo("the user's r13", get(0x100), 77, 77); isSo("the user's r14", get(0x104), 88, 88);
}

static int16_t heard[20000][2];
static void voice(int number, uint32_t start, uint32_t kind, uint32_t loop, uint32_t end, uint32_t pitch, uint32_t sent) {
    uint32_t base = (uint32_t)number * 128;
    aicaWrite(&chip, base + 4, start & 0xFFFF, 4); aicaWrite(&chip, base + 8, loop, 4); aicaWrite(&chip, base + 12, end, 4);
    aicaWrite(&chip, base + 16, 31, 4); aicaWrite(&chip, base + 20, 0x3C00 | 31, 4); aicaWrite(&chip, base + 24, pitch, 4); aicaWrite(&chip, base + 36, sent, 4); aicaWrite(&chip, base + 40, 0x20, 4);
    aicaWrite(&chip, base, 0xC000 | kind << 7 | start >> 16, 4);
}
static uint32_t hear(uint32_t count) { aicaRun(&chip, count); return aicaTake(&chip, heard, 20000); }
static int most(uint32_t from, uint32_t to, int side) { int found = 0; for (uint32_t index = from; index < to; index++) { int value = abs(heard[index][side]); if (value > found) found = value; } return found; }
static int crossings(uint32_t count) { int found = 0; for (uint32_t index = 1; index < count; index++) found += heard[index - 1][0] < 0 && heard[index][0] >= 0; return found; }

static void voices(void) {
    enum { LOOPS = 1 << 9 >> 7 };       // of what `voice` moves on by 7
    // 100 samples of a sine, over and over: 441 a second.
    begin();
    for (int index = 0; index < 100; index++) { int16_t value = (int16_t)(20000 * sin(index * 2 * M_PI / 100)); memcpy(ram + 0x10000 + index * 2, &value, 2); ram[0x20000 + index] = (uint8_t)(value >> 8); }
    voice(3, 0x10000, 0 | LOOPS, 0, 100, 0, 15 << 8);
    isSo("samples", hear(4410), 4410, 4410); isSo("waves in a tenth of a second", crossings(4410), 43, 45); isSo("as loud as it was", most(0, 4410, 0), 19900, 20001); isSo("on both sides", most(0, 4410, 1), 19900, 20001);
    aicaWrite(&chip, 3 * 128 + 24, 1 << 11, 4); hear(4410); isSo("an octave up", crossings(4410), 87, 89);
    aicaWrite(&chip, 3 * 128 + 24, 15 << 11, 4); hear(4410); isSo("an octave down", crossings(4410), 21, 23);
    aicaWrite(&chip, 3 * 128 + 36, 13 << 8 | 0x1F, 4); hear(1000); isSo("6 decibels less, to the left", most(10, 1000, 0), 9900, 10200); isSo("nothing on the right", most(10, 1000, 1), 0, 0);
    aicaWrite(&chip, 3 * 128 + 40, 0x1020, 4); hear(1000); isSo("6 less by its level", most(10, 1000, 0), 4900, 5120);
    aicaWrite(&chip, 0x2800, 0, 4); hear(100); isSo("all of it off", most(0, 100, 0), 0, 0); aicaWrite(&chip, 0x2800, 15, 4);
    aicaWrite(&chip, 3 * 128, 0x8000 | LOOPS << 7 | 1, 4); hear(4000); isSo("let go", most(3900, 4000, 0), 0, 0); isSo("it is over", chip.voices[3].isOn, 0, 0);
    // Eight bits, once.
    begin(); for (int index = 0; index < 100; index++) ram[0x20000 + index] = (uint8_t)(int8_t)(100 * sin(index * 2 * M_PI / 100));
    voice(0, 0x20000, 1, 0, 100, 0, 15 << 8); hear(300); isSo("eight bits", most(0, 100, 0), 25000, 25700); isSo("only once", most(102, 300, 0), 0, 0);
    voice(9, 0x40000, 1, 0, 100, 0, 15 << 8); hear(300); isSo("nor again when another voice begins", most(0, 300, 0), 0, 0);
    voice(0, 0x20000, 1, 0, 100, 0, 15 << 8); hear(300); isSo("but when it is told to", most(0, 100, 0), 25000, 25700);
    // Four bits: packed here by the same rule, and heard as it was.
    static const int faster[8] = { 230, 230, 230, 230, 307, 409, 512, 614 };
    int signal = 0, step = 127; static int16_t was[8000];
    begin();
    for (int index = 0; index < 8000; index++) {
        was[index] = (int16_t)(12000 * sin(index * 0.05) + 5000 * sin(index * 0.21));
        int by = was[index] - signal, much = abs(by) * 4 / step; if (much > 7) much = 7;
        ram[0x30000 + index / 2] |= (uint8_t)((much | (by < 0 ? 8 : 0)) << (index & 1) * 4);
        int moved = step * (much * 2 + 1) / 8; signal += by < 0 ? -moved : moved; if (signal > 32767) signal = 32767; if (signal < -32768) signal = -32768;
        step = step * faster[much] / 256; if (step < 127) step = 127; if (step > 24576) step = 24576;
    }
    voice(5, 0x30000, 2, 0, 8000, 0, 15 << 8); hear(7900);
    double error = 0, all = 0; for (int index = 100; index < 7800; index++) { double off = heard[index][0] - was[index]; error += off * off; all += (double)was[index] * was[index]; }
    isSo("packed, off by thousandths", (int64_t)(sqrt(error / all) * 1000), 0, 60);
    isSo("where it is, for who asks", (aicaWrite(&chip, 0x280C, 5 << 8, 4), aicaRead(&chip, 0x2814, 4)), 7895, 7905);
    // Slowly louder, and softer to a level.
    begin(); for (int index = 0; index < 100; index++) { int16_t value = index < 50 ? 20000 : -20000; memcpy(ram + 0x10000 + index * 2, &value, 2); }
    voice(1, 0x10000, LOOPS, 0, 100, 0, 15 << 8); aicaWrite(&chip, 128, 0x8000, 4); hear(3000);
    aicaWrite(&chip, 128 + 16, 12, 4); aicaWrite(&chip, 128, 0xC000 | LOOPS << 7 | 1, 4); hear(8000);
    isSo("soft at first", most(0, 100, 0), 0, 6000); isSo("then loud", most(7000, 8000, 0), 15000, 20001); isSo("in between", most(1500, 1600, 0), most(200, 300, 0) + 1, most(7000, 8000, 0));
}

static void interrupts(void) {
    // The ARM7 counts what timer A asks (armtimer.s).
    begin();
    memcpy(ram, armTimer, sizeof armTimer);
    aicaWrite(&chip, 0x28A8, 0x40, 4);
    aicaWrite(&chip, 0x289C, 0x40, 4); aicaWrite(&chip, 0x2890, 156, 4);
    aicaWrite(&chip, 0x2C00, 0, 4);
    hear(50); isSo("not yet", get(0x40000), 0, 0); hear(60); isSo("timer A", get(0x40000), 1, 1); hear(2560); isSo("ten times more, 256 apart", get(0x40000), 11, 11);
    aicaWrite(&chip, 0x2C00, 1, 4); hear(1000); isSo("it stands still", get(0x40000), 11, 11);
    // And the SH-4.
    begin(); isSo("nothing", aicaAsks(&chip), 0, 0); aicaWrite(&chip, 0x28B8, 0x20, 4); isSo("not wanted", aicaAsks(&chip), 0, 0); aicaWrite(&chip, 0x28B4, 0x20, 4); isSo("asked for", aicaAsks(&chip), 1, 1); aicaWrite(&chip, 0x28BC, 0x20, 4); isSo("taken back", aicaAsks(&chip), 0, 0);
    aicaWrite(&chip, 0x2894, 0x100 | 250, 4); aicaWrite(&chip, 0x28B4, 0x80, 4); hear(11); isSo("timer B, half as fast", aicaAsks(&chip), 0, 0); hear(1); isSo("now", aicaAsks(&chip), 1, 1);
    // Bytes of registers.
    aicaWrite(&chip, 0x101, 0x12, 1); aicaWrite(&chip, 0x100, 0x34, 1); isSo("two bytes", aicaRead(&chip, 0x100, 4), 0x1234, 0x1234); isSo("the upper one", aicaRead(&chip, 0x101, 1), 0x12, 0x12);
    // Whatever is written, it goes on.
    uint32_t random = 1; begin(); for (uint32_t index = 0; index < 1 << 16; index++) { random = random * 1103515245 + 12345; ram[index] = (uint8_t)(random >> 16); }
    for (int turn = 0; turn < 3000; turn++) { for (int count = 0; count < 20; count++) { random = random * 1103515245 + 12345; uint32_t place = random >> 8 & (turn & 1 ? 0x1FFF : 0x2FFF); random = random * 1103515245 + 12345; aicaWrite(&chip, place, random >> 9, 1 << (random >> 28 & 1) * 2); } hear(20); }
}

int main(void) {
    ram = calloc(1, 2 << 20);
    processor(); voices(); interrupts();
    free(ram);
    printf("aica done, %d not right\n", bad);
    return bad != 0;
}
