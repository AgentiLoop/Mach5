// wc: counts lines, words and bytes; -l, -w and -c choose.
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int showsLines, showsWords, showsBytes;

static void show(const unsigned counts[3], const char *name) {
    if (showsLines) printf("%8u", counts[0]);
    if (showsWords) printf("%8u", counts[1]);
    if (showsBytes) printf("%8u", counts[2]);
    printf(*name ? " %s\n" : "\n", name);
}

static void countIn(FILE *file, unsigned counts[3]) {
    int character, isInWord = 0;
    counts[0] = counts[1] = counts[2] = 0;
    while ((character = fgetc(file)) != EOF) {
        counts[2]++;
        if (character == '\n') counts[0]++;
        if (isspace(character)) isInWord = 0;
        else if (!isInWord) { isInWord = 1; counts[1]++; }
    }
}

int main(int count, char **arguments) {
    unsigned counts[3], totals[3] = { 0, 0, 0 };
    int first = 1, status = 0;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        showsLines |= strchr(arguments[first], 'l') != NULL;
        showsWords |= strchr(arguments[first], 'w') != NULL;
        showsBytes |= strchr(arguments[first], 'c') != NULL;
    }
    if (!showsLines && !showsWords && !showsBytes) showsLines = showsWords = showsBytes = 1;
    if (first == count) { countIn(stdin, counts); show(counts, ""); return 0; }
    for (int index = first; index < count; index++) {
        FILE *file = fopen(arguments[index], "r");
        if (!file) { perror(arguments[index]); status = 1; continue; }
        countIn(file, counts);
        fclose(file);
        show(counts, arguments[index]);
        for (int which = 0; which < 3; which++) totals[which] += counts[which];
    }
    if (count - first > 1) show(totals, "total");
    return status;
}
