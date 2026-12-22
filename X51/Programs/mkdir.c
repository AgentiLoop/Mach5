// mkdir: makes directories; -p makes the ones above them too and minds none that exist.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int makeWithParents(char *path) {
    for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        int failed = mkdir(path, 0777) < 0 && errno != EEXIST;
        *slash = '/';
        if (failed) return -1;
    }
    return mkdir(path, 0777) < 0 && errno != EEXIST ? -1 : 0;
}

int main(int count, char **arguments) {
    int status = 0, makesParents = count > 1 && strcmp(arguments[1], "-p") == 0;
    for (int index = 1 + makesParents; index < count; index++) {
        if ((makesParents ? makeWithParents(arguments[index]) : mkdir(arguments[index], 0777)) < 0) { perror(arguments[index]); status = 1; }
    }
    return status;
}
