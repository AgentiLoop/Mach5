// Work in parts, which all processors there are do at the same time.
#ifndef TOGETHER_H
#define TOGETHER_H

#define WORKERS_MOST 8
typedef void PartWork(void *context, int part, int worker);     // worker: from 0; no two at a time have the same number
int workerCount(void);              // how many there can be now, at most WORKERS_MOST
void doTogether(PartWork *work, void *context, int partCount);  // all of it is done on return; the parts begin in their order
#endif
