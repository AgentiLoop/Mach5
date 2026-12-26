// sh, the X51 shell: pipelines, redirection, && || ; &, quoting, variables, command and
// name expansion, $(( )), if, while, until, for, case, functions, and line editing with history.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "X51Screen.h"

static void *mustAllocate(size_t byteCount) {
    void *memory = calloc(1, byteCount);
    if (!memory) { fprintf(stderr, "sh: out of memory\n"); _exit(2); }
    return memory;
}
static char *copyOf(const char *text) { return strcpy(mustAllocate(strlen(text) + 1), text); }

typedef struct { char *text; size_t length, capacity; } TextBuffer;
static void appendCharacter(TextBuffer *buffer, char character) {
    if (buffer->length + 2 > buffer->capacity) {
        buffer->capacity = buffer->capacity ? buffer->capacity * 2 : 32;
        buffer->text = realloc(buffer->text, buffer->capacity);
        if (!buffer->text) { fprintf(stderr, "sh: out of memory\n"); _exit(2); }
    }
    buffer->text[buffer->length++] = character;
    buffer->text[buffer->length] = 0;
}
static void appendText(TextBuffer *buffer, const char *text) { while (*text) appendCharacter(buffer, *text++); }

typedef struct { char **items; int count, capacity; } TextList;
static void appendItem(TextList *list, char *item) {
    if (list->count + 2 > list->capacity) {
        list->capacity = list->capacity ? list->capacity * 2 : 8;
        list->items = realloc(list->items, (size_t)list->capacity * sizeof(char *));
        if (!list->items) { fprintf(stderr, "sh: out of memory\n"); _exit(2); }
    }
    list->items[list->count++] = item;
    list->items[list->count] = NULL;
}
static void freeList(TextList *list) {
    for (int index = 0; index < list->count; index++) free(list->items[index]);
    free(list->items);
    memset(list, 0, sizeof *list);
}

// MARK: - The language: words and operators

typedef enum { TokenWord, TokenOperator, TokenLineEnd, TokenEnd } TokenKind;
typedef struct { TokenKind kind; char *text; int isQuoted; } Token;

static Token *tokens;
static int tokenCount, tokenCapacity, tokenPosition;
static int needsMoreInput;      // the text stopped inside something
static const char *syntaxProblem;

static void addToken(TokenKind kind, char *text, int isQuoted) {
    if (tokenCount == tokenCapacity) {
        tokenCapacity = tokenCapacity ? tokenCapacity * 2 : 64;
        tokens = realloc(tokens, (size_t)tokenCapacity * sizeof *tokens);
        if (!tokens) { fprintf(stderr, "sh: out of memory\n"); _exit(2); }
    }
    tokens[tokenCount++] = (Token){ kind, text, isQuoted };
}

static int isWordAt(const char *start, const char *text, const char *word) {
    size_t length = strlen(word);
    return (text == start || strchr(" \t\n;(&|", text[-1])) && strncmp(text, word, length) == 0 && (!text[length] || strchr(" \t\n;)", text[length]));
}

// Past the matching close of the "$(" that ends just before `text`, or NULL. The ) after a
// case's pattern closes nothing.
static const char *endOfSubstitution(const char *text) {
    const char *start = text;
    int depth = 1, caseDepth = 0;
    for (; *text; text++) {
        if (*text == '\\' && text[1]) text++;
        else if (*text == '\'') { text = strchr(text + 1, '\''); if (!text) return NULL; }
        else if (isWordAt(start, text, "case")) caseDepth++;
        else if (isWordAt(start, text, "esac")) caseDepth--;
        else if (*text == '(') depth++;
        else if (*text == ')' && !(depth == 1 && caseDepth > 0) && --depth == 0) return text + 1;
    }
    return NULL;
}

static int splitIntoTokens(const char *text) {
    static const char *const operators[] = { "&&", "||", ";;", ">>", "2>&1", "2>>", "2>", ">&2", "<", ">", "|", "&", ";", "(", ")", NULL };
    for (int index = 0; index < tokenCount; index++) free(tokens[index].text);
    tokenCount = tokenPosition = 0;
    needsMoreInput = 0;
    while (*text) {
        if (*text == ' ' || *text == '\t' || *text == '\r') { text++; continue; }
        if (*text == '\\' && text[1] == '\n') { text += 2; continue; }
        if (*text == '\n') { addToken(TokenLineEnd, copyOf("\n"), 0); text++; continue; }
        if (*text == '#') { while (*text && *text != '\n') text++; continue; }
        int isOperator = 0;
        for (int index = 0; operators[index] && !isOperator; index++) {
            size_t length = strlen(operators[index]);
            if (strncmp(text, operators[index], length) != 0) continue;
            addToken(TokenOperator, copyOf(operators[index]), 0);
            text += length;
            isOperator = 1;
        }
        if (isOperator) continue;
        TextBuffer word = { 0 };
        int isQuoted = 0;
        appendText(&word, "");
        while (*text && !strchr(" \t\r\n;&|<>()", *text)) {
            if (*text == '\\') {
                if (!text[1]) { needsMoreInput = 1; break; }
                if (text[1] == '\n') { text += 2; continue; }
                appendCharacter(&word, *text++); appendCharacter(&word, *text++);
                isQuoted = 1;
            } else if (*text == '\'' || *text == '"') {
                char quote = *text;
                isQuoted = 1;
                do {
                    if (*text == '\\' && quote == '"' && text[1]) appendCharacter(&word, *text++);
                    else if (quote == '"' && text[0] == '$' && text[1] == '(') {
                        const char *end = endOfSubstitution(text + 2);
                        if (!end) { text += strlen(text); break; }
                        while (text < end - 1) appendCharacter(&word, *text++);
                    }
                    appendCharacter(&word, *text++);
                } while (*text && *text != quote);
                if (!*text) { needsMoreInput = 1; break; }
                appendCharacter(&word, *text++);
            } else if (text[0] == '$' && text[1] == '(') {
                const char *end = endOfSubstitution(text + 2);
                if (!end) { needsMoreInput = 1; break; }
                while (text < end) appendCharacter(&word, *text++);
            } else {
                appendCharacter(&word, *text++);
            }
        }
        addToken(TokenWord, word.text ? word.text : copyOf(""), isQuoted);
        if (needsMoreInput) return 0;
    }
    addToken(TokenEnd, copyOf(""), 0);
    return 1;
}

// MARK: - The language: commands

typedef enum { CommandSimple, CommandPipe, CommandAnd, CommandOr, CommandSequence, CommandBackground, CommandGroup, CommandSubshell,
               CommandIf, CommandWhile, CommandUntil, CommandFor, CommandCase, CommandFunction } CommandKind;
typedef struct Redirection { int descriptor; char mode; char *target; struct Redirection *next; } Redirection; // mode: < > a (append) & (as fd 1/2)
typedef struct CaseBranch { TextList patterns; struct Command *body; struct CaseBranch *next; } CaseBranch;
typedef struct Command {
    CommandKind kind;
    TextList words;                             // simple, for: the items
    char *name;                                 // for: the variable; case: the word; function
    Redirection *redirections;
    struct Command *first, *second, *third;     // condition, then, else; left, right; body
    CaseBranch *branches;
} Command;

static Command *newCommand(CommandKind kind, Command *first, Command *second) {
    Command *command = mustAllocate(sizeof *command);
    command->kind = kind; command->first = first; command->second = second;
    return command;
}

static Token *peek(void) { return &tokens[tokenPosition]; }
static int isOperator(const char *text) { return peek()->kind == TokenOperator && strcmp(peek()->text, text) == 0; }
static int isKeyword(const char *text) { return peek()->kind == TokenWord && !peek()->isQuoted && strcmp(peek()->text, text) == 0; }
static int takeOperator(const char *text) { if (!isOperator(text)) return 0; tokenPosition++; return 1; }
static int takeKeyword(const char *text) { if (!isKeyword(text)) return 0; tokenPosition++; return 1; }
static void skipLineEnds(void) { while (peek()->kind == TokenLineEnd) tokenPosition++; }
static void fail(const char *problem) {
    if (peek()->kind == TokenEnd) needsMoreInput = 1;
    if (!syntaxProblem) syntaxProblem = problem;
}
static void expectKeyword(const char *text) { skipLineEnds(); if (!takeKeyword(text)) fail(text); }

static Command *parseList(void);

