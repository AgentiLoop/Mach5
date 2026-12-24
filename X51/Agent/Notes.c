// What the user has written for the agent: AGENTS.md or CLAUDE.md, notes in it, files that are
// named in a request with an @, and commands of their own in .agentiloop/commands.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Agent.h"
#include "X51Screen.h"

#define LONGEST_INSTRUCTIONS 32768
#define IMPORT_DEPTH 3
static const char *const instructionNames[] = { "AGENTS.md", "CLAUDE.md" };

static int isThere(const char *folder, const char *name, char path[X51_LONGEST_PATH]) {
    struct X51FileInformation information;
    return (size_t)snprintf(path, X51_LONGEST_PATH, "%s%s%s", folder, strcmp(folder, "/") == 0 ? "" : "/", name) < X51_LONGEST_PATH && x51FileInformation(path, &information, 1) == 0;
}
static int isBlank(const char *text) { return !text[strspn(text, " \t\r\n")]; }
static size_t cutAt(const char *text, size_t limit) { while (limit && (text[limit] & 0xC0) == 0x80) limit--; return limit; }   // not within a letter

// A line that is nothing but @FILE has that file in its place.
static void addImports(X51Text *text, const char *source, const char *folder, const char *const stack[], int depth) {
    int isCode = 0;
    while (*source) {
        size_t length = strcspn(source, "\n");
        const char *start = source + strspn(source, " \t"), *end = source + length;
        while (end > start && strchr(" \t\r", end[-1])) end--;
        if (strncmp(start, "```", 3) == 0 || strncmp(start, "~~~", 3) == 0) isCode = !isCode;
        int isDone = 0;
        if (*start == '@' && end > start + 1 && !isCode && depth < IMPORT_DEPTH && end - start < X51_LONGEST_PATH && !memchr(start, ' ', (size_t)(end - start)) && !memchr(start, '\t', (size_t)(end - start)) && !memchr(start, '\r', (size_t)(end - start))) {
            char name[2 * X51_LONGEST_PATH], path[X51_LONGEST_PATH];
            X51Text other = { 0 };
            snprintf(name, sizeof name, "%s%s%.*s", start[1] == '/' || start[1] == '~' ? "" : folder, start[1] == '/' || start[1] == '~' ? "" : "/", (int)(end - start - 1), start + 1);
            if (strlen(name) < X51_LONGEST_PATH) {
                makeAbsolute(name, path);
                int isAbove = 0;
                for (int index = 0; index <= depth; index++) isAbove |= strcmp(stack[index], path) == 0;
                if (!isAbove && readWholeFile(path, &other) == 0) {
                    const char *next[IMPORT_DEPTH + 1];
                    char inside[X51_LONGEST_PATH];
                    memcpy(next, stack, (size_t)(depth + 1) * sizeof *next);
                    next[depth + 1] = path;
                    strlcpy(inside, path, sizeof inside);
                    *strrchr(inside, '/') = 0;
                    x51AddFormat(text, "[imported from %s]\n", path);
                    addImports(text, x51TextOf(&other), inside, next, depth + 1);
                    while (text->length && strchr(" \t\r\n", text->bytes[text->length - 1])) text->bytes[--text->length] = 0;
                    if (source[length] == '\n') x51AddText(text, "\n");
                    isDone = 1;
                }
            }
            x51FreeText(&other);
        }
        if (!isDone) x51AddBytes(text, source, length + (source[length] == '\n'));
        source += length + (source[length] == '\n');
    }
}

