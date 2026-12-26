// unzip: takes files out of an archive.
//   unzip [-q] [-o] [-d FOLDER] ARCHIVE.zip [NAME...]    into this folder or that one, all or those named, folders with
//                                                        all that is in them. -o: also over files that are there
//   unzip -l ARCHIVE.zip                                 what is in it
//   unzip -t ARCHIVE.zip                                 whether all of it is right
//   unzip -b [-d FOLDER] ARCHIVE.zip                     as Files does it: beside the archive, or in the folder, under a
//                                                        name that is free; says which. All of it or nothing
// Nothing is ever put outside of the folder, whatever the names in the archive are, or through a link.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "Archive.h"
#include "Toolkit.h"
#include "X51.h"

static Archive archive;
static const char *archivePath;
static int isQuiet, isOver, result;
static volatile int isStopped;
static char unfinished[X51_LONGEST_PATH];       // a file on its way

static void stop(int number) { isStopped = number; }

static const char *reasonOf(int problem) { return problem == ArchiveFailedToRead || problem == ArchiveFailedToWrite ? strerror(errno) : archiveProblemText(problem); }
static int complain(const char *what, const char *why) { fprintf(stderr, "unzip: %s: %s\n", what, why); result = 1; return 0; }

// What a Mac puts beside files for itself.
static int isMacsOwn(const char *name) { return strncmp(name, "__MACOSX/", 9) == 0; }

// The entry's path in the folder. 0: the name leads elsewhere, or is no name.
static int findPath(const char *folder, const char *name, char path[X51_LONGEST_PATH]) {
    size_t length = strlcpy(path, folder, X51_LONGEST_PATH);
    int partCount = 0;
    if (name[0] == '/') return 0;
    while (*name) {
        size_t part = strcspn(name, "/");
        if (part == 2 && name[0] == '.' && name[1] == '.') return 0;
        if (part && !(part == 1 && name[0] == '.')) {
            if (length + part + 2 > X51_LONGEST_PATH) return 0;
            path[length++] = '/';
            memcpy(path + length, name, part);
            length += part;
            path[length] = 0;
            partCount++;
        }
        name += part;
        name += *name == '/';
    }
    return partCount > 0;
}

// Makes the folders that lead to a path in `folder`. Every one must be a real one: a link could lead anywhere.
static int makeFolders(char *path, size_t folderLength, int withLast) {
    for (char *slash = path + folderLength;; slash++) {
        slash = strchr(slash + 1, '/');
        if (!slash && !withLast) return 1;
        if (slash) *slash = 0;
        struct X51FileInformation information;
        int status = x51FileInformation(path, &information, 0), isMade = 1;
        if (status == 0 && information.kind != X51KindDirectory) isMade = complain(path, information.kind == X51KindSymbolicLink ? "it is a link, which nothing is put through" : "it is in the way of a folder");
        else if (status < 0 && mkdir(path, 0777) < 0) isMade = complain(path, strerror(errno));
        if (slash) *slash = '/';
        if (!isMade || !slash) return isMade;
        slash--;
    }
}

static int putInFile(void *context, const uint8_t *bytes, size_t byteCount) {
    int file = *(int *)context;
    if (isStopped) return ArchiveWasStopped;
    for (ssize_t count; byteCount; bytes += count, byteCount -= (size_t)count) if ((count = write(file, bytes, byteCount)) <= 0) return ArchiveFailedToWrite;
    return ArchiveIsFine;
}
static int putNowhere(void *context, const uint8_t *bytes, size_t byteCount) { return isStopped ? ArchiveWasStopped : ArchiveIsFine; }

static void setAsItWas(const char *path, const ArchiveEntry *entry) {
    if (entry->mode & 0777) chmod(path, (int)(entry->mode & 0777) | (isArchiveFolder(entry) ? 0700 : 0));    // a folder nobody could change could not be moved either
    x51SetModifiedTime(path, (uint32_t)timeOfMoment(entry->moment));
}

