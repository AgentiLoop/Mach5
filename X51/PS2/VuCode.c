// VU1's programs as machine code: what one does from one place to the next jump becomes a block of Arm64 instructions, the first time it
// comes there. A VU tells its programs some things later than they are known (what a calculation says about its result after four
// cycles, a quotient after seven), and has them wait for registers. All that is found out once, when the block is made; so there is
// one for each way in which something may be under way when it begins. Games keep changing the program: each one is known by what is
// in it, with its blocks. What is not known here, Vu.c does.
#include <stddef.h>
#include <stdlib.h>
#include "VuPair.h"

#ifdef __aarch64__
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <sys/mman.h>
#endif

#define CODE_WORDS (2u << 20)
#define MOST_BLOCKS 16384u
#define MOST_PROGRAMS 64
#define LONGEST 48                      // pairs in a block
#define DUE 0xFF                        // of a quotient: it is there, but nobody has taken it yet
#define ROOM 6000                       // words that no block needs

// What is under way: all in cycles from now on. macs: when each of Vu.macs is seen, the first one is already; likewise clips.
typedef struct {
    uint8_t ready[32], parts[32], q, p, macs[5], clips[5], macCount, clipCount;
    uint8_t changed;                    // the whole number that the pair just before has calculated
    uint8_t isJumping;                  // after one more pair it goes on at Vu.branchTo: a jump was right behind another one, which was not taken
} State;
typedef struct Block Block;
struct Block { State in, out; uint32_t pc, cycles, isLast, second; uint32_t (*go)(Vu *vu, uint8_t *memory, const void *table); uint16_t next; struct { uint32_t pc; Block *block; } links[2]; };        // second: with a jump behind the jump, where it goes on if the first one is not taken
#define NO_SECOND ~0u
typedef struct { uint64_t sum; uint32_t used; uint16_t heads[2048]; } Program;      // heads: + 1
static struct {
    uint32_t *words, used, blockCount, programCount, uses;
    Block *blocks;
    Program *programs, *now;
    int isUnable;
} code;

static void writeCode(uint32_t at, const uint32_t *words, uint32_t count) {
    uint32_t *to = code.words + at;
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

// MARK: - Instructions

// x19: the Vu; x20: its memory; x22: the table; w21: where it goes on. v0: the first instruction's result; v16 and v17: the largest
// numbers there are. Others are for a moment.
enum { InVu = 19, InMemory, InPc, InTable, Largest = 16, Smallest };
typedef struct { uint32_t words[ROOM], count, clean; } Maker;     // clean: registers that have only such numbers as calculations give
static void out(Maker *m, uint32_t word) { if (m->count < ROOM) m->words[m->count++] = word; }
static void three(Maker *m, uint32_t what, uint32_t to, uint32_t one, uint32_t two) { out(m, what | two << 16 | one << 5 | to); }
static void atVu(Maker *m, uint32_t what, uint32_t size, uint32_t reg, size_t offset) { out(m, what | (uint32_t)(offset / size) << 10 | InVu << 5 | reg); }
#define F(number) (offsetof(Vu, f) + (number) * 16u)
#define I(number) (offsetof(Vu, i) + (number) * 2u)
static void loadQuad(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0x3DC00000, 16, reg, offset); }
static void storeQuad(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0x3D800000, 16, reg, offset); }
static void loadWord(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0xB9400000, 4, reg, offset); }
static void storeWord(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0xB9000000, 4, reg, offset); }
static void loadHalf(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0x79400000, 2, reg, offset); }
static void storeHalf(Maker *m, uint32_t reg, size_t offset) { atVu(m, 0x79000000, 2, reg, offset); }
static void setWord(Maker *m, uint32_t reg, uint32_t value) { out(m, 0x52800000 | (value & 0xFFFF) << 5 | reg); if (value >> 16) out(m, 0x72A00000 | (value >> 16) << 5 | reg); }
static void addNumber(Maker *m, uint32_t to, uint32_t from, int32_t number) { // in 16 bits; to may not be `from` where it is large
    uint32_t size = (uint32_t)(number < 0 ? -number : number), what = number < 0 ? 0x51000000 : 0x11000000;
    if (size < 4096) out(m, what | size << 10 | from << 5 | to); else { setWord(m, 9, (uint32_t)number & 0xFFFF); three(m, 0x0B000000, to, from, 9); }
}
enum { AndBits = 0x4E201C00, OrBits = 0x4EA01C00, EorBits = 0x6E201C00, WhereNot = 0x6EE01C00, Choose = 0x6E601C00 };

static const uint32_t table[32][4] __attribute__((aligned(16))) = { // 0 to 15: which parts there are, 8 is x
    { 0, 0, 0, 0 }, { 0, 0, 0, ~0u }, { 0, 0, ~0u, 0 }, { 0, 0, ~0u, ~0u }, { 0, ~0u, 0, 0 }, { 0, ~0u, 0, ~0u }, { 0, ~0u, ~0u, 0 }, { 0, ~0u, ~0u, ~0u },
    { ~0u, 0, 0, 0 }, { ~0u, 0, 0, ~0u }, { ~0u, 0, ~0u, 0 }, { ~0u, 0, ~0u, ~0u }, { ~0u, ~0u, 0, 0 }, { ~0u, ~0u, 0, ~0u }, { ~0u, ~0u, ~0u, 0 }, { ~0u, ~0u, ~0u, ~0u },
    { 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF }, { 0xFF7FFFFF, 0xFF7FFFFF, 0xFF7FFFFF, 0xFF7FFFFF },
    { 8, 4, 2, 1 }, { 128, 64, 32, 16 }, { 0x07060504, 0x0B0A0908, 0x03020100, 0x0F0E0D0C }, { 0x0B0A0908, 0x03020100, 0x07060504, 0x0F0E0D0C }, { 1, 4, 16, 0 }, { 2, 8, 32, 0 } };
