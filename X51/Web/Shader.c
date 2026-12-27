// Reads the programs of WebGL (GLSL ES 1.00 and 3.00), and those that calculate (3.10), and makes steps of them that ShaderRun.c does
// for many corners or pixels at once.
//
// There are no functions and hardly any branches in what is made: every call is written out where
// it is, every number of a vector is a value by itself, and where a program goes one way or the
// other both are done and the right result chosen; what no lane wants is jumped over. So it is seen
// what is known already, what was calculated before, and what is the same for everything that is
// drawn with one set of uniforms.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Shader.h"

#define VALUE_LIMIT 400000          // of one program
#define SIZE_LIMIT 65536            // numbers in one variable
#define UNROLL_TURNS 32             // of loops that are written out turn by turn
#define UNROLL_WORDS 2500           // in all turns
#define CALL_LIMIT 60
#define NESTED_LIMIT 400            // brackets in each other
#define CHOICE_LIMIT 1024           // places that are looked through for one that is only known later

// MARK: - Words

enum WordKind { WordEnd, WordName, WordWhole, WordUnsigned, WordFloat, WordMark };
typedef struct { enum WordKind kind; int mark, line, isFirst; const char *text; double number; } Token;     // mark: its letters, 8 bits each; isFirst: in its line
typedef struct { Token *list; int count; } Tokens;
typedef struct Macro { const char *name; Tokens text; const char **inputs; int inputCount, hasInputs, isBusy, isGone; struct Macro *next; } Macro;

#define MARK2(a, b) ((a) | (b) << 8)
#define MARK3(a, b, c) ((a) | (b) << 8 | (c) << 16)

// MARK: - What it is made of

typedef struct Structure Structure;
typedef struct { enum BasicKind kind; int rows, columns, count; const Structure *structure; enum SamplerShape shape; enum HolderKind holds; int isShadow, isImage; } Type;      // count: of an array, else 0
typedef struct { const char *name; Type type; int at, turned, access, isOpen, isFlat; } Member;      // turned: whether matrices in a block lie row by row; -1: as around it. access: CANNOT_WRITE and CANNOT_READ; isOpen: an array as long as the buffer is
struct Structure { const char *name; Member *members; int count, size; Structure *next; };

enum TreeKind { TreeNumber, TreeName, TreeCall, TreeIndex, TreeMember, TreeLength, TreeUnary, TreeAfter, TreeBinary, TreeAssign, TreeChoose, TreeComma,
                TreeBlock, TreeDeclare, TreeIf, TreeLoop, TreeDoLoop, TreeSwitch, TreeCase, TreeReturn, TreeBreak, TreeContinue, TreeDiscard, TreeAlone };
#define LEAVES_FUNCTION 1
#define LEAVES_LOOP 2
#define LEAVES_TURN 4
typedef struct Tree {
    enum TreeKind kind;
    int mark, line, leaves, hasEffect, words;   // leaves: how what comes after it may be left out; hasEffect: it changes something; words: about how long it is
    const char *name;
    int isType, isArray;            // a call that makes a value of a type; isArray: an array, of `d` things if that is said
    Type type;
    Word number;
    struct Tree *a, *b, *c, *d, *next;
} Tree;

typedef struct Variable { const char *name; Type type; enum { HeldHere, HeldUniform, HeldInput, HeldMemory } held; int at, isFixed; int memory, packing, turned, access, isOpen; struct Variable *next; } Variable;     // at: its first number in `now`, or its slot
typedef struct Input { const char *name; Type type; Tree *size; int isIn, isOut; struct Input *next; } Input;
typedef struct Function { const char *name; Type type; Input *inputs; int inputCount; Tree *body; int isBusy; struct Function *next; } Function;

typedef struct { uint16_t doing; uint8_t isSame, isLive; int a, b, c, d; int32_t extra; Word constant; int next, entry, uses, last, place; } Value;
typedef struct { Doing doing; int value, a, b, around, partner, isLive; } Entry;
typedef struct { TextureUse use; int place[4], level, slopes[6], offset[3], made[4]; } Look;    // the same with values
typedef struct { Type type; int *v; } Result;

typedef struct Frame { int returned, result; Type type; } Frame;     // of a function: places in `now`
typedef struct Loop { int broken, continued, isSwitch; struct Loop *outer; } Loop;

#define BUCKETS 8192
static struct {
    Shader *shader;
    Pool *pool;
    Pool words;                     // what is only needed while it is read
    const char *problem;
    int line;
    struct { const char **list; int room, count; } names;
    Macro *macros;
    Tokens tokens;
    int at;
    Structure *structures;
    Function *functions;
    Variable *variables;            // those that can be seen now, the innermost first
    Variable *globals;
    int *now;                       // the value of every number of every variable
    int nowCount, nowRoom;
    Value *values;
    int valueCount, valueRoom;
    int buckets[2][BUCKETS];        // of values that are the same for all lanes, and of the others
    Entry *entries;
    int entryCount, entryRoom;
    int around, active;             // the branch or loop it is in; which lanes are there
    Look *looks;
    int lookCount;
    Frame *frame;
    Loop *loop;
    int depth, nested, discarded, depthStart, isTurned;       // isTurned: matrices in blocks lie row by row, if nothing else is said
    int zero, one, yes;             // values: 0, 1.0, and true
    int isDesktop, isLatest, memoryPacking, isMemoryTurned;    // isLatest: 3.10; the others: of buffer blocks, if nothing else is said
} make;

static void *take(size_t size) { return takeFromPool(&make.words, size); }

static void fail(const char *text, const char *name) {
    if (make.problem) return;
    char all[400];
    snprintf(all, sizeof all, "ERROR: 0:%d: '%.80s' : %.200s\n", make.line, name ? name : "", text);
    make.problem = copyToPool(make.pool, all, strlen(all));
}

static const char *nameFor(const char *text, size_t length) { // the same word is the same pointer
    uint32_t hash = 2166136261u;
    for (size_t index = 0; index < length; index++) hash = (hash ^ (unsigned char)text[index]) * 16777619u;
    if (make.names.count * 2 >= make.names.room) {
        int room = make.names.room ? make.names.room * 2 : 2048;
        const char **list = take((size_t)room * sizeof *list), **old = make.names.list;
        int before = make.names.room;
        make.names.list = list; make.names.room = room; make.names.count = 0;
        for (int index = 0; index < before; index++) if (old[index]) {
            uint32_t own = 2166136261u;
            for (const char *letter = old[index]; *letter; letter++) own = (own ^ (unsigned char)*letter) * 16777619u;
            while (list[own & (uint32_t)(room - 1)]) own++;
            list[own & (uint32_t)(room - 1)] = old[index];
            make.names.count++;
        }
    }
    for (;; hash++) {
        const char **place = &make.names.list[hash & (uint32_t)(make.names.room - 1)];
        if (!*place) { make.names.count++; return *place = copyToPool(make.pool, text, length); }
        if (strncmp(*place, text, length) == 0 && !(*place)[length]) return *place;
    }
}
static const char *named(const char *text) { return nameFor(text, strlen(text)); }

static void addToken(Tokens *tokens, Token token) { tokens->list = growList(tokens->list, tokens->count, sizeof *tokens->list); tokens->list[tokens->count++] = token; }

static Tokens readTokens(const char *text) {
    static const char *const marks[] = { "<<=", ">>=", "++", "--", "<=", ">=", "==", "!=", "&&", "||", "^^", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "##" };
    Tokens tokens = { 0 };
    int line = 1, isFirst = 1;
    while (*text) {
        if (*text == '\\' && (text[1] == '\n' || (text[1] == '\r' && text[2] == '\n'))) { text += text[1] == '\r' ? 3 : 2; line++; continue; }
        if (*text == '\n') { line++; isFirst = 1; text++; continue; }
        if (isspace((unsigned char)*text)) { text++; continue; }
        if (text[0] == '/' && text[1] == '/') { while (*text && *text != '\n') text++; continue; }
        if (text[0] == '/' && text[1] == '*') { for (text += 2; *text && !(text[0] == '*' && text[1] == '/'); text++) if (*text == '\n') { line++; isFirst = 1; } if (*text) text += 2; continue; }
        Token token = { .line = line, .isFirst = isFirst };
        isFirst = 0;
        const char *start = text;
        if (isalpha((unsigned char)*text) || *text == '_') {
            while (isalnum((unsigned char)*text) || *text == '_') text++;
            token.kind = WordName;
            token.text = nameFor(start, (size_t)(text - start));
        } else if (isdigit((unsigned char)*text) || (*text == '.' && isdigit((unsigned char)text[1]))) {
            char *end;
            token.kind = WordWhole;
            if (text[0] == '0' && (text[1] | 32) == 'x') token.number = (double)strtoul(text, &end, 16);
            else {
                const char *digits = text;
                while (isdigit((unsigned char)*digits)) digits++;
                if (*digits == '.' || (*digits | 32) == 'e' || (*digits | 32) == 'f') { token.kind = WordFloat; token.number = strtod(text, &end); }
                else token.number = (double)strtoul(text, &end, text[0] == '0' ? 8 : 10);
            }
            text = end;
            if ((*text | 32) == 'f') text++;
            if ((*text | 32) == 'u') { token.kind = WordUnsigned; text++; }
            token.text = nameFor(start, (size_t)(text - start));
        } else {
            size_t length = 1;
            for (size_t index = 0; index < sizeof marks / sizeof marks[0] && length == 1; index++) if (strncmp(text, marks[index], strlen(marks[index])) == 0) length = strlen(marks[index]);
            token.kind = WordMark;
            for (size_t index = 0; index < length; index++) token.mark |= (unsigned char)text[index] << (8 * index);
            token.text = nameFor(text, length);
            text += length;
        }
        addToken(&tokens, token);
    }
    addToken(&tokens, (Token){ .kind = WordEnd, .line = line, .isFirst = 1, .text = "" });
    return tokens;
}

// MARK: - Macros

static Macro *macroNamed(const char *name) { for (Macro *macro = make.macros; macro; macro = macro->next) if (macro->name == name) return macro->isGone ? NULL : macro; return NULL; }
static void addMacro(const char *name, const char *text) { Macro *macro = take(sizeof *macro); macro->name = named(name); macro->text = readTokens(text); macro->text.count--; macro->next = make.macros; make.macros = macro; }

static void expand(Tokens *result, const Token *list, int count, int depth) {
    for (int index = 0; index < count && !make.problem; index++) {
        const Token *token = &list[index];
        Macro *macro = token->kind == WordName ? macroNamed(token->text) : NULL;
        if (result->count > 2000000) { fail("macros without end", token->text); return; }
        if (token->kind == WordName && strcmp(token->text, "__LINE__") == 0) { addToken(result, (Token){ .kind = WordWhole, .number = token->line, .line = token->line, .text = "0" }); continue; }
        if (!macro || macro->isBusy || depth > 60 || (macro->hasInputs && (index + 1 >= count || list[index + 1].mark != '('))) { addToken(result, *token); continue; }
        Tokens text = { 0 };
        if (macro->hasInputs) {
            Tokens inputs[32];
            int which = 0, inside = 0, end = index + 1;
            memset(inputs, 0, sizeof inputs);
            for (; end < count; end++) {
                int mark = list[end].mark;
                if (mark == '(' && !inside++) continue;
                if (mark == ')' && !--inside) break;
                if (mark == ',' && inside == 1) { if (++which >= 32) break; continue; }
                addToken(&inputs[which], list[end]);
            }
            if (end >= count || which >= 32) { fail("the end of a macro is not there", macro->name); return; }
            for (int part = 0; part < macro->text.count; part++) {
                int input = -1;
                for (int one = 0; one < macro->inputCount; one++) if (macro->text.list[part].kind == WordName && macro->inputs[one] == macro->text.list[part].text) input = one;
                if (input >= 0) expand(&text, inputs[input].list, inputs[input].count, depth + 1); else addToken(&text, macro->text.list[part]);
            }
            for (int one = 0; one <= which; one++) free(inputs[one].list);
            index = end;
        } else for (int part = 0; part < macro->text.count; part++) addToken(&text, macro->text.list[part]);
        for (int part = 0; part < text.count; part++) text.list[part].line = token->line;
        macro->isBusy = 1;
        expand(result, text.list, text.count, depth + 1);
        macro->isBusy = 0;
        free(text.list);
    }
}

// What an #if says.
typedef struct { const Token *at, *end; } Asked;
static long askedValue(Asked *asked, int level);
static long askedOne(Asked *asked) {
    if (asked->at >= asked->end) { fail("something is missing", "#if"); return 0; }
    Token token = *asked->at++;
    if (token.mark == '(') { long value = askedValue(asked, 0); if (asked->at < asked->end && asked->at->mark == ')') asked->at++; return value; }
    if (token.mark == '!') return !askedOne(asked);
    if (token.mark == '-') return -askedOne(asked);
    if (token.mark == '+') return askedOne(asked);
    if (token.mark == '~') return ~askedOne(asked);
    return token.kind == WordWhole || token.kind == WordUnsigned || token.kind == WordFloat ? (long)token.number : 0;
}
static int levelOf(int mark) {
    switch (mark) {
    case MARK2('|', '|'): return 1;
    case MARK2('^', '^'): return 2;
    case MARK2('&', '&'): return 3;
    case '|': return 4;
    case '^': return 5;
    case '&': return 6;
    case MARK2('=', '='): case MARK2('!', '='): return 7;
    case '<': case '>': case MARK2('<', '='): case MARK2('>', '='): return 8;
    case MARK2('<', '<'): case MARK2('>', '>'): return 9;
    case '+': case '-': return 10;
    case '*': case '/': case '%': return 11;
    default: return 0;
    }
}
static long askedValue(Asked *asked, int level) {
    long left = askedOne(asked);
    while (asked->at < asked->end && levelOf(asked->at->mark) > level) {
        int mark = asked->at++->mark;
        long right = askedValue(asked, levelOf(mark));
        switch (mark) {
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
        case MARK2('<', '<'): left = (long)((unsigned long)left << (right & 31)); break;
        case MARK2('>', '>'): left >>= right & 31; break;
        case '+': left += right; break;
        case '-': left -= right; break;
        case '*': left *= right; break;
        case '/': left = right ? left / right : 0; break;
        case '%': left = right ? left % right : 0; break;
        default: break;
        }
    }
    return left;
}
static int isAsked(const Token *list, int count) {
    Tokens plain = { 0 }, all = { 0 };
    for (int index = 0; index < count; index++) {
        if (list[index].kind != WordName || strcmp(list[index].text, "defined") != 0) { addToken(&plain, list[index]); continue; }
        int hasMark = index + 1 < count && list[index + 1].mark == '(', place = index + 1 + hasMark;
        addToken(&plain, (Token){ .kind = WordWhole, .number = place < count && macroNamed(list[place].text) != NULL, .text = "", .line = list[index].line });
        index = place + hasMark;
    }
    expand(&all, plain.list, plain.count, 0);
    Asked asked = { all.list, all.list + all.count };
    int result = all.count ? askedValue(&asked, 0) != 0 : 0;
    free(plain.list);
    free(all.list);
    return result;
}

static void applyMacros(const Tokens *all, Tokens *result) {
    struct { int isOn, wasOn, isOutside; } conditions[64] = { { 1, 1, 1 } };
    int depth = 0;
    for (int index = 0; index < all->count - 1 && !make.problem;) {
        const Token *token = &all->list[index];
        int end = index + 1;
        make.line = token->line;
        if (!(token->mark == '#' && token->isFirst)) {
            while (end < all->count - 1 && !(all->list[end].mark == '#' && all->list[end].isFirst)) end++;
            if (conditions[depth].isOn) expand(result, token, end - index, 0);
            index = end;
            continue;
        }
        while (!all->list[end].isFirst) end++;
        const Token *words = token + 1;
        int count = end - index - 1;
        const char *word = count ? words[0].text : "";
        index = end;
        if (!count) continue;
        if (isAmong(word, "if ifdef ifndef")) {
            if (depth >= 63) { fail("too many conditions in each other", word); return; }
            int isOn = 0, isOutside = conditions[depth].isOn;
            if (isOutside) isOn = word[2] == 0 ? isAsked(words + 1, count - 1) : (count > 1 && macroNamed(words[1].text) != NULL) == (word[2] == 'd');
            conditions[++depth].isOn = isOn; conditions[depth].wasOn = isOn; conditions[depth].isOutside = isOutside;
        } else if (strcmp(word, "elif") == 0 || strcmp(word, "else") == 0) {
            if (!depth) { fail("there is no #if for it", word); return; }
            int isOn = conditions[depth].isOutside && !conditions[depth].wasOn && (word[2] == 's' || isAsked(words + 1, count - 1));
            conditions[depth].isOn = isOn;
            conditions[depth].wasOn |= isOn;
        } else if (strcmp(word, "endif") == 0) { if (depth) depth--; }
        else if (!conditions[depth].isOn) continue;
        else if (strcmp(word, "define") == 0 && count > 1) {
            Macro *macro = take(sizeof *macro);
            int from = 2;
            macro->name = words[1].text;
            // Only a bracket right behind the name has the inputs; `text` has no spaces, so the line is looked at again.
            if (count > 2 && words[2].mark == '(' && words[2].number == 1) {
                macro->hasInputs = 1;
                macro->inputs = take(32 * sizeof *macro->inputs);
                for (from = 3; from < count && words[from].mark != ')'; from++) if (words[from].kind == WordName && macro->inputCount < 32) macro->inputs[macro->inputCount++] = words[from].text;
                from++;
            }
            for (; from < count; from++) addToken(&macro->text, words[from]);
            macro->next = make.macros;
            make.macros = macro;
        } else if (strcmp(word, "undef") == 0 && count > 1) { Macro *macro = macroNamed(words[1].text); if (macro) macro->isGone = 1; }
        else if (strcmp(word, "error") == 0) { fail("#error", count > 1 ? words[1].text : ""); return; }
    }
    make.line = all->list[all->count - 1].line;
    addToken(result, all->list[all->count - 1]);
}

// Marks the brackets that come right behind a name after #define.
static void markInputs(const char *text, Tokens *tokens) {
    int index = 0;
    for (const char *at = strstr(text, "define"); at; at = strstr(at, "define")) {
        const char *before = at;
        while (before > text && (before[-1] == ' ' || before[-1] == '\t')) before--;
        at += 6;
        if (before == text || before[-1] != '#') continue;
        while (*at == ' ' || *at == '\t') at++;
        const char *start = at;
        while (isalnum((unsigned char)*at) || *at == '_') at++;
        const char *name = nameFor(start, (size_t)(at - start));
        for (int place = index; place + 3 < tokens->count; place++) if (tokens->list[place].mark == '#' && tokens->list[place].isFirst && strcmp(tokens->list[place + 1].text, "define") == 0 && tokens->list[place + 2].text == name) { if (*at == '(') tokens->list[place + 3].number = 1; index = place + 1; break; }
    }
}

// MARK: - Types

static const Type voidType = { .kind = KindVoid }, truthType = { .kind = KindTruth, .rows = 1, .columns = 1 }, wholeType = { .kind = KindWhole, .rows = 1, .columns = 1 }, floatType = { .kind = KindFloat, .rows = 1, .columns = 1 };
static Type vectorOf(enum BasicKind kind, int rows) { return (Type){ .kind = kind, .rows = rows, .columns = 1 }; }

static int sizeOfOne(Type type) { return type.kind == KindVoid ? 0 : type.kind == KindStruct ? type.structure->size : type.kind == KindSampler ? 1 : type.rows * type.columns; }
static int sizeOf(Type type) { return sizeOfOne(type) * (type.count ? type.count : 1); }
static int isSameType(Type one, Type other) { return one.kind == other.kind && one.count == other.count && one.structure == other.structure && one.rows == other.rows && one.columns == other.columns && (one.kind != KindSampler || (one.shape == other.shape && one.isShadow == other.isShadow && one.isImage == other.isImage && one.holds == other.holds)); }
static int isPlain(Type type) { return !type.count && type.kind != KindVoid && type.kind != KindSampler && type.kind != KindStruct; }
static enum BasicKind kindAt(Type type, int place) { // of one of its numbers
    const Type *own = &type;
    while (own->kind == KindStruct) { // no recursion: LLVM 18 for the PowerPC then changes the type of whoever called
        int member = 0;
        place %= own->structure->size;
        while (member + 1 < own->structure->count && own->structure->members[member + 1].at <= place) member++;
        place -= own->structure->members[member].at;
        own = &own->structure->members[member].type;
    }
    return own->kind;
}

static int typeNamed(const char *name, Type *type) {
    static const struct { const char *name; Type type; } samplers[] = {
        { "sampler2D", { .kind = KindSampler } }, { "samplerCube", { .kind = KindSampler, .shape = SamplerCube } }, { "sampler3D", { .kind = KindSampler, .shape = SamplerDeep } }, { "sampler2DArray", { .kind = KindSampler, .shape = SamplerLayers } },
        { "sampler2DShadow", { .kind = KindSampler, .isShadow = 1 } }, { "samplerCubeShadow", { .kind = KindSampler, .shape = SamplerCube, .isShadow = 1 } }, { "sampler2DArrayShadow", { .kind = KindSampler, .shape = SamplerLayers, .isShadow = 1 } },
        { "isampler2D", { .kind = KindSampler, .holds = HolderWhole } }, { "isamplerCube", { .kind = KindSampler, .shape = SamplerCube, .holds = HolderWhole } }, { "isampler3D", { .kind = KindSampler, .shape = SamplerDeep, .holds = HolderWhole } }, { "isampler2DArray", { .kind = KindSampler, .shape = SamplerLayers, .holds = HolderWhole } },
        { "usampler2D", { .kind = KindSampler, .holds = HolderUnsigned } }, { "usamplerCube", { .kind = KindSampler, .shape = SamplerCube, .holds = HolderUnsigned } }, { "usampler3D", { .kind = KindSampler, .shape = SamplerDeep, .holds = HolderUnsigned } }, { "usampler2DArray", { .kind = KindSampler, .shape = SamplerLayers, .holds = HolderUnsigned } } };
    static const char *const shapes[] = { "image2D", "imageCube", "image3D", "image2DArray" };
    if (make.isLatest) for (int shape = 0; shape < 4; shape++) {
        int holds = name[0] == 'u' ? HolderUnsigned : name[0] == 'i' && name[1] == 'i' ? HolderWhole : HolderFloat;
        if (strcmp(name + (holds != HolderFloat), shapes[shape]) == 0) { *type = (Type){ .kind = KindSampler, .shape = (enum SamplerShape)shape, .holds = (enum HolderKind)holds, .isImage = 1 }; return 1; }
    }
    size_t length = strlen(name);
    int last = length ? name[length - 1] - '0' : 0;
    if (strcmp(name, "void") == 0) { *type = voidType; return 1; }
    if (strcmp(name, "float") == 0) { *type = floatType; return 1; }
    if (strcmp(name, "int") == 0) { *type = wholeType; return 1; }
    if (strcmp(name, "uint") == 0) { *type = vectorOf(KindUnsigned, 1); return 1; }
    if (strcmp(name, "bool") == 0) { *type = truthType; return 1; }
    if (last >= 2 && last <= 4) {
        if (length == 4 && strncmp(name, "vec", 3) == 0) { *type = vectorOf(KindFloat, last); return 1; }
        if (length == 5 && strncmp(name + 1, "vec", 3) == 0 && strchr("iub", name[0])) { *type = vectorOf(name[0] == 'i' ? KindWhole : name[0] == 'u' ? KindUnsigned : KindTruth, last); return 1; }
        if (length == 4 && strncmp(name, "mat", 3) == 0) { *type = (Type){ .kind = KindFloat, .rows = last, .columns = last }; return 1; }
        if (length == 6 && strncmp(name, "mat", 3) == 0 && name[4] == 'x' && name[3] >= '2' && name[3] <= '4') { *type = (Type){ .kind = KindFloat, .rows = last, .columns = name[3] - '0' }; return 1; }
    }
    for (size_t index = 0; index < sizeof samplers / sizeof samplers[0]; index++) if (strcmp(name, samplers[index].name) == 0) { *type = samplers[index].type; return 1; }
    for (const Structure *one = make.structures; one; one = one->next) if (one->name == name) { *type = (Type){ .kind = KindStruct, .structure = one }; return 1; }
    return 0;
}