// Beside its place first, so that there is never half a file under its name, nor another one written through a link.
static int takeFile(const ArchiveEntry *entry, const char *path) {
    snprintf(unfinished, sizeof unfinished, "%.*s/.unfinished %d", (int)(strrchr(path, '/') - path), path, (int)getpid());
    int file = open(unfinished, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (file < 0) return complain(entry->name, strerror(errno));
    int problem = takeFromArchive(&archive, entry, putInFile, &file);
    const char *reason = problem ? reasonOf(problem) : NULL;
    if (close(file) < 0 && !reason) reason = strerror(errno);
    if (!reason) { setAsItWas(unfinished, entry); if (rename(unfinished, path) < 0) reason = strerror(errno); }
    if (reason) unlink(unfinished);
    unfinished[0] = 0;
    return reason ? complain(entry->name, reason) : 1;
}

static int takeLink(const ArchiveEntry *entry, const char *path, int isThere) {
    char target[X51_LONGEST_PATH];
    if (!entry->size || entry->size >= sizeof target) return complain(entry->name, "it is a link to nowhere");
    int problem = takeIntoMemory(&archive, entry, (uint8_t *)target);
    if (problem) return complain(entry->name, reasonOf(problem));
    target[entry->size] = 0;
    if ((isThere && unlink(path) < 0) || symlink(target, path) < 0) return complain(entry->name, strerror(errno));
    return 1;
}

static int isLink(const ArchiveEntry *entry) { return (entry->mode & ARCHIVE_KIND) == ARCHIVE_LINK; }

static void takeOne(const ArchiveEntry *entry, const char *folder) {
    char path[X51_LONGEST_PATH];
    struct X51FileInformation there;
    int isFolder = isArchiveFolder(entry), isTaken;
    if (!findPath(folder, entry->name, path)) { complain(entry->name, "that is no name in this folder"); return; }
    if (!makeFolders(path, strlen(folder), isFolder)) return;
    if (isFolder) isTaken = 1;
    else {
        int isThere = x51FileInformation(path, &there, 0) == 0;
        if (isThere && there.kind == X51KindDirectory) { complain(entry->name, "there is a folder of that name"); return; }
        if (isThere && !isOver) { complain(entry->name, "it is there already; -o would replace it"); return; }
        isTaken = isLink(entry) ? takeLink(entry, path, isThere) : takeFile(entry, path);
    }
    if (isTaken && !isQuiet) printf("%s\n", entry->name);
}

static int isWanted(const ArchiveEntry *entry, char *const *names, int nameCount) {
    if (isMacsOwn(entry->name)) return 0;
    for (int index = 0; index < nameCount; index++) {
        size_t length = strlen(names[index]);
        while (length && names[index][length - 1] == '/') length--;
        if (length && strncmp(entry->name, names[index], length) == 0 && (!entry->name[length] || entry->name[length] == '/')) return 1;
    }
    return !nameCount;
}

// Links last, so that no file could go through one of them; then the folders get their permissions, which might forbid
// putting anything in them, and their times, which that would change.
static void takeAll(const char *folder, char *const *names, int nameCount) {
    int wantedCount = 0;
    for (int takesLinks = 0; takesLinks < 2; takesLinks++) for (int index = 0; index < archive.entryCount && !isStopped; index++) {
        const ArchiveEntry *entry = &archive.entries[index];
        if (isLink(entry) != takesLinks || !isWanted(entry, names, nameCount)) continue;
        wantedCount++;
        takeOne(entry, folder);
    }
    for (int index = archive.entryCount - 1; index >= 0; index--) {
        const ArchiveEntry *entry = &archive.entries[index];
        char path[X51_LONGEST_PATH];
        struct X51FileInformation there;
        if (!isArchiveFolder(entry) || !isWanted(entry, names, nameCount) || !findPath(folder, entry->name, path)) continue;
        if (x51FileInformation(path, &there, 0) == 0 && there.kind == X51KindDirectory) setAsItWas(path, entry);
    }
    if (nameCount && !wantedCount) complain(names[0], "there is nothing of that name in it");
}

static void list(void) {
    unsigned long all = 0, packed = 0;
    printf("      Size    Packed  Changed           Name\n");
    for (int index = 0; index < archive.entryCount; index++) {
        const ArchiveEntry *entry = &archive.entries[index];
        char text[32];
        time_t changed = (time_t)timeOfMoment(entry->moment);
        strftime(text, sizeof text, "%Y-%m-%d %H:%M", localtime(&changed));
        printf("%10u%10u  %s  %s%s\n", (unsigned)entry->size, (unsigned)entry->packedSize, text, entry->name, entry->flags & 1 ? " (needs a password)" : "");
        all += entry->size;
        packed += entry->packedSize;
    }
    printf("%10lu%10lu  %d in all\n", all, packed, archive.entryCount);
}

static void test(void) {
    int rightCount = 0;
    for (int index = 0; index < archive.entryCount && !isStopped; index++) {
        int problem = takeFromArchive(&archive, &archive.entries[index], putNowhere, NULL);
        if (problem) complain(archive.entries[index].name, reasonOf(problem)); else rightCount++;
    }
    printf("%d of %d are right\n", rightCount, archive.entryCount);
}

// MARK: Beside the archive

static void joinFree(char path[X51_LONGEST_PATH], const char *folder, const char *name) {
    const char *dot = strrchr(name, '.');
    struct X51FileInformation there;
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    snprintf(path, X51_LONGEST_PATH, "%s/%s", folder, name);
    for (int number = 2; x51FileInformation(path, &there, 0) == 0; number++) snprintf(path, X51_LONGEST_PATH, "%s/%.*s %d%.20s", folder, stem > 90 ? 90 : stem, name, number, name + stem);
}

// What all of it is in, if that is one thing: then that is what comes out, and else a folder with the archive's name.
static int findOnlyName(char only[X51_LONGEST_PATH]) {
    only[0] = 0;
    for (int index = 0; index < archive.entryCount; index++) {
        char path[X51_LONGEST_PATH];
        if (isMacsOwn(archive.entries[index].name)) continue;
        if (!findPath("", archive.entries[index].name, path)) return 0;
        path[1 + strcspn(path + 1, "/")] = 0;
        if (only[0] && strcmp(only, path + 1)) return 0;
        strlcpy(only, path + 1, X51_LONGEST_PATH);
    }
    return only[0] && only[0] != '.';       // names with a dot are kept out of sight
}

static int takeBeside(const char *folder) {
    static char inside[X51_LONGEST_PATH], from[X51_LONGEST_PATH], path[X51_LONGEST_PATH], name[X51_LONGEST_PATH], only[X51_LONGEST_PATH];
    const char *slash = strrchr(archivePath, '/');
    int isOne = findOnlyName(only);
    strlcpy(name, slash ? slash + 1 : archivePath, sizeof name);
    size_t length = strlen(name);
    if (length > 4 && strcasecmp(name + length - 4, ".zip") == 0) name[length - 4] = 0;
    snprintf(inside, sizeof inside, "%s/.unfinished %d", folder, (int)getpid());
    if (mkdir(inside, 0777) < 0) return complain(folder, strerror(errno));
    takeAll(inside, NULL, 0);
    if (isStopped) complain(archivePath, archiveProblemText(ArchiveWasStopped));
    if (!result) {
        joinFree(path, folder, isOne ? only : name);
        snprintf(from, sizeof from, "%s/%s", inside, only);
        if (rename(isOne ? from : inside, path) < 0) complain(path, strerror(errno));
    }
    struct X51FileInformation there;
    if (x51FileInformation(inside, &there, 0) == 0) removeTree(inside);
    if (!result) printf("%s\n", path);
    return !result;
}

int main(int count, char **arguments) {
    const char *folder = NULL;
    char what = 'x';
    int first = 1;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        if (strcmp(arguments[first], "--") == 0) { first++; break; }
        if (strcmp(arguments[first], "-d") == 0 && first + 1 < count) { folder = arguments[++first]; continue; }
        for (const char *letter = arguments[first] + 1; *letter; letter++) {
            if (*letter == 'q') isQuiet = 1;
            else if (*letter == 'o') isOver = 1;
            else if (*letter == 'l' || *letter == 't' || *letter == 'b') what = *letter;
            else first = count;
        }
    }
    if (count - first < 1 || (what != 'x' && count - first > 1)) { fprintf(stderr, "usage: unzip [-q] [-o] [-d folder] archive.zip [name ...]\n       unzip -l | -t archive.zip\n       unzip -b [-d folder] archive.zip\n"); return 2; }
    archivePath = arguments[first++];
    int file = open(archivePath, O_RDONLY | O_CLOEXEC);
    if (file < 0) { complain(archivePath, strerror(errno)); return 1; }
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    signal(SIGHUP, stop);
    int problem = openArchive(&archive, file);
    if (problem) complain(archivePath, reasonOf(problem));
    if (problem && (what == 'b' || !archive.entryCount)) return 1;
    if (what == 'l') list();
    else if (what == 't') test();
    else if (what == 'b') {
        const char *slash = strrchr(archivePath, '/');
        char *beside = slash ? strndup(archivePath, (size_t)(slash - archivePath)) : strdup(".");
        isQuiet = 1;
        if (beside) takeBeside(folder ? folder : slash == archivePath ? "" : beside);
        free(beside);
    } else {
        struct X51FileInformation there;
        char *made = strdup(folder ? folder : ".");
        for (size_t length = made ? strlen(made) : 0; length > 1 && made[length - 1] == '/';) made[--length] = 0;
        if (!made || (x51FileInformation(made, &there, 1) < 0 && mkdir(made, 0777) < 0)) { complain(folder, strerror(errno)); return 1; }
        takeAll(strcmp(made, "/") ? made : "", arguments + first, count - first);
        free(made);
    }
    closeArchive(&archive);
    close(file);
    return isStopped ? 128 + isStopped : result;
}
