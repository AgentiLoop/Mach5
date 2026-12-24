// The tools glob and grep: patterns for names, .gitignore, and regular expressions as RE2 has them.
// An expression becomes a small program that is run for all its possibilities at once, so that
// none takes longer than its length times that of the text.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Agent.h"
#include "X51Screen.h"

// MARK: - Regular expressions

enum Step { StepLetter, StepAny, StepSet, StepSplit, StepJump, StepStart, StepEnd, StepWord, StepNoWord, StepMatch };
typedef struct { enum Step step; int first, second; } Instruction;      // of a jump: how far; everything is relative
typedef struct { uint32_t first, last; } Span;
typedef struct { Span *spans; int count, isNegated; } Set;
typedef struct {
    Instruction *code;
    int length, capacity;
    Set *sets;
    int setCount, ignoresCase, depth;
    const char *place, *problem;
    int *marks, *now, *next, *waiting, mark;    // for running it
} Expression;
#define LONGEST_CODE 20000
#define LARGEST_SEARCHED (2u << 20)  // files larger than this are not searched

static void insertCode(Expression *expression, int at, Instruction instruction) {
    if (expression->length >= LONGEST_CODE) { expression->problem = "it is too long"; return; }
    if (expression->length == expression->capacity) expression->code = mustHave(realloc(expression->code, (size_t)(expression->capacity = expression->capacity ? expression->capacity * 2 : 64) * sizeof *expression->code));
    memmove(expression->code + at + 1, expression->code + at, (size_t)(expression->length++ - at) * sizeof *expression->code);
    expression->code[at] = instruction;
}
static void addCode(Expression *expression, enum Step step, int first, int second) { insertCode(expression, expression->length, (Instruction){ step, first, second }); }

static void addSpan(Set *set, uint32_t first, uint32_t last) {
    set->spans = mustHave(realloc(set->spans, (size_t)(set->count + 1) * sizeof *set->spans));
    set->spans[set->count++] = (Span){ first, last };
}

// \d, \w, \s and their opposites. Whether it was one.
static int addClass(Set *set, char name) {
    static const Span digits[] = { { '0', '9' } }, words[] = { { '0', '9' }, { 'A', 'Z' }, { '_', '_' }, { 'a', 'z' } }, spaces[] = { { 9, 10 }, { 12, 13 }, { ' ', ' ' } };
    char kind = name | 32;
    const Span *spans = kind == 'd' ? digits : kind == 'w' ? words : kind == 's' ? spaces : NULL;
    int count = kind == 'd' ? 1 : kind == 'w' ? 4 : 3;
    uint32_t next = 0;
    if (!spans) return 0;
    for (int index = 0; index < count; index++) {
        if (name == kind) addSpan(set, spans[index].first, spans[index].last);
        else { if (spans[index].first > next) addSpan(set, next, spans[index].first - 1); next = spans[index].last + 1; }
    }
    if (name != kind) addSpan(set, next, 0x10FFFF);
    return 1;
}

static int digitValue(char character) { return character >= '0' && character <= '9' ? character - '0' : (character | 32) >= 'a' && (character | 32) <= 'f' ? (character | 32) - 'a' + 10 : -1; }

// The letter after a backslash.
static uint32_t readEscaped(Expression *expression) {
    char name = *expression->place;
    if (name == 'x') {
        uint32_t value = 0;
        expression->place++;
        int isLong = *expression->place == '{', count = 0;
        if (isLong) expression->place++;
        for (; digitValue(*expression->place) >= 0 && count < (isLong ? 6 : 2); count++) value = value * 16 + (uint32_t)digitValue(*expression->place++);
        if (!count || (isLong && *expression->place++ != '}')) expression->problem = "bad \\x";
        return value;
    }
    if (name == '0' || (name >= '1' && name <= '7' && expression->place[1] >= '0' && expression->place[1] <= '7')) {    // in eights, up to three digits
        uint32_t value = 0;
        for (int count = 0; count < 3 && *expression->place >= '0' && *expression->place <= '7'; count++) value = value * 8 + (uint32_t)(*expression->place++ - '0');
        return value;
    }
    static const char names[] = "ntrfva", values[] = "\n\t\r\f\v\a";
    const char *found = name ? strchr(names, name) : NULL;
    if (found) { expression->place++; return (uint32_t)values[found - names]; }
    if (!name) { expression->problem = "it ends with \\"; return 0; }
    if ((name >= '0' && name <= '9') || ((name | 32) >= 'a' && (name | 32) <= 'z')) { expression->problem = "unknown escape"; return 0; }
    return x51ReadLetter(&expression->place);
}

