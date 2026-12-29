// Time zones: which one was chosen, and how far its clocks are ahead of universal time.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "X51.h"

static int readName(const char *path, char *name, size_t capacity) {
    int file = open(path, O_RDONLY | O_CLOEXEC), length = file < 0 ? 0 : (int)read(file, name, capacity - 1);
    if (file >= 0) close(file);
    if (length <= 0) return 0;
    name[length] = 0;
    name[strcspn(name, "\n")] = 0;
    return name[0] != 0;
}

void x51ReadTimeZone(char *name, size_t capacity) {
    if (!readName(X51_TIME_ZONE_FILE, name, capacity) && !readName("/System/TimeZone", name, capacity)) strlcpy(name, "UTC", capacity);
}

int x51TimeZoneRule(const char *name, char *rule, size_t capacity) {
    char line[160];
    size_t length = strlen(name);
    int isFound = 0;
    FILE *file = fopen("/System/TimeZones", "r");
    if (!file) return -X51ErrorNotFound;
    while (!isFound && fgets(line, sizeof line, file)) {
        if (strncmp(line, name, length) != 0 || line[length] != ' ') continue;
        line[strcspn(line, "\n")] = 0;
        strlcpy(rule, line + length + 1, capacity);
        isFound = 1;
    }
    fclose(file);
    return isFound ? 0 : -X51ErrorNotFound;
}

// MARK: - A rule, such as EST5EDT,M3.2.0,M11.1.0: the usual time's name and how far it is behind, the same for summer (an
// hour ahead if it does not say), and when that begins and ends: month, week (5: the last) and day, and the time on the clock.

static int readNumber(const char **text) {
    int number = 0;
    while (**text >= '0' && **text <= '9') number = number * 10 + *(*text)++ - '0';
    return number;
}

static int readSpan(const char **text) {
    int isNegative = **text == '-', seconds = 0;
    if (**text == '-' || **text == '+') (*text)++;
    for (int unit = 3600; unit; unit /= 60) {
        seconds += readNumber(text) * unit;
        if (**text != ':') break;
        (*text)++;
    }
    return isNegative ? -seconds : seconds;
}

static void skipName(const char **text) {
    if (**text == '<') { while (**text && *(*text)++ != '>') {} return; }
    while ((**text >= 'A' && **text <= 'Z') || (**text >= 'a' && **text <= 'z')) (*text)++;
}

static long firstDayOf(int year, int month) {
    struct tm day = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = 1 };
    return (long)(mktime(&day) / 86400);
}

// In seconds since 1970, by the clock before the change.
static long long readChange(const char **text, int year) {
    if (**text == ',') (*text)++;
    if (**text == 'M') (*text)++;
    int month = readNumber(text);
    if (**text == '.') (*text)++;
    int week = readNumber(text);
    if (**text == '.') (*text)++;
    int weekday = readNumber(text), time = 7200;
    if (**text == '/') { (*text)++; time = readSpan(text); }
    long first = firstDayOf(year, month), end = month == 12 ? firstDayOf(year + 1, 1) : firstDayOf(year, month + 1);
    long day = first + (weekday - (first + 4) % 7 + 7) % 7 + (week - 1) * 7;
    if (day >= end) day -= 7;
    return (long long)day * 86400 + time;
}

int x51ZoneOffset(const char *rule, uint32_t universalSeconds) {
    skipName(&rule);
    int usual = -readSpan(&rule), summer = usual + 3600;
    if (!*rule) return usual;
    skipName(&rule);
    if (*rule && *rule != ',') summer = -readSpan(&rule);
    if (*rule != ',') return usual;
    long long moment = universalSeconds;
    long day = (long)((moment + usual) / 86400);
    int year = 1970 + (int)(day / 366);
    while (firstDayOf(year + 1, 1) <= day) year++;
    long long start = readChange(&rule, year) - usual, end = readChange(&rule, year) - summer;
    int isSummer = start < end ? moment >= start && moment < end : moment >= start || moment < end;
    return isSummer ? summer : usual;
}
