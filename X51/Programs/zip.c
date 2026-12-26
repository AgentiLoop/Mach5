// zip: makes an archive of files and folders, with all that is in them, or adds them to one. A file
// of the same name in it is replaced.
//   zip [-q] [-0 ... -9] ARCHIVE.zip FILE...     -0: not packed, only put together; -9: as small as it gets
//   zip -b [-d FOLDER] FILE...                   as Files does it: a new archive beside the first of them, or in the
//                                                folder, under a name that is free; says which
// The archive is only there under its name once it is whole.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Archive.h"
#include "X51.h"

typedef struct { char *path, *name; struct X51FileInformation information; int isAgain; } Item;

static Item *items;
static int itemCount;
static int isQuiet, isBeside, effort = 6, result;
static char unfinished[X51_LONGEST_PATH];
static struct X51FileInformation oldArchive;    // which must not go into itself

static void giveUp(const char *what, const char *why) {
    if (unfinished[0]) unlink(unfinished);
    fprintf(stderr, "zip: %s: %s\n", what, why);
    exit(1);
}
static void giveUpFor(const char *what, int problem) {
    giveUp(what, problem == ArchiveFailedToRead || problem == ArchiveFailedToWrite ? strerror(errno) : archiveProblemText(problem));
}
static void complain(const char *what, const char *why) { fprintf(stderr, "zip: %s: %s\n", what, why); result = 1; }

static void stop(int number) {
    if (unfinished[0]) unlink(unfinished);
    _exit(128 + number);
}

static char *joined(const char *left, const char *right, const char *end) {
    size_t length = strlen(left) + strlen(right) + strlen(end) + 1;
    char *text = malloc(length);
    if (!text) giveUp(left, strerror(ENOMEM));
    snprintf(text, length, "%s%s%s", left, right, end);
    return text;
}