static int addSet(Expression *expression) {
    expression->sets = mustHave(realloc(expression->sets, (size_t)(expression->setCount + 1) * sizeof *expression->sets));
    expression->sets[expression->setCount] = (Set){ NULL, 0, 0 };
    return expression->setCount++;
}

static void readSet(Expression *expression) {       // after the [
    static const struct { const char *name; Span spans[4]; } named[] = {
        { "[:alpha:]", { { 'A', 'Z' }, { 'a', 'z' } } }, { "[:digit:]", { { '0', '9' } } }, { "[:alnum:]", { { '0', '9' }, { 'A', 'Z' }, { 'a', 'z' } } },
        { "[:upper:]", { { 'A', 'Z' } } }, { "[:lower:]", { { 'a', 'z' } } }, { "[:space:]", { { 9, 13 }, { ' ', ' ' } } }, { "[:blank:]", { { 9, 9 }, { ' ', ' ' } } },
        { "[:punct:]", { { '!', '/' }, { ':', '@' }, { '[', '`' }, { '{', '~' } } }, { "[:xdigit:]", { { '0', '9' }, { 'A', 'F' }, { 'a', 'f' } } }, { "[:word:]", { { '0', '9' }, { 'A', 'Z' }, { '_', '_' }, { 'a', 'z' } } },
        { "[:ascii:]", { { 0, 0x7F } } }, { "[:cntrl:]", { { 0, 0x1F }, { 0x7F, 0x7F } } }, { "[:graph:]", { { '!', '~' } } }, { "[:print:]", { { ' ', '~' } } }
    };
    int number = addSet(expression), isFirst = 1;
    Set *set = &expression->sets[number];
    if (*expression->place == '^') { set->isNegated = 1; expression->place++; }
    for (; *expression->place && (*expression->place != ']' || isFirst) && !expression->problem; isFirst = 0) {
        size_t index = 0;
        const int isOpposite = strncmp(expression->place, "[:^", 3) == 0;      // [:^alpha:] is all that [:alpha:] is not
        for (; index < sizeof named / sizeof named[0]; index++) if (strncmp(expression->place, "[:", 2) == 0 && strncmp(expression->place + 2 + isOpposite, named[index].name + 2, strlen(named[index].name) - 2) == 0) break;
        if (index < sizeof named / sizeof named[0]) {
            uint32_t next = 0;
            for (int span = 0; span < 4 && named[index].spans[span].last; span++) {
                const Span *one = &named[index].spans[span];
                if (!isOpposite) addSpan(set, one->first, one->last);
                else { if (one->first > next) addSpan(set, next, one->first - 1); next = one->last + 1; }
            }
            if (isOpposite) addSpan(set, next, 0x10FFFF);
            expression->place += strlen(named[index].name) + (size_t)isOpposite;
            continue;
        }
        if (*expression->place == '\\' && expression->place[1] && addClass(set, expression->place[1])) { expression->place += 2; continue; }
        uint32_t first, last;
        if (*expression->place == '\\') { expression->place++; first = readEscaped(expression); } else first = x51ReadLetter(&expression->place);
        last = first;
        if (*expression->place == '-' && expression->place[1] && expression->place[1] != ']') {
            expression->place++;
            if (*expression->place == '\\') { expression->place++; last = readEscaped(expression); } else last = x51ReadLetter(&expression->place);
            if (last < first) expression->problem = "a range in [] is the wrong way round";
        }
        addSpan(set, first, last);
    }
    if (*expression->place != ']') { if (!expression->problem) expression->problem = "a ] is missing"; } else expression->place++;
    addCode(expression, StepSet, number, expression->ignoresCase);
}

static void readChoices(Expression *expression);

