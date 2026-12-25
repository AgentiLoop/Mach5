// Threads: parts of a program that run at the same time, on several processors where there are
// some, and have all memory and files together. malloc, files and errno can be used by all of them
// at once; of the rest of the library only what keeps nothing from one call to the next.
// Signals come to the thread the program began with.
#ifndef X51_PTHREAD_H
#define X51_PTHREAD_H
#include <stddef.h>

typedef struct X51Thread *pthread_t;
typedef struct { size_t stackBytes; int isDetached; } pthread_attr_t;
typedef struct { int isRecursive; } pthread_mutexattr_t;
typedef struct { int unused; } pthread_condattr_t;
typedef struct { int word, isRecursive, depth; pthread_t owner; } pthread_mutex_t;
typedef struct { int turn, waiterCount; } pthread_cond_t;
typedef int pthread_once_t;

#define PTHREAD_MUTEX_INITIALIZER { 0, 0, 0, NULL }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER { 0, 1, 0, NULL }
#define PTHREAD_COND_INITIALIZER { 0, 0 }
#define PTHREAD_ONCE_INIT 0
#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_DEFAULT 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1

// They return 0 or an error of errno.h, and leave errno alone.
int pthread_create(pthread_t *thread, const pthread_attr_t *attributes, void *(*body)(void *), void *argument);
int pthread_join(pthread_t thread, void **result);
int pthread_detach(pthread_t thread);
pthread_t pthread_self(void);
int pthread_equal(pthread_t one, pthread_t other);
void pthread_exit(void *result) __attribute__((noreturn));      // the first thread waits for all others, and then ends the program

int pthread_attr_init(pthread_attr_t *attributes);
int pthread_attr_destroy(pthread_attr_t *attributes);
int pthread_attr_setstacksize(pthread_attr_t *attributes, size_t byteCount);    // otherwise 512 KB, which only take memory once they are used
int pthread_attr_setdetachstate(pthread_attr_t *attributes, int state);

int pthread_mutexattr_init(pthread_mutexattr_t *attributes);
int pthread_mutexattr_destroy(pthread_mutexattr_t *attributes);
int pthread_mutexattr_settype(pthread_mutexattr_t *attributes, int type);
int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attributes);
int pthread_mutex_destroy(pthread_mutex_t *mutex);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_trylock(pthread_mutex_t *mutex);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

int pthread_cond_init(pthread_cond_t *condition, const pthread_condattr_t *attributes);
int pthread_cond_destroy(pthread_cond_t *condition);
int pthread_cond_wait(pthread_cond_t *condition, pthread_mutex_t *mutex);
int pthread_cond_signal(pthread_cond_t *condition);
int pthread_cond_broadcast(pthread_cond_t *condition);

int pthread_once(pthread_once_t *once, void (*body)(void));
#endif