// Those of one folder. Whether there are any; -1: the one that is `already` there, which is not added again.
static int addThoseIn(const char *folder, X51Text *prompt, X51Text *listing, char already[X51_LONGEST_PATH]) {
    for (int index = 0; index < 2; index++) {
        char path[X51_LONGEST_PATH];
        X51Text source = { 0 }, text = { 0 };
        const char *stack[] = { path };
        if (!isThere(folder, instructionNames[index], path) || readWholeFile(path, &source) || isBlank(x51TextOf(&source))) { x51FreeText(&source); continue; }
        if (strcmp(already, path) == 0) { x51FreeText(&source); return -1; }
        strlcpy(already, path, X51_LONGEST_PATH);
        addImports(&text, x51TextOf(&source), folder, stack, 0);
        x51FreeText(&source);
        const char *words = x51TextOf(&text);
        size_t length = text.length > LONGEST_INSTRUCTIONS ? cutAt(words, LONGEST_INSTRUCTIONS) : text.length, kept = length;
        while (kept == text.length && kept && strchr(" \t\r\n", words[kept - 1])) kept--;      // the prompt has it without the empty end
        if (prompt) {
            x51AddFormat(prompt, "\n\n# Instructions from %s\nThe user keeps these instructions for their projects. Follow them.\n\n", path);
            x51AddBytes(prompt, words, kept);
            if (length < text.length) x51AddText(prompt, "\n…[truncated]");
        }
        int lineCount = 0;
        for (size_t place = 0; place < length; place++) lineCount += words[place] == '\n' || place == length - 1;
        if (listing) x51AddFormat(listing, "  %s  (%d lines, %u bytes, ~%u tokens)\n", path, lineCount, (unsigned)length, (unsigned)(length + 3) / 4);
        x51FreeText(&text);
        return 1;
    }
    return 0;
}

// From the working directory up to where the project begins.
static int goUp(char folder[X51_LONGEST_PATH]) {
    char path[X51_LONGEST_PATH];
    if (isThere(folder, ".git", path) || strcmp(folder, "/") == 0) return 0;
    char *slash = strrchr(folder, '/');
    slash[slash == folder] = 0;
    return 1;
}

int addInstructions(X51Text *prompt, X51Text *listing) {
    char folder[X51_LONGEST_PATH], own[X51_LONGEST_PATH], full[X51_LONGEST_PATH], already[X51_LONGEST_PATH] = "";
    makeAbsolute(agentPath("", own), full);
    int count = addThoseIn(full, prompt, listing, already), found = 0;
    if (!getcwd(folder, sizeof folder)) return count;
    do found = addThoseIn(folder, prompt, listing, already); while (!found && goUp(folder));
    return count + (found > 0);
}

static void addTemplate(X51Text *text) {
    char folder[X51_LONGEST_PATH] = "", path[X51_LONGEST_PATH];
    static const struct { const char *file, *commands; } known[] = { { "Makefile", "- `make`\n" }, { "main.c", "- `cc main.c`\n" }, { "build.sh", "- `sh build.sh`\n" } };
    size_t before;
    getcwd(folder, sizeof folder);
    const char *name = strrchr(folder, '/');
    x51AddFormat(text, "# %s\n\nInstructions for AgentiLoop and other coding agents working in this repository.\n\n## Commands\n\n", name && name[1] ? name + 1 : "this project");
    before = text->length;
    for (int index = 0; index < 3; index++) if (isThere(folder, known[index].file, path)) x51AddText(text, known[index].commands);
    if (text->length == before) x51AddText(text, "- (add the commands to build, test and lint this project)\n");
    x51AddText(text, "\n## Conventions\n\n- (code style, naming, where new code goes)\n\n## Do not\n\n- (things to avoid: generated files, secrets, risky commands)\n");
}

void createInstructions(X51Text *output) {
    char path[X51_LONGEST_PATH];
    struct X51FileInformation information;
    X51Text text = { 0 };
    makeAbsolute(instructionNames[0], path);
    if (x51FileInformation(path, &information, 1) == 0) { x51AddFormat(output, "%s already exists\n", path); return; }
    addTemplate(&text);
    int status = writeWholeFile(path, x51TextOf(&text), text.length);
    if (status) x51AddFormat(output, "could not write %s: %s\n", path, strerror(status)); else x51AddFormat(output, "created %s; edit it, then /memory to load it\n", path);
    x51FreeText(&text);
}