enum { Zeros = 18, Signs, SecondThirdFirst, ThirdFirstSecond, Above, Below };
static void fromTable(Maker *m, uint32_t reg, uint32_t number) { out(m, 0x3DC00000 | number << 10 | InTable << 5 | reg); }
static void loadLimits(Maker *m) { fromTable(m, Largest, 16); fromTable(m, Smallest, 17); }
static void limit(Maker *m, uint32_t reg) { three(m, 0x4EA06C00, reg, reg, Largest); three(m, 0x6EA06C00, reg, reg, Smallest); }
static void keepOthers(Maker *m, uint32_t reg, uint32_t parts, size_t old) { // the parts that are not meant stay as they are there
    if (parts == 15) return;
    loadQuad(m, 23, old); fromTable(m, 24, parts); three(m, WhereNot, reg, 23, 24);
}
static void callHelp(Maker *m, const void *help) { // the first argument is the Vu
    uint64_t place = (uint64_t)(uintptr_t)help;
    out(m, 0xAA0003E0 | InVu << 16);
    out(m, 0xD2800000 | (uint32_t)(place & 0xFFFF) << 5 | 10);
    for (uint32_t part = 1; part < 4; part++) out(m, 0xF2800000 | part << 21 | (uint32_t)(place >> part * 16 & 0xFFFF) << 5 | 10);
    out(m, 0xD63F0000 | 10 << 5);
    loadLimits(m);
}
static void helpWithCode(Vu *vu, uint32_t instruction, uint32_t at) { if (!vuLower(vu, instruction, at)) vu->unknown = "a VU's instruction"; }
static void helpWithKick(Vu *vu, uint32_t place) { if (vu->kick) vu->kick(vu->context, place & vu->memoryMask); }

// MARK: - What is when

typedef struct { Pair pair; uint32_t at, cycle, mac, clip, toMac, toClip; int takesQ, takesP, isOld, isJump, isSecond, needsMac; } Step;      // mac, clip: where what is seen lies; toMac, toClip: where its own goes; isOld: a jump sees the number before
typedef struct { uint32_t place, due; } Noted;
typedef struct { Step steps[LONGEST + 2]; uint32_t count, length, isLast, hasJump, second; Noted macs[LONGEST + 8], clips[LONGEST + 8]; uint32_t macFirst, macCount, clipFirst, clipCount; State out; } Plan;
#define BEGIN 1000u                     // the cycle that a block begins with
#define ENTRY 0x1000u                   // of a place: it is one of those from before
static size_t placeOf(uint32_t place, int isClip) { return place & ENTRY ? (isClip ? offsetof(Vu, clips) : offsetof(Vu, macs)) + (place & 15) * 4 : offsetof(Vu, noted) + place * 4; }

