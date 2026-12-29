// The SH-4 as machine code: what a program does from one place to the next jump that is always taken becomes a block of Arm64
// instructions, the first time it comes there, and blocks lead straight to each other. All registers of the SH-4 and the bank of
// floats in front are in registers all the time. What is not known here, or lies in no main memory, Sh4.c does, one instruction at a
// time (Sh4.help), and the block goes on behind it. The design is that of X51/Web/Jit/Sh4Code.h.
//
// Other than in Sh4.c, a program that reads or writes main memory at an odd place is not stopped.
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "Sh4.h"

#if defined __aarch64__ && defined __clang__
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <sys/mman.h>
#endif

// MARK: - Registers

// x0-x15: r0-r15. s16-s31: fr0-fr15. x16, x17, x30, v0-v7: for a moment. x18 is not ours.
enum { InCpu = 19, InRam, InBudget, InT, InPlaces, InMap, InPc, InPr, InSite, InTemp };
#define FLOAT(number) (16u + (number))
enum { GoesOn = 0, WantsStep = 1, WasHelped = 2 };      // why it has stopped, in place of a site: another block; sh4Next first; all is in the structure
enum { IsEqual, IsNotEqual, IsHigherSame, IsLower, IsOverflow = 6, IsNoOverflow, IsHigher, IsGreaterEqual = 10, IsLess, IsGreater, IsFlagless = 255 };

// MARK: - What is kept

#define CODE_WORDS (4u << 20)
#define MOST_BLOCKS 65536u
#define LONGEST 64                          // instructions of a block
#define ROOM 8000                           // words, which no block needs
#define PLACES 65536u                       // for each of the four modes, how much `fmov` moves and whether floats are doubles
#define LAST_PLACE 0xFFF000u                // no code from here on
typedef struct { uint32_t pc, count, at, late, next, nextInPage; uint8_t mode, isDead; } Block;      // count: of its instructions; late: where it stops before it has begun; next: + 1
typedef struct { uint64_t pc; const uint32_t *go; } Place;
struct Sh4Code {
    uint32_t *words;
    uint8_t *map;
    Place *places;
    Block *blocks;
    uint32_t used, first, leave, other, call, blockCount;       // other: stops for another block; call: goes to Sh4.help
    uint32_t heads[65536], pages[4096];     // + 1: of blocks with places of the same end, and those that begin in 4 KB
};

static void writeCode(Sh4Code *code, uint32_t at, const uint32_t *words, uint32_t count) {
    uint32_t *to = code->words + at;
#ifdef __APPLE__
    pthread_jit_write_protect_np(0);
    memcpy(to, words, count * 4);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(to, count * 4);
#else
    uint64_t kind;
    memcpy(to, words, count * 4);
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(kind));
    uintptr_t dataLine = 4u << (kind >> 16 & 15), codeLine = 4u << (kind & 15), end = (uintptr_t)(to + count);
    for (uintptr_t place = (uintptr_t)to & ~(dataLine - 1); place < end; place += dataLine) __asm__ volatile("dc cvau, %0" :: "r"(place) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t place = (uintptr_t)to & ~(codeLine - 1); place < end; place += codeLine) __asm__ volatile("ic ivau, %0" :: "r"(place) : "memory");
    __asm__ volatile("dsb ish; isb" ::: "memory");
#endif
}
static void lead(Sh4Code *code, uint32_t at, uint32_t to) { uint32_t word = 0x14000000u | ((to - at) & 0x3FFFFFF); writeCode(code, at, &word, 1); }

static void flush(Sh4Code *code) {
    for (uint32_t index = 0; index < 4 * PLACES; index++) code->places[index] = (Place){ ~0ull, code->words + code->other };
    memset(code->map, 0, 1u << 20);
    memset(code->heads, 0, sizeof code->heads);
    memset(code->pages, 0, sizeof code->pages);
    code->used = code->first;
    code->blockCount = 0;
}

// MARK: - Instructions

typedef struct { uint8_t kind, isInSlot, isLinked, address, from, size; uint32_t n, at, back, pc, done; } Aside;    // away from the straight way. done: how many instructions are behind it then
enum { ToHelp, ToQueue, ToStep, IsTaken, IsWaiting };
typedef struct {
    Sh4Code *code;
    uint32_t out[ROOM], count, n, pc, done;         // n, pc, done: of the instruction (in front of its jump, if it is behind one)
    Aside asides[LONGEST * 4];
    uint32_t calls[LONGEST];                        // where `left` belongs, and how many are done there
    uint32_t callsDone[LONGEST];
    int asideCount, callCount, isInSlot, isLinked, flag;    // flag: with which condition T has just been made, or IsFlagless
    int isPairs, isDouble;
} Maker;

static void out(Maker *m, uint32_t word) { if (m->count < ROOM) m->out[m->count++] = word; }
#define RRR(d, n, k) ((uint32_t)(k) << 16 | (uint32_t)(n) << 5 | (uint32_t)(d))
#define FIELD(name) ((uint32_t)offsetof(Sh4, name))
static void outNumber(Maker *m, uint32_t d, uint32_t value) {
    if (value >= 0xFFFF0000u) { out(m, 0x12800000u | (~value & 0xFFFF) << 5 | d); return; }
    if (value & 0xFFFF || !value) { out(m, 0x52800000u | (value & 0xFFFF) << 5 | d); if (value >> 16) out(m, 0x72A00000u | (value >> 16) << 5 | d); }
    else out(m, 0x52A00000u | (value >> 16) << 5 | d);
}
static void outMove(Maker *m, uint32_t d, uint32_t n) { if (d != n) out(m, 0x2A0003E0u | n << 16 | d); }
static void outAdd(Maker *m, uint32_t d, uint32_t n, int32_t by) { if (by >= 0) { if (by || d != n) out(m, 0x11000000u | (uint32_t)by << 10 | n << 5 | d); } else out(m, 0x51000000u | (uint32_t)-by << 10 | n << 5 | d); }
static void outLeft(Maker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x53000000u | (32 - by) % 32 << 16 | (31 - by) << 10 | n << 5 | d); }
static void outRight(Maker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x53007C00u | by << 16 | n << 5 | d); }
static void outRightSigned(Maker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x13007C00u | by << 16 | n << 5 | d); }
static void outTurn(Maker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x13800000u | n << 16 | by << 10 | n << 5 | d); }        // to the right
static void outLoad(Maker *m, uint32_t d, uint32_t field) { out(m, 0xB9400000u | field / 4 << 10 | InCpu << 5 | d); }
static void outStore(Maker *m, uint32_t d, uint32_t field) { out(m, 0xB9000000u | field / 4 << 10 | InCpu << 5 | d); }
static void outLoadLong(Maker *m, uint32_t d, uint32_t field) { out(m, 0xF9400000u | field / 8 << 10 | InCpu << 5 | d); }
static void outT(Maker *m, int when) { out(m, 0x1A9F07E0u | (uint32_t)(when ^ 1) << 12 | InT); m->flag = when; }
static void outCompare(Maker *m, uint32_t n, uint32_t k) { out(m, 0x6B00001Fu | RRR(0, n, k)); }
static void outCompareNothing(Maker *m, uint32_t n) { out(m, 0x7100001Fu | n << 5); }
static void outPair(Maker *m, uint32_t word, uint32_t a, uint32_t b, uint32_t n, uint32_t place) { out(m, word | (place & 127) << 15 | b << 10 | n << 5 | a); }