// At the end of the section "## Notes", which is made if there is none.
void rememberNote(const char *note, X51Text *output) {
    static const char heading[] = "## Notes";
    char folder[X51_LONGEST_PATH], path[X51_LONGEST_PATH];
    X51Text text = { 0 }, changed = { 0 };
    int isFound = 0;
    if (!getcwd(folder, sizeof folder)) return;
    do for (int index = 0; index < 2 && !isFound; index++) isFound = isThere(folder, instructionNames[index], path); while (!isFound && goUp(folder));
    if (!isFound) { makeAbsolute(instructionNames[0], path); addTemplate(&text); }
    int status = isFound ? readWholeFile(path, &text) : 0;
    if (status) { x51AddFormat(output, "could not read %s: %s\n", path, strerror(status)); return; }
    const char *whole = x51TextOf(&text), *section = NULL, *place = NULL;
    for (const char *line = whole; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        if (section && strncmp(line, "## ", 3) == 0) { place = line; break; }
        size_t length = strcspn(line, "\n");
        while (length && strchr(" \t\r", line[length - 1])) length--;
        if (!section && length == strlen(heading) && strncmp(line, heading, length) == 0) section = line + strcspn(line, "\n");
    }
    if (!place) place = whole + text.length;
    const char *end = place;
    while (end > (section ? section : whole) && strchr(" \t\r\n", end[-1])) end--;
    x51AddBytes(&changed, whole, (size_t)(end - whole));
    if (!section) x51AddFormat(&changed, "%s%s\n", end > whole ? "\n\n" : "", heading);
    else if (end == section) x51AddText(&changed, "\n");
    x51AddText(&changed, "\n- ");
    for (; *note; note++) x51AddBytes(&changed, *note == '\n' ? " " : note, 1);
    x51AddText(&changed, *place ? "\n\n" : "\n");
    x51AddText(&changed, place);
    status = writeWholeFile(path, x51TextOf(&changed), changed.length);
    if (status) x51AddFormat(output, "could not write %s: %s\n", path, strerror(status)); else x51AddFormat(output, "noted in %s (in effect from the next request)\n", path);
    x51FreeText(&text);
    x51FreeText(&changed);
}

// MARK: - @files

#define LONGEST_MENTION 65536
#define MOST_ENTRIES 200
#define LARGEST_IMAGE (5u << 20)

static const char *imageKind(const char *path) {
    static const struct { const char *ending, *kind; } kinds[] = { { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".gif", "image/gif" }, { ".webp", "image/webp" } };
    const char *ending = strrchr(path, '.');
    for (int index = 0; ending && index < 5; index++) if (strcasecmp(ending, kinds[index].ending) == 0) return kinds[index].kind;
    return NULL;
}

// What is in a file of any kind, up to the limit. Whether it could be read.
static int readBytes(const char *path, X51Text *bytes, size_t limit) {
    char part[8192];
    int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t count = 0;
    while (file >= 0 && bytes->length < limit && (count = read(file, part, limit - bytes->length < sizeof part ? limit - bytes->length : sizeof part)) > 0) x51AddBytes(bytes, part, (size_t)count);
    if (file >= 0) close(file);
    return file >= 0 && count >= 0 && !bytes->hasFailed;
}

static void addBase64(X51Text *text, const X51Text *bytes) {
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t index = 0; index < bytes->length; index += 3) {
        uint32_t value = 0;
        size_t rest = bytes->length - index < 3 ? bytes->length - index : 3;
        for (size_t part = 0; part < 3; part++) value = value << 8 | (part < rest ? (unsigned char)bytes->bytes[index + part] : 0);
        char four[4] = { letters[value >> 18], letters[value >> 12 & 63], rest > 1 ? letters[value >> 6 & 63] : '=', rest > 2 ? letters[value & 63] : '=' };
        x51AddBytes(text, four, 4);
    }
}

