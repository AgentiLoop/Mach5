// Original F8 fixtures and an optional smoke test of a user-supplied ROM.
#include "../X51/VCS/VCS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static VCS machine;
static uint8_t cartridge[8193];

int main(int count, char **arguments) {
    memset(cartridge, 0xEA, 8192);
    cartridge[0] = 0x11; cartridge[4096] = 0x22;
    cartridge[4092] = 0x34; cartridge[4093] = 0xF2;
    cartridge[8188] = 0x78; cartridge[8189] = 0xF6;
    cartridge[4088] = 0x38; cartridge[8185] = 0x49;
    assert(vcsLoad(&machine, cartridge, 8192));
    assert(machine.programCounter == 0xF678 && machine.cartridgeBank == 1);
    assert(vcsRead(&machine, 0xF000) == 0x22);
    assert(vcsRead(&machine, 0x1FF8) == 0x38 && machine.cartridgeBank == 0);
    assert(vcsRead(&machine, 0x1000) == 0x11);
    assert(vcsRead(&machine, 0xFFF9) == 0x49 && machine.cartridgeBank == 1);
    vcsWrite(&machine, 0xFFF8, 0);
    assert(vcsRead(&machine, 0xF000) == 0x11);
    vcsWrite(&machine, 0x1FF9, 0);
    assert(vcsRead(&machine, 0xF000) == 0x22);
    vcsWrite(&machine, 0x1000, 0);
    assert(vcsRead(&machine, 0x1000) == 0x22);
    vcsWrite(&machine, 0x1FF8, 0);
    vcsReset(&machine);
    assert(machine.programCounter == 0xF678 && machine.cartridgeBank == 1);
    assert(!vcsLoad(&machine, cartridge, 8193) && machine.cartridgeBank == 1);
    assert(vcsLoad(&machine, cartridge, 4096));
    assert(machine.cartridgeBank == 0 && machine.programCounter == 0xF234);
    (void)vcsRead(&machine, 0xFFF9);
    assert(machine.cartridgeBank == 0);
    assert(vcsLoad(&machine, cartridge, 2048));
    (void)vcsRead(&machine, 0xFFF9);
    assert(machine.cartridgeBank == 0);
    puts("VCS: F8 read/write hotspots, mirrors, reset, ROM protection and flat-cartridge regressions passed");
    if (count == 1) return 0;
    assert(count == 2);
    FILE *file = fopen(arguments[1], "rb"); assert(file);
    size_t size = fread(cartridge, 1, sizeof cartridge, file);
    assert(!ferror(file)); fclose(file);
    assert(vcsLoad(&machine, cartridge, size));
    unsigned colors[256] = {0}, banks[2] = {0};
    for (int frame = 0; frame < 1800; frame++) {
        machine.switches = frame >= 120 && frame < 130 ? 254 : 255;
        machine.joystick = frame >= 150 ? (frame % 120 < 60 ? 0xAF : 0x6F) : 255;
        machine.triggers[0] = frame >= 150 && frame % 20 < 10 ? 0 : 128;
        if (!vcsRunFrame(&machine)) {
            fprintf(stderr, "Stopped at $%04X: opcode $%02X, step %d\n", machine.stoppedAt, machine.stoppedOpcode, frame);
            return 1;
        }
        banks[machine.cartridgeBank]++;
        for (size_t pixel = 0; pixel < sizeof machine.picture; pixel++) colors[machine.picture[pixel]]++;
    }
    unsigned distinct = 0;
    for (int color = 0; color < 256; color++) if (colors[color]) distinct++;
    // A bounded step may end before VSYNC; do not equate steps with complete frames.
    assert(machine.frames >= 600 && distinct > 1 && banks[0] && banks[1]);
    printf("VCS: supplied ROM ran 1800 steps, %u VSYNC, %u colors, bank samples %u/%u; reset/joystick/fire exercised\n", machine.frames, distinct, banks[0], banks[1]);
    return 0;
}
