// uniq: lines that repeat the one before are left out; -c counts them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int count, char **arguments) {
    int showsCounts = count > 1 && strcmp(arguments[1], "-c") == 0, repeats = 0;
    char *previous = NULL, *line = NULL;
    size_t capacity = 0;
    for (;;) {
        long length = getline(&line, &capacity, stdin);
        if (length > 0 && line[length - 1] == '\n') line[length - 1] = 0;
        if (previous && (length < 0 || strcmp(previous, line) != 0)) {
            if (showsCounts) printf("%7d ", repeats);
            puts(previous);
            repeats = 0;
        }
        if (length < 0) return 0;
        if (!repeats++) { free(previous); previous = strdup(line); }
    }
}
