// Products of large numbers, words of 32 bits, the lowest first. Column by column: a column's
// sum of products is kept in three words. Only for the library itself. They take as long
// whatever the numbers are.
#ifndef X51_LONG_NUMBERS_H
#define X51_LONG_NUMBERS_H
#include <stdint.h>

typedef struct { uint32_t low, middle, high; } Column;

static inline __attribute__((always_inline)) void addProduct(Column *sum, uint32_t a, uint32_t b) {
#ifdef __powerpc__
    uint32_t low, high;
    __asm__("mullw %3, %5, %6\n\tmulhwu %4, %5, %6\n\taddc %0, %0, %3\n\tadde %1, %1, %4\n\taddze %2, %2"
            : "+r"(sum->low), "+r"(sum->middle), "+r"(sum->high), "=&r"(low), "=&r"(high) : "r"(a), "r"(b) : "xer");
#else
    uint64_t product = (uint64_t)a * b, part = (uint64_t)sum->low + (uint32_t)product;
    sum->low = (uint32_t)part;
    part = (uint64_t)sum->middle + (product >> 32) + (part >> 32);
    sum->middle = (uint32_t)part;
    sum->high += (uint32_t)(part >> 32);
#endif
}

static inline __attribute__((always_inline)) void addColumn(Column *sum, const Column *other) {
    uint64_t part = (uint64_t)sum->low + other->low;
    sum->low = (uint32_t)part;
    part = (uint64_t)sum->middle + other->middle + (part >> 32);
    sum->middle = (uint32_t)part;
    sum->high += other->high + (uint32_t)(part >> 32);
}

static inline __attribute__((always_inline)) void addWord(Column *sum, uint32_t word) { addColumn(sum, &(Column){ word, 0, 0 }); }

static inline __attribute__((always_inline)) uint32_t nextColumn(Column *sum) { // the lowest word, which is finished
    uint32_t word = sum->low;
    *sum = (Column){ sum->middle, sum->high, 0 };
    return word;
}

// `result` has twice as many words, and is neither of the others. These are for any size, and for
// 8 and 12 words, where every step is written out by the compiler.
#define MULTIPLY(name, parameters, SIZE, HINT) \
static inline void name parameters { \
    Column sum = { 0, 0, 0 }; \
    HINT for (int column = 0; column < 2 * SIZE - 1; column++) { \
        int words = SIZE, first = column < words ? 0 : column - words + 1, last = column < words ? column : words - 1; \
        HINT for (int index = first; index <= last; index++) addProduct(&sum, a[index], b[column - index]); \
        result[column] = nextColumn(&sum); \
    } \
    result[2 * SIZE - 1] = sum.low; \
}
#define SQUARE(name, parameters, SIZE, HINT) \
static inline void name parameters { \
    Column sum = { 0, 0, 0 }; \
    HINT for (int column = 0; column < 2 * SIZE - 1; column++) { \
        int words = SIZE, first = column < words ? 0 : column - words + 1; \
        Column pairs = { 0, 0, 0 }; \
        HINT for (int index = first; index < (column + 1) / 2; index++) addProduct(&pairs, a[index], a[column - index]); \
        pairs = (Column){ pairs.low << 1, pairs.middle << 1 | pairs.low >> 31, pairs.high << 1 | pairs.middle >> 31 }; \
        addColumn(&sum, &pairs); \
        if (column % 2 == 0) addProduct(&sum, a[column / 2], a[column / 2]); \
        result[column] = nextColumn(&sum); \
    } \
    result[2 * SIZE - 1] = sum.low; \
}
#define WRITTEN_OUT _Pragma("clang loop unroll(full)")
MULTIPLY(multiplyWords, (uint32_t *result, const uint32_t *a, const uint32_t *b, int count), count, )
MULTIPLY(multiplyWords8, (uint32_t *result, const uint32_t *a, const uint32_t *b), 8, WRITTEN_OUT)
MULTIPLY(multiplyWords12, (uint32_t *result, const uint32_t *a, const uint32_t *b), 12, WRITTEN_OUT)
SQUARE(squareWords, (uint32_t *result, const uint32_t *a, int count), count, )
SQUARE(squareWords8, (uint32_t *result, const uint32_t *a), 8, WRITTEN_OUT)
SQUARE(squareWords12, (uint32_t *result, const uint32_t *a), 12, WRITTEN_OUT)
#endif
