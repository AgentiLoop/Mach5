// Memory allocation, numbers, sorting, the environment and leaving.
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Threads.h"
#include "X51.h"

// MARK: - Allocation: one list of free pieces in address order, neighbours joined.

typedef struct FreeMemory { size_t byteCount; struct FreeMemory *next; } FreeMemory; // byteCount includes this header
#define HEADER_BYTES 16u        // keeps what malloc returns aligned for doubles
#define SMALLEST_GROWTH (64u * 1024)
// Between what a program keeps the heap has gaps, of which none may be long enough for something large, and it ends where
// shares begin. So once it is large, what is large and fits into no gap has memory of its own. The last one given back stays for the
// next: a page may want as much for every picture.
#define USUAL_HEAP (128u << 20)
#define LARGE (1u << 20)

static FreeMemory *firstFree;
static char *heapEnd;               // as far as it has grown; what lies behind that has memory of its own
static size_t heapBytes;
static FreeMemory *spare;           // such memory that nobody has
static int memoryLock;
void lockMemoryForFork(void) { lockWord(&memoryLock); }
void unlockMemoryAfterFork(void) { unlockWord(&memoryLock); }

static void addFree(FreeMemory *added) {
    FreeMemory *previous = NULL, *next = firstFree;
    while (next && next < added) { previous = next; next = next->next; }
    added->next = next;
    if (previous) previous->next = added; else firstFree = added;
    if (next && (char *)added + added->byteCount == (char *)next) { added->byteCount += next->byteCount; added->next = next->next; }
    if (previous && (char *)previous + previous->byteCount == (char *)added) { previous->byteCount += added->byteCount; previous->next = added->next; }
}

static void dropSpare(void) {
    if (spare) x51UnmapMemory(spare);
    spare = NULL;
}

static FreeMemory *takeOwn(size_t needed) {
    FreeMemory *own = spare;
    if (own && own->byteCount >= needed && own->byteCount - needed <= needed / 4) { spare = NULL; return own; }
    own = x51MapMemory(needed);
    if (!own && spare) { dropSpare(); own = x51MapMemory(needed); }
    if (own) own->byteCount = needed;
    return own;
}

static void *takeFree(size_t byteCount) {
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
        if (hasGrown) return NULL;
        if (needed >= LARGE && heapBytes >= USUAL_HEAP) {
            FreeMemory *own = takeOwn(needed);
            if (own) return (char *)own + HEADER_BYTES;
        }
        size_t growth = needed > SMALLEST_GROWTH ? needed : SMALLEST_GROWTH;
        FreeMemory *grown = sbrk((intptr_t)growth);
        if (grown == (void *)-1) return NULL;
        heapEnd = (char *)grown + growth;
        heapBytes += growth;
        grown->byteCount = growth;
        addFree(grown);
    }
}

void *malloc(size_t byteCount) {
    void *memory = NULL;
    if (byteCount <= 0x40000000) {
        lockWord(&memoryLock);
        memory = takeFree(byteCount);
        unlockWord(&memoryLock);
    }
    if (!memory) errno = ENOMEM;
    return memory;
}

void x51ForgetFreeMemory(void) {
    lockWord(&memoryLock);
    dropSpare();
    for (FreeMemory *piece = firstFree; piece; piece = piece->next) if (piece->byteCount >= SMALLEST_GROWTH) x51ForgetMemory(piece + 1, piece->byteCount - sizeof *piece);
    unlockWord(&memoryLock);
}

void free(void *memory) {
    if (!memory) return;
    FreeMemory *piece = (FreeMemory *)((char *)memory - HEADER_BYTES);
    lockWord(&memoryLock);
    if ((char *)piece >= heapEnd) { dropSpare(); spare = piece; } else addFree(piece);
    unlockWord(&memoryLock);
}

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
    if (!moved) moved = malloc(byteCount);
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

