// What an emulator has in Game Changer: which of its games, and pictures for the folders they are in.
//
// The emulator says which it usually does; only what somebody chose
// about them is written down, a line each in /Home/GameChanger/Hidden/EMULATOR: a game that is left out, or + and one that is shown.
#include <errno.h>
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

// MARK: - The pictures of folders

#define PICTURES_FOLDER "/Home/GameChanger/Pictures"
#define ARTWORK "/System/GameChanger/Artwork"
#define PREVIEW 96
#define PILL_WIDTH 84
#define PILL_HEIGHT 24

// Where the one of a folder is kept: under a number made of the folder's path.
static void placeOfPicture(const char *emulator, const char *folder, char path[X51_LONGEST_PATH]) {
    uint32_t first = 2166136261u, second = 5381;
    for (const unsigned char *byte = (const unsigned char *)folder; *byte; byte++) { first = (first ^ *byte) * 16777619u; second = second * 33 + *byte; }
    snprintf(path, X51_LONGEST_PATH, PICTURES_FOLDER "/%s-%08x%08x", emulator, (unsigned)first, (unsigned)second);
}

int folderPicture(const char *emulator, const char *folder, const char *usual, char name[X51_LONGEST_PATH]) {
    char path[X51_LONGEST_PATH];
    struct X51FileInformation found;
    placeOfPicture(emulator, folder, path);
    int isChosen = x51FileInformation(path, &found, 1) == 0;
    // Another one is another file, so its number tells Game Changer that it has changed.
    if (isChosen) snprintf(name, X51_LONGEST_PATH, "%s#%u-%u", path, (unsigned)found.node, (unsigned)found.modifiedTime);
    else strlcpy(name, usual, X51_LONGEST_PATH);
    return isChosen;
}

Surface readLauncherPicture(const char *name) {
    char path[X51_LONGEST_PATH];
    int isOwn = name[0] == '/';
    strlcpy(path, isOwn ? name : ARTWORK, sizeof path);
    if (isOwn) path[strcspn(path, "#")] = 0;
    FILE *file = fopen(path, "rb");
    Surface surface = { 0 };
    uint32_t head[2];
    if (!file) return surface;
    if (fread(head, sizeof head, 1, file) == 1) for (uint32_t left = isOwn ? 1 : bigEndian(head[1]); left; left--) {
        char title[64] = "";
        if ((!isOwn && fread(title, sizeof title, 1, file) != 1) || fread(head, sizeof head, 1, file) != 1) break;
        uint32_t width = bigEndian(head[0]), height = bigEndian(head[1]);
        if (!width || !height || width > 4096 || height > 4096) break;
        if (!isOwn && strncmp(title, name, sizeof title)) { fseek(file, (long)(width * height * 4), SEEK_CUR); continue; }
        surface = createSurfaceAt((int)width, (int)height, 4, 1);
        if (surface.memory && fread(surface.memory, (size_t)width * height * 4, 1, file) != 1) releaseSurface(&surface);
        break;
    }
    fclose(file);
    return surface;
}

// The folder whose picture is being changed.
static char changedEmulator[32], changedFolder[X51_LONGEST_PATH];
static void (*pictureChanged)(void);

static void finishPicture(int result, const char *said) {
    if (result) {
        const char *line = strrchr(said, '\n');
        showNotice("This picture cannot be used", line ? line + 1 : said[0] ? said : "It was stopped.");
    }
    pictureChanged();
}
static void convertPicture(const char *file) {
    char path[X51_LONGEST_PATH];
    if (!file || !file[0]) return;
    placeOfPicture(changedEmulator, changedFolder, path);
    mkdir("/Home/GameChanger", 0755); mkdir(PICTURES_FOLDER, 0755);
    int status = runProgram("/System/Programs/webpage", (char *[]){ "webpage", "-p", (char *)file, path, NULL }, finishPicture);
    if (status < 0) showNotice("This picture cannot be used", status == -X51ErrorBusy ? "The last thing is still being worked on." : strerror(-status));
}
static void noteFolder(const char *emulator, const char *folder, void (*changed)(void)) {
    strlcpy(changedEmulator, emulator, sizeof changedEmulator);
    strlcpy(changedFolder, folder, sizeof changedFolder);
    pictureChanged = changed;
}
void takeFolderPicture(const char *emulator, const char *folder, const char *file, void (*changed)(void)) {
    noteFolder(emulator, folder, changed);
    convertPicture(file);
}

