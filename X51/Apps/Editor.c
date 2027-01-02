// Editor: text files, each in a window. What has not been saved is kept as a draft all the
// while, so that quitting, a crash or a power cut loses nothing: it is back at the next start.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "Toolkit.h"

#define PATH_SIZE X51_LONGEST_PATH
#define EDITOR_PORT "editor"
#define LARGEST_TEXT (2 * 1024 * 1024)
#define CHANGE_LIMIT 1000       // that can be undone
#define MARGIN 12
#define STATUS_HEIGHT 26
#define FIND_HEIGHT 42
#define KNOB_WIDTH 10
#define TAB_COLUMNS 8
#define CLICK_MILLISECONDS 400
#define PAGE 0xFF141C28u

typedef struct { int position, removedLength, insertedLength; char *removed, *inserted; } Change;

typedef struct Document {
    Window *window;
    char path[PATH_SIZE];       // empty: it has no file yet
    char untitledName[24];
    struct X51FileInformation onDisk;   // the file as it was read or written; node 0: there was none
    char *text;
    int length, capacity;
    int *lineStarts, lineCount, lineCapacity;   // as they are shown: long ones are wrapped
    int caret, anchor;          // the selection lies between them
    int wantedColumn;           // while going up and down; -1: the caret's
    int topLine, topOffset;     // and how much of that line is out of sight
    int countedPosition, countedLines;  // line ends before a place, so as not to count them again

    Change *changes;
    int changeCount, appliedCount, savedCount;  // savedCount -1: what is on the disk cannot be undone to
    int joinsTyping;

    int draftNumber, draftIsStale;      // 0: there is no draft
    int isFinding;
    TextField wanted;
    int isSelecting, isHoldingKnob, holdY, holdTop, clickCount;
    uint32_t clickedTime;
    int clickedPosition;
    int caretIsOn, drawsCaretOnly;
    struct Document *next;
} Document;

static Document *allDocuments;
static Document *askedAbout;            // whom the open question is about
static int closesAfterSaving;
static char askedPath[PATH_SIZE], draftDirectory[PATH_SIZE], home[PATH_SIZE];
static int lastDraftNumber;
static uint32_t lastChangeCount;
static const Font *font = &smallFont;

static void *mustHave(void *memory) {
    if (!memory) { fprintf(stderr, "Editor: out of memory\n"); exit(1); }    // the drafts are on the disk
    return memory;
}

static int limited(int value, int least, int most) { return value > most ? most : value < least ? least : value; }
static const char *nameIn(const char *path) { const char *slash = strrchr(path, '/'); return slash ? slash + 1 : path; }

static int isEdited(const Document *document) { return document->appliedCount != document->savedCount && (document->path[0] || document->length); }

static void showAll(Document *document) { document->drawsCaretOnly = 0; document->caretIsOn = 1; redrawWindow(document->window); }

static void updateTitle(Document *document) {
    char title[PATH_SIZE + 16];
    const char *name = document->path[0] ? nameIn(document->path) : document->untitledName;
    snprintf(title, sizeof title, isEdited(document) ? "%.200s (edited)" : "%s", name);
    retitleWindow(document->window, title);
    snprintf(title, sizeof title, document->path[0] ? "%s" : "-%s", document->path[0] ? document->path : document->untitledName);
    rememberWindow(document->window, title);
}

// MARK: - Lines as they are shown

static int isInsideLetter(char byte) { return ((unsigned char)byte & 0xC0) == 0x80; }      // of more than one byte
static int nextPosition(const Document *document, int position) { if (position < document->length) do position++; while (position < document->length && isInsideLetter(document->text[position])); return position; }
static int previousPosition(const Document *document, int position) { if (position > 0) do position--; while (position > 0 && isInsideLetter(document->text[position])); return position; }

static int columnAfter(const Document *document, int position, int column) {
    char byte = document->text[position];
    return byte == '\t' ? (column / TAB_COLUMNS + 1) * TAB_COLUMNS : isInsideLetter(byte) ? column : column + 1;
}

static int columnsOf(const Document *document) { return (document->window->width - 2 * MARGIN - KNOB_WIDTH) / font->cellWidth; }
static int textTop(const Document *document) { return (document->isFinding ? FIND_HEIGHT : 0) + 8; }
static int rowsOf(const Document *document) { return (document->window->height - textTop(document) - STATUS_HEIGHT - 4) / font->cellHeight; }

// The starts of the lines that `from` up to `to` make, which is a line's end or the text's.
static int *wrap(const Document *document, int from, int to, int *count) {
    int capacity = 64, columns = columnsOf(document), position = from, isLast = to == document->length;
    int *starts = mustHave(malloc((size_t)capacity * sizeof(int)));
    for (*count = 0;;) {
        if (*count == capacity) starts = mustHave(realloc(starts, (size_t)(capacity *= 2) * sizeof(int)));
        starts[(*count)++] = position;
        int end = position, column = 0, breakAt = 0;
        while (end < to && document->text[end] != '\n') {
            int after = columnAfter(document, end, column);
            if (after > columns && end > position) break;
            column = after;
            end++;
            if (document->text[end - 1] == ' ' || document->text[end - 1] == '\t') breakAt = end;
        }
        if (end == to) break;
        if (document->text[end] == '\n') {
            position = end + 1;
            if (position == to && !isLast) break;
        } else if (document->text[end] == ' ') {
            position = end + 1;         // the space stays behind, past the edge
            if (position < to && document->text[position] == '\n') { if (++position == to && !isLast) break; }
            else if (position == to) break;
        } else {
            position = breakAt > position ? breakAt : end;
        }
    }
    return starts;
}

static void wrapEverything(Document *document) {
    int first = document->lineCount ? document->lineStarts[document->topLine] : 0;
    free(document->lineStarts);
    document->lineStarts = wrap(document, 0, document->length, &document->lineCount);
    document->lineCapacity = document->lineCount;
    for (document->topLine = 0; document->topLine + 1 < document->lineCount && document->lineStarts[document->topLine + 1] <= first;) document->topLine++;
}

static int lineOf(const Document *document, int position) {
    int low = 0, high = document->lineCount - 1;
    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (document->lineStarts[middle] <= position) low = middle; else high = middle - 1;
    }
    return low;
}

// Where the letters of a line end, its line end not among them.
static int endOfLine(const Document *document, int line) {
    if (line + 1 >= document->lineCount) return document->length;
    int next = document->lineStarts[line + 1];
    return document->text[next - 1] == '\n' ? next - 1 : next;
}