// MARK: - Values

static int addValue(Value value) {
    if (make.valueCount >= VALUE_LIMIT) { fail("the program is too long", NULL); return 0; }
    if (make.valueCount == make.valueRoom) {
        make.valueRoom = make.valueRoom ? make.valueRoom * 2 : 4096;
        Value *values = realloc(make.values, (size_t)make.valueRoom * sizeof *values);
        if (!values) { fail("there is no memory for it", NULL); make.valueRoom = make.valueCount; return 0; }
        make.values = values;
    }
    value.entry = value.next = -1;
    make.values[make.valueCount] = value;
    return make.valueCount++;
}

static int addEntry(Entry entry) {
    if (make.entryCount == make.entryRoom) {
        make.entryRoom = make.entryRoom ? make.entryRoom * 2 : 4096;
        Entry *entries = realloc(make.entries, (size_t)make.entryRoom * sizeof *entries);
        if (!entries) { fail("there is no memory for it", NULL); make.entryRoom = make.entryCount; return 0; }
        make.entries = entries;
    }
    entry.around = make.around;
    make.entries[make.entryCount] = entry;
    return make.entryCount++;
}

static uint32_t bucketOf(const Value *value) { return (((uint32_t)value->doing * 31 + (uint32_t)value->a) * 0x9E3779B1u ^ (uint32_t)value->b * 0x85EBCA77u ^ (uint32_t)value->c * 0xC2B2AE3Du ^ (uint32_t)value->extra * 0x27D4EB2Fu ^ value->constant.u * 0x165667B1u) >> 19; }

// The value if it is there already, else a new one that is calculated here.
static int valueLike(Value value) {
    int *bucket = &make.buckets[!value.isSame][bucketOf(&value)];
    for (int index = *bucket; index >= 0; index = make.values[index].next) {
        const Value *one = &make.values[index];
        if (one->doing == value.doing && one->a == value.a && one->b == value.b && one->c == value.c && one->extra == value.extra && one->constant.u == value.constant.u) return index;
    }
    int made = addValue(value);
    if (make.problem) return 0;
    make.values[made].next = *bucket;
    *bucket = made;
    if (!value.isSame && value.doing != DoInput) make.values[made].entry = addEntry((Entry){ .doing = (Doing)value.doing, .value = made });
    return made;
}

// What reads or changes memory: never the same as what was done before, and in its order.
static int addDone(Doing doing, int a, int b, int c, int d, int32_t extra) {
    int made = addValue((Value){ .doing = (uint16_t)doing, .a = a, .b = b, .c = c, .d = d, .extra = extra });
    if (make.problem) return 0;
    make.values[made].entry = addEntry((Entry){ .doing = doing, .value = made });
    return made;
}

static int constant(uint32_t bits) { return valueLike((Value){ .doing = DoConstant, .isSame = 1, .constant.u = bits }); }
static int constantFloat(double number) { Word word; word.f = (float)number; return constant(word.u); }
static int constantWhole(int32_t number) { return constant((uint32_t)number); }
static int isConstant(int value) { return make.values[value].doing == DoConstant; }
static int isBits(int value, uint32_t bits) { return isConstant(value) && make.values[value].constant.u == bits; }
#define ONE 0x3F800000u
#define ALL 0xFFFFFFFFu

#define isNone(value) (isBits(value, 0) || isBits(value, 0x80000000u))         // of a float
static int isTruth(int value) { // all bits or none
    const Value *one = &make.values[value];
    if (one->doing == DoAnd || one->doing == DoOr) return isTruth(one->a) && isTruth(one->b);
    return (one->doing >= DoLess && one->doing <= DoIsInfinite) || (one->doing >= DoLessWhole && one->doing <= DoDifferentWhole) || (one->doing == DoNot && isTruth(one->a)) || (one->doing == DoConstant && (!one->constant.u || one->constant.u == ALL));
}

static int apply3(Doing doing, int a, int b, int c) {
    if (make.problem) return 0;
    const Value *va = &make.values[a], *vb = &make.values[b], *vc = &make.values[c];
    if (isConstant(a) && isConstant(b) && isConstant(c)) return constant(calculate(doing, va->constant, vb->constant, vc->constant).u);
    switch (doing) {
    case DoAdd:
        if (isNone(a)) return b;
        if (isNone(b)) return a;
        for (int side = 0; side < 2; side++) { // from + part * (to - from), as mix() has it, where part is a truth: one of them
            int from = side ? a : b, truth = -1, way = -1;
            const Value *product = &make.values[side ? b : a];
            if (product->doing != DoMultiply) continue;
            for (int one = 0; one < 2; one++) {
                const Value *part = &make.values[one ? product->b : product->a];
                if (part->doing == DoAnd && isBits(part->a, ONE) && isTruth(part->b)) truth = part->b; else if (part->doing == DoAnd && isBits(part->b, ONE) && isTruth(part->a)) truth = part->a; else continue;
                way = one ? product->a : product->b;
                break;
            }
            if (truth >= 0 && make.values[way].doing == DoSubtract && make.values[way].b == from) return apply3(DoChoose, truth, make.values[way].a, from);
        }
        break;
    case DoSubtract: if (isBits(b, 0)) return a; if (isBits(a, 0)) return apply3(DoNegate, b, make.zero, make.zero); break;
    case DoMultiply: if (isNone(a) || isNone(b)) return make.zero; if (isBits(a, ONE)) return b; if (isBits(b, ONE)) return a; break;
    case DoDivide: if (isBits(a, 0)) return make.zero; if (isConstant(b) && vb->constant.f != 0) return apply3(DoMultiply, a, constantFloat(1 / vb->constant.f), make.zero); break;
    case DoNegate: if (va->doing == DoNegate) return va->a; break;
    case DoLeast: case DoMost: case DoLeastWhole: case DoMostWhole:
        if (a == b) return a;
        for (int side = 0; side < 2 && doing <= DoMost; side++) { // between two that leave only one: clamp(x, 1.0, 1.0)
            int limit = side ? a : b, other = side ? b : a;
            const Value *inner = &make.values[other];
            if (!isConstant(limit) || inner->doing != (doing == DoLeast ? DoMost : DoLeast) || !(isConstant(inner->a) || isConstant(inner->b))) continue;
            float outer = make.values[limit].constant.f, from = make.values[isConstant(inner->a) ? inner->a : inner->b].constant.f;
            if (doing == DoLeast ? from >= outer : from <= outer) return limit;
        }
        break;
    case DoPower: if (isConstant(b) && vb->constant.f == 2) return apply3(DoMultiply, a, a, make.zero); if (isBits(b, ONE)) return a; break;
    case DoAddWhole: if (isBits(a, 0)) return b; if (isBits(b, 0)) return a; break;
    case DoSubtractWhole: if (isBits(b, 0)) return a; break;
    case DoMultiplyWhole: if (isBits(a, 0) || isBits(b, 0)) return make.zero; if (isBits(a, 1)) return b; if (isBits(b, 1)) return a; break;
    case DoAnd: if (a == b || isBits(b, ALL)) return a; if (isBits(a, ALL)) return b; if (isBits(a, 0) || isBits(b, 0)) return make.zero; break;
    case DoOr: if (a == b || isBits(b, 0)) return a; if (isBits(a, 0)) return b; if (isBits(a, ALL) || isBits(b, ALL)) return make.yes; break;
    case DoNot: if (va->doing == DoNot) return va->a; break;
    case DoChoose:
        if (b == c) return b;
        if (isConstant(a)) return va->constant.u ? b : c;
        if (isBits(b, ALL) && isBits(c, 0)) return a;
        if (va->doing == DoNot) return apply3(DoChoose, va->a, c, b);
        break;
    case DoAcross: case DoDown: if (va->isSame) return make.zero; break;
    default: break;
    }
    if (doing == DoAdd || doing == DoMultiply || doing == DoAnd || doing == DoOr || doing == DoAddWhole || doing == DoMultiplyWhole || doing == DoEqual || doing == DoEqualWhole) if (a > b) { int swap = a; a = b; b = swap; }
    return valueLike((Value){ .doing = (uint16_t)doing, .isSame = va->isSame && vb->isSame && vc->isSame, .a = a, .b = b, .c = c });
}
static int apply(Doing doing, int a, int b) { return apply3(doing, a, b, make.zero); }
static int apply1(Doing doing, int a) { return apply3(doing, a, make.zero, make.zero); }
static int choose(int condition, int yes, int no) { return apply3(DoChoose, condition, yes, no); }
static int isNot(int value) { return apply1(DoNot, value); }

static int uniform(int slot, enum BasicKind kind) { int value = valueLike((Value){ .doing = DoUniform, .isSame = 1, .extra = slot }); return kind == KindTruth ? apply(DoDifferentWhole, value, make.zero) : value; }
static int input(int slot) { return valueLike((Value){ .doing = DoInput, .extra = slot }); }
#define SPECIAL 100000              // slots of what a program gets without asking: the place on the picture (4), whether it is a front (1), the place on a point (2), the number of the corner and of the copy

static int converted(int value, enum BasicKind from, enum BasicKind to) {
    if (from == to || to == KindVoid) return value;
    if (from == KindTruth) return apply(DoAnd, value, to == KindFloat ? make.one : constant(1));
    if (to == KindTruth) return from == KindFloat ? apply(DoDifferent, value, make.zero) : apply(DoDifferentWhole, value, make.zero);
    if (from == KindFloat) return apply1(to == KindWhole ? DoToWhole : DoToUnsigned, value);
    if (to == KindFloat) return apply1(from == KindWhole ? DoFromWhole : DoFromUnsigned, value);
    return value;
}

// MARK: - Variables, and which way is gone

static Result resultOf(Type type) { int size = sizeOf(type); Result result = { type, take((size_t)(size > 0 ? size : 1) * sizeof(int)) }; for (int index = 0; index < size; index++) result.v[index] = make.zero; return result; }
static Result nothing(void) { return resultOf(floatType); }

static int addNow(int size) {
    if (size < 0 || size > SIZE_LIMIT || make.nowCount + size > SIZE_LIMIT * 4) { fail("a variable is too large", NULL); return 0; }
    if (make.nowCount + size > make.nowRoom) {
        make.nowRoom = (make.nowCount + size) * 2 + 256;
        int *now = realloc(make.now, (size_t)make.nowRoom * sizeof *now);
        if (!now) { fail("there is no memory for it", NULL); return 0; }
        make.now = now;
    }
    for (int index = 0; index < size; index++) make.now[make.nowCount + index] = make.zero;
    make.nowCount += size;
    return make.nowCount - size;
}

static Variable *addVariable(const char *name, Type type, const int *values) {
    Variable *variable = take(sizeof *variable);
    int size = sizeOf(type), at = addNow(size);
    if (values && !make.problem) for (int index = 0; index < size; index++) make.now[at + index] = values[index];
    *variable = (Variable){ .name = name, .type = type, .held = HeldHere, .at = at, .next = make.variables };
    return make.variables = variable;
}
static Variable *variableNamed(const char *name) { for (Variable *variable = make.variables; variable; variable = variable->next) if (variable->name == name) return variable; return NULL; }

static int *copyNow(void) { int *copy = malloc((size_t)(make.nowCount + 1) * sizeof *copy); if (copy) memcpy(copy, make.now, (size_t)make.nowCount * sizeof *copy); else fail("there is no memory for it", NULL); return copy; }

// What was calculated for some lanes is not known to the others.
static void forgetValues(int from) {
    for (int index = make.valueCount - 1; index >= from; index--) {
        Value *value = &make.values[index];
        if (value->isSame || value->doing == DoHeld || value->doing == DoTexture || value->doing == DoInput || value->doing > DoFinish) continue;
        int *bucket = &make.buckets[1][bucketOf(value)];
        while (*bucket >= 0 && *bucket != index) bucket = &make.values[*bucket].next;       // an input may be in front, which stays known
        if (*bucket == index) *bucket = value->next;
    }
}

typedef struct { int entry, around, active, values; } Branch;
static Branch beginIf(int condition) {
    Branch branch = { .around = make.around, .active = make.active, .values = make.valueCount };
    make.active = apply(DoAnd, make.active, condition);
    branch.entry = addEntry((Entry){ .doing = DoIf, .value = -1, .a = make.active });
    make.around = branch.entry;
    return branch;
}
static void endIf(Branch branch) {
    make.around = branch.around;
    int end = addEntry((Entry){ .doing = DoEnd, .value = -1, .partner = branch.entry });
    if (make.problem) return;
    make.entries[branch.entry].partner = end;
    make.active = branch.active;
    forgetValues(branch.values);
}
// What variables are where some went one way, which left them as in `other`, or the other.
static void joinWays(int condition, const int *yes, const int *no) { for (int index = 0; index < make.nowCount; index++) make.now[index] = yes[index] == no[index] ? yes[index] : choose(condition, yes[index], no[index]); }

static int isLeft(void) { // whether what follows is left out
    int value = make.frame ? make.now[make.frame->returned] : make.zero;
    if (make.loop) value = apply(DoOr, value, make.now[make.loop->broken]);
    for (const Loop *loop = make.loop; loop; loop = loop->outer) if (!loop->isSwitch) { value = apply(DoOr, value, make.now[loop->continued]); break; }
    return value;
}

// MARK: - Reading

static const Token *token(void) { return &make.tokens.list[make.at]; }
static const Token *tokenAfter(int count) { return &make.tokens.list[make.at + count < make.tokens.count ? make.at + count : make.tokens.count - 1]; }
static void next(void) { if (make.at < make.tokens.count - 1) make.at++; }
static int isMark(int mark) { return token()->kind == WordMark && token()->mark == mark && !make.problem; }
static int skipMark(int mark) { if (!isMark(mark)) return 0; next(); return 1; }
static int isWord(const char *word) { return token()->kind == WordName && !make.problem && strcmp(token()->text, word) == 0; }
static int skipWord(const char *word) { if (!isWord(word)) return 0; next(); return 1; }
static void need(int mark) { if (!skipMark(mark)) { char text[2] = { (char)mark, 0 }, wanted[40]; make.line = token()->line; snprintf(wanted, sizeof wanted, "syntax error, wanted %s", text); fail(wanted, token()->text); } }
static const char *needName(void) { const char *name = token()->text; if (token()->kind != WordName) { make.line = token()->line; fail("syntax error, wanted a name", name); return ""; } next(); return name; }

static Tree *tree(enum TreeKind kind, Tree *a, Tree *b) {
    Tree *made = take(sizeof *made);
    *made = (Tree){ .kind = kind, .line = token()->line, .a = a, .b = b, .words = 1 };
    if (a) { made->hasEffect |= a->hasEffect; made->words += a->words; }
    if (b) { made->hasEffect |= b->hasEffect; made->words += b->words; }
    return made;
}

static Tree *readExpression(void);
static Tree *readAssignment(void);

static Function *functionNamed(const char *name) { for (Function *function = make.functions; function; function = function->next) if (function->name == name) return function; return NULL; }

static int isBarrier(const char *name) { return isAmong(name, "barrier memoryBarrier memoryBarrierBuffer memoryBarrierShared memoryBarrierImage memoryBarrierAtomicCounter groupMemoryBarrier"); }
static int isMemoryCall(const char *name) { return make.isLatest && (isBarrier(name) || isAmong(name, "atomicAdd atomicMin atomicMax atomicAnd atomicOr atomicXor atomicExchange atomicCompSwap imageStore")) && !functionNamed(name); }

static Tree *readFirst(void) {
    const Token *word = token();
    Type type;
    if (skipMark('(')) { Tree *made = readExpression(); need(')'); return made; }
    if (word->kind == WordWhole || word->kind == WordUnsigned || word->kind == WordFloat) {
        Tree *made = tree(TreeNumber, NULL, NULL);
        made->type = word->kind == WordFloat ? floatType : vectorOf(word->kind == WordWhole ? KindWhole : KindUnsigned, 1);
        if (word->kind == WordFloat) made->number.f = (float)word->number; else made->number.u = word->number < 4294967296.0 ? (uint32_t)word->number : 0;
        next();
        return made;
    }
    if (word->kind != WordName) { make.line = word->line; fail("syntax error", word->text); return tree(TreeNumber, NULL, NULL); }
    next();
    if (strcmp(word->text, "true") == 0 || strcmp(word->text, "false") == 0) { Tree *made = tree(TreeNumber, NULL, NULL); made->type = truthType; made->number.u = word->text[0] == 't' ? ALL : 0; return made; }
    Tree *made = tree(TreeName, NULL, NULL);
    made->name = word->text;
    if (isMark('(') || (isMark('[') && typeNamed(word->text, &type) && !variableNamed(word->text))) {
        made->kind = TreeCall;
        if (typeNamed(word->text, &type)) { made->isType = 1; made->type = type; }
        else made->hasEffect = functionNamed(word->text) != NULL || isMemoryCall(word->text);
        if (skipMark('[')) { made->isArray = 1; if (!isMark(']')) made->d = readExpression(); need(']'); }
        need('(');
        if (isWord("void") && tokenAfter(1)->mark == ')') next();
        for (Tree **last = &made->a; !isMark(')') && !make.problem; last = &(*last)->next) { *last = readAssignment(); made->hasEffect |= (*last)->hasEffect; made->words += (*last)->words; if (!skipMark(',')) break; }
        need(')');
    }
    return made;
}

static Tree *readPostfix(void) {
    Tree *made = readFirst();
    while (!make.problem) {
        if (skipMark('[')) { Tree *place = readExpression(); need(']'); made = tree(TreeIndex, made, place); }
        else if (skipMark('.')) {
            const char *name = needName();
            if (strcmp(name, "length") == 0 && skipMark('(')) { need(')'); made = tree(TreeLength, made, NULL); } else { made = tree(TreeMember, made, NULL); made->name = name; }
        } else if (isMark(MARK2('+', '+')) || isMark(MARK2('-', '-'))) { int mark = token()->mark; next(); made = tree(TreeAfter, made, NULL); made->mark = mark & 255; made->hasEffect = 1; }
        else break;
    }
    return made;
}

static Tree *readUnary(void);
static Tree *readUnaryIn(void) {
    int mark = token()->kind == WordMark ? token()->mark : 0;
    if (mark == '-' || mark == '+' || mark == '!' || mark == '~' || mark == MARK2('+', '+') || mark == MARK2('-', '-')) {
        next();
        Tree *made = tree(TreeUnary, readUnary(), NULL);
        made->mark = mark;
        if (mark > 255) made->hasEffect = 1;
        return made;
    }
    return readPostfix();
}

static Tree *readUnary(void) {
    if (++make.nested > NESTED_LIMIT) { fail("too much in each other", token()->text); return tree(TreeNumber, NULL, NULL); }
    Tree *made = readUnaryIn();
    make.nested--;
    return made;
}

static Tree *readBinary(int level) {
    Tree *left = readUnary();
    while (!make.problem && token()->kind == WordMark && levelOf(token()->mark) > level) {
        int mark = token()->mark;
        next();
        left = tree(TreeBinary, left, readBinary(levelOf(mark)));
        left->mark = mark;
    }
    return left;
}

static Tree *readAssignment(void) {
    Tree *left = readBinary(0);
    if (skipMark('?')) {
        Tree *yes = readExpression();
        need(':');
        Tree *no = readAssignment(), *made = tree(TreeChoose, left, yes);
        made->c = no; made->hasEffect |= no->hasEffect; made->words += no->words;
        return made;
    }
    int mark = token()->kind == WordMark ? token()->mark : 0, last = mark >> 16 ? mark >> 16 : mark >> 8;
    if (mark == '=' || (last == '=' && !levelOf(mark))) {
        next();
        Tree *made = tree(TreeAssign, left, readAssignment());
        made->mark = mark == '=' ? 0 : mark >> 16 ? mark & 0xFFFF : mark & 255;
        made->hasEffect = 1;
        return made;
    }
    return left;
}
static Tree *readExpression(void) { Tree *left = readAssignment(); while (skipMark(',')) left = tree(TreeComma, left, readAssignment()); return left; }

typedef struct { int isFixed, isUniform, isIn, isOut, isFlat, location, turned, isBuffer, isShared, access, image, packing, binding, size[3]; } Manner;     // turned: as of a member; packing: -1 if nothing is said, like binding; size: of a group, 0 where nothing is said
#define CANNOT_WRITE 1
#define CANNOT_READ 2
enum { Packed140, Packed430, PackedTight };      // how things lie in memory
static const struct { const char *name; int format; enum HolderKind holds; } imageFormats[] = {
    { "rgba32f", 0x8814, HolderFloat }, { "rgba16f", 0x881A, HolderFloat }, { "r32f", 0x822E, HolderFloat }, { "rgba8", 0x8058, HolderFloat }, { "rgba8_snorm", 0x8F97, HolderFloat },
    { "rgba32i", 0x8D82, HolderWhole }, { "rgba16i", 0x8D88, HolderWhole }, { "rgba8i", 0x8D8E, HolderWhole }, { "r32i", 0x8235, HolderWhole },
    { "rgba32ui", 0x8D70, HolderUnsigned }, { "rgba16ui", 0x8D76, HolderUnsigned }, { "rgba8ui", 0x8D7C, HolderUnsigned }, { "r32ui", 0x8236, HolderUnsigned }
};
#define IMAGE_FORMATS (int)(sizeof imageFormats / sizeof imageFormats[0])
static int isSingle(int format) { return format == 0x822E || format == 0x8235 || format == 0x8236; }        // it has one channel, and may be read and written
static int imageNamed(const char *name) { for (int index = 0; index < IMAGE_FORMATS; index++) if (strcmp(imageFormats[index].name, name) == 0) return imageFormats[index].format; return 0; }
static void checkImage(const Manner *manner, Type type, const char *name) {
    int isRight = 0;
    for (int index = 0; index < IMAGE_FORMATS; index++) if (imageFormats[index].format == manner->image) isRight = imageFormats[index].holds == type.holds;
    if (!isRight) fail("an image needs a format that goes with its type", name);
    else if (!isSingle(manner->image) && !manner->access) fail("with this format it has to be readonly or writeonly", name);
    else if (!make.shader->isCompute) fail("only a compute shader can have images here", name);
}