static uint32_t groupOf(const Step *step) { return step->pair.isNumber ? 0x7F : step->pair.codes[0] >> 25; }
static uint32_t inner(uint32_t c) { return c >> 25 == 0x40 && (c & 63) >= 0x3C ? (c >> 4 & 0x7C) | (c & 3) : c >> 25 == 0x40 ? 0x100 | (c & 63) : 0xFFF; }
// Which whole number it calculates, which is late for a jump: 0, none.
static uint32_t calculated(const Step *step) {
    uint32_t c = step->pair.codes[0], group = groupOf(step), kind = inner(c);
    if (step->pair.isNumber) return 0;
    if (group == 8 || group == 9) return c >> 16 & 15;
    if (kind == 0x130 || kind == 0x131 || kind == 0x134 || kind == 0x135) return c >> 6 & 15;
    if (kind == 0x132 || kind == 0x35 || kind == 0x37 || kind == 0x3C || kind == 0x68 || kind == 0x69) return c >> 16 & 15;
    if (kind == 0x34 || kind == 0x36) return c >> 11 & 15;
    if (group == 0x21 || group == 0x25) return c >> 16 & 15;
    return 0;
}
static int plan(Plan *p, const Vu *vu, uint32_t pc, const State *in) { // 0: something is not known here
    uint64_t ready[32], cycle = BEGIN, q = in->q == DUE ? BEGIN : in->q ? BEGIN + in->q : 0, w = in->p == DUE ? BEGIN : in->p ? BEGIN + in->p : 0;
    uint8_t parts[32];
    uint32_t noted = 0, changed = in->changed;
    int64_t changedAt = BEGIN - 1;
    int left = -1;                      // pairs until it ends
    for (int number = 0; number < 32; number++) { ready[number] = BEGIN + in->ready[number]; parts[number] = in->parts[number]; }
    p->count = p->isLast = p->hasJump = 0; p->second = NO_SECOND;
    if (in->isJumping) { left = 1; p->hasJump = 1; }
    p->macFirst = p->clipFirst = 0; p->macCount = in->macCount; p->clipCount = in->clipCount;
    for (uint32_t index = 0; index < in->macCount; index++) p->macs[index] = (Noted){ ENTRY | index, BEGIN + in->macs[index] };
    for (uint32_t index = 0; index < in->clipCount; index++) p->clips[index] = (Noted){ ENTRY | index, BEGIN + in->clips[index] };
    while (left && (left > 0 || p->count < LONGEST)) {
        Step *step = &p->steps[p->count++];
        uint32_t codes[2];
        memset(step, 0, sizeof *step);
        memcpy(codes, vu->program + pc, 8);
        vuLearn(&step->pair, codes, 1);
        const Pair *pair = &step->pair;
        uint32_t c = codes[0], group = groupOf(step), kind = pair->isNumber ? 0xFFF : inner(c), number = codes[1] & 63;
        if (group >= 0x14 && group <= 0x17) return 0;       // what all calculations since some time have said
        if (number >= 0x3C) { number = (codes[1] >> 4 & 0x7C) | (codes[1] & 3); if (number >= 0x30 || number == 0x2B) return 0; } else if (number >= 0x30) return 0;
        for (uint32_t index = 0; index < pair->waitCount; index++) if (ready[pair->waits[index].number] > cycle && parts[pair->waits[index].number] & pair->waits[index].parts) cycle = ready[pair->waits[index].number];
        if (pair->waitsQ && q > cycle) cycle = q;
        if (pair->waitsP && w > cycle) cycle = w;
        step->at = pc; step->cycle = (uint32_t)cycle;
        if (q && q <= cycle) { step->takesQ = 1; q = 0; }
        if (w && w <= cycle) { step->takesP = 1; w = 0; }
        while (p->macFirst + 1 < p->macCount && p->macs[p->macFirst + 1].due <= cycle) p->macFirst++;
        while (p->clipFirst + 1 < p->clipCount && p->clips[p->clipFirst + 1].due <= cycle) p->clipFirst++;
        step->mac = p->macs[p->macFirst].place; step->clip = p->clips[p->clipFirst].place;
        int isClip = (codes[1] & 63) >= 0x3C && number == 0x1F;
        if (isClip) { step->toClip = noted; p->clips[p->clipCount++] = (Noted){ noted++, (uint32_t)cycle + 4 }; }
        else if (pair->hasFlags) { step->toMac = noted; p->macs[p->macCount++] = (Noted){ noted++, (uint32_t)cycle + 4 }; }
        if (group == 0x11) { p->clips[0] = (Noted){ noted++, (uint32_t)cycle }; p->clipFirst = 0; p->clipCount = 1; step->toClip = p->clips[0].place; }
        step->isOld = changed && (int64_t)cycle - changedAt <= 1 ? (int)changed : 0;
        if (group >= 0x20 && group < 0x30) {
            uint32_t first = p->count > 1 ? groupOf(step - 1) : 0;
            if (left == 1 && p->hasJump && first >= 0x28 && first < 0x30 && !p->isLast && group != 0x21 && group != 0x25) { step->isSecond = 1; p->second = (pc + 8) & vu->programMask; }
            else if (p->hasJump || left >= 0) return 0;
            else { step->isJump = 1; p->hasJump = 1; left = 2; }
        }
        if (pair->isLast) { if (p->hasJump && !step->isJump) return 0; if (left < 0 || step->isJump) left = 2; p->isLast = 1; }
        if (kind == 0x38 || kind == 0x39) q = cycle + 7; else if (kind == 0x3A) q = cycle + 13;
        if (kind >= 0x70 && kind <= 0x7E && kind != 0x77 && kind != 0x7B) {
            static const uint8_t takes[15] = { 11, 18, 18, 24, 54, 54, 12, 0, 12, 18, 12, 0, 29, 54, 44 };
            w = cycle + takes[kind - 0x70];
        }
        uint32_t made = calculated(step);
        int isKnown = group == 4 || (group >= 0x10 && group <= 0x1C) || kind == 0x3E;
        if (made) { changed = made; changedAt = (int64_t)cycle; } else if (isKnown) changed = 0;
        if (pair->writtenLow) { ready[pair->writtenLow] = cycle + 4; parts[pair->writtenLow] = pair->lowParts; }
        if (pair->written) { ready[pair->written] = cycle + 4; parts[pair->written] = pair->parts; }
        cycle++;
        pc = (pc + 8) & vu->programMask;
        if (left > 0) left--;
    }
    p->length = (uint32_t)cycle - BEGIN;
    while (p->macFirst + 1 < p->macCount && p->macs[p->macFirst + 1].due <= cycle) p->macFirst++;
    while (p->clipFirst + 1 < p->clipCount && p->clips[p->clipFirst + 1].due <= cycle) p->clipFirst++;
    if (p->macCount - p->macFirst > 5 || p->clipCount - p->clipFirst > 5) return 0;
    State *o = &p->out;
    memset(o, 0, sizeof *o);
    for (int number = 1; number < 32; number++) if (ready[number] > cycle) { o->ready[number] = (uint8_t)(ready[number] - cycle); o->parts[number] = parts[number]; }
    o->q = !q ? 0 : q > cycle ? (uint8_t)(q - cycle) : DUE; o->p = !w ? 0 : w > cycle ? (uint8_t)(w - cycle) : DUE;
    o->macCount = (uint8_t)(p->macCount - p->macFirst); o->clipCount = (uint8_t)(p->clipCount - p->clipFirst);
    for (uint32_t index = 1; index < o->macCount; index++) o->macs[index] = (uint8_t)(p->macs[p->macFirst + index].due - cycle);
    for (uint32_t index = 1; index < o->clipCount; index++) o->clips[index] = (uint8_t)(p->clips[p->clipFirst + index].due - cycle);
    o->changed = changed && (int64_t)cycle - changedAt <= 1 ? (uint8_t)changed : 0;
    // Only what somebody asks for, or may later, is worked out.
    for (uint32_t index = 0; index < p->count; index++) {
        uint32_t group = groupOf(&p->steps[index]), wanted = p->steps[index].mac;
        if (group != 0x18 && group != 0x1A && group != 0x1B) continue;
        for (uint32_t other = 0; other < index; other++) if (p->steps[other].pair.hasFlags && !(wanted & ENTRY) && p->steps[other].toMac == wanted) p->steps[other].needsMac = 1;
    }
    for (uint32_t index = p->macFirst; index < p->macCount; index++) for (uint32_t other = 0; other < p->count; other++) if (p->steps[other].pair.hasFlags && !(p->macs[index].place & ENTRY) && p->steps[other].toMac == p->macs[index].place) p->steps[other].needsMac = 1;
    return 1;
}

