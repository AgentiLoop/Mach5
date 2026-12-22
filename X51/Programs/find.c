// find: every path below others; -name pattern and -type f, d or l choose among them.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "X51.h"

static const char *namePattern;
static uint32_t wantedKind;

static int nameMatches(const char *pattern, const char *name) {
    for (; *pattern; pattern++, name++) {
        if (*pattern == '*') { do if (nameMatches(pattern + 1, name)) return 1; while (*name++); return 0; }
        if (!*name || (*pattern != '?' && *pattern != *name)) return 0;
    }
    return !*name;
}

static int visit(const char *path, uint32_t kind) {
    const char *slash = strrchr(path, '/'), *name = slash && slash[1] ? slash + 1 : path;
    if ((!wantedKind || kind == wantedKind) && (!namePattern || nameMatches(namePattern, name))) puts(path);
    if (kind != X51KindDirectory) return 0;
    DIR *directory = opendir(path);
    if (!directory) { perror(path); return 1; }
    int status = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        size_t length = strlen(path) + strlen(entry->d_name) + 2;
        char *inner = malloc(length);
        snprintf(inner, length, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", entry->d_name);
        status |= visit(inner, entry->d_type);
        free(inner);
    }
    closedir(directory);
    return status;
}

int main(int count, char **arguments) {
    int pathCount = 0, status = 0;
    while (1 + pathCount < count && arguments[1 + pathCount][0] != '-') pathCount++;
    for (int index = 1 + pathCount; index < count; index += 2) {
        if (index + 1 < count && strcmp(arguments[index], "-name") == 0) namePattern = arguments[index + 1];
        else if (index + 1 < count && strcmp(arguments[index], "-type") == 0) wantedKind = arguments[index + 1][0] == 'f' ? X51KindFile : arguments[index + 1][0] == 'd' ? X51KindDirectory : X51KindSymbolicLink;
        else { fprintf(stderr, "usage: find [path ...] [-name pattern] [-type f|d|l]\n"); return 2; }
    }
    for (int index = 0; index < (pathCount ? pathCount : 1); index++) {
        const char *path = pathCount ? arguments[1 + index] : ".";
        struct X51FileInformation information;
        int result = x51FileInformation(path, &information, 0);
        if (result < 0) { fprintf(stderr, "find: %s: %s\n", path, strerror(-result)); status = 1; continue; }
        status |= visit(path, information.kind);
    }
    return status;
}