// One letter, set or group. Whether there was one.
static int readAtom(Expression *expression) {
    char character = *expression->place;
    if (!character || character == '|' || character == ')') return 0;
    if (strchr("*+?", character)) { expression->problem = "nothing to repeat"; return 0; }
    if (character == '(') {
        int usual = expression->ignoresCase;
        expression->place++;
        if (++expression->depth > 100) { expression->problem = "too many ("; return 0; }
        if (*expression->place == '?') {
            int isOn = 1;
            expression->place++;
            if (*expression->place == 'P' && expression->place[1] == '<') expression->place++;
            if (*expression->place == '<' && expression->place[1] != '=' && expression->place[1] != '!') {      // the name of a group
                while (*expression->place && *expression->place != '>') expression->place++;
                if (*expression->place) expression->place++;
            } else {
                for (; *expression->place && strchr("imsU-", *expression->place); expression->place++) { if (*expression->place == '-') isOn = 0; else if (*expression->place == 'i') expression->ignoresCase = isOn; }
                if (*expression->place == ')') { expression->place++; expression->depth--; return 1; }          // for the rest of the group it is in
                if (*expression->place++ != ':') { expression->problem = "unknown (?"; return 0; }
            }
        }
        readChoices(expression);
        if (*expression->place != ')') { if (!expression->problem) expression->problem = "a ) is missing"; return 0; }
        expression->place++;
        expression->depth--;
        expression->ignoresCase = usual;
        return 1;
    }
    if (character == '[') { expression->place++; readSet(expression); return 1; }
    if (character == '.') { expression->place++; addCode(expression, StepAny, 0, 0); return 1; }
    if (character == '^') { expression->place++; addCode(expression, StepStart, 0, 0); return 1; }
    if (character == '$') { expression->place++; addCode(expression, StepEnd, 0, 0); return 1; }
    if (character == '\\') {
        char name = expression->place[1];
        if (name && strchr("bBAz", name)) { expression->place += 2; addCode(expression, name == 'b' ? StepWord : name == 'B' ? StepNoWord : name == 'A' ? StepStart : StepEnd, 0, 0); return 1; }
        if (name && strchr("dDwWsS", name)) {
            int number = addSet(expression);
            addClass(&expression->sets[number], name);
            expression->place += 2;
            addCode(expression, StepSet, number, 0);
            return 1;
        }
        if (name == 'Q') {         // as it is written, up to \E
            for (expression->place += 2; *expression->place && strncmp(expression->place, "\\E", 2) != 0;) addCode(expression, StepLetter, (int)x51ReadLetter(&expression->place), expression->ignoresCase);
            if (*expression->place) expression->place += 2;
            return 1;
        }
        expression->place++;
        addCode(expression, StepLetter, (int)readEscaped(expression), expression->ignoresCase);
        return 1;
    }
    addCode(expression, StepLetter, (int)x51ReadLetter(&expression->place), expression->ignoresCase);
    return 1;
}

// {2}, {2,} or {2,5}; anything else is just letters.
static int readCounts(const char **place, int *least, int *most) {
    const char *at = *place + 1;
    char *end;
    if (*at < '0' || *at > '9') return 0;
    *least = (int)strtol(at, &end, 10);
    *most = *least;
    if (*end == ',') { at = end + 1; *most = -1; if (*at != '}') { if (*at < '0' || *at > '9') return 0; *most = (int)strtol(at, &end, 10); } else end = (char *)at; }
    if (*end != '}') return 0;
    *place = end + 1;
    return 1;
}

static void readRow(Expression *expression) {
    while (!expression->problem) {
        int start = expression->length, least = 1, most = 1;
        if (!readAtom(expression)) return;
        for (; !expression->problem; ) {
            char sign = *expression->place;
            if (sign == '*') { least = 0; most = -1; } else if (sign == '+') { least = 1; most = -1; } else if (sign == '?') { least = 0; most = 1; }
            else if (sign != '{' || !readCounts(&expression->place, &least, &most)) break;
            if (sign != '{') expression->place++;
            if (*expression->place == '?') expression->place++;     // as few as can be: the same, as only whether it matches is asked
            if (least > 1000 || most > 1000 || (most >= 0 && most < least)) { expression->problem = "bad repeat count"; break; }
            int length = expression->length - start;
            if (!length) break;
            Instruction *piece = mustHave(malloc((size_t)length * sizeof *piece));
            memcpy(piece, expression->code + start, (size_t)length * sizeof *piece);
            expression->length = start;
            int count = most < 0 ? least + 1 : most;
            for (int copy = 0; copy < count && !expression->problem; copy++) {
                if (copy >= least) addCode(expression, StepSplit, 1, length + (most < 0 ? 2 : 1));
                for (int index = 0; index < length && !expression->problem; index++) insertCode(expression, expression->length, piece[index]);
            }
            if (most < 0) addCode(expression, StepJump, -(length + 1), 0);
            free(piece);
        }
    }
}

