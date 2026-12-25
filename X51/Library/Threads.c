// Threads and what they wait for each other with: a word of memory, which the kernel lets them sleep on.
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "KernelCall.h"
#include "Threads.h"
#include "X51.h"

#define USUAL_STACK_BYTES (512u * 1024)
#define SMALLEST_STACK_BYTES (16u * 1024)

struct X51Thread {
    int error;                  // its errno
    int isRunning;              // the kernel makes it 0, at the very end
    void *(*body)(void *);
    void *argument, *result, *stack;
    struct X51Thread *next;     // of those that nobody waits for
};

static struct X51Thread firstThread = { .isRunning = 1 };
static struct X51Thread *detachedThreads;
static int detachedLock, threadCount;   // threadCount: that run, besides the first
int hasThreads;

// The register for it is 0 in the first thread.
static struct X51Thread *thisThread(void) {
    struct X51Thread *thread = threadPointer();
    return thread ? thread : &firstThread;
}
pthread_t pthread_self(void) { return thisThread(); }
int pthread_equal(pthread_t one, pthread_t other) { return one == other; }
int *x51ErrorPlace(void) { return &thisThread()->error; }

static void waitWhile(int *word, int value) { callKernel(X51CallWaitOnWord, (uintptr_t)word, (uintptr_t)value, (uintptr_t)-1, 0); }     // or shorter
static void wake(int *word, int most) { callKernel(X51CallWakeWaiters, (uintptr_t)word, (uintptr_t)most, 0, 0); }