// The branch that comes next leads away. What is said there is known only when the block is done.
static int addAside(Maker *m, int kind) {
    Aside *aside = &m->asides[m->asideCount];
    *aside = (Aside){ .kind = (uint8_t)(m->isInSlot && kind < IsTaken ? ToStep : kind), .isInSlot = (uint8_t)m->isInSlot, .isLinked = (uint8_t)m->isLinked, .n = m->n, .at = m->count, .pc = m->pc, .done = m->done };
    return m->asideCount++;
}
static void endAsides(Maker *m, int first) { for (int index = first; index < m->asideCount; index++) m->asides[index].back = m->count; }

// w17 becomes where the address in a register is in the main memory, if it is there.
static int outPlace(Maker *m, uint32_t address, int kind) {
    out(m, 0x531A7000u | address << 5 | 17);        // ubfx w17, address, #26, #3
    out(m, 0x71000C1Fu | 17 << 5);
    int aside = addAside(m, kind);
    out(m, 0x54000000u | IsNotEqual);
    out(m, 0x12005C00u | address << 5 | 17);        // and w17, address, #0xFFFFFF
    return aside;
}
enum { LoadByte = 0x38E04800, LoadHalf = 0x78E04800, LoadWord = 0xB8604800, StoreByte = 0x38204800, StoreHalf = 0x78204800, StoreWord = 0xB8204800 };
#define LoadFloat 0xBC604800u
#define StoreFloat 0xBC204800u
#define LoadTwo 0xFC604800u
#define StoreTwo 0xFC204800u
static void outRead(Maker *m, uint32_t how, uint32_t to, uint32_t address) {
    int first = m->asideCount;
    outPlace(m, address, ToHelp);
    out(m, how | 17 << 16 | InRam << 5 | to);
    endAsides(m, first);
}
static void outMayWrite(Maker *m) { // where blocks come from, Sh4.c does it, and has them forgotten
    outRight(m, 30, 17, 4);
    out(m, 0x38604800u | 30 << 16 | InMap << 5 | 30);
    addAside(m, ToHelp);
    out(m, 0x35000000u | 30);
}
// field: what is written, if it is in no register, or 0
static void outWrite(Maker *m, uint32_t how, uint32_t from, uint32_t address, uint32_t field) {
    int first = m->asideCount, isQueue = !field && !m->isInSlot && (how == StoreWord || how == StoreFloat), aside = outPlace(m, address, isQueue ? ToQueue : ToHelp);
    m->asides[aside].address = (uint8_t)address; m->asides[aside].from = (uint8_t)from; m->asides[aside].size = how == StoreFloat ? 1 : 0;
    outMayWrite(m);
    if (field) outLoad(m, from, field);
    out(m, how | 17 << 16 | InRam << 5 | from);
    endAsides(m, first);
}

// MARK: - Numbers with a point

