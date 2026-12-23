// Where a program begins: x0 the argument count, x1 the arguments, x2 the environment.
#define RETURN_FROM_SIGNAL 8     // X51CallReturnFromSignal
    .text
    .globl programStart
programStart:
    mov     x29, xzr
    mov     x30, xzr
    adrp    x3, environ
    str     x2, [x3, :lo12:environ]
    bl      main
    bl      exit
1:  b       1b

// A signal handler returns here; the kernel puts back what it interrupted.
    .globl signalTrampoline
signalTrampoline:
    mov     x8, #RETURN_FROM_SIGNAL
    svc     #0