static void readChoices(Expression *expression) {
    int start = expression->length, usual = expression->ignoresCase;
    readRow(expression);
    while (*expression->place == '|' && !expression->problem) {
        int length = expression->length - start;
        expression->place++;
        insertCode(expression, start, (Instruction){ StepSplit, 1, length + 2 });
        int jump = expression->length;
        addCode(expression, StepJump, 0, 0);
        int next = expression->length;
        readChoices(expression);
        if (!expression->problem) expression->code[jump].first = expression->length - jump;
        if (next > expression->length) return;
    }
    expression->ignoresCase = usual;
}

static void freeExpression(Expression *expression) {
    for (int index = 0; index < expression->setCount; index++) free(expression->sets[index].spans);
    free(expression->sets); free(expression->code); free(expression->marks); free(expression->now); free(expression->next); free(expression->waiting);
}

// What is wrong with it, or NULL.
static const char *readExpression(Expression *expression, const char *text, int ignoresCase) {
    memset(expression, 0, sizeof *expression);
    expression->place = text;
    expression->ignoresCase = ignoresCase;
    readChoices(expression);
    if (!expression->problem && *expression->place) expression->problem = "a ( is missing";
    addCode(expression, StepMatch, 0, 0);
    if (expression->problem) { freeExpression(expression); return expression->problem; }
    size_t size = (size_t)expression->length * sizeof(int);
    expression->marks = mustHave(calloc((size_t)expression->length, sizeof(int)));
    expression->now = mustHave(malloc(size)); expression->next = mustHave(malloc(size));
    expression->waiting = mustHave(malloc(2 * size + 2 * sizeof(int)));
    return NULL;
}

// The small letter of a capital and the other way round, for the alphabets that files here are
// likely to have: Latin with its accents, Greek and Cyrillic.
static uint32_t foldCase(uint32_t letter) {
    if (letter < 0x80) return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
    if (letter >= 0xC0 && letter <= 0xDE && letter != 0xD7) return letter + 32;
    if ((letter >= 0x100 && letter <= 0x137) || (letter >= 0x14A && letter <= 0x177)) return letter == 0x130 ? letter : letter | 1;
    if ((letter >= 0x139 && letter <= 0x148) || (letter >= 0x179 && letter <= 0x17E)) return letter & 1 ? letter + 1 : letter;
    if (letter == 0x178) return 0xFF;
    if ((letter >= 0x391 && letter <= 0x3A9 && letter != 0x3A2) || (letter >= 0x410 && letter <= 0x42F)) return letter + 32;
    if (letter >= 0x400 && letter <= 0x40F) return letter + 80;
    return letter;
}
static uint32_t capitalOf(uint32_t letter) {
    if (letter < 0x80) return letter >= 'a' && letter <= 'z' ? letter - 32 : letter;
    if (letter >= 0xE0 && letter <= 0xFE && letter != 0xF7) return letter - 32;
    if (letter == 0xFF) return 0x178;
    if ((letter >= 0x100 && letter <= 0x137) || (letter >= 0x14A && letter <= 0x177)) return letter == 0x131 ? letter : letter & ~1u;
    if ((letter >= 0x139 && letter <= 0x148) || (letter >= 0x179 && letter <= 0x17E)) return letter & 1 ? letter : letter - 1;
    if ((letter >= 0x3B1 && letter <= 0x3C9 && letter != 0x3C2) || (letter >= 0x430 && letter <= 0x44F)) return letter - 32;
    if (letter >= 0x450 && letter <= 0x45F) return letter - 80;
    return letter;
}
static int isWordLetter(uint32_t letter) { return letter == '_' || (letter >= '0' && letter <= '9') || ((letter | 32) >= 'a' && (letter | 32) <= 'z'); }

