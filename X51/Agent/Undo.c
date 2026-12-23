// What the files held before the agent's tools changed them, prompt by prompt, for /undo, /rewind
// and /retry. What commands change is not in it.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Rows.h"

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

#define AROUND 3                // lines shown before and after a change
#define LARGEST_TABLE 4000000   // larger than this, everything between the first change and the last counts as one
#define MOST_SHOWN 400          // lines of a file, for /diff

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

typedef struct { char sign; int number; Line line; } Step;     // from the old file to the new one; number: in the one it is from

static const char *countLines(int count, char text[32]) { snprintf(text, 32, "%d line%s", count, count == 1 ? "" : "s"); return text; }

static void addStep(Rows *rows, const Step *step, const char *ending) {
    static const X51ScreenStyle dim = { X51_PALETTE(8), 0, 0 }, gone = { X51_COLOR(0xFF7B72), 0, X51_MARK_BOLD }, added = { X51_COLOR(0x7EE787), 0, X51_MARK_BOLD };
    char number[16], sign[3] = { step->sign, ' ', 0 };
    Row *row = addRow(rows);
    Rows code = { NULL, 0, NULL, 0 };
    char *text = mustHave(strndup(step->line.text, (size_t)step->line.length));
    row->paper = step->sign == '-' ? X51_COLOR(0x4B1212) : step->sign == '+' ? X51_COLOR(0x123D16) : 0;
    snprintf(number, sizeof number, "%5d ", step->number);
    addWords(row, number, dim);
    X51ScreenStyle style = step->sign == '-' ? gone : step->sign == '+' ? added : dim;
    addWords(row, sign, style);
    style.marks = 0;
    if (step->sign == ' ') style.ink = 0;
    if (addCode(&code, text, ending)) addPart(row, &code.rows[0], 0, code.rows[0].text.length);
    else for (const char *place = text; *place; place++) if (*place != '\r') addSpan(row, *place == '\t' ? "    " : place, *place == '\t' ? 4 : 1, style, 0);
    freeRows(&code);
    free(text);
}

