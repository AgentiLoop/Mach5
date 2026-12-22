// rm: takes files away; -r directories with all that is in them, -f without complaint.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

static int recurses, isForced;

static int removePath(const char *path) {
    struct X51FileInformation information;
    int result = x51FileInformation(path, &information, 0);
    if (result < 0) {
        if (isForced && result == -ENOENT) return 0;
        fprintf(stderr, "rm: %s: %s\n", path, strerror(-result));
        return 1;
    }
    if (information.kind != X51KindDirectory || !recurses) {
        if (unlink(path) == 0) return 0;
        perror(path);
        return 1;
    }
    int status = 0;
    DIR *directory = opendir(path);
    if (!directory) { perror(path); return 1; }
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        size_t length = strlen(path) + strlen(entry->d_name) + 2;
        char *inner = malloc(length);
        snprintf(inner, length, "%s/%s", path, entry->d_name);
        status |= removePath(inner);
        free(inner);
    }
    closedir(directory);
    if (rmdir(path) < 0) { perror(path); return 1; }
    return status;
}

int main(int count, char **arguments) {
    int status = 0, first = 1;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        recurses |= strchr(arguments[first], 'r') != NULL;
        isForced |= strchr(arguments[first], 'f') != NULL;
    }
    for (int index = first; index < count; index++) status |= removePath(arguments[index]);
    return status;
}
