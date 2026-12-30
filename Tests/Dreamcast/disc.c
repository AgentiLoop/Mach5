// Discs as files, a program that starts from one, and what it asks the ROM for: disc FOLDER, with what Tests/dreamcast.sh puts there.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Rom.h"
#include "Program.h"

static int bad;
static char problem[200];
static void isSo(const char *name, uint64_t got, uint64_t wanted) { if (got != wanted) { bad++; printf("DIFF %s is %llx, not %llx\n", name, (unsigned long long)got, (unsigned long long)wanted); } }
static uint32_t word(const Dreamcast *machine, uint32_t place) { uint32_t value; memcpy(&value, machine->ram + (place & 0xFFFFFF), 4); return value; }
static void setWord(Dreamcast *machine, uint32_t place, uint32_t value) { memcpy(machine->ram + (place & 0xFFFFFF), &value, 4); }
static uint8_t wanted(uint32_t index) { return (uint8_t)(index * 7 + (index >> 8) * 13); }      // of BIG.DAT
static uint32_t call(Dreamcast *machine, uint32_t which, uint32_t r4, uint32_t r5, uint32_t r6, uint32_t r7) { uint32_t *r = machine->cpu.r; r[4] = r4; r[5] = r5; r[6] = r6; r[7] = r7; romCall(machine, which); return r[0]; }
static void put(const char *path, const char *text) { FILE *file = fopen(path, "wb"); fwrite(text, 1, strlen(text), file); fclose(file); }