static int atListEnd(void) {
    static const char *const closers[] = { "then", "else", "elif", "fi", "do", "done", "esac", "}", NULL };
    if (peek()->kind == TokenEnd || isOperator(")") || isOperator(";;")) return 1;
    for (int index = 0; closers[index]; index++) if (isKeyword(closers[index])) return 1;
    return 0;
}

static int parseRedirection(Command *command) {
    static const struct { const char *text; int descriptor; char mode; } forms[] = {
        { "<", 0, '<' }, { ">", 1, '>' }, { ">>", 1, 'a' }, { "2>", 2, '>' }, { "2>>", 2, 'a' }, { "2>&1", 2, '&' }, { ">&2", 1, '&' } };
    for (size_t index = 0; index < sizeof forms / sizeof forms[0]; index++) {
        if (!takeOperator(forms[index].text)) continue;
        Redirection *redirection = mustAllocate(sizeof *redirection), **link = &command->redirections;
        redirection->descriptor = forms[index].descriptor;
        redirection->mode = forms[index].mode;
        if (redirection->mode != '&') {
            if (peek()->kind != TokenWord) { fail("a file name is missing"); redirection->target = copyOf(""); }
            else redirection->target = copyOf(tokens[tokenPosition++].text);
        }
        while (*link) link = &(*link)->next;
        *link = redirection;
        return 1;
    }
    return 0;
}

static Command *parseIf(void) {
    Command *command = newCommand(CommandIf, parseList(), NULL);
    expectKeyword("then");
    command->second = parseList();
    skipLineEnds();
    if (takeKeyword("elif")) { command->third = parseIf(); return command; }
    if (takeKeyword("else")) command->third = parseList();
    expectKeyword("fi");
    return command;
}

static Command *parseCase(void) {
    Command *command = newCommand(CommandCase, NULL, NULL);
    if (peek()->kind != TokenWord) { fail("case needs a word"); return command; }
    command->name = copyOf(tokens[tokenPosition++].text);
    expectKeyword("in");
    CaseBranch **link = &command->branches;
    for (;;) {
        skipLineEnds();
        if (takeKeyword("esac")) return command;
        CaseBranch *branch = mustAllocate(sizeof *branch);
        takeOperator("(");
        do {
            if (peek()->kind != TokenWord) { fail("a pattern is missing"); return command; }
            appendItem(&branch->patterns, copyOf(tokens[tokenPosition++].text));
        } while (takeOperator("|"));
        if (!takeOperator(")")) { fail("a case pattern ends with )"); return command; }
        branch->body = parseList();
        *link = branch; link = &branch->next;
        skipLineEnds();
        if (!takeOperator(";;") && !isKeyword("esac")) { fail(";; is missing"); return command; }
    }
}

static Command *parseCommand(void) {
    Command *command;
    if (takeOperator("(")) {
        command = newCommand(CommandSubshell, parseList(), NULL);
        if (!takeOperator(")")) fail(") is missing");
    } else if (takeKeyword("{")) {
        command = newCommand(CommandGroup, parseList(), NULL);
        expectKeyword("}");
    } else if (takeKeyword("if")) {
        command = parseIf();
    } else if (isKeyword("while") || isKeyword("until")) {
        CommandKind kind = isKeyword("while") ? CommandWhile : CommandUntil;
        tokenPosition++;
        command = newCommand(kind, parseList(), NULL);
        expectKeyword("do");
        command->second = parseList();
        expectKeyword("done");
    } else if (takeKeyword("for")) {
        command = newCommand(CommandFor, NULL, NULL);
        if (peek()->kind != TokenWord) { fail("for needs a name"); return command; }
        command->name = copyOf(tokens[tokenPosition++].text);
        skipLineEnds();
        if (takeKeyword("in")) while (peek()->kind == TokenWord) appendItem(&command->words, copyOf(tokens[tokenPosition++].text));
        else appendItem(&command->words, copyOf("\"$@\""));
        takeOperator(";");
        expectKeyword("do");
        command->first = parseList();
        expectKeyword("done");
    } else if (takeKeyword("case")) {
        command = parseCase();
    } else {
        command = newCommand(CommandSimple, NULL, NULL);
        for (;;) {
            if (parseRedirection(command)) continue;
            if (peek()->kind != TokenWord) break;
            appendItem(&command->words, copyOf(tokens[tokenPosition++].text));
            if (command->words.count == 1 && isOperator("(") && tokens[tokenPosition + 1].kind == TokenOperator && strcmp(tokens[tokenPosition + 1].text, ")") == 0) {
                tokenPosition += 2;
                skipLineEnds();
                command->kind = CommandFunction;
                command->name = copyOf(command->words.items[0]);
                command->first = parseCommand();
                return command;
            }
        }
        if (command->words.count == 0 && !command->redirections) fail("a command is missing");
        return command;
    }
    while (parseRedirection(command)) {}
    return command;
}

static Command *parsePipeline(void) {
    Command *left = parseCommand();
    while (!syntaxProblem && takeOperator("|")) { skipLineEnds(); left = newCommand(CommandPipe, left, parseCommand()); }
    return left;
}

static Command *parseConditional(void) {
    Command *left = parsePipeline();
    while (!syntaxProblem && (isOperator("&&") || isOperator("||"))) {
        CommandKind kind = isOperator("&&") ? CommandAnd : CommandOr;
        tokenPosition++;
        skipLineEnds();
        left = newCommand(kind, left, parsePipeline());
    }
    return left;
}

static Command *parseList(void) {
    Command *list = NULL;
    skipLineEnds();
    if (atListEnd() && !syntaxProblem) fail("a command is missing");
    while (!atListEnd() && !syntaxProblem) {
        Command *command = parseConditional();
        if (takeOperator("&")) command = newCommand(CommandBackground, command, NULL);
        else if (!takeOperator(";") && peek()->kind != TokenLineEnd && !atListEnd()) fail("something is out of place");
        list = list ? newCommand(CommandSequence, list, command) : command;
        skipLineEnds();
    }
    return list;
}

// MARK: - Variables

static int lastStatus;
static TextList positional;         // $0, $1 ...
static int isInteractive;
static volatile int wasInterrupted;

typedef struct Variable { char *name, *value; struct Variable *next; } Variable;
static Variable *variables;         // those not exported; exported ones are in the environment
typedef struct Function { char *name; Command *body; struct Function *next; } Function;
static Function *functions;

static Variable *findVariable(const char *name) {
    for (Variable *variable = variables; variable; variable = variable->next) if (strcmp(variable->name, name) == 0) return variable;
    return NULL;
}
static const char *variableValue(const char *name) {
    Variable *variable = findVariable(name);
    return variable ? variable->value : getenv(name);
}
static void setVariable(const char *name, const char *value) {
    if (getenv(name)) { setenv(name, value, 1); return; }
    Variable *variable = findVariable(name);
    if (!variable) {
        variable = mustAllocate(sizeof *variable);
        variable->name = copyOf(name);
        variable->next = variables;
        variables = variable;
    } else {
        free(variable->value);
    }
    variable->value = copyOf(value);
}
static void removeVariable(const char *name) {
    unsetenv(name);
    for (Variable **link = &variables; *link; link = &(*link)->next) {
        if (strcmp((*link)->name, name) != 0) continue;
        Variable *removed = *link;
        *link = removed->next;
        free(removed->name); free(removed->value); free(removed);
        return;
    }
}
static void exportVariable(const char *name) {
    const char *value = variableValue(name);
    char *copy = copyOf(value ? value : "");
    removeVariable(name);
    setenv(name, copy, 1);
    free(copy);
}
static size_t nameLength(const char *text) {
    size_t length = 0;
    if (!isalpha(text[0]) && text[0] != '_') return 0;
    while (isalnum(text[length]) || text[length] == '_') length++;
    return length;
}

// MARK: - Expansion. While a word is worked on, a character that was quoted has QUOTED before it.

#define QUOTED '\1'

static int patternMatches(const char *pattern, const char *text) {
    for (;; pattern++, text++) {
        switch (*pattern) {
        case 0: return *text == 0;
        case '*':
            while (*pattern == '*') pattern++;
            for (;; text++) { if (patternMatches(pattern, text)) return 1; if (!*text) return 0; }
        case '?': if (!*text) return 0; break;
        case '[': {
            const char *position = pattern + 1;
            int isNegated = *position == '!' || *position == '^', matches = 0;
            if (isNegated) position++;
            for (int isFirst = 1; *position && (*position != ']' || isFirst); isFirst = 0) {
                char low = *position++, high = low;
                if (*position == '-' && position[1] && position[1] != ']') { high = position[1]; position += 2; }
                if (*text >= low && *text <= high) matches = 1;
            }
            if (!*position) { if (*text != '[') return 0; break; } // no close: an ordinary [
            if (!*text || matches == isNegated) return 0;
            pattern = position;
            break;
        }
        case QUOTED: pattern++; /* fall through */
        default: if (*pattern != *text) return 0;
        }
    }
}

