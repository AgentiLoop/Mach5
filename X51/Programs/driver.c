// driver: loads drivers into the running kernel and removes them. cc -driver makes them.
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

#define ENDING ".driver"
#define OWN_FOLDER "/Home/Drivers"
#define STARTING "starting"     // an attribute of a driver that X51 is starting with

static int report(const char *name, int status) {
    if (status >= 0) return 0;
    fprintf(stderr, "driver: %s: %s\n", name, strerror(-status));
    return 1;
}

static int list(void) {
    struct X51DriverInformation driver;
    int status = x51DriverAt(0, &driver);
    if (status > 0) printf("  MEMORY  DEVICES  TASKS  OPEN  NAME\n");
    for (uint32_t index = 0; status > 0; status = x51DriverAt(++index, &driver)) {
        printf("%6uKB  %7u  %5u  %4u  %s\n", driver.memoryBytes / 1024, driver.deviceCount, driver.taskCount, driver.openCount, driver.name);
    }
    return report("list", status);
}

static int hasEnding(const char *name) {
    size_t length = strlen(name), endingLength = strlen(ENDING);
    return length > endingLength && strcmp(name + length - endingLength, ENDING) == 0;
}

// Loads what is in a folder. One of the owner's that stopped X51 the last time it started is left
// out: the mark it got before is then still there.
static void startAll(const char *folder, int isOwn) {
    DIR *directory = opendir(folder);
    if (!directory) return;
    for (const struct dirent *entry; (entry = readdir(directory));) {
        char path[X51_LONGEST_PATH], mark[2];
        if (!hasEnding(entry->d_name)) continue;
        snprintf(path, sizeof path, "%s/%s", folder, entry->d_name);
        if (isOwn && x51GetAttribute(path, STARTING, mark, sizeof mark) >= 0) {
            fprintf(stderr, "driver: %s is left out, because X51 stopped when it started with it. `driver load %s` tries it again.\n", entry->d_name, path);
            continue;
        }
        if (isOwn) { x51SetAttribute(path, STARTING, "1", 1); sync(); }
        int status = x51LoadDriver(path);
        if (isOwn) x51RemoveAttribute(path, STARTING);
        if (status != -X51ErrorNotSupported) report(entry->d_name, status);     // that one is for another computer
    }
    closedir(directory);
}

int main(int count, char **arguments) {
    const char *command = count > 1 ? arguments[1] : "list";
    if (count <= 2 && strcmp(command, "list") == 0) return list();
    if (count == 2 && strcmp(command, "start") == 0) {
        struct X51DriverInformation driver;
        if (x51DriverAt(0, &driver) < 0) return 0;      // this X51 has no drivers to load
        startAll("/System/Drivers", 0);
        startAll(OWN_FOLDER, 1);
        return 0;
    }
    int loads = strcmp(command, "load") == 0, status = 0;
    if (count < 3 || (!loads && strcmp(command, "remove") != 0)) {
        fprintf(stderr, "usage: driver [list], driver load FILE" ENDING " ..., driver remove NAME ..., driver start\n"
                        "  start loads all in /System/Drivers and " OWN_FOLDER ", as X51 does when it starts\n");
        return 2;
    }
    for (int index = 2; index < count; index++) {
        int result = loads ? x51LoadDriver(arguments[index]) : x51RemoveDriver(arguments[index]);
        if (loads && result >= 0) x51RemoveAttribute(arguments[index], STARTING);
        status |= report(arguments[index], result);
    }
    return status;
}
