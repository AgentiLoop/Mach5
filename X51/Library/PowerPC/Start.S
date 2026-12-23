// Where a program begins: r3 the argument count, r4 the arguments, r5 the environment.
#include "RegisterNames.h"
#define RETURN_FROM_SIGNAL 8     // X51CallReturnFromSignal
    .text
    .globl programStart
programStart:
    li      r0, 0
    stwu    r0, -16(r1)
    lis     r6, environ@ha
    stw     r5, environ@l(r6)
    bl      main
    bl      exit
1:  b       1b

// A signal handler returns here; the kernel puts back what it interrupted.
    .globl signalTrampoline
signalTrampoline:
    li      r0, RETURN_FROM_SIGNAL
    sc