static int hasPattern(const char *word) {
    for (; *word; word++) { if (*word == QUOTED) word++; else if (*word == '*' || *word == '?' || *word == '[') return 1; }
    return 0;
}
static char *withoutQuotes(const char *word) {
    TextBuffer result = { 0 };
    appendText(&result, "");
    for (; *word; word++) { if (*word == QUOTED) word++; appendCharacter(&result, *word); }
    return result.text ? result.text : copyOf("");
}

static int compareText(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

// Adds the names that match `pattern`, whose part before `rest` has been matched as `base`.
static void matchNames(const char *base, const char *rest, TextList *results) {
    while (*rest == '/') rest++;
    size_t length = strcspn(rest, "/");
    char *part = strndup(rest, length);
    const char *next = rest + length;
    TextBuffer path = { 0 };
    if (!hasPattern(part)) {
        char *plain = withoutQuotes(part);
        appendText(&path, base); appendText(&path, plain);
        free(plain);
        struct X51FileInformation information;
        if (x51FileInformation(path.text, &information, 0) == 0) {
            if (*next) { appendCharacter(&path, '/'); matchNames(path.text, next, results); }
            else appendItem(results, copyOf(path.text));
        }
    } else {
        DIR *directory = opendir(*base ? base : ".");
        struct dirent *entry;
        while (directory && (entry = readdir(directory))) {
            if ((entry->d_name[0] == '.' && part[0] != '.') || !patternMatches(part, entry->d_name)) continue;
            path.length = 0;
            appendText(&path, base); appendText(&path, entry->d_name);
            if (*next) { appendCharacter(&path, '/'); matchNames(path.text, next, results); }
            else appendItem(results, copyOf(path.text));
        }
        if (directory) closedir(directory);
    }
    free(path.text);
    free(part);
}

static int runCommand(Command *command);
static int runText(const char *text);

static char *outputOfCommand(const char *text) {
    int descriptors[2];
    TextBuffer output = { 0 };
    appendText(&output, "");
    if (pipe(descriptors) < 0) return copyOf("");
    fflush(NULL);
    int process = fork();
    if (process == 0) {
        isInteractive = 0;
        dup2(descriptors[1], 1);
        close(descriptors[0]); close(descriptors[1]);
        exit(runText(text));
    }
    close(descriptors[1]);
    char bytes[512];
    int count;
    while ((count = read(descriptors[0], bytes, sizeof bytes)) > 0) for (int index = 0; index < count; index++) if (bytes[index]) appendCharacter(&output, bytes[index]);
    close(descriptors[0]);
    int status = 0;
    waitpid(process, &status, 0);
    lastStatus = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    while (output.length && output.text[output.length - 1] == '\n') output.text[--output.length] = 0;
    return output.text ? output.text : copyOf("");
}

// MARK: - Arithmetic, for $(( ))

static const char *numberText;
static int arithmeticFailed;

static int takeNumberSign(const char *sign) {
    while (isspace(*numberText)) numberText++;
    if (strncmp(numberText, sign, strlen(sign)) != 0) return 0;
    numberText += strlen(sign);
    return 1;
}

static long evaluate(int level);

static long evaluateOne(void) {
    if (takeNumberSign("(")) { long value = evaluate(0); if (!takeNumberSign(")")) arithmeticFailed = 1; return value; }
    if (takeNumberSign("-")) return -evaluateOne();
    if (takeNumberSign("!")) return !evaluateOne();
    size_t length = nameLength(numberText);
    if (length) {
        char *name = strndup(numberText, length);
        const char *value = variableValue(name);
        free(name);
        numberText += length;
        return value ? strtol(value, NULL, 0) : 0;
    }
    char *end;
    long value = strtol(numberText, &end, 0);
    if (end == numberText) arithmeticFailed = 1;
    numberText = end;
    return value;
}

// Operators from the loosest binding to the tightest; longer signs before their beginnings.
static long evaluate(int level) {
    static const char *const signs[][5] = { { "||" }, { "&&" }, { "==", "!=" }, { "<=", ">=", "<", ">" }, { "+", "-" }, { "*", "/", "%" } };
    if (level == 6) return evaluateOne();
    long left = evaluate(level + 1);
    for (;;) {
        int which = 0;
        while (which < 5 && signs[level][which] && !takeNumberSign(signs[level][which])) which++;
        if (which == 5 || !signs[level][which]) return left;
        long right = evaluate(level + 1);
        if (level == 5 && which > 0 && right == 0) { arithmeticFailed = 1; return 0; }
        switch (level) {
        case 0: left = left || right; break;
        case 1: left = left && right; break;
        case 2: left = which == 0 ? left == right : left != right; break;
        case 3: left = which == 0 ? left <= right : which == 1 ? left >= right : which == 2 ? left < right : left > right; break;
        case 4: left = which == 0 ? left + right : left - right; break;
        default: left = which == 0 ? left * right : which == 1 ? left / right : left % right;
        }
    }
}

static char *expandToOne(const char *word, int isPattern);

static void evaluateText(const char *text, char *result, size_t capacity) {
    char *expanded = expandToOne(text, 0);
    numberText = expanded;
    arithmeticFailed = 0;
    long value = evaluate(0);
    while (isspace(*numberText)) numberText++;
    if (*numberText || arithmeticFailed) { fprintf(stderr, "sh: %s: not arithmetic\n", text); value = 0; }
    snprintf(result, capacity, "%d", (int)value);
    free(expanded);
}

typedef struct { TextList *results; TextBuffer word; int hasWord; } Expansion;

static void finishWord(Expansion *expansion) {
    if (expansion->hasWord) {
        appendCharacter(&expansion->word, 0);
        TextList matches = { 0 };
        if (hasPattern(expansion->word.text)) matchNames(expansion->word.text[0] == '/' ? "/" : "", expansion->word.text, &matches);
        if (matches.count) {
            qsort(matches.items, (size_t)matches.count, sizeof(char *), compareText);
            for (int index = 0; index < matches.count; index++) appendItem(expansion->results, matches.items[index]);
            free(matches.items);
        } else {
            appendItem(expansion->results, withoutQuotes(expansion->word.text));
        }
    }
    expansion->word.length = 0;
    expansion->hasWord = 0;
}

static void addExpanded(Expansion *expansion, const char *value, int isQuoted, int splits) {
    if (isQuoted) expansion->hasWord = 1;
    for (; *value; value++) {
        if (!isQuoted && splits && isspace(*value)) { finishWord(expansion); continue; }
        if (isQuoted) appendCharacter(&expansion->word, QUOTED);
        appendCharacter(&expansion->word, *value);
        expansion->hasWord = 1;
    }
}

// Expands what follows a '$'; returns the position after it.
static const char *expandDollar(const char *text, Expansion *expansion, int isQuoted, int splits) {
    char number[16];
    if (*text == '(') {
        const char *end = endOfSubstitution(text + 1);
        char *command = strndup(text + 1, (size_t)(end - 1 - (text + 1)));
        size_t commandLength = strlen(command);
        if (command[0] == '(' && command[commandLength - 1] == ')') {
            command[commandLength - 1] = 0;
            evaluateText(command + 1, number, sizeof number);
            addExpanded(expansion, number, isQuoted, splits);
            free(command);
            return end;
        }
        char *output = outputOfCommand(command);
        addExpanded(expansion, output, isQuoted, splits);
        free(command); free(output);
        return end;
    }
    if (*text == '?' || *text == '$' || *text == '#') {
        snprintf(number, sizeof number, "%d", *text == '?' ? lastStatus : *text == '$' ? getpid() : positional.count - 1);
        addExpanded(expansion, number, isQuoted, splits);
        return text + 1;
    }
    if (*text == '@' || *text == '*') {
        for (int index = 1; index < positional.count; index++) {
            if (index > 1) { if (isQuoted && *text == '*') addExpanded(expansion, " ", 1, 0); else finishWord(expansion); }
            addExpanded(expansion, positional.items[index], isQuoted, splits);
        }
        return text + 1;
    }
    if (isdigit(*text)) {
        if (*text - '0' < positional.count) addExpanded(expansion, positional.items[*text - '0'], isQuoted, splits);
        return text + 1;
    }
    int isBraced = *text == '{';
    if (isBraced) text++;
    size_t length = nameLength(text);
    if (!length) { addExpanded(expansion, isBraced ? "${" : "$", isQuoted, 0); return text; }
    char *name = strndup(text, length);
    const char *value = variableValue(name);
    text += length;
    if (isBraced) {
        const char *end = strchr(text, '}');
        if (!end) end = text + strlen(text);
        if (text[0] == ':' && text[1] == '-' && (!value || !*value)) { // ${name:-value}
            char *fallback = strndup(text + 2, (size_t)(end - text - 2));
            addExpanded(expansion, fallback, isQuoted, splits);
            free(fallback);
            value = NULL;
        }
        text = *end ? end + 1 : end;
    }
    if (value) addExpanded(expansion, value, isQuoted, splits);
    free(name);
    return text;
}

static void expandWord(const char *word, TextList *results, int splits) {
    Expansion expansion = { results, { 0 }, 0 };
    char quote = 0;
    if (word[0] == '~' && (!word[1] || word[1] == '/')) {
        const char *home = variableValue("HOME");
        if (home) { addExpanded(&expansion, home, 1, 0); word++; }
    }
    while (*word) {
        if (*word == '\'' && quote != '"') { quote = quote ? 0 : '\''; expansion.hasWord = 1; word++; continue; }
        if (*word == '"' && quote != '\'') { quote = quote ? 0 : '"'; expansion.hasWord = 1; word++; continue; }
        if (*word == '\\' && quote != '\'' && word[1] && (!quote || strchr("\"\\$`", word[1]))) {
            char character[2] = { word[1], 0 };
            addExpanded(&expansion, character, 1, 0);
            word += 2;
            continue;
        }
        if (*word == '$' && quote != '\'' && word[1]) {
            // "$@" with nothing in it is no word at all.
            if (quote && word[1] == '@' && positional.count < 2 && !expansion.word.length) expansion.hasWord = 0;
            word = expandDollar(word + 1, &expansion, quote != 0, splits);
            if (quote && positional.count < 2 && word[-1] == '@' && *word == '"' && !expansion.word.length) { word++; quote = 0; }
            continue;
        }
        char character[2] = { *word++, 0 };
        addExpanded(&expansion, character, quote != 0, 0);
    }
    if (splits) finishWord(&expansion);
    else { // one word, whatever is in it: assignments, redirections, case
        appendCharacter(&expansion.word, 0);
        appendItem(results, copyOf(expansion.word.text));
    }
    free(expansion.word.text);
}

// One word, its quoting marks kept if it is to be used as a pattern.
static char *expandToOne(const char *word, int isPattern) {
    TextList results = { 0 };
    expandWord(word, &results, 0);
    char *result = isPattern ? copyOf(results.items[0]) : withoutQuotes(results.items[0]);
    freeList(&results);
    return result;
}

// MARK: - Built-in commands

static int loopBreaks, loopContinues, isReturning;

static int changeDirectory(int count, char **arguments) {
    const char *target = count > 1 ? arguments[1] : variableValue("HOME");
    if (target && strcmp(target, "-") == 0) target = variableValue("OLDPWD");
    char previous[X51_LONGEST_PATH];
    if (!getcwd(previous, sizeof previous)) previous[0] = 0;
    if (!target || chdir(target) < 0) { fprintf(stderr, "cd: %s: %s\n", target ? target : "no home", target ? strerror(errno) : "HOME is not set"); return 1; }
    setVariable("OLDPWD", previous);
    return 0;
}

static int testOne(const char *operation, const char *operand) {
    struct X51FileInformation information;
    if (strcmp(operation, "-n") == 0) return *operand != 0;
    if (strcmp(operation, "-z") == 0) return *operand == 0;
    if (strcmp(operation, "-t") == 0) return isatty(atoi(operand));
    if (operation[0] != '-' || !operation[1] || operation[2]) return -1;
    int isFound = x51FileInformation(operand, &information, operation[1] != 'L') == 0;
    switch (operation[1]) {
    case 'e': return isFound;
    case 'f': return isFound && information.kind == X51KindFile;
    case 'd': return isFound && information.kind == X51KindDirectory;
    case 'L': return isFound && information.kind == X51KindSymbolicLink;
    case 's': return isFound && information.size > 0;
    case 'x': return isFound && information.permissions & 0111;
    case 'r': { int descriptor = open(operand, O_RDONLY); if (descriptor >= 0) close(descriptor); return descriptor >= 0; }
    case 'w': return isFound && (getuid() == 0 || (information.owner == (uint32_t)getuid() && information.permissions & 0200) || information.permissions & 0002);
    default: return -1;
    }
}
static int testTwo(const char *left, const char *operation, const char *right) {
    if (strcmp(operation, "=") == 0 || strcmp(operation, "==") == 0) return strcmp(left, right) == 0;
    if (strcmp(operation, "!=") == 0) return strcmp(left, right) != 0;
    long leftNumber = strtol(left, NULL, 10), rightNumber = strtol(right, NULL, 10);
    if (strcmp(operation, "-eq") == 0) return leftNumber == rightNumber;
    if (strcmp(operation, "-ne") == 0) return leftNumber != rightNumber;
    if (strcmp(operation, "-lt") == 0) return leftNumber < rightNumber;
    if (strcmp(operation, "-le") == 0) return leftNumber <= rightNumber;
    if (strcmp(operation, "-gt") == 0) return leftNumber > rightNumber;
    if (strcmp(operation, "-ge") == 0) return leftNumber >= rightNumber;
    return -1;
}
static int testExpression(int count, char **words) {
    for (int index = count - 1; index > 0; index--) if (strcmp(words[index], "-o") == 0) return testExpression(index, words) == 1 || testExpression(count - index - 1, words + index + 1) == 1;
    for (int index = count - 1; index > 0; index--) if (strcmp(words[index], "-a") == 0) return testExpression(index, words) == 1 && testExpression(count - index - 1, words + index + 1) == 1;
    if (count == 0) return 0;
    if (strcmp(words[0], "!") == 0 && count > 1) { int result = testExpression(count - 1, words + 1); return result < 0 ? result : !result; }
    if (count == 1) return words[0][0] != 0;
    if (count == 2) return testOne(words[0], words[1]);
    return count == 3 ? testTwo(words[0], words[1], words[2]) : -1;
}
static int testCommand(int count, char **arguments) {
    if (strcmp(arguments[0], "[") == 0) {
        if (strcmp(arguments[count - 1], "]") != 0) { fprintf(stderr, "[: ] is missing\n"); return 2; }
        count--;
    }
    int result = testExpression(count - 1, arguments + 1);
    if (result < 0) { fprintf(stderr, "%s: not a test\n", arguments[0]); return 2; }
    return !result;
}

static int readCommand(int count, char **arguments) {
    TextBuffer line = { 0 };
    appendText(&line, "");
    char character;
    int result, hasInput = 0;
    while ((result = read(0, &character, 1)) == 1) { hasInput = 1; if (character == '\n') break; appendCharacter(&line, character); }
    char *position = line.text ? line.text : "";
    for (int index = 1; index < count; index++) {
        while (isspace(*position)) position++;
        size_t length = index == count - 1 ? strlen(position) : strcspn(position, " \t");
        while (index == count - 1 && length && isspace(position[length - 1])) length--;
        char *value = strndup(position, length);
        setVariable(arguments[index], value);
        free(value);
        position += length;
    }
    free(line.text);
    return !hasInput;
}

static int listBuiltins(void);

static int typeCommand(int count, char **arguments);

static int sourceFile(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) { fprintf(stderr, "sh: %s: %s\n", path, strerror(errno)); return 127; }
    TextBuffer text = { 0 };
    int character;
    appendText(&text, "");
    while ((character = fgetc(file)) != EOF) appendCharacter(&text, (char)character);
    int hasFailed = ferror(file), failure = errno;
    fclose(file);
    if (hasFailed) { fprintf(stderr, "sh: %s: %s\n", path, strerror(failure)); return 126; }
    int status = text.text ? runText(text.text) : 0;
    free(text.text);
    return status;
}