// MARK: - The first instruction of a pair

static uint32_t loadFactor(Maker *m, uint32_t reg, uint32_t number) { loadQuad(m, reg, F(number)); if (!(m->clean >> number & 1)) limit(m, reg); return reg; }
static void noteMac(Maker *m, const Step *step, uint32_t parts) {
    if (!step->needsMac) return;
    out(m, 0x4F215400 | 0 << 5 | 5);                        // twice as much: without the sign
    out(m, 0x4EA09800 | 5 << 5 | 5); fromTable(m, 6, Zeros); three(m, AndBits, 5, 5, 6);
    out(m, 0x4EA0A800 | 0 << 5 | 7); fromTable(m, 6, Signs); three(m, AndBits, 7, 7, 6);
    three(m, OrBits, 5, 5, 7);
    if (parts != 15) { fromTable(m, 6, parts); three(m, AndBits, 5, 5, 6); }
    out(m, 0x4EB1B800 | 5 << 5 | 5);
    out(m, 0x1E260000 | 5 << 5 | 1);
    storeWord(m, 1, placeOf(step->toMac, 0));
}
// Leaves what is to be written at last in v0; the register, or 0.
static uint32_t doUpper(Maker *m, const Step *step) {
    const Pair *pair = &step->pair;
    uint32_t c = pair->codes[1], ft = c >> 16 & 31, fs = c >> 11 & 31, fd = c >> 6 & 31, parts = c >> 21 & 15, isSpecial = (c & 63) >= 0x3C, number = isSpecial ? (c >> 4 & 0x7C) | (c & 3) : c & 63;
    if (pair->does == DoesNothing) return 0;
    if (pair->does != DoesOther) {
        size_t second = pair->second;
        int isRegister = second < offsetof(Vu, accumulator), isMostOrLeast = pair->does == DoesMost || pair->does == DoesLeast;
        uint32_t other = isRegister ? (uint32_t)(second / 16) : 0;
        if (isMostOrLeast) loadQuad(m, 1, F(fs)); else loadFactor(m, 1, fs);
        if (pair->isSame) { atVu(m, 0xBD400000, 4, 2, second); out(m, 0x4E040400 | 2 << 5 | 2); } else loadQuad(m, 2, second);
        if (!isMostOrLeast && !(isRegister && m->clean >> other & 1)) limit(m, 2);
        uint32_t isClean = m->clean >> fs & 1 && isRegister && m->clean >> other & 1;
        if (isMostOrLeast) { // the order of numbers without a sign, turned round where there is one
            for (uint32_t reg = 1; reg < 3; reg++) { out(m, 0x4F210400 | reg << 5 | (reg + 2)); out(m, 0x6F3F0400 | (reg + 2) << 5 | (reg + 2)); three(m, EorBits, reg + 2, reg + 2, reg); }
            three(m, 0x4EA03400, 0, 3, 4);
            if (pair->does == DoesMost) three(m, Choose, 0, 1, 2); else three(m, Choose, 0, 2, 1);
        } else {
            isClean = 1;
            switch (pair->does) {
            case DoesAdd: three(m, 0x4E20D400, 0, 1, 2); break;
            case DoesSubtract: three(m, 0x4EA0D400, 0, 1, 2); break;
            case DoesMultiply: three(m, 0x6E20DC00, 0, 1, 2); break;
            default: three(m, 0x6E20DC00, 0, 1, 2); loadQuad(m, 3, offsetof(Vu, accumulator)); three(m, pair->does == DoesMultiplyAdd ? 0x4E20D400 : 0x4EA0D400, 0, 3, 0); break;
            }
            noteMac(m, step, parts);
        }
        if (pair->toSum) { keepOthers(m, 0, parts, offsetof(Vu, accumulator)); storeQuad(m, 0, offsetof(Vu, accumulator)); return 0; }
        if (!fd) return 0;
        keepOthers(m, 0, parts, F(fd));
        if (!isClean) m->clean &= ~(1u << fd); else if (parts == 15) m->clean |= 1u << fd;
        return fd;
    }
    if (number == 0x2E) { // half of a cross product
        loadFactor(m, 1, fs); loadFactor(m, 2, ft);
        fromTable(m, 3, SecondThirdFirst); three(m, 0x4E000000, 1, 1, 3);
        fromTable(m, 3, ThirdFirstSecond); three(m, 0x4E000000, 2, 2, 3);
        three(m, 0x6E20DC00, 0, 1, 2);
        if (!isSpecial) { loadQuad(m, 3, offsetof(Vu, accumulator)); three(m, 0x4EA0D400, 0, 3, 0); }
        noteMac(m, step, 14);
        if (isSpecial) { keepOthers(m, 0, 14, offsetof(Vu, accumulator)); storeQuad(m, 0, offsetof(Vu, accumulator)); return 0; }
        if (!fd) return 0;
        keepOthers(m, 0, 14, F(fd));
        return fd;
    }
    if (number == 0x1F) { // CLIP
        loadFactor(m, 1, fs); loadFactor(m, 2, ft);
        out(m, 0x4E1C0400 | 2 << 5 | 2); out(m, 0x4EA0F800 | 2 << 5 | 2); out(m, 0x6EA0F800 | 2 << 5 | 3);
        three(m, 0x6EA0E400, 4, 1, 2); fromTable(m, 6, Above); three(m, AndBits, 4, 4, 6);
        three(m, 0x6EA0E400, 5, 3, 1); fromTable(m, 6, Below); three(m, AndBits, 5, 5, 6);
        three(m, OrBits, 4, 4, 5);
        out(m, 0x4EB1B800 | 4 << 5 | 4); out(m, 0x1E260000 | 4 << 5 | 1);
        loadWord(m, 2, offsetof(Vu, clip));
        out(m, 0x2A000000 | 2 << 16 | 6 << 10 | 1 << 5 | 1);     // w1 | w2 << 6
        out(m, 0x12005C00 | 1 << 5 | 1);                        // 24 bits
        storeWord(m, 1, offsetof(Vu, clip)); storeWord(m, 1, placeOf(step->toClip, 1));
        return 0;
    }
    if (!ft) return 0;
    static const uint8_t bits[4] = { 0, 4, 12, 15 };
    uint32_t isClean = 1;
    if (number == 0x1D) { loadQuad(m, 0, F(fs)); out(m, 0x4EA0F800 | 0 << 5 | 0); isClean = m->clean >> fs & 1; }
    else if (number < 0x14) { loadQuad(m, 0, F(fs)); out(m, bits[number & 3] ? 0x4F00E400 | (64u - bits[number & 3]) << 16 : 0x4E21D800); }
    else { loadFactor(m, 0, fs); out(m, bits[number & 3] ? 0x4F00FC00 | (64u - bits[number & 3]) << 16 : 0x4EA1B800); isClean = 0; }
    keepOthers(m, 0, parts, F(ft));
    if (!isClean) m->clean &= ~(1u << ft); else if (parts == 15) m->clean |= 1u << ft;
    return ft;
}

