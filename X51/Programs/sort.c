// sort: lines in order; -n by number, -r backwards, -u each once.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int comparesNumbers, isReversed, isUnique;

static int compareLines(const void *left, const void *right) {
    const char *leftLine = *(char *const *)left, *rightLine = *(char *const *)right;
    int result = 0;
    if (comparesNumbers) { double leftNumber = atof(leftLine), rightNumber = atof(rightLine); result = leftNumber < rightNumber ? -1 : leftNumber > rightNumber; }
    if (result == 0) result = strcmp(leftLine, rightLine);
    return isReversed ? -result : result;
}

static char **lines;
static size_t lineCount, lineCapacity;
static void gather(FILE *file) {
    char *line = NULL;
    size_t capacity = 0;
    long length;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        if (length && line[length - 1] == '\n') line[length - 1] = 0;
        if (lineCount == lineCapacity) { lineCapacity = lineCapacity ? lineCapacity * 2 : 256; lines = realloc(lines, lineCapacity * sizeof *lines); if (!lines) { perror("sort"); exit(1); } }
        lines[lineCount++] = line;
        line = NULL;
        capacity = 0;
    }
}

int main(int count, char **arguments) {
    int first = 1;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        comparesNumbers |= strchr(arguments[first], 'n') != NULL;
        isReversed |= strchr(arguments[first], 'r') != NULL;
        isUnique |= strchr(arguments[first], 'u') != NULL;
    }
    if (first == count) gather(stdin);
    for (int index = first; index < count; index++) {
        FILE *file = fopen(arguments[index], "r");
        if (!file) { perror(arguments[index]); return 1; }
        gather(file);
        fclose(file);
    }
    if (lineCount) qsort(lines, lineCount, sizeof *lines, compareLines);
    for (size_t index = 0; index < lineCount; index++) if (!isUnique || index == 0 || strcmp(lines[index], lines[index - 1]) != 0) puts(lines[index]);
    return 0;
}
