// tail: the last lines, ten unless -n says how many.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void show(FILE *file, int lineCount) {
    if (lineCount <= 0) return;
    char **lines = calloc((size_t)lineCount, sizeof *lines), *line = NULL;
    size_t capacity = 0;
    int seen = 0;
    if (!lines) { perror("tail"); exit(1); }
    while (getline(&line, &capacity, file) >= 0) { free(lines[seen % lineCount]); lines[seen++ % lineCount] = line; line = NULL; capacity = 0; }
    for (int index = seen > lineCount ? seen - lineCount : 0; index < seen; index++) fputs(lines[index % lineCount], stdout);
    for (int index = 0; index < lineCount; index++) free(lines[index]);
    free(lines);
}

int main(int count, char **arguments) {
    int lineCount = 10, first = 1, status = 0;
    if (count > 2 && strcmp(arguments[1], "-n") == 0) { lineCount = atoi(arguments[2]); first = 3; }
    if (first == count) show(stdin, lineCount);
    for (int index = first; index < count; index++) {
        FILE *file = fopen(arguments[index], "r");
        if (!file) { perror(arguments[index]); status = 1; continue; }
        show(file, lineCount);
        fclose(file);
    }
    return status;
}