static Manner readManner(void) {
    Manner manner = { .location = -1, .turned = -1, .packing = -1, .binding = -1 };
    while (token()->kind == WordName && !make.problem) {
        const char *word = token()->text;
        if (strcmp(word, "layout") == 0) {
            next();
            need('(');
            while (!isMark(')') && !make.problem) { const char *name = needName(); if (skipMark('=')) {
                int value = (int)token()->number;
                if (token()->kind != WordWhole && token()->kind != WordUnsigned) fail("a number is wanted here", token()->text);
                if (strcmp(name, "location") == 0) manner.location = value;
                else if (strcmp(name, "binding") == 0) manner.binding = value;
                else if (strncmp(name, "local_size_", 11) == 0 && name[11] >= 'x' && name[11] <= 'z') { if (value < 1 || value > GROUP_LARGEST) fail("a group cannot have this size", name); else manner.size[name[11] - 'x'] = value; }
                next();
            } else if (strcmp(name, "std140") == 0) manner.packing = Packed140; else if (strcmp(name, "std430") == 0) manner.packing = Packed430; else if (make.isLatest && imageNamed(name)) manner.image = imageNamed(name); else if (strcmp(name, "row_major") == 0) manner.turned = 1; else if (strcmp(name, "column_major") == 0) manner.turned = 0; skipMark(','); }
            need(')');
            continue;
        }
        if (strcmp(word, "const") == 0) manner.isFixed = 1;
        else if (strcmp(word, "uniform") == 0) manner.isUniform = 1;
        else if (strcmp(word, "in") == 0 || strcmp(word, "attribute") == 0) manner.isIn = 1;
        else if (strcmp(word, "out") == 0) manner.isOut = 1;
        else if (strcmp(word, "inout") == 0) manner.isIn = manner.isOut = 1;
        else if (strcmp(word, "varying") == 0) { if (make.shader->isFragment) manner.isIn = 1; else manner.isOut = 1; }
        else if (strcmp(word, "flat") == 0) manner.isFlat = 1;
        else if (make.isLatest && strcmp(word, "buffer") == 0) manner.isBuffer = 1;
        else if (make.isLatest && strcmp(word, "shared") == 0) manner.isShared = 1;
        else if (make.isLatest && strcmp(word, "readonly") == 0) manner.access |= CANNOT_WRITE;
        else if (make.isLatest && strcmp(word, "writeonly") == 0) manner.access |= CANNOT_READ;
        else if (make.isLatest && isAmong(word, "coherent volatile restrict")) {}
        else if (!isAmong(word, "highp mediump lowp smooth centroid invariant noperspective")) break;
        next();
    }
    return manner;
}

static int constantOf(Tree *size);
static int isTypeNext(void) { Type type; return token()->kind == WordName && (isAmong(token()->text, "const highp mediump lowp struct") || (typeNamed(token()->text, &type) && tokenAfter(1)->mark != '(' && !(tokenAfter(1)->mark == '[' && variableNamed(token()->text)))); }

static Type readType(void);
static const Structure *readMembers(const char *name, int isMemory) {
    Structure *structure = take(sizeof *structure);
    structure->name = name;
    need('{');
    while (!isMark('}') && !make.problem) {
        Manner manner = readManner();
        Type type = readType();
        do {
            Type own = type;
            const char *member = needName();
            if (structure->count && structure->members[structure->count - 1].isOpen) fail("only the last one can be an array without a size", member);
            if (skipMark('[')) { if (isMark(']')) own.count = -1; else own.count = constantOf(readExpression()); need(']'); }
            int isOpen = own.count < 0;
            if (isOpen) { own.count = 1; if (!isMemory) fail("an array needs a size", member); }
            structure->members = growList(structure->members, structure->count, sizeof *structure->members);
            structure->members[structure->count++] = (Member){ member, own, structure->size, manner.turned, manner.access, isOpen, manner.isFlat };
            structure->size += sizeOf(own);
            if (structure->size > SIZE_LIMIT) fail("a structure is too large", name);
        } while (skipMark(','));
        need(';');
    }
    need('}');
    if (!structure->count) fail("a structure needs members", name);
    return structure;
}

static Type readType(void) {
    Type type = floatType;
    if (skipWord("struct")) {
        const char *name = isMark('{') ? "" : needName();
        Structure *structure = (Structure *)readMembers(name, 0);
        structure->next = make.structures;
        make.structures = structure;
        return (Type){ .kind = KindStruct, .structure = structure };
    }
    if (!typeNamed(token()->text, &type)) { make.line = token()->line; fail("undeclared identifier", token()->text); return type; }
    next();
    if (isMark('[')) { next(); type.count = isMark(']') ? -1 : constantOf(readExpression()); need(']'); }
    return type;
}

// Declarations inside of functions: one TreeDeclare for each name; b: how long an array it is, a: what it starts with.
static Tree *readDeclaration(void) {
    Tree *first = NULL, **last = &first;
    Manner manner = readManner();
    Type type = readType();
    while (token()->kind == WordName && !make.problem) {
        Tree *made = tree(TreeDeclare, NULL, NULL);
        made->type = type;
        made->mark = manner.isFixed;
        made->name = needName();
        if (skipMark('[')) { made->isArray = 1; if (!isMark(']')) made->b = readExpression(); need(']'); }
        if (skipMark('=')) { made->a = readAssignment(); made->words += made->a->words; }
        made->hasEffect = 1;
        *last = made;
        last = &made->next;
        if (!skipMark(',')) break;
    }
    need(';');
    return first ? first : tree(TreeBlock, NULL, NULL);
}

static Tree *readStatement(void);
static Tree *readBlock(void) {
    Tree *block = tree(TreeBlock, NULL, NULL), **last = &block->a;
    need('{');
    while (!isMark('}') && !make.problem) {
        *last = readStatement();
        for (; *last; last = &(*last)->next) { block->leaves |= (*last)->leaves; block->words += (*last)->words; }
    }
    need('}');
    return block;
}

static Tree *readStatementIn(void);
static Tree *readStatement(void) {
    if (++make.nested > NESTED_LIMIT) { fail("too much in each other", token()->text); return tree(TreeBlock, NULL, NULL); }
    Tree *made = readStatementIn();
    make.nested--;
    return made;
}
static Tree *readStatementIn(void) {
    if (isMark('{')) return readBlock();
    if (skipMark(';')) return tree(TreeBlock, NULL, NULL);
    if (skipWord("if")) {
        need('(');
        Tree *made = tree(TreeIf, readExpression(), NULL);
        need(')');
        made->b = readStatement();
        if (skipWord("else")) made->c = readStatement();
        made->leaves = made->b->leaves | (made->c ? made->c->leaves : 0);
        made->words += made->b->words + (made->c ? made->c->words : 0);
        return made;
    }
    if (skipWord("for") || isWord("while")) { // a: before all; b: whether it goes on; c: after each turn; d: what is done
        Tree *made = tree(TreeLoop, NULL, NULL);
        if (skipWord("while")) { need('('); made->b = readExpression(); }
        else {
            need('(');
            if (!skipMark(';')) { if (isTypeNext()) made->a = readDeclaration(); else { made->a = tree(TreeAlone, readExpression(), NULL); need(';'); } }
            if (!isMark(';')) made->b = readExpression();
            need(';');
            if (!isMark(')')) made->c = tree(TreeAlone, readExpression(), NULL);
        }
        need(')');
        made->d = readStatement();
        made->leaves = made->d->leaves & LEAVES_FUNCTION;
        made->words += made->d->words + (made->b ? made->b->words : 0) + (made->c ? made->c->words : 0);
        return made;
    }
    if (skipWord("do")) {
        Tree *made = tree(TreeDoLoop, NULL, NULL);
        made->d = readStatement();
        if (!skipWord("while")) fail("syntax error, wanted while", token()->text);
        need('('); made->b = readExpression(); need(')'); need(';');
        made->leaves = made->d->leaves & LEAVES_FUNCTION;
        made->words += made->d->words;
        return made;
    }
    if (skipWord("switch")) {
        need('(');
        Tree *made = tree(TreeSwitch, readExpression(), NULL);
        need(')');
        made->b = readBlock();
        made->leaves = made->b->leaves & ~LEAVES_LOOP;
        made->words += made->b->words;
        return made;
    }
    if (isWord("case") || isWord("default")) { Tree *made = tree(TreeCase, NULL, NULL); if (skipWord("case")) made->a = readExpression(); else next(); need(':'); return made; }
    if (skipWord("return")) { Tree *made = tree(TreeReturn, isMark(';') ? NULL : readExpression(), NULL); need(';'); made->leaves = LEAVES_FUNCTION; return made; }
    if (skipWord("break")) { need(';'); Tree *made = tree(TreeBreak, NULL, NULL); made->leaves = LEAVES_LOOP; return made; }
    if (skipWord("continue")) { need(';'); Tree *made = tree(TreeContinue, NULL, NULL); made->leaves = LEAVES_TURN; return made; }
    if (skipWord("discard")) { need(';'); return tree(TreeDiscard, NULL, NULL); }
    if (skipWord("precision")) { while (!isMark(';') && token()->kind != WordEnd) next(); need(';'); return tree(TreeBlock, NULL, NULL); }
    if (isTypeNext()) return readDeclaration();
    Tree *made = tree(TreeAlone, readExpression(), NULL);
    need(';');
    return made;
}

// MARK: - Places

#define UNKNOWNS 3
typedef struct { const Variable *variable; Type type; int *parts; int unknownCount; struct { int value, step, count; } unknown[UNKNOWNS]; int base, turned, access, isOpen; } Place;     // parts: which numbers of the variable it is, if all that is only known later were 0.
// In memory: `base` is the value of the word where it begins, and parts, once they are wanted, are the words from there on; turned to isOpen as of a member

static Result evaluate(Tree *tree);
static int single(Tree *tree) { Result result = evaluate(tree); if (!isPlain(result.type) || sizeOf(result.type) != 1) { fail("one number is wanted", tree->name); return make.zero; } return result.v[0]; }
static int condition(Tree *tree) { Result result = evaluate(tree); if (result.type.kind != KindTruth || sizeOf(result.type) != 1) { fail("boolean expression expected", tree->name); return make.zero; } return result.v[0]; }
static int constantOf(Tree *size) {
    int value = single(size);
    if (make.problem) return 1;
    if (!isConstant(value) || make.values[value].constant.i < 1 || make.values[value].constant.i > SIZE_LIMIT) { fail("array size must be a constant integer expression", size->name); return 1; }
    return make.values[value].constant.i;
}

static const Member *memberNamed(Type type, const char *name) { for (int index = 0; type.kind == KindStruct && !type.count && index < type.structure->count; index++) if (type.structure->members[index].name == name) return &type.structure->members[index]; return NULL; }
static int swizzle(Type type, const char *name, int places[4]) { // how many
    static const char *const sets[] = { "xyzw", "rgba", "stpq" };
    size_t length = strlen(name);
    if (!isPlain(type) || type.columns != 1 || !length || length > 4) return 0;
    for (int set = 0; set < 3; set++) {
        size_t index = 0;
        for (; index < length; index++) { const char *found = strchr(sets[set], name[index]); if (!found || found - sets[set] >= type.rows) break; places[index] = (int)(found - sets[set]); }
        if (index == length) return (int)length;
    }
    return 0;
}
// What is one of a type's parts by number, and how many there are. 0: it has none.
static int partOf(Type type, Type *part, int *count) {
    *part = type;
    if (type.count) { *count = type.count; part->count = 0; return 1; }
    if (!isPlain(type)) return 0;
    if (type.columns > 1) { *count = type.columns; part->columns = 1; return 1; }
    if (type.rows < 2) return 0;
    *count = type.rows;
    part->rows = 1;
    return 1;
}

static int roundedUp(int value, int to);
static int alignmentIn(Type type, int isTurned, int packing);
static int lengthIn(Type type, int isTurned, int packing);
static int strideIn(Type one, int isTurned, int packing);
static void layWords(Type type, int isTurned, int packing, int at, int **to);

static void layParts(Place *place) {
    if (place->parts) return;
    int *to = place->parts = take((size_t)sizeOf(place->type) * sizeof(int) + 1);
    layWords(place->type, place->turned, place->variable->packing, 0, &to);
}
static int shiftedBy(int base, int value, int words) { return apply(DoAddWhole, base, apply(DoMultiplyWhole, value, constantWhole(words))); }
// A member of something in memory. 0: it has none of that name.
static int findMember(Place *place, const char *name) {
    int packing = place->variable->packing, at = 0;
    if (place->type.kind != KindStruct || place->type.count) return 0;
    for (int index = 0; index < place->type.structure->count; index++) {
        const Member *member = &place->type.structure->members[index];
        int turned = member->turned < 0 ? place->turned : member->turned;
        at = roundedUp(at, alignmentIn(member->type, turned, packing));
        if (member->name != name) { at += lengthIn(member->type, turned, packing); continue; }
        place->base = apply(DoAddWhole, place->base, constantWhole(at / 4));
        place->type = member->type; place->turned = turned; place->isOpen = member->isOpen;
        place->access |= member->access;
        return 1;
    }
    return 0;
}

static int findPlace(Tree *tree, Place *place) { // 0: it is not a variable or a part of one
    make.line = tree->line;
    if (tree->kind == TreeName) {
        const Variable *variable = variableNamed(tree->name);
        if (!variable) { fail("undeclared identifier", tree->name); return 0; }
        if (variable->held == HeldMemory) { *place = (Place){ .variable = variable, .type = variable->type, .base = constantWhole(variable->at), .turned = variable->turned, .access = variable->access, .isOpen = variable->isOpen }; return 1; }
        int size = sizeOf(variable->type);
        *place = (Place){ .variable = variable, .type = variable->type, .parts = take((size_t)size * sizeof(int) + 1) };
        for (int index = 0; index < size; index++) place->parts[index] = index;
        return 1;
    }
    if (tree->kind == TreeMember) {
        int places[4];
        if (!findPlace(tree->a, place)) return 0;
        if (place->variable->held == HeldMemory) { if (findMember(place, tree->name)) return 1; if (isPlain(place->type)) layParts(place); }
        const Member *member = place->parts ? memberNamed(place->type, tree->name) : NULL;
        if (member) { place->type = member->type; place->parts += member->at; return 1; }
        int count = place->parts ? swizzle(place->type, tree->name, places) : 0;
        if (!count) { fail("no such field", tree->name); return 0; }
        int *parts = take((size_t)count * sizeof *parts);
        for (int index = 0; index < count; index++) parts[index] = place->parts[places[index]];
        place->parts = parts;
        place->type.rows = count;
        return 1;
    }
    if (tree->kind == TreeIndex) {
        Type part;
        int count = 0;
        if (!findPlace(tree->a, place)) return 0;
        if (!partOf(place->type, &part, &count)) { fail("it has no parts with numbers", tree->a->name); return 0; }
        int value = single(tree->b), size = sizeOf(part);
        if (make.problem) return 0;
        if (place->variable->held == HeldMemory && place->type.count) { // the memory's end is the only one it has
            place->base = shiftedBy(place->base, value, strideIn(part, place->turned, place->variable->packing) / 4);
            place->type = part;
            place->isOpen = 0;
            return 1;
        }
        if (place->variable->held == HeldMemory) layParts(place);
        if (isConstant(value)) {
            int index = make.values[value].constant.i;
            place->parts += (index < 0 ? 0 : index >= count ? count - 1 : index) * size;
        } else {
            int step = place->parts[size < sizeOf(place->type) ? size : 0] - place->parts[0];
            for (int index = 1; index < count; index++) if (place->parts[index * size] - place->parts[0] != index * step) { fail("the index has to be constant here", tree->a->name); return 0; }
            if (place->variable->held == HeldMemory) { place->base = shiftedBy(place->base, value, step); place->type = part; return 1; }
            if (place->unknownCount == UNKNOWNS) { fail("too many indices", tree->a->name); return 0; }
            place->unknown[place->unknownCount].value = value;
            place->unknown[place->unknownCount].step = step;
            place->unknown[place->unknownCount++].count = count;
        }
        place->type = part;
        return 1;
    }
    return 0;
}

static int readNumber(const Variable *variable, int part) {
    if (variable->held == HeldUniform) return uniform(variable->at + part, kindAt(variable->type, part));
    if (variable->held == HeldInput) return input(variable->at + part);
    return make.now[variable->at + part];
}

// Goes through all places it may be: `conditions` has for each whether it is that one.
static int unknownPlaces(const Place *place, int **shifts, int **conditions) {
    int all = 1;
    for (int index = 0; index < place->unknownCount; index++) all *= place->unknown[index].count;
    if (all > CHOICE_LIMIT) { fail("the index has to be constant here", place->variable->name); return 0; }
    *shifts = take((size_t)all * sizeof(int));
    *conditions = take((size_t)all * sizeof(int));
    for (int one = 0; one < all; one++) {
        int rest = one, is = make.yes, shift = 0;
        for (int index = 0; index < place->unknownCount; index++) {
            int number = rest % place->unknown[index].count;
            rest /= place->unknown[index].count;
            is = apply(DoAnd, is, apply(DoEqualWhole, place->unknown[index].value, constantWhole(number)));
            shift += number * place->unknown[index].step;
        }
        (*shifts)[one] = shift;
        (*conditions)[one] = is;
    }
    return all;
}

static Result readPlace(Place *place) {
    Result result = resultOf(place->type);
    if (place->variable->held == HeldMemory) {
        if (place->isOpen || place->access & CANNOT_READ) { fail(place->isOpen ? "an array without a size can only be used one by one" : "it is writeonly", place->variable->name); return result; }
        layParts(place);
        for (int index = 0; index < sizeOf(place->type) && !make.problem; index++) {
            result.v[index] = addDone(DoLoad, apply(DoAddWhole, place->base, constantWhole(place->parts[index])), make.zero, make.zero, make.zero, place->variable->memory);
            if (kindAt(place->type, index) == KindTruth) result.v[index] = apply(DoDifferentWhole, result.v[index], make.zero);
        }
        return result;
    }
    int size = sizeOf(place->type), *shifts, *conditions;
    if (!place->unknownCount) { for (int index = 0; index < size; index++) result.v[index] = readNumber(place->variable, place->parts[index]); return result; }
    if (place->type.kind == KindSampler) { fail("the index of a sampler has to be constant", place->variable->name); return result; }
    if (place->variable->held == HeldUniform) {
        int way = make.zero, reach = 1;
        for (int index = 0; index < place->unknownCount; index++) {
            int inside = apply(DoMostWhole, make.zero, apply(DoLeastWhole, place->unknown[index].value, constantWhole(place->unknown[index].count - 1)));
            way = apply(DoAddWhole, way, apply(DoMultiplyWhole, inside, constantWhole(place->unknown[index].step)));
            reach += (place->unknown[index].count - 1) * place->unknown[index].step;
        }
        if (make.problem) return result;
        for (int index = 0; index < size; index++) {
            result.v[index] = valueLike((Value){ .doing = DoUniformAt, .isSame = make.values[way].isSame, .a = way, .c = reach, .extra = place->variable->at + place->parts[index] });
            if (kindAt(place->variable->type, place->parts[index]) == KindTruth) result.v[index] = apply(DoDifferentWhole, result.v[index], make.zero);
        }
        return result;
    }
    int all = unknownPlaces(place, &shifts, &conditions);
    for (int index = 0; index < size; index++) for (int one = 0; one < all; one++) {
        int value = readNumber(place->variable, place->parts[index] + shifts[one]);
        result.v[index] = one ? choose(conditions[one], value, result.v[index]) : value;
    }
    return result;
}

static void noteWritten(const Place *place) { if (place->variable->memory < SHADER_STORAGES) make.shader->storages[place->variable->memory].isWritten = 1; }
static void writePlace(Place *place, Result from) {
    int size = sizeOf(place->type), *shifts, *conditions;
    if (make.problem) return;
    if (place->variable->held == HeldMemory && (place->isOpen || place->access & CANNOT_WRITE)) { fail(place->isOpen ? "an array without a size can only be used one by one" : "it is readonly", place->variable->name); return; }
    if ((place->variable->held != HeldHere && place->variable->held != HeldMemory) || place->variable->isFixed) { fail("l-value required, it can't be modified", place->variable->name); return; }
    if (sizeOf(from.type) != size || from.type.kind != place->type.kind || from.type.structure != place->type.structure) {
        if (sizeOf(from.type) == size && isPlain(from.type) && isPlain(place->type) && from.type.kind == KindWhole && place->type.kind == KindFloat) for (int index = 0; index < size; index++) from.v[index] = converted(from.v[index], KindWhole, KindFloat);
        else { fail("cannot convert between these types", place->variable->name); return; }
    }
    if (place->variable->held == HeldMemory) {
        layParts(place);
        noteWritten(place);
        for (int index = 0; index < size && !make.problem; index++) addDone(DoStore, apply(DoAddWhole, place->base, constantWhole(place->parts[index])), kindAt(place->type, index) == KindTruth ? apply(DoAnd, from.v[index], constant(1)) : from.v[index], make.active, make.zero, place->variable->memory);
        return;
    }
    if (!place->unknownCount) { for (int index = 0; index < size; index++) make.now[place->variable->at + place->parts[index]] = from.v[index]; return; }
    int all = unknownPlaces(place, &shifts, &conditions);
    for (int one = 0; one < all; one++) for (int index = 0; index < size; index++) {
        int *number = &make.now[place->variable->at + place->parts[index] + shifts[one]], value = choose(conditions[one], from.v[index], *number);
        make.now[place->variable->at + place->parts[index] + shifts[one]] = value;
    }
}

// MARK: - Calculating

static int isMatrix(Type type) { return type.columns > 1; }
static int dot(const int *a, int stepA, const int *b, int stepB, int count) {
    int sum = apply(DoMultiply, a[0], b[0]);
    for (int index = 1; index < count; index++) sum = apply(DoAdd, sum, apply(DoMultiply, a[index * stepA], b[index * stepB]));
    return sum;
}

static Doing doingFor(int mark, enum BasicKind kind) {
    int isFloat = kind == KindFloat, isSigned = kind == KindWhole;
    switch (mark) {
    case '+': return isFloat ? DoAdd : DoAddWhole;
    case '-': return isFloat ? DoSubtract : DoSubtractWhole;
    case '*': return isFloat ? DoMultiply : DoMultiplyWhole;
    case '/': return isFloat ? DoDivide : isSigned ? DoDivideWhole : DoDivideUnsigned;
    case '%': return isSigned ? DoRestWhole : DoRestUnsigned;
    case '&': return DoAnd;
    case '|': return DoOr;
    case '^': return DoXor;
    case MARK2('<', '<'): return DoLeft;
    case MARK2('>', '>'): return isSigned ? DoRightWhole : DoRightUnsigned;
    case '<': return isFloat ? DoLess : isSigned ? DoLessWhole : DoLessUnsigned;
    default: return isFloat ? DoLessEqual : isSigned ? DoLessEqualWhole : DoLessEqualUnsigned;     // <=
    }
}

static int equal(Result a, Result b) {
    int all = make.yes, size = sizeOf(a.type);
    for (int index = 0; index < size; index++) all = apply(DoAnd, all, apply(kindAt(a.type, index) == KindFloat ? DoEqual : DoEqualWhole, a.v[index], b.v[index]));
    return all;
}

