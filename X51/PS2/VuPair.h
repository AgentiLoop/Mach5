// What Vu.c and VuCode.c have in common: a pair of instructions as it was understood.
#ifndef VUPAIR_H
#define VUPAIR_H

#include "Vu.h"

typedef int32_t Whole4 __attribute__((vector_size(16)));
typedef float Float4 __attribute__((vector_size(16)));
enum { DoesNothing, DoesAdd, DoesSubtract, DoesMultiply, DoesMultiplyAdd, DoesMultiplySubtract, DoesMost, DoesLeast, DoesOther };
enum { LowNothing, LowLoad, LowStore, LowLoadOn, LowStoreOn, LowMove, LowTurn, LowAdd, LowOther };
typedef struct {
    Whole4 mask, lowMask;
    uint32_t codes[2];
    int32_t number;                             // of the second one: how far it is to its place, or what it adds
    uint16_t second;                            // where the second factor is, in the structure
    uint8_t isKnown, does, low, isSame, toSum, hasFlags, from, to, written, writtenLow, lowFrom, lowTo, whole, parts, lowParts, waitsQ, waitsP, isLast, isNumber, waitCount;
    struct { uint8_t number, parts; } waits[4];
} Pair;

void vuLearn(Pair *pair, const uint32_t codes[2], int isVu1);
int vuLower(Vu *vu, uint32_t code, uint32_t at);        // does the second one; 0: there is no such instruction
int vuRunCode(Vu *vu, uint64_t most);       // as vuRun, for VU1, by machine code. -1: it cannot go on, and everything is as vuRun wants it for that
#endif