#define WIDE(d, s) out(m, 0x1E22C000u | (uint32_t)(s) << 5 | (uint32_t)(d))
#define NARROW(s, d) out(m, 0x1E624000u | (uint32_t)(d) << 5 | (uint32_t)(s))
static void outBehind(Maker *m, uint32_t number, int isStored) { out(m, (isStored ? 0xFD000000u : 0xFD400000u) | (FIELD(f) + 64 + number * 4) / 8 << 10 | InCpu << 5 | 0); }      // two of the bank behind, from or to d0
static void outTwoFrom(Maker *m, uint32_t number) { if (number & 1) outBehind(m, number & 14, 0); else out(m, 0x0E801800u | RRR(0, FLOAT(number), FLOAT(number + 1))); }     // into d0
static void outTwoTo(Maker *m, uint32_t number) {
    if (number & 1) { outBehind(m, number & 14, 1); return; }
    out(m, 0x1E204000u | 0 << 5 | FLOAT(number)); out(m, 0x5E0C0400u | 0 << 5 | FLOAT(number + 1));
}
static int makeFloat(Maker *m, uint32_t n) {
    uint32_t to = n >> 8 & 15, from = n >> 4 & 15, kind = n & 15, x = FLOAT(to), y = FLOAT(from);
    if (kind >= 6 && kind <= 12) {
        int isRead = kind == 6 || kind == 8 || kind == 9, first = m->asideCount;
        uint32_t address = isRead ? from : to, size = m->isPairs ? 8 : 4;
        if (kind == 12) { if (m->isPairs) { outTwoFrom(m, from); outTwoTo(m, to); } else out(m, 0x1E204000u | y << 5 | x); return 1; }
        if (kind == 6 || kind == 7) { out(m, 0x0B000000u | RRR(16, address, 0)); address = 16; }
        if (kind == 11) { outAdd(m, 16, to, -(int32_t)size); address = 16; }
        if (!m->isPairs) { if (isRead) outRead(m, LoadFloat, x, address); else outWrite(m, StoreFloat, y, address, 0); }
        else if (isRead) { outPlace(m, address, ToHelp); out(m, LoadTwo | 17 << 16 | InRam << 5 | 0); outTwoTo(m, to); }
        else { outPlace(m, address, ToHelp); outMayWrite(m); outTwoFrom(m, from); out(m, StoreTwo | 17 << 16 | InRam << 5 | 0); }
        if (kind == 9) outAdd(m, from, from, (int32_t)size);
        if (kind == 11) outAdd(m, to, to, -(int32_t)size);
        // Whoever helps does all of it, the address too. But a queue only takes the word.
        for (int index = first; index < m->asideCount; index++) if (m->asides[index].kind == ToQueue && kind == 11) m->asides[index].kind = ToHelp;
        endAsides(m, first);
        return 1;
    }
    if (n == 0xF3FD) { m->isPairs ^= 1; outLoad(m, 16, FIELD(fpscr)); out(m, 0x520C0000u | 16 << 5 | 16); outStore(m, 16, FIELD(fpscr)); return 1; }
    if (n == 0xFBFD) {
        for (uint32_t two = 0; two < 16; two += 2) {
            uint32_t place = (FIELD(f) + 64) / 4 + two;
            outPair(m, 0x2D400000u, 0, 1, InCpu, place); outPair(m, 0x2D000000u, FLOAT(two), FLOAT(two + 1), InCpu, place);
            out(m, 0x1E204000u | 0 << 5 | FLOAT(two)); out(m, 0x1E204000u | 1 << 5 | FLOAT(two + 1));
        }
        outLoad(m, 16, FIELD(fpscr)); out(m, 0x520B0000u | 16 << 5 | 16); outStore(m, 16, FIELD(fpscr));
        return 1;
    }
    if (kind == 13 && from <= 1) { if (from) { out(m, 0x1E260000u | x << 5 | 16); outStore(m, 16, FIELD(fpul)); } else { outLoad(m, 16, FIELD(fpul)); out(m, 0x1E270000u | 16 << 5 | x); } return 1; }
    if (m->isDouble) return 0;
    switch (kind) {
    case 0: out(m, 0x1E202800u | RRR(x, x, y)); return 1;
    case 1: out(m, 0x1E203800u | RRR(x, x, y)); return 1;
    case 2: out(m, 0x1E200800u | RRR(x, x, y)); return 1;
    case 3: out(m, 0x1E201800u | RRR(x, x, y)); return 1;
    case 4: out(m, 0x1E202000u | RRR(0, x, y)); outT(m, IsEqual); return 1;
    case 5: out(m, 0x1E202000u | RRR(0, x, y)); outT(m, IsGreater); return 1;
    case 14: out(m, 0x1F000000u | x << 10 | RRR(x, FLOAT(0), y)); return 1;
    case 13: break;
    default: return 0;
    }
    switch (from) {
    case 2: outLoad(m, 16, FIELD(fpul)); out(m, 0x1E220000u | 16 << 5 | x); return 1;
    case 3:
        out(m, 0x1E380000u | x << 5 | 16);
        outNumber(m, 17, 0x80000000u);
        out(m, 0x1E202000u | RRR(0, x, x));
        out(m, 0x1A800000u | IsNoOverflow << 12 | RRR(16, 16, 17));
        outStore(m, 16, FIELD(fpul));
        return 1;
    case 4: out(m, 0x1E214000u | x << 5 | x); return 1;
    case 5: out(m, 0x1E20C000u | x << 5 | x); return 1;
    case 6: out(m, 0x1E21C000u | x << 5 | x); return 1;
    case 7: WIDE(0, x); out(m, 0x1E61C000u | 0 << 5 | 0); out(m, 0x1E6E1000u | 1); out(m, 0x1E601800u | RRR(0, 1, 0)); NARROW(x, 0); return 1;
    case 8: out(m, 0x1E270000u | 31 << 5 | x); return 1;
    case 9: out(m, 0x1E2E1000u | x); return 1;
    case 14: {
        uint32_t left = FLOAT(to & 12), right = FLOAT((to & 3) * 4);
        out(m, 0x2F00E400u | 0);
        for (uint32_t index = 0; index < 4; index++) { WIDE(1, right + index); WIDE(2, left + index); out(m, 0x1E600800u | RRR(1, 1, 2)); out(m, 0x1E602800u | RRR(0, 0, 1)); }
        NARROW(left + 3, 0);
        return 1;
    }
    case 15:
        if (!(to & 1)) {
            outLoad(m, 16, FIELD(fpul));
            out(m, 0x12003C00u | 16 << 5 | 16);
            uint64_t angles = (uint64_t)(uintptr_t)sh4Angles;
            outNumber(m, 17, (uint32_t)angles);
            out(m, 0xF2C00000u | (uint32_t)(angles >> 32 & 0xFFFF) << 5 | 17);
            out(m, 0x8B000C00u | RRR(17, 17, 16));
            outPair(m, 0x2D400000u, x, x + 1, 17, 0);
            return 1;
        }
        if ((to & 3) != 1) return 0;
        // The matrix is the bank behind. Two of the four at once: sums of doubles, from the first to the last.
        uint32_t row = FLOAT(to & 12);
        for (uint32_t index = 0; index < 4; index++) WIDE(index, row + index);
        for (uint32_t half = 0; half < 2; half++) for (uint32_t index = 0; index < 4; index++) {
            uint32_t sum = 4 + half, part = index ? 6 : sum;
            out(m, 0xFD400000u | (FIELD(f) + 64 + index * 16 + half * 8) / 8 << 10 | InCpu << 5 | part);
            out(m, 0x0E617800u | part << 5 | part);                 // fcvtl
            out(m, 0x4FC09000u | RRR(part, part, index));           // fmul by one
            if (index) out(m, 0x4E60D400u | RRR(sum, sum, 6));
        }
        for (uint32_t half = 0; half < 2; half++) {
            out(m, 0x0E616800u | (4 + half) << 5 | (4 + half));     // fcvtn
            out(m, 0x1E204000u | (4 + half) << 5 | (row + half * 2)); out(m, 0x5E0C0400u | (4 + half) << 5 | (row + half * 2 + 1));
        }
        return 1;
    }
    return 0;
}

// MARK: - All others, but jumps

static uint32_t controlField(uint32_t which) { // of STC and LDC, but SR; 0: there is none
    static const uint32_t fields[5] = { 0, FIELD(gbr), FIELD(vbr), FIELD(ssr), FIELD(spc) };
    return which < 5 ? fields[which] : which >= 8 ? FIELD(otherR) + (which - 8) * 4 : 0;
}
static uint32_t specialField(uint32_t which) { // of STS and LDS, but PR
    return which == 0 ? FIELD(mach) : which == 1 ? FIELD(macl) : which == 3 ? FIELD(sgr) : which == 5 ? FIELD(fpul) : which == 6 ? FIELD(fpscr) : which == 15 ? FIELD(dbr) : 0;
}
static void outKnown(Maker *m, uint32_t how, uint32_t to, uint32_t address) { outNumber(m, 17, address & 0xFFFFFF); out(m, how | 17 << 16 | InRam << 5 | to); }

