// touch: makes files that are missing and marks the others as changed now.
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "X51.h"

int main(int count, char **arguments) {
    int status = 0;
    for (int index = 1; index < count; index++) {
        int result = x51SetModifiedTime(arguments[index], (uint32_t)time(NULL));
        if (result == -X51ErrorNotFound) {
            int descriptor = open(arguments[index], O_WRONLY | O_CREAT, 0666);
            if (descriptor < 0) { perror(arguments[index]); status = 1; } else close(descriptor);
        } else if (result < 0) { fprintf(stderr, "touch: %s: %s\n", arguments[index], strerror(-result)); status = 1; }
    }
    return status;
}
