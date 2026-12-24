// The tool apply_patch, with the patches GPT models know from Codex:
//     *** Begin Patch / *** Add File: / *** Delete File: / *** Update File: / *** Move to: / @@ / *** End Patch
// Everything is worked out first; nothing is written unless all of it fits.
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Agent.h"

typedef struct { char **items; int count, capacity; } Lines;
static void addLine(Lines *lines, const char *text, size_t length) {
    if (lines->count == lines->capacity) lines->items = mustHave(realloc(lines->items, (size_t)(lines->capacity = lines->capacity ? lines->capacity * 2 : 64) * sizeof *lines->items));
    lines->items[lines->count++] = mustHave(strndup(text, length));
}
static void freeLines(Lines *lines) { while (lines->count) free(lines->items[--lines->count]); free(lines->items); *lines = (Lines){ NULL, 0, 0 }; }
static Lines splitLines(const char *text) {
    Lines lines = { NULL, 0, 0 };
    while (*text) {
        size_t length = strcspn(text, "\n");
        addLine(&lines, text, length && text[length - 1] == '\r' ? length - 1 : length);
        text += length + (text[length] == '\n');
    }
    return lines;
}

static size_t trimmedLength(const char *text) { size_t length = strlen(text); while (length && strchr(" \t\r", text[length - 1])) length--; return length; }
static int isLine(const char *line, const char *wanted) { line += strspn(line, " \t"); return trimmedLength(line) == strlen(wanted) && strncmp(line, wanted, strlen(wanted)) == 0; }
static int isHeader(const char *line) { return strncmp(line, "*** ", 4) == 0 && !isLine(line, "*** End of File"); }
static char *restAfter(const char *line, const char *start) {      // NULL if it does not begin so; the caller frees it
    if (strncmp(line, start, strlen(start)) != 0) return NULL;
    line += strlen(start);
    line += strspn(line, " \t");
    return mustHave(strndup(line, trimmedLength(line)));
}

// Where these lines are; the second time blanks at their ends do not count. -1: nowhere.
static int findLines(const Lines *file, char *const *wanted, int count, int from) {
    for (int isLoose = 0; isLoose < 2; isLoose++) for (int start = from; start + count <= file->count; start++) {
        int index = 0;
        for (; index < count; index++) {
            const char *left = file->items[start + index], *right = wanted[index];
            size_t length = isLoose ? trimmedLength(left) : strlen(left);
            if (length != (isLoose ? trimmedLength(right) : strlen(right)) || strncmp(left, right, length) != 0) break;
        }
        if (index == count) return start;
    }
    return -1;
}

// Applies the hunks `body` to the file. Whether they fit.
static int updateFile(Lines *file, char *const *body, int count, X51Text *problem) {
    int cursor = 0;
    for (int at = 0; at < count;) {
        if (strncmp(body[at], "@@", 2) == 0) {
            char *anchor = restAfter(body[at++], "@@");
            size_t length = strlen(anchor);
            if (length > 2 && strcmp(anchor + length - 2, "@@") == 0) { anchor[length - 2] = 0; anchor[trimmedLength(anchor)] = 0; }
            if (*anchor) {
                int found = cursor;
                while (found < file->count && !strstr(file->items[found], anchor)) found++;
                if (found == file->count) { x51AddFormat(problem, "anchor not found: %s", anchor); free(anchor); return 0; }
                cursor = found;     // a hunk usually begins with that line itself
            }
            free(anchor);
        }
        int end = at, wantedCount = 0;
        while (end < count && strncmp(body[end], "@@", 2) != 0) end++;
        char **wanted = mustHave(calloc((size_t)(end - at) + 1, sizeof *wanted));
        for (int index = at; index < end; index++) {
            char kind = body[index][0];
            if (isLine(body[index], "*** End of File")) continue;
            if (kind && !strchr(" +-", kind)) { x51AddFormat(problem, "bad hunk line (needs ' ', '-' or '+' prefix): %s", body[index]); free(wanted); return 0; }
            if (kind != '+') wanted[wantedCount++] = body[index] + (kind != 0);
        }
        int place = wantedCount ? findLines(file, wanted, wantedCount, cursor) : file->count;
        if (place < 0) {
            x51AddText(problem, "hunk does not match:");
            for (int index = 0; index < wantedCount; index++) x51AddFormat(problem, "\n%s", wanted[index]);
            free(wanted);
            return 0;
        }
        free(wanted);
        Lines changed = { NULL, 0, 0 };
        for (int index = 0; index < place; index++) addLine(&changed, file->items[index], strlen(file->items[index]));
        for (int index = at; index < end; index++) {
            char kind = body[index][0];
            if (isLine(body[index], "*** End of File")) continue;
            if (kind == '+') addLine(&changed, body[index] + 1, strlen(body[index] + 1));
            else { if (kind != '-') addLine(&changed, file->items[place], strlen(file->items[place])); place++; }     // as the file has it
        }
        cursor = changed.count;
        for (; place < file->count; place++) addLine(&changed, file->items[place], strlen(file->items[place]));
        freeLines(file);
        *file = changed;
        at = end;
    }
    return 1;
}