static int isInSet(const Set *set, uint32_t letter, int ignoresCase) {
    uint32_t low = foldCase(letter), high = capitalOf(letter);
    int isIn = 0;
    for (int index = 0; index < set->count && !isIn; index++) {
        const Span *span = &set->spans[index];
        isIn = (letter >= span->first && letter <= span->last) || (ignoresCase && ((low >= span->first && low <= span->last) || (high >= span->first && high <= span->last)));
    }
    return isIn != set->isNegated;
}

// Everything that can be reached from `start` without reading a letter. Whether the end is among it.
static int follow(Expression *expression, int start, int *list, int *count, uint32_t before, uint32_t after) {
    int waitingCount = 0;
    expression->waiting[waitingCount++] = start;
    while (waitingCount) {
        int at = expression->waiting[--waitingCount];
        const Instruction *instruction = &expression->code[at];
        if (expression->marks[at] == expression->mark) continue;
        expression->marks[at] = expression->mark;
        int isBorder = isWordLetter(before) != isWordLetter(after);
        switch (instruction->step) {
        case StepMatch: return 1;
        case StepJump: expression->waiting[waitingCount++] = at + instruction->first; break;
        case StepSplit: expression->waiting[waitingCount++] = at + instruction->second; expression->waiting[waitingCount++] = at + instruction->first; break;
        case StepStart: if (!before) expression->waiting[waitingCount++] = at + 1; break;
        case StepEnd: if (!after) expression->waiting[waitingCount++] = at + 1; break;
        case StepWord: if (isBorder) expression->waiting[waitingCount++] = at + 1; break;
        case StepNoWord: if (!isBorder) expression->waiting[waitingCount++] = at + 1; break;
        default: list[(*count)++] = at; break;
        }
    }
    return 0;
}

// Whether it is found anywhere in the line.
static int isFound(Expression *expression, const char *line) {
    int nowCount = 0;
    uint32_t before = 0;
    const char *place = line;
    for (uint32_t letter = x51ReadLetter(&place);; ) {
        const char *ahead = place;
        uint32_t after = letter ? x51ReadLetter(&ahead) : 0;
        // The states so far were found with what came before this letter; one more begins here.
        if (!nowCount) expression->mark++;
        if (follow(expression, 0, expression->now, &nowCount, before, letter)) return 1;
        if (!letter) return 0;
        int nextCount = 0;
        expression->mark++;
        for (int index = 0; index < nowCount; index++) {
            const Instruction *instruction = &expression->code[expression->now[index]];
            int fits = instruction->step == StepAny ? 1 : instruction->step == StepSet ? isInSet(&expression->sets[instruction->first], letter, instruction->second)
                     : instruction->second ? foldCase(letter) == foldCase((uint32_t)instruction->first) : letter == (uint32_t)instruction->first;
            if (fits && follow(expression, expression->now[index] + 1, expression->next, &nextCount, letter, after)) return 1;
        }
        int *other = expression->now;
        expression->now = expression->next;
        expression->next = other;
        nowCount = nextCount;
        if (!nowCount) expression->mark++;
        before = letter;
        letter = after;
        place = ahead;
    }
}

// MARK: - Patterns for names

// * and ? within one part of a path.
static int partMatches(const char *pattern, const char *patternEnd, const char *text, const char *textEnd) {
    const char *star = NULL, *mark = NULL;
    while (text < textEnd) {
        const char *nextText = text;
        x51ReadLetter(&nextText);
        if (pattern < patternEnd && *pattern == '?') { pattern++; text = nextText; }
        else if (pattern < patternEnd && *pattern == '*') { star = pattern++; mark = text; }
        else if (pattern < patternEnd && *pattern == *text) { pattern++; text++; }
        else if (star) { pattern = star + 1; x51ReadLetter(&mark); text = mark; }
        else return 0;
    }
    while (pattern < patternEnd && *pattern == '*') pattern++;
    return pattern == patternEnd;
}

static const char *endOfPart(const char *path) { return path + strcspn(path, "/"); }
static const char *afterPart(const char *end) { return *end ? end + 1 : NULL; }

