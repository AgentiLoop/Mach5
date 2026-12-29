// Which games of an emulator Game Changer shows. The emulator says which it usually does; only what somebody chose
// is written down, a line each in /Home/GameChanger/Hidden/EMULATOR: a game that is left out, or + and one that is shown.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

#define CHOICES_FOLDER "/Home/GameChanger/Hidden"

static char **choices;
static int choiceCount, isRead;

static const char *gameOf(const char *choice) { return choice + (choice[0] == '+'); }
static int placeOfChoice(const char *game) {
    for (int number = 0; number < choiceCount; number++) if (strcmp(gameOf(choices[number]), game) == 0) return number;
    return -1;
}
// In place of the one before about the same game; takes `choice` over.
static int addChoice(char *choice) {
    int place = choice ? placeOfChoice(gameOf(choice)) : -1;
    if (place >= 0) { free(choices[place]); choices[place] = choice; return 1; }
    char **grown = choice ? realloc(choices, (size_t)(choiceCount + 1) * sizeof *choices) : NULL;
    if (!grown) { free(choice); return 0; }
    choices = grown;
    choices[choiceCount++] = choice;
    return 1;
}
static void readChoices(const char *emulator) {
    char path[X51_LONGEST_PATH], *line = NULL;
    size_t capacity = 0;
    isRead = 1;
    snprintf(path, sizeof path, CHOICES_FOLDER "/%s", emulator);
    FILE *file = fopen(path, "r");
    if (!file) return;
    while (getline(&line, &capacity, file) >= 0) {
        line[strcspn(line, "\r\n")] = 0;
        if (gameOf(line)[0]) addChoice(strdup(line));
    }
    free(line);
    fclose(file);
}

int isInGameChanger(const char *emulator, const char *game, int isUsual) {
    if (!isRead) readChoices(emulator);
    int place = placeOfChoice(game);
    return place < 0 ? isUsual : choices[place][0] == '+';
}

int showInGameChanger(const char *emulator, const char *const *games, int count, int isShown) {
    char path[X51_LONGEST_PATH], new[X51_LONGEST_PATH];
    if (!isRead) readChoices(emulator);
    for (int number = 0; number < count; number++) {
        size_t size = strlen(games[number]) + 2;
        char *choice = malloc(size);
        if (choice) snprintf(choice, size, "%s%s", isShown ? "+" : "", games[number]);
        if (!addChoice(choice)) return 0;
    }
    mkdir("/Home/GameChanger", 0755); mkdir(CHOICES_FOLDER, 0755);
    snprintf(path, sizeof path, CHOICES_FOLDER "/%s", emulator);
    snprintf(new, sizeof new, CHOICES_FOLDER "/.%s", emulator);
    FILE *file = fopen(new, "w");       // moved over the old one when it is whole, as Game Changer may be reading
    if (!file) return 0;
    for (int number = 0; number < choiceCount; number++) fprintf(file, "%s\n", choices[number]);
    int failed = ferror(file);
    if (fclose(file) || failed || rename(new, path) < 0) { unlink(new); return 0; }
    return 1;
}