static Result calculateTwo(int mark, Result a, Result b) {
    if (make.problem) return nothing();
    if (mark == MARK2('=', '=') || mark == MARK2('!', '=')) {
        Result result = resultOf(truthType);
        if (isPlain(a.type) && isPlain(b.type) && a.type.kind == KindWhole && b.type.kind == KindFloat && sizeOf(a.type) == 1) { a.v[0] = converted(a.v[0], KindWhole, KindFloat); a.type = floatType; }
        if (isPlain(a.type) && isPlain(b.type) && b.type.kind == KindWhole && a.type.kind == KindFloat && sizeOf(b.type) == 1) { b.v[0] = converted(b.v[0], KindWhole, KindFloat); b.type = floatType; }
        if (!isSameType(a.type, b.type)) { fail("wrong operand types", "=="); return result; }
        result.v[0] = equal(a, b);
        if (mark != MARK2('=', '=')) result.v[0] = isNot(result.v[0]);
        return result;
    }
    if (!isPlain(a.type) || !isPlain(b.type) || a.type.kind == KindTruth || b.type.kind == KindTruth) { fail("wrong operand types", "operator"); return nothing(); }
    int isShift = mark == MARK2('<', '<') || mark == MARK2('>', '>');
    if (a.type.kind != b.type.kind && !isShift) { // whole numbers among others become like them
        Result *one = a.type.kind == KindFloat ? &b : &a;
        if (a.type.kind != KindFloat && b.type.kind != KindFloat) { fail("wrong operand types, int and uint", "operator"); return nothing(); }
        Result other = resultOf(one->type);
        for (int index = 0; index < sizeOf(one->type); index++) other.v[index] = converted(one->v[index], one->type.kind, KindFloat);
        other.type.kind = KindFloat;
        *one = other;
    }
    if (mark == '*' && (isMatrix(a.type) || isMatrix(b.type)) && sizeOf(a.type) > 1 && sizeOf(b.type) > 1) {
        int ownRows = isMatrix(a.type) ? a.type.rows : 1, inner = isMatrix(a.type) ? a.type.columns : a.type.rows, columns = b.type.columns;    // a vector at the left is a row
        if (inner != b.type.rows) { fail("wrong operand types, sizes of matrices", "*"); return nothing(); }
        Result result = resultOf((Type){ .kind = KindFloat, .rows = isMatrix(a.type) ? ownRows : columns, .columns = isMatrix(a.type) ? columns : 1 });
        for (int column = 0; column < columns; column++) for (int row = 0; row < ownRows; row++) result.v[column * ownRows + row] = dot(a.v + row, ownRows, b.v + column * inner, 1, inner);
        return result;
    }
    int sizeA = sizeOf(a.type), sizeB = sizeOf(b.type), size = sizeA > sizeB ? sizeA : sizeB, swaps = mark == '>' || mark == MARK2('>', '='), isCompared = swaps || mark == '<' || mark == MARK2('<', '=');
    if ((sizeA != sizeB && sizeA != 1 && sizeB != 1) || (sizeA == sizeB && a.type.rows != b.type.rows) || (isCompared && size != 1)) { fail("wrong operand types, sizes", "operator"); return nothing(); }
    Result result = resultOf(isCompared ? truthType : sizeA >= sizeB ? a.type : b.type);
    Doing doing = doingFor(swaps ? mark == '>' ? '<' : MARK2('<', '=') : mark, a.type.kind);
    for (int index = 0; index < size; index++) { int x = a.v[sizeA == 1 ? 0 : index], y = b.v[sizeB == 1 ? 0 : index]; result.v[index] = swaps ? apply(doing, y, x) : apply(doing, x, y); }
    return result;
}

static Result construct(Tree *tree) {
    Type type = tree->type;
    int given = 0, room = 0, *numbers = NULL, count = 0;
    Result one = { 0 };
    if (tree->isArray) { for (Tree *value = tree->a; value; value = value->next) given++; type.count = tree->d ? constantOf(tree->d) : given; if (given != type.count) fail("not as many values as the array is long", tree->name); }
    int size = sizeOf(type), isPiled = type.count || type.kind == KindStruct;
    for (Tree *value = tree->a; value && !make.problem; value = value->next, count++) {
        one = evaluate(value);
        int own = sizeOf(one.type);
        numbers = numbers ? numbers : take((size_t)(size + 32) * sizeof *numbers);
        for (int index = 0; index < own && room < size + 16; index++, room++) numbers[room] = isPiled ? isPlain(one.type) && kindAt(type, room) != one.type.kind && kindAt(type, room) == KindFloat ? converted(one.v[index], one.type.kind, KindFloat) : one.v[index] : converted(one.v[index], one.type.kind, type.kind);
    }
    Result result = resultOf(type);
    if (make.problem || !numbers) { fail("constructor needs values", tree->name); return result; }
    if (!isPiled && count == 1 && sizeOf(one.type) == 1) { // the same everywhere, or on the diagonal
        for (int index = 0; index < size; index++) result.v[index] = !isMatrix(type) || index % (type.rows + 1) == 0 ? numbers[0] : make.zero;
        if (isMatrix(type)) for (int column = 0; column < type.columns; column++) for (int row = 0; row < type.rows; row++) result.v[column * type.rows + row] = row == column ? numbers[0] : make.zero;
        return result;
    }
    if (isMatrix(type) && count == 1 && isMatrix(one.type)) {
        for (int column = 0; column < type.columns; column++) for (int row = 0; row < type.rows; row++) result.v[column * type.rows + row] = column < one.type.columns && row < one.type.rows ? one.v[column * one.type.rows + row] : row == column ? make.one : make.zero;
        return result;
    }
    if (room < size || (isPiled && room != size)) { fail("not enough data provided for construction", tree->name); return result; }
    memcpy(result.v, numbers, (size_t)size * sizeof *numbers);
    return result;
}

// MARK: - Functions everybody has

static int length2(const Result *a) { return dot(a->v, 1, a->v, 1, sizeOf(a->type)); }
static int minor(const int *m, int size, int skippedRow, int skippedColumn);
static int determinantOf(const int *m, int size) {
    if (size == 1) return m[0];
    if (size == 2) return apply(DoSubtract, apply(DoMultiply, m[0], m[3]), apply(DoMultiply, m[2], m[1]));
    int sum = make.zero;
    for (int column = 0; column < size; column++) { int part = apply(DoMultiply, m[column * size], minor(m, size, 0, column)); sum = apply(column & 1 ? DoSubtract : DoAdd, sum, part); }
    return sum;
}
static int minor(const int *m, int size, int skippedRow, int skippedColumn) {
    int rest[9], count = 0;
    for (int column = 0; column < size; column++) for (int row = 0; row < size; row++) if (column != skippedColumn && row != skippedRow) rest[count++] = m[column * size + row];
    return determinantOf(rest, size - 1);
}

static int isTextureName(const char *name) { return strncmp(name, "texture", 7) == 0 || strncmp(name, "texelFetch", 10) == 0 || strncmp(name, "shadow2D", 8) == 0; }

static Result lookUp(const char *name, const Result *in, int count) {
    if (count < 2 || in[0].type.kind != KindSampler) { if (count < 1 || in[0].type.kind != KindSampler) { fail("no matching overloaded function found", name); return nothing(); } }
    Type sampler = in[0].type;
    if (sampler.isImage) { fail("no matching overloaded function found", name); return nothing(); }
    int hasLevel = strstr(name, "Lod") != NULL, hasSlopes = strstr(name, "Grad") != NULL, isDivided = strstr(name, "Proj") != NULL, hasOffset = strstr(name, "Offset") != NULL, isTexel = strncmp(name, "texel", 5) == 0, isSize = strcmp(name, "textureSize") == 0;
    int wide = sampler.shape == SamplerFlat ? 2 : 3, next = 2;
    make.looks = growList(make.looks, make.lookCount, sizeof *make.looks);
    int number = make.lookCount++;
    Look look = { .use = { .slot = make.values[in[0].v[0]].extra, .shape = sampler.shape, .isShadow = sampler.isShadow, .isWhole = sampler.holds != HolderFloat }, .level = -1 };
    look.use.kind = isSize ? LookSize : isTexel ? LookTexel : hasLevel ? LookAt : hasSlopes ? LookSlopes : make.shader->isFragment ? LookUsual : LookAt;
    for (int index = 0; index < 4; index++) look.place[index] = look.made[index] = -1;
    for (int index = 0; index < 6; index++) look.slopes[index] = -1;
    for (int index = 0; index < 3; index++) look.offset[index] = -1;
    if (isSize) { look.level = count > 1 ? in[1].v[0] : make.zero; }
    else {
        int size = count > 1 ? sizeOf(in[1].type) : 0;
        if (size < wide + (sampler.isShadow && !(sampler.shape == SamplerCube)) || !isPlain(in[1].type) || (in[1].type.kind == KindFloat) == isTexel) { fail("no matching overloaded function found", name); return nothing(); }
        for (int index = 0; index < wide; index++) look.place[index] = isDivided ? apply(DoDivide, in[1].v[index], in[1].v[size - 1]) : in[1].v[index];
        if (sampler.isShadow) look.place[3] = isDivided ? apply(DoDivide, in[1].v[wide], in[1].v[size - 1]) : in[1].v[wide < size ? wide : size - 1];
        if (hasLevel || isTexel) { if (count > next) look.level = in[next++].v[0]; }
        if (hasSlopes) { for (int which = 0; which < 2 && next < count; which++, next++) for (int index = 0; index < sizeOf(in[next].type) && index < 3; index++) look.slopes[which * 3 + index] = in[next].v[index]; }
        if (hasOffset && next < count) { for (int index = 0; index < sizeOf(in[next].type) && index < 3; index++) look.offset[index] = in[next].v[index]; next++; }
        if (look.use.kind == LookUsual && next < count) { look.level = in[next].v[0]; look.use.hasBias = 1; }
        if (look.level < 0 && look.use.kind != LookUsual) look.level = make.zero;
        if (look.use.kind == LookUsual) make.shader->hasSlopes = 1;
    }
    Result result = resultOf(isSize ? vectorOf(KindWhole, wide - (sampler.shape == SamplerCube)) : sampler.isShadow ? floatType : vectorOf(sampler.holds == HolderFloat ? KindFloat : sampler.holds == HolderWhole ? KindWhole : KindUnsigned, 4));
    int entry = addEntry((Entry){ .doing = DoTexture, .value = -1, .a = number });
    for (int index = 0; index < sizeOf(result.type); index++) { result.v[index] = look.made[index] = addValue((Value){ .doing = DoTexture, .extra = number }); make.values[look.made[index]].entry = entry; }
    make.looks[number] = look;
    if (strncmp(name, "shadow2D", 8) == 0) { Result four = resultOf(vectorOf(KindFloat, 4)); four.v[0] = four.v[1] = four.v[2] = result.v[0]; four.v[3] = make.one; return four; }
    return result;
}

// What 3.10 has besides, made of what there was before.
static int swapped(int value, uint32_t mask, int by) { return apply(DoOr, apply(DoAnd, apply(DoRightUnsigned, value, constantWhole(by)), constant(mask)), apply(DoLeft, apply(DoAnd, value, constant(mask)), constantWhole(by))); }
static int countBits(int value) {
    int half = apply(DoSubtractWhole, value, apply(DoAnd, apply(DoRightUnsigned, value, constant(1)), constant(0x55555555)));
    int four = apply(DoAddWhole, apply(DoAnd, half, constant(0x33333333)), apply(DoAnd, apply(DoRightUnsigned, half, constant(2)), constant(0x33333333)));
    int eight = apply(DoAnd, apply(DoAddWhole, four, apply(DoRightUnsigned, four, constant(4))), constant(0x0F0F0F0F));
    return apply(DoRightUnsigned, apply(DoMultiplyWhole, eight, constant(0x01010101)), constant(24));
}
static Result callBits(const char *name, const Result *in, int count) {
    int size = sizeOf(in[0].type), isSigned = in[0].type.kind == KindWhole, isWhole = isSigned || in[0].type.kind == KindUnsigned;
    Result result = resultOf(in[0].type);
    if (strcmp(name, "ldexp") == 0 && count == 2 && !isWhole && in[1].type.kind == KindWhole && sizeOf(in[1].type) == size) { for (int part = 0; part < size; part++) result.v[part] = apply(DoMultiply, in[0].v[part], apply1(DoExponential2, apply1(DoFromWhole, in[1].v[part]))); return result; }
    if (strstr(name, "4x8")) {
        int hasSign = strstr(name, "Snorm") != NULL, isPacked = name[0] == 'p';
        double most = hasSign ? 127 : 255;
        if (count != 1 || (isPacked ? in[0].type.kind != KindFloat || size != 4 : in[0].type.kind != KindUnsigned || size != 1)) { fail("no matching overloaded function found", name); return nothing(); }
        result = resultOf(isPacked ? vectorOf(KindUnsigned, 1) : vectorOf(KindFloat, 4));
        for (int part = 0; part < 4; part++) {
            if (isPacked) result.v[0] = apply(DoOr, result.v[0], apply(DoLeft, apply(DoAnd, apply1(DoToWhole, apply1(DoRound, apply(DoMultiply, apply(DoLeast, apply(DoMost, in[0].v[part], constantFloat(hasSign ? -1 : 0)), make.one), constantFloat(most)))), constant(255)), constantWhole(part * 8)));
            else result.v[part] = apply(DoMost, apply(DoMultiply, apply1(DoFromWhole, hasSign ? apply(DoRightWhole, apply(DoLeft, in[0].v[0], constantWhole(24 - part * 8)), constant(24)) : apply(DoAnd, apply(DoRightUnsigned, in[0].v[0], constantWhole(part * 8)), constant(255))), constantFloat(1 / most)), constantFloat(-1));
        }
        return result;
    }
    int isExtract = strcmp(name, "bitfieldExtract") == 0, isInsert = strcmp(name, "bitfieldInsert") == 0, wanted = isExtract ? 3 : isInsert ? 4 : 1, isLow = strcmp(name, "findLSB") == 0, isHigh = strcmp(name, "findMSB") == 0;
    if (!isWhole || count != wanted || (isInsert && !isSameType(in[0].type, in[1].type)) || (wanted > 1 && (sizeOf(in[count - 1].type) != 1 || sizeOf(in[count - 2].type) != 1 || in[count - 1].type.kind != KindWhole || in[count - 2].type.kind != KindWhole))) { fail("no matching overloaded function found", name); return nothing(); }
    if (isLow || isHigh || strcmp(name, "bitCount") == 0) result.type.kind = KindWhole;
    for (int part = 0; part < size; part++) {
        int value = in[0].v[part];
        if (wanted > 1) {
            int offset = in[count - 2].v[0], bits = in[count - 1].v[0], all = constantWhole(32);
            if (isExtract) { int moved = apply(DoLeft, value, apply(DoSubtractWhole, apply(DoSubtractWhole, all, bits), offset)); result.v[part] = choose(apply(DoEqualWhole, bits, make.zero), make.zero, apply(isSigned ? DoRightWhole : DoRightUnsigned, moved, apply(DoSubtractWhole, all, bits))); continue; }
            int mask = choose(apply(DoEqualWhole, bits, all), make.yes, apply(DoLeft, apply(DoSubtractWhole, apply(DoLeft, constant(1), bits), constant(1)), offset));
            result.v[part] = apply(DoOr, apply(DoAnd, mask, apply(DoLeft, in[1].v[part], offset)), apply(DoAnd, isNot(mask), value));
        } else if (isLow) result.v[part] = choose(apply(DoEqualWhole, value, make.zero), make.yes, countBits(apply(DoSubtractWhole, apply(DoAnd, value, apply1(DoNegateWhole, value)), constant(1))));
        else if (isHigh) {
            if (isSigned) value = apply(DoXor, value, apply(DoRightWhole, value, constant(31)));
            for (int by = 1; by < 32; by *= 2) value = apply(DoOr, value, apply(DoRightUnsigned, value, constantWhole(by)));
            result.v[part] = apply(DoSubtractWhole, countBits(value), constant(1));
        } else if (name[0] == 'b' && name[3] == 'C') result.v[part] = countBits(value);
        else { value = swapped(swapped(swapped(value, 0x55555555, 1), 0x33333333, 2), 0x0F0F0F0F, 4); result.v[part] = apply(DoOr, apply(DoRightUnsigned, swapped(value, 0x00FF00FF, 8), constant(16)), apply(DoLeft, swapped(value, 0x00FF00FF, 8), constant(16))); }
    }
    return result;
}

// imageLoad, imageStore and imageSize. What goes there is made to fit its format before.
static Result useImage(const char *name, const Result *in, int count) {
    int isStore = strcmp(name, "imageStore") == 0, isSize = strcmp(name, "imageSize") == 0;
    Type image = in[0].type;
    int wide = image.shape == SamplerFlat ? 2 : 3;
    enum BasicKind kind = image.holds == HolderFloat ? KindFloat : image.holds == HolderWhole ? KindWhole : KindUnsigned;
    if (count != 1 + !isSize + isStore || image.kind != KindSampler || !image.isImage || image.count || (!isSize && !isSameType(in[1].type, vectorOf(KindWhole, wide))) || (isStore && !isSameType(in[2].type, vectorOf(kind, 4)))) { fail("no matching overloaded function found", name); return nothing(); }
    int slot = make.values[in[0].v[0]].extra;
    const ShaderField *field = make.shader->uniforms;
    while (field && (slot < field->slot || slot >= field->slot + field->count * field->rows * field->columns)) field = field->next;
    if (!field || field->access & (isStore ? CANNOT_WRITE : isSize ? 0 : CANNOT_READ)) { fail(isStore ? "it is readonly" : "it is writeonly", name); return nothing(); }
    make.looks = growList(make.looks, make.lookCount, sizeof *make.looks);
    int number = make.lookCount++, format = field->image, isSmall = format == 0x8D8E || format == 0x8D7C, isShort = format == 0x8D88 || format == 0x8D76;
    Look look = { .use = { .slot = slot, .shape = image.shape, .isWhole = kind != KindFloat, .kind = isStore ? LookPut : isSize ? LookImageSize : LookImage, .format = format }, .level = isStore ? make.active : -1 };
    for (int index = 0; index < 4; index++) { look.place[index] = !isSize && index < wide ? in[1].v[index] : -1; look.made[index] = -1; }
    for (int index = 0; index < 3; index++) look.offset[index] = -1;
    for (int index = 0; index < 6; index++) {
        look.slopes[index] = -1;
        if (!isStore || index > 3) continue;
        int value = in[2].v[index];
        if (isSingle(format) && index) value = index < 3 ? make.zero : kind == KindFloat ? make.one : constant(1);
        else if (format == 0x8F97) value = apply(DoMultiply, apply1(DoRound, apply(DoMultiply, apply(DoLeast, apply(DoMost, value, constantFloat(-1)), make.one), constantFloat(127))), constantFloat(1 / 127.0));
        else if (isSmall || isShort) { int by = constantWhole(isSmall ? 24 : 16); value = apply(kind == KindWhole ? DoRightWhole : DoRightUnsigned, apply(DoLeft, value, by), by); }
        look.slopes[index] = value;
    }
    Result result = isStore ? resultOf(voidType) : resultOf(isSize ? vectorOf(KindWhole, wide - (image.shape == SamplerCube)) : vectorOf(kind, 4));
    int entry = addEntry((Entry){ .doing = DoTexture, .value = -1, .a = number });
    for (int index = 0; index < (isStore ? 1 : sizeOf(result.type)); index++) { look.made[index] = addValue((Value){ .doing = DoTexture, .extra = number }); if (!isStore) result.v[index] = look.made[index]; make.values[look.made[index]].entry = entry; }
    make.looks[number] = look;
    return result;
}

static int mixed(int a, int b, int share) { return apply(DoAdd, a, apply(DoMultiply, share, apply(DoSubtract, b, a))); }

