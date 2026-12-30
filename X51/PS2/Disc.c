// A disc as a file: .iso with 2048 bytes a sector, or .bin with 2352 of which those are a part.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Ps2.h"

struct Ps2Disc { FILE *file; uint32_t sectors, size, start; };

int ps2DiscRead(Ps2Disc *disc, uint32_t sector, uint8_t bytes[2048]) {
    return sector < disc->sectors && fseek(disc->file, (long)((uint64_t)sector * disc->size + disc->start), SEEK_SET) == 0 && fread(bytes, 1, 2048, disc->file) == 2048;
}
Ps2Disc *ps2DiscOpen(const char *path, char *problem, size_t room) {
    static const struct { uint32_t size, start; } kinds[] = { { 2048, 0 }, { 2352, 24 }, { 2352, 16 } };
    Ps2Disc *disc = calloc(1, sizeof *disc);
    FILE *file = disc ? fopen(path, "rb") : NULL;
    long size = file && fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t bytes[2048];
    if (disc) disc->file = file;
    for (size_t kind = 0; size > 0 && kind < sizeof kinds / sizeof kinds[0]; kind++) {
        disc->size = kinds[kind].size; disc->start = kinds[kind].start; disc->sectors = (uint32_t)((uint64_t)size / disc->size);
        if (ps2DiscRead(disc, 16, bytes) && !memcmp(bytes, "\1CD001", 6)) return disc;
    }
    snprintf(problem, room, !file ? "It cannot be read." : "It is no disc: there is no list of files in it.");
    ps2DiscClose(disc);
    return NULL;
}
void ps2DiscClose(Ps2Disc *disc) { if (!disc) return; if (disc->file) fclose(disc->file); free(disc); }
uint32_t ps2DiscSectors(const Ps2Disc *disc) { return disc->sectors; }
int ps2DiscIsCd(const Ps2Disc *disc) { return disc->size != 2048 || disc->sectors < 360000; }

static uint32_t wordAt(const uint8_t *bytes) { return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }
int ps2DiscProgram(Ps2Disc *disc, char *name, size_t room) {
    uint8_t bytes[2049];
    if (!ps2DiscRead(disc, 16, bytes)) return 0;
    uint32_t sector = wordAt(bytes + 158), size = wordAt(bytes + 166);
    for (uint32_t number = 0; number * 2048 < size && number < 64; number++) {
        if (!ps2DiscRead(disc, sector + number, bytes)) return 0;
        for (uint32_t at = 0; at + 33 < 2048 && bytes[at] >= 34 && at + bytes[at] <= 2048; at += bytes[at]) {
            if (bytes[at + 32] < 10 || memcmp(bytes + at + 33, "SYSTEM.CNF", 10)) continue;
            if (!ps2DiscRead(disc, wordAt(bytes + at + 2), bytes)) return 0;
            bytes[2048] = 0;
            char *line = strstr((char *)bytes, "BOOT2"), *start = line ? strstr(line, "cdrom0:") : NULL;
            size_t length = start ? strcspn(start, " \t\r\n") : 0;
            if (!length || length >= room) return 0;
            memcpy(name, start, length); name[length] = 0;
            return 1;
        }
    }
    return 0;
}
