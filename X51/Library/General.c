// Memory allocation, numbers, sorting, the environment and leaving.
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// MARK: - Allocation: one list of free pieces in address order, neighbours joined.

typedef struct FreeMemory { size_t byteCount; struct FreeMemory *next; } FreeMemory; // byteCount includes this header
#define HEADER_BYTES 16u        // keeps what malloc returns aligned for doubles
#define SMALLEST_GROWTH (64u * 1024)

static FreeMemory *firstFree;

static void addFree(FreeMemory *added) {
    FreeMemory *previous = NULL, *next = firstFree;
    while (next && next < added) { previous = next; next = next->next; }
    added->next = next;
    if (previous) previous->next = added; else firstFree = added;
    if (next && (char *)added + added->byteCount == (char *)next) { added->byteCount += next->byteCount; added->next = next->next; }
    if (previous && (char *)previous + previous->byteCount == (char *)added) { previous->byteCount += added->byteCount; previous->next = added->next; }
}

void *malloc(size_t byteCount) {
    if (byteCount > 0x40000000) { errno = ENOMEM; return NULL; }
    size_t needed = (byteCount + HEADER_BYTES + 15) & ~(size_t)15;
    for (int hasGrown = 0;; hasGrown = 1) {
        for (FreeMemory **link = &firstFree; *link; link = &(*link)->next) {
            FreeMemory *piece = *link;
            if (piece->byteCount < needed) continue;
            if (piece->byteCount - needed >= 32) {
                FreeMemory *rest = (FreeMemory *)((char *)piece + needed);
                rest->byteCount = piece->byteCount - needed;
                rest->next = piece->next;
                *link = rest;
                piece->byteCount = needed;
            } else {
                *link = piece->next;
            }
            return (char *)piece + HEADER_BYTES;
        }
        if (hasGrown) { errno = ENOMEM; return NULL; }
        size_t growth = needed > SMALLEST_GROWTH ? needed : SMALLEST_GROWTH;
        FreeMemory *grown = sbrk((intptr_t)growth);
        if (grown == (void *)-1) { errno = ENOMEM; return NULL; }
        grown->byteCount = growth;
        addFree(grown);
    }
}

void free(void *memory) { if (memory) addFree((FreeMemory *)((char *)memory - HEADER_BYTES)); }

void *calloc(size_t count, size_t size) {
    if (size && count > 0x40000000 / size) { errno = ENOMEM; return NULL; }
    void *memory = malloc(count * size);
    return memory ? memset(memory, 0, count * size) : NULL;
}

void *realloc(void *memory, size_t byteCount) {
    if (!memory) return malloc(byteCount);
    size_t available = ((FreeMemory *)((char *)memory - HEADER_BYTES))->byteCount - HEADER_BYTES;
    if (byteCount <= available) return memory;
    void *moved = malloc(byteCount > available * 2 ? byteCount : available * 2);
    if (!moved) return NULL;
    memcpy(moved, memory, available);
    free(memory);
    return moved;
}

// MARK: - Numbers

unsigned long strtoul(const char *text, char **end, int base) {
    const char *start = text;
    while (isspace(*text)) text++;
    int isNegative = *text == '-';
    if (*text == '-' || *text == '+') text++;
    if ((base == 0 || base == 16) && text[0] == '0' && (text[1] | 32) == 'x' && isxdigit(text[2])) { text += 2; base = 16; }
    else if (base == 0) base = text[0] == '0' ? 8 : 10;
    unsigned long value = 0;
    int digitCount = 0;
    for (;; text++, digitCount++) {
        int digit = isdigit(*text) ? *text - '0' : isalpha(*text) ? tolower(*text) - 'a' + 10 : 99;
        if (digit >= base) break;
        value = value * (unsigned long)base + (unsigned long)digit;
    }
    if (end) *end = (char *)(digitCount ? text : start);
    return isNegative ? 0ul - value : value;
}
long strtol(const char *text, char **end, int base) { return (long)strtoul(text, end, base); }
int atoi(const char *text) { return (int)strtol(text, NULL, 10); }

double strtod(const char *text, char **end) {
    const char *start = text;
    while (isspace(*text)) text++;
    int isNegative = *text == '-', digitCount = 0, exponent = 0;
    if (*text == '-' || *text == '+') text++;
    double value = 0;
    for (; isdigit(*text); text++, digitCount++) value = value * 10 + (*text - '0');
    if (*text == '.') for (text++; isdigit(*text); text++, digitCount++, exponent--) value = value * 10 + (*text - '0');
    if (!digitCount) { if (end) *end = (char *)start; return 0; }
    if ((*text | 32) == 'e' && (isdigit(text[1]) || ((text[1] == '-' || text[1] == '+') && isdigit(text[2])))) exponent += (int)strtol(text + 1, (char **)&text, 10);
    double scale = 1, factor = 10;
    for (int remaining = exponent < 0 ? -exponent : exponent; remaining; remaining >>= 1, factor *= factor) if (remaining & 1) scale *= factor;
    value = exponent < 0 ? value / scale : value * scale;
    if (end) *end = (char *)text;
    return isNegative ? -value : value;
}
double atof(const char *text) { return strtod(text, NULL); }
int abs(int value) { return value < 0 ? -value : value; }

