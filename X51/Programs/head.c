// head: the first lines, ten unless -n says how many.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void show(FILE *file, int lineCount) {
    int character;
    while (lineCount > 0 && (character = fgetc(file)) != EOF) { putchar(character); if (character == '\n') lineCount--; }
}

int main(int count, char **arguments) {
    int lineCount = 10, first = 1, status = 0;
    if (count > 2 && strcmp(arguments[1], "-n") == 0) { lineCount = atoi(arguments[2]); first = 3; }
    if (first == count) show(stdin, lineCount);
    for (int index = first; index < count; index++) {
        FILE *file = fopen(arguments[index], "r");
        if (!file) { perror(arguments[index]); status = 1; continue; }
        if (count - first > 1) printf("==> %s\n", arguments[index]);
        show(file, lineCount);
        fclose(file);
    }
    return status;
}
