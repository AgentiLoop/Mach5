// Memory, text and addresses.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

// MARK: - Memory

#define PIECE_BYTES 65536u

typedef struct PoolPiece { struct PoolPiece *next; size_t used, capacity, unused; } PoolPiece;    // a multiple of 16 bytes

static void *needed(void *memory) {
    if (memory) return memory;
    fprintf(stderr, "webpage: there is no memory left for this page\n");
    exit(1);
}

void *takeFromPool(Pool *pool, size_t byteCount) {
    PoolPiece *piece = pool->pieces;
    byteCount = (byteCount + 15) & ~(size_t)15;
    if (!piece || piece->capacity - piece->used < byteCount) {
        size_t capacity = byteCount > PIECE_BYTES / 4 ? byteCount : PIECE_BYTES;
        piece = needed(calloc(1, sizeof *piece + capacity));
        piece->capacity = capacity;
        pool->pieceCount += (int)(capacity / PIECE_BYTES) + 1;
        if (capacity == byteCount && pool->pieces) { // a large thing on its own; the open piece stays in front
            piece->next = pool->pieces->next;
            pool->pieces->next = piece;
        } else {
            piece->next = pool->pieces;
            pool->pieces = piece;
        }
    }
    void *memory = (char *)(piece + 1) + piece->used;
    piece->used += byteCount;
    return memory;
}

char *copyToPool(Pool *pool, const char *text, size_t length) {
    char *copy = takeFromPool(pool, length + 1);
    memcpy(copy, text, length);
    return copy;
}

void emptyPool(Pool *pool) {
    for (PoolPiece *piece = pool->pieces, *next; piece; piece = next) { next = piece->next; free(piece); }
    pool->pieces = NULL;
    pool->pieceCount = 0;
}

void addToBuffer(Buffer *buffer, const void *bytes, size_t count) {
    if (buffer->length + count + 1 > buffer->capacity) {
        buffer->capacity = (buffer->length + count + 1) * 2;
        buffer->bytes = needed(realloc(buffer->bytes, buffer->capacity));
    }
    memcpy(buffer->bytes + buffer->length, bytes, count);
    buffer->length += count;
    buffer->bytes[buffer->length] = 0;
}

void reserveBuffer(Buffer *buffer, size_t length) {
    if (length + 1 <= buffer->capacity) return;
    buffer->bytes = needed(realloc(buffer->bytes, length + 1));
    buffer->capacity = length + 1;
}

void freeBuffer(Buffer *buffer) { free(buffer->bytes); memset(buffer, 0, sizeof *buffer); }

void *growList(void *list, int count, size_t size) {
    if (count & (count - 1)) return list;       // room is made at every power of two
    if (count && count < 16) return list;
    return needed(realloc(list, (size_t)(count ? count * 2 : 16) * size));
}

// MARK: - Characters

void addCharacter(Buffer *buffer, unsigned character) {
    char bytes[4];
    int count = 0;
    if (character < 0x80) bytes[count++] = (char)character;
    else {
        if (character < 0x800) bytes[count++] = (char)(0xC0 | character >> 6);
        else {
            if (character < 0x10000) bytes[count++] = (char)(0xE0 | character >> 12);
            else { bytes[count++] = (char)(0xF0 | character >> 18); bytes[count++] = (char)(0x80 | (character >> 12 & 63)); }
            bytes[count++] = (char)(0x80 | (character >> 6 & 63));
        }
        bytes[count++] = (char)(0x80 | (character & 63));
    }
    addToBuffer(buffer, bytes, (size_t)count);
}

