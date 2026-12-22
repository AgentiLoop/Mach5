// cat: files, or the input, one after another to the output.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char buffer[65536];

static int copyOut(int descriptor, const char *name) {
    ssize_t count;
    while ((count = read(descriptor, buffer, sizeof buffer)) > 0) {
        for (ssize_t written = 0; written < count;) {
            ssize_t result = write(1, buffer + written, (size_t)(count - written));
            if (result < 0) { perror("cat"); return 1; }
            written += result;
        }
    }
    if (count < 0) { perror(name); return 1; }
    return 0;
}

int main(int count, char **arguments) {
    int status = 0;
    if (count == 1) return copyOut(0, "input");
    for (int index = 1; index < count; index++) {
        int descriptor = strcmp(arguments[index], "-") == 0 ? 0 : open(arguments[index], O_RDONLY);
        if (descriptor < 0) { perror(arguments[index]); status = 1; continue; }
        status |= copyOut(descriptor, arguments[index]);
        if (descriptor) close(descriptor);
    }
    return status;
}
