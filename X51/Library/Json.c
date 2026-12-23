// JSON, and texts that grow.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "X51Json.h"

// MARK: - Growing texts

void x51AddBytes(X51Text *text, const void *bytes, size_t count) {
    if (text->hasFailed) return;
    if (text->length + count + 1 > text->capacity) {
        size_t capacity = text->capacity ? text->capacity : 64;
        while (capacity < text->length + count + 1) capacity *= 2;
        char *larger = realloc(text->bytes, capacity);
        if (!larger) { text->hasFailed = 1; return; }
        text->bytes = larger;
        text->capacity = capacity;
    }
    memcpy(text->bytes + text->length, bytes, count);
    text->length += count;
    text->bytes[text->length] = 0;
}

void x51AddText(X51Text *text, const char *added) { x51AddBytes(text, added, strlen(added)); }

void x51AddFormat(X51Text *text, const char *format, ...) {
    char small[256], *bytes = small;
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(small, sizeof small, format, arguments);
    va_end(arguments);
    if (length >= (int)sizeof small) {
        bytes = malloc((size_t)length + 1);
        if (!bytes) { text->hasFailed = 1; return; }
        va_start(arguments, format);
        vsnprintf(bytes, (size_t)length + 1, format, arguments);
        va_end(arguments);
    }
    if (length > 0) x51AddBytes(text, bytes, (size_t)length);
    if (bytes != small) free(bytes);
}

void x51ClearText(X51Text *text) { text->length = 0; if (text->bytes) text->bytes[0] = 0; }
void x51FreeText(X51Text *text) { free(text->bytes); memset(text, 0, sizeof *text); }
const char *x51TextOf(const X51Text *text) { return text->bytes ? text->bytes : ""; }

// How many bytes the character at the start has, 0 if it is not UTF-8.
static size_t characterLength(const unsigned char *bytes) {
    static const unsigned smallest[] = { 0, 0, 0x80, 0x800, 0x10000 };
    size_t length = bytes[0] < 0x80 ? 1 : bytes[0] >> 5 == 6 ? 2 : bytes[0] >> 4 == 14 ? 3 : bytes[0] >> 3 == 30 ? 4 : 0;
    if (length < 2) return length;
    unsigned code = bytes[0] & (0x7Fu >> length);
    for (size_t index = 1; index < length; index++) {
        if (bytes[index] >> 6 != 2) return 0;       // the zero at the end stops it too
        code = code << 6 | (bytes[index] & 63);
    }
    return code < smallest[length] || code > 0x10FFFF || code >> 11 == 27 ? 0 : length;
}

void x51AddJsonText(X51Text *text, const char *value) {
    const unsigned char *bytes = (const unsigned char *)value;
    x51AddBytes(text, "\"", 1);
    while (*bytes) {
        size_t plain = 0;
        while (bytes[plain] >= ' ' && bytes[plain] < 0x7F && bytes[plain] != '"' && bytes[plain] != '\\') plain++;
        x51AddBytes(text, bytes, plain);
        bytes += plain;
        if (!*bytes) break;
        size_t length = characterLength(bytes);
        if (*bytes == '\n') x51AddBytes(text, "\\n", 2);
        else if (*bytes == '\t') x51AddBytes(text, "\\t", 2);
        else if (*bytes == '"' || *bytes == '\\') { x51AddBytes(text, "\\", 1); x51AddBytes(text, bytes, 1); }
        else if (!length) { x51AddText(text, "\\ufffd"); length = 1; }
        else if (length == 1) x51AddFormat(text, "\\u%04x", *bytes);
        else x51AddBytes(text, bytes, length);
        bytes += length;
    }
    x51AddBytes(text, "\"", 1);
}

// MARK: - Reading

#define DEEPEST 64

typedef struct { const char *place, *end; } Reader;

