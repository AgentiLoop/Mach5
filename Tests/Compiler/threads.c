// Threads: what they have together, how they wait for each other, and what the kernel does when
// one of them takes away what another is using. Says "all right" at the end.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"

#define MOST 8
static int failures;
static void check(int isRight, const char *what) { if (!isRight) { failures++; printf("WRONG: %s\n", what); } }

static uint32_t work(uint32_t seed, uint32_t rounds) {
    uint32_t value = seed;
    double other = seed;
    for (uint32_t index = 0; index < rounds; index++) { value = value * 1664525u + 1013904223u; other = other * 0.5 + (double)(value & 1023); }
    return value ^ (uint32_t)other;
}
static uint32_t rounds;
static void *doWork(void *seed) { return (void *)(uintptr_t)work((uint32_t)(uintptr_t)seed, rounds); }

static uint32_t runAtOnce(int count, const uint32_t *wanted) {
    pthread_t threads[MOST];
    uint32_t start = x51Milliseconds();
    for (int index = 0; index < count; index++) check(pthread_create(&threads[index], NULL, doWork, (void *)(uintptr_t)index) == 0, "create");
    for (int index = 0; index < count; index++) { void *result = NULL; pthread_join(threads[index], &result); check((uint32_t)(uintptr_t)result == wanted[index], "a thread's sum"); }
    return x51Milliseconds() - start;
}

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER, again = PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static int counter, turn, turns, ended;