static void drawPill(const Surface *surface, int left, int top, const char *title) {
    fill(surface, left, top, PILL_WIDTH, PILL_HEIGHT, COLOR_EDGE)->cornerRadius = 6;
    drawGradient(surface, left + 1, top + 1, PILL_WIDTH - 2, PILL_HEIGHT - 2, 0xFF3D4D67, 0xFF2A374C)->cornerRadius = 5;
    drawText(&smallFont, surface, left + (PILL_WIDTH - textWidth(&smallFont, title)) / 2, top + (PILL_HEIGHT - smallFont.cellHeight) / 2, title, COLOR_INK);
}

void drawFolderPicture(const Surface *surface, Rectangle place, const char *emulator, const char *folder, const char *usual) {
    static char shownName[X51_LONGEST_PATH];
    static Surface shown;
    char name[X51_LONGEST_PATH];
    int isChosen = folderPicture(emulator, folder, usual, name), left = place.x + 2 * 8 + PREVIEW + 2, top = place.y + (place.height - PREVIEW) / 2;
    if (strcmp(name, shownName)) {
        finishDrawing();
        releaseSurface(&shown);
        shown = readLauncherPicture(name);
        strlcpy(shownName, name, sizeof shownName);
    }
    fill(surface, place.x, place.y - 1, place.width, place.height + 2, COLOR_EDGE)->cornerRadius = 8;
    fill(surface, place.x + 1, place.y, place.width - 2, place.height, 0xFF212C3E)->cornerRadius = 7;
    if (shown.memory) {
        struct X51DrawCommand *command = placeSurface(X51DrawScaleBlend, &shown, surface, place.x + 8, top);
        command->destinationWidth = command->destinationHeight = PREVIEW;
        command->opacity = 255;
        command->cornerRadius = 14;
    }
    drawText(&smallFont, surface, left, top + 4, fittedText(&smallFont, "Picture in Game Changer", place.x + place.width - left - 8), COLOR_INK);
    drawText(&smallFont, surface, left, top + 26, fittedText(&smallFont, "Drop an SVG, PNG or WebP", place.x + place.width - left - 8), COLOR_INK_QUIET);
    drawPill(surface, left, top + PREVIEW - PILL_HEIGHT - 8, "Choose...");
    if (isChosen) drawPill(surface, left + PILL_WIDTH + 8, top + PREVIEW - PILL_HEIGHT - 8, "Usual");
}

void pressFolderPicture(Rectangle place, enum WindowMessageKind kind, int x, int y, const char *emulator, const char *folder, void (*changed)(void)) {
    static int isHeld;
    int isOn = x >= place.x && y >= place.y && x < place.x + place.width && y < place.y + place.height, isClick = kind == WindowButtonUp && isHeld && isOn;
    if (kind == WindowButtonDown || kind == WindowButtonUp) isHeld = kind == WindowButtonDown && isOn;
    if (!isClick) return;       // a dialog that opens before the button is let go would not have the focus
    int left = place.x + 2 * 8 + PREVIEW + 2, top = place.y + (place.height + PREVIEW) / 2 - PILL_HEIGHT - 8, isOnPills = y >= top && y < top + PILL_HEIGHT;
    char path[X51_LONGEST_PATH];
    placeOfPicture(emulator, folder, path);
    if (x < left - 8 || (isOnPills && x >= left && x < left + PILL_WIDTH)) {
        noteFolder(emulator, folder, changed);
        askForText("Picture in Game Changer", "Path of an SVG, PNG or WebP file in X51 (or drop a file on the window).", "/Home/", "Use", convertPicture);
    } else if (isOnPills && x >= left + PILL_WIDTH + 8 && x < left + 2 * PILL_WIDTH + 8) {
        if (unlink(path) < 0 && errno != ENOENT) showNotice("The picture could not be taken away", path);
        changed();
    }
}
