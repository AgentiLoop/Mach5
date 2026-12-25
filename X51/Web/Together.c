// Work in parts: the thread that has it does as much of it as it gets to, and threads that wait for
// such work do the rest. A child made with fork has none of them, and simply does it all.
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include "Together.h"

static pthread_mutex_t oneAtATime = PTHREAD_MUTEX_INITIALIZER, mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t hasBegun = PTHREAD_COND_INITIALIZER, isDone = PTHREAD_COND_INITIALIZER;
static int numbers[WORKERS_MOST], helperCount;      // the helpers' own, which stay as long as the program does
static PartWork *work;
static void *context;
static int nextPart, partCount, busyCount;

// The mutex is taken, before and after.
static void doParts(int worker) {
    while (nextPart < partCount) {
        int part = nextPart++;
        pthread_mutex_unlock(&mutex);
        work(context, part, worker);
        pthread_mutex_lock(&mutex);
    }
}

static void *help(void *number) {
    pthread_mutex_lock(&mutex);
    for (;;) {
        while (nextPart >= partCount) pthread_cond_wait(&hasBegun, &mutex);
        busyCount++;
        doParts(*(const int *)number);
        if (--busyCount == 0) pthread_cond_signal(&isDone);
    }
    return NULL;
}

int workersWanted;
int workerCount(void) {
    if (workersWanted) return workersWanted;
    long count = sysconf(_SC_NPROCESSORS_ONLN);
    return count < 1 ? 1 : count > WORKERS_MOST ? WORKERS_MOST : (int)count;
}

void doTogether(PartWork *wanted, void *wantedContext, int count) {
    int workers = count > 1 ? workerCount() : 1;
    if (workers == 1 || pthread_mutex_trylock(&oneAtATime) != 0) { for (int part = 0; part < count; part++) wanted(wantedContext, part, 0); return; }
    pthread_mutex_lock(&mutex);
    while (helperCount < workers - 1) {
        pthread_t thread;
        numbers[helperCount] = helperCount + 1;
        if (pthread_create(&thread, NULL, help, &numbers[helperCount]) != 0) break;
        pthread_detach(thread);
        helperCount++;
    }
    work = wanted; context = wantedContext;
    nextPart = 0; partCount = count;
    pthread_cond_broadcast(&hasBegun);
    doParts(0);
    while (busyCount) pthread_cond_wait(&isDone, &mutex);
    pthread_mutex_unlock(&mutex);
    pthread_mutex_unlock(&oneAtATime);
}

#define ROWS_WORTH 150000.0         // of the cost: about as long as it takes to wake the others, several times

typedef struct { RowWork *work; void *context; int from, count, partCount; } Rows;
static void doSomeRows(void *context, int part, int worker) {
    const Rows *rows = context;
    (void)worker;
    rows->work(rows->context, rows->from + (int)((int64_t)rows->count * part / rows->partCount), rows->from + (int)((int64_t)rows->count * (part + 1) / rows->partCount));
}

void doRows(RowWork *wanted, void *wantedContext, int from, int until, int cost) {
    int count = until - from, workers = count > 1 && (double)count * cost >= ROWS_WORTH ? workerCount() : 1;
    if (workers == 1) { if (count > 0) wanted(wantedContext, from, until); return; }
    Rows rows = { wanted, wantedContext, from, count, count < workers * 4 ? count : workers * 4 };
    doTogether(doSomeRows, &rows, rows.partCount);
}
