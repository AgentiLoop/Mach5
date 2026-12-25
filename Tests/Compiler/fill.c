// Fills a volume and looks whether all of it is right: fill MEGABYTES [FOLDER], in files of 128 MB. They stay if one is wrong.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <X51.h>

#define PART (1u << 20)
#define FILE_PARTS 128

static uint32_t words[PART / 4];

int main(int count, char **arguments) {
    int parts = count > 1 ? atoi(arguments[1]) : 256, wrong = 0;
    const char *folder = count > 2 ? arguments[2] : "/Home";
    char path[200];
    for (int isReading = 0; isReading < 2; isReading++) {
        uint32_t started = x51Milliseconds();
        int file = -1;
        for (int part = 0; part < parts && !wrong; part++) {
            if (part % FILE_PARTS == 0) {
                if (file >= 0) close(file);
                snprintf(path, sizeof path, "%s/fill%d", folder, part / FILE_PARTS);
                file = open(path, isReading ? O_RDONLY : O_WRONLY | O_CREAT | O_TRUNC, 0644);
            }
            uint32_t number = (uint32_t)part * 0x9E3779B9u + 1;
            if (!isReading) for (uint32_t word = 0; word < PART / 4; word++) words[word] = number = number * 1664525u + 1013904223u;
            for (uint32_t done = 0; done < PART;) {
                ssize_t moved = isReading ? read(file, (char *)words + done, PART - done) : write(file, (char *)words + done, PART - done);
                if (moved <= 0) { perror(path); wrong = 1; break; }
                done += (uint32_t)moved;
            }
            if (isReading) for (uint32_t word = 0; word < PART / 4 && !wrong; word++) if (words[word] != (number = number * 1664525u + 1013904223u)) { printf("wrong: %s, megabyte %d, word %u\n", path, part % FILE_PARTS, (unsigned)word); wrong = 1; }
        }
        if (file >= 0) close(file);
        if (!isReading) sync();
        uint32_t took = x51Milliseconds() - started;
        if (!wrong) printf("%s %d MB in %u ms\n", isReading ? "read" : "wrote", parts, (unsigned)took);
    }
    for (int part = 0; part < parts && !wrong; part += FILE_PARTS) { snprintf(path, sizeof path, "%s/fill%d", folder, part / FILE_PARTS); unlink(path); }
    return wrong;
}
