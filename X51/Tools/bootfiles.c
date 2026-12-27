// The files a Raspberry Pi's firmware starts from, in the first sectors of its partition as `update read` gives them: FAT32, one sector to
// a cluster, all in the first folder's first sector, as CardImage.swift makes it. For ./update.sh, on the Mac.
//   bootfiles PART get NAME                 the file
//   bootfiles PART put NAME FILE            puts it there, in place of one of that name
//   bootfiles PART swap NAME OLD NEW        in the file, in place: a text that is there once, for one as long. Has to be all in one sector
//   bootfiles PART changes OLDPART          the sectors that differ, for `update write`; files before what points to them
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR 512u
static uint8_t *part;
static uint32_t sectorCount, reserved, tableSectors, dataStart, clusterCount;

static _Noreturn void fail(const char *text, const char *more) { fprintf(stderr, "bootfiles: %s%s\n", text, more); exit(1); }
static uint32_t half(const uint8_t *at) { return at[0] | (uint32_t)at[1] << 8; }
static uint32_t word(const uint8_t *at) { return half(at) | half(at + 2) << 16; }
static void putHalf(uint8_t *at, uint32_t value) { at[0] = (uint8_t)value; at[1] = (uint8_t)(value >> 8); }
static void putWord(uint8_t *at, uint32_t value) { putHalf(at, value); putHalf(at + 2, value >> 16); }

static uint8_t *readFile(const char *path, uint32_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) fail("cannot read ", path);
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    uint8_t *memory = malloc((size_t)size + 1);
    if (size < 0 || !memory || fread(memory, 1, (size_t)size, file) != (size_t)size) fail("cannot read ", path);
    fclose(file);
    *length = (uint32_t)size;
    return memory;
}

static uint32_t next(uint32_t cluster) { return word(part + reserved * SECTOR + cluster * 4) & 0x0FFFFFFF; }
static void setNext(uint32_t cluster, uint32_t value) { for (uint32_t table = 0; table < 2; table++) putWord(part + (reserved + table * tableSectors) * SECTOR + cluster * 4, value); }
static uint8_t *contents(uint32_t cluster) {
    if (cluster < 2 || cluster >= clusterCount) fail("a file is not where it can be reached", "");
    return part + (dataStart + cluster - 2) * SECTOR;
}

static void openPart(void) {
    if (sectorCount < 64 || half(part + 11) != SECTOR || part[13] != 1 || part[16] != 2 || half(part + 510) != 0xAA55 || word(part + 44) != 2) fail("this is not a partition ./card.sh made", "");
    reserved = half(part + 14); tableSectors = word(part + 36);
    if (tableSectors > sectorCount || reserved + 2 * tableSectors + 2 > sectorCount) fail("too few sectors", "");
    dataStart = reserved + 2 * tableSectors;
    clusterCount = sectorCount - dataStart + 2;                 // that are in what was read
    if (clusterCount > tableSectors * 128) clusterCount = tableSectors * 128;
    if (next(2) < 0x0FFFFFF8) fail("the first folder is longer than it should be", "");
}

static void shortName(const char *name, uint8_t made[11]) {
    const char *dot = strrchr(name, '.');
    size_t length = dot ? (size_t)(dot - name) : strlen(name);
    if (!length || length > 8 || (dot && strlen(dot + 1) > 3)) fail("not a short name: ", name);
    memset(made, ' ', 11);
    for (size_t at = 0; at < length; at++) made[at] = (uint8_t)toupper((unsigned char)name[at]);
    for (size_t at = 0; dot && dot[1 + at]; at++) made[8 + at] = (uint8_t)toupper((unsigned char)dot[1 + at]);
}
static uint8_t *findEntry(const char *name) {
    uint8_t made[11], *folder = contents(2);
    shortName(name, made);
    for (uint32_t at = 0; at < SECTOR && folder[at]; at += 32) if (folder[at] != 0xE5 && folder[at + 11] != 0x0F && !(folder[at + 11] & 0x18) && memcmp(folder + at, made, 11) == 0) return folder + at;
    return NULL;
}
static uint32_t firstCluster(const uint8_t *entry) { return half(entry + 26) | half(entry + 20) << 16; }

static uint8_t *getFile(const char *name, uint32_t *length) {
    uint8_t *entry = findEntry(name);
    if (!entry) fail("there is no ", name);
    *length = word(entry + 28);
    uint8_t *memory = malloc(*length + SECTOR);
    if (!memory || *length > sectorCount * SECTOR) fail("cannot read ", name);
    uint32_t cluster = firstCluster(entry);
    for (uint32_t at = 0; at < *length; at += SECTOR, cluster = next(cluster)) memcpy(memory + at, contents(cluster), SECTOR);
    memory[*length] = 0;
    return memory;
}