static const char *const builtinNames[] = { "cd", "exit", "export", "unset", "set", "test", "[", "read", ":", "true", "false", "shift", ".", "source", "exec",
                                            "echo", "pwd", "wait", "break", "continue", "return", "type", "help", "umask", NULL };

// Runs a built-in command; -1 if `arguments[0]` is not one.
static int runBuiltin(int count, char **arguments) {
    const char *name = arguments[0];
    if (strcmp(name, ":") == 0 || strcmp(name, "true") == 0) return 0;
    if (strcmp(name, "false") == 0) return 1;
    if (strcmp(name, "cd") == 0) return changeDirectory(count, arguments);
    if (strcmp(name, "exit") == 0) exit(count > 1 ? atoi(arguments[1]) : lastStatus);
    if (strcmp(name, "test") == 0 || strcmp(name, "[") == 0) return testCommand(count, arguments);
    if (strcmp(name, "read") == 0) return readCommand(count, arguments);
    if (strcmp(name, "echo") == 0) {
        int first = count > 1 && strcmp(arguments[1], "-n") == 0 ? 2 : 1;
        for (int index = first; index < count; index++) printf(index > first ? " %s" : "%s", arguments[index]);
        if (first == 1) putchar('\n');
        return 0;
    }
    if (strcmp(name, "pwd") == 0) {
        char path[X51_LONGEST_PATH];
        if (!getcwd(path, sizeof path)) { perror("pwd"); return 1; }
        puts(path);
        return 0;
    }
    if (strcmp(name, "export") == 0) {
        for (int index = 1; index < count; index++) {
            char *equals = strchr(arguments[index], '=');
            if (equals) { *equals = 0; setVariable(arguments[index], equals + 1); }
            exportVariable(arguments[index]);
        }
        if (count == 1) for (char **variable = environ; variable && *variable; variable++) puts(*variable);
        return 0;
    }
    if (strcmp(name, "unset") == 0) { for (int index = 1; index < count; index++) removeVariable(arguments[index]); return 0; }
    if (strcmp(name, "set") == 0) {
        if (count == 1) { for (Variable *variable = variables; variable; variable = variable->next) printf("%s=%s\n", variable->name, variable->value); return 0; }
        int first = strcmp(arguments[1], "--") == 0 ? 2 : 1;
        TextList replaced = { 0 };
        appendItem(&replaced, copyOf(positional.items[0]));
        for (int index = first; index < count; index++) appendItem(&replaced, copyOf(arguments[index]));
        freeList(&positional);
        positional = replaced;
        return 0;
    }
    if (strcmp(name, "shift") == 0) {
        int shifted = count > 1 ? atoi(arguments[1]) : 1;
        if (shifted < 0 || shifted >= positional.count) return 1;
        for (int index = 1; index <= shifted; index++) free(positional.items[index]);
        memmove(positional.items + 1, positional.items + 1 + shifted, (size_t)(positional.count - shifted) * sizeof(char *));
        positional.count -= shifted;
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "source") == 0) return count > 1 ? sourceFile(arguments[1]) : 2;
    if (strcmp(name, "exec") == 0) {
        if (count == 1) return 0;
        fflush(NULL);
        execvp(arguments[1], arguments + 1);
        fprintf(stderr, "exec: %s: %s\n", arguments[1], strerror(errno));
        exit(126);
    }
    if (strcmp(name, "wait") == 0) { while (wait(NULL) > 0 && !wasInterrupted) {} return 0; }
    if (strcmp(name, "break") == 0) { loopBreaks = count > 1 ? atoi(arguments[1]) : 1; return 0; }
    if (strcmp(name, "continue") == 0) { loopContinues = 1; return 0; }
    if (strcmp(name, "return") == 0) { isReturning = 1; return count > 1 ? atoi(arguments[1]) : lastStatus; }
    if (strcmp(name, "type") == 0) return typeCommand(count, arguments);
    if (strcmp(name, "help") == 0) return listBuiltins();
    if (strcmp(name, "umask") == 0) { puts("0022"); return 0; }
    return -1;
}

