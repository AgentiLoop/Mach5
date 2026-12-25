// What the library's own parts need of Threads.c.
#ifndef THREADS_H
#define THREADS_H
#include <pthread.h>

extern int hasThreads;                  // there has been more than one
void lockWord(int *word);               // for a few steps that never call themselves; before there are threads they do nothing
void unlockWord(int *word);
void lockForFork(void);                 // so that no other thread is in the middle of something that the child then never finishes
void unlockAfterFork(int isChild);
void lockMemoryForFork(void);           // General.c
void unlockMemoryAfterFork(void);
void lockStreamsForFork(void);          // Stream.c
void unlockStreamsAfterFork(int isChild);
#endif
