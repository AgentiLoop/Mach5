#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
int x51ZoneOffset(const char *rule, uint32_t universalSeconds);

// What one rule cannot say: Cuba keeps its summer time through the winter of 2026, and Palestine's autumn of 2036 is early.
static int isKnown(const char *zone, time_t moment) {
    return (strcmp(zone, "America/Havana") == 0 && moment < 1805000400) || ((strcmp(zone, "Asia/Gaza") == 0 || strcmp(zone, "Asia/Hebron") == 0) && moment > 2100000000);
}

int main(int count, char **arguments) {
    char line[200];
    int zones = 0, wrong = 0;
    FILE *file = fopen(arguments[count - 1], "r");
    while (file && fgets(line, sizeof line, file)) {
        char *rule = strchr(line, ' ');
        *rule++ = 0;
        rule[strcspn(rule, "\n")] = 0;
        setenv("TZ", line, 1);
        tzset();
        zones++;
        for (time_t moment = 1798761600, step = 3600; moment < 2114380800; moment += step) {     // from 2027 on
            if (moment > 1798761600 + 3 * 366 * 86400) step = 86400;
            struct tm there = *localtime(&moment);
            int found = x51ZoneOffset(rule, (uint32_t)moment);
            if (found != there.tm_gmtoff && !isKnown(line, moment)) { printf("WRONG: %s (%s) at %ld: %d, not %ld\n", line, rule, (long)moment, found, there.tm_gmtoff); wrong++; break; }
        }
    }
    printf("%d zones, %d wrong\n", zones, wrong);
    return !zones || wrong;
}