static int columnOf(const Document *document, int position) {
    int column = 0;
    for (int at = document->lineStarts[lineOf(document, position)]; at < position; at++) column = columnAfter(document, at, column);
    return column;
}

// The place in a line nearest to a column.
static int positionAt(const Document *document, int line, int wantedColumn) {
    int position = document->lineStarts[line], column = 0, end = endOfLine(document, line);
    if (line + 1 < document->lineCount && end == document->lineStarts[line + 1]) end = previousPosition(document, end); // the next one's start is not in this one
    while (position < end) {
        int after = columnAfter(document, position, column), next = nextPosition(document, position);
        if (after > wantedColumn) return wantedColumn - column > after - wantedColumn ? next : position;
        column = after;
        position = next;
    }
    return position;
}

// MARK: - Changing the text

static void countTo(Document *document, int position) {
    for (; document->countedPosition < position; document->countedPosition++) document->countedLines += document->text[document->countedPosition] == '\n';
    for (; document->countedPosition > position; document->countedPosition--) document->countedLines -= document->text[document->countedPosition - 1] == '\n';
}

// Puts other text in the place of some, and wraps again only the paragraphs it touches.
static void replaceBytes(Document *document, int start, int removedLength, const char *inserted, int insertedLength) {
    int oldEnd = start + removedLength, difference = insertedLength - removedLength;
    int firstLine = lineOf(document, start), nextLine = lineOf(document, oldEnd) + 1;
    while (firstLine > 0 && document->text[document->lineStarts[firstLine] - 1] != '\n') firstLine--;
    while (nextLine < document->lineCount && document->text[document->lineStarts[nextLine] - 1] != '\n') nextLine++;
    if (document->countedPosition > start) countTo(document, start);

    if (document->length + difference > document->capacity) {
        document->capacity = (document->length + difference) * 3 / 2 + 256;
        document->text = mustHave(realloc(document->text, (size_t)document->capacity));
    }
    memmove(document->text + start + insertedLength, document->text + oldEnd, (size_t)(document->length - oldEnd));
    memcpy(document->text + start, inserted, (size_t)insertedLength);
    document->length += difference;

    int keptLines = document->lineCount - nextLine, wrappedCount;
    int to = keptLines ? document->lineStarts[nextLine] + difference : document->length;
    // A paragraph that ends where the text does is followed by an empty line, which is among those kept.
    int *wrapped = NULL;
    if (keptLines && to == document->length) {
        wrapped = wrap(document, document->lineStarts[firstLine], to, &wrappedCount);
        wrappedCount--;
    } else {
        wrapped = wrap(document, document->lineStarts[firstLine], to, &wrappedCount);
    }
    int newCount = firstLine + wrappedCount + keptLines;
    if (newCount > document->lineCapacity) {
        document->lineCapacity = newCount * 3 / 2 + 16;
        document->lineStarts = mustHave(realloc(document->lineStarts, (size_t)document->lineCapacity * sizeof(int)));
    }
    memmove(document->lineStarts + firstLine + wrappedCount, document->lineStarts + nextLine, (size_t)keptLines * sizeof(int));
    memcpy(document->lineStarts + firstLine, wrapped, (size_t)wrappedCount * sizeof(int));
    free(wrapped);
    document->lineCount = newCount;
    for (int line = firstLine + wrappedCount; line < newCount; line++) document->lineStarts[line] += difference;
    document->draftIsStale = 1;
}

static void scrollTo(Document *document, int line) {
    int last = document->lineCount > rowsOf(document) ? document->lineCount - rowsOf(document) : 0;
    document->topLine = limited(line, 0, last);
    if (line < 0 || line >= last) document->topOffset = 0;
    showAll(document);
}

static void showCaret(Document *document) {
    int line = lineOf(document, document->caret), rows = rowsOf(document);
    if (line <= document->topLine) { document->topLine = line; document->topOffset = 0; }
    if (line >= document->topLine + rows) { document->topLine = line - rows + 1; document->topOffset = 0; }
    scrollTo(document, document->topLine);
}

static void finishChange(Document *document, int caret) {
    document->caret = document->anchor = caret;
    document->wantedColumn = -1;
    showCaret(document);
    updateTitle(document);
}

static void freeChange(Change *change) { free(change->removed); free(change->inserted); }

static void forgetChanges(Document *document) {
    while (document->changeCount) freeChange(&document->changes[--document->changeCount]);
    document->appliedCount = document->savedCount = 0;
    document->joinsTyping = 0;
}

static char *copyOf(const char *bytes, int length) {
    char *copy = mustHave(malloc((size_t)length + 1));
    memcpy(copy, bytes, (size_t)length);
    return copy;
}

// The one way a person changes the text. Letters typed one after another are undone together.
static void replaceText(Document *document, int start, int end, const char *inserted, int insertedLength, int isTyping) {
    if (start == end && insertedLength == 0) return;
    if (document->length - (end - start) + insertedLength > LARGEST_TEXT) { showNotice("That is too much text", "A document can hold two megabytes."); return; }
    while (document->changeCount > document->appliedCount) freeChange(&document->changes[--document->changeCount]);
    if (document->savedCount > document->appliedCount) document->savedCount = -1;
    Change *last = document->appliedCount ? &document->changes[document->appliedCount - 1] : NULL;
    int joins = isTyping && document->joinsTyping && last && document->savedCount != document->appliedCount;
    if (joins && start == end && start == last->position + last->insertedLength && inserted[0] != '\n') {
        last->inserted = mustHave(realloc(last->inserted, (size_t)(last->insertedLength + insertedLength + 1)));
        memcpy(last->inserted + last->insertedLength, inserted, (size_t)insertedLength);
        last->insertedLength += insertedLength;
    } else if (joins && insertedLength == 0 && last->insertedLength == 0 && end == last->position) {
        char *removed = mustHave(malloc((size_t)(end - start + last->removedLength + 1)));
        memcpy(removed, document->text + start, (size_t)(end - start));
        memcpy(removed + (end - start), last->removed, (size_t)last->removedLength);
        free(last->removed);
        last->removed = removed;
        last->removedLength += end - start;
        last->position = start;
    } else {
        if (document->changeCount == CHANGE_LIMIT) {
            freeChange(&document->changes[0]);
            memmove(document->changes, document->changes + 1, (size_t)(--document->changeCount) * sizeof(Change));
            document->appliedCount--;
            document->savedCount = document->savedCount > 0 ? document->savedCount - 1 : -1;
        }
        document->changes = mustHave(realloc(document->changes, (size_t)(document->changeCount + 1) * sizeof(Change)));
        document->changes[document->changeCount++] = (Change){ start, end - start, insertedLength, copyOf(document->text + start, end - start), copyOf(inserted, insertedLength) };
        document->appliedCount++;
    }
    document->joinsTyping = isTyping;
    replaceBytes(document, start, end - start, inserted, insertedLength);
    finishChange(document, start + insertedLength);
}