static int isBuiltin(const char *name) { for (int index = 0; builtinNames[index]; index++) if (strcmp(builtinNames[index], name) == 0) return 1; return 0; }
static Function *findFunction(const char *name) {
    for (Function *function = functions; function; function = function->next) if (strcmp(function->name, name) == 0) return function;
    return NULL;
}

// Where along PATH a program is; 0 if nowhere.
static int findProgram(const char *name, char *path, size_t capacity) {
    const char *directories = variableValue("PATH");
    struct X51FileInformation information;
    for (; directories && *directories; directories += strcspn(directories, ":"), directories += *directories == ':') {
        snprintf(path, capacity, "%.*s/%s", (int)strcspn(directories, ":"), directories, name);
        if (x51FileInformation(path, &information, 1) == 0 && information.kind == X51KindFile && information.permissions & 0111) return 1;
    }
    return 0;
}

static int typeCommand(int count, char **arguments) {
    int status = 0;
    char path[X51_LONGEST_PATH];
    for (int index = 1; index < count; index++) {
        if (findFunction(arguments[index])) printf("%s is a function\n", arguments[index]);
        else if (isBuiltin(arguments[index])) printf("%s is built into the shell\n", arguments[index]);
        else if (findProgram(arguments[index], path, sizeof path)) printf("%s is %s\n", arguments[index], path);
        else { printf("%s is not found\n", arguments[index]); status = 1; }
    }
    return status;
}

static int listBuiltins(void) {
    printf("Built into the shell:");
    for (int index = 0; builtinNames[index]; index++) printf(" %s", builtinNames[index]);
    printf("\nPrograms, along PATH:");
    fflush(stdout);
    return runText("for directory in /System/Programs; do ls $directory; done");
}

// MARK: - Running

static int applyRedirections(const Redirection *redirection) {
    for (; redirection; redirection = redirection->next) {
        if (redirection->mode == '&') { dup2(redirection->descriptor == 2 ? 1 : 2, redirection->descriptor); continue; }
        char *path = expandToOne(redirection->target, 0);
        int flags = redirection->mode == '<' ? O_RDONLY : O_WRONLY | O_CREAT | (redirection->mode == 'a' ? O_APPEND : O_TRUNC);
        int descriptor = open(path, flags, 0666);
        if (descriptor < 0) { fprintf(stderr, "sh: %s: %s\n", path, strerror(errno)); free(path); return -1; }
        free(path);
        if (descriptor != redirection->descriptor) { dup2(descriptor, redirection->descriptor); close(descriptor); }
    }
    return 0;
}

// Redirects the shell itself for a while; `saved` remembers what was there.
static int redirectShell(const Redirection *redirections, int saved[3]) {
    fflush(NULL);
    for (int descriptor = 0; descriptor < 3; descriptor++) saved[descriptor] = redirections ? dup(descriptor) : -1;
    return applyRedirections(redirections);
}
static void restoreShell(int saved[3]) {
    fflush(NULL);
    for (int descriptor = 0; descriptor < 3; descriptor++) if (saved[descriptor] >= 0) { dup2(saved[descriptor], descriptor); close(saved[descriptor]); }
}

static void giveTerminalTo(int processGroup) {
    struct X51TerminalSettings settings;
    if (!isInteractive || x51GetTerminalSettings(0, &settings) < 0) return;
    settings.foregroundGroup = processGroup;
    x51SetTerminalSettings(0, &settings);
}

// Only the flags: the window may have another size by now.
static void setTerminalFlags(uint32_t flags) {
    struct X51TerminalSettings settings;
    if (x51GetTerminalSettings(0, &settings) < 0) return;
    settings.flags = flags;
    x51SetTerminalSettings(0, &settings);
}

static void becomeChild(int processGroup, int takesTerminal) {
    if (isInteractive) {
        setpgid(0, processGroup);
        if (takesTerminal) giveTerminalTo(getpgrp());
    }
    isInteractive = 0;
    signal(SIGINT, SIG_DFL); signal(SIGQUIT, SIG_DFL);
}

static int statusOfChild(int process) {
    int status = 0;
    while (waitpid(process, &status, 0) < 0) if (errno != EINTR) return 127;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    int number = WTERMSIG(status);
    if (number != SIGINT && number != SIGPIPE) fprintf(stderr, "%s\n", strsignal(number));
    if (number == SIGINT) { wasInterrupted = 1; }
    else if (isInteractive && number != SIGPIPE && getenv("TERM")) {    // it may have had the whole screen
        fputs(X51_SCREEN_RESET, stderr);
        setTerminalFlags(X51_TERMINAL_LINES | X51_TERMINAL_ECHO | X51_TERMINAL_SIGNALS);
    }
    return 128 + number;
}

static int isAssignment(const char *word) { size_t length = nameLength(word); return length && word[length] == '='; }

