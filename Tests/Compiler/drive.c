// Reads the Mac's drive through /dev/drive (Kernel/AppleSilicon/Nvme.c); nothing is written to it.
//   test-drive crc FIRST COUNT     "BLOCK CRC32" for each, one block at a time
//   test-drive whole FIRST COUNT   the same from reads of 4 MB, by two processes at once: a line "same", or which are not
//   test-drive speed MEGABYTES     how long that takes from the first block on
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51System.h"
#include "X51.h"

#define BLOCK 4096u
#define PIECE 1024u
static unsigned char piece[PIECE * BLOCK], single[BLOCK];

static uint32_t crc(const unsigned char *bytes, uint32_t count) {
    uint32_t value = 0xFFFFFFFFu;
    while (count--) { value ^= *bytes++; for (int bit = 0; bit < 8; bit++) value = value >> 1 ^ (value & 1 ? 0xEDB88320u : 0); }
    return ~value;
}
static uint32_t milliseconds(void) { struct X51Clock clock; x51ReadUptime(&clock); return clock.uptimeSeconds * 1000 + clock.uptimeMicroseconds / 1000; }
static int go(int drive, uint32_t block) { char text[16]; int length = snprintf(text, sizeof text, "%u", (unsigned)block); return write(drive, text, (size_t)length) == length; }

static int compare(uint32_t first, uint32_t count) {
    int drive = open("/dev/drive", O_RDWR), other = open("/dev/drive", O_RDWR), wrong = 0;
    if (drive < 0 || other < 0 || !go(drive, first)) { perror("/dev/drive"); return 1; }
    for (uint32_t done = 0; done < count;) {
        long got = read(drive, piece, sizeof piece);
        if (got <= 0) { perror("read"); return 1; }
        for (uint32_t index = 0; index < got / BLOCK && done < count; index++, done++) {
            if (!go(other, first + done) || read(other, single, BLOCK) != BLOCK) { perror("read"); return 1; }
            if (memcmp(single, piece + index * BLOCK, BLOCK) != 0 && wrong++ < 5) printf("DIFF at %u\n", (unsigned)(first + done));
        }
    }
    close(drive); close(other);
    printf("%u blocks from %u: %s\n", (unsigned)count, (unsigned)first, wrong ? "not the same" : "same");
    return wrong != 0;
}

int main(int count, char **arguments) {
    if (count < 3) { fprintf(stderr, "usage: test-drive crc|whole FIRST COUNT, speed MEGABYTES\n"); return 2; }
    uint32_t first = (uint32_t)strtoul(arguments[2], NULL, 10), length = count > 3 ? (uint32_t)strtoul(arguments[3], NULL, 10) : 1;
    if (strcmp(arguments[1], "whole") == 0) {
        int child = fork(), status = 0, result = compare(first, length);
        if (!child) return result;
        waitpid(child, &status, 0);
        return result | (status != 0);
    }
    int drive = open("/dev/drive", O_RDWR);
    if (drive < 0) { perror("/dev/drive"); return 1; }
    if (strcmp(arguments[1], "speed") == 0) {
        uint32_t start = milliseconds(), done = 0;
        while (done < first) { if (read(drive, piece, sizeof piece) != sizeof piece) { perror("read"); return 1; } done += 4; }
        uint32_t taken = milliseconds() - start;
        printf("%u MB in %u ms, %u MB a second\n", (unsigned)done, (unsigned)taken, (unsigned)(taken ? done * 1000 / taken : 0));
        return 0;
    }
    for (uint32_t block = first; block < first + length; block++) {
        if (!go(drive, block) || read(drive, single, BLOCK) != BLOCK) { printf("%u failed\n", (unsigned)block); continue; }
        printf("%u %08x\n", (unsigned)block, (unsigned)crc(single, BLOCK));
    }
    return 0;
}