static int selectionStart(const Document *document) { return document->caret < document->anchor ? document->caret : document->anchor; }
static int selectionEnd(const Document *document) { return document->caret > document->anchor ? document->caret : document->anchor; }
static void replaceSelection(Document *document, const char *inserted, int length, int isTyping) { replaceText(document, selectionStart(document), selectionEnd(document), inserted, length, isTyping); }

static void moveCaret(Document *document, int position, int selects) {
    document->caret = position;
    if (!selects) document->anchor = position;
    document->joinsTyping = 0;
    showCaret(document);
}

// MARK: - Files

static void rememberFile(Document *document) { if (x51FileInformation(document->path, &document->onDisk, 1) < 0) document->onDisk.node = 0; }

// Whether the file is another than the one this text came from. `isGone`: there is none now.
static int hasFileChanged(const Document *document, int *isGone) {
    struct X51FileInformation now;
    *isGone = x51FileInformation(document->path, &now, 1) < 0;
    if (*isGone) return document->onDisk.node != 0;
    return now.node != document->onDisk.node || now.size != document->onDisk.size || now.modifiedTime != document->onDisk.modifiedTime;
}

// The text of a file, to be freed; NULL with the reason in *status.
static char *readFile(const char *path, int *length, int *status) {
    struct X51FileInformation information;
    int descriptor = open(path, O_RDONLY);
    char *text = NULL;
    *status = descriptor < 0 ? -errno : x51DescriptorInformation(descriptor, &information);
    if (*status == 0 && information.kind != X51KindFile) *status = -X51ErrorIsDirectory;
    if (*status == 0 && information.size > LARGEST_TEXT) *status = -X51ErrorFileTooLarge;
    if (*status == 0) {
        text = mustHave(malloc(information.size + 1));
        ssize_t count = read(descriptor, text, information.size);
        if (count < 0) *status = -errno; else *length = (int)count;
        if (*status == 0 && memchr(text, 0, (size_t)*length)) *status = -X51ErrorInvalid;   // not text
        if (*status < 0) { free(text); text = NULL; }
    }
    if (descriptor >= 0) close(descriptor);
    return text;
}

static int writeAll(int descriptor, const char *text, int length) {
    while (length > 0) {
        ssize_t written = write(descriptor, text, (size_t)length);
        if (written <= 0) return written < 0 ? -errno : -X51ErrorNoSpace;
        text += written;
        length -= (int)written;
    }
    return 0;
}

