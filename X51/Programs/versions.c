// versions: what a file held before, kept each time one in /Home is changed or removed.
// versions file lists them, the newest first; versions folder tells which files in it have any,
// also those that are gone. show prints one, back brings one back, forget lets all of them go.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "Toolkit.h"

static struct X51FileVersion versions[X51_MOST_VERSIONS];
static char path[X51_LONGEST_PATH];

// The whole path of a file that may be gone, and its folder too.
static void findWholePath(const char *given) {
    static char folder[X51_LONGEST_PATH], current[X51_LONGEST_PATH];
    struct X51FileInformation information;
    if (x51FileInformation(given, &information, 1) == 0 && information.kind == X51KindDirectory) {
        if (chdir(given) == 0 && getcwd(path, sizeof path)) return;
    }
    const char *slash = strrchr(given, '/'), *name = slash ? slash + 1 : given;
    if (!getcwd(current, sizeof current)) current[0] = 0;
    snprintf(folder, sizeof folder, "%.*s", slash ? (int)(slash - given + 1) : 1, slash ? given : ".");
    if (chdir(folder) == 0 && getcwd(folder, sizeof folder)) snprintf(path, sizeof path, "%s/%s", strcmp(folder, "/") ? folder : "", name);
    else if (given[0] == '/') strlcpy(path, given, sizeof path);
    else snprintf(path, sizeof path, "%s/%s", current, given);
}

static const char *describeTime(uint32_t seconds) {
    static char text[32];
    time_t moment = (time_t)seconds;
    strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", localtime(&moment));
    return text;
}

static int listFile(int count) {
    for (int number = 1; number <= count; number++) {
        const struct X51FileVersion *version = &versions[count - number];
        printf("%3d  %s  %9u bytes%s%s\n", number, describeTime(version->modifiedTime), version->size, version->layer[0] ? "  layer " : "", version->layer);
    }
    return 0;
}

static int listFolder(void) {
    static char shelf[X51_LONGEST_PATH], inner[X51_LONGEST_PATH];
    int found = 0;
    snprintf(shelf, sizeof shelf, "/" X51_VERSIONS_DIRECTORY "%s", strcmp(path, "/") ? path : "");
    DIR *directory = opendir(shelf);
    struct dirent *entry;
    while (directory && (entry = readdir(directory))) {
        struct X51FileInformation now;
        if (entry->d_type != X51KindDirectory) continue;
        snprintf(inner, sizeof inner, "%s/%s", strcmp(path, "/") ? path : "", entry->d_name);
        int isGone = x51FileInformation(inner, &now, 1) < 0, count = x51ListVersions(inner, versions, X51_MOST_VERSIONS);
        if (count) printf("%-32s %2d version%s, the last of %s%s\n", entry->d_name, count, count == 1 ? " " : "s", describeTime(versions[count - 1].modifiedTime), isGone ? ", gone now" : "");
        else printf("%s/\n", entry->d_name);
        found++;
    }
    if (directory) closedir(directory);
    if (!found) printf("Nothing in %s has older versions.\n", path);
    return 0;
}

static int show(const char *version) {
    static char buffer[65536];
    int input = open(version, O_RDONLY);
    ssize_t count = -1;
    while (input >= 0 && (count = read(input, buffer, sizeof buffer)) > 0) if (write(1, buffer, (size_t)count) != count) { count = -1; break; }
    if (count < 0) { fprintf(stderr, "versions: %s\n", strerror(errno)); return 1; }
    return 0;
}

static int forget(void) {
    static char shelf[X51_LONGEST_PATH];
    snprintf(shelf, sizeof shelf, "/" X51_VERSIONS_DIRECTORY "%s", path);
    int status = removeTree(shelf);
    if (status < 0) { fprintf(stderr, "versions: %s: %s\n", path, status == -X51ErrorNotFound ? "there are no older versions" : strerror(-status)); return 1; }
    return 0;
}

int main(int count, char **arguments) {
    static const char *const words[] = { "show", "back", "forget" };
    int word = 0;
    while (count > 2 && word < 3 && strcmp(arguments[1], words[word]) != 0) word++;
    if (count <= 2) word = 3;
    int most = word == 3 ? 2 : word == 2 ? 3 : 4;
    if (count > most || (count == 2 && arguments[1][0] == '-')) {
        fprintf(stderr, "usage: versions [file | folder]\n       versions show file [number]\n       versions back file [number]\n       versions forget file\n");
        return 2;
    }
    findWholePath(word < 3 ? arguments[2] : count == 2 ? arguments[1] : ".");
    if (word == 2) return forget();
    int found = x51ListVersions(path, versions, X51_MOST_VERSIONS);
    struct X51FileInformation information;
    if (word == 3 && found) return listFile(found);
    if (word == 3 && (x51FileInformation(path, &information, 1) < 0 || information.kind == X51KindDirectory)) return listFolder();
    if (!found) { fprintf(stderr, "versions: %s: there are no older versions\n", path); return 1; }
    int number = count == 4 ? atoi(arguments[3]) : 1;
    if (number < 1 || number > found) { fprintf(stderr, "versions: %s: the versions are 1 to %d\n", path, found); return 1; }
    const struct X51FileVersion *version = &versions[found - number];
    if (word == 0) return show(version->path);
    int status = bringVersionBack(version->path, path);
    if (status < 0) { fprintf(stderr, "versions: %s: %s\n", path, strerror(-status)); return 1; }
    printf("%s is again as it was at %s\n", path, describeTime(version->modifiedTime));
    return 0;
}