static Result callUsual(const char *name, Result *in, int count) {
    static const struct { const char *name; Doing doing, forWhole, forUnsigned; int inputs; } each[] = {
        { "sin", DoSine, 0, 0, 1 }, { "cos", DoCosine, 0, 0, 1 }, { "tan", DoTangent, 0, 0, 1 }, { "asin", DoArcSine, 0, 0, 1 }, { "acos", DoArcCosine, 0, 0, 1 }, { "sinh", DoSineH, 0, 0, 1 }, { "cosh", DoCosineH, 0, 0, 1 }, { "tanh", DoTangentH, 0, 0, 1 },
        { "asinh", DoArcSineH, 0, 0, 1 }, { "acosh", DoArcCosineH, 0, 0, 1 }, { "atanh", DoArcTangentH, 0, 0, 1 }, { "pow", DoPower, 0, 0, 2 }, { "exp", DoExponential, 0, 0, 1 }, { "log", DoLogarithm, 0, 0, 1 }, { "exp2", DoExponential2, 0, 0, 1 }, { "log2", DoLogarithm2, 0, 0, 1 },
        { "sqrt", DoRoot, 0, 0, 1 }, { "inversesqrt", DoInverseRoot, 0, 0, 1 }, { "abs", DoAbsolute, DoAbsoluteWhole, 0, 1 }, { "sign", DoSign, DoSignWhole, 0, 1 }, { "floor", DoFloor, 0, 0, 1 }, { "trunc", DoTruncate, 0, 0, 1 }, { "round", DoRound, 0, 0, 1 }, { "roundEven", DoRound, 0, 0, 1 },
        { "ceil", DoCeiling, 0, 0, 1 }, { "fract", DoFraction, 0, 0, 1 }, { "mod", DoModulo, 0, 0, 2 }, { "min", DoLeast, DoLeastWhole, DoLeastUnsigned, 2 }, { "max", DoMost, DoMostWhole, DoMostUnsigned, 2 }, { "dFdx", DoAcross, 0, 0, 1 }, { "dFdy", DoDown, 0, 0, 1 },
        { "lessThan", DoLess, DoLessWhole, DoLessUnsigned, 2 }, { "lessThanEqual", DoLessEqual, DoLessEqualWhole, DoLessEqualUnsigned, 2 }, { "equal", DoEqual, DoEqualWhole, DoEqualWhole, 2 }, { "notEqual", DoDifferent, DoDifferentWhole, DoDifferentWhole, 2 }, { "isnan", DoIsNan, 0, 0, 1 }, { "isinf", DoIsInfinite, 0, 0, 1 }
    };
    #define IS(word) (strcmp(name, word) == 0)
    if (isTextureName(name)) return lookUp(name, in, count);
    for (int index = 0; index < count; index++) if (!isPlain(in[index].type)) { fail("no matching overloaded function found", name); return nothing(); }
    if (!count) { fail("no matching overloaded function found", name); return nothing(); }
    int size = sizeOf(in[0].type);
    int isGreater = IS("greaterThan"), isGreaterEqual = IS("greaterThanEqual");
    if ((isGreater || isGreaterEqual) && count == 2) { Result swap = in[0]; in[0] = in[1]; in[1] = swap; name = isGreater ? "lessThan" : "lessThanEqual"; }
    for (size_t index = 0; index < sizeof each / sizeof each[0]; index++) if (IS(each[index].name)) {
        enum BasicKind kind = in[0].type.kind;
        if (kind == KindWhole && !each[index].forWhole) { for (int one = 0; one < count; one++) { for (int part = 0; part < sizeOf(in[one].type); part++) in[one].v[part] = converted(in[one].v[part], in[one].type.kind, KindFloat); in[one].type.kind = KindFloat; } kind = KindFloat; }
        Doing doing = kind == KindFloat ? each[index].doing : kind == KindUnsigned ? each[index].forUnsigned : each[index].forWhole;
        if (count != each[index].inputs || !doing || (count == 2 && in[0].type.kind != in[1].type.kind)) break;
        int other = count == 2 ? sizeOf(in[1].type) : 1;
        if (count == 2 && other != 1 && other != size) break;
        Result result = resultOf(in[0].type);
        if (isAmong(each[index].name, "lessThan lessThanEqual equal notEqual isnan isinf")) result.type.kind = KindTruth;
        if (doing == DoAcross || doing == DoDown) make.shader->hasSlopes = 1;
        if ((doing == DoAcross || doing == DoDown) && make.shader->isCompute) { fail("there are no neighbours here", name); return nothing(); }
        for (int part = 0; part < size; part++) {
            int a = in[0].v[part];
            if (doing == DoAcross || doing == DoDown) result.v[part] = make.values[a].isSame ? make.zero : valueLike((Value){ .doing = (uint16_t)doing, .a = a });
            else result.v[part] = apply(doing, a, count == 2 ? in[1].v[other == 1 ? 0 : part] : make.zero);
        }
        return result;
    }
    Result result = resultOf(in[0].type), one = resultOf(floatType);
    int hasTwo = count == 2 && sizeOf(in[1].type) == size, hasThree = count == 3;
    #define OF(which, part) (in[which].v[sizeOf(in[which].type) == 1 ? 0 : (part)])
    if (IS("radians") || IS("degrees")) { for (int part = 0; part < size; part++) result.v[part] = apply(DoMultiply, in[0].v[part], constantFloat(IS("radians") ? M_PI / 180 : 180 / M_PI)); return result; }
    if (IS("atan")) { for (int part = 0; part < size; part++) result.v[part] = count == 1 ? apply1(DoArcTangent, in[0].v[part]) : apply(DoArcTangent2, in[0].v[part], OF(1, part)); return result; }
    if (IS("fwidth")) { make.shader->hasSlopes = 1; for (int part = 0; part < size; part++) { int a = in[0].v[part]; if (!make.values[a].isSame) result.v[part] = apply(DoAdd, apply1(DoAbsolute, valueLike((Value){ .doing = DoAcross, .a = a })), apply1(DoAbsolute, valueLike((Value){ .doing = DoDown, .a = a }))); } return result; }
    if (IS("clamp") && hasThree) {
        enum BasicKind kind = in[0].type.kind;
        Doing most = kind == KindFloat ? DoMost : kind == KindWhole ? DoMostWhole : DoMostUnsigned, least = kind == KindFloat ? DoLeast : kind == KindWhole ? DoLeastWhole : DoLeastUnsigned;
        for (int which = 1; which < 3; which++) for (int part = 0; part < sizeOf(in[which].type); part++) in[which].v[part] = converted(in[which].v[part], in[which].type.kind, kind);
        for (int part = 0; part < size; part++) result.v[part] = apply(least, apply(most, in[0].v[part], OF(1, part)), OF(2, part));
        return result;
    }
    if (IS("mix") && hasThree) {
        if (in[2].type.kind == KindTruth) { for (int part = 0; part < size; part++) result.v[part] = choose(OF(2, part), OF(1, part), in[0].v[part]); return result; }
        for (int part = 0; part < size; part++) result.v[part] = mixed(in[0].v[part], OF(1, part), OF(2, part));
        return result;
    }
    if (IS("step") && count == 2) { result = resultOf(in[1].type); for (int part = 0; part < sizeOf(in[1].type); part++) result.v[part] = apply(DoAnd, apply(DoLessEqual, OF(0, part), in[1].v[part]), make.one); return result; }
    if (IS("smoothstep") && hasThree) {
        result = resultOf(in[2].type);
        for (int part = 0; part < sizeOf(in[2].type); part++) {
            int t = apply(DoLeast, apply(DoMost, apply(DoDivide, apply(DoSubtract, in[2].v[part], OF(0, part)), apply(DoSubtract, OF(1, part), OF(0, part))), make.zero), make.one);
            result.v[part] = apply(DoMultiply, apply(DoMultiply, t, t), apply(DoSubtract, constantFloat(3), apply(DoAdd, t, t)));
        }
        return result;
    }
    if (IS("dot") && hasTwo) { one.v[0] = dot(in[0].v, 1, in[1].v, 1, size); return one; }
    if (IS("length")) { one.v[0] = apply1(DoRoot, length2(&in[0])); return one; }
    if (IS("distance") && hasTwo) { Result way = calculateTwo('-', in[0], in[1]); one.v[0] = apply1(DoRoot, length2(&way)); return one; }
    if (IS("normalize")) { int less = apply1(DoInverseRoot, length2(&in[0])); for (int part = 0; part < size; part++) result.v[part] = apply(DoMultiply, in[0].v[part], less); return result; }
    if (IS("cross") && hasTwo && size == 3) { for (int part = 0; part < 3; part++) { int next = (part + 1) % 3, last = (part + 2) % 3; result.v[part] = apply(DoSubtract, apply(DoMultiply, in[0].v[next], in[1].v[last]), apply(DoMultiply, in[0].v[last], in[1].v[next])); } return result; }
    if (IS("reflect") && hasTwo) { int twice = dot(in[1].v, 1, in[0].v, 1, size); twice = apply(DoAdd, twice, twice); for (int part = 0; part < size; part++) result.v[part] = apply(DoSubtract, in[0].v[part], apply(DoMultiply, twice, in[1].v[part])); return result; }
    if (IS("refract") && hasThree) {
        int along = dot(in[1].v, 1, in[0].v, 1, size), eta = in[2].v[0], k = apply(DoSubtract, make.one, apply(DoMultiply, apply(DoMultiply, eta, eta), apply(DoSubtract, make.one, apply(DoMultiply, along, along)))), share = apply(DoAdd, apply(DoMultiply, eta, along), apply1(DoRoot, k)), isSeen = apply(DoLessEqual, make.zero, k);
        for (int part = 0; part < size; part++) result.v[part] = choose(isSeen, apply(DoSubtract, apply(DoMultiply, eta, in[0].v[part]), apply(DoMultiply, share, in[1].v[part])), make.zero);
        return result;
    }
    if (IS("faceforward") && hasThree) { int isBack = apply(DoLess, dot(in[2].v, 1, in[1].v, 1, size), make.zero); for (int part = 0; part < size; part++) result.v[part] = choose(isBack, in[0].v[part], apply1(DoNegate, in[0].v[part])); return result; }
    if (IS("any") || IS("all")) { int all = in[0].v[0]; for (int part = 1; part < size; part++) all = apply(name[1] == 'n' ? DoOr : DoAnd, all, in[0].v[part]); one.type = truthType; one.v[0] = all; return one; }
    if (IS("not")) { for (int part = 0; part < size; part++) result.v[part] = isNot(in[0].v[part]); return result; }
    if (IS("matrixCompMult") && hasTwo) { for (int part = 0; part < size; part++) result.v[part] = apply(DoMultiply, in[0].v[part], in[1].v[part]); return result; }
    if (IS("outerProduct") && count == 2) { result = resultOf((Type){ .kind = KindFloat, .rows = size, .columns = sizeOf(in[1].type) }); for (int column = 0; column < sizeOf(in[1].type); column++) for (int row = 0; row < size; row++) result.v[column * size + row] = apply(DoMultiply, in[0].v[row], in[1].v[column]); return result; }
    int rows = in[0].type.rows, columns = in[0].type.columns;
    if (IS("transpose")) { result.type.rows = columns; result.type.columns = rows; for (int column = 0; column < columns; column++) for (int row = 0; row < rows; row++) result.v[row * columns + column] = in[0].v[column * rows + row]; return result; }
    if (IS("determinant") && rows == columns) { one.v[0] = determinantOf(in[0].v, rows); return one; }
    if (IS("inverse") && rows == columns && rows > 1) {
        int less = apply(DoDivide, make.one, determinantOf(in[0].v, rows));
        for (int column = 0; column < rows; column++) for (int row = 0; row < rows; row++) { int part = apply(DoMultiply, minor(in[0].v, rows, column, row), less); result.v[column * rows + row] = (row + column) & 1 ? apply1(DoNegate, part) : part; }
        return result;
    }
    if (IS("floatBitsToInt") || IS("floatBitsToUint")) { memcpy(result.v, in[0].v, (size_t)size * sizeof *result.v); result.type.kind = name[11] == 'I' ? KindWhole : KindUnsigned; return result; }
    if (IS("intBitsToFloat") || IS("uintBitsToFloat")) { memcpy(result.v, in[0].v, (size_t)size * sizeof *result.v); result.type.kind = KindFloat; return result; }
    if (IS("packHalf2x16") && size == 2) { one.type.kind = KindUnsigned; one.v[0] = apply(DoPackHalf, in[0].v[0], in[0].v[1]); return one; }
    if (IS("unpackHalf2x16")) { result = resultOf(vectorOf(KindFloat, 2)); result.v[0] = apply1(DoUnpackLow, in[0].v[0]); result.v[1] = apply1(DoUnpackHigh, in[0].v[0]); return result; }
    if ((IS("packUnorm2x16") || IS("packSnorm2x16")) && size == 2) {
        int isSigned = name[4] == 'S', parts[2];
        for (int part = 0; part < 2; part++) parts[part] = apply(DoAnd, apply1(DoToWhole, apply1(DoRound, apply(DoMultiply, apply(DoLeast, apply(DoMost, in[0].v[part], constantFloat(isSigned ? -1 : 0)), make.one), constantFloat(isSigned ? 32767 : 65535)))), constant(0xFFFF));
        one.type.kind = KindUnsigned;
        one.v[0] = apply(DoOr, parts[0], apply(DoLeft, parts[1], constant(16)));
        return one;
    }
    if (IS("unpackUnorm2x16") || IS("unpackSnorm2x16")) {
        int isSigned = name[6] == 'S';
        result = resultOf(vectorOf(KindFloat, 2));
        for (int part = 0; part < 2; part++) {
            int bits = isSigned ? apply(DoRightWhole, part ? in[0].v[0] : apply(DoLeft, in[0].v[0], constant(16)), constant(16)) : apply(DoAnd, part ? apply(DoRightUnsigned, in[0].v[0], constant(16)) : in[0].v[0], constant(0xFFFF));
            result.v[part] = apply(DoMost, apply(DoMultiply, apply1(DoFromWhole, bits), constantFloat(isSigned ? 1 / 32767.0 : 1 / 65535.0)), constantFloat(-1));
        }
        return result;
    }
    if (make.isLatest && isAmong(name, "bitCount findLSB findMSB bitfieldReverse bitfieldExtract bitfieldInsert packUnorm4x8 packSnorm4x8 unpackUnorm4x8 unpackSnorm4x8 ldexp")) return callBits(name, in, count);
    fail("no matching overloaded function found", name);
    return nothing();
}

// MARK: - Expressions

static void doList(Tree *statement);

// What waits for others, or changes a number of memory in one step.
static Result callMemory(Tree *tree) {
    static const struct { const char *name; enum AtomicKind forWhole, forUnsigned; } kinds[] = { { "atomicAdd", AtomicAdd, AtomicAdd }, { "atomicMin", AtomicLeastWhole, AtomicLeastUnsigned }, { "atomicMax", AtomicMostWhole, AtomicMostUnsigned }, { "atomicAnd", AtomicAnd, AtomicAnd },
        { "atomicOr", AtomicOr, AtomicOr }, { "atomicXor", AtomicXor, AtomicXor }, { "atomicExchange", AtomicExchange, AtomicExchange }, { "atomicCompSwap", AtomicSwapIf, AtomicSwapIf } };
    Result result = resultOf(voidType);
    make.line = tree->line;
    if (isBarrier(tree->name)) {
        if (tree->a || !make.shader->isCompute) { fail("no matching overloaded function found", tree->name); return result; }
        addDone(DoBarrier, make.zero, make.zero, make.zero, make.zero, strcmp(tree->name, "barrier") != 0);
        return result;
    }
    Place place;
    int count = 0, values[2] = { make.zero, make.zero }, which = 0;
    while (strcmp(kinds[which].name, tree->name) != 0) which++;
    if (!tree->a || !findPlace(tree->a, &place) || place.variable->held != HeldMemory) { fail("it needs something in a buffer or of a group", tree->name); return nothing(); }
    if (!isPlain(place.type) || sizeOf(place.type) != 1 || (place.type.kind != KindWhole && place.type.kind != KindUnsigned) || place.access) { fail("no matching overloaded function found", tree->name); return nothing(); }
    for (Tree *value = tree->a->next; value; value = value->next, count++) {
        Result own = evaluate(value);
        if (count == 2 || !isSameType(own.type, place.type)) { fail("no matching overloaded function found", tree->name); return nothing(); }
        values[count] = own.v[0];
    }
    enum AtomicKind kind = place.type.kind == KindWhole ? kinds[which].forWhole : kinds[which].forUnsigned;
    if (count != 1 + (kind == AtomicSwapIf)) { fail("no matching overloaded function found", tree->name); return nothing(); }
    layParts(&place);
    noteWritten(&place);
    result = resultOf(place.type);
    result.v[0] = addDone(DoAtomic, apply(DoAddWhole, place.base, constantWhole(place.parts[0])), values[count - 1], make.active, count == 2 ? values[0] : make.zero, place.variable->memory | (int32_t)kind << 8);
    return result;
}

static Result floated(Result from) {
    if (!isPlain(from.type) || (from.type.kind != KindWhole && from.type.kind != KindUnsigned)) return from;
    Result made = resultOf(from.type);
    made.type.kind = KindFloat;
    for (int index = 0; index < sizeOf(from.type); index++) made.v[index] = converted(from.v[index], from.type.kind, KindFloat);
    return made;
}

static Result call(Tree *tree) {
    Result in[32];
    Tree *given[32];
    int count = 0;
    if (tree->isType) return construct(tree);
    int isImage = make.isLatest && isAmong(tree->name, "imageLoad imageStore imageSize") && !functionNamed(tree->name);
    if (isMemoryCall(tree->name) && !isImage) return callMemory(tree);
    for (Tree *value = tree->a; value && !make.problem; value = value->next) { if (count == 32) { fail("too many inputs", tree->name); break; } given[count] = value; in[count++] = evaluate(value); }
    if (make.problem) return nothing();
    if (isImage) { make.line = tree->line; if (!count) { fail("no matching overloaded function found", tree->name); return nothing(); } return useImage(tree->name, in, count); }
    int isKnown = 0;
    Function *found = NULL;
    for (Function *function = make.functions; function && !found; function = function->next) {
        if (function->name != tree->name) continue;
        isKnown = 1;
        int index = 0, isRight = function->inputCount == count;
        for (const Input *input = function->inputs; input && isRight; input = input->next, index++) isRight = isSameType(input->type, in[index].type);
        if (isRight && (function->body || !found)) found = function;
        if (found && !found->body) found = NULL;
    }
    // On the desktop whole numbers become others where those are wanted.
    for (Function *function = make.functions; make.isDesktop && isKnown && function && !found; function = function->next) {
        if (function->name != tree->name || !function->body || function->inputCount != count) continue;
        int index = 0, isRight = 1;
        for (const Input *input = function->inputs; input && isRight; input = input->next, index++) isRight = isSameType(input->type, in[index].type) || (!input->isOut && input->type.kind == KindFloat && isSameType(input->type, floated(in[index]).type));
        if (!isRight) continue;
        found = function;
        index = 0;
        for (const Input *input = function->inputs; input; input = input->next, index++) if (input->type.kind == KindFloat) in[index] = floated(in[index]);
    }
    if (make.isDesktop && !isKnown && count && !isAmong(tree->name, "texelFetch texelFetchOffset textureSize")) {
        int hasFloat = in[0].type.kind == KindSampler;
        for (int index = 0; index < count; index++) hasFloat |= in[index].type.kind == KindFloat;
        for (int index = 0; index < count && hasFloat; index++) if (in[0].type.kind != KindSampler || sizeOf(in[index].type) == 1) in[index] = floated(in[index]);
    }
    make.line = tree->line;
    if (!isKnown && strcmp(tree->name, "modf") == 0 && count == 2 && in[0].type.kind == KindFloat && isSameType(in[0].type, in[1].type)) { // the only one that also gives something in another way
        Place whole;
        Result parts = resultOf(in[0].type), rest = resultOf(in[0].type);
        for (int part = 0; part < sizeOf(in[0].type); part++) { parts.v[part] = apply1(DoTruncate, in[0].v[part]); rest.v[part] = apply(DoSubtract, in[0].v[part], parts.v[part]); }
        if (findPlace(given[1], &whole)) writePlace(&whole, parts); else fail("l-value required", tree->name);
        return rest;
    }
    if (!found) { if (isKnown) { fail("no matching overloaded function found", tree->name); return nothing(); } return callUsual(tree->name, in, count); }
    if (found->isBusy || make.depth >= CALL_LIMIT) { fail("recursive function call", tree->name); return nothing(); }
    // Its own variables are above those everybody sees.
    Variable *seen = make.variables;
    Frame frame, *outer = make.frame;
    Loop *loop = make.loop;
    int before = make.nowCount, index = 0;
    Place places[32];
    for (const Input *input = found->inputs; input; input = input->next, index++) if (input->isOut && !findPlace(given[index], &places[index])) { fail("l-value required", tree->name); return nothing(); }
    make.variables = make.globals;
    frame.type = found->type;
    frame.returned = addNow(1);
    frame.result = addNow(sizeOf(found->type));
    Variable *first[32];
    index = 0;
    for (const Input *input = found->inputs; input; input = input->next, index++) first[index] = addVariable(input->name, input->type, input->isIn || !input->isOut ? in[index].v : NULL);
    make.frame = &frame;
    make.loop = NULL;
    make.depth++;
    found->isBusy = 1;
    doList(found->body->a);
    found->isBusy = 0;
    make.depth--;
    make.frame = outer;
    make.loop = loop;
    make.variables = seen;
    Result result = resultOf(found->type);
    if (make.problem) return result;
    for (int part = 0; part < sizeOf(found->type); part++) result.v[part] = make.now[frame.result + part];
    index = 0;
    for (const Input *input = found->inputs; input; input = input->next, index++) if (input->isOut) { Result out = { input->type, take((size_t)sizeOf(input->type) * sizeof(int)) }; memcpy(out.v, make.now + first[index]->at, (size_t)sizeOf(input->type) * sizeof(int)); writePlace(&places[index], out); }
    make.nowCount = before;
    return result;
}

// Something that is only done where `asked` holds, if it changes anything.
static Result evaluateIf(Tree *tree, int asked) {
    if (!tree->hasEffect) return evaluate(tree);
    int *before = copyNow();
    Branch branch = beginIf(asked);
    Result result = evaluate(tree);
    endIf(branch);
    int *after = copyNow();
    if (!make.problem) joinWays(asked, after, before);
    free(before);
    free(after);
    return result;
}

static Result evaluate(Tree *tree) {
    Result result;
    if (make.problem) return nothing();
    make.line = tree->line;
    switch (tree->kind) {
    case TreeNumber: result = resultOf(tree->type); result.v[0] = constant(tree->number.u); return result;
    case TreeName: { Place place; return findPlace(tree, &place) ? readPlace(&place) : nothing(); }
    case TreeCall: return call(tree);
    case TreeMember: case TreeIndex: {
        const Tree *root = tree;
        while (root->kind == TreeMember || root->kind == TreeIndex) root = root->a;
        if (root->kind == TreeName) { Place place; return findPlace(tree, &place) ? readPlace(&place) : nothing(); }
        // Of something that is in no variable: as if it were in one.
        Result whole = evaluate(tree->a);
        if (make.problem) return nothing();
        Variable *before = make.variables, *held = addVariable(named("(it)"), whole.type, whole.v);
        Tree name = { .kind = TreeName, .line = tree->line, .name = held->name }, part = *tree;
        part.a = &name;
        Place place;
        // What is inside the brackets does not see it.
        result = findPlace(&part, &place) ? readPlace(&place) : nothing();
        make.variables = before;
        make.nowCount -= sizeOf(whole.type);
        return result;
    }
    case TreeLength: {
        const Tree *root = tree->a;
        while (root->kind == TreeMember || root->kind == TreeIndex) root = root->a;
        const Variable *variable = root->kind == TreeName ? variableNamed(root->name) : NULL;
        if (variable && variable->held == HeldMemory) { // without reading it
            Place place;
            result = resultOf(wholeType);
            if (!findPlace(tree->a, &place)) return result;
            if (!place.type.count) fail("only arrays have a length", tree->name);
            result.v[0] = constantWhole(place.type.count);
            if (!place.isOpen) return result;
            Type one = place.type;
            one.count = 0;
            int left = apply(DoMostWhole, apply(DoSubtractWhole, addDone(DoWordCount, make.zero, make.zero, make.zero, make.zero, variable->memory), place.base), make.zero);
            result.v[0] = apply(DoDivideWhole, left, constantWhole(strideIn(one, place.turned, variable->packing) / 4));
            return result;
        }
        result = resultOf(wholeType); Result whole = evaluate(tree->a); if (!whole.type.count) fail("only arrays have a length", tree->name); result.v[0] = constantWhole(whole.type.count); return result; }
    case TreeUnary: {
        if (tree->mark > 255) {
            Place place;
            if (!findPlace(tree->a, &place)) { fail("l-value required", "++"); return nothing(); }
            Result one = resultOf(vectorOf(place.type.kind, 1));
            one.v[0] = place.type.kind == KindFloat ? make.one : constant(1);
            result = calculateTwo(tree->mark & 255, readPlace(&place), one);
            writePlace(&place, result);
            return result;
        }
        result = evaluate(tree->a);
        if (!isPlain(result.type) || (result.type.kind == KindTruth) != (tree->mark == '!')) { fail("wrong operand type", "unary operator"); return nothing(); }
        Result changed = resultOf(result.type);
        for (int index = 0; index < sizeOf(result.type); index++) changed.v[index] = tree->mark == '+' ? result.v[index] : apply1(tree->mark == '-' ? result.type.kind == KindFloat ? DoNegate : DoNegateWhole : DoNot, result.v[index]);
        return changed;
    }
    case TreeAfter: {
        Place place;
        if (!findPlace(tree->a, &place)) { fail("l-value required", "++"); return nothing(); }
        Result one = resultOf(vectorOf(place.type.kind, 1));
        one.v[0] = place.type.kind == KindFloat ? make.one : constant(1);
        result = readPlace(&place);
        writePlace(&place, calculateTwo(tree->mark, result, one));
        return result;
    }
    case TreeBinary: {
        int isAnd = tree->mark == MARK2('&', '&'), isOr = tree->mark == MARK2('|', '|');
        if (isAnd || isOr || tree->mark == MARK2('^', '^')) {
            result = resultOf(truthType);
            int left = condition(tree->a);
            if (make.problem) return result;
            if ((isAnd && isBits(left, 0)) || (isOr && isBits(left, ALL))) { result.v[0] = left; return result; }
            Result right = isAnd || isOr ? evaluateIf(tree->b, isAnd ? left : isNot(left)) : evaluate(tree->b);
            if (right.type.kind != KindTruth || sizeOf(right.type) != 1) { fail("boolean expression expected", "&&"); return result; }
            result.v[0] = apply(isAnd ? DoAnd : isOr ? DoOr : DoXor, left, right.v[0]);
            return result;
        }
        Result left = evaluate(tree->a), right = evaluate(tree->b);
        make.line = tree->line;
        return calculateTwo(tree->mark, left, right);
    }
    case TreeAssign: {
        Place place;
        result = evaluate(tree->b);
        if (make.problem) return result;
        if (!findPlace(tree->a, &place)) { fail("l-value required", "="); return nothing(); }
        if (tree->mark) result = calculateTwo(tree->mark, readPlace(&place), result);
        make.line = tree->line;
        writePlace(&place, result);
        return result;
    }
    case TreeChoose: {
        int asked = condition(tree->a);
        if (make.problem) return nothing();
        if (isConstant(asked)) return evaluate(make.values[asked].constant.u ? tree->b : tree->c);
        Result yes = evaluateIf(tree->b, asked), no = evaluateIf(tree->c, isNot(asked));
        if (make.problem) return nothing();
        if (make.isDesktop && yes.type.kind != no.type.kind) { yes = floated(yes); no = floated(no); }
        if (sizeOf(yes.type) != sizeOf(no.type) || yes.type.kind != no.type.kind) { fail("both sides have to be of one type", "?:"); return nothing(); }
        result = resultOf(yes.type);
        for (int index = 0; index < sizeOf(yes.type); index++) result.v[index] = choose(asked, yes.v[index], no.v[index]);
        return result;
    }
    case TreeComma: evaluate(tree->a); return evaluate(tree->b);
    default: fail("syntax error", tree->name); return nothing();
    }
}

