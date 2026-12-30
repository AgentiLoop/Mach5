// What the PlayStation 2's processors calculate with: 128 bits, seen as numbers of any size, and floats without infinity.
#ifndef QUAD_H
#define QUAD_H

#include <stdint.h>
#include <string.h>

typedef union { uint64_t d[2]; int64_t sd[2]; uint32_t w[4]; int32_t sw[4]; uint16_t h[8]; int16_t sh[8]; uint8_t b[16]; int8_t sb[16]; } Quad;

// Neither infinity nor "no number" is there: those patterns are numbers, taken here as the largest one. What is too small is 0.
static inline float ps2Float(uint32_t bits) {
    uint32_t power = bits & 0x7F800000u;
    if (!power) bits &= 0x80000000u; else if (power == 0x7F800000u) bits = (bits & 0x80000000u) | 0x7F7FFFFFu;
    float value;
    memcpy(&value, &bits, 4);
    return value;
}
static inline uint32_t ps2Bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, 4);
    uint32_t power = bits & 0x7F800000u;
    return !power ? bits & 0x80000000u : power == 0x7F800000u ? (bits & 0x80000000u) | 0x7F7FFFFFu : bits;
}
static inline int32_t ps2Whole(uint32_t bits, float times) { // towards 0, and as near as there is a whole number
    double value = (double)ps2Float(bits) * (double)times;
    return value >= 2147483647.0 ? 0x7FFFFFFF : value <= -2147483648.0 ? (int32_t)0x80000000u : (int32_t)value;
}

// They round towards 0. This makes the computer do it too, and gives back how it did it before.
static inline uint64_t ps2Round(void) {
#ifdef __aarch64__
    uint64_t before;
    __asm__ volatile("mrs %0, fpcr" : "=r"(before));
    __asm__ volatile("msr fpcr, %0" :: "r"(before | 3u << 22 | 1u << 24));
    return before;
#else
    return 0;
#endif
}
static inline void ps2RoundAsBefore(uint64_t before) {
#ifdef __aarch64__
    __asm__ volatile("msr fpcr, %0" :: "r"(before));
#endif
}
#endif