unsigned nextCharacter(const char **text) {
    const unsigned char *bytes = (const unsigned char *)*text;
    unsigned character = *bytes++;
    if (character >= 0x80) {
        int more = character >= 0xF0 && character < 0xF5 ? 3 : character >= 0xE0 && character < 0xF0 ? 2 : character >= 0xC2 && character < 0xE0 ? 1 : 0;
        unsigned value = more == 3 ? character & 7 : more == 2 ? character & 15 : character & 31;
        character = 0xFFFD;
        for (int index = 0; index < more; index++) {
            if ((bytes[index] & 0xC0) != 0x80) { more = 0; break; }
            value = value << 6 | (bytes[index] & 63u);
        }
        if (more && value >= (more == 1 ? 0x80u : more == 2 ? 0x800u : 0x10000u) && value < 0x110000 && (value < 0xD800 || value > 0xDFFF)) { character = value; bytes += more; }
    }
    *text = (const char *)bytes;
    return character;
}

int isBlank(char character) { return character == ' ' || character == '\n' || character == '\t' || character == '\r' || character == '\f'; }

int isAmong(const char *word, const char *words) {
    if (!*word) return 0;
    for (const char *place = words; *place;) {
        size_t same = 0;
        while (word[same] && place[same] == word[same]) same++;
        if (!word[same] && (!place[same] || place[same] == ' ')) return 1;
        while (*place && *place != ' ') place++;
        while (*place == ' ') place++;
    }
    return 0;
}

int isSameWord(const char *left, const char *right) {
    while (*left && tolower((unsigned char)*left) == tolower((unsigned char)*right)) { left++; right++; }
    return !*left && !*right;
}

// Letters that are two in one become two: Meridian does not have them.
const char *splitLetters(Pool *pool, const char *text) {
    if (!strpbrk(text, "\xC3\xC5\xE2\xEF")) return text;
    static const struct { const char *one, *two; } pairs[] = {
        { "\xC3\xA6", "ae" }, { "\xC3\x86", "AE" }, { "\xC5\x93", "oe" }, { "\xC5\x92", "OE" }, { "\xE2\x84\xA2", "TM" }, { "\xEF\xAC\x81", "fi" }, { "\xEF\xAC\x82", "fl" }
    };
    for (size_t index = 0; index < sizeof pairs / sizeof pairs[0]; index++) {
        while (strstr(text, pairs[index].one)) {
            Buffer changed = { 0 };
            for (const char *place; (place = strstr(text, pairs[index].one)); text = place + strlen(pairs[index].one)) {
                addToBuffer(&changed, text, (size_t)(place - text));
                addToBuffer(&changed, pairs[index].two, 2);
            }
            addToBuffer(&changed, text, strlen(text));
            text = copyToPool(pool, changed.bytes, changed.length);
            freeBuffer(&changed);
        }
    }
    return text;
}

void writePlainText(const char *text, char *plain, size_t capacity) {
    static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
    size_t length = 0;
    while (*text && length + 4 < capacity) {
        unsigned character = nextCharacter(&text);
        const char *written = NULL;
        if (character == 0x2026) written = "...";
        if (character == 0x2018 || character == 0x2019) character = '\'';
        if (character == 0x201C || character == 0x201D) character = '"';
        if (character >= 0x2010 && character <= 0x2015) character = '-';
        if (character == 0xB7 || character == 0x2022) character = '*';
        if (character == 0xA0 || character < ' ') character = ' ';
        if (character >= 0xC0 && character <= 0xFF) character = (unsigned char)latin[character - 0xC0];
        if (written) { strcpy(plain + length, written); length += strlen(written); }
        else if (character != ' ' || (length && plain[length - 1] != ' ')) plain[length++] = character < 127 ? (char)character : '?';
    }
    while (length && plain[length - 1] == ' ') length--;
    plain[length] = 0;
}

// MARK: - Addresses