static int makeInstruction(Maker *m, uint32_t n, uint32_t t) { // t: where it is. 0: it is not known, and nothing was made
    static const uint32_t loads[3] = { LoadByte, LoadHalf, LoadWord }, stores[3] = { StoreByte, StoreHalf, StoreWord };
    uint32_t r = n >> 8 & 15, i = n >> 4 & 15, k = n & 15, o = n & 255, field;
    m->flag = IsFlagless;
    switch (n >> 12) {
    case 0:
        switch (n) {
        case 0x0008: outNumber(m, InT, 0); return 1;
        case 0x0009: return 1;
        case 0x0018: outNumber(m, InT, 1); return 1;
        case 0x0019: outLoad(m, 16, FIELD(sr)); out(m, 0x33180400u | 31 << 5 | 16); outStore(m, 16, FIELD(sr)); outNumber(m, InT, 0); return 1;
        case 0x0028: outStore(m, 31, FIELD(mach)); outStore(m, 31, FIELD(macl)); return 1;
        }
        switch (k) {
        case 2: if (!i) { outLoad(m, 16, FIELD(sr)); out(m, 0x2A000000u | RRR(r, 16, InT)); return 1; } field = controlField(i); if (!field) return 0; outLoad(m, r, field); return 1;
        case 3:
            if (i >= 9 && i <= 11) return 1;
            if (i == 12) { outWrite(m, StoreWord, 0, r, 0); return 1; }
            if (i == 8) { // only the queues are something
                int first = m->asideCount;
                outRight(m, 17, r, 26); out(m, 0x7100E01Fu | 17 << 5);
                addAside(m, ToHelp); out(m, 0x54000000u | IsEqual);
                endAsides(m, first);
                return 1;
            }
            return 0;
        case 4: case 5: case 6: out(m, 0x0B000000u | RRR(16, r, 0)); outWrite(m, stores[k - 4], i, 16, 0); return 1;
        case 7: out(m, 0x1B007C00u | RRR(16, r, i)); outStore(m, 16, FIELD(macl)); return 1;
        case 9: if (i != 2) return 0; outMove(m, r, InT); return 1;
        case 10: if (i == 2) { outMove(m, r, InPr); return 1; } field = specialField(i); if (!field) return 0; outLoad(m, r, field); return 1;
        case 12: case 13: case 14: out(m, 0x0B000000u | RRR(16, i, 0)); outRead(m, loads[k - 12], r, 16); return 1;
        }
        return 0;
    case 1: outAdd(m, 16, r, (int32_t)k * 4); outWrite(m, StoreWord, i, 16, 0); return 1;
    case 2:
        switch (k) {
        case 0: case 1: case 2: outWrite(m, stores[k], i, r, 0); return 1;
        case 4: case 5: case 6: {
            int first = m->asideCount;
            outAdd(m, 16, r, -(1 << (k - 4))); outWrite(m, stores[k - 4], i, 16, 0); outAdd(m, r, r, -(1 << (k - 4)));
            for (int index = first; index < m->asideCount; index++) if (m->asides[index].kind == ToQueue) m->asides[index].kind = ToHelp;
            endAsides(m, first);
            return 1;
        }
        case 7: // DIV0S
            outLoad(m, 16, FIELD(sr));
            outRight(m, 17, r, 31); out(m, 0x33180000u | 17 << 5 | 16);
            outRight(m, 17, i, 31); out(m, 0x33170000u | 17 << 5 | 16);
            outStore(m, 16, FIELD(sr));
            out(m, 0x4A000000u | RRR(InT, r, i)); outRight(m, InT, InT, 31);
            return 1;
        case 8: out(m, 0x6A00001Fu | RRR(0, r, i)); outT(m, IsEqual); return 1;
        case 9: out(m, 0x0A000000u | RRR(r, r, i)); return 1;
        case 10: out(m, 0x4A000000u | RRR(r, r, i)); return 1;
        case 11: out(m, 0x2A000000u | RRR(r, r, i)); return 1;
        case 12: // is one of the four bytes of both the same
            out(m, 0x4A000000u | RRR(16, r, i));
            outNumber(m, 17, 0x01010101u);
            out(m, 0x4B000000u | RRR(17, 16, 17)); out(m, 0x0A200000u | RRR(17, 17, 16));
            out(m, 0x7201C01Fu | 17 << 5);
            outT(m, IsNotEqual);
            return 1;
        case 13: out(m, 0x13804000u | RRR(r, i, r)); return 1;
        case 14: out(m, 0x12003C00u | r << 5 | 16); out(m, 0x12003C00u | i << 5 | 17); goto multiply;
        case 15: out(m, 0x13003C00u | r << 5 | 16); out(m, 0x13003C00u | i << 5 | 17);
        multiply: out(m, 0x1B007C00u | RRR(16, 16, 17)); outStore(m, 16, FIELD(macl)); return 1;
        }
        return 0;
    case 3:
        switch (k) {
        case 0: case 2: case 3: case 6: case 7: outCompare(m, r, i); outT(m, k == 0 ? IsEqual : k == 2 ? IsHigherSame : k == 3 ? IsGreaterEqual : k == 6 ? IsHigher : IsGreater); return 1;
        case 4: // one step of a division, see divideStep
            if (m->isInSlot) return 0;
            outLoad(m, 16, FIELD(sr));
            outRight(m, 17, r, 31);
            outMove(m, 30, i);
            out(m, 0x2A000400u | RRR(r, InT, r));
            out(m, 0x4A400400u | RRR(InTemp, 16, 16));                                              // bit 8: Q is not M
            out(m, 0x37000000u | 8 << 19 | 4 << 5 | InTemp);
            out(m, 0x6B000000u | RRR(r, r, 30)); out(m, 0x1A9F07E0u | IsHigherSame << 12 | InTemp);
            out(m, 0x14000000u | 3);
            out(m, 0x2B000000u | RRR(r, r, 30)); out(m, 0x1A9F07E0u | IsLower << 12 | InTemp);
            out(m, 0x4A000000u | RRR(InTemp, InTemp, 17));
            out(m, 0x4A402400u | RRR(InTemp, InTemp, 16));                                          // Q, in bit 0
            out(m, 0x33180000u | InTemp << 5 | 16);
            out(m, 0x4A602400u | RRR(InT, InTemp, 16)); out(m, 0x12000000u | InT << 5 | InT);      // T: Q is M
            outStore(m, 16, FIELD(sr));
            return 1;
        case 5: case 13: out(m, (k == 5 ? 0x9BA07C00u : 0x9B207C00u) | RRR(16, r, i)); outStore(m, 16, FIELD(macl)); out(m, 0xD360FC00u | 16 << 5 | 16); outStore(m, 16, FIELD(mach)); return 1;
        case 8: out(m, 0x4B000000u | RRR(r, r, i)); return 1;
        case 10: out(m, 0x6B00001Fu | RRR(0, 31, InT)); out(m, 0x7A000000u | RRR(r, r, i)); outT(m, IsLower); return 1;
        case 11: out(m, 0x6B000000u | RRR(r, r, i)); outT(m, IsOverflow); return 1;
        case 12: out(m, 0x0B000000u | RRR(r, r, i)); return 1;
        case 14: out(m, 0x7100041Fu | InT << 5); out(m, 0x3A000000u | RRR(r, r, i)); outT(m, IsHigherSame); return 1;
        case 15: out(m, 0x2B000000u | RRR(r, r, i)); outT(m, IsOverflow); return 1;
        }
        return 0;
    case 4:
        if (k == 12 || k == 13) { // i says how far, and with a sign to the right; by 32 then if that is a multiple of it
            uint32_t right = k == 12 ? 0x1AC02800u : 0x1AC02400u;
            out(m, 0x4B0003E0u | i << 16 | 16);
            out(m, right | RRR(16, r, 16));
            if (k == 12) outRightSigned(m, 17, r, 31);
            out(m, 0x72001000u | i << 5 | 31);
            out(m, 0x1A800000u | IsEqual << 12 | RRR(16, k == 12 ? 17 : 31, 16));
            out(m, 0x1AC02000u | RRR(17, r, i));
            outCompareNothing(m, i);
            out(m, 0x1A800000u | IsGreaterEqual << 12 | RRR(r, 17, 16));
            return 1;
        }
        switch (k) {
        case 2: case 3: { // STS.L and STC.L
            int isStatus = k == 3 && !i, isReturn = k == 2 && i == 2;
            field = k == 2 ? specialField(i) : controlField(i);
            if (isStatus || (!field && !isReturn)) return 0;
            outAdd(m, 16, r, -4);
            int first = m->asideCount;
            outWrite(m, StoreWord, isReturn ? InPr : 16, 16, isReturn ? 0 : field);
            outAdd(m, r, r, -4);
            for (int index = first; index < m->asideCount; index++) if (m->asides[index].kind == ToQueue) m->asides[index].kind = ToHelp;
            endAsides(m, first);
            return 1;
        }
        case 6: case 7: { // LDS.L and LDC.L
            int isReturn = k == 6 && i == 2, first = m->asideCount;
            field = k == 6 ? specialField(i) : controlField(i);
            if ((k == 6 && (i == 3 || i == 6)) || (!field && !isReturn)) return 0;
            outRead(m, LoadWord, 16, r);
            outAdd(m, r, r, 4);
            if (isReturn) outMove(m, InPr, 16); else outStore(m, 16, field);
            endAsides(m, first);
            return 1;
        }
        case 10: if (i == 2) { outMove(m, InPr, r); return 1; } field = specialField(i); if (!field || i == 3 || i == 6) return 0; outStore(m, r, field); return 1;
        case 14: field = controlField(i); if (!field) return 0; outStore(m, r, field); return 1;
        }
        switch (o) {
        case 0x00: case 0x20: outRight(m, InT, r, 31); outLeft(m, r, r, 1); return 1;
        case 0x01: out(m, 0x12000000u | r << 5 | InT); outRight(m, r, r, 1); return 1;
        case 0x21: out(m, 0x12000000u | r << 5 | InT); outRightSigned(m, r, r, 1); return 1;
        case 0x04: outRight(m, InT, r, 31); outTurn(m, r, r, 31); return 1;
        case 0x05: out(m, 0x12000000u | r << 5 | InT); outTurn(m, r, r, 1); return 1;
        case 0x24: outRight(m, 16, r, 31); out(m, 0x2A000400u | RRR(r, InT, r)); outMove(m, InT, 16); return 1;
        case 0x25: out(m, 0x12000000u | r << 5 | 16); out(m, 0x13800400u | RRR(r, InT, r)); outMove(m, InT, 16); return 1;
        case 0x08: outLeft(m, r, r, 2); return 1;
        case 0x09: outRight(m, r, r, 2); return 1;
        case 0x18: outLeft(m, r, r, 8); return 1;
        case 0x19: outRight(m, r, r, 8); return 1;
        case 0x28: outLeft(m, r, r, 16); return 1;
        case 0x29: outRight(m, r, r, 16); return 1;
        case 0x10: out(m, 0x71000400u | r << 5 | r); outT(m, IsEqual); return 1;
        case 0x11: outCompareNothing(m, r); outT(m, IsGreaterEqual); return 1;
        case 0x15: outCompareNothing(m, r); outT(m, IsGreater); return 1;
        }
        return 0;
    case 5: outAdd(m, 16, i, (int32_t)k * 4); outRead(m, LoadWord, r, 16); return 1;
    case 6:
        switch (k) {
        case 0: case 1: case 2: outRead(m, loads[k], r, i); return 1;
        case 3: outMove(m, r, i); return 1;
        case 4: case 5: case 6: { int first = m->asideCount; outRead(m, loads[k - 4], r, i); if (r != i) outAdd(m, i, i, 1 << (k - 4)); endAsides(m, first); return 1; }
        case 7: out(m, 0x2A2003E0u | i << 16 | r); return 1;
        case 8: out(m, 0x5AC00400u | i << 5 | 16); outMove(m, r, i); out(m, 0x33003C00u | 16 << 5 | r); return 1;
        case 9: outTurn(m, r, i, 16); return 1;
        case 10: out(m, 0x6B00001Fu | RRR(0, 31, InT)); out(m, 0x7A000000u | RRR(r, 31, i)); outT(m, IsLower); return 1;
        case 11: out(m, 0x4B0003E0u | i << 16 | r); return 1;
        case 12: out(m, 0x12001C00u | i << 5 | r); return 1;
        case 13: out(m, 0x12003C00u | i << 5 | r); return 1;
        case 14: out(m, 0x13001C00u | i << 5 | r); return 1;
        }
        out(m, 0x13003C00u | i << 5 | r);
        return 1;
    case 7: outAdd(m, r, r, (int8_t)o); return 1;
    case 8:
        switch (r) {
        case 0: case 1: outAdd(m, 16, i, (int32_t)(k << r)); outWrite(m, stores[r], 0, 16, 0); return 1;
        case 4: case 5: outAdd(m, 16, i, (int32_t)(k << (r - 4))); outRead(m, loads[r - 4], 0, 16); return 1;
        case 8: outNumber(m, 16, (uint32_t)(int8_t)o); outCompare(m, 0, 16); outT(m, IsEqual); return 1;
        }
        return 0;
    case 9: outKnown(m, LoadHalf, r, t + 4 + o * 2); return 1;
    case 12:
        switch (r) {
        case 0: case 1: case 2: outLoad(m, 16, FIELD(gbr)); outAdd(m, 16, 16, (int32_t)(o << r)); outWrite(m, stores[r], 0, 16, 0); return 1;
        case 4: case 5: case 6: outLoad(m, 16, FIELD(gbr)); outAdd(m, 16, 16, (int32_t)(o << (r - 4))); outRead(m, loads[r - 4], 0, 16); return 1;
        case 7: outNumber(m, 0, (t & ~3u) + 4 + o * 4); return 1;
        case 8: outNumber(m, 16, o); out(m, 0x6A00001Fu | RRR(0, 0, 16)); outT(m, IsEqual); return 1;
        case 9: case 10: case 11: outNumber(m, 16, o); out(m, (r == 9 ? 0x0A000000u : r == 10 ? 0x4A000000u : 0x2A000000u) | RRR(0, 0, 16)); return 1;
        }
        return 0;
    case 13: outKnown(m, LoadWord, r, (t & ~3u) + 4 + o * 4); return 1;
    case 14: outNumber(m, r, (uint32_t)(int8_t)o); return 1;
    case 15: return makeFloat(m, n);
    }
    return 0;
}