// 0: free, 1: taken, 2: taken, and somebody may be waiting.
static int tryWord(int *word) {
    int free = 0;
    return __atomic_compare_exchange_n(word, &free, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void takeWord(int *word) { if (!tryWord(word)) while (__atomic_exchange_n(word, 2, __ATOMIC_ACQUIRE)) waitWhile(word, 2); }
static void giveWord(int *word) { if (__atomic_exchange_n(word, 0, __ATOMIC_RELEASE) == 2) wake(word, 1); }
void lockWord(int *word) { if (hasThreads) takeWord(word); }
void unlockWord(int *word) { if (hasThreads) giveWord(word); }

// MARK: - Beginning and ending

static void endThread(struct X51Thread *thread, void *result) {
    thread->result = result;
    if (__atomic_sub_fetch(&threadCount, 1, __ATOMIC_ACQ_REL) == 0) wake(&threadCount, 1);
    callKernel(X51CallEndThread, (uintptr_t)&thread->isRunning, 0, 0, 0);
    exit(0);                    // it forked, and is the only one here
}

static void begin(uint32_t nothing, struct X51Thread *thread) {
    (void)nothing;
    setThreadPointer(thread);
    endThread(thread, thread->body(thread->argument));
}

static void discard(struct X51Thread *thread) { free(thread->stack); free(thread); }

// Nobody waits for them, so their stacks are taken back here.
static void discardDetached(void) {
    takeWord(&detachedLock);
    for (struct X51Thread **link = &detachedThreads; *link;) {
        struct X51Thread *thread = *link;
        if (__atomic_load_n(&thread->isRunning, __ATOMIC_ACQUIRE)) { link = &thread->next; continue; }
        *link = thread->next;
        discard(thread);
    }
    giveWord(&detachedLock);
}

int pthread_create(pthread_t *result, const pthread_attr_t *attributes, void *(*body)(void *), void *argument) {
    hasThreads = 1;
    discardDetached();
    size_t bytes = attributes && attributes->stackBytes ? attributes->stackBytes : USUAL_STACK_BYTES;
    int error = *x51ErrorPlace();
    struct X51Thread *thread = calloc(1, sizeof *thread);
    char *stack = thread ? malloc(bytes) : NULL;
    *x51ErrorPlace() = error;
    if (!stack) { free(thread); return ENOMEM; }
    thread->body = body;
    thread->argument = argument;
    thread->stack = stack;
    thread->isRunning = 1;
    uintptr_t *top = (uintptr_t *)(((uintptr_t)stack + bytes) & ~(uintptr_t)15) - 4;
    top[0] = 0;                 // no frame before the first
    __atomic_add_fetch(&threadCount, 1, __ATOMIC_ACQ_REL);
    if (result) *result = thread;       // the thread may look there at once
    int status = (int)callKernel(X51CallStartThread, (uintptr_t)begin, (uintptr_t)top, (uintptr_t)thread, 0);
    if (status < 0) { __atomic_sub_fetch(&threadCount, 1, __ATOMIC_ACQ_REL); discard(thread); return -status; }
    if (attributes && attributes->isDetached) pthread_detach(thread);
    return 0;
}

int pthread_join(pthread_t thread, void **result) {
    if (thread == thisThread()) return EINVAL;
    while (__atomic_load_n(&thread->isRunning, __ATOMIC_ACQUIRE)) waitWhile(&thread->isRunning, 1);
    if (result) *result = thread->result;
    discard(thread);
    return 0;
}

int pthread_detach(pthread_t thread) {
    if (thread == &firstThread) return EINVAL;
    takeWord(&detachedLock);
    thread->next = detachedThreads;
    detachedThreads = thread;
    giveWord(&detachedLock);
    return 0;
}

void pthread_exit(void *result) {
    struct X51Thread *thread = thisThread();
    if (thread != &firstThread) endThread(thread, result);
    for (int count; (count = __atomic_load_n(&threadCount, __ATOMIC_ACQUIRE));) waitWhile(&threadCount, count);
    exit(0);
}

int pthread_attr_init(pthread_attr_t *attributes) { memset(attributes, 0, sizeof *attributes); return 0; }
int pthread_attr_destroy(pthread_attr_t *attributes) { (void)attributes; return 0; }
int pthread_attr_setstacksize(pthread_attr_t *attributes, size_t byteCount) {
    if (byteCount < SMALLEST_STACK_BYTES) return EINVAL;
    attributes->stackBytes = byteCount;
    return 0;
}
int pthread_attr_setdetachstate(pthread_attr_t *attributes, int state) { attributes->isDetached = state; return 0; }

// MARK: - Mutexes: one thread at a time

int pthread_mutexattr_init(pthread_mutexattr_t *attributes) { attributes->isRecursive = 0; return 0; }
int pthread_mutexattr_destroy(pthread_mutexattr_t *attributes) { (void)attributes; return 0; }
int pthread_mutexattr_settype(pthread_mutexattr_t *attributes, int type) { attributes->isRecursive = type; return 0; }
int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attributes) {
    memset(mutex, 0, sizeof *mutex);
    if (attributes) mutex->isRecursive = attributes->isRecursive;
    return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *mutex) { return mutex->word ? EBUSY : 0; }

// Only its owner can find its own name there.
static int isMine(const pthread_mutex_t *mutex) { return mutex->isRecursive && __atomic_load_n(&mutex->owner, __ATOMIC_RELAXED) == thisThread(); }
static void setOwner(pthread_mutex_t *mutex, pthread_t owner) { if (mutex->isRecursive) __atomic_store_n(&mutex->owner, owner, __ATOMIC_RELAXED); }

int pthread_mutex_lock(pthread_mutex_t *mutex) {
    if (isMine(mutex)) { mutex->depth++; return 0; }
    takeWord(&mutex->word);
    setOwner(mutex, thisThread());
    return 0;
}
int pthread_mutex_trylock(pthread_mutex_t *mutex) {
    if (isMine(mutex)) { mutex->depth++; return 0; }
    if (!tryWord(&mutex->word)) return EBUSY;
    setOwner(mutex, thisThread());
    return 0;
}
int pthread_mutex_unlock(pthread_mutex_t *mutex) {
    if (mutex->isRecursive && mutex->depth) { mutex->depth--; return 0; }
    setOwner(mutex, NULL);
    giveWord(&mutex->word);
    return 0;
}

// MARK: - Conditions: `turn` changes with every signal, so none is missed between the unlocking and the sleep

int pthread_cond_init(pthread_cond_t *condition, const pthread_condattr_t *attributes) { (void)attributes; memset(condition, 0, sizeof *condition); return 0; }
int pthread_cond_destroy(pthread_cond_t *condition) { (void)condition; return 0; }
int pthread_cond_wait(pthread_cond_t *condition, pthread_mutex_t *mutex) {
    __atomic_add_fetch(&condition->waiterCount, 1, __ATOMIC_SEQ_CST);
    int turn = __atomic_load_n(&condition->turn, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(mutex);
    waitWhile(&condition->turn, turn);
    __atomic_sub_fetch(&condition->waiterCount, 1, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(mutex);
    return 0;
}
static int tell(pthread_cond_t *condition, int most) {
    __atomic_add_fetch(&condition->turn, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&condition->waiterCount, __ATOMIC_SEQ_CST)) wake(&condition->turn, most);
    return 0;
}
int pthread_cond_signal(pthread_cond_t *condition) { return tell(condition, 1); }
int pthread_cond_broadcast(pthread_cond_t *condition) { return tell(condition, 0x7FFFFFFF); }

int pthread_once(pthread_once_t *once, void (*body)(void)) {     // 0: not yet, 1: somebody does it, 2: done
    int none = 0;
    if (__atomic_compare_exchange_n(once, &none, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
        body();
        __atomic_store_n(once, 2, __ATOMIC_RELEASE);
        wake(once, 0x7FFFFFFF);
        return 0;
    }
    while (__atomic_load_n(once, __ATOMIC_ACQUIRE) != 2) waitWhile(once, 1);
    return 0;
}

// MARK: - Fork: only the thread that calls it is in the child

void lockForFork(void) { if (hasThreads) { takeWord(&detachedLock); lockStreamsForFork(); lockMemoryForFork(); } }
void unlockAfterFork(int isChild) {
    if (!hasThreads) return;
    unlockMemoryAfterFork();
    unlockStreamsAfterFork(isChild);
    if (isChild) { threadCount = 0; detachedThreads = NULL; }
    giveWord(&detachedLock);
}
