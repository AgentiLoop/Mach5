// Work in parts, which all processors there are do at the same time.
#ifndef TOGETHER_H
#define TOGETHER_H

#define WORKERS_MOST 8
typedef void PartWork(void *context, int part, int worker);     // worker: from 0; no two at a time have the same number
int workerCount(void);              // how many there can be now, at most WORKERS_MOST
extern int workersWanted;           // for tests: so many instead; 0: as many as there are processors
void doTogether(PartWork *work, void *context, int partCount);  // all of it is done on return; the parts begin in their order

// The same for the rows of a picture, some of them beside each other at a time. `cost`: of a row, as many times what it takes to
// fill a pixel. If all of it is not much, or it is done for one of such parts itself, it is done here at once.
typedef void RowWork(void *context, int from, int until);
void doRows(RowWork *work, void *context, int from, int until, int cost);
#endif