// MARK: - Blocks

static int jumps(uint32_t n) { // as in Sh4.c
    uint32_t kind = n >> 12, o = n & 255;
    return kind == 10 || kind == 11 || (kind == 8 && (n >> 8 & 9) == 9) || n == 0x000B || n == 0x002B || (kind == 0 && (o == 0x03 || o == 0x23)) || (kind == 4 && (o == 0x0B || o == 0x2B)) || n >> 8 == 0xC3;
}
// Whether instructions that lead back to their beginning only wait: they read and compare, write nothing, and what one round leaves in
// registers does not matter to the next. Then each round is as the one before, until something else happens.
static int onlyWaits(const uint8_t *ram, uint32_t start, uint32_t count) {
    uint32_t written = 0, wanted = 0;       // registers; wanted: that a round has from the one before
    if (count > 12) return 0;
    for (uint32_t index = 0; index < count; index++) {
        uint16_t n;
        memcpy(&n, ram + (start & 0xFFFFFF) + index * 2, 2);
        uint32_t kind = n >> 12, to = 1u << (n >> 8 & 15), from = 1u << (n >> 4 & 15), k = n & 15, o = n & 255, reads = 0, writes = 0;
        if (jumps(n)) { if (index + 2 < count) return 0; continue; }      // the last one, or the one in front of it
        if (n == 0x0009 || n == 0x0008 || n == 0x0018) continue;
        if (kind == 0 && k >= 12 && k <= 14) { reads = from | 1; writes = to; }
        else if (kind == 0 && o == 0x29) writes = to;
        else if (kind == 2 && k == 8) reads = to | from;
        else if (kind == 2 && k >= 9 && k <= 11) { reads = to | from; writes = to; }
        else if (kind == 3 && (k == 0 || k == 2 || k == 3 || k == 6 || k == 7)) reads = to | from;
        else if (kind == 4 && (o == 0x11 || o == 0x15)) reads = to;
        else if (kind == 4 && (o == 0x00 || o == 0x01 || o == 0x20 || o == 0x21 || o == 0x08 || o == 0x09 || o == 0x18 || o == 0x19 || o == 0x28 || o == 0x29)) { reads = to; writes = to; }
        else if (kind == 5 || (kind == 6 && (k < 4 || (k >= 7 && k != 10)))) { reads = from; writes = to; }
        else if (kind == 8 && (n >> 8 & 15) >= 4 && (n >> 8 & 15) <= 5) { reads = from; writes = 1; }
        else if (kind == 8 && (n >> 8 & 15) == 8) reads = 1;
        else if (kind == 9 || kind == 13 || kind == 14) writes = to;
        else if (kind == 12 && (n >> 8 & 15) >= 4 && (n >> 8 & 15) <= 7) writes = 1;
        else if (kind == 12 && (n >> 8 & 15) == 8) reads = 1;
        else if (kind == 12 && (n >> 8 & 15) >= 9 && (n >> 8 & 15) <= 11) { reads = 1; writes = 1; }
        else return 0;
        wanted |= reads & ~written; written |= writes;
    }
    return !(written & wanted);
}

