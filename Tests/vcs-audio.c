// Original audio fixtures; optional gameplay check uses only a user-supplied ROM.
#include "../X51/VCS/VCS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static VCS machine;
static uint8_t cartridge[8193];

static void clocks(unsigned count) {
    while (count--) (void)vcsRead(&machine, 0x80);
}
static void fresh(void) {
    assert(vcsLoad(&machine, cartridge, 4096));
}
static unsigned transitions(unsigned mode, unsigned frequency) {
    fresh();
    vcsWrite(&machine, 0x15, mode);
    vcsWrite(&machine, 0x17, frequency);
    vcsWrite(&machine, 0x19, 15);
    unsigned changes = 0, previous = machine.audio[0].output;
    for (unsigned cycle = 0; cycle < 38000; cycle++) {
        clocks(1);
        changes += previous != machine.audio[0].output;
        previous = machine.audio[0].output;
    }
    assert(machine.soundCount > 600 && machine.soundCount < 800);
    int low = 32767, high = -32768;
    for (unsigned sample = 0; sample < machine.soundCount; sample++) {
        if (machine.sound[sample] < low) low = machine.sound[sample];
        if (machine.sound[sample] > high) high = machine.sound[sample];
    }
    assert(low < 0 && high > 0);
    return changes;
}
int main(int count, char **arguments) {
    memset(cartridge, 0xEA, 4096);
    cartridge[4092] = 0; cartridge[4093] = 0xF0;
    fresh();
    clocks(38000);
    assert(machine.soundCount == machine.cycles * 22050 / 1193182);
    for (unsigned sample = 0; sample < machine.soundCount; sample++) assert(!machine.sound[sample]);
    assert(transitions(4, 0) == 1000);
    assert(transitions(4, 3) == 250);
    unsigned divided = transitions(12, 3);
    assert(divided >= 83 && divided <= 84);
    assert(transitions(8, 0) > 100);
    assert(transitions(9, 0) > 100);
    fresh();
    vcsWrite(&machine, 0x15, 4); vcsWrite(&machine, 0x16, 4);
    vcsWrite(&machine, 0x17, 3); vcsWrite(&machine, 0x18, 3);
    vcsWrite(&machine, 0x19, 15); vcsWrite(&machine, 0x1A, 15);
    clocks(38000);
    int peak = 0;
    for (unsigned sample = 0; sample < machine.soundCount; sample++) {
        if (machine.sound[sample] > peak) peak = machine.sound[sample];
    }
    assert(peak > 20000 && peak <= 27000);
    clocks(100000);
    assert(machine.soundCount == 1024);
    machine.soundCount = 0;
    clocks(1000);
    assert(machine.soundCount >= 18 && machine.soundCount <= 19);
    vcsReset(&machine);
    assert(machine.soundCount == 0 && machine.soundFilter == 0);
    clocks(38000);
    for (unsigned sample = 0; sample < machine.soundCount; sample++) assert(!machine.sound[sample]);
    puts("VCS audio: silence, sample rate, tone dividers, noise activity, channel mixing, buffer bounds and reset passed");
    if (count == 1) return 0;
    assert(count == 2);
    FILE *file = fopen(arguments[1], "rb"); assert(file);
    size_t size = fread(cartridge, 1, sizeof cartridge, file);
    assert(!ferror(file)); fclose(file);
    assert(vcsLoad(&machine, cartridge, size));
    unsigned nonzero = 0, modes = 0, partial = 0;
    uint64_t samples = 0, elapsed = 0;
    unsigned remainder = 0;
    for (unsigned chunk = 0; chunk < 1800; chunk++) {
        machine.switches = chunk >= 650 && chunk < 690 ? 254 : 255;
        machine.joystick = chunk >= 150 ? 0xAF : 255;
        machine.triggers[0] = chunk >= 150 && chunk % 20 < 10 ? 0 : 128;
        unsigned frame = machine.frames;
        uint64_t before = machine.cycles;
        assert(vcsRunFrame(&machine));
        partial += frame == machine.frames;
        uint64_t time = (machine.cycles - before) * 1000000 + remainder;
        elapsed += time / 1193182; remainder = time % 1193182;
        for (unsigned sample = 0; sample < machine.soundCount; sample++) nonzero += machine.sound[sample] != 0;
        samples += machine.soundCount; machine.soundCount = 0;
        for (unsigned channel = 0; channel < 2; channel++)
            if (machine.tia[0x19 + channel] & 15) modes |= 1u << (machine.tia[0x15 + channel] & 15);
    }
    assert(samples == machine.cycles * 22050 / 1193182);
    assert(elapsed == (machine.cycles - 7) * 1000000 / 1193182);
    printf("Supplied ROM: %u VSYNC, %u partial chunks, %llu samples, %u nonzero, audio modes %04x, %llu microseconds\n",
        machine.frames, partial, (unsigned long long)samples, nonzero, modes, (unsigned long long)elapsed);
    assert(nonzero > 0);
    return 0;
}
