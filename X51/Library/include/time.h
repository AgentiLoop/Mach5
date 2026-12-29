#ifndef X51_TIME_H
#define X51_TIME_H
#include <stddef.h>
typedef long time_t;
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };
time_t time(time_t *result);
struct tm *gmtime(const time_t *moment);
struct tm *localtime(const time_t *moment);     // X51's clock shows the time zone's time already: the same
time_t mktime(struct tm *moment);
size_t strftime(char *text, size_t capacity, const char *format, const struct tm *moment);
#endif
