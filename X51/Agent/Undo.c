// What the files held before the agent's tools changed them, prompt by prompt, for /undo, /rewind
// and /retry. What commands change is not in it.
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Agent.h"

#define MOST_TURNS 50
typedef struct Kept { char *path, *bytes; size_t length; int wasThere, problem; struct Kept *next; } Kept;    // the last one first
typedef struct { Kept *files; unsigned epoch; int index; char *prompt; } Turn;
static Turn turns[MOST_TURNS];
static int turnCount;

static void dropFiles(Turn *turn) {
    for (Kept *kept = turn->files, *next; kept; kept = next) { next = kept->next; free(kept->path); free(kept->bytes); free(kept); }
    turn->files = NULL;
}
static void dropTurn(Turn *turn) { dropFiles(turn); free(turn->prompt); }

void clearUndo(void) { while (turnCount) dropTurn(&turns[--turnCount]); }

void beginUndo(unsigned epoch, int index, const char *prompt) {
    if (turnCount == MOST_TURNS) { dropTurn(&turns[0]); memmove(turns, turns + 1, (size_t)--turnCount * sizeof turns[0]); }
    turns[turnCount++] = (Turn){ NULL, epoch, index, copyOf(prompt) };
}

void recordUndo(const char *path) {
    char full[X51_LONGEST_PATH];
    struct X51FileInformation information;
    if (!turnCount) return;
    Turn *turn = &turns[turnCount - 1];
    makeAbsolute(path, full);
    for (const Kept *kept = turn->files; kept; kept = kept->next) if (strcmp(kept->path, full) == 0) return;
    Kept *kept = mustHave(calloc(1, sizeof *kept));
    kept->path = copyOf(full);
    int file = open(full, O_RDONLY | O_CLOEXEC);
    kept->wasThere = file >= 0 || errno != ENOENT;
    if (file < 0) kept->problem = kept->wasThere ? errno : 0;
    else if (x51DescriptorInformation(file, &information) < 0 || information.size > LARGEST_FILE) kept->problem = X51ErrorFileTooLarge;
    else {
        kept->bytes = mustHave(malloc((size_t)information.size + 1));
        for (ssize_t count; kept->length < information.size && (count = read(file, kept->bytes + kept->length, (size_t)information.size - kept->length)) > 0;) kept->length += (size_t)count;
        if (kept->length < information.size) kept->problem = EIO;
        kept->bytes[kept->length] = 0;
    }
    if (file >= 0) close(file);
    kept->next = turn->files;
    turn->files = kept;
}

static int restore(Turn *turn, X51Text *output) {
    int count = 0;
    for (const Kept *kept = turn->files; kept; kept = kept->next, count++) {
        int status = kept->problem;
        if (kept->wasThere) {
            if (!status) status = makeFoldersFor(kept->path);
            if (!status) status = writeWholeFile(kept->path, kept->bytes, kept->length);
            if (status) x51AddFormat(output, "could not restore %s: %s\n", kept->path, strerror(status)); else x51AddFormat(output, "restored %s\n", kept->path);
        } else if (unlink(kept->path) == 0) x51AddFormat(output, "removed %s (it did not exist before)\n", kept->path);
        else if (errno != ENOENT) x51AddFormat(output, "could not remove %s: %s\n", kept->path, strerror(errno));
    }
    dropFiles(turn);
    return count;
}

int undoLast(X51Text *output) {
    for (int index = turnCount - 1; index >= 0; index--) if (turns[index].files) return restore(&turns[index], output);
    return 0;
}

int countUndoPrompts(unsigned epoch) {
    int count = 0;
    for (int index = 0; index < turnCount; index++) count += turns[index].epoch == epoch;
    return count;
}

static int turnOf(unsigned epoch, int number) {
    for (int index = 0; index < turnCount; index++) if (turns[index].epoch == epoch && number-- == 0) return index;
    return -1;
}

UndoPrompt undoPromptAt(unsigned epoch, int number) {
    int index = turnOf(epoch, number), count = 0;
    if (index < 0) return (UndoPrompt){ 0, 0, "" };
    for (const Kept *kept = turns[index].files; kept; kept = kept->next) count++;
    return (UndoPrompt){ turns[index].index, count, turns[index].prompt };
}

void rewindTo(unsigned epoch, int number, X51Text *output) {
    int first = turnOf(epoch, number);
    while (first >= 0 && turnCount > first) { restore(&turns[turnCount - 1], output); dropTurn(&turns[--turnCount]); }
}

// MARK: - What has changed

#define AROUND 2                // lines shown before and after a change
#define LARGEST_TABLE 4000000   // larger than this, everything between the first change and the last counts as one
#define MOST_SHOWN 400          // lines

