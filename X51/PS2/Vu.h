// The Emotion Engine's vector units. VU0 is also a coprocessor of the main processor, whose instructions it gets one by one;
// both run programs of their own out of their own memory, with two instructions at a time.
#ifndef VU_H
#define VU_H

#include "Quad.h"

typedef struct Vu {
    Quad f[32], accumulator;
    uint16_t i[16];
    uint32_t mac, status, clip;         // what the last calculation said
    uint32_t q, p, immediate, random;   // floats as bits
    uint32_t start, breaks;             // CMSAR0 and FBRST
    uint8_t *memory, *program;
    uint32_t memoryMask, programMask;   // in bytes, less 1
    uint32_t pc, top, itop;
    int isVu1, isRunning;
    struct Vu *other;                   // VU1's registers are in VU0's memory
    // What a program is told later than it is known.
    uint64_t cycle, ready[32], qAt, pAt;        // ready: when a register can be read
    uint8_t written[32];                // which parts of it that is about
    uint32_t nextQ, nextP;
    struct { uint64_t at; uint32_t mac, status, clip; } later[8];
    uint32_t firstLater, laterCount, seenMac, seenStatus, seenClip;
    int branchAt;                       // instructions until it jumps, 0: none
    uint32_t branchTo;
    int changed; uint16_t before; uint64_t changedAt;      // the whole number that was just changed: a jump behind that sees the one before
    void (*kick)(void *context, uint32_t place);    // XGKICK: from there to the GS
    void (*settle)(void *context);      // VU0's: VU1 has to have done all that it was told, as somebody looks at it
    void *context;
    const char *unknown;
    // Machine code's (VuCode.c).
    int isNewProgram;                   // the memory for programs was written
    int isHandedOver;                   // it stopped in the middle, and vuRun goes on
    Quad held;
    uint32_t macs[6], clips[6];         // what a program sees now, and what it will next; from one block to another
    uint32_t noted[256];                // the same within one
} Vu;

void vuReset(Vu *vu);
void vuStart(Vu *vu, uint32_t place);   // in instructions
int vuRun(Vu *vu, uint64_t most);       // so many cycles at most; whether it goes on
int vuMacro(Vu *vu, uint32_t code);     // 0: there is no such instruction
uint32_t vuControl(const Vu *vu, int number);
void vuSetControl(Vu *vu, int number, uint32_t value);

double vuRoot(double value);
static inline int vuIsMore(uint32_t one, uint32_t other) { return (int32_t)one < 0 && (int32_t)other < 0 ? one < other : (int32_t)one > (int32_t)other; }
static inline uint32_t vuMost(uint32_t one, uint32_t other) { return vuIsMore(one, other) ? one : other; }
static inline uint32_t vuLeast(uint32_t one, uint32_t other) { return vuIsMore(one, other) ? other : one; }
#endif