static int compareTexts(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

// Both texts are this function's own from now on.
static void addItem(char *path, char *name) {
    struct X51FileInformation information;
    int status = x51FileInformation(path, &information, 0);
    if (status < 0) { complain(path, strerror(-status)); free(path); free(name); return; }
    if (information.kind != X51KindFile && information.kind != X51KindDirectory && information.kind != X51KindSymbolicLink) { complain(path, "neither a file nor a folder"); free(path); free(name); return; }
    if (oldArchive.node && information.node == oldArchive.node && information.layer == oldArchive.layer) { free(path); free(name); return; }
    int isFolder = information.kind == X51KindDirectory;
    if (name[0]) {
        if (itemCount % 256 == 0) {
            items = realloc(items, (size_t)(itemCount + 256) * sizeof *items);
            if (!items) giveUp(path, strerror(ENOMEM));
        }
        items[itemCount++] = (Item){ path, isFolder ? joined(name, "/", "") : name, information, 0 };
    }
    if (!isFolder) return;
    DIR *directory = opendir(path);
    if (!directory) { complain(path, strerror(errno)); return; }
    char **names = NULL;
    int count = 0;
    for (struct dirent *entry; (entry = readdir(directory));) {
        if (count % 64 == 0) names = realloc(names, (size_t)(count + 64) * sizeof *names);
        if (!names || !(names[count++] = strdup(entry->d_name))) giveUp(path, strerror(ENOMEM));
    }
    closedir(directory);
    if (count) qsort(names, (size_t)count, sizeof *names, compareTexts);
    for (int index = 0; index < count; index++) {
        addItem(joined(path, strcmp(path, "/") ? "/" : "", names[index]), name[0] ? joined(name, "/", names[index]) : strdup(names[index]));
        free(names[index]);
    }
    free(names);
}

// What a file is called in the archive: its path as it was given, but never one that leads out of where the archive is
// unpacked. Beside the archive it is only the last name.
static char *nameFor(const char *path) {
    char *name = calloc(strlen(path) + 1, 1);
    if (!name) giveUp(path, strerror(ENOMEM));
    for (const char *part = path; *part;) {
        size_t length = strcspn(part, "/");
        int isUp = length == 2 && part[0] == '.' && part[1] == '.';
        if (isUp || isBeside) { if (isUp || length) name[0] = 0; }      // what comes before ".." is another place
        if (length && !isUp && !(length == 1 && part[0] == '.')) {
            size_t before = strlen(name);
            if (before) name[before++] = '/';
            memcpy(name + before, part, length);
            name[before + length] = 0;
        }
        part += length;
        part += *part == '/';
    }
    return name;
}

static int compareItems(const void *left, const void *right) {
    const Item *first = *(const Item *const *)left, *second = *(const Item *const *)right;
    int order = strcmp(first->name, second->name);
    return order ? order : first < second ? -1 : first > second;
}
static int hasName(const Item *const *sorted, const char *name) {
    int from = 0, to = itemCount;
    while (from < to) {
        int middle = (from + to) / 2, order = strcmp(name, sorted[middle]->name);
        if (!order) return 1;
        if (order < 0) to = middle; else from = middle + 1;
    }
    return 0;
}

static uint32_t modeOf(const struct X51FileInformation *information) {
    uint32_t kind = information->kind == X51KindDirectory ? ARCHIVE_FOLDER : information->kind == X51KindSymbolicLink ? ARCHIVE_LINK : 0100000u;
    return kind | (information->permissions & 0777);
}

static void addToNew(NewArchive *archive, const Item *item) {
    ArchiveEntry about = { .name = item->name, .mode = modeOf(&item->information), .moment = archiveMoment((long)item->information.modifiedTime) };
    int problem = 0;
    if (item->information.kind == X51KindDirectory) problem = addSmallToArchive(archive, &about, "", 0);
    else if (item->information.kind == X51KindSymbolicLink) {
        char target[X51_LONGEST_PATH];
        ssize_t length = readlink(item->path, target, sizeof target);
        if (length < 0) { complain(item->path, strerror(errno)); return; }
        problem = addSmallToArchive(archive, &about, target, (uint32_t)length);
    } else {
        int file = open(item->path, O_RDONLY | O_CLOEXEC);
        if (file < 0) { complain(item->path, strerror(errno)); return; }
        problem = addToArchive(archive, &about, file, effort);
        close(file);
    }
    if (problem) giveUpFor(item->path, problem);
    if (!isQuiet) printf("%s\n", item->name);
}

static void writeArchive(const char *path) {
    const char *slash = strrchr(path, '/');
    const Item **sorted = malloc((size_t)itemCount * sizeof *sorted + 1);
    NewArchive archive;
    if (!sorted) giveUp(path, strerror(ENOMEM));
    for (int index = 0; index < itemCount; index++) sorted[index] = &items[index];
    if (itemCount) qsort(sorted, (size_t)itemCount, sizeof *sorted, compareItems);
    for (int index = 1; index < itemCount; index++) if (strcmp(sorted[index]->name, sorted[index - 1]->name) == 0) {
        if (strcmp(sorted[index]->path, sorted[index - 1]->path) && sorted[index]->information.node != sorted[index - 1]->information.node) complain(sorted[index]->path, "another one has that name in the archive already");
        items[sorted[index] - items].isAgain = 1;
    }
    snprintf(unfinished, sizeof unfinished, "%.*s.unfinished %d.zip", slash ? (int)(slash - path + 1) : 0, path, (int)getpid());
    int file = open(unfinished, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (file < 0) { int error = errno; unfinished[0] = 0; giveUp(path, strerror(error)); }
    beginArchive(&archive, file);
    if (oldArchive.node) {
        Archive old;
        int descriptor = open(path, O_RDONLY | O_CLOEXEC);
        if (descriptor < 0) giveUp(path, strerror(errno));
        int problem = openArchive(&old, descriptor);
        for (int index = 0; !problem && index < old.entryCount; index++) {
            if (!hasName(sorted, old.entries[index].name)) problem = copyToArchive(&archive, &old, &old.entries[index]);
        }
        if (problem) giveUpFor(path, problem);
        closeArchive(&old);
        close(descriptor);
    }
    for (int index = 0; index < itemCount; index++) if (!items[index].isAgain) addToNew(&archive, &items[index]);
    int problem = archive.entryCount ? finishArchive(&archive) : ArchiveIsFine;
    if (!archive.entryCount) giveUp(path, "there is nothing to put into it");
    if (problem) giveUpFor(path, problem);
    forgetNewArchive(&archive);
    free(sorted);
    if (close(file) < 0) giveUp(path, strerror(errno));
}

// "Letters.zip", "Letters 2.zip"... in the folder.
static char *freeName(const char *folder, const char *stem) {
    char number[16] = "";
    for (int tried = 2;; tried++) {
        struct X51FileInformation information;
        char *start = joined(folder, "/", ""), *name = malloc(strlen(start) + 140);
        if (!name) giveUp(folder, strerror(ENOMEM));
        snprintf(name, strlen(start) + 140, "%s%.90s%s.zip", start, stem, number);
        free(start);
        if (x51FileInformation(name, &information, 0) == -X51ErrorNotFound) return name;
        if (tried == 10000) giveUp(name, strerror(EEXIST));
        free(name);
        snprintf(number, sizeof number, " %d", tried);
    }
}

int main(int count, char **arguments) {
    const char *folder = NULL;
    int first = 1;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        if (strcmp(arguments[first], "--") == 0) { first++; break; }
        if (strcmp(arguments[first], "-d") == 0 && first + 1 < count) { folder = arguments[++first]; continue; }
        for (const char *letter = arguments[first] + 1; *letter; letter++) {
            if (*letter >= '0' && *letter <= '9') effort = *letter - '0';
            else if (*letter == 'q') isQuiet = 1;
            else if (*letter == 'b') isBeside = 1;
            else if (*letter != 'r') first = count;         // -r: folders are always whole here
        }
    }
    if (count - first < (isBeside ? 1 : 2) || (folder && !isBeside)) { fprintf(stderr, "usage: zip [-q] [-0 ... -9] archive.zip file ...\n       zip -b [-d folder] file ...\n"); return 2; }
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    signal(SIGHUP, stop);
    char *path;
    if (isBeside) {
        const char *slash = strrchr(arguments[first], '/');
        char *beside = slash ? strndup(arguments[first], slash == arguments[first] ? 1 : (size_t)(slash - arguments[first])) : strdup("."), *name = nameFor(arguments[first]);
        if (!beside) giveUp(arguments[first], strerror(ENOMEM));
        isQuiet = 1;
        path = freeName(folder ? folder : beside, count - first == 1 && name[0] ? name : "Archive");
        free(beside);
        free(name);
    } else {
        path = arguments[first++];
        int status = x51FileInformation(path, &oldArchive, 1);
        if (status < 0 && status != -X51ErrorNotFound) giveUp(path, strerror(-status));
        if (status == 0 && oldArchive.kind != X51KindFile) giveUp(path, "there is something else of that name");
        if (status < 0) oldArchive.node = 0;
    }
    for (int index = first; index < count; index++) addItem(strdup(arguments[index]), nameFor(arguments[index]));
    // An archive with something missing is made all the same where it was asked for by name; beside the files nobody would notice.
    if (isBeside && result) return 1;
    writeArchive(path);
    if (isBeside && result) giveUp(path, "not made");
    if (oldArchive.node) chmod(unfinished, (int)oldArchive.permissions);
    if (rename(unfinished, path) < 0) giveUp(path, strerror(errno));
    if (isBeside) printf("%s\n", path);
    return result;
}