static void putFile(const char *name, const char *path) {
    uint32_t length, first = 0, last = 0;
    uint8_t *bytes = readFile(path, &length), *entry = findEntry(name), *folder = contents(2), old[32] = { 0 };
    if (entry) for (uint32_t cluster = firstCluster(entry), steps = 0; cluster >= 2 && cluster < clusterCount && steps < clusterCount; steps++) { uint32_t after = next(cluster); setNext(cluster, 0); cluster = after; }
    if (entry) memcpy(old, entry, 32);
    for (uint32_t at = 0; !entry && at < SECTOR - 32; at += 32) if (!folder[at] || folder[at] == 0xE5) entry = folder + at;
    if (!entry) fail("the first folder is full", "");
    uint32_t cluster = 3;
    for (uint32_t at = 0; at < length; at += SECTOR) {
        while (cluster < clusterCount && next(cluster)) cluster++;
        if (cluster == clusterCount) fail("there is no room for ", name);
        uint32_t count = length - at < SECTOR ? length - at : SECTOR;
        memset(contents(cluster), 0, SECTOR);
        memcpy(contents(cluster), bytes + at, count);
        if (last) setNext(last, cluster); else first = cluster;
        setNext(cluster, 0x0FFFFFFF);
        last = cluster;
    }
    memset(entry, 0, 32);
    shortName(name, entry);
    entry[11] = 0x20;
    entry[12] = 0x18;                                           // the name is shown in small letters
    putHalf(entry + 16, 0x21); putHalf(entry + 18, 0x21); putHalf(entry + 24, 0x21);        // 1980
    putHalf(entry + 26, first); putHalf(entry + 20, first >> 16);
    putWord(entry + 28, length);
    if (word(part + half(part + 48) * SECTOR) == 0x41615252) putWord(part + half(part + 48) * SECTOR + 488, 0xFFFFFFFF);     // how many are free: not known
    free(bytes);
}

static void swapText(const char *name, const char *old, const char *new) {
    uint32_t length, found = 0, count = 0, size = (uint32_t)strlen(old);
    uint8_t *bytes = getFile(name, &length);
    if (!size || size != strlen(new)) fail("the texts have to be as long as each other", "");
    for (uint32_t at = 0; at + size <= length; at++) if (memcmp(bytes + at, old, size) == 0) { found = at; count++; }
    if (count != 1 || found / SECTOR != (found + size - 1) / SECTOR) fail("that is not there once, in one sector: ", old);
    uint32_t cluster = firstCluster(findEntry(name));
    for (uint32_t at = 0; at < found / SECTOR; at++) cluster = next(cluster);
    memcpy(contents(cluster) + found % SECTOR, new, size);
    free(bytes);
}

static void tellChanges(const char *path) {
    uint32_t length, count = 0, sum = 0;
    uint8_t *before = readFile(path, &length), head[12] = "X51U", *records = malloc((size_t)sectorCount * (SECTOR + 4));
    if (length != sectorCount * SECTOR || !records) fail("not as long: ", path);
    for (uint32_t sector = sectorCount; sector-- > 0;) {
        if (memcmp(before + sector * SECTOR, part + sector * SECTOR, SECTOR) == 0) continue;
        uint8_t *record = records + (size_t)count++ * (SECTOR + 4);
        putWord(record, sector);
        memcpy(record + 4, part + sector * SECTOR, SECTOR);
    }
    for (size_t at = 0; at < (size_t)count * (SECTOR + 4); at++) sum = sum * 31 + records[at];
    putWord(head + 4, count); putWord(head + 8, sum);
    fwrite(head, 1, sizeof head, stdout);
    fwrite(records, SECTOR + 4, count, stdout);
    free(before); free(records);
}

int main(int count, char **arguments) {
    if (count < 4) fail("what to do? See the top of X51/Tools/bootfiles.c", "");
    uint32_t length;
    const char *what = arguments[2];
    part = readFile(arguments[1], &length);
    sectorCount = length / SECTOR;
    openPart();
    if (strcmp(what, "get") == 0) { uint8_t *bytes = getFile(arguments[3], &length); fwrite(bytes, 1, length, stdout); free(bytes); }
    else if (strcmp(what, "changes") == 0) tellChanges(arguments[3]);
    else {
        if (strcmp(what, "put") == 0 && count == 5) putFile(arguments[3], arguments[4]);
        else if (strcmp(what, "swap") == 0 && count == 6) swapText(arguments[3], arguments[4], arguments[5]);
        else fail("what is ", what);
        FILE *file = fopen(arguments[1], "wb");
        if (!file || fwrite(part, 1, length, file) != length || fclose(file) != 0) fail("cannot write ", arguments[1]);
    }
    free(part);
    return 0;
}