static void skipSpace(Reader *reader) { while (reader->place < reader->end && (*reader->place == ' ' || *reader->place == '\t' || *reader->place == '\n' || *reader->place == '\r')) reader->place++; }
static int isNext(Reader *reader, char character) {
    skipSpace(reader);
    if (reader->place == reader->end || *reader->place != character) return 0;
    reader->place++;
    return 1;
}

static int readHexadecimal(Reader *reader, unsigned *code) {
    *code = 0;
    if (reader->end - reader->place < 4) return 0;
    for (int index = 0; index < 4; index++) {
        char character = *reader->place++;
        unsigned digit = character >= '0' && character <= '9' ? (unsigned)(character - '0') : (character | 32) >= 'a' && (character | 32) <= 'f' ? (unsigned)((character | 32) - 'a' + 10) : 16;
        if (digit == 16) return 0;
        *code = *code << 4 | digit;
    }
    return 1;
}

static char *writeCharacter(char *to, unsigned code) {
    if (code < 0x80) { *to++ = (char)code; return to; }
    if (code < 0x800) *to++ = (char)(0xC0 | code >> 6);
    else {
        if (code < 0x10000) *to++ = (char)(0xE0 | code >> 12);
        else { *to++ = (char)(0xF0 | code >> 18); *to++ = (char)(0x80 | (code >> 12 & 63)); }
        *to++ = (char)(0x80 | (code >> 6 & 63));
    }
    *to++ = (char)(0x80 | (code & 63));
    return to;
}

// After the opening quote. The text is never longer than what stands for it.
static char *readText(Reader *reader) {
    const char *end = reader->place;
    while (end < reader->end && *end != '"') end += *end == '\\' ? 2 : 1;
    if (end >= reader->end) return NULL;
    char *text = malloc((size_t)(end - reader->place) + 1), *to = text;
    if (!text) return NULL;
    while (reader->place < end) {
        char character = *reader->place++;
        if ((unsigned char)character < ' ') goto failed;
        if (character != '\\') { *to++ = character; continue; }
        character = *reader->place++;
        switch (character) {
        case '"': case '\\': case '/': *to++ = character; break;
        case 'n': *to++ = '\n'; break;
        case 't': *to++ = '\t'; break;
        case 'r': *to++ = '\r'; break;
        case 'b': *to++ = '\b'; break;
        case 'f': *to++ = '\f'; break;
        case 'u': {
            unsigned code, second;
            if (!readHexadecimal(reader, &code)) goto failed;
            if (code >> 10 == 0x36) { // the first half of a pair
                Reader ahead = *reader;
                if (end - ahead.place >= 6 && ahead.place[0] == '\\' && ahead.place[1] == 'u' && (ahead.place += 2, readHexadecimal(&ahead, &second)) && second >> 10 == 0x37) {
                    code = 0x10000 + ((code & 0x3FF) << 10 | (second & 0x3FF));
                    *reader = ahead;
                } else code = 0xFFFD;
            } else if (code >> 10 == 0x37 || !code) code = 0xFFFD;      // a zero would end the text
            to = writeCharacter(to, code);
            break;
        }
        default: goto failed;
        }
    }
    reader->place = end + 1;
    *to = 0;
    return text;
failed:
    free(text);
    return NULL;
}

static int readNumber(Reader *reader, X51Json *value) {
    const char *start = reader->place;
    if (*reader->place == '-') reader->place++;
    const char *digits = reader->place;
    while (reader->place < reader->end && ((*reader->place >= '0' && *reader->place <= '9') || strchr("+-.eE", *reader->place)) && *reader->place) reader->place++;
    if (digits == reader->place || *digits < '0' || *digits > '9') return 0;
    value->text = strndup(start, (size_t)(reader->place - start));
    if (!value->text) return 0;
    char *end;
    value->number = strtod(value->text, &end);
    return !*end;
}

