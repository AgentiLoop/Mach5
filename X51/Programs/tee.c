// tee: the input to the output and to files as well; -a adds to them.
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int count, char **arguments) {
    int appends = count > 1 && strcmp(arguments[1], "-a") == 0, descriptors[32], descriptorCount = 0, status = 0;
    descriptors[descriptorCount++] = 1;
    for (int index = 1 + appends; index < count && descriptorCount < 32; index++) {
        int descriptor = open(arguments[index], O_WRONLY | O_CREAT | (appends ? O_APPEND : O_TRUNC), 0666);
        if (descriptor < 0) { perror(arguments[index]); status = 1; } else descriptors[descriptorCount++] = descriptor;
    }
    char buffer[4096];
    ssize_t length;
    while ((length = read(0, buffer, sizeof buffer)) > 0) for (int index = 0; index < descriptorCount; index++) if (write(descriptors[index], buffer, (size_t)length) != length) status = 1;
    return status;
}