int main(int count, char **arguments) {
    static const char *const names[] = { "short.gdi", "long.gdi", "long.cue" };
    char path[600];
    uint8_t bytes[DISC_SECTOR];
    uint32_t sector = 0, size = 0;
    Dreamcast *machine = dcOpen();
    if (!machine || count < 2) return 1;
    for (int kind = 0; kind < 3; kind++) {
        snprintf(path, sizeof path, "%s/%s", arguments[1], names[kind]);
        Disc *disc = discOpen(path, problem, sizeof problem);
        if (!disc) { bad++; printf("DIFF %s: %s\n", names[kind], problem); continue; }
        isSo("tracks", (uint64_t)disc->trackCount, 3); isSo("a GD-ROM", (uint64_t)disc->isDense, 1); isSo("where the third begins", disc->tracks[2].start, DISC_DENSE);
        isSo("a file that is there", (uint64_t)discFind(disc, "big.dat", &sector, &size), 1); isSo("its size", size, 70000);
        for (uint32_t at = 0; at < size; at += DISC_SECTOR) { isSo("a sector", (uint64_t)discRead(disc, sector + at / DISC_SECTOR, bytes), 1); for (uint32_t index = 0; index < DISC_SECTOR && at + index < size; index++) if (bytes[index] != wanted(at + index)) { isSo("a byte of it", bytes[index], wanted(at + index)); break; } }
        isSo("a file in the second sector of the folder", (uint64_t)discFind(disc, "FILE79.TXT", &sector, &size), 1); isSo("and what is in it", (uint64_t)discRead(disc, sector, bytes) << 8 | bytes[4], 1 << 8 | '7');
        isSo("one that is not", (uint64_t)discFind(disc, "NONE.DAT", &sector, &size), 0); isSo("music is no data", (uint64_t)discRead(disc, disc->tracks[1].start, bytes), 0); isSo("between the tracks", (uint64_t)discRead(disc, 20000, bytes), 0);
        machine->disc = disc;
        if (!dcBoot(machine, problem, sizeof problem)) { bad++; printf("DIFF it does not start: %s\n", problem); }
        for (int field = 0; field < 20; field++) dcRunField(machine);
        isSo("it runs", machine->cpu.stopped == NULL, 1); isSo("the command is done", word(machine, 0x10000 + program_result), 2); isSo("who waits for the DMA was called", word(machine, 0x10004 + program_result), 77); isSo("and came back", word(machine, 0x10008 + program_result), 1);
        isSo("4096 bytes, it says", word(machine, 0x10008 + program_state), 4096); isSo("the interrupt is taken back", machine->happened >> DcDiscDma & 1, 0);
        isSo("the boot sector", word(machine, 0x8000), 0x41474553);
        // By its number it is a disc whose scene can be made wide: 320 becomes 240 and comes back, and anything else that is there stays.
        const float usual = 320, squeezed = 240, other = 321;
        isSo("where its 320 is", machine->wideAt, 0x2B08B0);
        memcpy(machine->ram + 0x2B08B0, &usual, 4);
        dcRunField(machine); isSo("not wide", memcmp(machine->ram + 0x2B08B0, &usual, 4) == 0, 1);
        machine->isWide = 1; dcRunField(machine); isSo("wide", memcmp(machine->ram + 0x2B08B0, &squeezed, 4) == 0, 1);
        machine->isWide = 0; dcRunField(machine); isSo("not wide again", memcmp(machine->ram + 0x2B08B0, &usual, 4) == 0, 1);
        memcpy(machine->ram + 0x2B08B0, &other, 4); machine->isWide = 1; dcRunField(machine); isSo("something else", memcmp(machine->ram + 0x2B08B0, &other, 4) == 0, 1);
        machine->isWide = 0;
        // What is on it.
        call(machine, 3, 0, 0, 0, 3);
        setWord(machine, 0x200000, 1); setWord(machine, 0x200004, 0x0C200100);
        isSo("a list of tracks", call(machine, 3, 19, 0x0C200000, 0, 0) != 0, 1);
        isSo("the third one", word(machine, 0x200108), 0x41000000 | DISC_DENSE); isSo("the first is of the other part", word(machine, 0x200100), 0xFFFFFFFF); isSo("the first of these", word(machine, 0x200100 + 396), 0x41030000); isSo("the end", word(machine, 0x200100 + 404), 0x41000000 | disc->end);
        call(machine, 3, 0x0C200000, 0, 0, 4); isSo("what kind of disc", word(machine, 0x200004), 0x80);
        // In parts, as films are read.
        uint32_t big = 0;
        discFind(disc, "BIG.DAT", &big, &size);
        call(machine, 3, 0, 0, 0, 3);
        setWord(machine, 0x200000, big); setWord(machine, 0x200004, 3);
        uint32_t number = call(machine, 3, 28, 0x0C200000, 0, 0);
        for (uint32_t part = 0; part < 6; part++) { setWord(machine, 0x200010, 0x0C300000 + part * 1024); setWord(machine, 0x200014, 1024); isSo("a part", call(machine, 3, number, 0x0C200010, 0, 6), 0); }
        for (uint32_t index = 0; index < 6144; index++) if (machine->ram[0x300000 + index] != wanted(index)) { isSo("a byte of the parts", index, ~0u); break; }
        machine->cpu.steps += 10000000; isSo("then it is finished", call(machine, 3, number, 0x0C200020, 0, 1), 2);
        // Nothing beyond the disc, and nothing beyond the memory.
        setWord(machine, 0x200000, 600000); setWord(machine, 0x200004, 1); setWord(machine, 0x200008, 0x0C300000);
        number = call(machine, 3, 17, 0x0C200000, 0, 0); machine->cpu.steps += 10000000; isSo("beyond its end", call(machine, 3, number, 0x0C200020, 0, 1), 0xFFFFFFFF);
        setWord(machine, 0x200000, big); setWord(machine, 0x200004, 30); setWord(machine, 0x200008, 0x0CFFFC00);
        isSo("beyond the memory", call(machine, 3, 17, 0x0C200000, 0, 0) != 0, 1);
        discClose(disc); machine->disc = NULL;
    }
    // The settings.
    isSo("part 2 of the flash", call(machine, 2, 2, 0x0C200000, 0, 0), 0); isSo("where it is", word(machine, 0x200000), 0x1C000); isSo("how large", word(machine, 0x200004), 0x4000);
    isSo("a read", call(machine, 2, 0x1A000, 0x0C200000, 5, 1), 5); isSo("of America", word(machine, 0x200000), 0x31313030); isSo("beyond its end", call(machine, 2, 0x1FFFF, 0x0C200000, 5, 1), 0xFFFFFFFF); isSo("no part 5", call(machine, 2, 5, 0x0C200000, 0, 0), 0xFFFFFFFF);
    // Lists of tracks that are wrong.
    static const char *const wrong[] = { "", "3\n", "0\n", "200\n", "1\n1 0 4 2048 none.bin 0\n", "1\n1 0 4 99 short-1.bin 0\n", "1\n1 0 4\n", "2\n1 0 4 2048 short-1.bin 0\n", "1\n1 0 4 2048 short-1.bin -5\n", "\1\2\3" };
    snprintf(path, sizeof path, "%s/wrong.gdi", arguments[1]);
    for (size_t index = 0; index < sizeof wrong / sizeof wrong[0]; index++) { put(path, wrong[index]); problem[0] = 0; Disc *disc = discOpen(path, problem, sizeof problem); if (disc || !problem[0]) { bad++; printf("DIFF wrong list %d is taken, or nothing is said\n", (int)index); } discClose(disc); }
    static const char *const cues[] = { "", "TRACK 01 AUDIO\n", "FILE \"none.bin\" BINARY\n TRACK 01 AUDIO\n", "FILE \"long-1.bin\" BINARY\n TRACK 01 MODE1/99\n", "FILE \"long-1.bin\" BINARY\n TRACK 01 MODE1/2352\n INDEX 01 99:00:00\n" };
    snprintf(path, sizeof path, "%s/wrong.cue", arguments[1]);
    for (size_t index = 0; index < sizeof cues / sizeof cues[0]; index++) { put(path, cues[index]); problem[0] = 0; Disc *disc = discOpen(path, problem, sizeof problem); if (disc || !problem[0]) { bad++; printf("DIFF wrong cue %d is taken, or nothing is said\n", (int)index); } discClose(disc); }
    snprintf(path, sizeof path, "%s/music.gdi", arguments[1]); put(path, "1\n1 0 0 2352 short-2.raw 0\n");
    machine->disc = discOpen(path, problem, sizeof problem); isSo("a disc of music", machine->disc && !dcBoot(machine, problem, sizeof problem), 1); discClose(machine->disc);
    machine->disc = NULL; isSo("no disc", (uint64_t)dcBoot(machine, problem, sizeof problem), 0);
    dcClose(machine);
    printf("disc done, %d not right\n", bad);
    return bad != 0;
}
