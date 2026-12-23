#ifndef X51_SYS_TIME_H
#define X51_SYS_TIME_H
struct timeval { long tv_sec, tv_usec; };
int gettimeofday(struct timeval *moment, void *unused);     // of the clock the owner sets, as time()
#endif