// MARK: - The second one

static void placeInMemory(Maker *m, uint32_t whole, int32_t offset) { // to w1, in bytes
    loadHalf(m, 1, I(whole));
    if (offset) addNumber(m, 1, 1, offset);
    out(m, 0x531C2400 | 1 << 5 | 1);        // 10 bits of it, times 16
}
static void setWholeTo(Maker *m, uint32_t number, uint32_t reg, int isLate) {
    if (!number) return;
    if (isLate) { loadHalf(m, 8, I(number)); storeHalf(m, 8, offsetof(Vu, before)); }
    storeHalf(m, reg, I(number));
}
static void loadAsked(Maker *m, const Step *step, uint32_t reg, uint32_t number) { loadHalf(m, reg, step->isOld && (uint32_t)step->isOld == number ? offsetof(Vu, before) : I(number)); }

static void doLower(Maker *m, const Step *step, uint32_t held) { // held: v0 has something for that register
    const Pair *pair = &step->pair;
    if (pair->isNumber) return;
    uint32_t c = pair->codes[0], ft = c >> 16 & 31, fs = c >> 11 & 31, it = ft & 15, is = fs & 15, id = c >> 6 & 15, parts = c >> 21 & 15, from = c >> 21 & 3, group = c >> 25, kind = inner(c);
    int32_t offset = (int32_t)(c << 21) >> 21;
    int isLoad = group == 0 || kind == 0x34 || kind == 0x36, isStore = group == 1 || kind == 0x35 || kind == 0x37;
    if (isLoad || isStore) {
        uint32_t whole = isLoad ? is : it;
        if (kind == 0x36 || kind == 0x37) { loadHalf(m, 2, I(whole)); addNumber(m, 2, 2, -1); setWholeTo(m, whole, 2, 1); }
        placeInMemory(m, whole, group < 2 ? offset : 0);
        if (isLoad && ft) {
            out(m, 0x3CE04800 | 1 << 16 | InMemory << 5 | 20);
            keepOthers(m, 20, parts, F(ft)); storeQuad(m, 20, F(ft));
            m->clean &= ~(1u << ft);
        } else if (isStore) {
            loadQuad(m, 20, F(fs));
            if (parts != 15) { out(m, 0x3CE04800 | 1 << 16 | InMemory << 5 | 21); fromTable(m, 22, parts); three(m, WhereNot, 20, 21, 22); }
            out(m, 0x3CA04800 | 1 << 16 | InMemory << 5 | 20);
        }
        if (kind == 0x34 || kind == 0x35) { loadHalf(m, 2, I(whole)); addNumber(m, 2, 2, 1); setWholeTo(m, whole, 2, 1); }
        return;
    }
    switch (group) {
    case 0x04: {
        uint32_t part = parts >> 3 & 1 ? 0 : parts >> 2 & 1 ? 1 : parts >> 1 & 1 ? 2 : 3;
        if (!parts || !it) return;
        placeInMemory(m, is, offset);
        out(m, 0x11000000 | part * 4 << 10 | 1 << 5 | 1); out(m, 0x78604800 | 1 << 16 | InMemory << 5 | 2);
        setWholeTo(m, it, 2, 0);
        return;
    }
    case 0x05:
        placeInMemory(m, is, offset); loadHalf(m, 2, I(it));
        for (uint32_t part = 0; part < 4; part++) if (parts << part & 8) { out(m, 0x11000000 | part * 4 << 10 | 1 << 5 | 3); out(m, 0xB8204800 | 3 << 16 | InMemory << 5 | 2); }
        return;
    case 0x08: case 0x09:
        loadHalf(m, 1, I(is)); addNumber(m, 1, 1, pair->number); setWholeTo(m, it, 1, 1);
        return;
    case 0x10: case 0x12: case 0x13:
        loadWord(m, 1, placeOf(step->clip, 1)); setWord(m, 2, group == 0x13 ? ~c & 0xFFFFFF : c & 0xFFFFFF);
        if (group == 0x10) out(m, 0x6B00001F | 2 << 16 | 1 << 5); else if (group == 0x12) out(m, 0x6A00001F | 2 << 16 | 1 << 5); else out(m, 0x6A20001F | 1 << 16 | 2 << 5);    // of those that count, none is missing
        out(m, 0x1A9F07E0 | (group == 0x12 ? 0u : 1u) << 12 | 1);
        setWholeTo(m, 1, 1, 0);
        return;
    case 0x11: setWord(m, 1, c & 0xFFFFFF); storeWord(m, 1, offsetof(Vu, clip)); storeWord(m, 1, placeOf(step->toClip, 1)); return;
    case 0x18: case 0x1A: case 0x1B:
        loadWord(m, 1, placeOf(step->mac, 0)); loadHalf(m, 2, I(is));
        if (group == 0x18) { three(m, 0x6B000000, 31, 1, 2); out(m, 0x1A9F07E0 | 1u << 12 | 1); } else three(m, group == 0x1A ? 0x0A000000 : 0x2A000000, 1, 1, 2);
        setWholeTo(m, it, 1, 0);
        return;
    case 0x1C: loadWord(m, 1, placeOf(step->clip, 1)); out(m, 0x12002C00 | 1 << 5 | 1); setWholeTo(m, it, 1, 0); return;
    }
    if (step->isJump || step->isSecond) {
        uint32_t to = step->isJump ? InPc : 5;
        uint32_t behind = (step->at + 16) & 0x3FFF, aim = (step->at + 8 + (uint32_t)(offset * 8)) & 0x3FFF;
        if (group == 0x20 || group == 0x21) setWord(m, to, aim);
        else if (group == 0x24 || group == 0x25) { loadAsked(m, step, 1, is); out(m, 0x531D2800 | 1 << 5 | to); }     // 11 bits, times 8
        else {
            static const uint8_t conditions[8] = { 0, 1, 0, 0, 11, 12, 13, 10 };
            loadAsked(m, step, 1, is);
            if (group < 0x2C) { loadAsked(m, step, 2, it); three(m, 0x6B000000, 31, 1, 2); } else { out(m, 0x13003C00 | 1 << 5 | 1); out(m, 0x7100001F | 1 << 5); }
            setWord(m, 3, aim); setWord(m, 4, behind);
            out(m, 0x1A800000 | 4 << 16 | (uint32_t)conditions[group & 7] << 12 | 3 << 5 | to);
        }
        if (step->isSecond) storeWord(m, to, offsetof(Vu, branchTo));
        if (group == 0x21 || group == 0x25) { setWord(m, 1, step->at / 8 + 2); setWholeTo(m, it, 1, 1); }
        return;
    }
    switch (kind) {
    case 0x130: case 0x131: case 0x134: case 0x135: {
        static const uint32_t whats[6] = { 0x0B000000, 0x4B000000, 0, 0, 0x0A000000, 0x2A000000 };
        loadHalf(m, 1, I(is)); loadHalf(m, 2, I(it)); three(m, whats[kind & 7], 1, 1, 2); setWholeTo(m, id, 1, 1);
        return;
    }
    case 0x132: loadHalf(m, 1, I(is)); addNumber(m, 1, 1, (int32_t)(c << 21) >> 27); setWholeTo(m, it, 1, 1); return;
    case 0x30: case 0x31:
        if (!ft) return;
        loadQuad(m, 20, F(fs));
        if (kind == 0x31) out(m, 0x6E002000 | 20 << 16 | 20 << 5 | 20);
        keepOthers(m, 20, parts, F(ft)); storeQuad(m, 20, F(ft));
        if (!(m->clean >> fs & 1)) m->clean &= ~(1u << ft); else if (parts == 15) m->clean |= 1u << ft;
        return;
    case 0x3C: loadHalf(m, 1, F(fs) + from * 4); setWholeTo(m, it, 1, 1); return;
    case 0x3D:
        if (!ft) return;
        atVu(m, 0x79C00000, 2, 1, I(is)); out(m, 0x4E040C00 | 1 << 5 | 20);
        keepOthers(m, 20, parts, F(ft)); storeQuad(m, 20, F(ft)); m->clean &= ~(1u << ft);
        return;
    case 0x64:
        if (!ft) return;
        atVu(m, 0xBD400000, 4, 20, offsetof(Vu, p)); out(m, 0x4E040400 | 20 << 5 | 20);
        keepOthers(m, 20, parts, F(ft)); storeQuad(m, 20, F(ft)); m->clean &= ~(1u << ft);
        return;
    case 0x68: case 0x69: loadWord(m, 1, kind == 0x68 ? offsetof(Vu, top) : offsetof(Vu, itop)); setWholeTo(m, it, 1, 1); return;
    case 0x3B: case 0x7B: return;
    }
    // The others are done by Vu.c.
    if (held) storeQuad(m, 0, offsetof(Vu, held));
    if (kind == 0x6C) { loadHalf(m, 1, I(is)); out(m, 0x531C6C00 | 1 << 5 | 1); callHelp(m, (const void *)helpWithKick); }
    else { setWord(m, 1, c); setWord(m, 2, step->at); callHelp(m, (const void *)helpWithCode); if (pair->writtenLow) m->clean &= ~(1u << ft); }
    if (held) loadQuad(m, 0, offsetof(Vu, held));
}

