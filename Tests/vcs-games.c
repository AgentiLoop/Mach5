// Original cartridge checks; no third-party game code or assets.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../X51/VCS/VCS.h"

static VCS machine;

static void frames(unsigned count) {
    while (count--) {
        if (!vcsRunFrame(&machine)) {
            fprintf(stderr, "Unsupported opcode %02x at %04x\n", machine.stoppedOpcode, machine.stoppedAt);
            abort();
        }
    }
}

static void reset(const unsigned char *rom) {
    assert(vcsLoad(&machine, rom, 4096));
    frames(3);
}

int main(int count, char **arguments) {
    assert(count == 3);
    for (int game = 1; game <= 2; game++) {
        unsigned char rom[4096];
        FILE *file = fopen(arguments[game], "rb");
        assert(file && fread(rom, 1, sizeof rom, file) == sizeof rom);
        fclose(file);
        reset(rom);
        assert(machine.ram[0] == 1);
        machine.joystick = 0xBF; // Left.
        frames(2);
        assert(machine.ram[0] == 0);
        frames(4); // Holding does not repeat.
        assert(machine.ram[0] == 0);
        machine.joystick = 0xFF;
        frames(2);
        machine.joystick = 0x7F; // Right.
        frames(2);
        assert(machine.ram[0] == 1);
        machine.joystick = 0xFF;
        frames(2);
        machine.joystick = 0x7F;
        frames(2);
        assert(machine.ram[0] == 2);
        reset(rom);
        // Force the first item to resolve on the following update.
        machine.ram[0] = 0;
        machine.ram[1] = 0;
        machine.ram[2] = 159;
        machine.ram[3] = 3;
        frames(2);
        assert(machine.ram[4] == (game == 1));
        assert(machine.ram[5] == (game == 2));
        assert(machine.ram[1] == 1);
        reset(rom);
        machine.ram[0] = 2;
        machine.ram[1] = 0;
        machine.ram[2] = 159;
        machine.ram[3] = 3;
        frames(2);
        assert(machine.ram[4] == (game == 2));
        assert(machine.ram[5] == (game == 1));
        machine.triggers[0] = 0;
        frames(2);
        machine.triggers[0] = 0x80;
        frames(3);
        assert(machine.ram[4] == 0 && machine.ram[5] == 0 && machine.ram[0] == 1);
        frames(1600);
        assert(machine.frames >= 1600);
        unsigned varied = 0;
        for (unsigned pixel = 1; pixel < sizeof machine.picture; pixel++)
            varied += machine.picture[pixel] != machine.picture[0];
        assert(varied > 0);
        printf("%s: controls, game rules, restart, %u VSYNC, %u varied pixels passed\n",
               arguments[game], machine.frames, varied);
    }
    return 0;
}