// Whole numbers of any size a double can need, lowest word first, for reading one exactly.
#define LONG_WORDS 50
#define DIGIT_LIMIT 60          // more cannot change which double is nearest, except as a hair more
typedef struct { uint32_t words[LONG_WORDS]; } LongNumber;

static void multiplyLong(LongNumber *number, uint32_t factor, uint32_t added) {
    uint64_t carry = added;
    for (int index = 0; index < LONG_WORDS; index++) { carry += (uint64_t)number->words[index] * factor; number->words[index] = (uint32_t)carry; carry >>= 32; }
}
static int bitsOfLong(const LongNumber *number) {
    for (int index = LONG_WORDS - 1; index >= 0; index--) for (int bit = 31; number->words[index] && bit >= 0; bit--) if (number->words[index] >> bit & 1) return index * 32 + bit + 1;
    return 0;
}
static void shiftLongUp(LongNumber *number, int count) {
    for (int index = LONG_WORDS - 1; index >= 0; index--) {
        int from = index - count / 32;
        uint32_t high = from >= 0 ? number->words[from] : 0, low = from >= 1 ? number->words[from - 1] : 0;
        number->words[index] = count % 32 ? high << count % 32 | low >> (32 - count % 32) : high;
    }
}
static int isSmaller(const LongNumber *left, const LongNumber *right) {
    for (int index = LONG_WORDS - 1; index >= 0; index--) if (left->words[index] != right->words[index]) return left->words[index] < right->words[index];
    return 0;
}

// The double nearest to digits * 10^exponent; digits is not 0.
static double nearestDouble(LongNumber *digits, int exponent) {
    union { uint64_t bits; double value; } result = { 0 };
    LongNumber divisor = { { 1 } };
    for (; exponent > 0; exponent--) multiplyLong(digits, 10, 0);
    for (; exponent < 0; exponent++) multiplyLong(&divisor, 10, 0);
    // 64 bits of the quotient of the two, and whether there was more.
    int shift = 63 - (bitsOfLong(digits) - bitsOfLong(&divisor));
    if (shift > 0) shiftLongUp(digits, shift); else shiftLongUp(&divisor, -shift);
    shiftLongUp(&divisor, 63);
    uint64_t quotient = 0;
    for (int step = 0; step < 64; step++) {
        quotient <<= 1;
        if (!isSmaller(digits, &divisor)) {
            uint64_t borrow = 0;
            for (int index = 0; index < LONG_WORDS; index++) {
                uint64_t difference = (uint64_t)digits->words[index] - divisor.words[index] - borrow;
                digits->words[index] = (uint32_t)difference;
                borrow = difference >> 63;
            }
            quotient |= 1;
        }
        for (int index = 0; index < LONG_WORDS; index++) divisor.words[index] = divisor.words[index] >> 1 | (index + 1 < LONG_WORDS ? divisor.words[index + 1] << 31 : 0);
    }
    int isMore = bitsOfLong(digits) != 0, power = 63 - shift;
    if (!(quotient >> 63)) { quotient <<= 1; power--; }
    if (power > 1023) { result.bits = 0x7FF0000000000000ull; return result.value; }
    int dropped = power < -1022 ? 11 - 1022 - power : 11;     // a very small one has fewer bits
    if (dropped > 64) return 0;
    uint64_t kept = dropped == 64 ? 0 : quotient >> dropped, half = 1ull << (dropped - 1), rest = dropped == 64 ? quotient : quotient & ((1ull << dropped) - 1);
    if (rest > half || (rest == half && (isMore || kept & 1))) kept++;
    // The highest bit is not kept in a double but adds one to the exponent; so does rounding up to it.
    result.bits = power < -1022 ? kept : ((uint64_t)(power + 1022) << 52) + kept;
    return result.value;
}

