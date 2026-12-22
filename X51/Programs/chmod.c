// chmod: sets permissions, as three octal digits or as +x, -w and so on for everyone.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "X51.h"

static int fileIsMissing(const char *path, struct X51FileInformation *information) {
    int result = x51FileInformation(path, information, 1);
    if (result < 0) fprintf(stderr, "chmod: %s: %s\n", path, strerror(-result));
    return result < 0;
}

int main(int count, char **arguments) {
    if (count < 3) { fprintf(stderr, "usage: chmod 755|+x|-w file ...\n"); return 2; }
    const char *change = arguments[1];
    int isRelative = *change == '+' || *change == '-', status = 0;
    uint32_t bits = 0;
    if (isRelative) for (const char *letter = change + 1; *letter; letter++) bits |= *letter == 'r' ? 0444 : *letter == 'w' ? 0222 : *letter == 'x' ? 0111 : 0;
    for (int index = 2; index < count; index++) {
        struct X51FileInformation information;
        uint32_t permissions = (uint32_t)strtoul(change, NULL, 8);
        if (isRelative && fileIsMissing(arguments[index], &information)) { status = 1; continue; }
        if (isRelative) permissions = *change == '+' ? information.permissions | (bits & ~022u) : information.permissions & ~bits;
        if (chmod(arguments[index], (int)permissions) < 0) { perror(arguments[index]); status = 1; }
    }
    return status;
}
