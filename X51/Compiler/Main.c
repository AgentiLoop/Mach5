// The command cc: compiles C files and joins them, and object files, with the library.
#include "Compiler.h"
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef COMPILER_FOLDER
#define COMPILER_FOLDER "/System/Compiler"      // where the headers and the library are
#endif

static const char usage[] =
    "usage: cc [-c] [-driver] [-o OUTPUT] [-I FOLDER] [-D NAME[=VALUE]] FILE.c ... FILE.o ...\n"
    "  Makes a program out of the files, with the name of the first one unless -o says another.\n"
    "  -c  only makes an object file of each C file, to be joined later\n"
    "  -driver  makes a driver to load into the kernel, NAME.driver; Driver.h tells how to write one\n"
    "  -I  looks for headers there too, before those of X51\n"
    "  -D  defines a macro, as 1 if there is no value\n"
    "  --folder FOLDER  has the headers and the library, in place of " COMPILER_FOLDER "\n";

// MARK: - Help for the other files

#define CHUNK (1u << 20)
static char *chunk;
static size_t chunkLeft;

void *make(size_t byteCount) {
    byteCount = (byteCount + 15) / 16 * 16;
    if (byteCount > CHUNK / 4) {
        void *memory = calloc(1, byteCount);
        if (!memory) fail(NULL, "there is not enough memory");
        return memory;
    }
    if (byteCount > chunkLeft) {
        chunk = calloc(1, CHUNK);
        if (!chunk) fail(NULL, "there is not enough memory");
        chunkLeft = CHUNK;
    }
    void *memory = chunk;
    chunk += byteCount;
    chunkLeft -= byteCount;
    return memory;
}

char *makeText(const char *text, size_t length) {
    char *copy = make(length + 1);
    memcpy(copy, text, length);
    return copy;
}

void *withRoom(void *items, uint32_t count, uint32_t *capacity, size_t itemSize) {
    if (count < *capacity) return items;
    uint32_t larger = *capacity ? *capacity * 2 : 8;
    void *copy = make(larger * itemSize);
    if (count) memcpy(copy, items, count * itemSize);
    *capacity = larger;
    return copy;
}

uint8_t *readWholeFile(const char *path, size_t *byteCount) {
    FILE *file = fopen(path, "r");
    if (!file) return NULL;
    size_t size = 0, capacity = 65536;
    uint8_t *bytes = malloc(capacity);
    for (;;) {
        if (!bytes) fail(NULL, "there is not enough memory");
        size_t count = fread(bytes + size, 1, capacity - size - 1, file);
        size += count;
        if (count == 0) break;
        if (size == capacity - 1) bytes = realloc(bytes, capacity *= 2);
    }
    int isUnreadable = ferror(file);
    fclose(file);
    bytes[size] = 0;
    *byteCount = size;
    return isUnreadable ? NULL : bytes;
}

static void say(const Token *token, const char *kind, const char *format, va_list arguments) {
    char text[1024];
    vsnprintf(text, sizeof text, format, arguments);
    if (token) fprintf(stderr, "%s:%u: %s%s\n", token->file->name, token->line, kind, text); else fprintf(stderr, "cc: %s%s\n", kind, text);
}

void fail(const Token *token, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    say(token, "", format, arguments);
    va_end(arguments);
    exit(1);
}

void warn(const Token *token, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    say(token, "warning: ", format, arguments);
    va_end(arguments);
}

// MARK: - The command

static int endsWith(const char *text, const char *ending) {
    size_t length = strlen(text), endingLength = strlen(ending);
    return length > endingLength && strcmp(text + length - endingLength, ending) == 0;
}

static char *joined(const char *left, const char *right) {
    size_t length = strlen(left) + strlen(right) + 1;
    char *text = make(length);
    snprintf(text, length, "%s%s", left, right);
    return text;
}

// The file's name with another ending, in the current directory.
static char *namedAfter(const char *path, const char *ending) {
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path, *dot = strrchr(name, '.');
    return joined(makeText(name, dot ? (size_t)(dot - name) : strlen(name)), ending);
}

static void addObject(ObjectFile *object, ObjectFile ***last) { **last = object; *last = &object->next; }

static int compareNames(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

static void addLibrary(const char *folder, ObjectFile ***last) {
    char *path = joined(folder, "/Library/");
    DIR *directory = opendir(path);
    if (!directory) fail(NULL, "there is no library in %s", path);
    // In the order of their names, so that the same files always make the same program.
    char **names = NULL;
    uint32_t count = 0, capacity = 0;
    for (const struct dirent *entry; (entry = readdir(directory));) {
        if (!endsWith(entry->d_name, ".o")) continue;
        names = withRoom(names, count, &capacity, sizeof *names);
        names[count++] = joined(path, entry->d_name);
    }
    closedir(directory);
    qsort(names, count, sizeof *names, compareNames);
    for (uint32_t index = 0; index < count; index++) addObject(readObject(names[index]), last);
}

int main(int count, char **arguments) {
    const char *output = NULL, *folder = COMPILER_FOLDER, **files = make((size_t)count * sizeof *files);
    int onlyCompiles = 0, makesDriver = 0, fileCount = 0;
    for (int index = 1; index < count; index++) {
        const char *argument = arguments[index];
        if (argument[0] != '-' || !argument[1]) { files[fileCount++] = argument; continue; }
        if (strcmp(argument, "-c") == 0) { onlyCompiles = 1; continue; }
        if (strcmp(argument, "-driver") == 0) { makesDriver = avoidsFloatingPoint = 1; continue; }
        const char *value = argument[2] && argument[1] != '-' ? argument + 2 : index + 1 < count ? arguments[++index] : NULL;
        if (!value) { fputs(usage, stderr); return 2; }
        if (strcmp(argument, "--folder") == 0) folder = value;
        else if (argument[1] == 'o') output = value;
        else if (argument[1] == 'I') addHeaderFolder(value);
        else if (argument[1] == 'D') defineMacro(value);
        else { fputs(usage, stderr); return 2; }
    }
    if (fileCount == 0) { fputs(usage, stderr); return 2; }
    if (onlyCompiles && output && fileCount > 1) fail(NULL, "-o can name only one object file");
    addHeaderFolder(joined(folder, "/Headers"));

    ObjectFile *objects = NULL, **last = &objects;
    for (int index = 0; index < fileCount; index++) {
        const char *path = files[index];
        if (endsWith(path, ".o")) { if (!onlyCompiles) addObject(readObject(path), &last); continue; }
        if (!endsWith(path, ".c")) fail(NULL, "%s is neither a .c nor a .o file", path);
        if (index) forgetMacros();
        ObjectFile *object = makeObject(path);
        parseFile(tokensOfFile(path), object);
        if (onlyCompiles) writeObject(object, output ? output : namedAfter(path, ".o")); else addObject(object, &last);
    }
    if (onlyCompiles) return 0;
    if (makesDriver) { linkDriver(objects, output ? output : namedAfter(files[0], ".driver")); return 0; }
    addLibrary(folder, &last);
    linkProgram(objects, output ? output : namedAfter(files[0], ""));
    return 0;
}