static X51Json *readValue(Reader *reader, int depth) {
    skipSpace(reader);
    if (reader->place == reader->end || depth > DEEPEST) return NULL;
    X51Json *value = calloc(1, sizeof *value);
    if (!value) return NULL;
    char character = *reader->place;
    if (character == '{' || character == '[') {
        char close = character == '{' ? '}' : ']';
        X51Json **link = &value->first;
        value->kind = character == '{' ? X51JsonObject : X51JsonList;
        reader->place++;
        if (isNext(reader, close)) return value;
        do {
            char *name = NULL;
            if (value->kind == X51JsonObject && (!isNext(reader, '"') || !(name = readText(reader)) || !isNext(reader, ':'))) { free(name); goto failed; }
            *link = readValue(reader, depth + 1);
            if (!*link) { free(name); goto failed; }
            (*link)->name = name;
            link = &(*link)->next;
        } while (isNext(reader, ','));
        if (!isNext(reader, close)) goto failed;
        return value;
    }
    if (character == '"') {
        reader->place++;
        value->kind = X51JsonText;
        value->text = readText(reader);
        if (value->text) return value;
        goto failed;
    }
    static const struct { const char *word; enum X51JsonKind kind; } words[] = { { "null", X51JsonNull }, { "false", X51JsonFalse }, { "true", X51JsonTrue } };
    for (int index = 0; index < 3; index++) {
        size_t length = strlen(words[index].word);
        if ((size_t)(reader->end - reader->place) < length || memcmp(reader->place, words[index].word, length) != 0) continue;
        reader->place += length;
        value->kind = words[index].kind;
        return value;
    }
    value->kind = X51JsonNumber;
    if (readNumber(reader, value)) return value;
failed:
    x51FreeJson(value);
    return NULL;
}

X51Json *x51ReadJson(const char *text, size_t length) {
    Reader reader = { text, text + length };
    X51Json *value = readValue(&reader, 0);
    skipSpace(&reader);
    if (value && reader.place != reader.end) { x51FreeJson(value); return NULL; }
    return value;
}

void x51FreeJson(X51Json *value) {
    while (value) {
        X51Json *next = value->next;
        x51FreeJson(value->first);
        free(value->name);
        free(value->text);
        free(value);
        value = next;
    }
}

const X51Json *x51JsonMember(const X51Json *object, const char *name) {
    if (!object || object->kind != X51JsonObject) return NULL;
    for (const X51Json *member = object->first; member; member = member->next) if (strcmp(member->name, name) == 0) return member;
    return NULL;
}

const char *x51JsonTextOf(const X51Json *object, const char *name) {
    const X51Json *member = x51JsonMember(object, name);
    return member && member->kind == X51JsonText ? member->text : NULL;
}

double x51JsonNumberOf(const X51Json *object, const char *name, double otherwise) {
    const X51Json *member = x51JsonMember(object, name);
    return member && member->kind == X51JsonNumber ? member->number : otherwise;
}

int x51JsonIsTrue(const X51Json *object, const char *name) {
    const X51Json *member = x51JsonMember(object, name);
    return member && member->kind == X51JsonTrue;
}

void x51AddJson(X51Text *text, const X51Json *value) {
    switch (value->kind) {
    case X51JsonNull: x51AddText(text, "null"); break;
    case X51JsonFalse: x51AddText(text, "false"); break;
    case X51JsonTrue: x51AddText(text, "true"); break;
    case X51JsonNumber: x51AddText(text, value->text); break;
    case X51JsonText: x51AddJsonText(text, value->text); break;
    case X51JsonList: case X51JsonObject:
        x51AddText(text, value->kind == X51JsonList ? "[" : "{");
        for (const X51Json *part = value->first; part; part = part->next) {
            if (part != value->first) x51AddText(text, ",");
            if (value->kind == X51JsonObject) { x51AddJsonText(text, part->name); x51AddText(text, ":"); }
            x51AddJson(text, part);
        }
        x51AddText(text, value->kind == X51JsonList ? "]" : "}");
    }
}