double strtod(const char *text, char **end) {
    const char *start = text;
    while (isspace(*text)) text++;
    int isNegative = *text == '-', digitCount = 0, usedCount = 0, exponent = 0, isMore = 0, isBehindPoint = 0;
    if (*text == '-' || *text == '+') text++;
    // Most have few digits, and then a double holds them, and the power of ten, exactly.
    static const double tens[] = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    double few = 0;
    const char *place = text;
    for (; digitCount < 16 && (isdigit(*place) || (*place == '.' && !isBehindPoint)); place++) {
        if (*place == '.') { isBehindPoint = 1; continue; }
        few = few * 10 + (*place - '0');
        digitCount++;
        exponent -= isBehindPoint;
    }
    if (digitCount && digitCount < 16) {
        if ((*place | 32) == 'e' && (isdigit(place[1]) || ((place[1] == '-' || place[1] == '+') && isdigit(place[2])))) {
            long stated = strtol(place + 1, (char **)&place, 10);
            exponent += stated > 1000 ? 1000 : stated < -1000 ? -1000 : (int)stated;
        }
        if (exponent >= -22 && exponent <= 22) {
            if (end) *end = (char *)place;
            few = exponent < 0 ? few / tens[-exponent] : few * tens[exponent];
            return isNegative ? -few : few;
        }
    }
    digitCount = exponent = isBehindPoint = 0;
    LongNumber digits = { { 0 } };
    for (;; text++) {
        if (*text == '.' && !isBehindPoint) { isBehindPoint = 1; continue; }
        if (!isdigit(*text)) break;
        digitCount++;
        if (usedCount == DIGIT_LIMIT) {
            isMore |= *text != '0';
            exponent += !isBehindPoint;
            continue;
        }
        multiplyLong(&digits, 10, (uint32_t)(*text - '0'));
        if (usedCount || *text != '0') usedCount++;
        exponent -= isBehindPoint;
    }
    if (!digitCount) { if (end) *end = (char *)start; return 0; }
    if ((*text | 32) == 'e' && (isdigit(text[1]) || ((text[1] == '-' || text[1] == '+') && isdigit(text[2])))) {
        long stated = strtol(text + 1, (char **)&text, 10);
        exponent += stated > 100000 ? 100000 : stated < -100000 ? -100000 : (int)stated;
    }
    if (end) *end = (char *)text;
    union { uint64_t bits; double value; } endless = { 0x7FF0000000000000ull };
    double value;
    if (!usedCount || usedCount + exponent < -330) value = 0;
    else if (usedCount + exponent > 310) value = endless.value;
    else {
        if (isMore) { multiplyLong(&digits, 10, 1); exponent--; }
        value = nearestDouble(&digits, exponent);
    }
    return isNegative ? -value : value;
}
double atof(const char *text) { return strtod(text, NULL); }
#undef abs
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

#ifdef __powerpc__
// Between 64-bit numbers and doubles, which its instructions do not go.
double __floatundidf(uint64_t number) { return (double)(uint32_t)(number >> 32) * 4294967296.0 + (double)(uint32_t)number; }
float __floatundisf(uint64_t number) {
    if (number >> 53) number = (number & ~0x7FFull) | ((number & 0x7FF) != 0) << 11;      // what a double has no room for, as one bit: it is rounded once
    return (float)__floatundidf(number);
}
double __floatdidf(int64_t number) { return (double)(int32_t)(number >> 32) * 4294967296.0 + (double)(uint32_t)number; }
uint64_t __fixunsdfdi(double number) {
    if (!(number >= 1)) return 0;
    if (number >= 18446744073709551616.0) return ~0ull;
    uint32_t high = (uint32_t)(number / 4294967296.0);
    return (uint64_t)high << 32 | (uint32_t)(number - (double)high * 4294967296.0);
}
uint64_t __fixunssfdi(float number) { return __fixunsdfdi(number); }
int64_t __fixdfdi(double number) {
    if (number >= 9223372036854775808.0) return 0x7FFFFFFFFFFFFFFF;
    if (number < -9223372036854775808.0) return -0x7FFFFFFFFFFFFFFF - 1;
    return number < 0 ? (int64_t)(0 - __fixunsdfdi(-number)) : (int64_t)__fixunsdfdi(number);
}
#endif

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
