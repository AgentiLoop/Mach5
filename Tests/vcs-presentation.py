#!/usr/bin/env python3
"""Test the VCS application's actual presentation functions without its GUI.
Optional argument: a local cartridge; no ROM is included or downloaded.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "X51/Apps/VCS.c").read_text()

def function(name):
    start = source.index("static void " + name + "(")
    return source[start:source.index("\n}", start) + 2]

preamble = r'''
#include "VCS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static VCS machine;
static uint32_t palette[256];
static unsigned dueRemainder;
static uint32_t bigEndian(uint32_t value) { return __builtin_bswap32(value); }
'''
declarations = source[source.index("enum { OriginalFrames"):source.index("static const char *launcherPath")]
declarations = "\n".join(line for line in declarations.splitlines() if "MenuItem" not in line)
tests = r'''
int main(int count, char **arguments) {
    makePalette();
    videoMode = PersistentFrames; clearPresentation();
    for (int frame = 0; frame < 20; frame++) {
        memset(machine.picture, 0, sizeof machine.picture);
        machine.picture[0] = frame % 4 == 0 ? 14 : 0;
        presentPicture();
        assert(presentedPicture[0] == palette[14]);
    }
    memset(machine.picture, 0, sizeof machine.picture);
    presentPicture(); assert(presentedPicture[0] == palette[0]);
    machine.picture[0] = 14; presentPicture();
    clearPresentation(); memset(machine.picture, 0, sizeof machine.picture);
    presentPicture(); assert(presentedPicture[0] == palette[0]);
    videoMode = OriginalFrames;
    for (int frame = 0; frame < 16; frame++) {
        machine.picture[0] = frame % 2 ? 0 : 14;
        presentPicture(); assert(presentedPicture[0] == palette[machine.picture[0]]);
    }
    videoMode = BlendedFrames; clearPresentation();
    uint32_t previous = 0xFF000000;
    for (int color = 0; color < 256; color++) {
        machine.picture[0] = color;
        uint32_t current = bigEndian(palette[color]);
        uint32_t expected = ((current & 0x00FEFEFE) >> 1) + ((previous & 0x00FEFEFE) >> 1)
            + (current & previous & 0x00010101);
        presentPicture();
        assert(presentedPicture[0] == bigEndian(0xFF000000 | expected));
        previous = current;
    }
    puts("PASS: four-frame hold, expiration, history reset, original pixels, existing two-frame blend");
    if (count == 1) return 0;
    assert(count == 2);
    uint8_t rom[8193]; FILE *file = fopen(arguments[1], "rb"); assert(file);
    size_t size = fread(rom, 1, sizeof rom, file); assert(!ferror(file)); fclose(file);
    assert(vcsLoad(&machine, rom, size));
    videoMode = PersistentFrames; clearPresentation();
    static VCS before;
    static uint8_t raw[VCSWidth * VCSHeight];
    static uint32_t shown[VCSWidth * VCSHeight];
    unsigned completed = 0;
    unsigned long rawChanges = 0, shownChanges = 0, retained = 0;
    for (int step = 0; step < 1200; step++) {
        machine.switches = step >= 120 && step < 130 ? 254 : 255;
        machine.joystick = step >= 150 ? 0x7F : 255;
        unsigned frame = machine.frames;
        assert(vcsRunFrame(&machine)); machine.soundCount = 0;
        if (frame == machine.frames) continue;
        memcpy(&before, &machine, sizeof machine);
        presentPicture(); assert(memcmp(&before, &machine, sizeof machine) == 0);
        if (completed++ > 10) for (size_t pixel = 0; pixel < sizeof raw; pixel++) {
            rawChanges += raw[pixel] != machine.picture[pixel];
            shownChanges += shown[pixel] != presentedPicture[pixel];
            retained += presentedPicture[pixel] != palette[machine.picture[pixel]];
        }
        memcpy(raw, machine.picture, sizeof raw); memcpy(shown, presentedPicture, sizeof shown);
    }
    assert(completed >= 500 && retained > 0);
    printf("PASS: local ROM %u completed frames; raw pixel changes %lu, filtered changes %lu, retained samples %lu; machine state unchanged by filter\n", completed, rawChanges, shownChanges, retained);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="vcs-presentation-") as directory:
    test = Path(directory) / "test.c"
    executable = Path(directory) / "test"
    test.write_text(preamble + declarations + "\n" + function("makePalette") + "\n"
                    + function("clearPresentation") + "\n" + function("presentPicture") + tests)
    subprocess.run(["clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-I" + str(root / "X51/VCS"),
                    str(test), str(root / "X51/VCS/VCS.c"), "-o", str(executable)], check=True)
    subprocess.run([str(executable), *sys.argv[1:]], check=True)
