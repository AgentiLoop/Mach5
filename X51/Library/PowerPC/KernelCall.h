// How a program calls the kernel on the PowerPC.
#ifndef X51_KERNEL_CALL_H
#define X51_KERNEL_CALL_H
#include <stdint.h>

static inline intptr_t callKernel(int number, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    register uint32_t callNumber __asm__("r0") = (uint32_t)number;
    register uintptr_t first __asm__("r3") = a;
    register uintptr_t second __asm__("r4") = b;
    register uintptr_t third __asm__("r5") = c;
    register uintptr_t fourth __asm__("r6") = d;
    __asm__ volatile("sc" : "+r"(first) : "r"(callNumber), "r"(second), "r"(third), "r"(fourth) : "memory");
    return (intptr_t)first;
}

// A register that is each thread's own: the compiler leaves r2 alone.
static inline void *threadPointer(void) { void *value; __asm__ volatile("mr %0, 2" : "=r"(value)); return value; }
static inline void setThreadPointer(void *value) { __asm__ volatile("mr 2, %0" :: "r"(value)); }

#endif