// MARK: - Statements

static void doStatement(Tree *statement);

static void declare(Tree *tree) {
    Type type = tree->type;
    make.line = tree->line;
    Result start = { 0 };
    if (tree->b) type.count = constantOf(tree->b);
    if (tree->a) start = evaluate(tree->a);
    if (make.problem) return;
    if (tree->a && ((tree->isArray && !tree->b) || type.count < 0)) type.count = start.type.count;
    if (type.kind == KindVoid || type.kind == KindSampler || type.count < 0) { fail("it cannot be declared so", tree->name); return; }
    if (tree->a && !isSameType(start.type, type)) {
        if (isPlain(type) && isPlain(start.type) && start.type.kind == KindWhole && type.kind == KindFloat && sizeOf(type) == sizeOf(start.type)) start.v[0] = converted(start.v[0], KindWhole, KindFloat);
        else { fail("cannot convert between these types", tree->name); return; }
    }
    addVariable(tree->name, type, tree->a ? start.v : NULL)->isFixed = tree->mark;
}

static void doIn(Tree *statement) { // with variables of its own
    Variable *seen = make.variables;
    int before = make.nowCount;
    doStatement(statement);
    make.variables = seen;
    make.nowCount = before;
}

// Does something where a condition holds, and something else where not.
static void doIf(int asked, void (*yes)(void *), void (*no)(void *), void *what) {
    if (make.problem) return;
    if (isConstant(asked)) { if (make.values[asked].constant.u) yes(what); else if (no) no(what); return; }
    int *before = copyNow(), count = make.nowCount;
    Variable *seen = make.variables;
    Branch branch = beginIf(asked);
    yes(what);
    endIf(branch);
    make.variables = seen;
    make.nowCount = count;      // what was declared in there is gone
    int *after = copyNow();
    if (!make.problem) memcpy(make.now, before, (size_t)make.nowCount * sizeof *before);
    if (no && !make.problem) {
        branch = beginIf(isNot(asked));
        no(what);
        endIf(branch);
        make.variables = seen;
        make.nowCount = count;
        free(before);
        before = copyNow();
    }
    if (!make.problem) joinWays(asked, after, before);
    free(before);
    free(after);
}

static void doYes(void *tree) { doIn(((Tree *)tree)->b); }
static void doNo(void *tree) { if (((Tree *)tree)->c) doIn(((Tree *)tree)->c); }
static void doRest(void *tree) { doList(tree); }

static void doList(Tree *statement) {
    for (; statement && !make.problem; statement = statement->next) {
        doStatement(statement);
        if (!statement->leaves || !statement->next || make.problem) continue;
        int left = isLeft();
        if (isBits(left, ALL)) return;
        if (isBits(left, 0)) continue;
        doIf(isNot(left), doRest, NULL, statement->next);
        return;
    }
}

static int changes(const Tree *tree, const char *name) { // whether a variable of that name may be changed in there
    for (; tree; tree = tree->next) {
        if (tree->kind == TreeAssign || tree->kind == TreeAfter || (tree->kind == TreeUnary && tree->mark > 255)) { const Tree *root = tree->a; while (root->kind == TreeMember || root->kind == TreeIndex) root = root->a; if (root->name == name) return 1; }
        if (tree->kind == TreeCall && tree->hasEffect) for (const Tree *value = tree->a; value; value = value->next) if (value->kind == TreeName && value->name == name) return 1;
        if (changes(tree->a, name) || changes(tree->b, name) || changes(tree->c, name) || changes(tree->d, name)) return 1;
    }
    return 0;
}

// How many turns a loop takes, if that is known and it can be written out. -1: it cannot.
static int turnsOf(Tree *loop) {
    if (!loop->a || loop->a->kind != TreeDeclare || loop->a->next || !loop->b || !loop->c || changes(loop->d, loop->a->name)) return -1;
    int *before = copyNow(), turns = 0, values = make.valueCount, entries = make.entryCount;
    for (; turns <= UNROLL_TURNS && !make.problem; turns++) {
        int goes = condition(loop->b);
        if (make.problem || !isConstant(goes)) { turns = -1; break; }
        if (!make.values[goes].constant.u) break;
        evaluate(loop->c->a);
    }
    if (!make.problem) memcpy(make.now, before, (size_t)make.nowCount * sizeof *before);
    free(before);
    forgetValues(values);
    make.entryCount = entries;
    return turns > UNROLL_TURNS || turns * loop->d->words > UNROLL_WORDS ? -1 : turns;
}

static int hasEnded(void) { return apply(DoOr, make.now[make.frame->returned], make.now[make.loop->broken]); }

static void unroll(void *tree) {
    Tree *loop = tree;
    while (!make.problem) {
        int goes = condition(loop->b);
        if (make.problem || !isConstant(goes) || !make.values[goes].constant.u) return;
        make.now[make.loop->continued] = make.zero;
        doIn(loop->d);
        if (make.problem) return;
        make.now[make.loop->continued] = make.zero;
        int ended = hasEnded();
        if (isBits(ended, ALL)) return;
        if (!isBits(ended, 0)) {
            evaluate(loop->c->a);       // nobody sees the number after the loop
            doIf(isNot(ended), unroll, NULL, loop);
            return;
        }
        evaluate(loop->c->a);
    }
}

static void doAfter(void *tree) { evaluate(((Tree *)tree)->c->a); }

static void turnRound(Tree *loop, int isLate) {
    int count = make.nowCount, active = make.active, around = make.around;
    int *start = copyNow(), *held = malloc((size_t)(count + 1) * sizeof *held);
    if (!held) fail("there is no memory for it", NULL);
    else for (int index = 0; index < count; index++) held[index] = -1;
    // What changes in it is only known once it was read; then it is read again.
    for (int again = 1; again && !make.problem;) {
        int values = make.valueCount, entries = make.entryCount;
        again = 0;
        for (int index = 0; index < count; index++) if (held[index] >= 0) {
            make.now[index] = held[index] = addValue((Value){ .doing = DoHeld });
            addEntry((Entry){ .doing = DoCopy, .value = held[index], .a = start[index] });
        }
        int begin = addEntry((Entry){ .doing = DoLoop, .value = -1 });
        make.around = begin;
        int goes = loop->b && !isLate ? condition(loop->b) : make.yes;
        goes = apply(DoAnd, active, apply(DoAnd, goes, isNot(hasEnded())));
        addEntry((Entry){ .doing = DoWhile, .value = -1, .a = goes, .partner = begin });
        make.active = goes;
        make.now[make.loop->continued] = make.zero;
        doIn(loop->d);
        if (make.problem) break;
        make.now[make.loop->continued] = make.zero;
        if (loop->c) doIf(isNot(hasEnded()), doAfter, NULL, loop);
        if (isLate) make.now[make.loop->broken] = apply(DoOr, make.now[make.loop->broken], isNot(condition(loop->b)));
        if (make.problem) break;
        for (int index = 0; index < count; index++) if (held[index] < 0 && make.now[index] != start[index]) { held[index] = 0; again = 1; }
        if (!again) {
            // One may get what another had: those are put aside first.
            int *fresh = malloc((size_t)(count + 1) * sizeof *fresh);
            if (!fresh) { fail("there is no memory for it", NULL); break; }
            for (int index = 0; index < count; index++) {
                fresh[index] = make.now[index];
                if (held[index] < 0 || fresh[index] == held[index] || make.values[fresh[index]].doing != DoHeld) continue;
                int aside = addValue((Value){ .doing = DoCopy, .a = fresh[index] });
                make.values[aside].entry = addEntry((Entry){ .doing = DoAdd, .value = aside });
                fresh[index] = aside;
            }
            for (int index = 0; index < count; index++) if (held[index] >= 0 && fresh[index] != held[index]) addEntry((Entry){ .doing = DoKeep, .value = held[index], .a = fresh[index], .b = goes });
            free(fresh);
            make.around = around;
            int end = addEntry((Entry){ .doing = DoAgain, .value = -1, .partner = begin });
            if (!make.problem) make.entries[begin].partner = end;
            for (int index = 0; index < count; index++) make.now[index] = held[index] >= 0 ? held[index] : start[index];
        } else { make.entryCount = entries; memcpy(make.now, start, (size_t)count * sizeof *start); }
        make.around = around;
        make.active = active;
        forgetValues(values);
    }
    free(start);
    free(held);
}

static void doLoop(Tree *tree) {
    Variable *seen = make.variables;
    int before = make.nowCount;
    Loop loop = { .outer = make.loop };
    if (tree->a) doList(tree->a);
    if (make.problem) return;
    loop.broken = addNow(1);
    loop.continued = addNow(1);
    int turns = tree->kind == TreeLoop ? turnsOf(tree) : -1;
    make.loop = &loop;
    if (turns >= 0) unroll(tree); else turnRound(tree, tree->kind == TreeDoLoop);
    make.loop = loop.outer;
    make.variables = seen;
    make.nowCount = before;
}

typedef struct { Tree *first; } Section;
static void doSection(void *what) {
    Tree *statement = ((Section *)what)->first;
    // Only up to the next label; the list is cut there for as long as this takes.
    Tree *last = statement;
    while (last->next && last->next->kind != TreeCase) last = last->next;
    Tree *rest = last->next;
    last->next = NULL;
    doList(statement);
    last->next = rest;
}
static void doSwitch(Tree *tree) {
    Loop loop = { .isSwitch = 1, .outer = make.loop };
    Variable *seen = make.variables;
    int before = make.nowCount, value = single(tree->a), isNone = make.yes;
    loop.broken = addNow(1);
    int isIn = addNow(1);
    for (Tree *label = tree->b->a; label && !make.problem; label = label->next) if (label->kind == TreeCase && label->a) isNone = apply(DoAnd, isNone, apply(DoDifferentWhole, value, single(label->a)));
    make.loop = &loop;
    for (Tree *statement = tree->b->a; statement && !make.problem;) {
        if (statement->kind == TreeCase) { make.now[isIn] = apply(DoOr, make.now[isIn], statement->a ? apply(DoEqualWhole, value, single(statement->a)) : isNone); statement = statement->next; continue; }
        Section section = { statement };
        doIf(apply(DoAnd, make.now[isIn], isNot(isLeft())), doSection, NULL, &section);
        while (statement && statement->kind != TreeCase) statement = statement->next;
    }
    make.loop = loop.outer;
    make.variables = seen;
    make.nowCount = before;
}

static void doStatement(Tree *statement) {
    if (make.problem) return;
    make.line = statement->line;
    switch (statement->kind) {
    case TreeBlock: { Variable *seen = make.variables; int before = make.nowCount; doList(statement->a); make.variables = seen; make.nowCount = before; break; }
    case TreeDeclare: declare(statement); break;
    case TreeAlone: evaluate(statement->a); break;
    case TreeIf: doIf(condition(statement->a), doYes, statement->c ? doNo : NULL, statement); break;
    case TreeLoop: case TreeDoLoop: doLoop(statement); break;
    case TreeSwitch: doSwitch(statement); break;
    case TreeReturn: {
        int size = sizeOf(make.frame->type);
        if (statement->a) {
            Result result = evaluate(statement->a);
            if (make.problem) return;
            if (!isSameType(result.type, make.frame->type)) { if (isPlain(result.type) && size == 1 && sizeOf(result.type) == 1 && make.frame->type.kind == KindFloat) result.v[0] = converted(result.v[0], result.type.kind, KindFloat); else { fail("function return is not matching type", "return"); return; } }
            for (int index = 0; index < size; index++) make.now[make.frame->result + index] = result.v[index];
        } else if (size) { fail("a value has to be returned", "return"); return; }
        make.now[make.frame->returned] = make.yes;
        break;
    }
    case TreeBreak: if (!make.loop) { fail("break statement only allowed in switch and loops", "break"); return; } make.now[make.loop->broken] = make.yes; break;
    case TreeContinue: {
        const Loop *loop = make.loop;
        while (loop && loop->isSwitch) loop = loop->outer;
        if (!loop) { fail("continue statement only allowed in loops", "continue"); return; }
        make.now[loop->continued] = make.yes;
        break;
    }
    case TreeDiscard: if (make.shader->isCompute) { fail("there is no pixel here", "discard"); return; } make.now[make.discarded] = apply(DoOr, make.now[make.discarded], make.active); break;
    default: fail("syntax error", statement->name); break;
    }
}

// MARK: - What stands outside of functions

static ShaderField *addField(ShaderField **list, const char *name, Type type, int slot, int location, int block, int offset, int stride, int isTurned) {
    ShaderField *field = takeFromPool(make.pool, sizeof *field);
    *field = (ShaderField){ .name = copyToPool(make.pool, name, strlen(name)), .kind = type.kind, .rows = type.kind == KindSampler ? 1 : type.rows, .columns = type.kind == KindSampler ? 1 : type.columns, .count = type.count ? type.count : 1, .isArray = type.count > 0, .shape = type.shape, .holds = type.holds, .isShadow = type.isShadow,
                            .slot = slot, .binding = -1, .location = location, .block = block, .offset = offset, .stride = stride, .isTurned = isTurned };
    while (*list) list = &(*list)->next;
    return *list = field;
}

// How a type lies in a block (std140): on which multiple, and how long it is.
static int alignmentOf(Type type) {
    if (type.kind == KindStruct) { int most = 16; for (int index = 0; index < type.structure->count; index++) { int own = alignmentOf(type.structure->members[index].type); if (own > most) most = own; } return most; }
    return type.count || type.columns > 1 || type.rows > 2 ? 16 : type.rows * 4;
}
static int roundedUp(int value, int to) { return (value + to - 1) / to * to; }
static int lengthInBlock(Type type, int isTurned) {
    if (type.count) { Type one = type; one.count = 0; return type.count * roundedUp(lengthInBlock(one, isTurned), 16); }
    if (type.kind == KindStruct) { int at = 0; for (int index = 0; index < type.structure->count; index++) { const Member *member = &type.structure->members[index]; at = roundedUp(at, alignmentOf(member->type)) + lengthInBlock(member->type, member->turned < 0 ? isTurned : member->turned); } return roundedUp(at, 16); }
    return type.columns > 1 ? (isTurned ? type.rows : type.columns) * 16 : type.rows * 4;
}

// The same for the other ways: in std430 lists and structures are no wider than they have to be, and what a group has together lies word by word.
static int stepIn(Type type, int isTurned, int packing) { int size = isTurned ? type.columns : type.rows; return packing == Packed140 || (packing == Packed430 && size > 2) ? 16 : size * 4; }     // from one column to the next, or row
static int alignmentIn(Type type, int isTurned, int packing) {
    if (packing == Packed140) return alignmentOf(type);
    if (packing == PackedTight) return 4;
    if (type.kind == KindStruct) { int most = 4; for (int index = 0; index < type.structure->count; index++) { const Member *member = &type.structure->members[index]; int own = alignmentIn(member->type, member->turned < 0 ? isTurned : member->turned, packing); if (own > most) most = own; } return most; }
    return type.columns > 1 ? stepIn(type, isTurned, packing) : type.rows > 2 ? 16 : type.rows * 4;
}
static int lengthIn(Type type, int isTurned, int packing) {
    if (packing == Packed140) return lengthInBlock(type, isTurned);
    if (type.count) { Type one = type; one.count = 0; return type.count * strideIn(one, isTurned, packing); }
    if (type.kind == KindStruct) { int at = 0; for (int index = 0; index < type.structure->count; index++) { const Member *member = &type.structure->members[index]; int own = member->turned < 0 ? isTurned : member->turned; at = roundedUp(at, alignmentIn(member->type, own, packing)) + lengthIn(member->type, own, packing); } return roundedUp(at, alignmentIn(type, isTurned, packing)); }
    return type.columns > 1 ? (isTurned ? type.rows : type.columns) * stepIn(type, isTurned, packing) : type.rows * 4;
}
static int strideIn(Type one, int isTurned, int packing) { return roundedUp(lengthIn(one, isTurned, packing), packing == Packed140 ? 16 : alignmentIn(one, isTurned, packing)); }
static void layWords(Type type, int isTurned, int packing, int at, int **to) { // each number of it in its order
    if (type.count) { Type one = type; one.count = 0; int stride = strideIn(one, isTurned, packing); for (int index = 0; index < type.count; index++) layWords(one, isTurned, packing, at + index * stride, to); return; }
    if (type.kind == KindStruct) {
        for (int index = 0; index < type.structure->count; index++) {
            const Member *member = &type.structure->members[index];
            int own = member->turned < 0 ? isTurned : member->turned;
            at = roundedUp(at, alignmentIn(member->type, own, packing));
            layWords(member->type, own, packing, at, to);
            at += lengthIn(member->type, own, packing);
        }
        return;
    }
    int step = type.columns > 1 ? stepIn(type, isTurned, packing) : 0;
    for (int column = 0; column < type.columns; column++) for (int row = 0; row < type.rows; row++) *(*to)++ = (at + (isTurned && step ? row * step + column * 4 : column * step + row * 4)) / 4;
}

// The names pages know the parts of a uniform by.
static void addUniforms(const char *name, Type type, int slot, int block, int offset, int isTurned) {
    if (type.kind != KindStruct) { Type one = type; one.count = 0; addField(&make.shader->uniforms, name, type, slot, -1, block, offset, type.count ? roundedUp(lengthInBlock(one, isTurned), 16) : 0, isTurned && type.columns > 1); return; }
    Type one = type;
    one.count = 0;
    for (int which = 0; which < (type.count ? type.count : 1); which++) {
        int at = offset + which * lengthInBlock(one, isTurned);
        for (int index = 0; index < type.structure->count; index++) {
            const Member *member = &type.structure->members[index];
            int own = member->turned < 0 ? isTurned : member->turned;
            char inside[400];
            if (type.count) snprintf(inside, sizeof inside, "%.180s[%d].%.180s", name, which, member->name); else snprintf(inside, sizeof inside, "%.180s.%.180s", name, member->name);
            at = roundedUp(at, alignmentOf(member->type));
            addUniforms(inside, member->type, slot + which * type.structure->size + member->at, block, at, own);
            at += lengthInBlock(member->type, own);
        }
    }
}

static Variable *addOutside(const char *name, Type type, int held, int at) {
    Variable *variable = take(sizeof *variable);
    *variable = (Variable){ .name = name, .type = type, .held = held, .at = at, .next = make.variables };
    return make.variables = variable;
}

static void addInMemory(const char *name, Type type, int memory, int at, int packing, int turned, int access, int isOpen) {
    Variable *variable = addOutside(name, type, HeldMemory, at);
    variable->memory = memory; variable->packing = packing; variable->turned = turned; variable->access = access; variable->isOpen = isOpen;
}

static void readBlockOfMemory(const Manner *manner) {
    Shader *shader = make.shader;
    const char *title = needName(), *name = NULL;
    int packing = manner->packing < 0 ? make.memoryPacking : manner->packing, isTurned = manner->turned < 0 ? make.isMemoryTurned : manner->turned, at = 0, memory = shader->storageCount;
    Structure *structure = (Structure *)readMembers(title, 1);
    structure->name = "";
    structure->next = make.structures;
    make.structures = structure;
    if (make.problem) return;
    if (token()->kind == WordName) name = needName();
    if (isMark('[')) { fail("lists of buffer blocks are not known", title); return; }
    need(';');
    if (!shader->isCompute) { fail("only a compute shader can have buffer blocks here", title); return; }
    if (memory == SHADER_STORAGES) { fail("too many buffer blocks", title); return; }
    if (name) addInMemory(name, (Type){ .kind = KindStruct, .structure = structure }, memory, 0, packing, isTurned, manner->access, 0);
    for (int index = 0; index < structure->count; index++) {
        const Member *member = &structure->members[index];
        int own = member->turned < 0 ? isTurned : member->turned;
        at = roundedUp(at, alignmentIn(member->type, own, packing));
        if (!name) addInMemory(member->name, member->type, memory, at / 4, packing, own, manner->access | member->access, member->isOpen);
        at += lengthIn(member->type, own, packing);
    }
    shader->storages[shader->storageCount++] = (ShaderStorage){ .name = copyToPool(make.pool, title, strlen(title)), .binding = manner->binding < 0 ? 0 : manner->binding, .size = at };
}

static void readBlockOfUniforms(int isTurned, int binding) {
    ShaderBlock **last = &make.shader->blocks;
    int first = 0, slot = make.shader->uniformWords, count = 0;
    const char *title = needName(), *name = NULL;
    for (; *last; last = &(*last)->next) first++;
    Structure *structure = (Structure *)readMembers(title, 0);
    structure->name = "";           // nobody can name it as a type; it is given up with the others
    structure->next = make.structures;
    make.structures = structure;
    if (make.problem) return;
    if (token()->kind == WordName) {
        name = needName();
        if (skipMark('[')) { count = constantOf(readExpression()); need(']'); }
    }
    need(';');
    if (make.problem) return;
    int copies = count ? count : 1;
    if (copies > 24) { fail("too many blocks", title); return; }
    make.shader->uniformWords += structure->size * copies;
    if (name) addOutside(name, (Type){ .kind = KindStruct, .structure = structure, .count = count }, HeldUniform, slot);
    else for (int index = 0; index < structure->count; index++) addOutside(structure->members[index].name, structure->members[index].type, HeldUniform, slot + structure->members[index].at);
    ShaderField **own = &make.shader->uniforms;
    while (*own) own = &(*own)->next;
    for (int copy = 0; copy < copies; copy++, slot += structure->size) {
        ShaderBlock *block = takeFromPool(make.pool, sizeof *block);
        char inside[400];
        int offset = 0;
        if (count) snprintf(inside, sizeof inside, "%.180s[%d]", title, copy);
        *block = (ShaderBlock){ .name = copyToPool(make.pool, count ? inside : title, strlen(count ? inside : title)), .first = first, .binding = binding < 0 ? 0 : binding + copy };
        *last = block;
        last = &block->next;
        for (int index = 0; index < structure->count; index++) {
            const Member *member = &structure->members[index];
            int isOwn = member->turned < 0 ? isTurned : member->turned;
            snprintf(inside, sizeof inside, "%.180s%s%.180s", name ? title : "", name ? "." : "", member->name);
            offset = roundedUp(offset, alignmentOf(member->type));
            addUniforms(inside, member->type, slot + member->at, first + copy, offset, isOwn);
            offset += lengthInBlock(member->type, isOwn);
        }
        block->size = offset;
        for (; *own; own = &(*own)->next) (*own)->isAgain = copy > 0;
    }
}

