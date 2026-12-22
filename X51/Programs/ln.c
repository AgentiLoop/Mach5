// ln: gives a file another name, or with -s makes a name that leads to a path.
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int count, char **arguments) {
    int isSymbolic = count > 1 && strcmp(arguments[1], "-s") == 0, first = 1 + isSymbolic;
    if (count - first != 2) { fprintf(stderr, "usage: ln [-s] existing new\n"); return 2; }
    if ((isSymbolic ? symlink(arguments[first], arguments[first + 1]) : link(arguments[first], arguments[first + 1])) < 0) { perror(arguments[first + 1]); return 1; }
    return 0;
}
