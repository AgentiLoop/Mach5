// open: shows a file or a directory on the desktop, as opening its icon does.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

// The whole path, without . and .. in its directories.
static int findWholePath(const char *path, char whole[X51_LONGEST_PATH]) {
    struct X51FileInformation information;
    int status = x51FileInformation(path, &information, 1);
    if (status < 0) return status;
    if (information.kind == X51KindDirectory) return chdir(path) == 0 && getcwd(whole, X51_LONGEST_PATH) ? 0 : -X51ErrorAccessDenied;
    char directory[X51_LONGEST_PATH];
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    snprintf(directory, sizeof directory, "%.*s", slash == path ? 1 : (int)(slash ? slash - path : 0), path);
    if ((slash && chdir(directory) < 0) || !getcwd(directory, sizeof directory)) return -X51ErrorAccessDenied;
    snprintf(whole, X51_LONGEST_PATH, "%s/%s", strcmp(directory, "/") ? directory : "", name);
    return 0;
}

int main(int count, char **arguments) {
    int status = 0;
    char start[X51_LONGEST_PATH];
    getcwd(start, sizeof start);
    for (int index = 1; index < count || index == 1; index++) {
        static char whole[X51_LONGEST_PATH];    // sent at its full length
        memset(whole, 0, sizeof whole);
        const char *path = index < count ? arguments[index] : ".";
        chdir(start);
        int result = findWholePath(path, whole);
        if (result == 0) {
            int files = result = x51ConnectPort("files");
            if (files >= 0) { write(files, whole, sizeof whole); close(files); }
        }
        if (result < 0) { fprintf(stderr, "open: %s: %s\n", path, strerror(-result)); status = 1; }
    }
    return status;
}