static void assign(const char *word, int exports) {
    size_t length = nameLength(word);
    char *name = strndup(word, length), *value = expandToOne(word + length + 1, 0);
    setVariable(name, value);
    if (exports) exportVariable(name);
    free(name); free(value);
}

static int callFunction(Function *function, TextList *arguments) {
    TextList saved = positional;
    memset(&positional, 0, sizeof positional);
    appendItem(&positional, copyOf(saved.items[0]));
    for (int index = 1; index < arguments->count; index++) appendItem(&positional, copyOf(arguments->items[index]));
    int status = runCommand(function->body);
    isReturning = 0;
    freeList(&positional);
    positional = saved;
    return status;
}

static void runProgram(TextList *arguments) {
    execvp(arguments->items[0], arguments->items);
    int failure = errno;
    fprintf(stderr, "sh: %s: %s\n", arguments->items[0], failure == ENOENT && !strchr(arguments->items[0], '/') ? "command not found" : strerror(failure));
    _exit(failure == ENOENT ? 127 : 126);
}

// `isLast`: nothing follows, so a program may take this process's place.
static int runSimple(Command *command, int isLast) {
    int firstWord = 0, status;
    TextList arguments = { 0 };
    while (firstWord < command->words.count && isAssignment(command->words.items[firstWord])) firstWord++;
    int priorStatus = lastStatus;
    lastStatus = 0;
    if (firstWord < command->words.count) lastStatus = priorStatus;
    for (int index = firstWord; index < command->words.count; index++) expandWord(command->words.items[index], &arguments, 1);
    if (arguments.count == 0) {
        int saved[3];
        for (int index = 0; index < firstWord; index++) assign(command->words.items[index], 0);
        status = redirectShell(command->redirections, saved) < 0 ? 1 : lastStatus;
        restoreShell(saved);
        freeList(&arguments);
        return status;
    }
    Function *function = findFunction(arguments.items[0]);
    if (function || isBuiltin(arguments.items[0])) {
        int saved[3];
        for (int index = 0; index < firstWord; index++) assign(command->words.items[index], 0);
        status = redirectShell(command->redirections, saved) < 0 ? 1 : function ? callFunction(function, &arguments) : runBuiltin(arguments.count, arguments.items);
        restoreShell(saved);
        freeList(&arguments);
        return status;
    }
    fflush(NULL);
    int process = isLast ? 0 : fork();
    if (process == 0) {
        if (!isLast) becomeChild(0, 1);
        for (int index = 0; index < firstWord; index++) assign(command->words.items[index], 1);
        if (applyRedirections(command->redirections) < 0) _exit(1);
        runProgram(&arguments);
    }
    freeList(&arguments);
    if (process < 0) { fprintf(stderr, "sh: %s\n", strerror(errno)); return 126; }
    if (isInteractive) setpgid(process, process);
    status = statusOfChild(process);
    giveTerminalTo(getpgrp());
    return status;
}

static int runInChild(Command *command) {
    if (command->kind == CommandSimple) return runSimple(command, 1);
    return runCommand(command);
}

static int runPipeline(Command *command) {
    Command *stages[64];
    int stageCount = 0, processes[64], input = -1, processGroup = 0, status = 0;
    Command *stage = command;
    for (; stage->kind == CommandPipe && stageCount < 63; stage = stage->first) stages[stageCount++] = stage->second;
    stages[stageCount++] = stage;       // the last collected is the first to run
    fflush(NULL);
    for (int index = 0; index < stageCount; index++) {
        int descriptors[2] = { -1, -1 }, isLast = index == stageCount - 1;
        if (!isLast && pipe(descriptors) < 0) { fprintf(stderr, "sh: %s\n", strerror(errno)); return 126; }
        int process = fork();
        if (process == 0) {
            becomeChild(processGroup, 1);
            if (input >= 0) { dup2(input, 0); close(input); }
            if (!isLast) { dup2(descriptors[1], 1); close(descriptors[0]); close(descriptors[1]); }
            exit(runInChild(stages[stageCount - 1 - index]));
        }
        if (isInteractive) { if (!processGroup) processGroup = process; setpgid(process, processGroup); }
        processes[index] = process;
        if (input >= 0) close(input);
        if (!isLast) close(descriptors[1]);
        input = descriptors[0];
    }
    for (int index = 0; index < stageCount; index++) status = statusOfChild(processes[index]);
    giveTerminalTo(getpgrp());
    return status;
}

static int runLoop(Command *command) {
    int status = 0;
    while (!wasInterrupted && !isReturning) {
        lastStatus = runCommand(command->first);
        if ((lastStatus == 0) != (command->kind == CommandWhile)) break;
        status = lastStatus = runCommand(command->second);
        loopContinues = 0;
        if (loopBreaks) { loopBreaks--; break; }
    }
    return status;
}

static int runFor(Command *command) {
    int status = 0;
    TextList items = { 0 };
    for (int index = 0; index < command->words.count; index++) expandWord(command->words.items[index], &items, 1);
    for (int index = 0; index < items.count && !wasInterrupted && !isReturning; index++) {
        setVariable(command->name, items.items[index]);
        status = lastStatus = runCommand(command->first);
        loopContinues = 0;
        if (loopBreaks) { loopBreaks--; break; }
    }
    freeList(&items);
    return status;
}

static int runCase(Command *command) {
    char *word = expandToOne(command->name, 0);
    int status = 0;
    for (CaseBranch *branch = command->branches; branch; branch = branch->next) {
        for (int index = 0; index < branch->patterns.count; index++) {
            char *pattern = expandToOne(branch->patterns.items[index], 1);
            int matches = patternMatches(pattern, word);
            free(pattern);
            if (!matches) continue;
            status = branch->body ? runCommand(branch->body) : 0;
            free(word);
            return status;
        }
    }
    free(word);
    return status;
}

static int runCompound(Command *command) {
    switch (command->kind) {
    case CommandIf:
        lastStatus = runCommand(command->first);
        if (lastStatus == 0) return runCommand(command->second);
        return command->third ? runCommand(command->third) : 0;
    case CommandWhile: case CommandUntil: return runLoop(command);
    case CommandFor: return runFor(command);
    case CommandCase: return runCase(command);
    case CommandGroup: return runCommand(command->first);
    default: return 0;
    }
}

static int runCommand(Command *command) {
    if (!command || wasInterrupted || isReturning || loopBreaks || loopContinues) return lastStatus;
    int status, saved[3], process;
    switch (command->kind) {
    case CommandSimple: status = runSimple(command, 0); break;
    case CommandPipe: status = runPipeline(command); break;
    case CommandAnd: status = lastStatus = runCommand(command->first); if (status == 0) status = runCommand(command->second); break;
    case CommandOr: status = lastStatus = runCommand(command->first); if (status != 0) status = runCommand(command->second); break;
    case CommandSequence: lastStatus = runCommand(command->first); status = runCommand(command->second); break;
    case CommandFunction: {
        Function *function = findFunction(command->name);
        if (!function) { function = mustAllocate(sizeof *function); function->name = command->name; function->next = functions; functions = function; }
        function->body = command->first;
        status = 0;
        break;
    }
    case CommandBackground: case CommandSubshell: {
        int isBackground = command->kind == CommandBackground;
        fflush(NULL);
        process = fork();
        if (process == 0) {
            becomeChild(0, !isBackground);
            if (isBackground) { signal(SIGINT, SIG_IGN); }
            if (applyRedirections(command->redirections) < 0) _exit(1);
            exit(isBackground ? runInChild(command->first) : runCommand(command->first));
        }
        if (isBackground) { if (isInteractive) printf("[%d]\n", process); status = 0; break; }
        status = statusOfChild(process);
        giveTerminalTo(getpgrp());
        break;
    }
    default:
        status = redirectShell(command->redirections, saved) < 0 ? 1 : runCompound(command);
        restoreShell(saved);
    }
    lastStatus = status;
    return status;
}

static int runTokens(void) {
    syntaxProblem = NULL;
    while (peek()->kind == TokenLineEnd) tokenPosition++;
    if (peek()->kind == TokenEnd) return lastStatus;
    Command *command = parseList();     // kept: a function may be part of it
    if (!syntaxProblem && peek()->kind != TokenEnd) syntaxProblem = "something is out of place";
    if (syntaxProblem) {
        fprintf(stderr, "sh: %s%s%s\n", syntaxProblem, peek()->kind == TokenEnd ? "" : " near ", peek()->kind == TokenLineEnd ? "the line's end" : peek()->text);
        return lastStatus = 2;
    }
    return runCommand(command);
}

