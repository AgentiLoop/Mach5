// The older versions of a file: those kept under /Versions whenever it changed, and what the
// layers have of it besides.
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include "X51.h"

typedef struct { struct X51FileVersion *versions; int count, capacity; } Found;

// Puts it in its place by time, unless the same is there already.
static void addVersion(Found *found, const char *path, const char *layer, const struct X51FileInformation *information) {
    int place = found->count;
    for (int index = 0; layer[0] && index < found->count; index++) {
        if (found->versions[index].modifiedTime == information->modifiedTime && found->versions[index].size == information->size) return;
    }
    if (found->count == found->capacity) return;
    // Of two saved in the same second the names tell which was first.
    while (place > 0 && (found->versions[place - 1].modifiedTime > information->modifiedTime
        || (found->versions[place - 1].modifiedTime == information->modifiedTime && strcmp(found->versions[place - 1].path, path) > 0))) place--;
    memmove(found->versions + place + 1, found->versions + place, (size_t)(found->count - place) * sizeof *found->versions);
    struct X51FileVersion *version = &found->versions[place];
    strlcpy(version->path, path, sizeof version->path);
    strlcpy(version->layer, layer, sizeof version->layer);
    version->modifiedTime = information->modifiedTime;
    version->size = information->size;
    found->count++;
}

int x51ListVersions(const char *path, struct X51FileVersion *versions, int capacity) {
    static char directory[X51_LONGEST_PATH], place[X51_LONGEST_PATH];
    Found found = { versions, 0, capacity };
    struct X51FileInformation information, now;
    int isThere = x51FileInformation(path, &now, 1) == 0;
    snprintf(directory, sizeof directory, "/" X51_VERSIONS_DIRECTORY "%s", path);
    DIR *opened = opendir(directory);
    struct dirent *entry;
    while (opened && (entry = readdir(opened))) {
        snprintf(place, sizeof place, "%s/%s", directory, entry->d_name);
        if (entry->d_type == X51KindFile && x51FileInformation(place, &information, 0) == 0) addVersion(&found, place, "", &information);
    }
    if (opened) closedir(opened);
    struct X51LayerInformation layer;
    for (uint32_t index = 0; x51LayerAt(index, &layer) == 1; index++) {
        snprintf(place, sizeof place, "/" X51_LAYERS_DIRECTORY "/%s%s", layer.name, path);
        if (x51FileInformation(place, &information, 0) < 0 || information.kind != X51KindFile) continue;
        if (!isThere || information.modifiedTime != now.modifiedTime || information.size != now.size) addVersion(&found, place, layer.name, &information);
    }
    return found.count;
}
