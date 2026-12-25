// Several processors: work done at the same time, and all that processes do to one another while
// they run on different ones. Says "all right" at the end.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

static int failures;
static void check(int isRight, const char *what) { if (!isRight) { failures++; printf("WRONG: %s\n", what); } }

static uint32_t work(uint32_t seed, uint32_t rounds) {
    uint32_t value = seed;
    double other = seed;            // the registers for floating point go along, too
    for (uint32_t index = 0; index < rounds; index++) { value = value * 1664525u + 1013904223u; other = other * 0.5 + (double)(value & 1023); }
    return value ^ (uint32_t)other;
}

static uint32_t runAtOnce(int count, uint32_t rounds, const uint32_t *wanted) {
    uint32_t start = x51Milliseconds();
    for (int index = 0; index < count; index++) if (fork() == 0) _exit(work((uint32_t)index, rounds) == wanted[index] ? 0 : 1);
    for (int index = 0; index < count; index++) { int status = -1; wait(&status); check(status == 0, "a child's sum"); }
    return x51Milliseconds() - start;
}

static volatile int signalsSeen;
static void see(int number) { (void)number; signalsSeen++; }

int main(int count, char **arguments) {
    int processors = x51ProcessorCount();
    printf("%d processors\n", processors);

    uint32_t rounds = 20000000, wanted[8], one, all;
    for (int index = 0; index < 8; index++) wanted[index] = work((uint32_t)index, rounds);
    one = runAtOnce(1, rounds, wanted);
    // Each of them says how long it was busy: all were, for about that long; checked for the turn that counts, below.
    uint32_t busyBefore[8], busyAfter[8];
    check(x51ListProcessors(busyBefore, 8) == processors, "how many processors are listed");
    all = runAtOnce(processors, rounds, wanted);
    x51ListProcessors(busyAfter, 8);
    printf("one: %u ms, %d at once: %u ms\n", one, processors, all);
    // The computer all this is emulated on may be busy just then.
    for (int tries = 0; tries < 4 && processors > 1 && all >= one * (uint32_t)processors * 2 / 3; tries++) {
        one = runAtOnce(1, rounds, wanted);
        x51ListProcessors(busyBefore, 8);
        all = runAtOnce(processors, rounds, wanted);
        x51ListProcessors(busyAfter, 8);
        printf("again: %u ms, %u ms, busy:", one, all);
        for (int index = 0; index < processors; index++) printf(" %u", busyAfter[index] - busyBefore[index]);
        printf("\n");
    }
    check(processors == 1 || all < one * (uint32_t)processors * 2 / 3, "no faster than one after another");
    for (int index = 0; index < processors; index++) {
        uint32_t busyMilliseconds = busyAfter[index] - busyBefore[index];
        if (busyMilliseconds < all / 3 || busyMilliseconds > all + 50) { printf("processor %d was busy for %u of %u ms\n", index, busyMilliseconds, all); check(0, "a processor's busy time"); }
    }
    runAtOnce(8, rounds / 4, (const uint32_t[]){ work(0, rounds / 4), work(1, rounds / 4), work(2, rounds / 4), work(3, rounds / 4), work(4, rounds / 4), work(5, rounds / 4), work(6, rounds / 4), work(7, rounds / 4) });

    // A letter around a ring of processes, while others compute.
    int busy[4], ring[6][2], letters = 3000;
    for (int index = 0; index < 4; index++) if ((busy[index] = fork()) == 0) for (;;) work(1, 1000);
    for (int index = 0; index < 6; index++) pipe(ring[index]);
    for (int index = 0; index < 5; index++) if (fork() == 0) {
        char letter;
        for (int turn = 0; turn < letters; turn++) { if (read(ring[index][0], &letter, 1) != 1) _exit(1); letter++; if (write(ring[index + 1][1], &letter, 1) != 1) _exit(1); }
        _exit(0);
    }
    uint32_t start = x51Milliseconds();
    for (int turn = 0; turn < letters; turn++) {
        char letter = (char)turn, back = 0;
        write(ring[0][1], &letter, 1);
        if (read(ring[5][0], &back, 1) != 1 || back != (char)(turn + 5)) { check(0, "a letter came back wrong"); break; }
    }
    printf("ring: %u ms\n", x51Milliseconds() - start);
    for (int index = 0; index < 5; index++) { int status = -1; wait(&status); check(status == 0, "a process of the ring"); }
    // They never call the kernel by themselves: the signal has to fetch them.
    for (int index = 0; index < 4; index++) kill(busy[index], SIGKILL);
    for (int index = 0; index < 4; index++) { int status = 0; wait(&status); check((status & 0x7F) == SIGKILL, "killed while busy"); }

    // Handlers, called on whichever processor it is.
    int pair[2];
    pipe(pair);
    int listener = fork();
    if (listener == 0) {
        signal(SIGTERM, see);
        write(pair[1], "r", 1);
        uint32_t value = 0;
        while (signalsSeen < 200) value += work(signalsSeen, 100);
        _exit(0);
    }
    char ready;
    read(pair[0], &ready, 1);
    int status = -1;
    start = x51Milliseconds();
    while (waitpid(listener, &status, WNOHANG) == 0) kill(listener, SIGTERM);
    check(status == 0, "a handler's count");
    uint32_t took = x51Milliseconds() - start;
    printf("signals: %u ms\n", took);
    check(processors == 1 || took < 1900, "signals wait for the clock");     // which comes every 10 ms

    // Many short lives: memory, translations and tables go from one processor to another.
    start = x51Milliseconds();
    for (int parent = 0; parent < 4; parent++) if (fork() == 0) {
        for (int turn = 0; turn < 60; turn++) {
            int child = fork();
            if (child == 0) {
                char *memory = malloc(300000);
                memset(memory, turn, 300000);
                for (int index = 0; index < 300000; index += 997) if (memory[index] != turn) _exit(1);
                if (turn % 4 == 0) { execvp("sleep", (char *[]){ "sleep", "0", NULL }); _exit(2); }
                _exit(0);
            }
            int result = -1;
            if (child < 0 || waitpid(child, &result, 0) != child || result != 0) _exit(1);
        }
        _exit(0);
    }
    for (int index = 0; index < 4; index++) { status = -1; wait(&status); check(status == 0, "short lives"); }
    printf("short lives: %u ms\n", x51Milliseconds() - start);

    // The same file system, from everywhere.
    for (int index = 0; index < 4; index++) if (fork() == 0) {
        char name[32], text[4000], back[4000];
        snprintf(name, sizeof name, "/Home/part%d", index);
        for (int turn = 0; turn < 10; turn++) {
            memset(text, 'a' + index + turn, sizeof text);
            FILE *file = fopen(name, "w");
            if (!file || fwrite(text, 1, sizeof text, file) != sizeof text || fclose(file) != 0) _exit(1);
            file = fopen(name, "r");
            if (!file || fread(back, 1, sizeof back, file) != sizeof back || memcmp(text, back, sizeof text) != 0) _exit(1);
            fclose(file);
            unlink(name);
        }
        _exit(0);
    }
    for (int index = 0; index < 4; index++) { status = -1; wait(&status); check(status == 0, "files"); }
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;
}
