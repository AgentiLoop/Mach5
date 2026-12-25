// How a program calls the kernel on an Arm64 processor.
#ifndef X51_KERNEL_CALL_H
#define X51_KERNEL_CALL_H
#include <stdint.h>

static inline intptr_t callKernel(int number, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    register uint64_t callNumber __asm__("x8") = (uint64_t)number;
    register uint64_t first __asm__("x0") = a;
    register uint64_t second __asm__("x1") = b;
    register uint64_t third __asm__("x2") = c;
    register uint64_t fourth __asm__("x3") = d;
    __asm__ volatile("svc #0" : "+r"(first) : "r"(callNumber), "r"(second), "r"(third), "r"(fourth) : "memory");
    return (intptr_t)first;
}

// A register that is each thread's own.
static inline void *threadPointer(void) { void *value; __asm__ volatile("mrs %0, tpidr_el0" : "=r"(value)); return value; }
static inline void setThreadPointer(void *value) { __asm__ volatile("msr tpidr_el0, %0" :: "r"(value)); }

#endif
