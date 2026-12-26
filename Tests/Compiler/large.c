// Large things in a program whose heap is full of gaps: there is room for them as long as the computer has memory, all of it
// comes back, and another program made by fork has its own. Says "all right" at the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

#define GAP (9u << 20)
#define GAPS 50
#define LARGE (44u << 20)
#define MOST 6
static int failures;
static void check(int isRight, const char *what) { if (!isRight) { failures++; printf("WRONG: %s\n", what); } }
static void fill(uint32_t *words, size_t bytes, uint32_t with) { for (size_t index = 0; index < bytes / 4; index += 1024) words[index] = with + (uint32_t)index; words[bytes / 4 - 1] = with; }
static int has(const uint32_t *words, size_t bytes, uint32_t with) {
    for (size_t index = 0; index < bytes / 4; index += 1024) if (words[index] != with + (uint32_t)index) return 0;
    return words[bytes / 4 - 1] == with;
}
static uint64_t freeBytes(void) { struct X51SystemInformation system; x51SystemInformation(&system); return system.freeMemoryBytes; }

int main(void) {
    static void *gaps[GAPS], *kept[GAPS];
    uint32_t *large[MOST];
    x51Sleep(4000);             // the desktop may still be starting
    for (int index = 0; index < GAPS; index++) { gaps[index] = malloc(GAP); kept[index] = malloc(4096); check(gaps[index] && kept[index], "the heap"); memset(kept[index], index, 4096); }
    for (int index = 0; index < GAPS; index++) free(gaps[index]);
    uint64_t before = freeBytes();
    for (int turn = 0; turn < 20; turn++) {
        for (int index = 0; index < MOST; index++) {
            large[index] = malloc(LARGE);
            if (!large[index]) { printf("WRONG: no room for number %d\n", index); return 1; }
            fill(large[index], LARGE, (uint32_t)(turn * MOST + index) << 24);
        }
        for (int index = 0; index < MOST; index++) check(has(large[index], LARGE, (uint32_t)(turn * MOST + index) << 24), "what was written");
        // One that grows takes along what is in it.
        large[0] = realloc(large[0], LARGE + LARGE / 2);
        check(large[0] && has(large[0], LARGE, (uint32_t)(turn * MOST) << 24), "a larger one");
        if (turn == 0) {
            int child = fork(), status = -1;
            if (child == 0) { int isRight = has(large[1], LARGE, 1u << 24); fill(large[1], LARGE, 7); free(large[2]); _exit(!isRight || !has(large[1], LARGE, 7)); }
            waitpid(child, &status, 0);
            check(status == 0 && has(large[1], LARGE, 1u << 24) && has(large[2], LARGE, 2u << 24), "another program's");
        }
        for (int index = 0; index < MOST; index++) free(large[index]);
    }
    for (int index = 0; index < GAPS; index++) check(((char *)kept[index])[4095] == index, "the heap's own");
    x51ForgetFreeMemory();
    check(freeBytes() + (4u << 20) > before, "not all came back");
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;
}