typedef struct { uint32_t at, pc; } Link;
static void outGo(Maker *m, uint32_t to) { out(m, 0x14000000u | ((to - (m->code->used + m->count)) & 0x3FFFFFF)); }
static void outStop(Maker *m, uint32_t pc, int why) { outNumber(m, InPc, pc); outNumber(m, InSite, (uint32_t)why); outGo(m, m->code->leave); }
static void outBack(Maker *m, uint32_t at) { out(m, 0x14000000u | ((at - m->count) & 0x3FFFFFF)); }
static void outCall(Maker *m, uint32_t n, uint32_t at, uint32_t left) { // Sh4.help
    out(m, 0x52800000u | n << 5 | 16); out(m, 0x72A00000u | left << 5 | 16);
    outNumber(m, 17, at);
    out(m, 0x94000000u | ((m->code->call - (m->code->used + m->count)) & 0x3FFFFFF));
}
static void leadHere(Maker *m, uint32_t at) { m->out[at] |= ((m->count - at) & 0x7FFFF) << 5; }

// What begins at `start`. The number of the block + 1; 0: there is no room.
static uint32_t makeBlock(Sh4Code *code, const Sh4 *cpu, uint32_t start, uint32_t mode) {
    static Maker maker;
    Maker *m = &maker;
    Link links[LONGEST + 1];
    int linkCount = 0, isOver = 0;
    uint32_t t = start, done = 0, number = code->blockCount;
    if (number == MOST_BLOCKS || code->used + ROOM > CODE_WORDS) return 0;
    m->code = code; m->count = 0; m->asideCount = m->callCount = 0; m->flag = IsFlagless; m->isDouble = mode & 1; m->isPairs = mode >> 1;
    out(m, 0x37000000u | 31 << 19 | InBudget);
    uint32_t counting = m->count;
    out(m, 0x51000000u | InBudget << 5 | InBudget);
    while (!isOver) {
        uint16_t two[2];
        uint32_t before = m->count, target = 0, link = 0;
        int asides = m->asideCount, when = m->flag, pairs = m->isPairs;
        if (done + 2 > LONGEST) { links[linkCount++] = (Link){ m->count, t }; out(m, 0); break; }
        memcpy(two, cpu->ram + (t & 0xFFFFFF), 4);
        uint32_t n = two[0], r = n >> 8 & 15, o = n & 255, kind = n >> 12;
        m->n = n; m->pc = t; m->done = done; m->isInSlot = m->isLinked = 0;
        if (!jumps(n)) {
            if (!makeInstruction(m, n, t)) { // Sh4.c does it. What it changes that the block is made for, it says
                m->calls[m->callCount] = m->count + 1; m->callsDone[m->callCount++] = done;
                outCall(m, n, t, 0);
            }
            done++; t += 2;
            continue;
        }
        if (kind == 8 && (r == 9 || r == 11)) { // only this one
            m->pc = t + 4 + (uint32_t)(int8_t)o * 2; m->done = ++done;
            addAside(m, cpu->skipsWaiting && m->pc == start && onlyWaits(cpu->ram, start, done) ? IsWaiting : IsTaken);
            if (when != IsFlagless) out(m, 0x54000000u | (uint32_t)(when ^ (r == 11)));
            else out(m, (r == 9 ? 0x35000000u : 0x34000000u) | InT);
            t += 2;
            m->flag = when;
            continue;
        }
        if (n == 0x002B || kind == 12 || jumps(two[1])) { outStop(m, t, WantsStep); break; }
        if (kind == 8) { target = t + 4 + (uint32_t)(int8_t)o * 2; outMove(m, InSite, InT); }
        else if (kind == 10 || kind == 11) { target = t + 4 + (uint32_t)((int32_t)(n << 20) >> 20) * 2; link = kind == 11; }
        else if (n == 0x000B) outMove(m, InPc, InPr);
        else {
            if (kind == 0) { outNumber(m, InPc, t + 4); out(m, 0x0B000000u | RRR(InPc, InPc, r)); } else outMove(m, InPc, r);
            link = o == 0x03 || o == 0x0B;
        }
        if (link) { outMove(m, InTemp, InPr); outNumber(m, InPr, t + 4); }
        m->isInSlot = 1; m->isLinked = (int)link;
        if (!makeInstruction(m, two[1], t + 2)) { m->count = before; m->asideCount = asides; m->isPairs = pairs; outStop(m, t, WantsStep); break; }
        m->isInSlot = m->isLinked = 0; m->flag = IsFlagless;
        done += 2; t += 4;
        if (kind == 8) { m->pc = target; m->done = done; addAside(m, cpu->skipsWaiting && target == start && onlyWaits(cpu->ram, start, done) ? IsWaiting : IsTaken); out(m, (r == 13 ? 0x35000000u : 0x34000000u) | InSite); continue; }
        isOver = 1;
        if (cpu->skipsWaiting && kind == 10 && target == start && onlyWaits(cpu->ram, start, done)) out(m, 0x12800000u | InBudget);      // nothing is left to do
        if (kind == 10 || kind == 11) { links[linkCount++] = (Link){ m->count, target }; out(m, 0); break; }
        out(m, 0x53014000u | InPc << 5 | 16);                                               // ubfx w16, pc, #1, #16
        out(m, 0x91400000u | ((uint32_t)m->isDouble | (uint32_t)m->isPairs << 1) * (PLACES * sizeof(Place) >> 12) << 10 | InPlaces << 5 | 17);
        out(m, 0x8B001000u | RRR(17, 17, 16));
        outPair(m, 0xA9400000u, 16, 17, 17, 0);
        outCompare(m, 16, InPc);
        out(m, 0x54000000u | 2 << 5 | IsNotEqual);
        out(m, 0xD61F0000u | 17 << 5);
        outGo(m, code->other);
    }
    // Away from the straight way.
    m->out[counting] |= done << 10;
    for (int index = 0; index < m->callCount; index++) m->out[m->calls[index]] |= (done - m->callsDone[index] - 1) << 5;
    uint32_t late = m->count;
    m->out[0] |= ((late - 0) & 0x3FFF) << 5;
    outStop(m, start, GoesOn);
    for (int index = 0; index < m->asideCount; index++) {
        Aside *aside = &m->asides[index];
        leadHere(m, aside->at);
        uint32_t left = done - aside->done;
        if (aside->kind == ToQueue) { // a word for a store queue
            outRight(m, 17, aside->address, 26); out(m, 0x7100E01Fu | 17 << 5);
            out(m, 0x54000000u | 5 << 5 | IsNotEqual);
            out(m, 0x121E0C00u | aside->address << 5 | 17);         // and w17, address, #0x3C
            out(m, 0x8B000000u | RRR(17, InCpu, 17));
            out(m, (aside->size ? 0xBD000000u : 0xB9000000u) | FIELD(queues) / 4 << 10 | 17 << 5 | aside->from);
            outBack(m, aside->back);
        }
        if (aside->kind == ToQueue || aside->kind == ToHelp) { outCall(m, aside->n, aside->pc, left - 1); outBack(m, aside->back); continue; }
        if (aside->isLinked) outMove(m, InPr, InTemp);
        outAdd(m, InBudget, InBudget, (int32_t)left);
        if (aside->kind == IsWaiting) out(m, 0x12800000u | InBudget);
        if (aside->kind >= IsTaken) { links[linkCount++] = (Link){ m->count, aside->pc }; out(m, 0); } else outStop(m, aside->pc, WantsStep);
    }
    for (int index = 0; index < linkCount; index++) { // where it leads to may be another block some time; until then it stops
        m->out[links[index].at] = 0x14000000u | (m->count - links[index].at);
        outNumber(m, InPc, links[index].pc);
        uint32_t back = (links[index].at - m->count) * 4;
        out(m, 0x10000000u | (back & 3) << 29 | (back >> 2 & 0x7FFFF) << 5 | InSite);
        outGo(m, code->leave);
    }
    if (m->count >= ROOM) return 0;
    writeCode(code, code->used, m->out, m->count);
    uint32_t place = start & 0xFFFFFF, head = start >> 1 & 65535;
    code->blocks[number] = (Block){ .pc = start, .count = done, .at = code->used, .late = code->used + late, .next = code->heads[head], .nextInPage = code->pages[place >> 12], .mode = (uint8_t)mode };
    code->used += m->count; code->blockCount++;
    // Blocks that were forgotten lead to the new one, as others still lead to them.
    for (uint32_t other = code->heads[head]; other; other = code->blocks[other - 1].next) {
        Block *old = &code->blocks[other - 1];
        if (old->isDead == 1 && old->pc == start && old->mode == mode) { lead(code, old->at, code->blocks[number].at); old->isDead = 2; }
    }
    code->heads[head] = code->pages[place >> 12] = number + 1;
    uint32_t last = place + (done ? done * 2 : 2) - 1;
    for (uint32_t part = place >> 4; part <= last >> 4; part++) code->map[part] = 1;
    return number + 1;
}