// MARK: - Blocks

static void flushAll(void) { code.used = code.blockCount = code.programCount = 0; code.now = NULL; }
static Block *make(const Vu *vu, uint32_t pc, const State *in) {
    static Plan p;
    static Maker m;
    if (!plan(&p, vu, pc, in)) return NULL;
    if (code.blockCount == MOST_BLOCKS || code.used + ROOM > CODE_WORDS) return NULL;
    m.count = 0; m.clean = 1;
    out(&m, 0xA9BD7BFD); out(&m, 0xA90153F3); out(&m, 0xA9025BF5);
    out(&m, 0xAA0003E0 | 0 << 16 | InVu); out(&m, 0xAA0003E0 | 1 << 16 | InMemory); out(&m, 0xAA0003E0 | 2 << 16 | InTable);
    loadLimits(&m);
    if (!p.hasJump) { setWord(&m, InPc, (p.steps[p.count - 1].at + 8) & vu->programMask); }
    if (in->isJumping) loadWord(&m, InPc, offsetof(Vu, branchTo));
    for (uint32_t index = 0; index < p.count; index++) {
        const Step *step = &p.steps[index];
        if (step->takesQ) { loadWord(&m, 1, offsetof(Vu, nextQ)); storeWord(&m, 1, offsetof(Vu, q)); }
        if (step->takesP) { loadWord(&m, 1, offsetof(Vu, nextP)); storeWord(&m, 1, offsetof(Vu, p)); }
        uint32_t before = m.clean, held = doUpper(&m, step), after = m.clean;
        if (held) m.clean = (m.clean & ~(1u << held)) | (before & 1u << held);      // the second one still has the one before
        doLower(&m, step, held);
        if (step->pair.isNumber) { setWord(&m, 1, step->pair.codes[0]); storeWord(&m, 1, offsetof(Vu, immediate)); }
        if (held) { storeQuad(&m, 0, F(held)); m.clean = (m.clean & ~(1u << held)) | (after & 1u << held); }
    }
    // What is seen now and later, to where the next block looks for it.
    for (int isClip = 0; isClip < 2; isClip++) {
        const Noted *noted = isClip ? p.clips : p.macs;
        uint32_t first = isClip ? p.clipFirst : p.macFirst, count = (isClip ? p.clipCount : p.macCount) - first;
        for (uint32_t index = 0; index < count; index++) if (noted[first + index].place != (ENTRY | index)) loadWord(&m, 1 + index, placeOf(noted[first + index].place, isClip));
        for (uint32_t index = 0; index < count; index++) if (noted[first + index].place != (ENTRY | index)) storeWord(&m, 1 + index, (isClip ? offsetof(Vu, clips) : offsetof(Vu, macs)) + index * 4);
    }
    out(&m, 0xAA0003E0 | InPc << 16);
    out(&m, 0xA9425BF5); out(&m, 0xA94153F3); out(&m, 0xA8C37BFD); out(&m, 0xD65F03C0);
    if (m.count >= ROOM) return NULL;
    writeCode(code.used, m.words, m.count);
    Block *block = &code.blocks[code.blockCount++];
    memset(block, 0, sizeof *block);
    block->in = *in; block->out = p.out; block->pc = pc; block->cycles = p.length; block->isLast = p.isLast; block->second = p.second;
    block->go = (uint32_t (*)(Vu *, uint8_t *, const void *))(void *)(code.words + code.used);
    block->next = code.now->heads[pc / 8]; code.now->heads[pc / 8] = (uint16_t)code.blockCount;
    code.used += m.count;
    return block;
}
static Block *find(const Vu *vu, uint32_t pc, const State *state) {
    for (uint32_t number = code.now->heads[pc / 8]; number; number = code.blocks[number - 1].next) if (!memcmp(&code.blocks[number - 1].in, state, sizeof *state)) return &code.blocks[number - 1];
    return make(vu, pc, state);
}
static void useProgram(Vu *vu) {
    uint64_t sums[4] = { 1, 2, 3, 4 };
    for (uint32_t at = 0; at <= vu->programMask; at += 32) {
        uint64_t four[4];
        memcpy(four, vu->program + at, 32);
        for (int part = 0; part < 4; part++) { sums[part] = (sums[part] ^ four[part]) * 0x9E3779B97F4A7C15ull; sums[part] ^= sums[part] >> 32; }
    }
    uint64_t sum = ((sums[0] * 31 + sums[1]) * 31 + sums[2]) * 31 + sums[3];
    vu->isNewProgram = 0; code.now = NULL;
    for (uint32_t index = 0; index < code.programCount && !code.now; index++) if (code.programs[index].sum == sum) code.now = &code.programs[index];
    if (code.now) return;
    if (code.programCount == MOST_PROGRAMS) flushAll();
    code.now = &code.programs[code.programCount++];
    memset(code.now, 0, sizeof *code.now); code.now->sum = sum;
}
static int openCode(void) {
    if (code.words || code.isUnable) return code.words != NULL;
    code.isUnable = 1;
    code.blocks = malloc(MOST_BLOCKS * sizeof *code.blocks); code.programs = malloc(MOST_PROGRAMS * sizeof *code.programs);
    if (!code.blocks || !code.programs) return 0;
#ifdef __APPLE__
    void *words = mmap(NULL, CODE_WORDS * 4, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    code.words = words == MAP_FAILED ? NULL : words;
#else
    code.words = malloc(CODE_WORDS * 4);
#endif
    return code.words != NULL;
}

// Vu.c goes on where a block would begin.
static void handOver(Vu *vu, uint32_t pc, const State *state) {
    vu->pc = pc; vu->isHandedOver = 1; vu->branchAt = state->isJumping;
    for (int number = 0; number < 32; number++) { vu->ready[number] = vu->cycle + state->ready[number]; vu->written[number] = state->parts[number]; }
    vu->qAt = state->q == DUE ? vu->cycle : state->q ? vu->cycle + state->q : 0; vu->pAt = state->p == DUE ? vu->cycle : state->p ? vu->cycle + state->p : 0;
    vu->seenMac = vu->macs[0]; vu->seenClip = vu->clips[0]; vu->seenStatus = vu->status; vu->firstLater = vu->laterCount = 0;
    uint32_t mac = 1, clip = 1;
    while (mac < state->macCount || clip < state->clipCount) { // both in one order
        uint32_t macAt = mac < state->macCount ? state->macs[mac] : 255, clipAt = clip < state->clipCount ? state->clips[clip] : 255, at = macAt < clipAt ? macAt : clipAt;
        if (macAt == at) mac++;
        if (clipAt == at) clip++;
        vu->later[vu->laterCount].at = vu->cycle + at; vu->later[vu->laterCount].mac = vu->macs[mac - 1]; vu->later[vu->laterCount].clip = vu->clips[clip - 1]; vu->later[vu->laterCount++].status = vu->status;
    }
    vu->mac = vu->macs[state->macCount - 1];
    vu->changed = state->changed ? state->changed : -1; vu->changedAt = vu->cycle - 1;
}
int vuRunCode(Vu *vu, uint64_t most) {
    if (!openCode()) return -1;
    if (vu->isNewProgram || !code.now) useProgram(vu);
    if (code.blockCount + 512 > MOST_BLOCKS || code.used + 64 * ROOM > CODE_WORDS) { flushAll(); useProgram(vu); }     // never while one runs
    static State clear = { .macCount = 1, .clipCount = 1 };
    const State *state = &clear;
    State jumping;
    uint32_t pc = vu->pc;
    uint64_t passed = 0, before = ps2Round();
    vu->macs[0] = vu->mac; vu->clips[0] = vu->clip;
    Block *block = find(vu, pc, state);
    int result = -1;
    while (block) {
        pc = block->go(vu, vu->memory, table);
        passed += block->cycles; vu->cycle += block->cycles; state = &block->out;
        if (pc == block->second) { jumping = block->out; jumping.isJumping = 1; state = &jumping; }
        if (block->isLast) {
            if (state->q) vu->q = vu->nextQ;
            if (state->p) vu->p = vu->nextP;
            vu->qAt = vu->pAt = 0; vu->mac = vu->macs[state->macCount - 1];
            vu->pc = pc; vu->isRunning = 0;
            result = 0;
            break;
        }
        if (passed > most) { vu->pc = pc; result = 1; break; }
        int which = block->links[0].block && block->links[0].pc != pc;
        if (!block->links[which].block || block->links[which].pc != pc) { block->links[which].block = find(vu, pc, state); block->links[which].pc = pc; }
        block = block->links[which].block;
    }
    ps2RoundAsBefore(before);
    if (result < 0) handOver(vu, pc, state);
    return result;
}
#else
int vuRunCode(Vu *vu, uint64_t most) { return -1; }
#endif
