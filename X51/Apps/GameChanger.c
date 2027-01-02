// Game Changer's supplied catalog and presentation, on X51's native desktop.
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "Toolkit.h"
#include "GameChangerCatalog.h"

#define COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))
#define MOST_DOTS 10        // with more pages than that there are two arrows and the page's number
typedef struct { char name[64]; Surface surface; } Artwork;
typedef struct {
    Rectangle viewport, cards[4], icons[4], dots[MOST_DOTS], arrows[2];     // arrows: instead of the dots
    const LauncherSizing *sizing;
    double scale;
    int titleY, labelY, dotCount;
} Layout;
static Artwork artwork[256];
static int artworkCount;
static Window *window;
static Surface backdrop;
static Layout layout;
static int section, selected, pointerMode = 1, hovered = -1, letterbox, grid;
static int gridSelected = -1, gridScroll;
static int oldSection, oldPage, slideDirection, fading, pendingSection;
static uint32_t transitionTime, lastMovement, lastClick, startupTime;
static double startupDelay[4], startupHeight[4];
static int pointerX = -1, dragX, dragging, motion;
static int confirmsPower;
static char notice[256];
static MenuItem *letterboxItem;

static int rounded(double value) { return (int)floor(value + 0.5); }
static uint32_t milliseconds(void) { return x51Milliseconds(); }
static int page(void) { return selected / 4; }
typedef struct { LauncherItem item; int label; char *game; int leadsTo; } GameEntry;    // leadsTo: a folder's section, or 0
typedef struct { GameEntry *items; int count, parent; const char *name; char *folder, *icon; } GameSection;
#define ATARI 5             // the three consoles with an emulator, whose sections are not in the catalog
#define DREAMCAST 6
#define PLAYSTATION2 7
#define FIRST_FOLDER 8      // the sections before it are always there; those from it on are the folders and archives of the emulators
static GameSection *gameSections;
static int sectionCount;
#define CATALOG_CELLS 20    // the first of the catalog are in the grid, and then the folders
typedef struct { int section, index; } GridItem;
static GridItem *gridItems;
static int gridCount;

static void addEntry(int section, LauncherItem item, int label, const char *game) {
    GameSection *list = &gameSections[section];
    GameEntry *grown = realloc(list->items, (size_t)(list->count + 1) * sizeof *grown);
    if (!grown) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
    list->items = grown;
    list->items[list->count++] = (GameEntry){item, label, game ? strdup(game) : NULL, 0};
}
// The programs behind the cards, each at most once. An emulator has the section for its folders
// and the games that are in none, and an icon for those. `process` is 0 for one somebody else started: then `descriptor` is a channel to its port,
// which ends with it, and otherwise what the program prints.
static struct { const char *path, *icon; int section, process, descriptor, length; char said[256]; } programs[] =
    {{.path = "/Apps/Browser"}, {.path = "/Apps/Arcade", .icon = "arcade", .section = 2}, {.path = "/Apps/VCS", .icon = "atari-arcade", .section = ATARI}, {.path = "/Apps/Dcast", .icon = "dreamcast", .section = DREAMCAST},
     {.path = "/Apps/PS2", .icon = "ps2", .section = PLAYSTATION2}};

// MARK: The emulators' games

// What each says to --list-launcher-games: a line for a game, its identifier, title, the folder it is in and that
// one's picture, with tabs between. One without the last two is in none.
static struct { char *text, *coming; size_t length; int process, descriptor; } lists[COUNT(programs)];
static int hasNewLists, asksAgain;

