// Which games of an emulator Game Changer leaves out. Only those are written down, a line each in
// /Home/GameChanger/Hidden/EMULATOR, so a game that is added is shown until somebody says otherwise.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

#define HIDDEN_FOLDER "/Home/GameChanger/Hidden"

static char **hidden;
static int hiddenCount, isRead;

static int placeOfHidden(const char *game) {
    for (int number = 0; number < hiddenCount; number++) if (strcmp(hidden[number], game) == 0) return number;
    return -1;
}
static int addHidden(const char *game) {
    char **grown = realloc(hidden, (size_t)(hiddenCount + 1) * sizeof *hidden), *kept = strdup(game);
    if (grown) hidden = grown;
    if (!grown || !kept) { free(kept); return 0; }
    hidden[hiddenCount++] = kept;
    return 1;
}
static void readHidden(const char *emulator) {
    char path[X51_LONGEST_PATH], *line = NULL;
    size_t capacity = 0;
    isRead = 1;
    snprintf(path, sizeof path, HIDDEN_FOLDER "/%s", emulator);
    FILE *file = fopen(path, "r");
    if (!file) return;
    while (getline(&line, &capacity, file) >= 0) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] && placeOfHidden(line) < 0) addHidden(line);
    }
    free(line);
    fclose(file);
}

int isInGameChanger(const char *emulator, const char *game) {
    if (!isRead) readHidden(emulator);
    return placeOfHidden(game) < 0;
}

int showInGameChanger(const char *emulator, const char *const *games, int count, int isShown) {
    char path[X51_LONGEST_PATH], new[X51_LONGEST_PATH];
    if (!isRead) readHidden(emulator);
    for (int number = 0; number < count; number++) {
        int place = placeOfHidden(games[number]);
        if (isShown && place >= 0) { free(hidden[place]); hidden[place] = hidden[--hiddenCount]; }
        if (!isShown && place < 0 && !addHidden(games[number])) return 0;
    }
    mkdir("/Home/GameChanger", 0755); mkdir(HIDDEN_FOLDER, 0755);
    snprintf(path, sizeof path, HIDDEN_FOLDER "/%s", emulator);
    snprintf(new, sizeof new, HIDDEN_FOLDER "/.%s", emulator);
    FILE *file = fopen(new, "w");       // moved over the old one when it is whole, as Game Changer may be reading
    if (!file) return 0;
    for (int number = 0; number < hiddenCount; number++) fprintf(file, "%s\n", hidden[number]);
    int failed = ferror(file);
    if (fclose(file) || failed || rename(new, path) < 0) { unlink(new); return 0; }
    return 1;
}
