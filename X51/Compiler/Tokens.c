// Text to tokens, and what the lines that begin with # ask for: other files, macros, and parts
// that are left out.
#include "Compiler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// MARK: - Names

#define NAME_BUCKETS 4096u
static Name *names[NAME_BUCKETS];

Name *nameFor(const char *text, uint32_t length) {
    uint32_t hash = 2166136261u;
    for (uint32_t index = 0; index < length; index++) hash = (hash ^ (uint8_t)text[index]) * 16777619u;
    Name **bucket = &names[hash % NAME_BUCKETS];
    for (Name *name = *bucket; name; name = name->next) if (name->hash == hash && name->length == length && memcmp(name->text, text, length) == 0) return name;
    Name *name = make(sizeof *name);
    name->text = makeText(text, length);
    name->length = length;
    name->hash = hash;
    name->next = *bucket;
    *bucket = name;
    return name;
}

static int isNameStart(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int isNumeral(int c) { return c >= '0' && c <= '9'; }

// MARK: - Text to tokens

// Joins lines that end in a backslash; as many empty ones follow them, so that the numbers stay.
static void joinLines(char *text) {
    char *to = text;
    uint32_t joined = 0;
    for (const char *from = text; *from; from++) {
        if (*from == '\r' && from[1] == '\n') continue;
        if (*from == '\\' && (from[1] == '\n' || (from[1] == '\r' && from[2] == '\n'))) { from += from[1] == '\n' ? 1 : 2; joined++; continue; }
        *to++ = *from;
        if (*from == '\n') for (; joined; joined--) *to++ = '\n';
    }
    *to = 0;
}

static uint32_t markLength(const char *text) {
    static const char longMarks[] = "...<<=>>=", pairs[] = "->++--<<>><=>===!=&&||*=/=%=+=-=&=^=|=##";
    for (const char *mark = longMarks; *mark; mark += 3) if (strncmp(text, mark, 3) == 0) return 3;
    for (const char *mark = pairs; *mark; mark += 2) if (text[0] == mark[0] && text[1] == mark[1]) return 2;
    return 1;
}

static Token *tokensOfText(const SourceFile *file, const char *text) {
    Token first = { 0 }, *last = &first;
    uint32_t line = 1;
    int beginsLine = 1, hasSpace = 0;
    for (;;) {
        if (*text == '\n') { line++; beginsLine = 1; hasSpace = 0; text++; continue; }
        if (*text == ' ' || *text == '\t' || *text == '\f' || *text == '\v') { hasSpace = 1; text++; continue; }
        if (text[0] == '/' && text[1] == '/') { while (*text && *text != '\n') text++; continue; }
        Token *token = last->next = make(sizeof *token);
        token->file = file;
        token->line = line;
        token->text = text;
        token->beginsLine = (uint8_t)beginsLine;
        token->hasSpace = (uint8_t)hasSpace;
        if (text[0] == '/' && text[1] == '*') {
            const char *end = strstr(text + 2, "*/");
            if (!end) fail(token, "this comment does not end");
            for (; text < end; text++) if (*text == '\n') line++;
            text = end + 2;
            hasSpace = 1;
            last->next = NULL;
            continue;
        }
        const char *end = text;
        if (!*text) {
            token->kind = TokenEnd;
            token->beginsLine = 1;
            return first.next;
        } else if (isNameStart(*text)) {
            while (isNameStart(*end) || isNumeral(*end)) end++;
            token->kind = TokenName;
            token->name = nameFor(text, (uint32_t)(end - text));
        } else if (isNumeral(*text) || (*text == '.' && isNumeral(text[1]))) {
            for (; isNameStart(*end) || isNumeral(*end) || *end == '.'; end++) if (strchr("eEpP", *end) && (end[1] == '+' || end[1] == '-')) end++;
            token->kind = TokenNumber;
        } else if (*text == '"' || *text == '\'') {
            for (end++; *end != *text; end++) {
                if (*end == '\\' && end[1]) end++;
                if (!*end || *end == '\n') fail(token, "the closing %c is missing", *text);
            }
            end++;
            token->kind = *text == '"' ? TokenText : TokenCharacter;
        } else {
            end += markLength(text);
            token->kind = TokenMark;
            for (const char *letter = end; letter > text; letter--) token->mark = token->mark << 8 | (uint8_t)letter[-1];
        }
        token->length = (uint32_t)(end - text);
        text = end;
        last = token;
        beginsLine = hasSpace = 0;
    }
}

static Token *copyToken(const Token *token) {
    Token *copy = make(sizeof *copy);
    *copy = *token;
    copy->next = NULL;
    return copy;
}

static Token *endToken(const Token *place) {
    Token *token = copyToken(place);
    token->kind = TokenEnd;
    token->mark = 0;
    token->length = 0;
    token->beginsLine = 1;
    return token;
}

static int isMark(const Token *token, uint32_t mark) { return token->kind == TokenMark && token->mark == mark; }

typedef struct OnceFile { const char *name; struct OnceFile *next; } OnceFile;
static OnceFile *onceFiles;     // those with #pragma once

// MARK: - Macros

typedef struct HideList { const struct Macro *macro; struct HideList *next; } HideList;
typedef struct Macro { Name *name; int isFunction, isVariadic; uint32_t parameterCount; Name *parameters[64]; Token *body; struct Macro *next; } Macro;
static Macro *allMacros, *commandMacros;

static Name *fileName, *lineName, *variadicName, *definedName;

static int isHidden(const HideList *list, const Macro *macro) {
    for (; list; list = list->next) if (list->macro == macro) return 1;
    return 0;
}

static HideList *hideMore(HideList *list, const HideList *more) {
    for (; more; more = more->next) {
        if (isHidden(list, more->macro)) continue;
        HideList *item = make(sizeof *item);
        item->macro = more->macro;
        item->next = list;
        list = item;
    }
    return list;
}

static HideList *hiddenByBoth(const HideList *left, const HideList *right) {
    HideList *result = NULL;
    for (; left; left = left->next) if (isHidden(right, left->macro)) result = hideMore(result, &(HideList){ left->macro, NULL });
    return result;
}

static Token *expandAll(Token *list);

static Token *textToken(const Token *place, char *text, TokenKind kind) {
    Token *token = copyToken(place);
    token->kind = kind;
    token->text = text;
    token->length = (uint32_t)strlen(text);
    token->mark = 0;
    token->name = NULL;
    return token;
}

static Token *numberToken(const Token *place, uint64_t number) {
    char text[24];
    snprintf(text, sizeof text, "%llu", (unsigned long long)number);
    return textToken(place, makeText(text, strlen(text)), TokenNumber);
}

// #parameter: the argument as a text.
static Token *spelled(const Token *place, const Token *list) {
    size_t length = 3;
    for (const Token *token = list; token->kind != TokenEnd; token = token->next) length += token->length * 2 + 1;
    char *text = make(length), *to = text;
    *to++ = '"';
    for (const Token *token = list; token->kind != TokenEnd; token = token->next) {
        if (token != list && (token->hasSpace || token->beginsLine)) *to++ = ' ';
        for (uint32_t index = 0; index < token->length; index++) {
            char letter = token->text[index];
            if ((token->kind == TokenText || token->kind == TokenCharacter) && (letter == '"' || letter == '\\')) *to++ = '\\';
            *to++ = letter;
        }
    }
    *to++ = '"';
    return textToken(place, text, TokenText);
}

// left ## right.
static Token *pasted(const Token *left, const Token *right) {
    char *text = make(left->length + right->length + 1);
    memcpy(text, left->text, left->length);
    memcpy(text + left->length, right->text, right->length);
    Token *token = tokensOfText(left->file, text);
    if (token->kind == TokenEnd || token->next->kind != TokenEnd) fail(left, "\"%s\", put together by ##, is not one token", text);
    token->line = left->line;
    token->beginsLine = left->beginsLine;
    token->hasSpace = left->hasSpace;
    token->next = NULL;
    return token;
}

static int parameterOf(const Macro *macro, const Token *token) {
    if (token->kind == TokenName) for (uint32_t index = 0; index < macro->parameterCount; index++) if (macro->parameters[index] == token->name) return (int)index;
    return -1;
}

// The macro's body with the arguments in it.
static Token *fillIn(const Macro *macro, Token **arguments) {
    Token first = { 0 }, *last = &first, *beforeLast = NULL;
    Token *expanded[64] = { 0 };
    int leftIsEmpty = 0;                // of a ##, whose left side was an argument without anything
    for (const Token *token = macro->body; token->kind != TokenEnd; token = token->next) {
        if (macro->isFunction && isMark(token, '#') && parameterOf(macro, token->next) >= 0) {
            beforeLast = last;
            last = last->next = spelled(token, arguments[parameterOf(macro, token->next)]);
            token = token->next;
            continue;
        }
        int pastes = isMark(token, MARK2('#', '#')) && last != &first;
        if (pastes) token = token->next;
        int parameter = parameterOf(macro, token), isBeforePaste = isMark(token->next, MARK2('#', '#'));
        const Token *added;
        if (parameter < 0) {
            added = token;
        } else if (pastes || isBeforePaste) {
            added = arguments[parameter];
        } else {
            if (!expanded[parameter]) {
                Token copyFirst = { 0 }, *copyLast = &copyFirst;
                for (const Token *each = arguments[parameter]; each; each = each->next) copyLast = copyLast->next = copyToken(each);
                expanded[parameter] = expandAll(copyFirst.next);
            }
            added = expanded[parameter];
        }
        if (pastes && parameter >= 0 && macro->isVariadic && parameter == (int)macro->parameterCount - 1 && isMark(last, ',')) {
            if (added->kind == TokenEnd) { last = beforeLast; last->next = NULL; }      // , ## __VA_ARGS__ without any
            pastes = 0;
        }
        int isFirst = 1;
        for (const Token *each = added; each->kind != TokenEnd; each = each->next) {
            if (pastes && isFirst && !leftIsEmpty) {
                Token *joined = pasted(last, each);
                beforeLast->next = joined;
                last = joined;
            } else {
                beforeLast = last;
                last = last->next = copyToken(each);
                if (isFirst) last->hasSpace = token->hasSpace;
            }
            isFirst = 0;
            if (parameter < 0) break;
        }
        leftIsEmpty = isFirst && isBeforePaste && !(pastes && !leftIsEmpty);
    }
    return first.next;
}

// If `token` is a macro: what stands in its place, followed by the rest. Otherwise NULL.
static Token *expanded(Token *token) {
    if (token->kind != TokenName) return NULL;
    if (token->name == lineName || token->name == fileName) {
        Token *result;
        if (token->name == lineName) result = numberToken(token, token->line);
        else {
            char *text = make(strlen(token->file->name) + 3);
            snprintf(text, strlen(token->file->name) + 3, "\"%s\"", token->file->name);
            result = textToken(token, text, TokenText);
        }
        result->next = token->next;
        return result;
    }
    const Macro *macro = token->name->macro;
    if (!macro || isHidden(token->hidden, macro)) return NULL;
    Token *arguments[64] = { 0 }, *rest = token->next;
    HideList *hidden = token->hidden;
    if (macro->isFunction) {
        if (!isMark(rest, '(')) return NULL;
        uint32_t count = 0, depth = 0;
        Token first = { 0 }, *last = &first;
        for (rest = rest->next;; rest = rest->next) {
            if (rest->kind == TokenEnd) fail(token, "the arguments of the macro %s do not end", macro->name->text);
            int isClosing = depth == 0 && isMark(rest, ')');
            if (isClosing || (depth == 0 && isMark(rest, ',') && !(macro->isVariadic && count == macro->parameterCount - 1))) {
                last->next = endToken(token);
                if (count < 64) arguments[count] = first.next;
                count++;
                first.next = NULL;
                last = &first;
                if (isClosing) break;
                continue;
            }
            if (isMark(rest, '(')) depth++;
            if (isMark(rest, ')')) depth--;
            last = last->next = copyToken(rest);
        }
        if (macro->parameterCount == 0 && count == 1 && arguments[0]->kind == TokenEnd) count = 0;
        if (macro->isVariadic && count == macro->parameterCount - 1) arguments[count++] = endToken(token);
        if (count != macro->parameterCount) fail(token, "the macro %s takes %u arguments, not %u", macro->name->text, macro->parameterCount, count);
        hidden = hiddenByBoth(token->hidden, rest->hidden);
        rest = rest->next;
    }
    hidden = hideMore(hidden, &(HideList){ macro, NULL });
    Token *body = fillIn(macro, arguments), *last = NULL;
    for (Token *each = body; each; each = each->next) {
        each->hidden = hideMore(each->hidden, hidden);
        each->line = token->line;
        each->file = token->file;
        each->beginsLine = 0;
        last = each;
    }
    if (!body) return rest;
    body->beginsLine = token->beginsLine;
    body->hasSpace = token->hasSpace;
    last->next = rest;
    return body;
}

static Token *expandAll(Token *list) {
    Token first = { 0 }, *last = &first;
    for (Token *token = list; token;) {
        Token *replaced = expanded(token);
        if (replaced) { token = replaced; continue; }
        last = last->next = token;
        token = token->kind == TokenEnd ? NULL : token->next;
    }
    return first.next;
}

static void readDefinition(Token *line) {
    if (line->kind != TokenName) fail(line, "a macro needs a name");
    Macro *macro = make(sizeof *macro);
    macro->name = line->name;
    Token *token = line->next;
    if (isMark(token, '(') && !token->hasSpace) {
        macro->isFunction = 1;
        for (token = token->next; !isMark(token, ')');) {
            if (macro->parameterCount == 64) fail(token, "too many parameters");
            if (isMark(token, MARK3('.', '.', '.'))) { macro->isVariadic = 1; macro->parameters[macro->parameterCount++] = variadicName; }
            else if (token->kind == TokenName && !macro->isVariadic) macro->parameters[macro->parameterCount++] = token->name;
            else fail(token, "a parameter's name should be here");
            token = token->next;
            if (isMark(token, ',')) token = token->next;
            else if (!isMark(token, ')')) fail(token, "the parameters should end here");
        }
        token = token->next;
    }
    macro->body = token;
    macro->name->macro = macro;
    macro->next = allMacros;
    allMacros = macro;
}

void forgetMacros(void) {
    for (Macro *macro = allMacros; macro; macro = macro->next) macro->name->macro = NULL;
    for (Macro *macro = commandMacros; macro; macro = macro->next) if (!macro->name->macro) macro->name->macro = macro;
    allMacros = commandMacros;
    onceFiles = NULL;
}

// MARK: - The value after #if

static Token *condition;        // where reading has come to

static int64_t conditionValue(int level);

static int64_t conditionPart(void) {
    Token *token = condition;
    condition = token->next;
    if (isMark(token, '(')) {
        int64_t value = conditionValue(0);
        if (!isMark(condition, ')')) fail(token, "the closing ) is missing");
        condition = condition->next;
        return value;
    }
    if (isMark(token, '!')) return !conditionPart();
    if (isMark(token, '-')) return -conditionPart();
    if (isMark(token, '+')) return conditionPart();
    if (isMark(token, '~')) return ~conditionPart();
    if (token->kind == TokenName) return 0;
    if (token->kind == TokenNumber) return (int64_t)strtoul(token->text, NULL, 0);
    if (token->kind == TokenCharacter) return (uint8_t)token->text[1];
    fail(token, "this cannot be part of a condition");
}

static int conditionLevel(uint32_t mark) {
    switch (mark) {
    case MARK2('|', '|'): return 1;
    case MARK2('&', '&'): return 2;
    case '|': return 3;
    case '^': return 4;
    case '&': return 5;
    case MARK2('=', '='): case MARK2('!', '='): return 6;
    case '<': case '>': case MARK2('<', '='): case MARK2('>', '='): return 7;
    case MARK2('<', '<'): case MARK2('>', '>'): return 8;
    case '+': case '-': return 9;
    case '*': case '/': case '%': return 10;
    default: return 0;
    }
}

static int64_t conditionValue(int level) {
    int64_t left = conditionPart();
    for (;;) {
        Token *token = condition;
        int own = token->kind == TokenMark ? conditionLevel(token->mark) : 0;
        if (own <= level) break;
        condition = token->next;
        int64_t right = conditionValue(own);
        switch (token->mark) {
        case MARK2('|', '|'): left = left || right; break;
        case MARK2('&', '&'): left = left && right; break;
        case '|': left |= right; break;
        case '^': left ^= right; break;
        case '&': left &= right; break;
        case MARK2('=', '='): left = left == right; break;
        case MARK2('!', '='): left = left != right; break;
        case '<': left = left < right; break;
        case '>': left = left > right; break;
        case MARK2('<', '='): left = left <= right; break;
        case MARK2('>', '='): left = left >= right; break;
        case MARK2('<', '<'): left = (int64_t)((uint64_t)left << right); break;
        case MARK2('>', '>'): left >>= right; break;
        case '+': left += right; break;
        case '-': left -= right; break;
        case '*': left *= right; break;
        default:
            if (right == 0) fail(token, "division by zero");
            left = token->mark == '/' ? left / right : left % right;
        }
    }
    if (level == 0 && isMark(condition, '?')) {
        condition = condition->next;
        int64_t first = conditionValue(0);
        if (!isMark(condition, ':')) fail(condition, "a : should be here");
        condition = condition->next;
        int64_t second = conditionValue(0);
        left = left ? first : second;
    }
    return left;
}

static int isTrue(const Token *directive, Token *line) {
    Token first = { 0 }, *last = &first;
    for (Token *token = line; token; token = token->next) {
        if (token->kind != TokenName || token->name != definedName) { last = last->next = copyToken(token); continue; }
        int isEnclosed = isMark(token->next, '(');
        const Token *asked = isEnclosed ? token->next->next : token->next;
        if (asked->kind != TokenName) fail(token, "a name should follow defined");
        last = last->next = numberToken(token, asked->name->macro != NULL);
        token = isEnclosed ? asked->next : (Token *)asked;
    }
    condition = expandAll(first.next);
    if (condition->kind == TokenEnd) fail(directive, "the condition is missing");
    int64_t value = conditionValue(0);
    if (condition->kind != TokenEnd) fail(condition, "the condition should end here");
    return value != 0;
}

// MARK: - Files

#define FOLDER_LIMIT 32
static const char *headerFolders[FOLDER_LIMIT];
static uint32_t headerFolderCount;

void addHeaderFolder(const char *path) { if (headerFolderCount < FOLDER_LIMIT) headerFolders[headerFolderCount++] = path; }

static Token *openFile(const char *path) {
    for (const OnceFile *once = onceFiles; once; once = once->next) if (strcmp(once->name, path) == 0) return tokensOfText(NULL, "");
    size_t length;
    char *text = (char *)readWholeFile(path, &length);
    if (!text) return NULL;
    SourceFile *file = make(sizeof *file);
    const char *slash = strrchr(path, '/');
    file->name = makeText(path, strlen(path));
    file->folder = slash ? makeText(path, (size_t)(slash - path) + 1) : "";
    file->text = text;
    joinLines(text);
    return tokensOfText(file, text);
}

static Token *include(const Token *directive, Token *line) {
    char path[1024];
    int isNear = line->kind == TokenText;
    if (!isNear && !isMark(line, '<')) line = expandAll(line);
    if (line->kind == TokenText) {
        isNear = 1;
        snprintf(path, sizeof path, "%s%.*s", directive->file->folder, (int)line->length - 2, line->text + 1);
        Token *tokens = openFile(path);
        if (tokens) return tokens;
    } else if (!isMark(line, '<')) {
        fail(directive, "a file's name should be here, in \"\" or <>");
    }
    char name[512] = "";
    size_t length = 0;
    if (isNear) length = (size_t)snprintf(name, sizeof name, "%.*s", (int)line->length - 2, line->text + 1);
    else for (const Token *token = line->next; !isMark(token, '>'); token = token->next) {
        if (token->kind == TokenEnd) fail(directive, "the closing > is missing");
        length += (size_t)snprintf(name + length, sizeof name - length, "%.*s", (int)token->length, token->text);
        if (length >= sizeof name) fail(directive, "the name is too long");
    }
    for (uint32_t index = 0; index < headerFolderCount; index++) {
        snprintf(path, sizeof path, "%s/%s", headerFolders[index], name);
        Token *tokens = openFile(path);
        if (tokens) return tokens;
    }
    fail(directive, "there is no file %s", name);
}

// MARK: - The lines that begin with #

typedef struct Group { const Token *token; int hasBeenTaken, isLast; struct Group *outer; } Group;
static Group *groups;

static Token *afterLine(Token *token) {
    while (!token->beginsLine) token = token->next;
    return token;
}

static int isDirective(const Token *token, const char *name) { return token->kind == TokenName && !token->beginsLine && strcmp(token->name->text, name) == 0; }

// The # of the next #else, #elif or #endif that belongs to the group.
static Token *skipGroup(Token *token) {
    for (uint32_t depth = 0; token->kind != TokenEnd; token = token->next) {
        if (!token->beginsLine || !isMark(token, '#')) continue;
        const Token *name = token->next;
        if (isDirective(name, "if") || isDirective(name, "ifdef") || isDirective(name, "ifndef")) { depth++; continue; }
        if (depth == 0 && (isDirective(name, "else") || isDirective(name, "elif") || isDirective(name, "endif"))) return token;
        if (isDirective(name, "endif")) depth--;
    }
    fail(groups->token, "the #endif for this is missing");
}

// Does what the line at `hash` says; where reading goes on.
static Token *obey(Token *hash) {
    Token *name = hash->next;
    if (name->beginsLine) return name;
    Token *rest = afterLine(name), first = { 0 }, *last = &first;
    for (Token *token = name->next; token != rest; token = token->next) last = last->next = copyToken(token);
    last->next = endToken(name);
    Token *line = first.next;
    int isIfDefined = isDirective(name, "ifdef"), isIfNotDefined = isDirective(name, "ifndef");

    if (isDirective(name, "define")) { readDefinition(line); return rest; }
    if (isDirective(name, "undef")) {
        if (line->kind != TokenName) fail(name, "a name should follow");
        line->name->macro = NULL;
        return rest;
    }
    if (isDirective(name, "include")) {
        Token *tokens = include(hash, line), *end = tokens;
        if (tokens->kind == TokenEnd) return rest;
        while (end->next->kind != TokenEnd) end = end->next;
        end->next = rest;
        return tokens;
    }
    if (isDirective(name, "if") || isIfDefined || isIfNotDefined) {
        if ((isIfDefined || isIfNotDefined) && line->kind != TokenName) fail(name, "a name should follow");
        int isTaken = isIfDefined ? line->name->macro != NULL : isIfNotDefined ? line->name->macro == NULL : isTrue(name, line);
        Group *group = make(sizeof *group);
        *group = (Group){ name, isTaken, 0, groups };
        groups = group;
        return isTaken ? rest : skipGroup(rest);
    }
    if (isDirective(name, "elif") || isDirective(name, "else")) {
        int isElse = isDirective(name, "else");
        if (!groups || groups->isLast) fail(name, "there is no #if for this");
        groups->isLast = isElse;
        if (groups->hasBeenTaken || (!isElse && !isTrue(name, line))) return skipGroup(rest);
        groups->hasBeenTaken = 1;
        return rest;
    }
    if (isDirective(name, "endif")) {
        if (!groups) fail(name, "there is no #if for this");
        groups = groups->outer;
        return rest;
    }
    if (isDirective(name, "error") || isDirective(name, "warning")) {
        char text[512] = "";
        size_t length = 0;
        for (const Token *token = line; token->kind != TokenEnd && length < sizeof text; token = token->next) {
            length += (size_t)snprintf(text + length, sizeof text - length, "%s%.*s", token == line ? "" : " ", (int)token->length, token->text);
        }
        if (isDirective(name, "error")) fail(name, "%s", text);
        warn(name, "%s", text);
        return rest;
    }
    if (isDirective(name, "pragma")) {
        if (line->kind == TokenName && strcmp(line->name->text, "once") == 0) {
            OnceFile *once = make(sizeof *once);
            *once = (OnceFile){ hash->file->name, onceFiles };
            onceFiles = once;
        }
        return rest;
    }
    if (isDirective(name, "line")) return rest;
    fail(name, "#%.*s is not known", (int)name->length, name->text);
}

void defineMacro(const char *definition) {
    static const SourceFile command = { "command line", "", NULL };
    const char *equals = strchr(definition, '=');
    size_t length = strlen(definition);
    char *text = make(length + 3);
    if (equals) snprintf(text, length + 3, "%.*s %s", (int)(equals - definition), definition, equals + 1);
    else snprintf(text, length + 3, "%s 1", definition);
    readDefinition(tokensOfText(&command, text));
    commandMacros = allMacros;
}

static void defineBuiltIns(void) {
    static const char *const definitions[] = {
        "__X51__", "__X51_CC__", "__aarch64__", "__LP64__", "__STDC__", "__STDC_HOSTED__", "__STDC_VERSION__=201112L", "__CHAR_BIT__=8", "__CHAR_UNSIGNED__",
        "__ORDER_LITTLE_ENDIAN__=1234", "__ORDER_BIG_ENDIAN__=4321", "__BYTE_ORDER__=1234", "__SIZEOF_POINTER__=8", "__SIZEOF_LONG__=8", "__SIZEOF_INT__=4",
        "__SIZE_TYPE__=unsigned long", "__UINTPTR_TYPE__=unsigned long", "__INTPTR_TYPE__=long", "__PTRDIFF_TYPE__=long", "__inline__=inline", "__inline=inline",
        "__volatile__=volatile", "__const__=const", "__signed__=signed", "__restrict=restrict", "__alignof__=_Alignof", "__attribute=__attribute__"
    };
    for (size_t index = 0; index < sizeof definitions / sizeof definitions[0]; index++) defineMacro(definitions[index]);
}

Token *tokensOfFile(const char *path) {
    if (!fileName) {
        fileName = nameFor("__FILE__", 8);
        lineName = nameFor("__LINE__", 8);
        variadicName = nameFor("__VA_ARGS__", 11);
        definedName = nameFor("defined", 7);
        defineBuiltIns();
    }
    Token first = { 0 }, *last = &first, *token = openFile(path);
    if (!token) fail(NULL, "%s cannot be read", path);
    for (;;) {
        if (token->beginsLine && isMark(token, '#')) { token = obey(token); continue; }
        Token *replaced = expanded(token);
        if (replaced) { token = replaced; continue; }
        last = last->next = token;
        if (token->kind == TokenEnd) break;
        token = token->next;
    }
    if (groups) fail(groups->token, "the #endif for this is missing");
    return first.next;
}