static int compareNames(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

static int addFolder(const char *path, const char *name, X51Text *text) {
    DIR *folder = opendir(path);
    struct dirent *entry;
    char **names = NULL;
    int count = 0;
    while (folder && (entry = readdir(folder))) {
        char line[sizeof entry->d_name + 2];
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        snprintf(line, sizeof line, "%s%s", entry->d_name, entry->d_type == X51KindDirectory ? "/" : "");
        if (count % 64 == 0) names = mustHave(realloc(names, (size_t)(count + 64) * sizeof *names));
        names[count++] = copyOf(line);
    }
    if (folder) closedir(folder);
    if (count) qsort(names, (size_t)count, sizeof *names, compareNames);
    x51AddFormat(text, "\n\n<folder path=\"%s\">", name);
    for (int index = 0; index < count; index++) { if (index < MOST_ENTRIES) x51AddFormat(text, "\n%s", names[index]); free(names[index]); }
    if (count > MOST_ENTRIES) x51AddFormat(text, "\n… %d more entries", count - MOST_ENTRIES);
    x51AddText(text, "\n</folder>");
    free(names);
    return count;
}

void addMentions(Message *message, const char *words, X51Text *shown) {
    X51Text text = { 0 };
    Message images = { 0, NULL };
    char **seen = NULL;
    int seenCount = 0;
    x51AddText(&text, words);
    for (const char *place = words; *(place += strspn(place, " \t\r\n"));) {
        size_t length = strcspn(place, " \t\r\n");
        const char *word = place, *end = place + length;
        char path[X51_LONGEST_PATH];
        struct X51FileInformation information;
        place = end;
        while (word < end && strchr("([{\"'<", *word)) word++;
        if (word == end || *word++ != '@') continue;
        while (end > word && strchr(",.;:)]}\"'?!>", end[-1])) end--;
        if (end == word || *word == '@' || end - word >= X51_LONGEST_PATH - 1) continue;
        char *name = mustHave(strndup(word, (size_t)(end - word)));
        int isNew = 1;
        for (int index = 0; index < seenCount; index++) isNew &= strcmp(seen[index], name) != 0;
        if (seenCount % 32 == 0) seen = mustHave(realloc(seen, (size_t)(seenCount + 32) * sizeof *seen));
        seen[seenCount++] = name;
        makeAbsolute(name, path);
        if (!isNew || x51FileInformation(path, &information, 1) < 0) continue;
        X51Text bytes = { 0 };
        if (information.kind == X51KindDirectory) x51AddFormat(shown, "+ %s/ (%d entries)\n", name, addFolder(path, name, &text));
        else if (information.kind == X51KindFile && imageKind(path)) {
            if (information.size <= LARGEST_IMAGE && readBytes(path, &bytes, LARGEST_IMAGE)) {
                X51Text coded = { 0 };
                addBase64(&coded, &bytes);
                addBlock(&images, BlockImage, x51TextOf(&coded), NULL, imageKind(path), 0);
                x51AddFormat(shown, "+ %s (%s, %u KB)\n", name, imageKind(path), (unsigned)(information.size + 1023) / 1024);
                x51FreeText(&coded);
            }
        } else if (information.kind == X51KindFile && readBytes(path, &bytes, LONGEST_MENTION)) {
            int number = 0;
            for (size_t index = 0; index < bytes.length; index++) if (!bytes.bytes[index]) bytes.bytes[index] = '?';
            x51AddFormat(&text, "\n\n<file path=\"%s\">\n", name);
            for (const char *line = x51TextOf(&bytes); *line;) {
                size_t lineLength = strcspn(line, "\n");
                x51AddFormat(&text, "%4d\t%.*s\n", ++number, (int)(lineLength && line[lineLength - 1] == '\r' ? lineLength - 1 : lineLength), line);
                line += lineLength + (line[lineLength] == '\n');
            }
            if (information.size > LONGEST_MENTION) x51AddFormat(&text, "… cut at %d bytes (%u bytes in all)\n", LONGEST_MENTION, (unsigned)information.size);
            x51AddText(&text, "</file>");
            x51AddFormat(shown, "+ %s (%d lines)\n", name, number);
        }
        x51FreeText(&bytes);
    }
    while (seenCount) free(seen[--seenCount]);
    free(seen);
    addBlock(message, BlockText, x51TextOf(&text), NULL, NULL, 0)->next = images.blocks;
    x51FreeText(&text);
}

// MARK: - Commands of the user's own: NAME.md with what to ask

static int isCommandName(const char *name, size_t length) {
    static const char builtIn[] = " clear usage export init diff todos undo model models compact sessions resume mcp commands hooks help setup exit quit status cd plan copy rewind context memory history retry ";
    char wanted[80];
    if (!length || length > 64) return 0;
    for (size_t index = 0; index < length; index++) if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", name[index])) return 0;
    snprintf(wanted, sizeof wanted, " %.*s ", (int)length, name);
    return !strstr(builtIn, wanted);
}

static const char *commandFolder(int isOwn, char path[X51_LONGEST_PATH]) {
    if (isOwn) return agentPath("commands", path);
    makeAbsolute(".agentiloop/commands", path);
    return path;
}

// The project's come before the user's.
static int readCommand(const char *name, size_t length, X51Text *text) {
    char folder[X51_LONGEST_PATH], path[X51_LONGEST_PATH];
    if (!isCommandName(name, length)) return 0;
    for (int isOwn = 0; isOwn < 2; isOwn++) {
        x51ClearText(text);
        if ((size_t)snprintf(path, sizeof path, "%s/%.*s.md", commandFolder(isOwn, folder), (int)length, name) < sizeof path && readWholeFile(path, text) == 0 && !isBlank(x51TextOf(text))) return 1;
    }
    return 0;
}

char *ownCommand(const char *line) {
    X51Text text = { 0 }, result = { 0 };
    if (*line != '/') return NULL;
    size_t length = strcspn(++line, " \t\r\n");
    const char *rest = line + length + strspn(line + length, " \t\r\n");
    if (!readCommand(line, length, &text)) { x51FreeText(&text); return NULL; }
    int hasPlace = 0;
    for (const char *place = x51TextOf(&text); *place;) {
        if (strncmp(place, "$ARGUMENTS", 10) == 0) { x51AddText(&result, rest); place += 10; hasPlace = 1; }
        else if (*place == '$' && place[1] >= '1' && place[1] <= '9') {
            const char *word = rest;
            for (int number = place[1] - '1'; number && *word; number--) { word += strcspn(word, " \t\r\n"); word += strspn(word, " \t\r\n"); }
            x51AddBytes(&result, word, strcspn(word, " \t\r\n"));
            place += 2;
            hasPlace = 1;
        } else x51AddBytes(&result, place++, 1);
    }
    while (result.length && strchr(" \t\r\n", result.bytes[result.length - 1])) result.bytes[--result.length] = 0;
    if (!hasPlace && *rest) x51AddFormat(&result, "\n\n%s", rest);
    const char *whole = x51TextOf(&result);
    char *request = copyOf(hasPlace || !*rest ? whole + strspn(whole, " \t\r\n") : whole);
    x51FreeText(&text);
    x51FreeText(&result);
    return request;
}

void listOwnCommands(X51Text *output) {
    char **names = NULL, path[X51_LONGEST_PATH];
    int count = 0;
    for (int isOwn = 0; isOwn < 2; isOwn++) {
        DIR *folder = opendir(commandFolder(isOwn, path));
        struct dirent *entry;
        while (folder && (entry = readdir(folder))) {
            size_t length = strlen(entry->d_name);
            if (length < 4 || strcmp(entry->d_name + length - 3, ".md") != 0 || !isCommandName(entry->d_name, length - 3)) continue;
            entry->d_name[length - 3] = 0;
            int isNew = 1;
            for (int index = 0; index < count; index++) isNew &= strcmp(names[index], entry->d_name) != 0;
            if (!isNew) continue;
            if (count % 16 == 0) names = mustHave(realloc(names, (size_t)(count + 16) * sizeof *names));
            names[count++] = copyOf(entry->d_name);
        }
        if (folder) closedir(folder);
    }
    if (count) qsort(names, (size_t)count, sizeof *names, compareNames);
    else x51AddText(output, "no custom commands. Put a prompt in .agentiloop/commands/<name>.md (project) or ~/.agentiloop/commands/<name>.md, then type /<name> [arguments]\n");
    for (int index = 0; index < count; index++) {
        X51Text text = { 0 };
        if (readCommand(names[index], strlen(names[index]), &text)) {
            const char *line = x51TextOf(&text) + strspn(x51TextOf(&text), "# \t\r\n"), *end = line;
            for (int letters = 0; *end && *end != '\n' && letters < 70; letters++) x51ReadLetter(&end);
            const char *last = line + strcspn(line, "\n");
            while (last > line && strchr(" \t\r", last[-1])) last--;
            x51AddFormat(output, "/%-14s %.*s%s\n", names[index], (int)((end < last ? end : last) - line), line, end < last ? "…" : "");
        }
        x51FreeText(&text);
        free(names[index]);
    }
    free(names);
}
