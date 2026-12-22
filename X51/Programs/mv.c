// mv: gives files other names or places.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    if (count < 3) { fprintf(stderr, "usage: mv from ... to\n"); return 2; }
    const char *to = arguments[count - 1];
    struct X51FileInformation target;
    int isDirectory = x51FileInformation(to, &target, 1) == 0 && target.kind == X51KindDirectory, status = 0;
    if (count > 3 && !isDirectory) { fprintf(stderr, "mv: %s is not a directory\n", to); return 1; }
    for (int index = 1; index < count - 1; index++) {
        const char *name = strrchr(arguments[index], '/');
        char inside[X51_LONGEST_PATH];
        snprintf(inside, sizeof inside, "%s/%s", to, name ? name + 1 : arguments[index]);
        if (rename(arguments[index], isDirectory ? inside : to) < 0) { perror(arguments[index]); status = 1; }
    }
    return status;
}