static int runText(const char *text) {
    // A command run by this text may itself run text: each has its own tokens.
    Token *savedTokens = tokens;
    int savedCount = tokenCount, savedCapacity = tokenCapacity, savedPosition = tokenPosition;
    tokens = NULL; tokenCount = tokenCapacity = 0;
    int status;
    if (splitIntoTokens(text)) status = runTokens();
    else { fprintf(stderr, "sh: a quote or bracket is not closed\n"); status = lastStatus = 2; }
    for (int index = 0; index < tokenCount; index++) free(tokens[index].text);
    free(tokens);
    tokens = savedTokens; tokenCount = savedCount; tokenCapacity = savedCapacity; tokenPosition = savedPosition;
    return status;
}

// MARK: - Typing a line

#define HISTORY_LIMIT 200
static char *history[HISTORY_LIMIT];
static int historyCount;

static int remember(const char *line) {
    if (!*line || (historyCount && strcmp(history[historyCount - 1], line) == 0)) return 0;
    if (historyCount == HISTORY_LIMIT) { free(history[0]); memmove(history, history + 1, (HISTORY_LIMIT - 1) * sizeof history[0]); historyCount--; }
    history[historyCount++] = copyOf(line);
    return 1;
}

// The lines typed are kept in .sh_history in the user's home, for every later shell. The
// console's shell is the superuser's, in the same home, and keeps none.
static char historyPath[X51_LONGEST_PATH];