static void *count(void *unused) {
    (void)unused;
    for (int index = 0; index < 20000; index++) { pthread_mutex_lock(&mutex); counter++; pthread_mutex_unlock(&mutex); }
    for (int index = 0; index < 2000; index++) { pthread_mutex_lock(&again); pthread_mutex_lock(&again); turns++; pthread_mutex_unlock(&again); pthread_mutex_unlock(&again); }
    return NULL;
}
static void *takeTurns(void *number) { // each wakes all, and only the next goes on
    for (int index = 0; index < 500; index++) {
        pthread_mutex_lock(&mutex);
        while (turn % 4 != (int)(intptr_t)number) pthread_cond_wait(&condition, &mutex);
        turn++;
        pthread_cond_broadcast(&condition);
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

static void *allocate(void *number) { // and errno
    int own = (int)(intptr_t)number, isRight = 1;
    char *pieces[16] = { NULL };
    for (int index = 0; index < 4000; index++) {
        int which = (index * 7 + own) % 16, size = 20 + (index * 37 + own * 11) % 3000;
        if (pieces[which]) { for (int byte = 0; byte < 20; byte++) isRight &= pieces[which][byte] == own + which; free(pieces[which]); }
        pieces[which] = malloc((size_t)size);
        memset(pieces[which], own + which, (size_t)size);
        errno = own * 1000 + index;
        if (index % 64 == 0) close(100 + own);          // which fails
        else isRight &= errno == own * 1000 + index;
    }
    for (int which = 0; which < 16; which++) free(pieces[which]);
    return (void *)(intptr_t)isRight;
}

static FILE *together;
static void *writeLines(void *number) { for (int index = 0; index < 500; index++) fprintf(together, "thread %d line %d end\n", (int)(intptr_t)number, index); return NULL; }

static int pair[2];
static volatile int isReading;
// Until the thread is about to read, however long the Mac keeps it waiting, and then some for the read itself.
static void waitForReader(void) { while (!isReading) x51Sleep(1); x51Sleep(10); isReading = 0; }
static void *readOne(void *result) { char byte = 0; isReading = 1; *(int *)result = (int)read(pair[0], &byte, 1); return (void *)(intptr_t)byte; }
static void *readInto(void *place) { isReading = 1; return (void *)(intptr_t)read(pair[0], place, 60000); }
static volatile uint32_t spun;
static void *spin(void *unused) { (void)unused; for (;;) spun = work(1, 1000); }
static void *sleepLong(void *unused) { (void)unused; x51Sleep(1000000); return NULL; }
static void *readForever(void *unused) { char byte; (void)unused; read(pair[0], &byte, 1); return NULL; }
static void *leave(void *unused) { (void)unused; exit(7); }
static void *become(void *unused) { (void)unused; execvp("sh", (char *[]){ "sh", "-c", "exit 9", NULL }); return NULL; }
static void *crash(void *unused) { *(volatile int *)unused = 1; return NULL; }
static void *forkHere(void *unused) { // the child has only this thread, and all of the library works in it
    (void)unused;
    int child = fork(), status = -1;
    if (child == 0) { char *text = malloc(1000); snprintf(text, 1000, "x"); pthread_t thread; pthread_create(&thread, NULL, doWork, (void *)1); pthread_join(thread, NULL); _exit(*text == 'x' ? 5 : 6); }
    waitpid(child, &status, 0);
    return (void *)(intptr_t)(WEXITSTATUS(status));
}
static void *endSoon(void *unused) { (void)unused; pthread_mutex_lock(&mutex); ended++; pthread_mutex_unlock(&mutex); return NULL; }

static pthread_t firstThread;
static volatile int signalsSeen, wrongThread;
static void see(int number) { (void)number; signalsSeen++; if (!pthread_equal(pthread_self(), firstThread)) wrongThread = 1; }
static void *signalThem(void *unused) { (void)unused; for (int index = 0; index < 50; index++) { kill(getpid(), SIGTERM); x51Sleep(1); } return NULL; }

// Runs that in a child, which has other threads that compute, sleep and wait; how it ended.
static int endingOf(void *(*body)(void *)) {
    int child = fork(), status = -1;
    if (child == 0) {
        pthread_t thread;
        pipe(pair);
        pthread_create(&thread, NULL, spin, NULL); pthread_create(&thread, NULL, spin, NULL);
        pthread_create(&thread, NULL, sleepLong, NULL); pthread_create(&thread, NULL, readForever, NULL);
        x51Sleep(5);
        if (body) pthread_create(&thread, NULL, body, NULL);
        x51Sleep(1000000);
        _exit(99);
    }
    if (!body) { x51Sleep(30); kill(child, SIGKILL); }
    waitpid(child, &status, 0);
    return status;
}

int main(void) {
    int processors = x51ProcessorCount();
    pthread_t threads[MOST];
    void *result;
    printf("%d processors\n", processors);
    firstThread = pthread_self();

    uint32_t wanted[MOST], one, all;
    rounds = processors > 1 ? 20000000 : 1000000;
    for (int index = 0; index < MOST; index++) wanted[index] = work((uint32_t)index, rounds);
    one = runAtOnce(1, wanted);
    all = runAtOnce(processors, wanted);
    printf("one: %u ms, %d at once: %u ms\n", one, processors, all);
    // The computer all this is emulated on may be busy just then.
    for (int tries = 0; tries < 4 && processors > 1 && all >= one * (uint32_t)processors * 2 / 3; tries++) { one = runAtOnce(1, wanted); all = runAtOnce(processors, wanted); printf("again: %u ms, %u ms\n", one, all); }
    check(processors == 1 || all < one * (uint32_t)processors * 2 / 3, "no faster than one after another");
    runAtOnce(MOST, wanted);

    uint32_t start = x51Milliseconds();
    for (int index = 0; index < MOST; index++) pthread_create(&threads[index], NULL, count, NULL);
    for (int index = 0; index < MOST; index++) pthread_join(threads[index], NULL);
    check(counter == MOST * 20000 && turns == MOST * 2000, "counting under a lock");
    printf("locks: %u ms\n", x51Milliseconds() - start);
    start = x51Milliseconds();
    for (int index = 0; index < 4; index++) pthread_create(&threads[index], NULL, takeTurns, (void *)(intptr_t)index);
    for (int index = 0; index < 4; index++) pthread_join(threads[index], NULL);
    check(turn == 2000, "taking turns");
    printf("turns: %u ms\n", x51Milliseconds() - start);

    for (int index = 0; index < MOST; index++) pthread_create(&threads[index], NULL, allocate, (void *)(intptr_t)(index + 1));
    for (int index = 0; index < MOST; index++) { pthread_join(threads[index], &result); check(result != NULL, "malloc or errno"); }

    together = fopen("/Home/lines", "w");
    for (int index = 0; index < 4; index++) pthread_create(&threads[index], NULL, writeLines, (void *)(intptr_t)index);
    for (int index = 0; index < 4; index++) pthread_join(threads[index], NULL);
    fclose(together);
    together = fopen("/Home/lines", "r");
    int next[4] = { 0 }, lineCount = 0, isRight = 1;
    char line[100], expected[100];
    while (fgets(line, sizeof line, together)) {
        int number = line[7] - '0';
        if (number < 0 || number > 3) { isRight = 0; break; }
        snprintf(expected, sizeof expected, "thread %d line %d end\n", number, next[number]++);
        isRight &= strcmp(line, expected) == 0;
        lineCount++;
    }
    fclose(together);
    unlink("/Home/lines");
    check(isRight && lineCount == 2000, "lines of several threads");

    // A pipe is closed while a thread reads from it: the call has it until the end.
    int bytes = -5;
    pipe(pair);
    pthread_create(&threads[0], NULL, readOne, &bytes);
    waitForReader();
    close(pair[0]);
    write(pair[1], "q", 1);
    pthread_join(threads[0], &result);
    check(bytes == 1 && (intptr_t)result == 'q', "read from a closed pipe");
    close(pair[1]);

    // Memory is given up while the kernel waits to fill it: the kernel goes on, and what comes there next is empty.
    pipe(pair);
    for (int time = 0; time < 5; time++) {
        uint32_t share;
        char *place = x51CreateShare(65536, X51ShareMain, &share);
        pthread_create(&threads[0], NULL, readInto, place);
        waitForReader();
        x51UnmapShare(place);
        char filling[8000];
        memset(filling, 'f', sizeof filling);
        write(pair[1], filling, sizeof filling);
        pthread_join(threads[0], &result);
        check((intptr_t)result == sizeof filling, "read into memory that went");
        char *other = x51CreateShare(65536, X51ShareMain, &share);
        int sum = 0;
        for (int index = 0; index < 65536; index++) sum += other[index];
        check(other == place && sum == 0, "a new share has something in it");
        x51UnmapShare(other);
    }
    close(pair[0]); close(pair[1]);

    signal(SIGTERM, see);
    pthread_create(&threads[0], NULL, spin, NULL);
    pthread_detach(threads[0]);
    pthread_create(&threads[0], NULL, signalThem, NULL);
    pthread_join(threads[0], NULL);
    check(signalsSeen > 0 && !wrongThread, "signals come to the first thread");
    signal(SIGTERM, SIG_DFL);

    for (int index = 0; index < 300; index++) { // detached, whose stacks have to come back
        while (pthread_create(&threads[0], NULL, endSoon, NULL) != 0) x51Sleep(1);
        pthread_detach(threads[0]);
    }
    for (;;) { pthread_mutex_lock(&mutex); int now = ended; pthread_mutex_unlock(&mutex); if (now == 300) break; x51Sleep(1); }

    pthread_create(&threads[0], NULL, forkHere, NULL);
    pthread_join(threads[0], &result);
    check((intptr_t)result == 5, "fork in a thread");
    fflush(stdout);
    for (int time = 0; time < 5; time++) {
        check(endingOf(leave) == 7 << 8, "exit in a thread");
        check(endingOf(become) == 9 << 8, "another program from a thread");
        check(endingOf(NULL) == SIGKILL, "killed with threads");
    }
    printf("one of them crashes, which the kernel tells:\n");
    fflush(stdout);
    check(endingOf(crash) == SIGSEGV, "a thread crashes");
    printf(failures ? "%d wrong\n" : "all right\n", failures);
    return failures != 0;       // with a thread that still computes
}