// NULL is the end of a path.
static int pathMatches(const char *pattern, const char *path) {
    while (pattern && *pattern == '/') pattern++;
    if (!pattern || !*pattern) return !path;
    const char *end = endOfPart(pattern);
    if (end - pattern == 2 && pattern[0] == '*' && pattern[1] == '*') {
        for (;;) {
            if (pathMatches(afterPart(end), path)) return 1;
            if (!path) return 0;
            path = afterPart(endOfPart(path));
        }
    }
    if (!path) return 0;
    const char *pathEnd = endOfPart(path);
    return partMatches(pattern, end, path, pathEnd) && pathMatches(afterPart(end), afterPart(pathEnd));
}

// {a,b} is tried with each of them. A pattern without a / is for the name, at any depth, if `isAnywhere`.
static int nameMatches(const char *pattern, const char *path, int isAnywhere) {
    const char *open = strchr(pattern, '{'), *close = NULL;
    int depth = 0;
    for (const char *place = open; place && *place && !close; place++) {
        if (*place == '{') depth++;
        else if (*place == '}' && --depth == 0) close = place;
    }
    if (strncmp(pattern, "./", 2) == 0) return nameMatches(pattern + 2, path, isAnywhere);
    if (!close) {
        if (!isAnywhere || strchr(pattern, '/')) return pathMatches(pattern, path);
        const char *name = strrchr(path, '/');
        return pathMatches(pattern, name ? name + 1 : path);
    }
    const char *start = open + 1;
    for (const char *place = start; place <= close; place++) {
        if (*place == '{') depth++;
        else if (*place == '}' && place < close) depth--;
        if (place != close && (*place != ',' || depth)) continue;
        X51Text whole = { 0 };
        x51AddBytes(&whole, pattern, (size_t)(open - pattern));
        x51AddBytes(&whole, start, (size_t)(place - start));
        x51AddText(&whole, close + 1);
        int matches = nameMatches(x51TextOf(&whole), path, isAnywhere);
        x51FreeText(&whole);
        if (matches) return 1;
        start = place + 1;
    }
    return 0;
}

// MARK: - Going through folders, without what .gitignore names

typedef struct { char *folder, *pattern; int isNegated, isForFolders, isAnywhere; } Rule;   // folder: from where the walk began
typedef struct { Rule *rules; int ruleCount; int (*visit)(void *context, const char *path, const char *relative); void *context; } Walk;

static void addRules(Walk *walk, const char *folder, const char *text) {
    while (*text) {
        size_t length = strcspn(text, "\n"), used = length;
        while (used && strchr(" \t\r", text[used - 1])) used--;
        char *whole = mustHave(strndup(text, used)), *line = whole;
        text += length + (text[length] == '\n');
        Rule rule = { NULL, NULL, 0, 0, 0 };
        if (*line == '#') *line = 0;
        if (*line == '!') { rule.isNegated = 1; line++; }
        if (line[0] == '\\' && (line[1] == '#' || line[1] == '!')) line++;
        for (size_t end = strlen(line); end && line[end - 1] == '/';) { line[--end] = 0; rule.isForFolders = 1; }
        if (*line) {
            rule.isAnywhere = !strchr(line, '/');
            rule.pattern = copyOf(line + strspn(line, "/"));
            rule.folder = copyOf(folder);
            walk->rules = mustHave(realloc(walk->rules, (size_t)(walk->ruleCount + 1) * sizeof *walk->rules));
            walk->rules[walk->ruleCount++] = rule;
        }
        free(whole);
    }
}

static int isIgnored(const Walk *walk, const char *relative, int isFolder) {
    int result = 0;
    for (int index = 0; index < walk->ruleCount; index++) {     // the last one that fits counts
        const Rule *rule = &walk->rules[index];
        size_t length = strlen(rule->folder);
        if (rule->isForFolders && !isFolder) continue;
        if (length && (strncmp(relative, rule->folder, length) != 0 || relative[length] != '/')) continue;
        if (nameMatches(rule->pattern, relative + (length ? length + 1 : 0), rule->isAnywhere)) result = !rule->isNegated;
    }
    return result;
}

typedef struct { char *name; int isFolder; } Entry;
static int compareEntries(const void *left, const void *right) { return strcmp(((const Entry *)left)->name, ((const Entry *)right)->name); }

