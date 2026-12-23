// Copying and removing files and directories whole.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "Toolkit.h"

void copyFileAttributes(const char *from, const char *to) {
    static char names[4096], value[4096];
    int length = x51ListAttributes(from, names, sizeof names);
    for (int position = 0; position < length; position += (int)strlen(names + position) + 1) {
        int size = x51GetAttribute(from, names + position, value, sizeof value);
        if (size >= 0) x51SetAttribute(to, names + position, value, (size_t)size);
    }
}

static int copyContents(const char *from, const char *to, uint32_t permissions) {
    static char buffer[65536];
    int input = open(from, O_RDONLY), status = 0;
    if (input < 0) return -errno;
    int output = open(to, O_WRONLY | O_CREAT | O_EXCL, permissions | 0200);
    if (output < 0) { status = -errno; close(input); return status; }
    ssize_t count;
    while (status == 0 && (count = read(input, buffer, sizeof buffer)) != 0) {
        if (count < 0) { status = -errno; break; }
        ssize_t written = write(output, buffer, (size_t)count);
        if (written != count) status = written < 0 ? -errno : -X51ErrorNoSpace;
    }
    close(input);
    close(output);
    return status;
}

// Calls `visit` with the path of everything in a directory, whose names are read first.
static int visitDirectory(const char *path, int (*visit)(const char *inner, const char *name, const char *context), const char *context) {
    DIR *directory = opendir(path);
    char **names = NULL;
    int count = 0, status = 0;
    struct dirent *entry;
    if (!directory) return -errno;
    while ((entry = readdir(directory))) {
        char **grown = realloc(names, (size_t)(count + 1) * sizeof *names), *name = grown ? strdup(entry->d_name) : NULL;
        if (grown) names = grown;
        if (!name) { status = -X51ErrorOutOfMemory; break; }
        names[count++] = name;
    }
    closedir(directory);
    for (int index = 0; index < count; index++) {
        size_t length = strlen(path) + strlen(names[index]) + 2;
        char *inner = status == 0 ? malloc(length) : NULL;
        if (inner) {
            snprintf(inner, length, "%s/%s", path, names[index]);
            status = visit(inner, names[index], context);
            free(inner);
        } else if (status == 0) {
            status = -X51ErrorOutOfMemory;
        }
        free(names[index]);
    }
    free(names);
    return status;
}

static int copyInto(const char *inner, const char *name, const char *directory) {
    size_t length = strlen(directory) + strlen(name) + 2;
    char *copy = malloc(length);
    if (!copy) return -X51ErrorOutOfMemory;
    snprintf(copy, length, "%s/%s", directory, name);
    int status = copyTree(inner, copy);
    free(copy);
    return status;
}

int copyTree(const char *from, const char *to) {
    struct X51FileInformation source;
    int status = x51FileInformation(from, &source, 0);
    if (status < 0) return status;
    if (source.kind == X51KindSymbolicLink) {
        char target[X51_LONGEST_PATH];
        ssize_t length = readlink(from, target, sizeof target - 1);
        if (length < 0) return -errno;
        target[length] = 0;
        return symlink(target, to) < 0 ? -errno : 0;
    }
    if (source.kind == X51KindDirectory) {
        if (mkdir(to, (int)source.permissions | 0700) < 0) return -errno;
        status = visitDirectory(from, copyInto, to);
    } else if (source.kind == X51KindFile) {
        status = copyContents(from, to, source.permissions);
    } else {
        return -X51ErrorNotSupported;
    }
    if (status < 0) return status;
    copyFileAttributes(from, to);
    x51SetModifiedTime(to, source.modifiedTime);
    chmod(to, (int)source.permissions);
    return 0;
}

static int removeInner(const char *inner, const char *name, const char *context) { return removeTree(inner); }

int removeTree(const char *path) {
    struct X51FileInformation information;
    int status = x51FileInformation(path, &information, 0);
    if (status < 0) return status;
    if (information.kind == X51KindDirectory) {
        status = visitDirectory(path, removeInner, NULL);
        if (status < 0) return status;
        return rmdir(path) < 0 ? -errno : 0;
    }
    return unlink(path) < 0 ? -errno : 0;
}

int bringVersionBack(const char *version, const char *path) {
    static char unfinished[X51_LONGEST_PATH];
    struct X51FileInformation now;
    snprintf(unfinished, sizeof unfinished, "%s", path);
    for (char *slash = strchr(unfinished + 1, '/'); slash; slash = strchr(slash + 1, '/')) { *slash = 0; mkdir(unfinished, 0777); *slash = '/'; }
    char *name = strrchr(unfinished, '/') + 1;
    strlcpy(name, ".unfinished version", (size_t)(unfinished + sizeof unfinished - name));
    int isThere = x51FileInformation(path, &now, 0) == 0;
    if (isThere && now.kind != X51KindFile) return -X51ErrorExists;
    unlink(unfinished);
    int status = copyTree(version, unfinished);
    if (status == 0 && isThere) { copyFileAttributes(path, unfinished); chmod(unfinished, (int)now.permissions); }
    if (status == 0) status = x51SetModifiedTime(unfinished, (uint32_t)time(NULL));
    if (status == 0 && rename(unfinished, path) < 0) status = -errno;
    if (status < 0) unlink(unfinished);
    return status;
}