Difference addDifference(Rows *rows, const char *path, const char *old, const char *new, int limit, int hasHeader) {
    int oldCount, newCount, start = 0, oldEnd, newEnd, stepCount = 0;
    Difference difference = { 0, 0 };
    const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path, *ending = strrchr(name, '.') ? strrchr(name, '.') + 1 : "";
    Line *oldLines = readLines(old ? old : "", &oldCount), *newLines = readLines(new, &newCount);
    while (start < oldCount && start < newCount && isSame(&oldLines[start], &newLines[start])) start++;
    for (oldEnd = oldCount, newEnd = newCount; oldEnd > start && newEnd > start && isSame(&oldLines[oldEnd - 1], &newLines[newEnd - 1]); oldEnd--) newEnd--;
    const int across = oldEnd - start, down = newEnd - start, first = start > AROUND ? start - AROUND : 0;
    Step *steps = mustHave(malloc((size_t)(across + down + 2 * AROUND + 1) * sizeof *steps));
    if (across || down) {
        // How many lines are the same from here on: the longest way through both.
        int *table = (long long)(across + 1) * (down + 1) <= LARGEST_TABLE ? mustHave(calloc((size_t)((across + 1) * (down + 1)), sizeof *table)) : NULL;
        #define AT(row, column) table[(row) * (down + 1) + (column)]
        for (int row = across - 1; table && row >= 0; row--) for (int column = down - 1; column >= 0; column--) {
            AT(row, column) = isSame(&oldLines[start + row], &newLines[start + column]) ? AT(row + 1, column + 1) + 1 : AT(row + 1, column) > AT(row, column + 1) ? AT(row + 1, column) : AT(row, column + 1);
        }
        for (int index = first; index < start; index++) steps[stepCount++] = (Step){ ' ', index + 1, newLines[index] };
        for (int row = 0, column = 0; row < across || column < down;) {
            if (table && row < across && column < down && isSame(&oldLines[start + row], &newLines[start + column])) { steps[stepCount++] = (Step){ ' ', start + column + 1, newLines[start + column] }; row++; column++; }
            else if (row < across && (column == down || !table || AT(row + 1, column) >= AT(row, column + 1))) { steps[stepCount++] = (Step){ '-', start + row + 1, oldLines[start + row] }; row++; difference.removed++; }
            else { steps[stepCount++] = (Step){ '+', start + column + 1, newLines[start + column] }; column++; difference.added++; }
        }
        #undef AT
        free(table);
        for (int index = newEnd; index < newEnd + AROUND && index < newCount; index++) steps[stepCount++] = (Step){ ' ', index + 1, newLines[index] };
    }
    const X51ScreenStyle dim = { X51_PALETTE(8), 0, 0 }, plain = { 0, 0, 0 };
    if (hasHeader) {
        char addedText[32], removedText[32];
        Row *row = addRow(rows);
        addWords(row, "⎿ ", dim);
        addWords(row, path, (X51ScreenStyle){ 0, 0, X51_MARK_BOLD });
        addWords(row, ": ", plain);
        countLines(difference.added, addedText);
        countLines(difference.removed, removedText);
        if (difference.added) { addWords(row, "Added ", plain); addWords(row, addedText, plain); }
        if (difference.removed) { addWords(row, difference.added ? ", removed " : "Removed ", plain); addWords(row, removedText, plain); }
        if (!difference.added && !difference.removed) addWords(row, "No changes", plain);
    }
    // Only what is near a change; between such parts there is a sign for what is left out.
    int shownCount = 0, wantedCount = 0, last = -1;
    for (int index = 0; index < stepCount; index++) {
        int isNear = 0;
        for (int near = index > AROUND ? index - AROUND : 0; near <= index + AROUND && near < stepCount; near++) isNear |= steps[near].sign != ' ';
        if (!isNear || ++wantedCount > limit) continue;
        if (last >= 0 && last != index - 1) addWords(addRow(rows), "      ⋮", dim);
        addStep(rows, &steps[index], ending);
        shownCount++;
        last = index;
    }
    if (wantedCount > shownCount) { char text[64]; snprintf(text, sizeof text, "      … %d more lines", wantedCount - shownCount); addWords(addRow(rows), text, dim); }
    free(steps);
    free(oldLines);
    free(newLines);
    return difference;
}

static int isTextOnly(const char *bytes, size_t length) { return !length || !memchr(bytes, 0, length); }

void addChanges(X51Text *output) {
    for (int turn = 0; turn < turnCount; turn++) for (const Kept *kept = turns[turn].files; kept; kept = kept->next) {
        int isFirst = 1;
        for (int before = 0; before < turn; before++) for (const Kept *other = turns[before].files; other; other = other->next) isFirst &= strcmp(other->path, kept->path) != 0;
        if (!isFirst || kept->problem) continue;
        X51Text now = { 0 };
        Rows change = { NULL, 0, NULL, 0 };
        int status = readWholeFile(kept->path, &now);
        const char *what = !kept->wasThere ? "added" : status == ENOENT ? "removed" : "changed";
        if (!kept->wasThere && status == ENOENT) continue;
        if ((status && status != ENOENT) || !isTextOnly(kept->bytes, kept->length)) x51AddFormat(output, "%s: %s, but it is not text\n", kept->path, what);
        else {
            addDifference(&change, kept->path, kept->wasThere ? kept->bytes : NULL, x51TextOf(&now), MOST_SHOWN, 0);
            if (change.count || !kept->wasThere || status) x51AddFormat(output, "%s (%s)\n", kept->path, what);
            for (int index = 0; index < change.count; index++) x51AddFormat(output, "%s\n", x51TextOf(&change.rows[index].text));
        }
        x51FreeText(&now);
        freeRows(&change);
    }
}