// 0 if a visit said that it is enough.
static int walkFolder(Walk *walk, const char *folder, const char *relative) {
    static const char *const skipped[] = { ".git", ".hg", ".svn", "node_modules", "target", "__pycache__", ".venv", "venv" };
    char path[X51_LONGEST_PATH], below[X51_LONGEST_PATH];
    const int before = walk->ruleCount;
    X51Text text = { 0 };
    Entry *entries = NULL;
    int count = 0, goesOn = 1;
    struct dirent *entry;
    if (tend()) return 0;
    if ((size_t)snprintf(path, sizeof path, "%s/.gitignore", folder) >= sizeof path) return 1;
    if (readWholeFile(path, &text) == 0) addRules(walk, relative, x51TextOf(&text));
    x51FreeText(&text);
    DIR *directory = opendir(folder);
    while (directory && (entry = readdir(directory))) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 || (entry->d_type != X51KindDirectory && entry->d_type != X51KindFile)) continue;
        if (count % 64 == 0) entries = mustHave(realloc(entries, (size_t)(count + 64) * sizeof *entries));
        entries[count++] = (Entry){ copyOf(entry->d_name), entry->d_type == X51KindDirectory };
    }
    if (directory) closedir(directory);
    if (count) qsort(entries, (size_t)count, sizeof *entries, compareEntries);
    for (int index = 0; index < count; index++) {
        int isSkipped = 0;
        for (size_t number = 0; entries[index].isFolder && number < sizeof skipped / sizeof skipped[0]; number++) isSkipped |= strcmp(entries[index].name, skipped[number]) == 0;
        if (goesOn && !isSkipped && (size_t)snprintf(path, sizeof path, "%s%s%s", folder, strcmp(folder, "/") == 0 ? "" : "/", entries[index].name) < sizeof path) {
            snprintf(below, sizeof below, "%s%s%s", relative, *relative ? "/" : "", entries[index].name);
            if (!isIgnored(walk, below, entries[index].isFolder)) goesOn = entries[index].isFolder ? walkFolder(walk, path, below) : walk->visit(walk->context, path, below);
        }
        free(entries[index].name);
    }
    free(entries);
    while (walk->ruleCount > before) { walk->ruleCount--; free(walk->rules[walk->ruleCount].folder); free(walk->rules[walk->ruleCount].pattern); }
    return goesOn;
}

// As the model should name it: from the working directory, if it is in there.
static const char *shownPath(const char *path) {
    char here[X51_LONGEST_PATH];
    size_t length = getcwd(here, sizeof here) ? strlen(here) : 0;
    if (length == 1) return path + 1;
    return length && strncmp(path, here, length) == 0 && path[length] == '/' ? path + length + 1 : path;
}

static int rootOf(const X51Json *input, char root[X51_LONGEST_PATH], struct X51FileInformation *information, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path");
    makeAbsolute(path && *path ? path : ".", root);
    if (x51FileInformation(root, information, 1) == 0) return 1;
    x51AddFormat(output, "%s does not exist", root);
    return 0;
}

// MARK: - glob

#define MOST_NAMES 500
typedef struct { const char *pattern; X51Text *output; int count, hasMore; } Names;

static int visitName(void *context, const char *path, const char *relative) {
    Names *names = context;
    if (!nameMatches(names->pattern, relative, 1)) return 1;
    if (names->count == MOST_NAMES) { names->hasMore = 1; return 0; }
    x51AddFormat(names->output, "%s%s", names->count++ ? "\n" : "", shownPath(path));
    return 1;
}

int globTool(const X51Json *input, X51Text *output) {
    char root[X51_LONGEST_PATH];
    struct X51FileInformation information;
    Names names = { x51JsonTextOf(input, "pattern"), output, 0, 0 };
    if (!names.pattern) return missing(output, "pattern");
    if (!rootOf(input, root, &information, output)) return 1;
    if (information.kind != X51KindDirectory) { x51AddFormat(output, "%s is not a directory", root); return 1; }
    Walk walk = { NULL, 0, visitName, &names };
    walkFolder(&walk, root, "");
    free(walk.rules);
    if (!names.count) x51AddText(output, "no matches");
    if (names.hasMore) x51AddFormat(output, "\n…[truncated: more than %d matches; narrow the pattern]", MOST_NAMES);
    return 0;
}

// MARK: - grep

#define LONGEST_LINE 300        // letters
typedef struct { Expression expression; const char *filter; X51Text *output; int count, limit, around, hasMore; } Hits;