// What goes from corners to pixels in a block.
static void readBlockBetween(const Manner *manner) {
    Shader *shader = make.shader;
    const char *title = needName(), *name = NULL;
    Structure *structure = (Structure *)readMembers(title, 0);
    structure->name = "";
    structure->next = make.structures;
    make.structures = structure;
    if (make.problem) return;
    if (token()->kind == WordName) name = needName();
    if (isMark('[')) { fail("lists of these blocks are not known", title); return; }
    need(';');
    if (manner->isIn != shader->isFragment || shader->isCompute) { fail("there can be no block here", title); return; }
    Type whole = { .kind = KindStruct, .structure = structure };
    int held = name && manner->isOut ? addVariable(name, whole, NULL)->at : 0;
    if (name && manner->isIn) addOutside(name, whole, HeldInput, shader->inputWords);
    for (int index = 0; index < structure->count && !make.problem; index++) {
        const Member *member = &structure->members[index];
        char inside[400];
        if (member->type.kind == KindStruct || member->type.kind == KindSampler || member->type.kind == KindTruth) { fail("it cannot be in this block", member->name); return; }
        snprintf(inside, sizeof inside, "%.180s.%.180s", title, member->name);
        if (manner->isIn) {
            if (!name) addOutside(member->name, member->type, HeldInput, shader->inputWords + member->at);
            addField(&shader->inputs, inside, member->type, shader->inputWords + member->at, -1, -1, 0, 0, 0)->isFlat = manner->isFlat || member->isFlat;
        } else addField(&shader->outputs, inside, member->type, shader->outputWords + member->at, -1, -1, name ? held + member->at : addVariable(member->name, member->type, NULL)->at, 0, 0);
    }
    if (manner->isIn) shader->inputWords += structure->size; else shader->outputWords += structure->size;
}

static void readFunction(const char *name, Type type) {
    Function *function = take(sizeof *function);
    Input **end = &function->inputs;
    function->name = name;
    function->type = type;
    if (isWord("void") && tokenAfter(1)->mark == ')') next();
    while (!isMark(')') && !make.problem) {
        Input *input = take(sizeof *input);
        Manner manner = readManner();
        input->type = readType();
        input->isIn = manner.isIn; input->isOut = manner.isOut;
        input->name = token()->kind == WordName ? needName() : "";
        if (skipMark('[')) { input->type.count = constantOf(readExpression()); need(']'); }
        *end = input;
        end = &input->next;
        if (++function->inputCount > 32) fail("too many inputs", name);
        if (!skipMark(',')) break;
    }
    need(')');
    function->next = make.functions;
    make.functions = function;
    if (skipMark(';')) return;
    function->body = readBlock();
}

static void readOutside(void) {
    if (skipMark(';')) return;
    if (skipWord("precision")) { while (!isMark(';') && token()->kind != WordEnd) next(); need(';'); return; }
    make.line = token()->line;
    Manner manner = readManner();
    if (skipMark(';')) {
        if (manner.isUniform && manner.turned >= 0) make.isTurned = manner.turned;
        if (manner.isBuffer && manner.turned >= 0) make.isMemoryTurned = manner.turned;
        if (manner.isBuffer && manner.packing >= 0) make.memoryPacking = manner.packing;
        if (manner.isIn && make.shader->isCompute && (manner.size[0] || manner.size[1] || manner.size[2])) {
            int values[3], all = 1, isAgain = make.shader->groupSize[0];
            for (int axis = 0; axis < 3; axis++) {
                int size = manner.size[axis] ? manner.size[axis] : 1;
                if (isAgain && make.shader->groupSize[axis] != size) { fail("the size of a group is said twice", "local_size"); return; }
                make.shader->groupSize[axis] = size;
                values[axis] = constantWhole(size);
                all = all > GROUP_LARGEST ? all : all * size;
            }
            if (all > GROUP_LARGEST) { fail("a group is too large", "local_size"); return; }
            if (!isAgain) addVariable(named("gl_WorkGroupSize"), vectorOf(KindUnsigned, 3), values)->isFixed = 1;
        }
        return;
    }
    if (manner.isBuffer) { readBlockOfMemory(&manner); return; }
    if (manner.isUniform && token()->kind == WordName && tokenAfter(1)->mark == '{') { readBlockOfUniforms(manner.turned < 0 ? make.isTurned : manner.turned, manner.binding); return; }
    if (make.isDesktop && (manner.isIn || manner.isOut) && token()->kind == WordName && tokenAfter(1)->mark == '{') { readBlockBetween(&manner); return; }
    Type voidOrNot;
    if (!manner.isUniform && token()->kind == WordName && !typeNamed(token()->text, &voidOrNot) && strcmp(token()->text, "struct") != 0 && (tokenAfter(1)->mark == ';' || tokenAfter(1)->mark == ',')) { while (!isMark(';') && token()->kind != WordEnd) next(); need(';'); return; }      // invariant gl_Position;
    Type type = readType();
    if (skipMark(';') || make.problem) return;
    const char *name = needName();
    if (skipMark('(')) { readFunction(name, type); return; }
    for (;;) {
        Type own = type;
        int isOpen = 0;
        if (skipMark('[')) { if (isMark(']')) isOpen = 1; else own.count = constantOf(readExpression()); need(']'); }
        if (own.count < 0) { isOpen = 1; own.count = 0; }
        Tree *start = skipMark('=') ? readAssignment() : NULL;
        Result value = { 0 };
        if (start) value = evaluate(start);
        if (make.problem) return;
        if (isOpen) { if (!start) { fail("an array needs a size", name); return; } own.count = value.type.count; }
        if (own.kind == KindVoid) { fail("illegal use of type 'void'", name); return; }
        Shader *shader = make.shader;
        int size = sizeOf(own);
        if (size > SIZE_LIMIT) { fail("a variable is too large", name); return; }
        if (shader->isCompute && (manner.isIn || manner.isOut)) { fail("nothing comes in or goes out this way", name); return; }
        if (manner.isShared) {
            if (!shader->isCompute || start || own.kind == KindSampler) { fail("it cannot be shared so", name); return; }
            if (shader->sharedWords + size > SHARED_WORDS) { fail("a group has not so much memory", name); return; }
            addInMemory(name, own, SHADER_SHARED, shader->sharedWords, PackedTight, 0, 0, 0);
            shader->sharedWords += size;
        } else if (manner.isUniform) {
            ShaderField **last = &shader->uniforms;
            while (*last) last = &(*last)->next;
            if (own.isImage) { checkImage(&manner, own, name); if (make.problem) return; }
            addOutside(name, own, HeldUniform, shader->uniformWords);
            addUniforms(name, own, shader->uniformWords, -1, 0, 0);
            for (int location = manner.location; *last && make.isLatest; last = &(*last)->next) {
                (*last)->binding = manner.binding;
                if (own.isImage) { (*last)->image = manner.image; (*last)->access = manner.access; }
                if (location >= 0) { (*last)->location = location; location += (*last)->count; }
            }
            if (start && make.isDesktop) {
                Word *words = takeFromPool(make.pool, (size_t)size * sizeof *words);
                ShaderStart *first = takeFromPool(make.pool, sizeof *first);
                if (sizeOf(value.type) != size) { fail("cannot convert between these types", name); return; }
                for (int index = 0; index < size; index++) {
                    int one = converted(value.v[index], kindAt(value.type, index), kindAt(own, index));
                    if (!isConstant(one)) { fail("a uniform can only begin with constants", name); return; }
                    words[index] = make.values[one].constant;
                }
                *first = (ShaderStart){ shader->uniformWords, size, words, shader->starts };
                shader->starts = first;
            }
            shader->uniformWords += size;
        } else if (manner.isIn) {
            if (own.kind == KindStruct || own.kind == KindSampler || own.kind == KindTruth) { fail("it cannot come in", name); return; }
            addOutside(name, own, HeldInput, shader->inputWords);
            addField(&shader->inputs, name, own, shader->inputWords, manner.location, -1, 0, 0, 0)->isFlat = manner.isFlat;
            shader->inputWords += size;
        } else if (manner.isOut) {
            if (own.kind == KindStruct || own.kind == KindSampler || own.kind == KindTruth) { fail("it cannot go out", name); return; }
            int at = shader->isFragment ? (manner.location >= 0 ? 4 * manner.location : make.isDesktop ? shader->outputWords : 0) : shader->outputWords, room = shader->isFragment ? 4 * (own.count ? own.count : 1) : size;
            if (at + room > 4096) { fail("too many outputs", name); return; }
            Variable *variable = addVariable(name, own, NULL);
            ShaderField *field = addField(&shader->outputs, name, own, at, manner.location, -1, variable->at, 0, 0);     // offset: where it is in `now`
            field->isFlat = manner.isFlat;
            if (at + room > shader->outputWords) shader->outputWords = at + room;
        } else {
            if (own.kind == KindSampler) { fail("samplers must be uniform", name); return; }
            if (start && !isSameType(value.type, own)) { if (isPlain(own) && size == 1 && sizeOf(value.type) == 1 && isPlain(value.type)) value.v[0] = converted(value.v[0], value.type.kind, own.kind); else { fail("cannot convert between these types", name); return; } }
            addVariable(name, own, start ? value.v : NULL)->isFixed = manner.isFixed;
        }
        if (!skipMark(',')) break;
        name = needName();
    }
    need(';');
}

// MARK: - Steps

static void need1(int value);
static void needAround(int around) {
    for (; around >= 0; around = make.entries[around].around) {
        Entry *entry = &make.entries[around];
        if (entry->isLive) return;
        entry->isLive = 1;
        make.entries[entry->partner].isLive = 1;
        if (entry->doing == DoIf) need1(entry->a);
        else for (int index = around + 1; index < make.entryCount; index++) if (make.entries[index].doing == DoWhile && make.entries[index].partner == around) { make.entries[index].isLive = 1; need1(make.entries[index].a); break; }
    }
}
static int *waiting, waitingCount;
static void need1(int value) { if (value >= 0 && !make.values[value].isLive) { make.values[value].isLive = 1; waiting = growList(waiting, waitingCount, sizeof *waiting); waiting[waitingCount++] = value; } }
static void needAll(void) {
    while (waitingCount) {
        int index = waiting[--waitingCount];
        const Value *value = &make.values[index];
        if (value->doing == DoHeld) {
            for (int one = 0; one < make.entryCount; one++) if (make.entries[one].value == index && (make.entries[one].doing == DoCopy || make.entries[one].doing == DoKeep)) {
                Entry *entry = &make.entries[one];
                entry->isLive = 1;
                need1(entry->a);
                if (entry->doing == DoKeep) need1(entry->b);
                needAround(entry->around);
            }
            continue;
        }
        if (value->entry >= 0) { make.entries[value->entry].isLive = 1; needAround(make.entries[value->entry].around); }
        if (value->doing == DoTexture) {
            const Look *look = &make.looks[value->extra];
            for (int one = 0; one < 4; one++) need1(look->place[one]);
            for (int one = 0; one < 6; one++) need1(look->slopes[one]);
            for (int one = 0; one < 3; one++) need1(look->offset[one]);
            need1(look->level);
        } else if (value->doing == DoUniformAt || value->doing == DoAcross || value->doing == DoDown) need1(value->a);
        else if (value->doing > DoDown) { need1(value->a); need1(value->b); need1(value->c); need1(value->d); }
    }
}

static struct { int *starts, *ends, count; } rounds;       // of loops: the places of their steps

static void useAt(int value, int place, const int *start) {
    Value *one = &make.values[value];
    if (value < 0 || one->isSame || one->doing == DoInput) return;
    int last = place;
    for (int index = 0; index < rounds.count; index++) if (rounds.starts[index] < place && rounds.ends[index] > last && start[value] < rounds.starts[index] && rounds.ends[index] >= place) last = rounds.ends[index];
    if (last > one->last) one->last = last;
}

static int placeOf(int value) { return value < 0 ? -1 : make.values[value].place; }

static void makeSteps(const int *results, int resultCount) {
    Shader *shader = make.shader;
    waiting = NULL;
    waitingCount = 0;
    for (int index = 0; index < resultCount; index++) need1(results[index]);
    for (int index = 0; index < make.entryCount; index++) { const Entry *entry = &make.entries[index]; if (entry->value >= 0 && (entry->doing == DoStore || entry->doing == DoAtomic || entry->doing == DoBarrier)) need1(entry->value); if (entry->doing == DoTexture && make.looks[entry->a].use.kind == LookPut) need1(make.looks[entry->a].made[0]); }     // others see those
    needAll();
    // a * b + c is one step if nobody else wants a * b.
    for (int index = 0; index < make.valueCount; index++) {
        Value *value = &make.values[index];
        if (!value->isLive || value->doing <= DoTexture) continue;
        make.values[value->a].uses++;
        if (value->doing != DoAcross && value->doing != DoDown) { make.values[value->b].uses++; make.values[value->c].uses++; make.values[value->d].uses++; }
    }
    for (int index = 0; index < resultCount; index++) if (results[index] >= 0) make.values[results[index]].uses += 2;
    for (int index = 0; index < make.entryCount; index++) { const Entry *entry = &make.entries[index]; if (entry->isLive && (entry->doing == DoIf || entry->doing == DoWhile || (entry->value >= 0 && (entry->doing == DoCopy || entry->doing == DoKeep)))) { make.values[entry->a].uses += 2; if (entry->doing == DoKeep) make.values[entry->b].uses += 2; } }
    for (int index = 0; index < make.lookCount; index++) { const Look *look = &make.looks[index]; for (int one = 0; one < 4; one++) if (look->place[one] >= 0) make.values[look->place[one]].uses += 2; for (int one = 0; one < 6; one++) if (look->slopes[one] >= 0) make.values[look->slopes[one]].uses += 2; if (look->level >= 0) make.values[look->level].uses += 2; for (int one = 0; one < 3; one++) if (look->offset[one] >= 0) make.values[look->offset[one]].uses += 2; }
    for (int index = 0; index < make.valueCount; index++) {
        Value *value = &make.values[index];
        if (!value->isLive || value->isSame || value->doing != DoAdd) continue;
        for (int side = 0; side < 2; side++) {
            int factor = side ? value->b : value->a, other = side ? value->a : value->b;
            Value *product = &make.values[factor];
            if (product->doing != DoMultiply || product->uses != 1 || product->isSame || !product->isLive) continue;
            value->doing = DoMultiplyAdd;
            value->a = product->a; value->b = product->b; value->c = other;
            product->isLive = 0;
            make.entries[product->entry].isLive = 0;
            break;
        }
    }
    // Those that are the same for all lanes, the constants first.
    int same = 0, steps = 0;
    for (int isLater = 0; isLater < 2; isLater++) for (int index = 0; index < make.valueCount; index++) { Value *value = &make.values[index]; if (value->isLive && value->isSame && (value->doing == DoConstant) == !isLater) { value->place = same++; steps += isLater; } }
    if (same > 65000) { fail("the program is too long", NULL); return; }
    shader->sameCount = same;
    shader->sameStart = takeFromPool(make.pool, (size_t)(same + 1) * sizeof *shader->sameStart);
    shader->before = takeFromPool(make.pool, (size_t)(steps + 1) * sizeof *shader->before);
    for (int index = 0; index < make.valueCount; index++) {
        const Value *value = &make.values[index];
        if (!value->isLive || !value->isSame) continue;
        if (value->doing == DoConstant) { shader->sameStart[value->place] = value->constant; continue; }
        Step *step = &shader->before[shader->beforeCount++];
        *step = (Step){ .doing = value->doing, .to = (uint16_t)value->place, .extra = value->extra };
        if (value->doing == DoUniform) continue;
        step->a = (uint16_t)make.values[value->a].place;
        if (value->doing == DoUniformAt) { step->c = (uint16_t)value->c; step->d = (uint16_t)(value->c >> 16); }
        else { // 0 may only be there because every step has three
            step->b = (uint16_t)make.values[value->b].place;
            step->c = (uint16_t)make.values[value->c].place;
        }
    }
    // Registers: what is there from the start keeps its own. The first is nobody's.
    int registers = 1;
    #define SPREAD(which) do { int spreadOne = (which); if (spreadOne >= 0 && make.values[spreadOne].isSame && !(make.values[spreadOne].uses & 1 << 30)) { \
        shader->spread = growList(shader->spread, shader->spreadCount, sizeof *shader->spread); shader->spread[shader->spreadCount].same = (uint16_t)make.values[spreadOne].place; shader->spread[shader->spreadCount++].to = (uint16_t)registers; \
        make.values[spreadOne].place = registers++; make.values[spreadOne].uses |= 1 << 30; } } while (0)
    shader->inputRegisters = takeFromPool(make.pool, (size_t)(shader->inputWords + 1) * sizeof(int));
    for (int index = 0; index < shader->inputWords; index++) shader->inputRegisters[index] = -1;
    int *special[] = { &shader->fragPlace[0], &shader->fragPlace[1], &shader->fragPlace[2], &shader->fragPlace[3], &shader->isFront, &shader->pointPlace[0], &shader->pointPlace[1], &shader->number, &shader->instance,
                       &shader->group[0], &shader->group[1], &shader->group[2], &shader->inGroup[0], &shader->inGroup[1], &shader->inGroup[2], &shader->groupCounts[0], &shader->groupCounts[1], &shader->groupCounts[2], &shader->isThere };
    for (int index = 0; index < 19; index++) *special[index] = -1;
    for (int index = 0; index < make.valueCount; index++) if (make.values[index].isLive && make.values[index].doing == DoInput) {
        make.values[index].place = registers;
        *(make.values[index].extra >= SPECIAL ? special[make.values[index].extra - SPECIAL] : &shader->inputRegisters[make.values[index].extra]) = registers++;
    }
    int *numbers = malloc((size_t)(make.entryCount + 1) * sizeof *numbers), *start = malloc((size_t)(make.valueCount + 1) * sizeof *start), count = 0;
    if (!numbers || !start) { free(numbers); free(start); fail("there is no memory for it", NULL); return; }
    memset(&rounds, 0, sizeof rounds);
    for (int index = 0; index < make.entryCount; index++) { numbers[index] = count; if (make.entries[index].isLive) count++; }
    for (int index = 0; index < make.entryCount; index++) if (make.entries[index].isLive && make.entries[index].doing == DoLoop) {
        rounds.starts = growList(rounds.starts, rounds.count, sizeof(int)); rounds.ends = growList(rounds.ends, rounds.count, sizeof(int));
        rounds.starts[rounds.count] = numbers[index];
        rounds.ends[rounds.count++] = numbers[make.entries[index].partner];
    }
    for (int index = 0; index < make.valueCount; index++) { start[index] = make.values[index].doing == DoInput ? -1 : 1 << 30; make.values[index].last = -1; }
    for (int index = 0; index < make.entryCount; index++) {
        const Entry *entry = &make.entries[index];
        if (!entry->isLive) continue;
        if (entry->doing == DoTexture) { for (int one = 0; one < 4; one++) if (make.looks[entry->a].made[one] >= 0) start[make.looks[entry->a].made[one]] = numbers[index]; }
        else if (entry->value >= 0 && start[entry->value] > numbers[index]) start[entry->value] = numbers[index];
    }
    #define USED(which) do { int usedOne = (which); if (usedOne >= 0) { SPREAD(usedOne); useAt(usedOne, place, start); } } while (0)
    for (int index = 0; index < make.entryCount; index++) {
        const Entry *entry = &make.entries[index];
        int place = numbers[index];
        if (!entry->isLive) continue;
        if (entry->doing == DoIf || entry->doing == DoWhile) { USED(entry->a); continue; }
        if (entry->doing == DoTexture) {
            const Look *look = &make.looks[entry->a];
            for (int one = 0; one < 4; one++) { USED(look->place[one]); if (look->made[one] >= 0 && make.values[look->made[one]].isLive) useAt(look->made[one], place, start); }
            for (int one = 0; one < 6; one++) USED(look->slopes[one]);
            for (int one = 0; one < 3; one++) USED(look->offset[one]);
            USED(look->level);
            continue;
        }
        if (entry->value < 0) continue;
        useAt(entry->value, place, start);
        if (make.values[entry->value].doing == DoHeld) { USED(entry->a); if (entry->doing == DoKeep) USED(entry->b); continue; }
        const Value *value = &make.values[entry->value];
        USED(value->a);
        if (value->doing != DoUniformAt && value->doing != DoAcross && value->doing != DoDown) { USED(value->b); USED(value->c); if (value->doing == DoAtomic) USED(value->d); }
    }
    for (int index = 0; index < resultCount; index++) if (results[index] >= 0) { SPREAD(results[index]); make.values[results[index]].last = count; }
    // Now each value gets a register that is free from where it is made until it is used last.
    int *endsAt = malloc((size_t)(count + 2) * sizeof *endsAt), *nextEnd = malloc((size_t)(make.valueCount + 1) * sizeof *nextEnd), *unused = NULL, unusedCount = 0;
    shader->steps = malloc((size_t)(count + 1) * sizeof *shader->steps);
    shader->textures = takeFromPool(make.pool, (size_t)(make.lookCount + 1) * sizeof *shader->textures);
    if (!endsAt || !nextEnd || !shader->steps) fail("there is no memory for it", NULL);
    else {
        for (int index = 0; index <= count + 1; index++) endsAt[index] = -1;
        #define GIVE(which) do { int givenOne = (which); Value *own = &make.values[givenOne]; if (start[givenOne] == place) { \
            own->place = unusedCount ? unused[--unusedCount] : registers++; nextEnd[givenOne] = endsAt[own->last < place ? place : own->last]; endsAt[own->last < place ? place : own->last] = givenOne; start[givenOne] = -2; } } while (0)
        for (int index = 0; index < make.entryCount; index++) {
            const Entry *entry = &make.entries[index];
            int place = numbers[index];
            if (!entry->isLive) continue;
            Step *step = &shader->steps[shader->stepCount++];
            *step = (Step){ .doing = (uint16_t)entry->doing };
            if (entry->doing == DoIf || entry->doing == DoWhile) { step->a = (uint16_t)placeOf(entry->a); step->extra = numbers[entry->doing == DoIf ? entry->partner : make.entries[entry->partner].partner]; }
            else if (entry->doing == DoAgain) step->extra = numbers[entry->partner];
            else if (entry->doing == DoTexture) {
                const Look *look = &make.looks[entry->a];
                TextureUse *use = &shader->textures[shader->textureCount];
                *use = look->use;
                use->number = shader->textureCount;
                for (int one = 0; one < 4; one++) { if (look->made[one] >= 0 && make.values[look->made[one]].isLive) { GIVE(look->made[one]); use->to[one] = placeOf(look->made[one]); } else use->to[one] = -1; use->place[one] = placeOf(look->place[one]); }
                for (int one = 0; one < 6; one++) use->slopes[one] = placeOf(look->slopes[one]);
                for (int one = 0; one < 3; one++) use->offset[one] = placeOf(look->offset[one]);
                use->level = placeOf(look->level);
                step->extra = shader->textureCount++;
            } else if (entry->value >= 0) {
                const Value *value = &make.values[entry->value];
                GIVE(entry->value);
                step->to = (uint16_t)value->place;
                if (value->doing == DoHeld) { step->a = (uint16_t)placeOf(entry->a); if (entry->doing == DoKeep) step->b = (uint16_t)placeOf(entry->b); }
                else {
                    step->doing = value->doing;
                    step->extra = value->extra;
                    step->a = (uint16_t)placeOf(value->a);
                    if (value->doing == DoUniformAt) { step->c = (uint16_t)value->c; step->d = (uint16_t)(value->c >> 16); }
                    else if (value->doing != DoAcross && value->doing != DoDown) { step->b = (uint16_t)placeOf(value->b); step->c = (uint16_t)placeOf(value->c); if (value->doing == DoAtomic) step->d = (uint16_t)placeOf(value->d); }
                }
            }
            for (int one = endsAt[place]; one >= 0; one = nextEnd[one]) { unused = growList(unused, unusedCount, sizeof *unused); unused[unusedCount++] = make.values[one].place; }
        }
        shader->steps[shader->stepCount++] = (Step){ .doing = DoFinish };
        if (registers > 65000) fail("the program is too long", NULL);
    }
    shader->registerCount = registers;
    free(endsAt); free(nextEnd); free(unused); free(numbers); free(start); free(rounds.starts); free(rounds.ends); free(waiting);
}

