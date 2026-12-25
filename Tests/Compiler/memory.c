// All the memory there is, for programs and for pictures: every piece keeps what was written into it, and all come back.
// Says "all right" at the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

#define PIECE (32u << 20)
#define MOST 24                 // pieces in one program
static int failures;
static void check(int isRight, const char *what) { if (!isRight) { failures++; printf("WRONG: %s\n", what); } }

// A program that takes pieces until there are none, or it has enough, says how many, and looks at them again when asked.
static void take(int number, int isVideo, int report, int go) {
    uint32_t *pieces[MOST], share, count = 0;
    while (count < MOST && (pieces[count] = isVideo ? x51CreateShare(PIECE, X51ShareVideo, &share) : x51CreateShare(8u << 20, X51ShareMain, &share))) {
        uint32_t words = (isVideo ? PIECE : 8u << 20) / 4;
        for (uint32_t index = 0; index < words; index += 1024) { if (pieces[count][index]) _exit(2); pieces[count][index] = (uint32_t)number << 24 | count << 16 | index >> 10; }
        count++;
    }
    write(report, &count, sizeof count);
    char byte;
    read(go, &byte, 1);
    for (uint32_t piece = 0; piece < count; piece++) for (uint32_t index = 0; index < (isVideo ? PIECE : 8u << 20) / 4; index += 1024)
        if (pieces[piece][index] != ((uint32_t)number << 24 | piece << 16 | index >> 10)) _exit(3);
    _exit(0);
}

static uint32_t takeAll(int isVideo) { // megabytes
    int report[2], go[2], programs = 0;
    uint32_t all = 0, count = MOST;
    pipe(report); pipe(go);
    while (count == MOST && programs < 200) {
        fflush(stdout);
        if (fork() == 0) { close(go[1]); take(programs, isVideo, report[1], go[0]); }
        programs++;
        if (read(report[0], &count, sizeof count) != sizeof count) break;
        all += count;
    }
    close(go[1]);
    for (int index = 0; index < programs; index++) { int status = -1; wait(&status); check(status == 0, isVideo ? "video memory" : "memory"); }
    close(go[0]); close(report[0]); close(report[1]);
    return all * (isVideo ? PIECE >> 20 : 8);
}

int main(void) {
    struct X51SystemInformation before, after;
    x51Sleep(4000);             // the desktop may still be starting
    x51SystemInformation(&before);
    printf("%u MB of memory, %u MB of video memory\n", (unsigned)(before.memoryBytes >> 20), (unsigned)(before.videoBytes >> 20));
    for (int turn = 0; turn < 2; turn++) {
        uint32_t video = takeAll(1), memory = takeAll(0);
        printf("taken: %u MB of memory, %u MB of video memory\n", memory, video);
        check(video + 100 > before.freeVideoBytes >> 20, "video memory was left");
        check(memory + 100 > before.freeMemoryBytes >> 20, "memory was left");
    }
    x51Sleep(200);
    x51SystemInformation(&after);
    check(after.freeVideoBytes == before.freeVideoBytes && after.freeMemoryBytes + (4u << 20) > before.freeMemoryBytes, "not all came back");
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;
}