// Writes the text beside the file and then puts it in its place, so that there is always a
// whole one. A file with several names, or reached by a link, is written over instead.
static int writeFile(const char *path, const char *text, int length) {
    char unfinished[PATH_SIZE];
    struct X51FileInformation before;
    int descriptor = open(path, O_WRONLY), exists = descriptor >= 0, status;
    if (!exists && errno != ENOENT) return -errno;
    if (exists) close(descriptor);
    int isShared = exists && (x51FileInformation(path, &before, 0) < 0 || before.kind != X51KindFile || before.linkCount > 1);
    snprintf(unfinished, sizeof unfinished, "%.*s.unfinished text", (int)(nameIn(path) - path), path);
    unlink(unfinished);
    descriptor = isShared ? -1 : open(unfinished, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (descriptor < 0) {
        if (!exists) return -errno;
        descriptor = open(path, O_WRONLY);
        if (descriptor < 0) return -errno;
        status = writeAll(descriptor, text, length);
        if (status == 0 && ftruncate(descriptor, length) < 0) status = -errno;
        close(descriptor);
        return status;
    }
    status = writeAll(descriptor, text, length);
    close(descriptor);
    if (status == 0 && exists) { copyFileAttributes(path, unfinished); chmod(unfinished, (int)before.permissions); }
    if (status == 0 && rename(unfinished, path) < 0) status = -errno;
    if (status < 0) unlink(unfinished);
    return status;
}

// MARK: - Drafts

static void draftPath(const Document *document, char path[PATH_SIZE]) { snprintf(path, PATH_SIZE, "%s/%d", draftDirectory, document->draftNumber); }

static void dropDraft(Document *document) {
    char path[PATH_SIZE];
    if (document->draftNumber) { draftPath(document, path); unlink(path); }
    document->draftNumber = 0;
}

static void keepDrafts(void) {
    int hasWritten = 0;
    for (Document *document = allDocuments; document; document = document->next) {
        char path[PATH_SIZE], origin[64];
        if (!document->draftIsStale) continue;
        document->draftIsStale = 0;
        hasWritten = 1;
        if (!isEdited(document)) { dropDraft(document); continue; }
        if (!document->draftNumber) document->draftNumber = ++lastDraftNumber;
        draftPath(document, path);
        int status = writeFile(path, document->text, document->length);
        if (status < 0) { fprintf(stderr, "Editor: draft not kept: %s\n", strerror(-status)); continue; }
        snprintf(origin, sizeof origin, "%u %u %u", document->onDisk.node, document->onDisk.size, document->onDisk.modifiedTime);
        x51SetAttribute(path, "origin", origin, strlen(origin));
        x51SetAttribute(path, "path", document->path, strlen(document->path));
        x51SetAttribute(path, "untitledName", document->untitledName, strlen(document->untitledName));
    }
    if (hasWritten) sync();
}

// MARK: - Documents

static void prepareWindow(Document *document);

static Document *createDocument(const char *path) {
    Document *document = mustHave(calloc(1, sizeof *document)), **link = &allDocuments;
    strlcpy(document->path, path, sizeof document->path);
    if (!path[0]) {
        for (int number = 1, isTaken = 1; isTaken; number++) {
            snprintf(document->untitledName, sizeof document->untitledName, number > 1 ? "Untitled %d" : "Untitled", number);
            isTaken = 0;
            for (const Document *other = allDocuments; other; other = other->next) isTaken |= !other->path[0] && strcmp(other->untitledName, document->untitledName) == 0;
        }
    }
    document->text = mustHave(malloc(256));
    document->capacity = 256;
    document->wantedColumn = -1;
    document->window = createWindow("", 2 * MARGIN + KNOB_WIDTH + 80 * font->cellWidth, 8 + 24 * font->cellHeight + 4 + STATUS_HEIGHT, WindowStyleResizable);
    document->window->context = document;
    prepareWindow(document);
    wrapEverything(document);
    updateTitle(document);
    while (*link) link = &(*link)->next;
    *link = document;
    return document;
}

static void setText(Document *document, char *text, int length) { // takes `text` over
    free(document->text);
    document->text = text;
    document->length = length;
    document->capacity = length + 1;
    document->countedPosition = document->countedLines = 0;
    document->caret = limited(document->caret, 0, length);
    while (document->caret > 0 && document->caret < length && isInsideLetter(text[document->caret])) document->caret--;
    document->anchor = document->caret;
    document->topLine = document->topOffset = 0;
    document->lineCount = 0;
    wrapEverything(document);
}

static void loadFile(Document *document) {
    int length, status;
    int top = document->topLine;
    rememberFile(document);
    char *text = readFile(document->path, &length, &status);
    if (!text) return;
    setText(document, text, length);
    document->topLine = limited(top, 0, document->lineCount > rowsOf(document) ? document->lineCount - rowsOf(document) : 0);
    forgetChanges(document);
    document->draftIsStale = 1;
    showAll(document);
    updateTitle(document);
}

// Gives text without a file the name it had, unless that is taken.
static void renameUntitled(Document *document, const char *name) {
    for (const Document *other = allDocuments; other; other = other->next) if (!other->path[0] && strcmp(other->untitledName, name) == 0) return;
    strlcpy(document->untitledName, name, sizeof document->untitledName);
    updateTitle(document);
}

// A "-" is followed by the name of text without a file.
static void openPath(const char *path) {
    int length, status;
    if (path[0] == '-') {
        for (Document *document = allDocuments; document; document = document->next) if (!document->path[0] && strcmp(document->untitledName, path + 1) == 0) { raiseWindow(document->window); return; }
        renameUntitled(createDocument(""), path + 1);
        return;
    }
    if (!path[0]) { createDocument(""); return; }
    for (Document *document = allDocuments; document; document = document->next) if (strcmp(document->path, path) == 0) { raiseWindow(document->window); return; }
    char *text = readFile(path, &length, &status);
    if (!text && status != -X51ErrorNotFound) {
        char title[320];
        if (!allDocuments) createDocument("");
        snprintf(title, sizeof title, "%.250s cannot be opened", nameIn(path));
        showNotice(title, status == -X51ErrorInvalid ? "It is not text." : strerror(-status));
        return;
    }
    Document *document = createDocument(path);
    if (text) { free(text); loadFile(document); }
}

static void restoreDrafts(void) {
    DIR *directory = opendir(draftDirectory);
    struct dirent *entry;
    while (directory && (entry = readdir(directory))) {
        char path[PATH_SIZE], original[PATH_SIZE], origin[64], *end;
        int length, status, number = atoi(entry->d_name);
        if (number <= 0) continue;
        snprintf(path, sizeof path, "%s/%s", draftDirectory, entry->d_name);
        char *text = readFile(path, &length, &status);
        if (!text) continue;
        int originalLength = x51GetAttribute(path, "path", original, sizeof original - 1), originLength = x51GetAttribute(path, "origin", origin, sizeof origin - 1);
        original[originalLength < 0 ? 0 : limited(originalLength, 0, sizeof original - 1)] = 0;
        origin[originLength < 0 ? 0 : limited(originLength, 0, sizeof origin - 1)] = 0;
        Document *document = createDocument(original);
        setText(document, text, length);
        document->onDisk.node = (uint32_t)strtoul(origin, &end, 10);
        document->onDisk.size = (uint32_t)strtoul(end, &end, 10);
        document->onDisk.modifiedTime = (uint32_t)strtoul(end, NULL, 10);
        document->savedCount = -1;
        int nameLength = x51GetAttribute(path, "untitledName", origin, sizeof document->untitledName - 1);
        origin[nameLength < 0 ? 0 : limited(nameLength, 0, sizeof document->untitledName - 1)] = 0;
        if (!original[0] && origin[0]) renameUntitled(document, origin);
        document->draftNumber = number;
        if (number > lastDraftNumber) lastDraftNumber = number;
        updateTitle(document);
    }
    if (directory) closedir(directory);
}

static void discardDocument(Document *document) {
    dropDraft(document);
    if (askedAbout == document) askedAbout = NULL;
    for (Document **link = &allDocuments; *link; link = &(*link)->next) if (*link == document) { *link = document->next; break; }
    while (document->changeCount) freeChange(&document->changes[--document->changeCount]);
    free(document->changes);
    free(document->text);
    free(document->lineStarts);
    closeWindow(document->window);
    free(document);
}

// Text that nobody has changed follows its file.
static void followFiles(void) {
    struct X51VolumeInformation volume;
    if (x51VolumeInformation(&volume) < 0 || volume.changeCount == lastChangeCount) return;
    lastChangeCount = volume.changeCount;
    for (Document *document = allDocuments; document; document = document->next) {
        int isGone;
        if (document->path[0] && !isEdited(document) && hasFileChanged(document, &isGone) && !isGone) loadFile(document);
    }
}

// MARK: - Saving

static void saveTo(Document *document, const char *path) {
    int status = writeFile(path, document->text, document->length);
    if (status < 0) {
        char title[320];
        snprintf(title, sizeof title, "%.250s was not saved", nameIn(path));
        showNotice(title, status == -X51ErrorAccessDenied ? "You may not change it. Save As puts a copy elsewhere." : strerror(-status));
        return;
    }
    strlcpy(document->path, path, sizeof document->path);
    rememberFile(document);
    document->savedCount = document->appliedCount;
    document->joinsTyping = 0;
    dropDraft(document);
    document->draftIsStale = 0;
    showAll(document);
    updateTitle(document);
    if (closesAfterSaving) discardDocument(document);
}

static void answerSaveAnyway(int choice) { if (choice == 0 && askedAbout) saveTo(askedAbout, askedPath); }

static void takeName(const char *name) {
    static const char *const labels[] = { "Replace", "Cancel" };
    struct X51FileInformation information;
    char title[320];
    if (!askedAbout || !name[0]) return;
    snprintf(askedPath, sizeof askedPath, "%s%s%s", name[0] == '/' ? "" : home, name[0] == '/' ? "" : "/", name);
    if (x51FileInformation(askedPath, &information, 1) < 0) { saveTo(askedAbout, askedPath); return; }
    if (information.kind == X51KindDirectory) { showNotice(nameIn(askedPath), "That is a folder. Give the text a name in it."); return; }
    if (strcmp(askedPath, askedAbout->path) == 0) { saveTo(askedAbout, askedPath); return; }
    snprintf(title, sizeof title, "There is already a \"%.250s\" there.", nameIn(askedPath));
    askQuestion(title, "What is in it now would be lost.", labels, 2, answerSaveAnyway);
}

static void saveAs(Document *document) {
    char suggested[PATH_SIZE];
    if (document->path[0]) strlcpy(suggested, document->path, sizeof suggested); else snprintf(suggested, sizeof suggested, "%.900s/%s.txt", home, document->untitledName);
    askedAbout = document;
    askForText("Save this text as", "A name alone puts it on the desktop.", suggested, "Save", takeName);
}

static void save(Document *document) {
    static const char *const labels[] = { "Save Anyway", "Cancel" };
    char title[320];
    int isGone;
    if (!document->path[0]) { saveAs(document); return; }
    if (!hasFileChanged(document, &isGone)) { saveTo(document, document->path); return; }
    askedAbout = document;
    strlcpy(askedPath, document->path, sizeof askedPath);
    snprintf(title, sizeof title, isGone ? "%.250s was moved or removed" : "%.250s has changed meanwhile", nameIn(document->path));
    askQuestion(title, isGone ? "Saving makes it again where it was." : "Saving puts this text in place of what is there.", labels, 2, answerSaveAnyway);
}

static void answerClosing(int choice) {
    if (!askedAbout) return;
    if (choice == 0) { closesAfterSaving = 1; save(askedAbout); }
    if (choice == 1) discardDocument(askedAbout);
}

static void closeDocument(Window *window) {
    static const char *const labels[] = { "Save", "Discard", "Cancel" };
    Document *document = window->context;
    char title[320];
    if (!isEdited(document)) { discardDocument(document); return; }
    askedAbout = document;
    snprintf(title, sizeof title, "Save the changes to \"%.250s\"?", document->path[0] ? nameIn(document->path) : document->untitledName);
    askQuestion(title, "Discarded changes cannot be had back.", labels, 3, answerClosing);
}

// MARK: - Finding

static int matchesAt(const Document *document, int position, const char *wanted, int length) {
    for (int index = 0; index < length; index++) if (tolower(document->text[position + index]) != tolower(wanted[index])) return 0;
    return 1;
}

// Selects the next place with the wanted text from `from` on, going round at the end.
static int find(Document *document, int from, int step) {
    int length = (int)strlen(document->wanted.text), placeCount = document->length - length + 1;
    if (!length || placeCount <= 0) return 0;
    for (int tried = 0, position = ((from % placeCount) + placeCount) % placeCount; tried < placeCount; tried++, position = (position + step + placeCount) % placeCount) {
        if (!matchesAt(document, position, document->wanted.text, length)) continue;
        document->anchor = position;
        moveCaret(document, position + length, 1);
        return 1;
    }
    return 0;
}

static Rectangle findFrame(const Window *window) { return (Rectangle){ 54, 7, window->width - 54 - 190, 27 }; }

static void beginFinding(Document *document) {
    int start = selectionStart(document), length = selectionEnd(document) - start;
    char text[128];
    if (length > 0 && length < (int)sizeof text && !memchr(document->text + start, '\n', (size_t)length)) {
        snprintf(text, sizeof text, "%.*s", length, document->text + start);
        setField(&document->wanted, text);
    }
    document->isFinding = 1;
    showCaret(document);
}

static void pressFindKey(Document *document, uint32_t usage, uint32_t modifiers) {
    char before[X51_LONGEST_PATH];
    if (usage == 0x29) { document->isFinding = 0; showCaret(document); return; }
    if (usage == 0x28 || usage == 0x58) {
        if (modifiers & X51_MODIFIER_SHIFT) find(document, selectionStart(document) - 1, -1); else find(document, selectionStart(document) + 1, 1);
        return;
    }
    strcpy(before, document->wanted.text);
    if (!editField(&document->wanted, usage, modifiers)) return;
    showAll(document);
    if (strcmp(before, document->wanted.text) != 0) find(document, selectionStart(document), 1);
}

// MARK: - Drawing

static int knobHeight(const Document *document, int trackHeight) { return limited(trackHeight * rowsOf(document) / document->lineCount, 24, trackHeight); }

static void drawRow(const Document *document, int row, int top) {
    const Surface *surface = &document->window->surface;
    int line = document->topLine + row, y = top + row * font->cellHeight - document->topOffset, start = document->lineStarts[line], end = endOfLine(document, line), column = 0;
    int from = selectionStart(document), to = selectionEnd(document);
    if (from < to && from <= end && to > start) {
        int left = columnOf(document, from > start ? from : start), right = left;
        for (int position = from > start ? from : start; position < end && position < to; position++) right = columnAfter(document, position, right);
        int isLineEndSelected = to > end && end < document->length && document->text[end] == '\n';
        fill(surface, MARGIN + left * font->cellWidth, y, (right - left) * font->cellWidth + (isLineEndSelected ? font->cellWidth / 2 : 0), font->cellHeight,
             document->window->isFocused ? 0xFF2F62A8 : 0xFF3A465A);
    }
    for (int position = start; position < end; position++) {
        unsigned char byte = (unsigned char)document->text[position];
        if (!isInsideLetter((char)byte)) drawCell(font, surface, MARGIN + column * font->cellWidth, y, byte > 126 ? '?' : byte, COLOR_INK);
        column = columnAfter(document, position, column);
    }
}

static void drawStatus(Document *document) {
    const Window *window = document->window;
    char text[96];
    int top = window->height - STATUS_HEIGHT, column = 0, start;
    fill(&window->surface, 0, top, window->width, STATUS_HEIGHT, COLOR_PAPER_RAISED);
    fill(&window->surface, 0, top, window->width, 1, COLOR_EDGE);
    countTo(document, document->caret);
    for (start = document->caret; start > 0 && document->text[start - 1] != '\n';) start--;
    for (; start < document->caret; start++) column = columnAfter(document, start, column);
    snprintf(text, sizeof text, "Line %d, column %d", document->countedLines + 1, column + 1);
    int left = window->width - 24 - textWidth(&smallFont, text);
    drawText(&smallFont, &window->surface, left, top + 4, text, COLOR_INK_QUIET);
    setClip((Rectangle){ 0, top, left - 10, STATUS_HEIGHT });
    drawText(&smallFont, &window->surface, 24, top + 4, fittedText(&smallFont, document->path[0] ? document->path : "Not saved yet", left - 10 - 24), COLOR_INK_QUIET);
    clearClip();
}

static void drawDocument(Window *window) {
    Document *document = window->context;
    const Surface *surface = &window->surface;
    int top = textTop(document), rows = rowsOf(document), caretRow = lineOf(document, document->caret) - document->topLine;
    int isCaretOnly = document->drawsCaretOnly && !window->needsEverything;
    Rectangle page = { 0, document->isFinding ? FIND_HEIGHT : 0, window->width, window->height - STATUS_HEIGHT - (document->isFinding ? FIND_HEIGHT : 0) };
    Rectangle text = { 0, top, window->width, window->height - STATUS_HEIGHT - top };
    document->drawsCaretOnly = 0;
    if (isCaretOnly) {
        page = intersection((Rectangle){ 0, top + caretRow * font->cellHeight - document->topOffset, window->width - KNOB_WIDTH - 2, font->cellHeight }, text);
        if (isEmpty(page)) page.width = 0;
        window->changed = page;
        if (!page.width) return;
    }
    setClip(page);
    fill(surface, page.x, page.y, page.width, page.height, PAGE);
    if (!isCaretOnly) setClip(text);
    for (int row = isCaretOnly ? caretRow : 0; row <= rows + 1 && document->topLine + row < document->lineCount; row++) {
        drawRow(document, row, top);
        if (isCaretOnly) break;
    }
    if (document->caretIsOn && window->isFocused && !document->isFinding && caretRow >= 0 && caretRow <= rows + 1) {
        fill(surface, MARGIN + columnOf(document, document->caret) * font->cellWidth - 1, top + caretRow * font->cellHeight - document->topOffset, 2, font->cellHeight, COLOR_ACCENT_WARM);
    }
    setClip(page);
    if (!isCaretOnly && document->lineCount > rows) {
        int track = page.height - 6, height = knobHeight(document, track);
        fill(surface, window->width - 9, page.y + 3 + (track - height) * document->topLine / (document->lineCount - rows), 7, height, document->isHoldingKnob ? 0xFF93A1B5 : 0xFF55647C)->cornerRadius = 3;
    }
    clearClip();
    if (isCaretOnly) return;
    drawStatus(document);
    if (!document->isFinding) return;
    fill(surface, 0, 0, window->width, FIND_HEIGHT, COLOR_PAPER_RAISED);
    fill(surface, 0, FIND_HEIGHT - 1, window->width, 1, COLOR_EDGE);
    drawText(&boldFont, surface, MARGIN, 11, "Find", COLOR_INK);
    drawField(surface, findFrame(window), &document->wanted, window->isFocused, 0);
    drawText(&smallFont, surface, window->width - 178, 11, "Return: next  Esc: done", COLOR_INK_QUIET);
}

// MARK: - Keys

static int isWordByte(char byte) { return isalnum(byte) || byte == '_' || (unsigned char)byte > 126; }
static int wordForward(const Document *document, int position) {
    while (position < document->length && !isWordByte(document->text[position])) position++;
    while (position < document->length && isWordByte(document->text[position])) position++;
    return position;
}
static int wordBack(const Document *document, int position) {
    while (position > 0 && !isWordByte(document->text[position - 1])) position--;
    while (position > 0 && isWordByte(document->text[position - 1])) position--;
    return position;
}

static void moveLines(Document *document, int lineCount, int selects) {
    int line = lineOf(document, document->caret) + lineCount, column = document->wantedColumn < 0 ? columnOf(document, document->caret) : document->wantedColumn;
    int position = line < 0 ? 0 : line >= document->lineCount ? document->length : positionAt(document, line, column);
    moveCaret(document, position, selects);
    document->wantedColumn = column;
}

static void startLine(Document *document) { // as far in as the one before
    char inserted[128] = "\n";
    int start = selectionStart(document), length = 1, lineStart = start;
    while (lineStart > 0 && document->text[lineStart - 1] != '\n') lineStart--;
    for (; lineStart < start && length < (int)sizeof inserted && (document->text[lineStart] == ' ' || document->text[lineStart] == '\t'); lineStart++) inserted[length++] = document->text[lineStart];
    replaceSelection(document, inserted, length, 1);
}

static void pressKey(Window *window, uint32_t usage, uint32_t modifiers) {
    Document *document = window->context;
    int selects = (modifiers & X51_MODIFIER_SHIFT) != 0, hasCommand = (modifiers & X51_MODIFIER_COMMAND) != 0, isByWord = (modifiers & X51_MODIFIER_OPTION) != 0;
    int caret = document->caret, line = lineOf(document, caret), hasSelection = document->caret != document->anchor, position = -1;
    char text[8];
    if (document->isFinding) { if (!hasCommand) pressFindKey(document, usage, modifiers); return; }
    switch (usage) {
    case 0x50:
        position = hasCommand ? document->lineStarts[line] : isByWord ? wordBack(document, caret) : hasSelection && !selects ? selectionStart(document) : previousPosition(document, caret);
        break;
    case 0x4F:
        position = hasCommand ? positionAt(document, line, 0x7FFFFFF) : isByWord ? wordForward(document, caret) : hasSelection && !selects ? selectionEnd(document) : nextPosition(document, caret);
        break;
    case 0x4A: position = document->lineStarts[line]; break;
    case 0x4D: position = positionAt(document, line, 0x7FFFFFF); break;
    case 0x52: if (hasCommand) { position = 0; break; } moveLines(document, -1, selects); return;
    case 0x51: if (hasCommand) { position = document->length; break; } moveLines(document, 1, selects); return;
    case 0x4B: moveLines(document, 1 - rowsOf(document), selects); return;
    case 0x4E: moveLines(document, rowsOf(document) - 1, selects); return;
    case 0x2A:
        if (hasSelection) replaceSelection(document, "", 0, 0);
        else replaceText(document, hasCommand ? document->lineStarts[line] : isByWord ? wordBack(document, caret) : previousPosition(document, caret), caret, "", 0, 1);
        return;
    case 0x4C:
        if (hasSelection) replaceSelection(document, "", 0, 0);
        else replaceText(document, caret, isByWord ? wordForward(document, caret) : nextPosition(document, caret), "", 0, 0);
        return;
    case 0x28: case 0x58: startLine(document); return;
    default:
        if (textForKey(usage, modifiers, text) == 1 && ((text[0] >= ' ' && text[0] != 127) || text[0] == '\t')) replaceSelection(document, text, 1, 1);
        return;
    }
    document->wantedColumn = -1;
    moveCaret(document, position, selects);
}

// MARK: - The pointer

static int positionUnder(const Document *document, int x, int y) {
    int row = y < textTop(document) ? -1 : (y - textTop(document) + document->topOffset) / font->cellHeight, line = document->topLine + (row > rowsOf(document) ? rowsOf(document) : row);
    if (line < 0) return 0;
    if (line >= document->lineCount) return document->length;
    int column = (x - MARGIN + font->cellWidth / 2) / font->cellWidth;
    return positionAt(document, line, column < 0 ? 0 : column);
}

static void followPointer(Window *window, enum WindowMessageKind kind, int x, int y, uint32_t button) {
    Document *document = window->context;
    int pageTop = document->isFinding ? FIND_HEIGHT : 0;
    if (kind == WindowButtonDown && button == 0) {
        Rectangle field = findFrame(window);
        if (document->isFinding && x >= field.x && x < field.x + field.width && y >= field.y && y < field.y + field.height) { clickField(&document->wanted, field, x); showAll(document); return; }
        if (y < pageTop || y >= window->height - STATUS_HEIGHT) return;
        if (x >= window->width - KNOB_WIDTH - 2 && document->lineCount > rowsOf(document)) {
            document->isHoldingKnob = 1;
            document->holdY = y;
            document->holdTop = document->topLine;
            showAll(document);
            return;
        }
        int position = positionUnder(document, x, y);
        uint32_t now = x51Milliseconds();
        document->clickCount = now - document->clickedTime < CLICK_MILLISECONDS && position == document->clickedPosition ? document->clickCount % 3 + 1 : 1;
        document->clickedTime = now;
        document->clickedPosition = position;
        document->isSelecting = document->clickCount == 1;
        document->isFinding = 0;
        document->wantedColumn = -1;
        if (document->clickCount == 1) { moveCaret(document, position, 0); return; }
        int start = position, end = position;
        if (document->clickCount == 2) {
            while (start > 0 && isWordByte(document->text[start - 1])) start--;
            while (end < document->length && isWordByte(document->text[end])) end++;
        } else {
            while (start > 0 && document->text[start - 1] != '\n') start--;
            while (end < document->length && document->text[end++] != '\n') {}
        }
        document->anchor = start;
        moveCaret(document, end, 1);
    } else if (kind == WindowPointerMoved && document->isHoldingKnob) {
        int track = window->height - STATUS_HEIGHT - pageTop - 6, travel = track - knobHeight(document, track);
        if (travel > 0) scrollTo(document, document->holdTop + (y - document->holdY) * (document->lineCount - rowsOf(document)) / travel);
    } else if (kind == WindowPointerMoved && document->isSelecting) {
        int position = positionUnder(document, x, y);
        if (position != document->caret) moveCaret(document, position, 1);
    } else if (kind == WindowButtonUp && button == 0) {
        if (document->isHoldingKnob) showAll(document);
        document->isHoldingKnob = document->isSelecting = 0;
    }
}

static void scrollText(Window *window, int lines, int points) {
    Document *document = window->context;
    if (points) lines = rowsScrolled(&document->topOffset, points, font->cellHeight); else document->topOffset = 0;
    scrollTo(document, document->topLine + lines);
}

static void takeDropped(Window *window, int x, int y, const char *payload) {
    char path[PATH_SIZE];
    while ((payload = nextCarried(payload, &x, &y, path))) openPath(path);
}

static void takeNewSize(Window *window) { Document *document = window->context; wrapEverything(document); scrollTo(document, document->topLine); }
static void changeFocus(Window *window) { showAll(window->context); }

static void prepareWindow(Document *document) {
    Window *window = document->window;
    window->smallestWidth = 420;
    window->smallestHeight = 160;
    window->draw = drawDocument;
    window->keyPressed = pressKey;
    window->pointerEvent = followPointer;
    window->scrolledFinely = scrollText;
    window->resized = takeNewSize;
    window->focusChanged = changeFocus;
    window->closeWanted = closeDocument;
    window->dropped = takeDropped;
}

// MARK: - The menu

static Document *front(void) {
    for (Document *document = allDocuments; document; document = document->next) if (document->window->isFocused) return document;
    return NULL;
}

static void createNew(MenuItem *item) { createDocument(""); }

static void showFolder(MenuItem *item) { // files are chosen on the desktop
    static char directory[PATH_SIZE];
    const Document *document = front();
    memset(directory, 0, sizeof directory);
    if (document && document->path[0]) snprintf(directory, sizeof directory, "%.*s", (int)(nameIn(document->path) - document->path > 1 ? nameIn(document->path) - document->path - 1 : 1), document->path);
    else strlcpy(directory, home, sizeof directory);
    int files = x51ConnectPort("files");
    if (files < 0) { showNotice("Files is not running", strerror(-files)); return; }
    write(files, directory, sizeof directory);
    close(files);
}

static void chooseSave(MenuItem *item) { closesAfterSaving = 0; if (front()) save(front()); }
static void chooseSaveAs(MenuItem *item) { closesAfterSaving = 0; if (front()) saveAs(front()); }
static void chooseClose(MenuItem *item) { if (front()) closeDocument(front()->window); }

static void showVersions(MenuItem *item) { // Files has them, with what it was at each moment
    static char wanted[PATH_SIZE];
    const Document *document = front();
    if (!document || !document->path[0]) { showNotice("Older Versions", "Save the text in Home first. From then on what it was is kept with each change."); return; }
    memset(wanted, 0, sizeof wanted);
    snprintf(wanted, sizeof wanted, "@%s", document->path);
    int files = x51ConnectPort("files");
    if (files < 0) { showNotice("Files is not running", strerror(-files)); return; }
    write(files, wanted, sizeof wanted);
    close(files);
}

static void undo(MenuItem *item) {
    Document *document = front();
    if (!document || !document->appliedCount) return;
    const Change *change = &document->changes[--document->appliedCount];
    document->joinsTyping = 0;
    replaceBytes(document, change->position, change->insertedLength, change->removed, change->removedLength);
    finishChange(document, change->position + change->removedLength);
}

static void redo(MenuItem *item) {
    Document *document = front();
    if (!document || document->appliedCount == document->changeCount) return;
    const Change *change = &document->changes[document->appliedCount++];
    document->joinsTyping = 0;
    replaceBytes(document, change->position, change->removedLength, change->inserted, change->insertedLength);
    finishChange(document, change->position + change->insertedLength);
}

static void copySelection(MenuItem *item) {
    const Document *document = front();
    if (!document || document->caret == document->anchor) return;
    int status = copyToClipboard(document->text + selectionStart(document), selectionEnd(document) - selectionStart(document));
    if (status < 0) showNotice("Nothing was copied", strerror(-status));
}

static void cutSelection(MenuItem *item) {
    Document *document = front();
    if (!document || document->caret == document->anchor) return;
    int status = copyToClipboard(document->text + selectionStart(document), selectionEnd(document) - selectionStart(document));
    if (status < 0) showNotice("Nothing was cut", strerror(-status)); else replaceSelection(document, "", 0, 0);
}

static void paste(MenuItem *item) {
    Document *document = front();
    int length;
    char *text = document ? readClipboard(&length) : NULL;
    if (text) replaceSelection(document, text, length, 0);
    free(text);
}

static void selectAll(MenuItem *item) {
    Document *document = front();
    if (!document) return;
    document->anchor = 0;
    document->caret = document->length;     // what is in sight stays in sight
    document->joinsTyping = 0;
    showAll(document);
}

static void chooseFind(MenuItem *item) { if (front()) beginFinding(front()); }
static void findNext(MenuItem *item) { Document *document = front(); if (document) find(document, selectionStart(document) + 1, 1); }

static MenuItem *largeText;
static void switchTextSize(MenuItem *item) { changeSystemSetting("hasLargeText", systemSettings.hasLargeText ? "0" : "1"); }

static void takeSettings(void) {
    if (largeText->isChecked == systemSettings.hasLargeText) return;
    largeText->isChecked = systemSettings.hasLargeText;
    redrawMenu(largeText->menu);
    font = largeText->isChecked ? &textFont : &smallFont;
    for (Document *document = allDocuments; document; document = document->next) { wrapEverything(document); scrollTo(document, document->topLine); }
}

static void quitKeeping(MenuItem *item) { keepDrafts(); exit(0); }

static void prepareMenu(void) {
    Menu *menu = createMainMenu("Editor", "Text, kept safe while you write.");
    Menu *file = addSubmenu(menu, "File"), *edit = addSubmenu(menu, "Edit"), *search = addSubmenu(menu, "Find"), *view = addSubmenu(menu, "View");
    addMenuItem(file, "New", 'n', createNew);
    addMenuItem(file, "Open", 'o', showFolder);
    addMenuItem(file, "Save", 's', chooseSave);
    addMenuItem(file, "Save As", 0, chooseSaveAs);
    addMenuItem(file, "Close", 'w', chooseClose);
    addMenuItem(file, "Older Versions", 0, showVersions);
    addMenuItem(edit, "Undo", 'z', undo);
    addMenuItem(edit, "Redo", 'y', redo);
    addMenuItem(edit, "Cut", 'x', cutSelection);
    addMenuItem(edit, "Copy", 'c', copySelection);
    addMenuItem(edit, "Paste", 'v', paste);
    addMenuItem(edit, "Select All", 'a', selectAll);
    addMenuItem(search, "Find", 'f', chooseFind);
    addMenuItem(search, "Find Next", 'g', findNext);
    largeText = addMenuItem(view, "Large Text", 't', switchTextSize);
    addMenuItem(menu, "Quit", 'q', quitKeeping);
    takeSettings();
    watchSystemSettings(takeSettings);
    showMainMenu(menu);
}

// MARK: - Start

static void blink(void) {
    Document *document = front();
    if (!document || document->isFinding || document->window->isStale) return;
    document->caretIsOn = !document->caretIsOn;
    document->drawsCaretOnly = 1;
    redrawWindow(document->window);
}

static void hearFromOthers(int port) { // the Editor started a second time
    static char path[PATH_SIZE];
    int channel = x51AcceptPort(port, 0);
    if (channel < 0) return;
    struct X51PollEntry entry = { channel, X51_POLL_READ, 0 };
    if (x51Poll(&entry, 1, 500) > 0 && read(channel, path, sizeof path) == sizeof path && !path[PATH_SIZE - 1]) openPath(path);
    close(channel);
}

int main(int count, char **arguments) {
    static char wanted[PATH_SIZE];
    const char *homeVariable = getenv("HOME");
    strlcpy(home, homeVariable ? homeVariable : "/Home", sizeof home);
    if (count > 1 && arguments[1][0] != '/' && arguments[1][0] != '-' && getcwd(wanted, sizeof wanted)) strlcat(wanted, "/", sizeof wanted);
    if (count > 1) strlcat(wanted, arguments[1], sizeof wanted);
    int port = x51PublishPort(EDITOR_PORT);
    if (port == -X51ErrorExists) {
        int other = x51ConnectPort(EDITOR_PORT);
        if (other < 0) { fprintf(stderr, "Editor: %s\n", strerror(-other)); return 1; }
        write(other, wanted, sizeof wanted);
        return 0;
    }
    startApplication("Editor");
    snprintf(draftDirectory, sizeof draftDirectory, "%.900s/.desktop", home);
    mkdir(draftDirectory, 0755);
    strlcat(draftDirectory, "/Drafts", sizeof draftDirectory);
    mkdir(draftDirectory, 0755);
    prepareMenu();
    restoreDrafts();
    if (wanted[0] || !allDocuments) openPath(wanted);
    if (port >= 0) watchDescriptor(port, hearFromOthers);
    repeatEvery(500, blink);
    repeatEvery(1000, keepDrafts);
    repeatEvery(500, followFiles);
    runApplication();
    return 0;
}