typedef struct { const char *text; int length; } Line;
static Line *readLines(const char *text, int *count) {
    Line *lines = NULL;
    for (*count = 0; *text; (*count)++) {
        int length = (int)strcspn(text, "\n");
        if (*count % 256 == 0) lines = mustHave(realloc(lines, (size_t)(*count + 256) * sizeof *lines));
        lines[*count] = (Line){ text, length };
        text += length + (text[length] == '\n');
    }
    return lines;
}
static int isSame(const Line *left, const Line *right) { return left->length == right->length && memcmp(left->text, right->text, (size_t)left->length) == 0; }

void addDifference(const char *old, const char *new, X51Text *output) {
    int oldCount, newCount, start = 0, oldEnd, newEnd, shownCount = 0;
    Line *oldLines = readLines(old, &oldCount), *newLines = readLines(new, &newCount);
    while (start < oldCount && start < newCount && isSame(&oldLines[start], &newLines[start])) start++;
    for (oldEnd = oldCount, newEnd = newCount; oldEnd > start && newEnd > start && isSame(&oldLines[oldEnd - 1], &newLines[newEnd - 1]); oldEnd--) newEnd--;
    if (start == oldEnd && start == newEnd) { free(oldLines); free(newLines); return; }
    const int rows = oldEnd - start, columns = newEnd - start;
    // How many lines are the same from here on: the longest way through both.
    int *table = (long long)(rows + 1) * (columns + 1) <= LARGEST_TABLE ? mustHave(calloc((size_t)((rows + 1) * (columns + 1)), sizeof *table)) : NULL;
    #define AT(row, column) table[(row) * (columns + 1) + (column)]
    for (int row = rows - 1; table && row >= 0; row--) for (int column = columns - 1; column >= 0; column--) {
        AT(row, column) = isSame(&oldLines[start + row], &newLines[start + column]) ? AT(row + 1, column + 1) + 1 : AT(row + 1, column) > AT(row, column + 1) ? AT(row + 1, column) : AT(row, column + 1);
    }
    for (int index = start > AROUND ? start - AROUND : 0; index < start; index++) x51AddFormat(output, "%5d   %.*s\n", index + 1, newLines[index].length, newLines[index].text);
    int row = 0, column = 0;
    while ((row < rows || column < columns) && shownCount < MOST_SHOWN) {
        const Line *left = &oldLines[start + row], *right = &newLines[start + column];
        if (table && row < rows && column < columns && isSame(left, right)) {
            int run = 0;
            while (row + run < rows && column + run < columns && isSame(left + run, right + run)) run++;
            for (int index = 0; index < run; index++) {
                if (run > 2 * AROUND + 1 && index == AROUND) { x51AddText(output, "      ...\n"); index = run - AROUND; }
                x51AddFormat(output, "%5d   %.*s\n", start + column + index + 1, right[index].length, right[index].text);
            }
            row += run;
            column += run;
        } else if (row < rows && (column == columns || !table || AT(row + 1, column) >= AT(row, column + 1))) { x51AddFormat(output, "%5d - %.*s\n", start + ++row, left->length, left->text); shownCount++; }
        else { x51AddFormat(output, "%5d + %.*s\n", start + ++column, right->length, right->text); shownCount++; }
    }
    #undef AT
    if (row < rows || column < columns) x51AddFormat(output, "      ... %d more lines\n", rows - row + columns - column);
    else for (int index = newEnd; index < newEnd + AROUND && index < newCount; index++) x51AddFormat(output, "%5d   %.*s\n", index + 1, newLines[index].length, newLines[index].text);
    free(table);
    free(oldLines);
    free(newLines);
}

static int isTextOnly(const char *bytes, size_t length) { return !length || !memchr(bytes, 0, length); }

void addChanges(X51Text *output) {
    for (int turn = 0; turn < turnCount; turn++) for (const Kept *kept = turns[turn].files; kept; kept = kept->next) {
        int isFirst = 1;
        for (int before = 0; before < turn; before++) for (const Kept *other = turns[before].files; other; other = other->next) isFirst &= strcmp(other->path, kept->path) != 0;
        if (!isFirst || kept->problem) continue;
        X51Text now = { 0 }, change = { 0 };
        int status = readWholeFile(kept->path, &now);
        const char *what = !kept->wasThere ? "added" : status == ENOENT ? "removed" : "changed";
        if (!kept->wasThere && status == ENOENT) continue;
        if ((status && status != ENOENT) || !isTextOnly(kept->bytes, kept->length)) x51AddFormat(output, "%s: %s, but it is not text\n", kept->path, what);
        else {
            addDifference(kept->bytes ? kept->bytes : "", x51TextOf(&now), &change);
            if (change.length || !kept->wasThere || status) x51AddFormat(output, "%s (%s)\n%s", kept->path, what, x51TextOf(&change));
        }
        x51FreeText(&now);
        x51FreeText(&change);
    }
}
