// cp: copies files, and with -r directories, attributes and all.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "X51.h"

static int recurses;
static char buffer[65536];

static char *joined(const char *directory, const char *name) {
    size_t length = strlen(directory) + strlen(name) + 2;
    char *path = malloc(length);
    if (!path) { perror("cp"); exit(1); }
    snprintf(path, length, "%s/%s", directory, name);
    return path;
}

static void copyAttributes(const char *from, const char *to) {
    char names[4096], value[4096];
    int length = x51ListAttributes(from, names, sizeof names);
    for (int position = 0; position < length; position += (int)strlen(names + position) + 1) {
        int size = x51GetAttribute(from, names + position, value, sizeof value);
        if (size >= 0) x51SetAttribute(to, names + position, value, (size_t)size);
    }
}

static int copyFile(const char *from, const char *to, uint32_t permissions) {
    int input = open(from, O_RDONLY), output, status = 0;
    if (input < 0) { perror(from); return 1; }
    output = open(to, O_WRONLY | O_CREAT | O_TRUNC, permissions);
    if (output < 0) { perror(to); close(input); return 1; }
    ssize_t count;
    while (!status && (count = read(input, buffer, sizeof buffer)) > 0) if (write(output, buffer, (size_t)count) != count) { perror(to); status = 1; }
    if (!status && count < 0) { perror(from); status = 1; }
    close(input);
    close(output);
    if (!status) copyAttributes(from, to);
    return status;
}

static int copyPath(const char *from, const char *to) {
    struct X51FileInformation source, target;
    int result = x51FileInformation(from, &source, !recurses);
    if (result < 0) { fprintf(stderr, "cp: %s: %s\n", from, strerror(-result)); return 1; }
    if (x51FileInformation(to, &target, 1) == 0 && target.node == source.node && target.layer == source.layer) { fprintf(stderr, "cp: %s and %s are the same\n", from, to); return 1; }
    if (source.kind == X51KindSymbolicLink) {
        char destination[X51_LONGEST_PATH];
        ssize_t length = readlink(from, destination, sizeof destination - 1);
        if (length < 0) { perror(from); return 1; }
        destination[length] = 0;
        if (symlink(destination, to) < 0) { perror(to); return 1; }
        return 0;
    }
    if (source.kind != X51KindDirectory) return copyFile(from, to, source.permissions);
    if (!recurses) { fprintf(stderr, "cp: %s is a directory\n", from); return 1; }
    // The names first: the copy may lie inside what is copied.
    DIR *directory = opendir(from);
    if (!directory) { perror(from); return 1; }
    char **names = NULL;
    size_t nameCount = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) { names = realloc(names, (nameCount + 1) * sizeof *names); names[nameCount++] = strdup(entry->d_name); }
    closedir(directory);
    if (mkdir(to, (int)source.permissions) < 0 && errno != EEXIST) { perror(to); return 1; }
    int status = 0;
    for (size_t index = 0; index < nameCount; index++) {
        char *inner = joined(from, names[index]), *copy = joined(to, names[index]);
        status |= copyPath(inner, copy);
        free(inner); free(copy); free(names[index]);
    }
    free(names);
    copyAttributes(from, to);
    return status;
}

int main(int count, char **arguments) {
    int first = 1, status = 0;
    if (count > 1 && strcmp(arguments[1], "-r") == 0) { recurses = 1; first = 2; }
    if (count - first < 2) { fprintf(stderr, "usage: cp [-r] from ... to\n"); return 2; }
    const char *to = arguments[count - 1];
    struct X51FileInformation target;
    int isDirectory = x51FileInformation(to, &target, 1) == 0 && target.kind == X51KindDirectory;
    if (count - first > 2 && !isDirectory) { fprintf(stderr, "cp: %s is not a directory\n", to); return 1; }
    for (int index = first; index < count - 1; index++) {
        const char *name = strrchr(arguments[index], '/');
        char *inside = joined(to, name ? name + 1 : arguments[index]);
        status |= copyPath(arguments[index], isDirectory ? inside : to);
        free(inside);
    }
    return status;
}