int decodeInside(const char *address, Buffer *bytes) {
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const char *comma = strncmp(address, "data:", 5) == 0 ? strchr(address, ',') : NULL;
    if (!comma) return 0;
    int isCoded = comma - address >= 7 && strncmp(comma - 7, ";base64", 7) == 0, count = 0;
    uint32_t bits = 0;
    addToBuffer(bytes, "", 0);
    for (const char *from = comma + 1; *from; from++) {
        char byte = *from;
        if (byte == '%' && isxdigit((unsigned char)from[1]) && isxdigit((unsigned char)from[2])) { char digits[3] = { from[1], from[2], 0 }; byte = (char)strtoul(digits, NULL, 16); from += 2; }
        if (isCoded) {
            const char *letter = byte ? strchr(letters, byte) : NULL;
            if (!letter) continue;
            bits = bits << 6 | (uint32_t)(letter - letters);
            count += 6;
            if (count < 8) continue;
            count -= 8;
            byte = (char)(bits >> count);
        }
        addToBuffer(bytes, &byte, 1);
    }
    return 1;
}

static size_t schemeLength(const char *text) {
    size_t length = 0;
    if (!isalpha((unsigned char)*text)) return 0;
    while (isalnum((unsigned char)text[length]) || text[length] == '+' || text[length] == '-' || text[length] == '.') length++;
    return text[length] == ':' ? length : 0;
}

// Takes "." and ".." out of a path that begins with a slash.
static void straightenPath(char *path) {
    char *end = path + strcspn(path, "?#"), *to = path;
    for (char *from = path; from < end;) {
        char *next = from + 1;
        while (next < end && *next != '/') next++;
        size_t length = (size_t)(next - from);
        int isHere = length == 2 && from[1] == '.', isUp = length == 3 && from[1] == '.' && from[2] == '.';
        if (isUp) while (to > path && *--to != '/') {}
        if (!isHere && !isUp) { memmove(to, from, length); to += length; }
        else if (next == end) *to++ = '/';
        from = next;
    }
    memmove(to, end, strlen(end) + 1);
}

int resolveAddress(const char *base, const char *reference, char *address, size_t capacity) {
    Buffer whole = { 0 };
    while (isBlank(*reference)) reference++;
    size_t length = strlen(reference), scheme = schemeLength(reference);
    while (length && isBlank(reference[length - 1])) length--;
    if (!scheme) {
        size_t baseScheme = schemeLength(base);
        if (!baseScheme) return 0;
        const char *afterScheme = base + baseScheme + 1, *path = afterScheme;
        if (strncmp(path, "//", 2) == 0) path += 2 + strcspn(path + 2, "/?#");
        else if (reference[0] != '#' && path[0] != '/') return 0;     // about:start and the like lead nowhere else
        const char *question = path + strcspn(path, "?#"), *mark = path + strcspn(path, "#"), *kept = question;
        if (strncmp(reference, "//", 2) == 0) kept = afterScheme;
        else if (reference[0] == '/') kept = path;
        else if (reference[0] == '#' || !length) kept = mark;
        else if (reference[0] != '?') { while (kept > path && kept[-1] != '/') kept--; }
        addToBuffer(&whole, base, (size_t)(kept - base));
        if (kept == path && length && !strchr("/?#", reference[0])) addToBuffer(&whole, "/", 1);
    }
    for (size_t index = 0; index < length; index++) {
        char character = reference[index];
        if (character == '\n' || character == '\r' || character == '\t') continue;
        if (character == ' ') addToBuffer(&whole, "%20", 3); else addToBuffer(&whole, &character, 1);
    }
    int fits = whole.length && whole.length + 1 < capacity;
    if (fits) {
        size_t start = schemeLength(whole.bytes) + 1;
        for (size_t index = 0; index < start; index++) whole.bytes[index] = (char)tolower((unsigned char)whole.bytes[index]);
        if (strncmp(whole.bytes + start, "//", 2) == 0) {
            start += 2 + strcspn(whole.bytes + start + 2, "/?#");
            if (whole.bytes[start] == '/') straightenPath(whole.bytes + start);
        }
        strcpy(address, whole.bytes);
    }
    freeBuffer(&whole);
    return fits;
}
