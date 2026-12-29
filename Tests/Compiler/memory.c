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

// Megabytes. rest: only one program takes some, and while it has that others take all there is of the other kind.
static uint32_t takeAll(int isVideo, uint32_t *rest) {
    int report[2], go[2], programs = 0;
    uint32_t all = 0, count = MOST;
    pipe(report); pipe(go);
    while (count == MOST && programs < (rest ? 1 : 200)) {
        fflush(stdout);
        if (fork() == 0) { close(go[1]); take(programs, isVideo, report[1], go[0]); }
        programs++;
        if (read(report[0], &count, sizeof count) != sizeof count) break;
        all += count;
    }
    if (rest) *rest = takeAll(!isVideo, NULL);
    close(go[1]);
    for (int index = 0; index < programs; index++) { int status = -1; wait(&status); check(status == 0, isVideo ? "video memory" : "memory"); }
    close(go[0]); close(report[0]); close(report[1]);
    return all * (isVideo ? PIECE >> 20 : 8);
}

// One piece, larger than the 16 MB of the kernel's largest block.
static void takeLarge(void) {
    uint32_t share, words = (40u << 20) / 4, *piece = x51CreateShare(words * 4, X51ShareMain, &share);
    check(piece != NULL, "there is no large piece");
    if (!piece) return;
    for (uint32_t index = 0; index < words; index += 1024) { if (piece[index]) { check(0, "a large piece is not empty"); break; } piece[index] = index; }
    for (uint32_t index = 0; index < words; index += 1024) if (piece[index] != index) { check(0, "a large piece keeps nothing"); break; }
    x51UnmapShare(piece);
}

int main(void) {
    struct X51SystemInformation before, after;
    x51Sleep(4000);             // the desktop may still be starting
    x51SystemInformation(&before);
    int isShared = !before.videoBytes;      // pictures and programs have the same
    uint32_t kernels = strncmp(before.machine, "Mach5", 5) ? 512 : 1536;    // megabytes where the kernel's own is: no pictures
    uint32_t room = (uint32_t)(before.freeMemoryBytes >> 20);
    if (isShared) printf("%u MB of memory for all\n", (unsigned)(before.memoryBytes >> 20));
    else printf("%u MB of memory, %u MB of video memory\n", (unsigned)(before.memoryBytes >> 20), (unsigned)(before.videoBytes >> 20));
    if (isShared) for (int turn = 0; turn < 3; turn++) takeLarge();
    for (int turn = 0; turn < 2; turn++) {
        uint32_t video = takeAll(1, NULL), memory = takeAll(0, NULL);
        printf("taken: %u MB of memory, %u MB of video memory\n", memory, video);
        if (isShared) { // pictures are not where the kernel's own is; programs leave room for one
            check(video + kernels + 100 > room, "memory was left by pictures");
            check(memory + 96 + 100 > room, "memory was left");
            uint32_t rest = 0, first = takeAll(turn, &rest);
            printf("%s first: %u MB, then %u MB\n", turn ? "pictures" : "programs", first, rest);
            check(first + rest + (turn ? 96 : kernels) + 100 > room, "memory was left by both");
        } else {
            check(video + 100 > before.freeVideoBytes >> 20, "video memory was left");
            check(memory + 100 > room, "memory was left");
        }
    }
    x51Sleep(200);
    x51SystemInformation(&after);
    check(after.freeVideoBytes == before.freeVideoBytes && after.freeMemoryBytes + (4u << 20) > before.freeMemoryBytes, "not all came back");
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;
}
