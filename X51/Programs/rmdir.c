// rmdir: takes away empty directories.
#include <stdio.h>
#include <unistd.h>

int main(int count, char **arguments) {
    int status = 0;
    for (int index = 1; index < count; index++) if (rmdir(arguments[index]) < 0) { perror(arguments[index]); status = 1; }
    return status;
}