static void askForList(int number) {
    int descriptors[2];
    if (pipe(descriptors) < 0) { perror(programs[number].path); return; }
    int process = fork();
    if (!process) {
        dup2(descriptors[1], 1); close(descriptors[0]); close(descriptors[1]);
        execve(programs[number].path, (char *[]){(char *)programs[number].path, "--list-launcher-games", NULL}, environ);
        _exit(127);
    }
    close(descriptors[1]);
    if (process < 0) { close(descriptors[0]); perror(programs[number].path); return; }
    lists[number].process = process; lists[number].descriptor = descriptors[0];
}
// Reads some of a list; 0 when that was all. One that is not whole does not take the place of the last.
static int readList(int number) {
    char part[1024];
    ssize_t count = read(lists[number].descriptor, part, sizeof part);
    if (count > 0) {
        char *grown = realloc(lists[number].coming, lists[number].length + (size_t)count + 1);
        if (!grown) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
        memcpy(grown + lists[number].length, part, (size_t)count);
        lists[number].length += (size_t)count;
        grown[lists[number].length] = 0;
        lists[number].coming = grown;
        return 1;
    }
    int status = 0;
    close(lists[number].descriptor);
    if (waitpid(lists[number].process, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
        fprintf(stderr, "GameChanger: cannot list %s games\n", programs[number].path);
        free(lists[number].coming);
    } else {
        const char *before = lists[number].text ? lists[number].text : "", *now = lists[number].coming ? lists[number].coming : "";
        if (strcmp(before, now)) hasNewLists = 1;
        free(lists[number].text);
        lists[number].text = lists[number].coming;
    }
    lists[number].coming = NULL; lists[number].length = 0; lists[number].process = 0;
    return 0;
}
// What comes before the next of the separators, which becomes the end of it; NULL after the last.
static char *nextPart(char **rest, const char *separators) {
    char *part = *rest, *end = part ? strpbrk(part, separators) : NULL;
    if (end) *end++ = 0;
    *rest = end;
    return part;
}
// The name of a folder or an archive, without what says that it is one.
static char *nameOfFolder(const char *path) {
    const char *slash = strrchr(path, '/');
    char *name = strdup(slash ? slash + 1 : path);
    size_t length = name ? strlen(name) : 0;
    if (length > 4 && !strcasecmp(name + length - 4, ".zip")) name[length - 4] = 0;
    return name;
}
static int sectionOfFolder(const char *folder) {
    for (int index = FIRST_FOLDER; index < sectionCount; index++) if (!strcmp(gameSections[index].folder, folder)) return index;
    return -1;
}
static int compareCards(const void *left, const void *right) { return strcasecmp(((const GameEntry *)left)->item.name, ((const GameEntry *)right)->item.name); }
// First a section for each folder the games are in, with its card where the emulator's games are, and then the games.
static void addGames(int number) {
    int parent = programs[number].section, first = gameSections[parent].count;
    for (int isSecond = 0; isSecond < 2; isSecond++) {
        char *text = lists[number].text ? strdup(lists[number].text) : NULL, *rest = text;
        for (char *line; (line = nextPart(&rest, "\r\n"));) {
            char *identifier = nextPart(&line, "\t"), *title = nextPart(&line, "\t"), *folder = nextPart(&line, "\t"), *icon = nextPart(&line, "\t");
            if (!identifier[0] || !title || !title[0] || line) continue;
            int section = folder && folder[0] ? sectionOfFolder(folder) : parent;
            if (isSecond) {
                addEntry(section, (LauncherItem){strdup(title), section == parent ? programs[number].icon : gameSections[section].icon, "game", programs[number].path, section}, -1, identifier);
                continue;
            }
            if (section >= 0) continue;
            GameSection *grown = realloc(gameSections, (size_t)(sectionCount + 1) * sizeof *grown);
            if (!grown) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
            gameSections = grown;
            gameSections[sectionCount] = (GameSection){.parent = parent, .name = nameOfFolder(folder), .folder = strdup(folder), .icon = strdup(icon && icon[0] ? icon : programs[number].icon)};
            addEntry(parent, (LauncherItem){gameSections[sectionCount].name, gameSections[sectionCount].icon, "", "", parent}, -1, NULL);
            gameSections[parent].items[gameSections[parent].count - 1].leadsTo = sectionCount++;
        }
        free(text);
        if (!isSecond && gameSections[parent].count > first) qsort(gameSections[parent].items + first, (size_t)(gameSections[parent].count - first), sizeof(GameEntry), compareCards);
    }
}
// Whether there is anything behind a card: a game, a program, or a section that is not empty itself.
static int leadsSomewhere(const GameEntry *entry) {
    const LauncherItem *item = &entry->item;
    if (entry->game || entry->leadsTo) return 1;
    if (entry->label == 6) return gameSections[ATARI].count > 0;
    if (!strcmp(item->action, "wine") || !strcmp(item->action, "game")) return 0;      // X51 has no Wine, and the emulators say which games there are
    if (item->action[0] || !strcmp(item->name, "Arcade64")) return 1;
    for (int index = 0; index < COUNT(launcherSections); index++) if (!strcmp(item->name, gameSections[index].name)) return gameSections[index].count > 0;
    return 0;
}
static GameEntry *entryOfGrid(int number) { return &gameSections[gridItems[number].section].items[gridItems[number].index]; }
static void hideEmpty(void) {
    // Backwards, as a section's card is always in one before it.
    for (int section = sectionCount - 1; section >= 0; section--) {
        GameSection *list = &gameSections[section];
        int kept = 0;
        for (int index = 0; index < list->count; index++) if (leadsSomewhere(&list->items[index])) list->items[kept++] = list->items[index];
        list->count = kept;
    }
}
static void makeGrid(void) {
    int most = CATALOG_CELLS + sectionCount;
    free(gridItems);
    gridItems = calloc((size_t)most, sizeof *gridItems);
    if (!gridItems) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
    for (int areFolders = 0; areFolders < 2; areFolders++) for (int section = 0; section < FIRST_FOLDER; section++) for (int index = 0; index < gameSections[section].count; index++) {
        const GameEntry *entry = &gameSections[section].items[index];
        if (areFolders ? entry->leadsTo > 0 : entry->label >= 0 && entry->label < CATALOG_CELLS) gridItems[gridCount++] = (GridItem){section, index};
    }
}
// How long a name is without what it says in brackets.
static size_t plainLength(const char *name) { const char *bracket = strstr(name, " ("); return bracket ? (size_t)(bracket - name) : strlen(name); }
// Which set or whose copy a game is only matters where others in the section have the same name.
static void shortenNames(void) {
    for (int section = 0; section < sectionCount; section++) for (int index = 0; index < gameSections[section].count; index++) {
        const GameEntry *entry = &gameSections[section].items[index];
        if (entry->label >= 0 || !entry->game) continue;
        size_t length = plainLength(entry->item.name);
        int isAlone = 1;
        for (int other = 0; other < gameSections[section].count; other++) {
            const char *name = gameSections[section].items[other].item.name;
            if (other != index && plainLength(name) == length && !strncasecmp(name, entry->item.name, length)) isAlone = 0;
        }
        if (isAlone) ((char *)entry->item.name)[length] = 0;
    }
}
static void makeCatalog(void) {
    gridCount = 0;
    if (!gameSections && !(gameSections = calloc(FIRST_FOLDER, sizeof *gameSections))) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
    for (int section = 0; section < sectionCount; section++) {
        GameSection *list = &gameSections[section];
        for (int index = 0; index < list->count; index++) {
            if (list->items[index].label < 0 && list->items[index].game) free((char *)list->items[index].item.name);
            free(list->items[index].game);
        }
        list->count = 0;
        if (section >= FIRST_FOLDER) { free((char *)list->name); free(list->folder); free(list->icon); free(list->items); }
    }
    sectionCount = FIRST_FOLDER;
    for (int section = 0; section < COUNT(launcherSections); section++) {
        const LauncherSection *source = &launcherSections[section];
        gameSections[section].name = source->name;
        for (int index = 0; index < source->count; index++) {
            int number = source->first + index;
            addEntry(section, launcherItems[number], number, NULL);
            if (!strcmp(launcherItems[number].name, "Dreamcast")) gameSections[section].items[index].leadsTo = DREAMCAST;
            if (!strcmp(launcherItems[number].name, "PlayStation 2")) gameSections[section].items[index].leadsTo = PLAYSTATION2;
        }
    }
    gameSections[ATARI].name = "Atari"; gameSections[ATARI].parent = 2;
    addEntry(ATARI, (LauncherItem){"VCS Emulator", "atari-arcade", "emulator", "/Apps/VCS", ATARI}, -1, NULL);
    gameSections[DREAMCAST].name = "Dreamcast"; gameSections[DREAMCAST].parent = 3;
    addEntry(DREAMCAST, (LauncherItem){"Dcast Emulator", "dreamcast", "emulator", "/Apps/Dcast", DREAMCAST}, -1, NULL);
    gameSections[PLAYSTATION2].name = "PlayStation 2"; gameSections[PLAYSTATION2].parent = 3;
    addEntry(PLAYSTATION2, (LauncherItem){"PS2 Emulator", "ps2", "emulator", "/Apps/PS2", PLAYSTATION2}, -1, NULL);
    for (int number = 0; number < COUNT(programs); number++) addGames(number);
    shortenNames();
    hideEmpty();
    makeGrid();
}
static int pages(void) { return (gameSections[section].count + 3) / 4; }

// The identifier is checked on collisions; an existing game's file is never overwritten.
static int configuration(const char *program, const char *game, char path[X51_LONGEST_PATH]) {
    mkdir("/Home/GameChanger", 0755); mkdir("/Home/GameChanger/Games", 0755);
    uint32_t hash = 2166136261u;
    for (const unsigned char *byte = (const unsigned char *)game; *byte; byte++) hash = (hash ^ *byte) * 16777619u;
    const char *emulator = strrchr(program, '/') + 1;
    for (unsigned collision = 0; collision < 1000; collision++) {
        snprintf(path, X51_LONGEST_PATH, "/Home/GameChanger/Games/%s-%08x-%u.conf", emulator, (unsigned)hash, collision);
        FILE *file = fopen(path, "r");
        if (file) {
            char line[X51_LONGEST_PATH + 128], identifier[X51_LONGEST_PATH] = "";
            while (fgets(line, sizeof line, file)) {
                line[strcspn(line, "\r\n")] = 0;
                if (!strncmp(line, "game=", 5)) strlcpy(identifier, line + 5, sizeof identifier);
            }
            int failed = ferror(file); fclose(file);
            if (!failed && !strcmp(identifier, game)) return 1;
            continue;
        }
        if (errno != ENOENT) return 0;
        int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (descriptor < 0) { if (errno == EEXIST) continue; return 0; }
        file = fdopen(descriptor, "w");
        if (!file) { close(descriptor); unlink(path); return 0; }
        fprintf(file, "# Game Changer per-game configuration\ngame=%s\nfullscreen=yes\n%s\n", game,
            !strcmp(emulator, "VCS") ? "video=blend" : "sound=yes");
        int failed = ferror(file);
        if (fclose(file) || failed) { unlink(path); return 0; }
        return 1;
    }
    return 0;
}
static Surface *picture(const char *name) {
    for (int index = 0; index < artworkCount; index++) if (!strcmp(artwork[index].name, name)) return &artwork[index].surface;
    return NULL;
}
// The pictures that somebody chose for folders, as far as they were drawn. One that has changed has another name.
static struct { char *name; Surface surface; } *folderPictures;
static int folderPictureCount;
static Surface *pictureOfEntry(const GameEntry *entry) {
    const char *name = entry->item.icon;
    if (name[0] != '/') return picture(name);
    int number = 0;
    while (number < folderPictureCount && strcmp(folderPictures[number].name, name)) number++;
    if (number == folderPictureCount) {
        void *grown = realloc(folderPictures, (size_t)(number + 1) * sizeof *folderPictures);
        char *kept = strdup(name);
        if (!grown || !kept) { fprintf(stderr, "GameChanger: out of memory\n"); exit(1); }
        folderPictures = grown;
        folderPictures[folderPictureCount++].name = kept;
        folderPictures[number].surface = readLauncherPicture(name);
    }
    return folderPictures[number].surface.memory ? &folderPictures[number].surface : picture("arcade");
}
static void forgetFolderPictures(void) {
    finishDrawing();
    for (int number = folderPictureCount - 1; number >= 0; number--) {
        int isUsed = 0;
        for (int index = FIRST_FOLDER; index < sectionCount; index++) isUsed |= !strcmp(gameSections[index].icon, folderPictures[number].name);
        if (isUsed) continue;
        releaseSurface(&folderPictures[number].surface);
        free(folderPictures[number].name);
        folderPictures[number] = folderPictures[--folderPictureCount];
    }
}
static Surface blueLabels[COUNT(launcherItems)];
static void *artworkMemory;
static uint32_t artworkShare;
static int readArtwork(void) {
    FILE *file = fopen("/System/GameChanger/Artwork", "rb");
    uint32_t header[2];
    if (!file) return 0;
    if (fread(header, sizeof header, 1, file) != 1 || bigEndian(header[0]) != 0x4743494d || bigEndian(header[1]) > COUNT(artwork)) { fclose(file); return 0; }
    int count = (int)bigEndian(header[1]);
    fseek(file, 0, SEEK_END);
    long bytes = ftell(file);
    fseek(file, 8, SEEK_SET);
    uint32_t labelBytes = 0;
    for (int index = 0; index < count; index++) {
        char name[64];
        if (fread(name, sizeof name, 1, file) != 1 || fread(header, sizeof header, 1, file) != 1) { fclose(file); return 0; }
        uint32_t width = bigEndian(header[0]), height = bigEndian(header[1]);
        if (!width || width > 4096 || !height || height > 4096) { fclose(file); return 0; }
        uint32_t size = width * height * 4;
        if (!strncmp(name, "label", 5)) labelBytes += size;
        fseek(file, size, SEEK_CUR);
    }
    fseek(file, 8, SEEK_SET);
    uint32_t share, offset = 0;
    artworkMemory = x51CreateShare((uint32_t)bytes + labelBytes, X51ShareVideo, &share);
    if (!artworkMemory) { fclose(file); return 0; }
    artworkShare = share;
    for (int index = 0; index < count; index++) {
        Artwork *one = &artwork[index];
        if (fread(one->name, sizeof one->name, 1, file) != 1 || !memchr(one->name, 0, sizeof one->name) || fread(header, sizeof header, 1, file) != 1) break;
        int width = (int)bigEndian(header[0]), height = (int)bigEndian(header[1]);
        if (width < 1 || width > 4096 || height < 1 || height > 4096 || (uint32_t)width * height * 4 > (uint32_t)bytes - offset) break;
        one->surface = (Surface){share, (uint32_t)width * 4, width, height, 1, (char *)artworkMemory + offset, NULL};
        if (fread(one->surface.memory, (size_t)width * height * 4, 1, file) != 1) break;
        offset += (uint32_t)width * height * 4;
        artworkCount++;
    }
    fclose(file);
    if (artworkCount != count) return 0;
    for (int index = 0; index < COUNT(launcherItems); index++) {
        char key[24]; snprintf(key, sizeof key, "label%d", index);
        Surface *label = picture(key);
        if (!label) return 0;
        uint32_t size = label->bytesPerRow * label->height;
        if (size > (uint32_t)bytes + labelBytes - offset) return 0;
        blueLabels[index] = *label;
        blueLabels[index].memory = (char *)artworkMemory + offset;
        const unsigned char *white = label->memory;
        unsigned char *blue = blueLabels[index].memory;
        for (uint32_t pixel = 0; pixel < size; pixel += 4) {
            blue[pixel] = white[pixel];
            blue[pixel + 1] = 0;
            blue[pixel + 2] = (white[pixel] * 158 + 127) / 255;
            blue[pixel + 3] = white[pixel];
        }
        offset += size;
    }
    return 1;
}

// Sizes come from the original JSON. Width AND height determine the design size, so a
// short ultrawide display cannot select a tall layout whose controls fall off its edges.
static Layout makeLayout(int width, int height, int boxed, int numberOfPages) {
    Layout made = {0};
    made.viewport = (Rectangle){0, 0, width, height};
    if (boxed) {
        if ((int64_t)width * 9 > (int64_t)height * 16) made.viewport.width = height * 16 / 9;
        else made.viewport.height = width * 9 / 16;
        made.viewport.x = (width - made.viewport.width) / 2;
        made.viewport.y = (height - made.viewport.height) / 2;
    }
    int available = made.viewport.width;
    if (available > made.viewport.height * 16 / 9) available = made.viewport.height * 16 / 9;
    made.sizing = &launcherSizes[0];
    for (int index = 0; index < COUNT(launcherSizes); index++) {
        const LauncherSizing *one = &launcherSizes[index];
        if (one->width <= available && one->height <= made.viewport.height) made.sizing = one;
    }
    const LauncherSizing *s = made.sizing;
    made.scale = fmin((double)made.viewport.width / s->width, (double)made.viewport.height / s->height);
    double scale = made.scale, gap = s->gap * scale, cell = (made.viewport.width - 5 * gap) / 4;
    int icon = rounded(s->icon * 2 * scale), selection = rounded((s->icon * 2 + s->selection) * scale);
    int cardHeight = rounded((s->icon * 2 + s->selection + 40) * scale);
    int top = made.viewport.y + (made.viewport.height - cardHeight) / 2;
    for (int index = 0; index < 4; index++) {
        int center = made.viewport.x + rounded(gap + cell / 2 + index * (cell + gap));
        made.cards[index] = (Rectangle){center - selection / 2, top, selection, cardHeight};
        made.icons[index] = (Rectangle){center - icon / 2, top + (selection - icon) / 2, icon, icon};
    }
    made.labelY = top + selection;
    made.titleY = made.viewport.y + rounded(s->titleTop * scale);
    int middle = made.viewport.x + made.viewport.width / 2, bottom = made.viewport.y + made.viewport.height;
    made.dotCount = numberOfPages > MOST_DOTS ? 0 : numberOfPages;
    for (int index = 0; index < made.dotCount; index++) {
        int diameter = rounded(14 * scale), stride = rounded(42 * scale);
        int total = (made.dotCount - 1) * stride + diameter;
        made.dots[index] = (Rectangle){middle - total / 2 + index * stride, bottom - rounded(54 * scale), diameter, diameter};
    }
    if (numberOfPages > MOST_DOTS) for (int side = 0; side < 2; side++) {
        int size = rounded(44 * scale);
        made.arrows[side] = (Rectangle){middle + rounded((side ? 90 : -90) * scale) - size / 2, bottom - rounded(47 * scale) - size / 2, size, size};
    }
    return made;
}
static int contains(Rectangle r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; }
static void stretch(const Surface *source, const Surface *target, Rectangle destination, int opacity, int radius) {
    if (!source || !source->memory || destination.width <= 0 || destination.height <= 0) return;
    struct X51DrawCommand *command = placeSurface(X51DrawScaleBlend, source, target, destination.x, destination.y);
    command->destinationWidth = (int16_t)destination.width;
    command->destinationHeight = (int16_t)destination.height;
    command->opacity = (uint32_t)opacity;
    if (source->share == artworkShare) command->sourceByteOffset = (uint32_t)((char *)source->memory - (char *)artworkMemory);
    command->cornerRadius = (uint32_t)radius;
}
static void image(const Surface *target, const char *name, int center, int top, double scale, int opacity) {
    Surface *source = picture(name);
    if (!source) return;
    int width = rounded(source->width * scale), height = rounded(source->height * scale);
    stretch(source, target, (Rectangle){center - width / 2, top, width, height}, opacity, 0);
}
static double stringWidth(const char *text, double size) {
    double width = 0;
    for (; *text; text++) { char key[24]; snprintf(key, sizeof key, "glyph%d", (unsigned char)*text); Surface *glyph = picture(key); if (glyph) width += (glyph->width - 2) * size / 56; }
    return width;
}
// As many whole words as there is room for, with three dots if that is not all; one long word is cut.
static void fitName(const char *name, double size, double available, char shown[128]) {
    strlcpy(shown, name, 128);
    if (stringWidth(shown, size) <= available) return;
    size_t length = 0;
    double width = stringWidth("...", size);
    for (; shown[length] && length < 124; length++) {
        char letter[2] = { shown[length], 0 };
        width += stringWidth(letter, size);
        if (width > available) break;
    }
    if (shown[length] != ' ') for (size_t end = length; end; end--) if (shown[end] == ' ') { length = end; break; }
    while (length && strchr(" (,-'/", shown[length - 1])) length--;
    strlcpy(shown + length, "...", 128 - length);
}
static void string(const Surface *target, const char *text, double x, int y, double size, int opacity) {
    for (; *text; text++) {
        char key[24]; snprintf(key, sizeof key, "glyph%d", (unsigned char)*text);
        Surface *glyph = picture(key);
        if (!glyph) continue;
        stretch(glyph, target, (Rectangle){rounded(x), y, rounded(glyph->width * size / 56), rounded(glyph->height * size / 56)}, opacity, 0);
        x += (glyph->width - 2) * size / 56;
    }
}
static void changedSize(Window *shown) {
    layout = makeLayout(shown->width, shown->height, letterbox, pages());
    finishDrawing();
    releaseSurface(&backdrop);
    backdrop = createSurface(shown->width, shown->height, 4);
    if (!backdrop.memory) return;
    fill(&backdrop, 0, 0, shown->width, shown->height, 0xff000000);
    Rectangle v = layout.viewport;
    Surface *background = picture("background");
    if (background) {
        double scale = fmax((double)v.width / background->width, (double)v.height / background->height);
        int width = rounded(background->width * scale), height = rounded(background->height * scale);
        setClip(v);
        stretch(background, &backdrop, (Rectangle){v.x + (v.width - width) / 2, v.y + (v.height - height) / 2, width, height}, 255, 0);
        // Premultiplied black overlay: the original's 70% to 50% gradient.
        drawGradient(&backdrop, v.x, v.y, v.width, v.height, 0xb3000000, 0x80000000);
        clearClip();
    }
    finishDrawing();
}
static void drawItems(const Surface *target, int whichSection, int whichPage, int offset, int opacity, int highlight) {
    const GameSection *items = &gameSections[whichSection];
    for (int index = 0; index < 4 && whichPage * 4 + index < items->count; index++) {
        const GameEntry *entry = &items->items[whichPage * 4 + index];
        int number = entry->label;
        Rectangle card = layout.cards[index], icon = layout.icons[index];
        card.x += offset; icon.x += offset;
        double elapsed = (milliseconds() - startupTime) / 1000.0 - startupDelay[index];
        int bounce = 0;
        if (elapsed >= 0 && elapsed < 4) {
            // The original startup spring: response 1.75 seconds, damping fraction 0.5.
            double frequency = 2 * M_PI / 1.75, damped = frequency * sqrt(0.75);
            bounce = rounded(-startupHeight[index] * layout.scale * exp(-frequency * 0.5 * elapsed)
                * (cos(damped * elapsed) + frequency * 0.5 / damped * sin(damped * elapsed)));
        }
        card.y += bounce; icon.y += bounce;
        int chosen = highlight && selected % 4 == index;
        uint32_t highlightColor = (uint32_t)(opacity / 5) * 0x01010101u;
        if (chosen) drawGradient(target, card.x, card.y, card.width, card.width, highlightColor, highlightColor)->cornerRadius = rounded(layout.sizing->corner * 1.334 * layout.scale);
        stretch(pictureOfEntry(entry), target, icon, opacity, rounded(layout.sizing->corner * layout.scale));
        if (number < 0) {
            double size = layout.sizing->label * layout.scale;
            char name[128];
            fitName(entry->item.name, size, (layout.viewport.width - 5 * layout.sizing->gap * layout.scale) / 4, name);
            double width = stringWidth(name, size);
            string(target, name, card.x + (card.width - width) / 2, layout.labelY + bounce, size, rounded(opacity * (chosen ? 0.85 : 0.8)));
            continue;
        }
        char key[24]; snprintf(key, sizeof key, "label%d", number);
        Surface *label = chosen ? picture(key) : &blueLabels[number];
        if (label) {
            double scale = layout.sizing->label / 54 * layout.scale;
            int width = rounded(label->width * scale), height = rounded(label->height * scale);
            if (width > card.width + rounded(layout.sizing->gap * layout.scale)) { double fit = (card.width + layout.sizing->gap * layout.scale) / width; width = rounded(width * fit); height = rounded(height * fit); }
            stretch(label, target, (Rectangle){card.x + (card.width - width) / 2, layout.labelY + bounce, width, height}, rounded(opacity * (chosen ? 0.85 : 0.8)), 0);
        }
    }
}
static double gridScale(void) { return fmin(1, layout.viewport.width / 968.0); }
static int gridHeight(void) { return rounded(((gridCount + 4) / 5 * 208 + 48) * gridScale()); }
static int gridScrollLimit(void) {
    int limit = gridHeight() - layout.viewport.height;
    return limit > 0 ? limit : 0;
}
static Rectangle gridCell(int index) {
    double scale = gridScale();
    int left = layout.viewport.x + (layout.viewport.width - rounded(904 * scale)) / 2;
    int height = gridHeight();
    int top = layout.viewport.y + (layout.viewport.height > height ? (layout.viewport.height - height) / 2 : 0) + rounded(32 * scale);
    if (gridScroll > gridScrollLimit()) gridScroll = gridScrollLimit();
    top -= gridScroll;
    return (Rectangle){left + rounded((index % 5) * 186 * scale), top + rounded((index / 5) * 208 * scale), rounded(160 * scale), rounded(192 * scale)};
}
static void drawGrid(const Surface *target) {
    for (int index = 0; index < gridCount; index++) {
        Rectangle cell = gridCell(index);
        double scale = gridScale();
        int size = rounded(144 * scale), icon = rounded(112 * scale), gap = rounded(7 * scale);
        const GameEntry *entry = entryOfGrid(index);
        char key[24], name[128]; snprintf(key, sizeof key, "gridLabel%d", entry->label);
        Surface *label = entry->label < 0 ? NULL : picture(key);
        int labelHeight = label ? rounded(label->height * scale / 2) : rounded(21 * scale);
        int top = cell.y + rounded((cell.height - size - gap - labelHeight) / 2.0);
        fill(target, cell.x + (cell.width - size) / 2, top, size, size, gridSelected == index ? 0x4d4d4d4d : 0x1a1a1a1a)->cornerRadius = rounded(12 * scale);
        stretch(pictureOfEntry(entry), target, (Rectangle){cell.x + (cell.width - icon) / 2, top + (size - icon) / 2, icon, icon}, 255, entry->label < 0 ? rounded(16 * scale) : 0);
        if (!label) {
            fitName(entry->item.name, 16 * scale, cell.width, name);
            string(target, name, cell.x + (cell.width - stringWidth(name, 16 * scale)) / 2, top + size + gap, 16 * scale, 255);
        } else image(target, key, cell.x + cell.width / 2, top + size + gap, scale / 2, 255);
    }
}
static double slideProgress(double elapsed) {
    double low = 0, high = 1, t = 0;
    for (int step = 0; step < 16; step++) {
        t = (low + high) / 2;
        double x = 3 * (1 - t) * (1 - t) * t * 0.33 + 3 * (1 - t) * t * t * 0.1 + t * t * t;
        if (x < elapsed) low = t; else high = t;
    }
    return 3 * (1 - t) * t * t + t * t * t;
}
static void drawPageNumber(const Surface *target) {
    double scale = layout.scale, size = 22 * scale;
    char number[32]; snprintf(number, sizeof number, "%d / %d", page() + 1, pages());
    Rectangle left = layout.arrows[0], right = layout.arrows[1];
    string(target, number, (left.x + right.x + right.width - stringWidth(number, size)) / 2, left.y + rounded((left.height - size * 1.36) / 2), size, 217);
    for (int side = 0; side < 2; side++) {
        Rectangle arrow = layout.arrows[side];
        double x = arrow.x + arrow.width / 2.0, y = arrow.y + arrow.height / 2.0, half = (side ? 11 : -11) * scale, head = (side ? 7 : -7) * scale;
        drawLine(target, x - half, y, x + half, y, 2.5 * scale, 0xd9d9d9d9);
        drawLine(target, x + half - head, y - 7 * scale, x + half, y, 2.5 * scale, 0xd9d9d9d9);
        drawLine(target, x + half, y, x + half - head, y + 7 * scale, 2.5 * scale, 0xd9d9d9d9);
    }
}
static void draw(Window *shown) {
    const Surface *target = &shown->surface;
    if (!backdrop.memory || backdrop.scale != displayScale) changedSize(shown);
    if (!grid && backdrop.memory) placeSurface(X51DrawCopy, &backdrop, target, 0, 0);
    else fill(target, 0, 0, shown->width, shown->height, 0xff000000);
    setClip(layout.viewport);
    const LauncherSizing *s = layout.sizing;
    Rectangle v = layout.viewport;
    double scale = layout.scale, elapsed = (milliseconds() - transitionTime) / 1000.0;
    int opacity = 255;
    if (fading) {
        if (elapsed < 0.375) opacity = rounded(255 * (1 - elapsed / 0.375));
        else {
            if (section != pendingSection) { section = pendingSection; selected = 0; hovered = -1; layout = makeLayout(shown->width, shown->height, letterbox, pages()); }
            opacity = rounded(255 * fmin(1, (elapsed - 0.375) / 0.375));
            if (elapsed >= 0.75) fading = 0;
        }
    }
    if (grid) drawGrid(target);
    else {
        char title[24]; snprintf(title, sizeof title, "title%d", section);
        if (section < COUNT(launcherSections)) image(target, title, v.x + v.width / 2, layout.titleY, s->title / 72 * scale, opacity);
        else {
            char name[128];
            fitName(gameSections[section].name, s->title * scale, v.width * 0.8, name);
            string(target, name, v.x + (v.width - stringWidth(name, s->title * scale)) / 2, layout.titleY, s->title * scale, opacity);
        }
        if (slideDirection && elapsed < 0.6) {
            double eased = slideProgress(elapsed / 0.6);
            int offset = rounded(slideDirection * v.width * (1 - eased));
            drawItems(target, oldSection, oldPage, offset - slideDirection * v.width, opacity, 0);
            drawItems(target, section, page(), offset, opacity, 1);
        } else { slideDirection = 0; drawItems(target, section, page(), 0, opacity, 1); }
    }
    Surface *logo = picture("logo");
    if (logo) {
        int width = rounded(s->title * 6.8 * scale);
        stretch(logo, target, (Rectangle){v.x + rounded(30 * scale), v.y + rounded(30 * scale), width, rounded((double)width * logo->height / logo->width)}, 255, 0);
    }
    time_t now = time(NULL); struct tm *date = localtime(&now);
    char clock[80];
    strftime(clock, sizeof clock, "%I:%M %p", date);
    if (clock[0] == '0') memmove(clock, clock + 1, strlen(clock));
    double right = v.x + v.width - s->clockRight * scale;
    string(target, clock, right - stringWidth(clock, s->clock * scale), v.y + rounded(s->clockTop * scale), s->clock * scale, 255);
    strftime(clock, sizeof clock, "%A, %b %e", date);
    string(target, clock, right - stringWidth(clock, s->date * scale), v.y + rounded((s->clockTop + s->clock * 1.36 + s->clockGap) * scale), s->date * scale, 179);
    if (!grid && pages() > 1) for (int index = 0; index < layout.dotCount; index++) {
        Rectangle dot = layout.dots[index];
        fill(target, dot.x, dot.y, dot.width, dot.height, index == page() ? 0xffffffff : 0x4d4d4d4d)->cornerRadius = dot.width / 2;
    }
    if (!grid && pages() > MOST_DOTS) drawPageNumber(target);
    Surface *hint = picture(pointerMode ? "hideMouse" : "showMouse"), *escape = picture("escape");
    int hintX = v.x + rounded(38 * scale), hintY = v.y + v.height - rounded((38 + s->hintTitle * 1.4 + s->hintSubtitle * 1.4) * scale);
    if (hint) stretch(hint, target, (Rectangle){hintX, hintY, rounded(hint->width * s->hintTitle / 24 * scale), rounded(hint->height * s->hintTitle / 24 * scale)}, 255, 0);
    if (escape) stretch(escape, target, (Rectangle){hintX, hintY + rounded(s->hintTitle * 1.4 * scale), rounded(escape->width * s->hintSubtitle / 20 * scale), rounded(escape->height * s->hintSubtitle / 20 * scale)}, 128, 0);
    if (!pointerMode && motion && milliseconds() - lastMovement < 5000) {
        double x = v.x + v.width / 2.0, y = v.y + v.height * 0.72, radius = 32 * scale;
        drawArc(target, x, y, radius, 0, 2 * M_PI, 3 * scale, 0x33191919);
        drawArc(target, x, y, radius, -M_PI / 2, -M_PI / 2 + 2 * M_PI * fmin(1, abs(motion) / 175.0), 3 * scale, 0xcc00cc00);
        double direction = motion > 0 ? 1 : -1;
        drawLine(target, x - direction * 5 * scale, y - 8 * scale, x + direction * 5 * scale, y, 3 * scale, 0xcc00cc00);
        drawLine(target, x + direction * 5 * scale, y, x - direction * 5 * scale, y + 8 * scale, 3 * scale, 0xcc00cc00);
    }
    if (notice[0]) {
        int width = v.width - 40, y = v.y + v.height - 112;
        fill(target, v.x + 20, y, width, 52, 0xf01b2433)->cornerRadius = 8;
        drawText(&textFont, target, v.x + 32, y + 15, fittedText(&textFont, notice, width - 24), COLOR_INK);
    }
    clearClip();
    uint32_t startupElapsed = milliseconds() - startupTime;
    if (startupElapsed < 500) {
        uint32_t black = (uint32_t)rounded(255 * (1 - startupElapsed / 500.0)) << 24;
        drawGradient(target, 0, 0, shown->width, shown->height, black, black);
    }
    shown->isAnimating = fading || slideDirection || startupElapsed < 4200;
}
static void say(const char *message) { strlcpy(notice, message, sizeof notice); redrawWindow(window); }
static void changeSection(int next) {
    if (fading || next == section) return;
    slideDirection = 0; pendingSection = next; fading = 1; transitionTime = milliseconds();
    confirmsPower = 0; notice[0] = 0; redrawWindow(window);
}
static void moveSelection(int direction) {
    if (fading || grid) return;
    oldSection = section; oldPage = page();
    int count = gameSections[section].count;
    selected = (selected + direction + count) % count;
    if (page() != oldPage) { slideDirection = direction; transitionTime = milliseconds(); }
    hovered = -1; notice[0] = 0; confirmsPower = 0; redrawWindow(window);
}
static void turnPage(int direction) {
    if (fading || grid) return;
    oldSection = section; oldPage = page();
    selected = (page() + direction + pages()) % pages() * 4;
    slideDirection = direction; transitionTime = milliseconds();
    hovered = -1; notice[0] = 0; confirmsPower = 0; redrawWindow(window);
}

static char *copyOf(const char *text) { return text ? strdup(text) : NULL; }
static int isSame(const char *left, const char *right) { return left && right ? !strcmp(left, right) : left == right; }

// Makes the cards again after the emulators' games have changed, and stays with the card that is chosen, or else near it.
static void takeLists(void) {
    if (!hasNewLists || fading || slideDirection || dragging) return;
    hasNewLists = 0;
    // Of folders the path stays the same, whatever number their section has.
    const GameEntry *chosen = &gameSections[section].items[selected], *cell = gridSelected >= 0 ? entryOfGrid(gridSelected) : NULL;
    int label = chosen->label, cellLabel = cell ? cell->label : 0, parent = gameSections[section].parent;
    char *game = copyOf(chosen->game), *folder = copyOf(gameSections[section].folder), *inner = copyOf(gameSections[chosen->leadsTo].folder), *cellFolder = cell ? copyOf(gameSections[cell->leadsTo].folder) : NULL;
    makeCatalog();
    forgetFolderPictures();
    if (folder) section = sectionOfFolder(folder);
    if (section < 0) { section = parent; selected = 0; }
    const GameSection *list = &gameSections[section];
    if (selected >= list->count) selected = list->count - 1;
    for (int index = 0; index < list->count; index++) {
        const GameEntry *entry = &list->items[index];
        if (entry->label == label && isSame(entry->game, game) && isSame(gameSections[entry->leadsTo].folder, inner)) selected = index;
    }
    gridSelected = -1;
    for (int index = 0; cell && index < gridCount; index++) if (entryOfGrid(index)->label == cellLabel && isSame(gameSections[entryOfGrid(index)->leadsTo].folder, cellFolder)) gridSelected = index;
    free(game); free(folder); free(inner); free(cellFolder);
    hovered = -1; confirmsPower = 0;
    layout = makeLayout(window->width, window->height, letterbox, pages());
    redrawWindow(window);
}
static void askForLists(void);
static void hearList(int descriptor) {
    int number = 0, isBusy = 0;
    while (!lists[number].process || lists[number].descriptor != descriptor) number++;
    if (readList(number)) return;
    watchDescriptor(descriptor, NULL);
    for (int other = 0; other < COUNT(lists); other++) isBusy |= lists[other].process;
    if (isBusy) return;
    takeLists();
    if (asksAgain) askForLists();
}
// Without waiting for it: looking through many chips takes a while.
static void askForLists(void) {
    asksAgain = 0;
    for (int number = 0; number < COUNT(lists); number++) if (lists[number].process) { asksAgain = 1; return; }
    for (int number = 0; number < COUNT(programs); number++) if (programs[number].icon) {
        askForList(number);
        if (lists[number].process) watchDescriptor(lists[number].descriptor, hearList);
    }
}
// Whoever comes back may have been in an emulator, or added a game.
static void changeFocus(Window *shown) {
    static int wasAway;
    if (shown->isFocused && wasAway) askForLists();
    wasAway = !shown->isFocused;
}

static void finished(int status, const char *said) {
    raiseWindow(window);
    if (status) say(said[0] ? said : "The application did not start.");
    else redrawWindow(window);
}

static void hearProgram(int descriptor) {
    int number = 0, status = 0;
    while (programs[number].descriptor != descriptor) number++;
    char part[sizeof programs[number].said - 1];
    ssize_t count = read(descriptor, part, sizeof part);
    if (count > 0) { // of much only the end is kept
        int over = programs[number].length + (int)count - (int)sizeof part;
        if (over > 0) { memmove(programs[number].said, programs[number].said + over, (size_t)(programs[number].length - over)); programs[number].length -= over; }
        memcpy(programs[number].said + programs[number].length, part, (size_t)count);
        programs[number].length += (int)count;
        return;
    }
    watchDescriptor(descriptor, NULL); close(descriptor);
    if (programs[number].process) waitpid(programs[number].process, &status, 0);
    programs[number].process = programs[number].descriptor = 0;
    while (programs[number].length && programs[number].said[programs[number].length - 1] == '\n') programs[number].length--;
    programs[number].said[programs[number].length] = 0;
    programs[number].length = 0;
    finished(WIFEXITED(status) ? WEXITSTATUS(status) : -1, programs[number].said);
}
// 0, or a negated X51Error.
static int startProgram(int number, const char *argument, const char *configuration) {
    int output[2];
    if (pipe(output) < 0) return -errno;
    int process = fork();
    if (!process) {
        dup2(output[1], 1); dup2(output[1], 2); close(output[0]); close(output[1]);
        setpgid(0, 0); signal(SIGPIPE, SIG_DFL);
        execve(programs[number].path, (char *[]){(char *)programs[number].path, (char *)argument, (char *)configuration, NULL}, environ);
        perror(programs[number].path); _exit(127);
    }
    int failure = errno;
    close(output[1]);
    if (process < 0) { close(output[0]); return -failure; }
    programs[number].process = process; programs[number].descriptor = output[0];
    watchDescriptor(output[0], hearProgram);
    return 0;
}
// Goes to the program if it is running, and starts it if not. An emulator that is running is told which game is wanted.
static void launch(const char *path, const char *argument, const char *configuration) {
    int number = 0;
    while (strcmp(programs[number].path, path)) number++;
    const char *name = strrchr(path, '/') + 1;
    int channel = strcmp(name, "Browser") ? x51ConnectPort(name) : -1;
    if (channel >= 0) {
        char request[1 + X51_LONGEST_PATH] = "";       // p: play, c: configure, nothing: only be there
        if (argument) { request[0] = strcmp(argument, "--configure") ? 'p' : 'c'; strlcpy(request + 1, configuration, X51_LONGEST_PATH); }
        write(channel, request, sizeof request);
        if (programs[number].process) close(channel);   // its end is heard of already
        else {
            if (programs[number].descriptor) { watchDescriptor(programs[number].descriptor, NULL); close(programs[number].descriptor); }
            programs[number].descriptor = channel;
            watchDescriptor(channel, hearProgram);
        }
    }
    if (channel >= 0 || programs[number].process) tellServer(WindowActivate, name);
    else {
        int result = startProgram(number, argument, configuration);
        if (result < 0) { say(strerror(-result)); return; }
    }
    notice[0] = 0;
    tellServer(WindowHide, "");
}
static void launchVCS(MenuItem *item) { grid = 0; changeSection(ATARI); }
static void launchDcast(MenuItem *item) { grid = 0; changeSection(DREAMCAST); }
static void launchPS2(MenuItem *item) { grid = 0; changeSection(PLAYSTATION2); }
static void launchArcade(MenuItem *item) { grid = 0; changeSection(2); }
static void launchGame(const GameEntry *entry, int configureOnly) {
    char path[X51_LONGEST_PATH];
    const char *program = entry->item.path;
    if (!configuration(program, entry->game, path)) { say("Cannot create the game's launcher configuration."); return; }
    launch(program, configureOnly ? "--configure" : "--config", path);
}
static void configureGame(MenuItem *item) {
    if (fading || slideDirection) return;
    const GameEntry *entry = &gameSections[section].items[selected];
    if (grid) {
        if (gridSelected < 0) return;
        entry = entryOfGrid(gridSelected);
    }
    if (entry->game) launchGame(entry, 1); else say("Select an individual game to configure it.");
}
static void activateEntry(const GameEntry *entry) {
    if (fading || slideDirection) return;
    const LauncherItem *item = &entry->item;
    int number = entry->label;
    if (number == 6) { grid = 0; changeSection(ATARI); return; }
    if (entry->leadsTo) { grid = 0; changeSection(entry->leadsTo); return; }
    if (!grid && number >= 0) for (int index = 0; index < COUNT(launcherSections); index++) if (!strcmp(item->name, gameSections[index].name)) { changeSection(index); return; }
    if (grid && !item->action[0]) return;
    if (entry->game) { launchGame(entry, 0); return; }
    if (!strcmp(item->action, "quit")) { exit(0); }
    if (!strcmp(item->action, "emulator")) { launch(item->path, NULL, NULL); return; }
    if (!strcmp(item->name, "Arcade64")) { launch("/Apps/Arcade", NULL, NULL); return; }
    if (!strcmp(item->name, "Safari")) { launch("/Apps/Browser", NULL, NULL); return; }
    if (!strcmp(item->action, "restart") || !strcmp(item->action, "logout")) {
        if (confirmsPower != number + 1) { confirmsPower = number + 1; say("Select again to confirm; Up cancels."); return; }
        int result = x51SwitchPower(!strcmp(item->action, "restart") ? X51PowerRestart : X51PowerOff);
        say(strerror(-result)); return;
    }
    if (!strcmp(item->action, "sleep")) { say("Sleep is not available on X51. Q returns to the desktop."); }
}
static void selectItem(void) { activateEntry(&gameSections[section].items[selected]); }
static void back(void) { confirmsPower = 0; notice[0] = 0; if (grid) { grid = 0; hovered = -1; } else changeSection(gameSections[section].parent); redrawWindow(window); }
static void toggleLetterbox(MenuItem *item) {
    letterbox = !letterbox; letterboxItem->isChecked = letterbox;
    saveSetting("GameChanger", "Letterbox", letterbox ? "yes" : "no");
    redrawMenu(letterboxItem->menu); changedSize(window); redrawWindow(window);
}
static void pressKey(Window *shown, uint32_t usage, uint32_t modifiers) {
    if (usage == 0x14) exit(0);                       // Q
    if (usage == 0x29) { pointerMode = !pointerMode; tellServer(WindowPointerVisibility, pointerMode ? "visible" : "hidden"); hovered = -1; motion = 0; pointerX = -1; }
    else if (usage == 0x0a) { grid = !grid; hovered = -1; gridSelected = -1; gridScroll = 0; }
    else if (usage == 0x0f) { toggleLetterbox(NULL); return; }
    else if (usage == 0x50) moveSelection(-1);
    else if (usage == 0x4f) moveSelection(1);
    else if (usage == 0x52 || usage == 0x2a) back();
    else if (usage == 0x51 || usage == 0x28 || usage == 0x2c) {
        if (grid) { if (hovered >= 0) { gridSelected = hovered; activateEntry(entryOfGrid(hovered)); } }
        else selectItem();
    }
    redrawWindow(shown);
}
static void useControllers(void) { takeControllerKeys(window, 0x2A); }
static void pointer(Window *shown, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    if (kind == WindowPointerLeft) { hovered = -1; pointerX = -1; redrawWindow(shown); return; }
    if (kind == WindowPointerMoved) {
        if (pointerMode) {
            hovered = -1;
            int count = grid ? gridCount : gameSections[section].count - page() * 4;
            if (!grid && count > 4) count = 4;
            for (int index = 0; index < count; index++) if (contains(grid ? gridCell(index) : layout.cards[index], x, y)) hovered = index;
            if (!grid && hovered >= 0) selected = page() * 4 + hovered;
        } else if (pointerX >= 0 && contains(layout.viewport, x, y)) {
            int difference = x - pointerX;
            if (difference && (difference < 0) != (motion < 0)) motion = 0;
            motion += difference;
            if (difference) lastMovement = milliseconds();
            if (abs(motion) >= 175) { moveSelection(motion > 0 ? 1 : -1); motion = 0; }
        }
        pointerX = x; redrawWindow(shown); return;
    }
    if (kind == WindowButtonDown) {
        if (button == 1) { back(); return; }
        if (button == 2) { selectItem(); return; }
        if (button != 0 || !contains(layout.viewport, x, y)) return;
        dragX = x; dragging = 1;
    }
    if (kind != WindowButtonUp || button != 0 || !dragging) return;
    dragging = 0;
    if (!contains(layout.viewport, x, y)) return;
    if (!pointerMode) { selectItem(); return; }
    if (abs(x - dragX) > rounded(50 * layout.scale)) { moveSelection(x < dragX ? 1 : -1); return; }
    if (grid) {
        for (int index = 0; index < gridCount; index++) if (contains(gridCell(index), x, y)) { gridSelected = index; redrawWindow(shown); activateEntry(entryOfGrid(index)); return; }
    } else {
        int count = gameSections[section].count - page() * 4;
        for (int index = 0; index < count && index < 4; index++) if (contains(layout.cards[index], x, y)) { selected = page() * 4 + index; selectItem(); return; }
        if (pages() > 1) for (int index = 0; index < layout.dotCount; index++) if (contains(layout.dots[index], x, y)) { selected = index * 4; redrawWindow(shown); return; }
        if (pages() > MOST_DOTS) for (int side = 0; side < 2; side++) if (contains(layout.arrows[side], x, y)) { turnPage(side ? 1 : -1); return; }
    }
    uint32_t now = milliseconds();
    if (lastClick && now - lastClick < 400) { back(); lastClick = 0; } else lastClick = now;
}
static void scroll(Window *shown, int lines, int points) {
    if (grid) {
        gridScroll += points ? points : lines * rounded(32 * gridScale());
        if (gridScroll < 0) gridScroll = 0;
        if (gridScroll > gridScrollLimit()) gridScroll = gridScrollLimit();
        hovered = -1;
        redrawWindow(shown);
    } else if (lines) moveSelection(lines > 0 ? 1 : -1);
}
static void tick(void) { if (motion && milliseconds() - lastMovement >= 5000) motion = 0; takeLists(); redrawWindow(window); }
static void displayChanged(int width, int height) { resizeWindow(window, width, height); }
static int checkLayouts(void) {
    const int sizes[][2] = {{640,480},{800,600},{1024,768},{1280,720},{1280,800},{1366,768},{1366,1024},{1440,810},{1600,900},{1920,1080},{1920,1200},{2048,1152},{2560,1080},{2560,1440},{2880,1620},{3440,1440},{3840,2160},{5120,1440},{5120,2880}};
    for (int index = 0; index < COUNT(sizes); index++) for (int boxed = 0; boxed < 2; boxed++) {
        Layout one = makeLayout(sizes[index][0], sizes[index][1], boxed, 4);
        Rectangle v = one.viewport;
        for (int card = 0; card < 4; card++) {
            Rectangle r = one.cards[card], icon = one.icons[card];
            if (!contains(v, r.x, r.y) || !contains(v, r.x + r.width - 1, r.y + r.height - 1) || icon.width != icon.height || !contains(r, icon.x, icon.y)) return 1;
            if (card && one.cards[card - 1].x + one.cards[card - 1].width > r.x) return 2;
        }
        for (int dot = 0; dot < one.dotCount; dot++) if (!contains(v, one.dots[dot].x, one.dots[dot].y)) return 3;
        for (int count = MOST_DOTS; count <= MOST_DOTS + 1; count++) {
            Layout many = makeLayout(sizes[index][0], sizes[index][1], boxed, count);
            for (int dot = 0; dot < many.dotCount; dot++) if (many.dots[dot].y != many.dots[0].y || !contains(v, many.dots[dot].x, many.dots[dot].y)) return 5;
            if (many.dotCount != (count > MOST_DOTS ? 0 : count)) return 6;
            for (int side = 0; side < 2 && !many.dotCount; side++) {
                Rectangle r = many.arrows[side];
                if (!contains(v, r.x, r.y) || !contains(v, r.x + r.width - 1, r.y + r.height - 1) || r.y < one.cards[0].y + one.cards[0].height) return 7;
            }
        }
        if (boxed && abs(v.width * 9 - v.height * 16) > 16) return 4;
        printf("%dx%d %s: %d,%d %dx%d, square icons %d\n", sizes[index][0], sizes[index][1], boxed ? "letterbox" : "widescreen", v.x, v.y, v.width, v.height, one.icons[0].width);
    }
    puts("GameChanger: all 38 layouts passed");
    return 0;
}
int main(int count, char **arguments) {
    if (count > 1 && !strcmp(arguments[1], "--check-layout")) return checkLayouts();
    for (int number = 0; number < COUNT(programs); number++) if (programs[number].icon) askForList(number);
    for (int number = 0; number < COUNT(programs); number++) while (lists[number].process) readList(number);
    hasNewLists = 0;
    makeCatalog();
    startApplication("GameChanger");
    if (!readArtwork()) { fprintf(stderr, "GameChanger: cannot read /System/GameChanger/Artwork\n"); return 1; }
    char setting[8];
    letterbox = loadSetting("GameChanger", "Letterbox", setting, sizeof setting) > 0 && setting[0] == 'y';
    if (count > 1 && !strcmp(arguments[1], "--letterbox")) letterbox = 1;
    if (count > 1 && !strcmp(arguments[1], "--widescreen")) letterbox = 0;
    struct X51DisplayInformation display = readDisplay();
    window = createWindow("Game Changer", display.width, display.height, WindowStyleWhole);
    window->x = window->y = 0;
    window->draw = draw; window->resized = changedSize; window->pointerEvent = pointer;
    window->focusChanged = changeFocus;
    window->keyPressed = pressKey; window->scrolledFinely = scroll;
    Menu *menu = createMainMenu("GameChanger", "Game Changer, with its original artwork and catalog, for X51.");
    addMenuItem(menu, "Atari 2600 Games", 'v', launchVCS);
    addMenuItem(menu, "Arcade Games", 'a', launchArcade);
    addMenuItem(menu, "Dreamcast Games", 'd', launchDcast);
    addMenuItem(menu, "PlayStation 2 Games", 'p', launchPS2);
    addMenuItem(menu, "Configure Selected Game", 'c', configureGame);
    letterboxItem = addMenuItem(menu, "Letterbox 16:9", 'l', toggleLetterbox);
    letterboxItem->isChecked = letterbox;
    addMenuItem(menu, "Quit", 'q', quitProgram); showMainMenu(menu);
    tellServer(WindowPointerVisibility, "visible");
    startupTime = milliseconds();
    srand(startupTime);
    for (int index = 0; index < 4; index++) {
        startupDelay[index] = 0.1 + (rand() % 101) / 1000.0;
        startupHeight[index] = 25 + rand() % 51;
    }
    watchDisplay(displayChanged); repeatEvery(1000, tick); repeatEvery(33, useControllers);
    runApplication();
    return 0;
}