static Block *findBlock(Sh4Code *code, Sh4 *cpu, int *isNew) {
    uint32_t pc = cpu->pc, mode = cpu->fpscr >> 19 & 3, number = code->heads[pc >> 1 & 65535];
    while (number && (code->blocks[number - 1].isDead || code->blocks[number - 1].pc != pc || code->blocks[number - 1].mode != mode)) number = code->blocks[number - 1].next;
    if (!number) {
        number = makeBlock(code, cpu, pc, mode);
        if (!number) { flush(code); *isNew = 1; number = makeBlock(code, cpu, pc, mode); }
        if (!number) return NULL;
    }
    Block *block = &code->blocks[number - 1];
    if (block->count) code->places[mode * PLACES + (pc >> 1 & (PLACES - 1))] = (Place){ pc, code->words + block->at };
    return block;
}

// A block that is dead leads on to the one after it, which is dead too once that has gone: so its own first instruction is enough.
void sh4ForgetCode(Sh4 *cpu, uint32_t place, uint32_t byteCount) {
    Sh4Code *code = cpu->code;
    uint32_t first = place & ~15u, end = (place + byteCount + 15) & ~15u;
    cpu->isTouched = 1;
    for (uint32_t page = first >> 12 ? (first >> 12) - 1 : 0; page <= (end - 1) >> 12 && page < 4096; page++) {
        uint32_t *link = &code->pages[page];
        while (*link) {
            Block *block = &code->blocks[*link - 1];
            uint32_t own = block->pc & 0xFFFFFF, last = own + (block->count ? block->count * 2 : 2);
            if (own >= end || last <= first) { link = &block->nextInPage; continue; }
            Place *known = &code->places[block->mode * PLACES + (block->pc >> 1 & (PLACES - 1))];
            if (known->pc == block->pc) *known = (Place){ ~0ull, code->words + code->other };
            lead(code, block->at, block->late);
            block->isDead = 1;
            *link = block->nextInPage;
        }
    }
    for (uint32_t part = first >> 4; part < end >> 4 && part < 1 << 20; part++) code->map[part] = 0;
}