// MARK: - All of it

static int findResults(int *results) { // what it makes, in the order finish() takes it
    Shader *shader = make.shader;
    int count = 0;
    const Variable *place = NULL, *size = NULL, *depth = NULL;
    for (const Variable *variable = make.globals; variable; variable = variable->next) {
        if (strcmp(variable->name, "gl_Position") == 0) place = variable;
        if (strcmp(variable->name, "gl_PointSize") == 0) size = variable;
        if (strcmp(variable->name, "gl_FragDepth") == 0 || strcmp(variable->name, "gl_FragDepthEXT") == 0) if (!depth || make.now[variable->at] != make.depthStart) depth = variable;
    }
    for (int index = 0; index < 4; index++) results[count++] = place ? make.now[place->at + index] : -1;
    results[count++] = size ? make.now[size->at] : -1;
    results[count++] = depth && make.now[depth->at] != make.depthStart ? make.now[depth->at] : -1;
    results[count++] = isBits(make.now[make.discarded], 0) ? -1 : make.now[make.discarded];
    for (int index = 0; index < shader->outputWords; index++) results[count + index] = -1;
    for (const ShaderField *field = shader->outputs; field; field = field->next) {
        int one = field->rows * field->columns, step = shader->isFragment ? 4 : one;
        for (int which = 0; which < field->count; which++) for (int index = 0; index < one; index++) results[count + field->slot + which * step + index] = make.now[field->offset + which * one + index];
    }
    return count + shader->outputWords;
}

static void addUsual(void) {
    static const struct { const char *name; int value; } limits[] = { { "gl_MaxVertexAttribs", 16 }, { "gl_MaxVertexUniformVectors", 1024 }, { "gl_MaxVaryingVectors", 30 }, { "gl_MaxVertexTextureImageUnits", 16 }, { "gl_MaxCombinedTextureImageUnits", 32 }, { "gl_MaxTextureImageUnits", 16 }, { "gl_MaxFragmentUniformVectors", 1024 }, { "gl_MaxDrawBuffers", 8 }, { "gl_MaxVertexOutputVectors", 32 }, { "gl_MaxFragmentInputVectors", 31 }, { "gl_MinProgramTexelOffset", -8 }, { "gl_MaxProgramTexelOffset", 7 } };
    Shader *shader = make.shader;
    for (size_t index = 0; index < sizeof limits / sizeof limits[0]; index++) { int value = constantWhole(limits[index].value); addVariable(named(limits[index].name), wholeType, &value)->isFixed = 1; }
    make.discarded = addNow(1);
    if (shader->isCompute) return;
    if (!shader->isFragment) {
        addVariable(named("gl_Position"), vectorOf(KindFloat, 4), NULL);
        addVariable(named("gl_PointSize"), floatType, &make.one);
        addOutside(named("gl_VertexID"), wholeType, HeldInput, SPECIAL + 7);
        addOutside(named("gl_InstanceID"), wholeType, HeldInput, SPECIAL + 8);
        return;
    }
    addOutside(named("gl_FragCoord"), vectorOf(KindFloat, 4), HeldInput, SPECIAL);
    addOutside(named("gl_FrontFacing"), truthType, HeldInput, SPECIAL + 4);
    addOutside(named("gl_PointCoord"), vectorOf(KindFloat, 2), HeldInput, SPECIAL + 5);
    make.depthStart = input(SPECIAL + 2);
    addVariable(named("gl_FragDepth"), floatType, &make.depthStart);
    addVariable(named("gl_FragDepthEXT"), floatType, &make.depthStart);
}

// What a program that calculates is told, once it is known how large a group is.
static void addPlaces(void) {
    static const char *const names[] = { "gl_WorkGroupID", "gl_LocalInvocationID", "gl_NumWorkGroups" };
    const int *size = make.shader->groupSize;
    int values[3][3], whole[3];
    if (!size[0]) { fail("it does not say how large a group is", "local_size_x"); return; }
    for (int which = 0; which < 3; which++) {
        for (int axis = 0; axis < 3; axis++) values[which][axis] = which == 1 && size[axis] == 1 ? make.zero : input(SPECIAL + 9 + which * 3 + axis);
        addVariable(named(names[which]), vectorOf(KindUnsigned, 3), values[which])->isFixed = 1;
    }
    for (int axis = 0; axis < 3; axis++) whole[axis] = apply(DoAddWhole, apply(DoMultiplyWhole, values[0][axis], constantWhole(size[axis])), values[1][axis]);
    addVariable(named("gl_GlobalInvocationID"), vectorOf(KindUnsigned, 3), whole)->isFixed = 1;
    int index = shiftedBy(shiftedBy(values[1][0], values[1][1], size[0]), values[1][2], size[0] * size[1]);
    addVariable(named("gl_LocalInvocationIndex"), vectorOf(KindUnsigned, 1), &index)->isFixed = 1;
    make.active = input(SPECIAL + 18);
}

// In 1.00 a pixel's color goes into one of these two, whichever the program names.
static void addOldOutputs(void) {
    Shader *shader = make.shader;
    if (!shader->isFragment || (shader->isModern && !make.isDesktop)) return;
    int hasMany = 0, hasAny = !make.isDesktop;
    for (int index = 0; index < make.tokens.count; index++) hasMany |= make.tokens.list[index].kind == WordName && strncmp(make.tokens.list[index].text, "gl_FragData", 11) == 0;
    for (int index = 0; index < make.tokens.count; index++) hasAny |= make.tokens.list[index].kind == WordName && strncmp(make.tokens.list[index].text, "gl_Frag", 7) == 0 && isAmong(make.tokens.list[index].text, "gl_FragColor gl_FragData");
    if (!hasAny) return;
    Type type = { .kind = KindFloat, .rows = 4, .columns = 1, .count = hasMany ? 8 : 0 };
    const char *name = hasMany ? "gl_FragData" : "gl_FragColor";
    Variable *variable = addVariable(named(name), type, NULL);
    addField(&shader->outputs, name, type, 0, 0, -1, variable->at, 0, 0);
    shader->outputWords = hasMany ? 32 : 4;
}

// What old programs of desktop OpenGL find without declaring it. Only what a program names is there; what the declarations name is there too.
#define MATERIAL "struct gl_MaterialParameters { vec4 emission; vec4 ambient; vec4 diffuse; vec4 specular; float shininess; };"
#define LIGHT "struct gl_LightSourceParameters { vec4 ambient; vec4 diffuse; vec4 specular; vec4 position; vec4 halfVector; vec3 spotDirection; float spotExponent; float spotCutoff; float spotCosCutoff; float constantAttenuation; float linearAttenuation; float quadraticAttenuation; };"
static const struct { const char *name, *text; enum { InBoth, InCorners, InPixels } where; } desktop[] = {
    { "gl_Vertex", "layout(location = 0) in vec4 gl_Vertex;", InCorners }, { "gl_Normal", "layout(location = 2) in vec3 gl_Normal;", InCorners }, { "gl_Color", "layout(location = 3) in vec4 gl_Color;", InCorners }, { "gl_SecondaryColor", "layout(location = 4) in vec4 gl_SecondaryColor;", InCorners }, { "gl_FogCoord", "layout(location = 5) in float gl_FogCoord;", InCorners },
    { "gl_MultiTexCoord0", "layout(location = 8) in vec4 gl_MultiTexCoord0;", InCorners }, { "gl_MultiTexCoord1", "layout(location = 9) in vec4 gl_MultiTexCoord1;", InCorners }, { "gl_MultiTexCoord2", "layout(location = 10) in vec4 gl_MultiTexCoord2;", InCorners }, { "gl_MultiTexCoord3", "layout(location = 11) in vec4 gl_MultiTexCoord3;", InCorners },
    { "gl_MultiTexCoord4", "layout(location = 12) in vec4 gl_MultiTexCoord4;", InCorners }, { "gl_MultiTexCoord5", "layout(location = 13) in vec4 gl_MultiTexCoord5;", InCorners }, { "gl_MultiTexCoord6", "layout(location = 14) in vec4 gl_MultiTexCoord6;", InCorners }, { "gl_MultiTexCoord7", "layout(location = 15) in vec4 gl_MultiTexCoord7;", InCorners },
    { "gl_FrontColor", "out vec4 gl_FrontColor;", InCorners }, { "gl_BackColor", "out vec4 gl_BackColor;", InCorners }, { "gl_FrontSecondaryColor", "out vec4 gl_FrontSecondaryColor;", InCorners }, { "gl_BackSecondaryColor", "out vec4 gl_BackSecondaryColor;", InCorners }, { "gl_TexCoord", "out vec4 gl_TexCoord[8];", InCorners }, { "gl_FogFragCoord", "out float gl_FogFragCoord;", InCorners }, { "gl_ClipVertex", "vec4 gl_ClipVertex;", InCorners },
    { "gl_FrontColor", "in vec4 gl_FrontColor;", InPixels }, { "gl_FrontSecondaryColor", "in vec4 gl_FrontSecondaryColor;", InPixels }, { "gl_TexCoord", "in vec4 gl_TexCoord[8];", InPixels }, { "gl_FogFragCoord", "in float gl_FogFragCoord;", InPixels },
    { "gl_ModelViewMatrix", "uniform mat4 gl_ModelViewMatrix;", InBoth }, { "gl_ProjectionMatrix", "uniform mat4 gl_ProjectionMatrix;", InBoth }, { "gl_ModelViewProjectionMatrix", "uniform mat4 gl_ModelViewProjectionMatrix;", InBoth }, { "gl_TextureMatrix", "uniform mat4 gl_TextureMatrix[8];", InBoth }, { "gl_NormalMatrix", "uniform mat3 gl_NormalMatrix;", InBoth }, { "gl_NormalScale", "uniform float gl_NormalScale;", InBoth },
    { "gl_ModelViewMatrixInverse", "uniform mat4 gl_ModelViewMatrixInverse;", InBoth }, { "gl_ProjectionMatrixInverse", "uniform mat4 gl_ProjectionMatrixInverse;", InBoth }, { "gl_ModelViewProjectionMatrixInverse", "uniform mat4 gl_ModelViewProjectionMatrixInverse;", InBoth },
    { "gl_ModelViewMatrixTranspose", "uniform mat4 gl_ModelViewMatrixTranspose;", InBoth }, { "gl_ProjectionMatrixTranspose", "uniform mat4 gl_ProjectionMatrixTranspose;", InBoth }, { "gl_ModelViewProjectionMatrixTranspose", "uniform mat4 gl_ModelViewProjectionMatrixTranspose;", InBoth },
    { "gl_ModelViewMatrixInverseTranspose", "uniform mat4 gl_ModelViewMatrixInverseTranspose;", InBoth }, { "gl_ProjectionMatrixInverseTranspose", "uniform mat4 gl_ProjectionMatrixInverseTranspose;", InBoth }, { "gl_ModelViewProjectionMatrixInverseTranspose", "uniform mat4 gl_ModelViewProjectionMatrixInverseTranspose;", InBoth },
    { "gl_DepthRange", "uniform struct gl_DepthRangeParameters { float near; float far; float diff; } gl_DepthRange;", InBoth }, { "gl_ClipPlane", "uniform vec4 gl_ClipPlane[6];", InBoth }, { "gl_Point", "uniform struct gl_PointParameters { float size; } gl_Point;", InBoth },
    { "gl_MaterialParameters", MATERIAL, InBoth }, { "gl_FrontMaterial", "uniform gl_MaterialParameters gl_FrontMaterial;", InBoth }, { "gl_BackMaterial", "uniform gl_MaterialParameters gl_BackMaterial;", InBoth },
    { "gl_LightSourceParameters", LIGHT, InBoth }, { "gl_LightSource", "uniform gl_LightSourceParameters gl_LightSource[8];", InBoth }, { "gl_LightModel", "uniform struct gl_LightModelParameters { vec4 ambient; } gl_LightModel;", InBoth },
    { "gl_LightModelProducts", "struct gl_LightModelProducts { vec4 sceneColor; };", InBoth }, { "gl_FrontLightModelProduct", "uniform gl_LightModelProducts gl_FrontLightModelProduct;", InBoth }, { "gl_BackLightModelProduct", "uniform gl_LightModelProducts gl_BackLightModelProduct;", InBoth },
    { "gl_LightProducts", "struct gl_LightProducts { vec4 ambient; vec4 diffuse; vec4 specular; };", InBoth }, { "gl_FrontLightProduct", "uniform gl_LightProducts gl_FrontLightProduct[8];", InBoth }, { "gl_BackLightProduct", "uniform gl_LightProducts gl_BackLightProduct[8];", InBoth },
    { "gl_TextureEnvColor", "uniform vec4 gl_TextureEnvColor[4];", InBoth }, { "gl_Fog", "uniform struct gl_FogParameters { vec4 color; float density; float start; float end; float scale; } gl_Fog;", InBoth },
    { "gl_EyePlaneS", "uniform vec4 gl_EyePlaneS[4];", InBoth }, { "gl_EyePlaneT", "uniform vec4 gl_EyePlaneT[4];", InBoth }, { "gl_EyePlaneR", "uniform vec4 gl_EyePlaneR[4];", InBoth }, { "gl_EyePlaneQ", "uniform vec4 gl_EyePlaneQ[4];", InBoth },
    { "gl_ObjectPlaneS", "uniform vec4 gl_ObjectPlaneS[4];", InBoth }, { "gl_ObjectPlaneT", "uniform vec4 gl_ObjectPlaneT[4];", InBoth }, { "gl_ObjectPlaneR", "uniform vec4 gl_ObjectPlaneR[4];", InBoth }, { "gl_ObjectPlaneQ", "uniform vec4 gl_ObjectPlaneQ[4];", InBoth },
    { "gl_MaxLights", "const int gl_MaxLights = 8;", InBoth }, { "gl_MaxClipPlanes", "const int gl_MaxClipPlanes = 6;", InBoth }, { "gl_MaxTextureUnits", "const int gl_MaxTextureUnits = 4;", InBoth }, { "gl_MaxTextureCoords", "const int gl_MaxTextureCoords = 8;", InBoth },
    { "ftransform", "vec4 ftransform() { return gl_ModelViewProjectionMatrix * gl_Vertex; }", InCorners }
};
#define DESKTOP (int)(sizeof desktop / sizeof desktop[0])
static void addDesktop(void) {
    char isWanted[DESKTOP] = { 0 };
    Buffer text = { 0 };
    Tokens own = make.tokens;
    #define WANT(list, count, isTheirs) for (int one = 0; one < (count); one++) if ((list)[one].kind == WordName && (strncmp((list)[one].text, "gl_", 3) == 0 || strcmp((list)[one].text, "ftransform") == 0)) for (int index = 0; index < DESKTOP; index++) \
        if (desktop[index].where != (make.shader->isFragment ? InCorners : InPixels) && strcmp(desktop[index].name, (list)[one].text) == 0 && !((isTheirs) && one && (list)[one - 1].kind == WordName && isAmong((list)[one - 1].text, "vec4 float"))) isWanted[index] = 1     // not what they declare themselves
    WANT(own.list, own.count, 1);
    if (!make.shader->isFragment) for (int index = 0; index < DESKTOP; index++) if (strcmp(desktop[index].name, "gl_Point") == 0) isWanted[index] = 1;
    for (int isMore = 1; isMore;) { // what those need themselves
        char before[DESKTOP];
        memcpy(before, isWanted, sizeof before);
        for (int which = 0; which < DESKTOP; which++) if (before[which]) { Tokens inside = readTokens(desktop[which].text); WANT(inside.list, inside.count, 0); free(inside.list); }
        isMore = memcmp(before, isWanted, sizeof before) != 0;
    }
    for (int index = 0; index < DESKTOP; index++) if (isWanted[index]) addToBuffer(&text, desktop[index].text, strlen(desktop[index].text));
    if (text.length) {
        make.tokens = readTokens(text.bytes);
        make.at = 0;
        while (!make.problem && token()->kind != WordEnd) readOutside();
        free(make.tokens.list);
    }
    freeBuffer(&text);
    make.tokens = own;
    make.at = 0;
    const Variable *size = variableNamed(named("gl_PointSize")), *point = variableNamed(named("gl_Point"));
    if (size && point && !make.problem) make.now[size->at] = uniform(point->at, KindFloat);       // as glPointSize says, if the program does not
}

Shader *readShader(const char *text, enum ShaderKind kind, int isModern) {
    Shader *shader = calloc(1, sizeof *shader);
    if (!shader) return NULL;
    memset(&make, 0, sizeof make);
    memset(make.buckets, -1, sizeof make.buckets);
    make.shader = shader;
    make.pool = &shader->pool;
    make.around = -1;
    shader->isFragment = kind == PixelShader;
    shader->isCompute = kind == ComputeShader;
    make.zero = constant(0);
    make.one = constant(ONE);
    make.yes = make.active = constant(ALL);
    Tokens all = readTokens(text);
    markInputs(text, &all);
    int version = all.count > 3 && all.list[0].mark == '#' && strcmp(all.list[1].text, "version") == 0 ? (int)all.list[2].number : isModern == 3 ? 110 : 100;
    make.isDesktop = isModern == 3 && (version == 110 || version == 120 || version == 130 || version == 140 || version == 150 || version == 330);
    if (version != 100 && !make.isDesktop && !(version == 300 && isModern) && !(version == 310 && isModern > 1)) fail("this version of the language is not known", "#version");
    if (shader->isCompute && version != 310) fail("a compute shader needs version 310 es", "#version");
    shader->isModern = version >= 300 || make.isDesktop;
    make.isLatest = version == 310;
    char number[16];
    snprintf(number, sizeof number, "%d", version);
    addMacro("__VERSION__", number);
    if (!make.isDesktop) { addMacro("GL_ES", "1"); addMacro("GL_FRAGMENT_PRECISION_HIGH", "1"); }
    else if (shader->isFragment) { addMacro("gl_Color", "gl_FrontColor"); addMacro("gl_SecondaryColor", "gl_FrontSecondaryColor"); }       // as they are called in the other shader
    if (version == 100) { addMacro("GL_OES_standard_derivatives", "1"); addMacro("GL_EXT_frag_depth", "1"); addMacro("GL_EXT_shader_texture_lod", "1"); addMacro("GL_EXT_draw_buffers", "1"); }
    applyMacros(&all, &make.tokens);
    if (make.problem || !make.tokens.count) addToken(&make.tokens, (Token){ .kind = WordEnd, .text = "", .line = make.line });
    addUsual();
    addOldOutputs();
    if (make.isDesktop && !make.problem) addDesktop();
    while (!make.problem && token()->kind != WordEnd) readOutside();
    if (shader->isCompute && !make.problem) addPlaces();
    make.globals = make.variables;
    Function *start = functionNamed(named("main"));
    if (!start || !start->body) fail("there is no main()", "main");
    if (!make.problem) {
        Tree calling = { .kind = TreeCall, .name = start->name, .hasEffect = 1, .line = 1 };
        evaluate(&calling);
    }
    if (!make.problem) {
        int *results = malloc((size_t)(shader->outputWords + 8) * sizeof *results), count = results ? findResults(results) : 0;
        if (results) makeSteps(results, count); else fail("there is no memory for it", NULL);
        if (!make.problem) {
            int *const single[] = { &shader->place[0], &shader->place[1], &shader->place[2], &shader->place[3], &shader->pointSize, &shader->depth, &shader->discarded };
            for (int index = 0; index < 7; index++) *single[index] = placeOf(results[index]);
            shader->outputRegisters = takeFromPool(make.pool, (size_t)(shader->outputWords + 1) * sizeof(int));
            for (int index = 0; index < shader->outputWords; index++) shader->outputRegisters[index] = placeOf(results[7 + index]);
            // Uniforms and inputs that nothing depends on are not there for the page either.
            int words = shader->uniformWords;
            char *isUsed = calloc((size_t)words + 1, 1);
            for (int index = 0; isUsed && index < make.valueCount; index++) {
                const Value *value = &make.values[index];
                if (!value->isLive) continue;
                if (value->doing == DoUniform && value->extra < words) isUsed[value->extra] = 1;
                if (value->doing == DoUniformAt) for (int one = 0; one < value->c && value->extra + one < words; one++) isUsed[value->extra + one] = 1;
                if (value->doing == DoTexture && make.looks[value->extra].use.slot < words) isUsed[make.looks[value->extra].use.slot] = 1;
            }
            for (ShaderField *field = shader->uniforms; field; field = field->next) for (int one = 0; one < field->rows * field->columns * field->count; one++) if (!isUsed || isUsed[field->slot + one]) field->isUsed = 1;
            for (ShaderField *field = shader->inputs; field; field = field->next) for (int one = 0; one < field->rows * field->columns * field->count; one++) if (shader->inputRegisters[field->slot + one] >= 0) field->isUsed = 1;
            for (const ShaderField *field = shader->uniforms; field; field = field->next) if (field->block >= 0 && field->isUsed) { ShaderBlock *block = shader->blocks; for (int one = 0; one < field->block; one++) block = block->next; block->isUsed = 1; }
            for (ShaderBlock *block = shader->blocks; block; block = block->next) for (const ShaderBlock *other = shader->blocks; other; other = other->next) if (other->first == block->first && other->isUsed) block->isUsed = 1;
            free(isUsed);
        }
        free(results);
    }
    shader->problem = make.problem;
    free(all.list); free(make.tokens.list); free(make.now); free(make.values); free(make.entries); free(make.looks);
    for (Macro *macro = make.macros; macro; macro = macro->next) free(macro->text.list);
    for (Structure *structure = make.structures; structure; structure = structure->next) free(structure->members);
    emptyPool(&make.words);
    return shader;
}

void freeShader(Shader *shader) {
    if (!shader) return;
    free(shader->steps);
    free(shader->spread);
    emptyPool(&shader->pool);
    free(shader);
}
