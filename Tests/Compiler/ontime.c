// x51KeepTime: periodic work under CPU load, and progress for ordinary threads when priority work never sleeps.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include "X51.h"

#define OTHERS 12
#define PICTURES 120
#define LENGTH 16667            // microseconds
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int isOver;
static uint32_t rounds[OTHERS];

static int64_t now(void) { struct X51Clock clock; x51ReadUptime(&clock); return (int64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }
static void *compute(void *number) {
    volatile uint32_t value = 0;
    for (;;) {
        for (int index = 0; index < 4096; index++) value = value * 1664525u + 1013904223u;
        pthread_mutex_lock(&lock);
        int done = isOver;
        rounds[(uintptr_t)number]++;
        pthread_mutex_unlock(&lock);
        if (done) return NULL;
    }
}
static void *computeAhead(void *nothing) {
    x51KeepTime(1);
    for (;;) {
        pthread_mutex_lock(&lock);
        int done = isOver;
        pthread_mutex_unlock(&lock);
        if (done) return nothing;
    }
}

// How many of its pictures were done more than half a picture's time late.
static void *keepTime(void *count) {
    x51KeepTime(1);
    int64_t due = now();
    for (int picture = 0; picture < PICTURES; picture++) {
        due += LENGTH;
        int64_t time = now();
        if (time < due) x51Sleep((uint32_t)((due - time) / 1000) + 1);
        for (int64_t start = now(); now() - start < 3000;) {}
        if (now() - due > 3000 + LENGTH / 2) { ++*(int *)count; due = now(); }
    }
    return NULL;
}

int main(void) {
    pthread_t others[OTHERS], timely, greedy;
    int lateCount = 0, waiting = 0;
    for (uintptr_t number = 0; number < OTHERS; number++) if (pthread_create(&others[number], NULL, compute, (void *)number)) return 1;
    if (pthread_create(&timely, NULL, keepTime, &lateCount)) return 1;
    pthread_join(timely, NULL);
    if (pthread_create(&greedy, NULL, computeAhead, NULL)) return 1;
    x51Sleep(300);
    uint32_t before[OTHERS];
    pthread_mutex_lock(&lock);
    for (int number = 0; number < OTHERS; number++) before[number] = rounds[number];
    pthread_mutex_unlock(&lock);
    x51Sleep(1500);
    pthread_mutex_lock(&lock);
    for (int number = 0; number < OTHERS; number++) if (rounds[number] == before[number]) waiting++;
    isOver = 1;
    pthread_mutex_unlock(&lock);
    for (int number = 0; number < OTHERS; number++) pthread_join(others[number], NULL);
    pthread_join(greedy, NULL);
    printf("%d of %d late, %d never ran\n", lateCount, PICTURES, waiting);
    int failed = lateCount > PICTURES / 20 || waiting != 0;
    puts(failed ? "WRONG" : "all right");
    return failed;
}