static void loadHistory(void) {
    const char *home = variableValue("HOME");
    if (!home || getuid() == 0 || snprintf(historyPath, sizeof historyPath, "%s/.sh_history", home) >= (int)sizeof historyPath - 4) { historyPath[0] = 0; return; }
    FILE *file = fopen(historyPath, "r");
    if (!file) return;
    char *line = NULL;
    size_t capacity = 0;
    long length, lineCount = 0;
    for (; (length = getline(&line, &capacity, file)) > 0; lineCount++) {
        if (line[length - 1] == '\n') line[length - 1] = 0;
        remember(line);
    }
    free(line);
    int hasFailed = ferror(file);
    fclose(file);
    if (hasFailed || lineCount < 5 * HISTORY_LIMIT) return;
    // It has grown long: only what is remembered stays.
    char newPath[X51_LONGEST_PATH];
    snprintf(newPath, sizeof newPath, "%s.new", historyPath);
    int descriptor = open(newPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    file = descriptor < 0 ? NULL : fdopen(descriptor, "w");
    if (!file) return;
    for (int index = 0; index < historyCount; index++) fprintf(file, "%s\n", history[index]);
    hasFailed = ferror(file);
    if (fclose(file) != 0 || hasFailed) unlink(newPath); else rename(newPath, historyPath);
}

static void keepLine(const char *line) {
    if (!remember(line) || !historyPath[0]) return;
    int descriptor = open(historyPath, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (descriptor < 0) return;
    TextBuffer text = { 0 };
    appendText(&text, line);
    appendCharacter(&text, '\n');
    write(descriptor, text.text, text.length);      // at once: other shells add to it too
    close(descriptor);
    free(text.text);
}

// Terminal starts its next shell in the directory it finds in this file.
static char *directoryFile;

static void keepDirectory(void) {
    static char kept[X51_LONGEST_PATH];
    char path[X51_LONGEST_PATH];
    if (!directoryFile || !getcwd(path, sizeof path) || strcmp(path, kept) == 0) return;
    int descriptor = open(directoryFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) return;
    write(descriptor, path, strlen(path));
    close(descriptor);
    strcpy(kept, path);
}

typedef struct { char text[1024]; int length, cursor, row; const char *prompt; } EditedLine;    // row: of the caret on the screen, from the prompt's

static void writeText(const char *text) { write(1, text, strlen(text)); }

static int cellsOf(const char *text, int byteCount) { int count = 0; while (byteCount--) count += (*text++ & 0xC0) != 0x80; return count; }

// Where the caret is on the screen with `cursor` bytes before it. After the last letter of a full row it stays in that row.
typedef struct { int row, column, isBeyond; } ScreenPlace;
static ScreenPlace placeOf(const EditedLine *line, int cursor) {
    struct X51TerminalSettings settings;
    int cells = cellsOf(line->prompt, (int)strlen(line->prompt)) + cellsOf(line->text, cursor);
    int columns = x51GetTerminalSettings(0, &settings) == 0 && settings.columns ? (int)settings.columns : 1 << 20;
    if (cursor == line->length && cells && cells % columns == 0) return (ScreenPlace){ cells / columns - 1, columns - 1, 1 };
    return (ScreenPlace){ cells / columns, cells % columns, 0 };
}

static void goToPlace(EditedLine *line, ScreenPlace place) {
    char codes[48];
    int count = 0;
    if (place.row != line->row) count = snprintf(codes, sizeof codes, "\x1b[%d%c", abs(place.row - line->row), place.row < line->row ? 'A' : 'B');
    count += snprintf(codes + count, sizeof codes - (size_t)count, "\r");
    if (place.column) snprintf(codes + count, sizeof codes - (size_t)count, "\x1b[%dC", place.column);
    writeText(codes);
    line->row = place.row;
}

static void showLine(EditedLine *line) {
    char output[2048];
    ScreenPlace end = placeOf(line, line->length), caret = placeOf(line, line->cursor);
    int hasRows = line->row || end.row || end.isBeyond, count;
    if (hasRows) goToPlace(line, (ScreenPlace){ 0, 0, 0 });
    if (hasRows) count = snprintf(output, sizeof output, "\x1b[J%s%.*s", line->prompt, line->length, line->text);
    else count = snprintf(output, sizeof output, "\r%s%.*s\x1b[K", line->prompt, line->length, line->text);
    if (!hasRows && line->cursor < line->length) count += snprintf(output + count, sizeof output - (size_t)count, "\x1b[%dD", end.column - caret.column);
    write(1, output, count < (int)sizeof output ? (size_t)count : sizeof output - 1);
    line->row = end.row;
    if (hasRows && line->cursor < line->length) goToPlace(line, caret);
}

// A letter to the left or right.
static void moveCursor(EditedLine *line, int step) {
    int cursor = line->cursor;
    do cursor += step; while (cursor > 0 && cursor < line->length && (line->text[cursor] & 0xC0) == 0x80);
    if (cursor < 0 || cursor > line->length) return;
    ScreenPlace before = placeOf(line, line->cursor), after = placeOf(line, cursor);
    line->cursor = cursor;
    if (before.row != after.row || before.isBeyond || after.isBeyond) goToPlace(line, after); else writeText(step < 0 ? "\b" : "\x1b[C");
}

// Below all of it, for what comes next.
static void leaveLine(EditedLine *line) { ScreenPlace end = placeOf(line, line->length); if (line->row != end.row) goToPlace(line, end); }

static void replaceLine(EditedLine *line, const char *text) {
    line->length = line->cursor = (int)strlcpy(line->text, text, sizeof line->text);
    if (line->length >= (int)sizeof line->text) line->length = line->cursor = sizeof line->text - 1;
    showLine(line);
}

static void insertText(EditedLine *line, const char *text) {
    int count = (int)strlen(text);
    if (line->length + count >= (int)sizeof line->text) return;
    memmove(line->text + line->cursor + count, line->text + line->cursor, (size_t)(line->length - line->cursor));
    memcpy(line->text + line->cursor, text, (size_t)count);
    line->length += count; line->cursor += count;
    if (line->cursor == line->length) { writeText(text); line->row = placeOf(line, line->cursor).row; } else showLine(line);
}

static void removeText(EditedLine *line, int start, int end) {
    if (start < 0 || end > line->length || start >= end) return;
    memmove(line->text + start, line->text + end, (size_t)(line->length - end));
    line->length -= end - start;
    line->cursor = start;
    showLine(line);
}

static void collectNames(const char *directoryPath, const char *prefix, int programsOnly, TextList *matches) {
    DIR *directory = opendir(directoryPath);
    struct dirent *entry;
    while (directory && (entry = readdir(directory))) {
        if (strncmp(entry->d_name, prefix, strlen(prefix)) != 0 || (entry->d_name[0] == '.' && prefix[0] != '.')) continue;
        char name[128];
        snprintf(name, sizeof name, "%s%s", entry->d_name, entry->d_type == X51KindDirectory && !programsOnly ? "/" : "");
        appendItem(matches, copyOf(name));
    }
    if (directory) closedir(directory);
}

static void completeWord(EditedLine *line) {
    int start = line->cursor;
    while (start > 0 && !strchr(" \t|&;<>(", line->text[start - 1])) start--;
    int before = start;
    while (before > 0 && isspace(line->text[before - 1])) before--;
    int isCommand = before == 0 || strchr("|&;(", line->text[before - 1]) != NULL;
    char *word = strndup(line->text + start, (size_t)(line->cursor - start)), *slash = strrchr(word, '/');
    TextList matches = { 0 };
    const char *prefix = slash ? slash + 1 : word;
    if (slash) {
        char *directory = strndup(word, (size_t)(slash - word + 1));
        TextList expanded = { 0 };
        expandWord(directory, &expanded, 1);
        if (expanded.count) collectNames(expanded.items[0], prefix, 0, &matches);
        freeList(&expanded);
        free(directory);
    } else if (isCommand) {
        for (int index = 0; builtinNames[index]; index++) if (strncmp(builtinNames[index], prefix, strlen(prefix)) == 0) appendItem(&matches, copyOf(builtinNames[index]));
        for (const char *path = variableValue("PATH"); path && *path; path += strcspn(path, ":"), path += *path == ':') {
            char *directory = strndup(path, strcspn(path, ":"));
            collectNames(directory, prefix, 1, &matches);
            free(directory);
        }
    } else {
        collectNames(".", prefix, 0, &matches);
    }
    if (matches.count) {
        size_t common = strlen(matches.items[0]);
        for (int index = 1; index < matches.count; index++) { size_t same = 0; while (same < common && matches.items[index][same] == matches.items[0][same]) same++; common = same; }
        char added[130];
        size_t prefixLength = strlen(prefix);
        snprintf(added, sizeof added, "%.*s%s", (int)(common - prefixLength), matches.items[0] + prefixLength, matches.count == 1 && matches.items[0][common - 1] != '/' ? " " : "");
        if (added[0]) insertText(line, added);
        else if (matches.count > 1) {
            qsort(matches.items, (size_t)matches.count, sizeof(char *), compareText);
            leaveLine(line);
            writeText("\n");
            for (int index = 0; index < matches.count; index++) { writeText(matches.items[index]); writeText("  "); }
            writeText("\n");
            line->row = 0;
            showLine(line);
        }
    }
    freeList(&matches);
    free(word);
}

static int readKey(char *key) { int count; do count = read(0, key, 1); while (count < 0 && errno == EINTR && !wasInterrupted); return count; }

// A line typed at the terminal, or NULL at the end of input.
static char *editLine(const char *prompt) {
    static EditedLine line;
    struct X51TerminalSettings usualSettings;
    int historyPosition = historyCount, isFinished = 0;
    line.length = line.cursor = line.row = 0;
    line.prompt = prompt;
    if (x51GetTerminalSettings(0, &usualSettings) < 0) return NULL;
    setTerminalFlags(0);
    writeText(prompt);
    while (!isFinished) {
        char key;
        if (readKey(&key) != 1) { isFinished = -1; break; }
        switch (key) {
        case '\r': case '\n': isFinished = 1; break;
        case 1: line.cursor = 0; showLine(&line); break;
        case 5: line.cursor = line.length; showLine(&line); break;
        case 2: moveCursor(&line, -1); break;
        case 6: moveCursor(&line, 1); break;
        case 3: leaveLine(&line); writeText("^C"); line.length = 0; isFinished = 1; lastStatus = 130; break;
        case 4: if (line.length == 0) isFinished = -1; else removeText(&line, line.cursor, line.cursor + 1); break;
        case 8: case 127: removeText(&line, line.cursor - 1, line.cursor); break;
        case 9: completeWord(&line); break;
        case 11: removeText(&line, line.cursor, line.length); break;
        case 12: writeText("\x1b[2J\x1b[H"); line.row = 0; showLine(&line); break;
        case 21: removeText(&line, 0, line.cursor); break;
        case 23: {
            int start = line.cursor;
            while (start > 0 && line.text[start - 1] == ' ') start--;
            while (start > 0 && line.text[start - 1] != ' ') start--;
            removeText(&line, start, line.cursor);
            break;
        }
        case 27: {
            char sequence[2], rest;
            if (readKey(&sequence[0]) != 1 || (sequence[0] != '[' && sequence[0] != 'O') || readKey(&sequence[1]) != 1) break;
            if (sequence[0] == 'O') break;
            if (sequence[1] == 'A' && historyPosition > 0) replaceLine(&line, history[--historyPosition]);
            if (sequence[1] == 'B' && historyPosition < historyCount) { historyPosition++; replaceLine(&line, historyPosition < historyCount ? history[historyPosition] : ""); }
            if (sequence[1] == 'C') moveCursor(&line, 1);
            if (sequence[1] == 'D') moveCursor(&line, -1);
            if (sequence[1] == 'H') { line.cursor = 0; showLine(&line); }
            if (sequence[1] == 'F') { line.cursor = line.length; showLine(&line); }
            if (sequence[1] < '0' || sequence[1] > '9') break;
            // Keys with a number, and what is held with them, end with a letter or ~.
            rest = 0;
            while (readKey(&key) == 1 && key < '@') rest = 1;
            if (sequence[1] == '3' && key == '~' && !rest) removeText(&line, line.cursor, line.cursor + 1);
            break;
        }
        default:
            if ((unsigned char)key >= 32) { char text[2] = { key, 0 }; insertText(&line, text); }
        }
    }
    leaveLine(&line);
    writeText("\n");
    setTerminalFlags(usualSettings.flags);
    line.text[line.length] = 0;
    return isFinished < 0 ? NULL : line.text;
}

static void noteInterruption(int number) { (void)number; wasInterrupted = 1; }

static void makePrompt(char *prompt, size_t capacity) {
    char path[X51_LONGEST_PATH];
    const char *home = variableValue("HOME");
    if (!getcwd(path, sizeof path)) strcpy(path, "?");
    size_t homeLength = home ? strlen(home) : 0;
    int isHome = homeLength > 1 && strncmp(path, home, homeLength) == 0 && (path[homeLength] == '/' || !path[homeLength]);
    snprintf(prompt, capacity, "%s%s %s ", isHome ? "~" : "", isHome ? path + homeLength : path, getuid() == 0 ? "#" : "$");
}

static int runInteractively(void) {
    TextBuffer text = { 0 };
    char prompt[256];
    isInteractive = 1;
    signal(SIGINT, noteInterruption);
    signal(SIGQUIT, SIG_IGN);
    loadHistory();
    const char *file = getenv("X51_DIRECTORY_FILE");
    if (file) { directoryFile = copyOf(file); unsetenv("X51_DIRECTORY_FILE"); }     // not for shells started from this one
    for (;;) {
        wasInterrupted = 0;
        keepDirectory();
        if (text.length) strcpy(prompt, "> "); else makePrompt(prompt, sizeof prompt);
        char *line = editLine(prompt);
        if (!line) { if (text.length) { text.length = 0; continue; } break; }
        keepLine(line);
        appendText(&text, line);
        appendCharacter(&text, '\n');
        // Try it: if it stops in the middle of something, ask for the rest.
        syntaxProblem = NULL;
        if (splitIntoTokens(text.text)) {
            while (peek()->kind == TokenLineEnd) tokenPosition++;
            if (peek()->kind != TokenEnd) parseList();
        }
        if (needsMoreInput && *line) continue;
        runText(text.text);
        fflush(NULL);
        // An empty line before the next prompt, but not at the top of a cleared screen.
        if (text.length > 1 && strcmp(text.text, "clear\n") != 0) writeText("\n");
        text.length = 0;
    }
    return lastStatus;
}

int main(int count, char **arguments) {
    int first = 1;
    if (count > 2 && strcmp(arguments[1], "-c") == 0) {
        appendItem(&positional, copyOf(count > 3 ? arguments[3] : "sh"));
        for (int index = 4; index < count; index++) appendItem(&positional, copyOf(arguments[index]));
        exit(runText(arguments[2]));
    }
    if (count > first) {
        for (int index = first; index < count; index++) appendItem(&positional, copyOf(arguments[index]));
        exit(sourceFile(arguments[first]));
    }
    appendItem(&positional, copyOf("sh"));
    if (isatty(0)) exit(runInteractively());
    TextBuffer text = { 0 };
    int character;
    appendText(&text, "");
    while ((character = getchar()) != EOF) appendCharacter(&text, (char)character);
    exit(text.text ? runText(text.text) : 0);
}