static uint32_t randomState = 1;
void srand(unsigned seed) { randomState = seed; }
int rand(void) {
    randomState = randomState * 0x5851F42Du + 0x14057B7Fu;
    uint32_t mixed = (randomState ^ randomState >> 15) * 0x2C1B3C6Du;
    return (int)((mixed ^ mixed >> 12) & RAND_MAX);
}

// 64-bit division, which the compiler calls for by these names.
static uint64_t divide(uint64_t dividend, uint64_t divisor, uint64_t *remainder) {
    if (dividend >> 32 == 0 && divisor >> 32 == 0) {
        *remainder = (uint32_t)dividend % (uint32_t)divisor;
        return (uint32_t)dividend / (uint32_t)divisor;
    }
    uint64_t quotient = 0, partial = 0;
    for (int bit = 63; bit >= 0; bit--) {
        partial = partial << 1 | (dividend >> bit & 1);
        if (partial >= divisor) { partial -= divisor; quotient |= 1ull << bit; }
    }
    *remainder = partial;
    return quotient;
}
uint64_t __udivdi3(uint64_t dividend, uint64_t divisor) { uint64_t remainder; return divide(dividend, divisor, &remainder); }
uint64_t __umoddi3(uint64_t dividend, uint64_t divisor) { uint64_t remainder; divide(dividend, divisor, &remainder); return remainder; }
int64_t __divdi3(int64_t dividend, int64_t divisor) {
    uint64_t quotient = __udivdi3(dividend < 0 ? 0 - (uint64_t)dividend : (uint64_t)dividend, divisor < 0 ? 0 - (uint64_t)divisor : (uint64_t)divisor);
    return (dividend < 0) != (divisor < 0) ? (int64_t)(0 - quotient) : (int64_t)quotient;
}
int64_t __moddi3(int64_t dividend, int64_t divisor) {
    uint64_t remainder = __umoddi3(dividend < 0 ? 0 - (uint64_t)dividend : (uint64_t)dividend, divisor < 0 ? 0 - (uint64_t)divisor : (uint64_t)divisor);
    return dividend < 0 ? (int64_t)(0 - remainder) : (int64_t)remainder;
}

// MARK: - Sorting: a merge sort, so equal items keep their order

static void sortItems(char *items, char *space, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    if (count < 2) return;
    size_t half = count / 2, left = 0, right = half, position = 0;
    sortItems(items, space, half, size, compare);
    sortItems(items + half * size, space, count - half, size, compare);
    while (left < half && right < count) {
        size_t taken = compare(items + right * size, items + left * size) < 0 ? right++ : left++;
        memcpy(space + position++ * size, items + taken * size, size);
    }
    // Whatever is left of the right half is already in its place.
    memcpy(space + position * size, items + left * size, (half - left) * size);
    memcpy(items, space, (position + half - left) * size);
}
void qsort(void *items, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    char *space = malloc(count * size);
    if (!space) { fprintf(stderr, "qsort: out of memory\n"); abort(); }
    sortItems(items, space, count, size, compare);
    free(space);
}

// MARK: - The environment

static int environmentIsOurs;
static char **findVariable(const char *name, size_t length) {
    for (char **variable = environ; variable && *variable; variable++) if (strncmp(*variable, name, length) == 0 && (*variable)[length] == '=') return variable;
    return NULL;
}
char *getenv(const char *name) { char **variable = findVariable(name, strlen(name)); return variable ? *variable + strlen(name) + 1 : NULL; }
int setenv(const char *name, const char *value, int replaces) {
    size_t nameLength = strlen(name), valueLength = strlen(value);
    char **variable = findVariable(name, nameLength);
    if (variable && !replaces) return 0;
    char *text = malloc(nameLength + valueLength + 2);
    if (!text) return -1;
    memcpy(text, name, nameLength);
    text[nameLength] = '=';
    memcpy(text + nameLength + 1, value, valueLength + 1);
    if (variable) { *variable = text; return 0; }
    size_t count = 0;
    while (environ && environ[count]) count++;
    char **grown = realloc(environmentIsOurs ? environ : NULL, (count + 2) * sizeof *grown);
    if (!grown) { free(text); return -1; }
    if (!environmentIsOurs) memcpy(grown, environ, count * sizeof *grown);
    environmentIsOurs = 1;
    grown[count] = text;
    grown[count + 1] = NULL;
    environ = grown;
    return 0;
}
int unsetenv(const char *name) {
    char **variable = findVariable(name, strlen(name));
    if (variable) do variable[0] = variable[1]; while (*variable++);
    return 0;
}

// MARK: - Leaving

static void (*exitFunctions[32])(void);
static int exitFunctionCount;
int atexit(void (*function)(void)) {
    if (exitFunctionCount == 32) return -1;
    exitFunctions[exitFunctionCount++] = function;
    return 0;
}
void exit(int status) {
    while (exitFunctionCount) exitFunctions[--exitFunctionCount]();
    fflush(NULL);
    _exit(status);
}
void abort(void) {
    signal(SIGABRT, SIG_DFL);
    kill(getpid(), SIGABRT);
    _exit(127);
}