typedef struct { char *path, *from; X51Text text; int isGone; } Change;    // from: the name it had

int patchTool(const X51Json *input, X51Text *output) {
    const char *patch = x51JsonTextOf(input, "patch");
    Change *changes = NULL;
    int changeCount = 0, at = 0, isGood = 1;
    X51Text summary = { 0 };
    if (!patch) return missing(output, "patch");
    Lines lines = splitLines(patch);
    while (at < lines.count && !isLine(lines.items[at], "*** Begin Patch")) at++;
    if (at++ == lines.count) { x51AddText(output, "patch must start with '*** Begin Patch'"); isGood = 0; }
    while (isGood && at < lines.count && !isLine(lines.items[at], "*** End Patch")) {
        const char *line = lines.items[at++];
        char *path;
        Change change = { NULL, NULL, { 0 }, 0 };
        if ((path = restAfter(line, "*** Add File:"))) {
            for (; at < lines.count && !isHeader(lines.items[at]); at++) x51AddFormat(&change.text, "%s\n", lines.items[at] + (lines.items[at][0] == '+'));
            if (!change.text.length) x51AddText(&change.text, "\n");       // a file with nothing in it is one empty line
            x51AddFormat(&summary, "A %s\n", path);
        } else if ((path = restAfter(line, "*** Delete File:"))) {
            struct X51FileInformation information;
            if (x51FileInformation(path, &information, 1) < 0 || information.kind != X51KindFile) { x51AddFormat(output, "cannot delete %s: no such file", path); isGood = 0; }
            change.isGone = 1;
            x51AddFormat(&summary, "D %s\n", path);
        } else if ((path = restAfter(line, "*** Update File:"))) {
            X51Text old = { 0 }, problem = { 0 };
            char *target = at < lines.count ? restAfter(lines.items[at], "*** Move to:") : NULL;
            int status = readWholeFile(path, &old), start = at += target != NULL;
            while (at < lines.count && !isHeader(lines.items[at])) at++;
            Lines file = splitLines(x51TextOf(&old));
            if (status) { x51AddFormat(output, "cannot read %s: %s", path, strerror(status)); isGood = 0; }
            else if (!updateFile(&file, lines.items + start, at - start, &problem)) { x51AddFormat(output, "%s: %s", path, x51TextOf(&problem)); isGood = 0; }
            for (int index = 0; index < file.count; index++) x51AddFormat(&change.text, "%s\n", file.items[index]);
            freeLines(&file);
            x51FreeText(&old);
            x51FreeText(&problem);
            if (target) { x51AddFormat(&summary, "R %s -> %s\n", path, target); change.from = path; path = target; } else x51AddFormat(&summary, "M %s\n", path);
        } else {
            if (trimmedLength(line)) { x51AddFormat(output, "unexpected line in patch: %s", line); isGood = 0; }
            continue;
        }
        change.path = path;
        changes = mustHave(realloc(changes, (size_t)(changeCount + 1) * sizeof *changes));
        changes[changeCount++] = change;
    }
    if (isGood && !changeCount) { x51AddText(output, "patch contains no file changes"); isGood = 0; }
    for (int index = 0; isGood && index < changeCount; index++) { recordUndo(changes[index].path); if (changes[index].from) recordUndo(changes[index].from); }
    for (int index = 0; isGood && index < changeCount; index++) {
        const Change *change = &changes[index];
        int status = change->isGone ? (unlink(change->path) < 0 ? errno : 0) : makeFoldersFor(change->path);
        if (!status && !change->isGone) status = writeWholeFile(change->path, x51TextOf(&change->text), change->text.length);
        if (!status && change->from && strcmp(change->from, change->path) != 0 && unlink(change->from) < 0) status = errno;
        if (status) { fail(output, change->path, status); isGood = 0; }
    }
    if (isGood) x51AddBytes(output, summary.bytes, summary.length - 1);
    while (changeCount) { free(changes[--changeCount].path); free(changes[changeCount].from); x51FreeText(&changes[changeCount].text); }
    free(changes);
    freeLines(&lines);
    x51FreeText(&summary);
    return !isGood;
}