// MARK: - In and out

static void outRegisters(Maker *m, int isStored) {
    for (uint32_t two = 0; two < 16; two += 2) outPair(m, isStored ? 0x29000000u : 0x29400000u, two, two + 1, InCpu, FIELD(r) / 4 + two);
    for (uint32_t two = 0; two < 16; two += 2) outPair(m, isStored ? 0x2D000000u : 0x2D400000u, FLOAT(two), FLOAT(two + 1), InCpu, FIELD(f) / 4 + two);
    if (isStored) { outStore(m, InT, FIELD(t)); outStore(m, InPr, FIELD(pr)); } else { outLoad(m, InT, FIELD(t)); outLoad(m, InPr, FIELD(pr)); }
}
static void makeWays(Sh4Code *code) { // void enter(Sh4 *, const uint32_t *code), and where blocks leave
    static Maker maker;
    Maker *m = &maker;
    m->count = 0; m->code = code; code->used = 0;
    outPair(m, 0xA9800000u, 29, 30, 31, (uint32_t)-12);
    for (uint32_t two = 0; two < 5; two++) outPair(m, 0xA9000000u, 19 + two * 2, 20 + two * 2, 31, 2 + two * 2);
    out(m, 0xAA0003E0u | 0 << 16 | InCpu); out(m, 0xAA0003E0u | 1 << 16 | 16);
    outRegisters(m, 0);
    outLoadLong(m, InRam, FIELD(ram)); outLoadLong(m, InPlaces, FIELD(places)); outLoadLong(m, InMap, FIELD(map)); outLoad(m, InBudget, FIELD(budget));
    out(m, 0xD61F0000u | 16 << 5);

    code->call = m->count;
    out(m, 0xAA0003E0u | 30 << 16 | InTemp);
    outRegisters(m, 1); outStore(m, InBudget, FIELD(budget));
    out(m, 0xAA0003E0u | InCpu << 16 | 0);
    out(m, 0x12003C00u | 16 << 5 | 1); outMove(m, 2, 17); outRight(m, 3, 16, 16);
    outLoadLong(m, 16, FIELD(help));
    out(m, 0xD63F0000u | 16 << 5);
    uint32_t helped = m->count;
    out(m, 0x35000000u | 0);
    outRegisters(m, 0);
    out(m, 0xD61F0000u | InTemp << 5);

    code->other = m->count;
    outNumber(m, InSite, GoesOn);
    code->leave = m->count;
    outRegisters(m, 1);
    outStore(m, InBudget, FIELD(budget)); outStore(m, InPc, FIELD(pc));
    uint32_t over = m->count;
    out(m, 0);
    leadHere(m, helped);
    outNumber(m, InSite, WasHelped);
    m->out[over] = 0x14000000u | (m->count - over);
    out(m, 0xF9000000u | FIELD(site) / 8 << 10 | InCpu << 5 | InSite);
    for (uint32_t two = 0; two < 5; two++) outPair(m, 0xA9400000u, 19 + two * 2, 20 + two * 2, 31, 2 + two * 2);
    outPair(m, 0xA8C00000u, 29, 30, 31, 12);
    out(m, 0xD65F03C0u);
    writeCode(code, 0, m->out, m->count);
    code->first = m->count;
}

Sh4Code *sh4MakeCode(void) {
    Sh4Code *code = calloc(1, sizeof *code);
    if (!code) return NULL;
    code->map = malloc(1u << 20);
    code->places = malloc(4 * PLACES * sizeof *code->places);
    code->blocks = malloc(MOST_BLOCKS * sizeof *code->blocks);
#ifdef __APPLE__
    code->words = mmap(NULL, CODE_WORDS * 4, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (code->words == MAP_FAILED) code->words = NULL;
#else
    code->words = malloc(CODE_WORDS * 4);
#endif
    if (!code->map || !code->places || !code->blocks || !code->words) { sh4FreeCode(code); return NULL; }
    makeWays(code);
    flush(code);
    return code;
}
void sh4FreeCode(Sh4Code *code) {
    if (!code) return;
#ifdef __APPLE__
    if (code->words) munmap(code->words, CODE_WORDS * 4);
#else
    free(code->words);
#endif
    free(code->map); free(code->places); free(code->blocks); free(code);
}
void sh4UseCode(Sh4 *cpu, Sh4Code *code) {
    cpu->code = code;
    cpu->map = code ? code->map : NULL;
    cpu->places = code ? (uint64_t)(uintptr_t)code->places : 0;
    if (code) flush(code);
}

void sh4RunCode(Sh4 *cpu, uint64_t until) {
    Sh4Code *code = cpu->code;
    uint64_t site = GoesOn;                 // where the block before wants to be led on from
    while (cpu->steps < until && !cpu->stopped) {
        if (cpu->isAsked) site = GoesOn;
        if (sh4Interrupt(cpu)) { cpu->steps = until; break; }
        uint32_t pc = cpu->pc;
        if ((pc & 0x1C000001u) != 0x0C000000u || pc >= 0xE0000000u || (pc & 0xFFFFFF) >= LAST_PLACE || (cpu->sr & (Sh4Supervisor | Sh4NoFloats)) != Sh4Supervisor) { sh4Next(cpu); site = GoesOn; continue; }
        int isNew = 0;
        Block *block = findBlock(code, cpu, &isNew);
        if (!block || !block->count) { sh4Next(cpu); site = GoesOn; continue; }
        if (site > WasHelped && !isNew) lead(code, (uint32_t)((const uint32_t *)(uintptr_t)site - code->words), block->at);
        uint64_t most = until - cpu->steps;
        if (most > 1u << 30) most = 1u << 30;
        cpu->until = cpu->steps + most;
        cpu->budget = (int32_t)most - 1;
        ((void (*)(Sh4 *, const uint32_t *))(uintptr_t)code->words)(cpu, code->words + block->at);
        site = cpu->site;
        if (site != WasHelped) cpu->steps = (uint64_t)((int64_t)cpu->until - 1 - cpu->budget);
        if (site == WantsStep && cpu->steps < until) sh4Next(cpu);
    }
}
#else
Sh4Code *sh4MakeCode(void) { return NULL; }
void sh4FreeCode(Sh4Code *code) { (void)code; }
void sh4UseCode(Sh4 *cpu, Sh4Code *code) { (void)cpu; (void)code; }
void sh4RunCode(Sh4 *cpu, uint64_t until) { (void)cpu; (void)until; }
void sh4ForgetCode(Sh4 *cpu, uint32_t place, uint32_t byteCount) { (void)cpu; (void)place; (void)byteCount; }
#endif