static void addLine(X51Text *output, const char *path, int number, const char *line, char mark) {
    const char *place = line;
    int count = 0;
    while (*place && count < LONGEST_LINE) { x51ReadLetter(&place); count++; }
    x51AddFormat(output, "%s%s%c%d%c", output->length ? "\n" : "", path, mark, number, mark);
    x51AddBytes(output, line, (size_t)(place - line));
    if (*place) x51AddText(output, "…");
}

static int visitText(void *context, const char *path, const char *relative) {
    Hits *hits = context;
    X51Text text = { 0 };
    char **lines = NULL;
    int lineCount = 0, shownUpTo = 0, foundHere = 0, lastMatch = -1;
    if (hits->filter && !nameMatches(hits->filter, relative, 1)) return 1;
    int status = readFileUpTo(path, &text, LARGEST_SEARCHED);
    if (status == X51ErrorNotExecutable && !memchr(text.bytes, 0, text.length < 8000 ? text.length : 8000)) {       // text with a stray zero byte further on
        for (size_t index = 0; index < text.length; index++) if (!text.bytes[index]) text.bytes[index] = '?';
        status = 0;
    }
    if (status || !text.length) { x51FreeText(&text); return !tend(); }     // not text, or too large
    for (char *place = text.bytes; *place;) {
        if (lineCount % 256 == 0) lines = mustHave(realloc(lines, (size_t)(lineCount + 256) * sizeof *lines));
        lines[lineCount++] = place;
        place += strcspn(place, "\n");
        if (*place) *place++ = 0;
    }
    const char *shown = shownPath(path);
    for (int index = 0; index < lineCount; index++) {
        size_t length = strlen(lines[index]);
        if (length && lines[index][length - 1] == '\r') lines[index][length - 1] = 0;
        if (index % 1000 == 999 && tend()) break;
        if (!isFound(&hits->expression, lines[index])) {
            if (lastMatch >= 0 && index <= lastMatch + hits->around) { addLine(hits->output, shown, index + 1, lines[index], '-'); shownUpTo = index + 1; }
            continue;
        }
        if (hits->count == hits->limit) { hits->hasMore = 1; break; }
        hits->count++;
        int from = index - hits->around;
        if (from < shownUpTo) from = shownUpTo;
        if (hits->around && hits->output->length && (!foundHere || from > shownUpTo)) x51AddText(hits->output, "\n--");
        for (; from < index; from++) addLine(hits->output, shown, from + 1, lines[from], '-');
        addLine(hits->output, shown, index + 1, lines[index], ':');
        shownUpTo = index + 1;
        lastMatch = index;
        foundHere = 1;
    }
    free(lines);
    x51FreeText(&text);
    return !hits->hasMore && !wasInterrupted;
}

int grepTool(const X51Json *input, X51Text *output) {
    char root[X51_LONGEST_PATH];
    struct X51FileInformation information;
    const char *pattern = x51JsonTextOf(input, "pattern"), *problem;
    int limit = (int)x51JsonNumberOf(input, "max_results", 200), around = (int)x51JsonNumberOf(input, "context", 0);
    Hits hits = { .filter = x51JsonTextOf(input, "glob"), .output = output, .limit = limit < 1 ? 1 : limit > 2000 ? 2000 : limit, .around = around < 0 ? 0 : around > 5 ? 5 : around };
    if (!pattern) return missing(output, "pattern");
    if ((problem = readExpression(&hits.expression, pattern, x51JsonIsTrue(input, "case_insensitive")))) { x51AddFormat(output, "invalid input: bad regex: %s", problem); return 1; }
    if (!rootOf(input, root, &information, output)) { freeExpression(&hits.expression); return 1; }
    if (information.kind == X51KindDirectory) {
        Walk walk = { NULL, 0, visitText, &hits };
        walkFolder(&walk, root, "");
        free(walk.rules);
    } else visitText(&hits, root, strrchr(root, '/') + 1);
    freeExpression(&hits.expression);
    if (!output->length) x51AddText(output, "no matches");
    if (hits.hasMore) x51AddFormat(output, "\n…[truncated at %d matches; narrow the pattern or path, or raise max_results]", hits.limit);
    return 0;
}
