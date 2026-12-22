// grep: the lines a pattern is found in. Patterns have . [...] * + ? ^ $ and \.
// -i ignores case, -v shows the other lines, -n numbers them, -c counts, -l names files.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ignoresCase, isInverted, showsNumbers, countsOnly, namesOnly;

static int sameCharacter(char left, char right) { return ignoresCase ? tolower(left) == tolower(right) : left == right; }

// The end of the single-character item at `pattern`.
static const char *endOfItem(const char *pattern) {
    if (*pattern == '\\' && pattern[1]) return pattern + 2;
    if (*pattern == '[') {
        const char *position = pattern + 1;
        if (*position == '^') position++;
        if (*position == ']') position++;
        while (*position && *position != ']') position++;
        if (*position) return position + 1;
    }
    return pattern + 1;
}
static int itemMatches(const char *pattern, const char *end, char character) {
    if (!character) return 0;
    if (*pattern == '.') return 1;
    if (*pattern == '\\') return sameCharacter(pattern[1], character);
    if (*pattern == '[' && end > pattern + 1) {
        const char *position = pattern + 1;
        int isNegated = *position == '^', matches = 0;
        if (isNegated) position++;
        while (position < end - 1) {
            char low = *position++, high = low;
            if (*position == '-' && position + 1 < end - 1) { high = position[1]; position += 2; }
            if (character >= low && character <= high) matches = 1;
            if (ignoresCase && ((toupper(character) >= low && toupper(character) <= high) || (tolower(character) >= low && tolower(character) <= high))) matches = 1;
        }
        return matches != isNegated;
    }
    return sameCharacter(*pattern, character);
}
static int matchesHere(const char *pattern, const char *text) {
    while (*pattern) {
        if (*pattern == '$' && !pattern[1]) return !*text;
        const char *end = endOfItem(pattern);
        if (*end == '*' || *end == '+' || *end == '?') {
            int least = *end == '+', most = *end == '?' ? 1 : 0x7FFFFFFF, count = 0;
            while (count < most && itemMatches(pattern, end, text[count])) count++;
            for (; count >= least; count--) if (matchesHere(end + 1, text + count)) return 1;
            return 0;
        }
        if (!itemMatches(pattern, end, *text)) return 0;
        text++;
        pattern = end;
    }
    return 1;
}
static int isFound(const char *pattern, const char *text) {
    if (*pattern == '^') return matchesHere(pattern + 1, text);
    do if (matchesHere(pattern, text)) return 1; while (*text++);
    return 0;
}

static int search(FILE *file, const char *pattern, const char *name) {
    char *line = NULL;
    size_t capacity = 0;
    long length;
    int number = 0, foundCount = 0;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        number++;
        if (length && line[length - 1] == '\n') line[length - 1] = 0;
        if (isFound(pattern, line) == isInverted) continue;
        foundCount++;
        if (namesOnly) { puts(name ? name : "(input)"); break; }
        if (countsOnly) continue;
        if (name) printf("%s:", name);
        if (showsNumbers) printf("%d:", number);
        puts(line);
    }
    if (countsOnly) { if (name) printf("%s:", name); printf("%d\n", foundCount); }
    free(line);
    return foundCount;
}

int main(int count, char **arguments) {
    int first = 1, found = 0, hasFailed = 0;
    for (; first < count && arguments[first][0] == '-' && arguments[first][1]; first++) {
        for (const char *option = arguments[first] + 1; *option; option++) {
            if (*option == 'i') ignoresCase = 1; else if (*option == 'v') isInverted = 1; else if (*option == 'n') showsNumbers = 1;
            else if (*option == 'c') countsOnly = 1; else if (*option == 'l') namesOnly = 1;
            else { fprintf(stderr, "grep: unknown option -%c\n", *option); return 2; }
        }
    }
    if (first == count) { fprintf(stderr, "usage: grep [-ivncl] pattern [file ...]\n"); return 2; }
    const char *pattern = arguments[first++];
    if (first == count) return !search(stdin, pattern, NULL);
    for (int index = first; index < count; index++) {
        FILE *file = fopen(arguments[index], "r");
        if (!file) { perror(arguments[index]); hasFailed = 1; continue; }
        found += search(file, pattern, count - first > 1 || namesOnly ? arguments[index] : NULL);
        fclose(file);
    }
    return hasFailed ? 2 : !found;
}
