// ls: what is in directories. -l details, -a names that start with a dot, -1 one to a line.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "X51.h"

typedef struct { char *name; struct X51FileInformation information; } Listed;
static int showsDetails, showsHidden, showsOnePerLine;

static int compareListed(const void *left, const void *right) { return strcasecmp(((const Listed *)left)->name, ((const Listed *)right)->name); }

static void printDetails(const char *path, const Listed *item) {
    static const char kinds[] = "?-dlcpts";
    const struct X51FileInformation *information = &item->information;
    char permissions[10], date[32];
    for (int bit = 0; bit < 9; bit++) permissions[bit] = information->permissions >> (8 - bit) & 1 ? "rwx"[bit % 3] : '-';
    permissions[9] = 0;
    time_t modified = (time_t)information->modifiedTime;
    strftime(date, sizeof date, "%b %e %Y %H:%M", localtime(&modified));
    printf("%c%s%c %3u %4u %4u %9u %s %s", kinds[information->kind & 7], permissions, information->attributeBytes ? '@' : ' ', information->linkCount,
           information->owner, information->group, information->size, date, item->name);
    if (information->kind == X51KindSymbolicLink) {
        char target[X51_LONGEST_PATH];
        ssize_t length = readlink(path, target, sizeof target - 1);
        if (length > 0) { target[length] = 0; printf(" -> %s", target); }
    }
    putchar('\n');
}

static int listDirectory(const char *path) {
    DIR *directory = opendir(path);
    if (!directory) { perror(path); return 1; }
    Listed *items = NULL;
    size_t count = 0, capacity = 0, longest = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] == '.' && !showsHidden) continue;
        if (count == capacity) { capacity = capacity ? capacity * 2 : 32; items = realloc(items, capacity * sizeof *items); if (!items) { perror("ls"); exit(1); } }
        char *fullPath = malloc(strlen(path) + strlen(entry->d_name) + 2);
        snprintf(fullPath, strlen(path) + strlen(entry->d_name) + 2, "%s/%s", path, entry->d_name);
        items[count].name = strdup(entry->d_name);
        items[count].information.kind = entry->d_type;
        if (showsDetails) x51FileInformation(fullPath, &items[count].information, 0);
        free(fullPath);
        if (strlen(entry->d_name) > longest) longest = strlen(entry->d_name);
        count++;
    }
    closedir(directory);
    if (count) qsort(items, count, sizeof *items, compareListed);
    struct X51TerminalSettings settings;
    size_t width = x51GetTerminalSettings(1, &settings) == 0 && !showsOnePerLine ? settings.columns : 0, columns = width / (longest + 3);
    if (columns == 0) columns = 1;
    size_t rows = (count + columns - 1) / columns;
    if (showsDetails) {
        for (size_t index = 0; index < count; index++) {
            char *fullPath = malloc(strlen(path) + strlen(items[index].name) + 2);
            snprintf(fullPath, strlen(path) + strlen(items[index].name) + 2, "%s/%s", path, items[index].name);
            printDetails(fullPath, &items[index]);
            free(fullPath);
        }
    } else {
        for (size_t row = 0; row < rows; row++) {
            for (size_t index = row; index < count; index += rows) {
                char shown[130];
                snprintf(shown, sizeof shown, "%s%s", items[index].name, items[index].information.kind == X51KindDirectory && width ? "/" : "");
                if (index + rows < count) printf("%-*s", (int)longest + 3, shown); else fputs(shown, stdout);
            }
            putchar('\n');
        }
    }
    return 0;
}

int main(int count, char **arguments) {
    int status = 0, first = 1;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        for (const char *option = arguments[first] + 1; *option; option++) {
            if (*option == 'l') showsDetails = 1; else if (*option == 'a') showsHidden = 1; else if (*option == '1') showsOnePerLine = 1;
            else { fprintf(stderr, "ls: unknown option -%c\n", *option); return 2; }
        }
    }
    if (first == count) return listDirectory(".");
    for (int index = first; index < count; index++) {
        Listed item = { arguments[index], { 0 } };
        int result = x51FileInformation(arguments[index], &item.information, !showsDetails);
        if (result < 0) { fprintf(stderr, "ls: %s: %s\n", arguments[index], strerror(-result)); status = 1; continue; }
        if (item.information.kind != X51KindDirectory) { if (showsDetails) printDetails(arguments[index], &item); else puts(arguments[index]); continue; }
        if (count - first > 1) printf("%s:\n", arguments[index]);
        status |= listDirectory(arguments[index]);
    }
    return status;
}
