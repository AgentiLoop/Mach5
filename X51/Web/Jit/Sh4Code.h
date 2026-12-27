// The SH-4 of Sh4.h as machine code: what the game's program does from one place to the next jump becomes a Block of Arm64
// instructions, the first time it comes there, and blocks lead straight to each other. All sixteen registers of the SH-4 and the
// sixteen numbers of its bank in front are in registers all the time. An instruction that is not usual (Sh4.h), or not known
// here, is not begun: the block stops in front of it, and coreStep does that one.
//
// Nothing says so when a script changes the program. So every block is compared with what it was made from the first time it is
// used after JavaScript has run (`epoch`); what the program changes itself is seen when it is written (`map`).

// MARK: - Registers

// x0-x15: r0-r15. s16-s31: fr0-fr15; the bank behind is in memory. x16, x17, s0-s7: for a moment. x18 is not ours.
enum { CodeCore = 19, CodeRam, CodeBudget, CodeT, CodePages, CodeMap, CodePc, CodePr, CodeSite, CodeLimit, CodeEpochs, CodeTemp };
#define CODE_FLOAT(number) (16u + (number))
#define CODE_REACH 0xFFFFF8u                // addresses up to here have eight bytes
enum { CodeDispatch = 0, CodeStep = 1 };    // why a block has stopped, in place of a site: another is to go on; coreStep first
enum { IsEqual, IsNotEqual, IsHigherSame, IsLower, IsOverflow = 6, IsNoOverflow, IsHigher, IsGreaterEqual = 10, IsLess, IsGreater, IsFlagless = 255 };

// MARK: - What is kept

#define CODE_WORDS (4u << 20)
#define CODE_BLOCKS 65536u
#define CODE_SOURCES (1u << 20)
#define CODE_LONGEST 64                     // instructions of a block
#define CODE_ROOM 6000                      // words, which no block needs
typedef struct { uint32_t pc, count, words, at, source; } Block;      // count: of its instructions, words: that it was made from
typedef struct { void *go[2048]; uint32_t numbers[2048]; } CodePage;    // of 4 KB. go: where a jump may lead to right away; numbers: + 1, of blocks
typedef struct CoreCode {
    uint8_t *ram, *map;                     // map: a byte for each 64 of the memory, whether blocks were made from it
    uint32_t *code, *epochs;                // epochs: of each block, when it was last compared
    uint16_t *sources;
    Block *blocks;
    uint32_t used, first, leave, blockCount, sourceCount, epoch, flushes, lastUse;
    uint64_t hooks;                         // a number made of where jumps lead to JavaScript
    CodePage *pages[4 * 4096], none;        // for each of the four modes: which bank is in front, and how much `fmov` moves
} CoreCode;
static float (*codeAngles)[2];              // sines and cosines of all angles there are

static void codeWrite(CoreCode *code, uint32_t at, const uint32_t *words, uint32_t count)
{
#ifdef __APPLE__
    pthread_jit_write_protect_np(0);
    memcpy(code->code + at, words, count * 4);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(code->code + at, count * 4);
#else
    memcpy(code->code + at, words, count * 4);
    jitSeeCode(code->code + at, count * 4);
#endif
}

static void codeFree(CoreCode *code)
{
    if (!code) return;
    for (int page = 0; page < 4 * 4096; page++) if (code->pages[page] != &code->none) free(code->pages[page]);
#ifdef __APPLE__
    if (code->code) munmap(code->code, CODE_WORDS * 4);
#else
    free(code->code);
#endif
    free(code->map); free(code->epochs); free(code->sources); free(code->blocks); free(code);
}

static void codeFlush(CoreCode *code)
{
    for (int page = 0; page < 4 * 4096; page++) if (code->pages[page] != &code->none) memset(code->pages[page], 0, sizeof(CodePage));
    memset(code->map, 0, 1u << 18);
    memset(code->epochs, 0, code->blockCount * 4);
    code->used = code->first;
    code->blockCount = code->sourceCount = 0;
    code->flushes++;
}

// MARK: - Instructions

typedef struct { uint8_t kind, to, restoresPr, isPair; uint32_t at, back, pc, done; } CodeAside;     // away from the straight way. done: how many instructions are behind it then
enum { AsideStep, AsideRead, AsideReadFloat, AsideWrite, AsideTaken };
typedef struct {
    Core *core;
    CoreCode *code;
    uint32_t out[CODE_ROOM], count, pc, done;       // pc, done: of the instruction (in front of its jump, if it is behind one)
    CodeAside aside[CODE_LONGEST * 4];
    int asideCount, isBehind, restoresPr, flag;     // flag: with which condition T has just been made, or IsFlagless
    uint32_t fb, sz;
} CodeMaker;

static void out(CodeMaker *m, uint32_t word) { if (m->count < CODE_ROOM) m->out[m->count++] = word; }
#define RRR(d, n, k) ((uint32_t)(k) << 16 | (uint32_t)(n) << 5 | (uint32_t)(d))
static void outNumber(CodeMaker *m, uint32_t d, uint32_t value)
{
    if (value >= 0xFFFF0000u) { out(m, 0x12800000u | (~value & 0xFFFF) << 5 | d); return; }
    if (value & 0xFFFF || !value) { out(m, 0x52800000u | (value & 0xFFFF) << 5 | d); if (value >> 16) out(m, 0x72A00000u | (value >> 16) << 5 | d); }
    else out(m, 0x52A00000u | (value >> 16) << 5 | d);
}
static void outMove(CodeMaker *m, uint32_t d, uint32_t n) { if (d != n) out(m, 0x2A0003E0u | n << 16 | d); }
static void outAdd(CodeMaker *m, uint32_t d, uint32_t n, int32_t by) { if (by >= 0) { if (by || d != n) out(m, 0x11000000u | (uint32_t)by << 10 | n << 5 | d); } else out(m, 0x51000000u | (uint32_t)-by << 10 | n << 5 | d); }
static void outLeft(CodeMaker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x53000000u | (32 - by) % 32 << 16 | (31 - by) << 10 | n << 5 | d); }
static void outRight(CodeMaker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x53007C00u | by << 16 | n << 5 | d); }
static void outRightSigned(CodeMaker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x13007C00u | by << 16 | n << 5 | d); }
static void outTurn(CodeMaker *m, uint32_t d, uint32_t n, uint32_t by) { out(m, 0x13800000u | n << 16 | by << 10 | n << 5 | d); }        // to the right
static void outLoadWord(CodeMaker *m, uint32_t d, size_t field) { out(m, 0xB9400000u | (uint32_t)(field / 4) << 10 | CodeCore << 5 | d); }
static void outStoreWord(CodeMaker *m, uint32_t d, size_t field) { out(m, 0xB9000000u | (uint32_t)(field / 4) << 10 | CodeCore << 5 | d); }
static void outLoadPlace(CodeMaker *m, uint32_t d, size_t field) { out(m, 0xF9400000u | (uint32_t)(field / 8) << 10 | CodeCore << 5 | d); }
#define FIELD(name) offsetof(Core, name)
static void outT(CodeMaker *m, int when) { out(m, 0x1A9F07E0u | (uint32_t)(when ^ 1) << 12 | CodeT); m->flag = when; }
static void outCompare(CodeMaker *m, uint32_t n, uint32_t k) { out(m, 0x6B00001Fu | RRR(0, n, k)); }
static void outCompareNothing(CodeMaker *m, uint32_t n) { out(m, 0x7100001Fu | n << 5); }
static void outFloats(CodeMaker *m, uint32_t from, int isStored) // all sixteen, from x16 + 4 * from
{
    for (uint32_t two = 0; two < 16; two += 2) out(m, (isStored ? 0x2D000000u : 0x2D400000u) | (from + two) << 15 | CODE_FLOAT(two + 1) << 10 | 16 << 5 | CODE_FLOAT(two));
}

static void addAside(CodeMaker *m, int kind, uint32_t to, int isPair)
{
    m->aside[m->asideCount++] = (CodeAside){ (uint8_t)kind, (uint8_t)to, (uint8_t)m->restoresPr, (uint8_t)isPair, m->count, 0, m->pc, m->done };
}

// w17 becomes where the address in a register is in the memory. Aside: what lies in no memory reads as 0 and is not written.
static void outPlace(CodeMaker *m, uint32_t address, int kind, uint32_t to, int isPair)
{
    out(m, 0x52060400u | address << 5 | 17);        // eor w17, address, #0x0C000000
    out(m, 0x12007000u | 17 << 5 | 17);             // and w17, w17, #0x1FFFFFFF
    outCompare(m, 17, CodeLimit);
    addAside(m, kind, to, isPair);
    out(m, 0x54000000u | IsHigher);
}
static void endPlace(CodeMaker *m, int first) { m->aside[first].back = m->count; }

enum { LoadByte = 0x38E04800, LoadHalf = 0x78E04800, LoadWord = 0xB8604800, StoreByte = 0x38204800, StoreHalf = 0x78204800, StoreWord = 0xB8204800, LoadFloat = 0xBC604800, StoreFloat = 0xBC204800, LoadTwo = 0xFC604800, StoreTwo = 0xFC204800 };
static void outRead(CodeMaker *m, uint32_t how, uint32_t to, uint32_t address)
{
    int first = m->asideCount;
    outPlace(m, address, how == LoadFloat ? AsideReadFloat : AsideRead, to, 0);
    out(m, how | 17 << 16 | CodeRam << 5 | to);
    endPlace(m, first);
}
// Where blocks come from nothing is written here: coreStep does it, and sees to it that they are compared again.
static void outMayWrite(CodeMaker *m)
{
    outRight(m, 16, 17, 6);
    out(m, 0x38604800u | 16 << 16 | CodeMap << 5 | 16);
    addAside(m, AsideStep, 0, 0);
    out(m, 0x35000000u | 16);
}
// field: what is written, if it is in no register, or 0
static void outWrite(CodeMaker *m, uint32_t how, uint32_t from, uint32_t address, size_t field)
{
    int first = m->asideCount;
    outPlace(m, address, AsideWrite, 0, 0);
    outMayWrite(m);
    if (field) outLoadWord(m, from, field);
    out(m, how | 17 << 16 | CodeRam << 5 | from);
    endPlace(m, first);
}
static void outBehind(CodeMaker *m, uint32_t number, int isStored) // two of the bank behind, from or to s0 and s1
{
    outLoadPlace(m, 16, FIELD(f));
    out(m, (isStored ? 0xFD000000u : 0xFD400000u) | (16 - m->fb + number) / 2 << 10 | 16 << 5 | 0);
}

// MARK: - Numbers with a point

// JavaScript calculates with 53 bits and then takes 24. With one operation that is what 24 bits give at once; with more it is not.
#define DOUBLE(d, s) out(m, 0x1E22C000u | (uint32_t)(s) << 5 | (uint32_t)(d))
#define SINGLE(s, d) out(m, 0x1E624000u | (uint32_t)(d) << 5 | (uint32_t)(s))
static int makeFloat(CodeMaker *m, uint32_t n)
{
    uint32_t to = n >> 8 & 15, from = n >> 4 & 15, kind = n & 15, x = CODE_FLOAT(to), y = CODE_FLOAT(from);
    if (n == 0xF3FD) { m->sz ^= 1; outNumber(m, 16, m->sz); outStoreWord(m, 16, FIELD(sz)); return 1; }
    if (n == 0xFBFD) {
        outLoadPlace(m, 16, FIELD(f));
        outFloats(m, m->fb, 1);
        m->fb = 16 - m->fb;
        outFloats(m, m->fb, 0);
        outNumber(m, 17, m->fb); outStoreWord(m, 17, FIELD(fb));
        return 1;
    }
    switch (kind) {
    case 0: out(m, 0x1E202800u | RRR(x, x, y)); return 1;
    case 1: out(m, 0x1E203800u | RRR(x, x, y)); return 1;
    case 2: out(m, 0x1E200800u | RRR(x, x, y)); return 1;
    case 3:
        out(m, 0x1E202008u | y << 5);
        addAside(m, AsideStep, 0, 0); out(m, 0x54000000u | IsEqual);
        out(m, 0x1E201800u | RRR(x, x, y));
        return 1;
    case 4: out(m, 0x1E202000u | RRR(0, x, y)); outT(m, IsEqual); return 1;
    case 5: out(m, 0x1E202000u | RRR(0, x, y)); outT(m, IsGreater); return 1;
    case 14:
        DOUBLE(0, CODE_FLOAT(0)); DOUBLE(1, y); DOUBLE(2, x);
        out(m, 0x1E600800u | RRR(0, 0, 1)); out(m, 0x1E602800u | RRR(0, 0, 2)); SINGLE(x, 0);
        return 1;
    case 6: case 7: case 8: case 9: case 10: case 11: case 12: {
        int isRead = kind == 6 || kind == 8 || kind == 9, first = m->asideCount;
        uint32_t address = isRead ? from : to, size = m->sz ? 8 : 4;
        if (kind == 12 && !m->sz) { out(m, 0x1E204000u | y << 5 | x); return 1; }
        if (kind == 12) {
            if (from & 1) outBehind(m, from & 14, 0);
            else out(m, 0x0E801800u | RRR(0, y, y + 1));        // uzp1: the first of each
            if (to & 1) outBehind(m, to & 14, 1);
            else { out(m, 0x1E204000u | 0 << 5 | x); out(m, 0x5E0C0400u | 0 << 5 | (x + 1)); }
            return 1;
        }
        if (kind == 6 || kind == 7) { out(m, 0x0B000000u | RRR(16, address, 0)); address = 16; }
        if (kind == 11) { outAdd(m, 16, to, -(int32_t)size); address = 16; }
        if (!m->sz) { if (isRead) outRead(m, LoadFloat, x, address); else outWrite(m, StoreFloat, y, address, 0); }
        else if (isRead) {
            outPlace(m, address, AsideReadFloat, 0, 1);
            out(m, LoadTwo | 17 << 16 | CodeRam << 5 | 0);
            endPlace(m, first);
            if (to & 1) outBehind(m, to & 14, 1);
            else { out(m, 0x1E204000u | 0 << 5 | x); out(m, 0x5E0C0400u | 0 << 5 | (x + 1)); }
        } else {
            outPlace(m, address, AsideWrite, 0, 1);
            outMayWrite(m);
            if (from & 1) outBehind(m, from & 14, 0); else out(m, 0x0E801800u | RRR(0, y, y + 1));
            out(m, StoreTwo | 17 << 16 | CodeRam << 5 | 0);
            endPlace(m, first);
        }
        if (kind == 9) outAdd(m, from, from, (int32_t)size);
        if (kind == 11) outAdd(m, to, to, -(int32_t)size);
        return 1;
    }
    case 13: break;
    default: return 0;
    }
    switch (from) {
    case 0: outLoadWord(m, 16, FIELD(fpul)); out(m, 0x1E270000u | 16 << 5 | x); return 1;
    case 1: out(m, 0x1E260000u | x << 5 | 16); outStoreWord(m, 16, FIELD(fpul)); return 1;
    case 2: outLoadWord(m, 16, FIELD(fpul)); out(m, 0x1E220000u | 16 << 5 | x); return 1;
    case 3:
        out(m, 0x1E380000u | x << 5 | 16);
        outNumber(m, 17, 0x80000000u);
        out(m, 0x1E202000u | RRR(0, x, x));
        out(m, 0x1A800000u | IsNoOverflow << 12 | RRR(16, 16, 17));
        outStoreWord(m, 16, FIELD(fpul));
        return 1;
    case 4: out(m, 0x1E214000u | x << 5 | x); return 1;
    case 5: out(m, 0x1E20C000u | x << 5 | x); return 1;
    case 6:
        outNumber(m, 16, 0x7FC00000u); out(m, 0x1E270000u | 16 << 5 | 1);
        out(m, 0x1E21C000u | x << 5 | 0);
        out(m, 0x1E202008u | x << 5);
        out(m, 0x1E200C00u | IsGreaterEqual << 12 | RRR(x, 0, 1));
        return 1;
    case 7:
        outNumber(m, 16, 0x7F800000u); out(m, 0x1E270000u | 16 << 5 | 3);
        DOUBLE(0, x); out(m, 0x1E61C000u | 0 << 5 | 0); out(m, 0x1E6E1000u | 1); out(m, 0x1E601800u | RRR(0, 1, 0)); SINGLE(0, 0);
        out(m, 0x1E202008u | x << 5);
        out(m, 0x1E200C00u | IsGreater << 12 | RRR(x, 0, 3));
        return 1;
    case 8: out(m, 0x1E270000u | 31 << 5 | x); return 1;
    case 9: out(m, 0x1E2E1000u | x); return 1;
    case 14: {
        uint32_t left = CODE_FLOAT(to & 12), right = CODE_FLOAT((to & 3) * 4);
        out(m, 0x2F00E400u | 0);
        for (uint32_t index = 0; index < 4; index++) { DOUBLE(1, right + index); DOUBLE(2, left + index); out(m, 0x1E600800u | RRR(1, 1, 2)); out(m, 0x1E602800u | RRR(0, 0, 1)); }
        SINGLE(left + 3, 0);
        return 1;
    }
    case 15:
        if (!(to & 1)) {
            outLoadWord(m, 16, FIELD(fpul));
            out(m, 0x12003C00u | 16 << 5 | 16);
            outLoadPlace(m, 17, FIELD(angles));
            out(m, 0x8B000C00u | RRR(17, 17, 16));
            out(m, 0x2D400000u | (x + 1) << 10 | 17 << 5 | x);
            return 1;
        }
        if ((to & 3) != 1) return 0;
        // The matrix is the bank behind. Two of the four at once: sums of doubles, from the first to the last.
        uint32_t row = CODE_FLOAT(to & 12);
        outLoadPlace(m, 16, FIELD(f));
        for (uint32_t index = 0; index < 4; index++) DOUBLE(index, row + index);
        for (uint32_t half = 0; half < 2; half++) for (uint32_t index = 0; index < 4; index++) {
            uint32_t sum = 4 + half, part = index ? 6 : sum;
            out(m, 0xFD400000u | (16 - m->fb + index * 4 + half * 2) / 2 << 10 | 16 << 5 | part);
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

static void outKnownPlace(CodeMaker *m, uint32_t how, uint32_t to, uint32_t address) { outNumber(m, 17, address & 0xFFFFFF); out(m, how | 17 << 16 | CodeRam << 5 | to); }

static int makeInstruction(CodeMaker *m, uint32_t n, uint32_t t) // t: where it is. 0: it is not known, and nothing was made
{
    static const uint32_t loads[3] = { LoadByte, LoadHalf, LoadWord }, stores[3] = { StoreByte, StoreHalf, StoreWord };
    uint32_t r = n >> 8 & 15, i = n >> 4 & 15, k = n & 15, o = n & 255, a;
    m->flag = IsFlagless;
    switch (n >> 12) {
    case 0:
        if (n == 9 || (k == 3 && i >= 8 && i <= 11)) return 1;
        switch (n) {
        case 8: outNumber(m, CodeT, 0); return 1;
        case 24: outNumber(m, CodeT, 1); return 1;
        case 40: outStoreWord(m, 31, FIELD(mach)); outStoreWord(m, 31, FIELD(macl)); return 1;
        case 72: outStoreWord(m, 31, FIELD(s)); return 1;
        case 88: outNumber(m, 16, 1); outStoreWord(m, 16, FIELD(s)); return 1;
        case 25: outStoreWord(m, 31, FIELD(mq)); outStoreWord(m, 31, FIELD(q)); outNumber(m, CodeT, 0); return 1;
        }
        switch (o) {
        case 2: return 0;
        case 18: outLoadWord(m, r, FIELD(gbr)); return 1;
        case 10: outLoadWord(m, r, FIELD(mach)); return 1;
        case 26: outLoadWord(m, r, FIELD(macl)); return 1;
        case 42: outMove(m, r, CodePr); return 1;
        case 90: outLoadWord(m, r, FIELD(fpul)); return 1;
        case 106: outNumber(m, r, 262145 | m->sz << 20 | (uint32_t)(m->fb != 0) << 21); return 1;
        case 41: outMove(m, r, CodeT); return 1;
        case 195: outWrite(m, StoreWord, 0, r, 0); return 1;
        }
        if (k >= 4 && k <= 6) { out(m, 0x0B000000u | RRR(16, r, 0)); outWrite(m, stores[k - 4], i, 16, 0); return 1; }
        if (k == 7) { out(m, 0x1B007C00u | RRR(16, r, i)); outStoreWord(m, 16, FIELD(macl)); return 1; }
        if (k >= 12 && k <= 14) { out(m, 0x0B000000u | RRR(16, i, 0)); outRead(m, loads[k - 12], r, 16); return 1; }
        return 0;
    case 1: outAdd(m, 16, r, (int32_t)k * 4); outWrite(m, StoreWord, i, 16, 0); return 1;
    case 2:
        switch (k) {
        case 0: case 1: case 2: outWrite(m, stores[k], i, r, 0); return 1;
        case 4: case 5: case 6: outAdd(m, 16, r, -(1 << (k - 4))); outWrite(m, stores[k - 4], i, 16, 0); outAdd(m, r, r, -(1 << (k - 4))); return 1;
        case 7: outRight(m, 16, r, 31); outRight(m, 17, i, 31); outStoreWord(m, 16, FIELD(q)); outStoreWord(m, 17, FIELD(mq)); out(m, 0x4A000000u | RRR(CodeT, 16, 17)); return 1;
        case 8: out(m, 0x6A00001Fu | RRR(0, r, i)); outT(m, IsEqual); return 1;
        case 9: out(m, 0x0A000000u | RRR(r, r, i)); return 1;
        case 10: out(m, 0x4A000000u | RRR(r, r, i)); return 1;
        case 11: out(m, 0x2A000000u | RRR(r, r, i)); return 1;
        case 13: out(m, 0x13804000u | RRR(r, i, r)); return 1;
        case 14: out(m, 0x12003C00u | r << 5 | 16); out(m, 0x12003C00u | i << 5 | 17); goto multiply;
        case 15: out(m, 0x13003C00u | r << 5 | 16); out(m, 0x13003C00u | i << 5 | 17);
        multiply: out(m, 0x1B007C00u | RRR(16, 16, 17)); outStoreWord(m, 16, FIELD(macl)); return 1;
        }
        return 0;
    case 3:
        switch (k) {
        case 0: case 2: case 3: case 6: case 7: outCompare(m, r, i); outT(m, k == 0 ? IsEqual : k == 2 ? IsHigherSame : k == 3 ? IsGreaterEqual : k == 6 ? IsHigher : IsGreater); return 1;
        case 4: { // one step of a division, see coreDivide
            if (m->isBehind) return 0;
            outMove(m, CodePc, i);
            outLoadWord(m, 16, FIELD(q)); outLoadWord(m, CodeSite, FIELD(mq));
            outRight(m, 17, r, 31);
            out(m, 0x2A000400u | RRR(r, CodeT, r));
            outCompare(m, 16, CodeSite);
            out(m, 0x54000000u | 4 << 5 | IsNotEqual);
            out(m, 0x6B000000u | RRR(r, r, CodePc)); out(m, 0x1A9F07E0u | IsHigherSame << 12 | 16);
            out(m, 0x14000000u | 3);
            out(m, 0x2B000000u | RRR(r, r, CodePc)); out(m, 0x1A9F07E0u | IsLower << 12 | 16);
            out(m, 0x4A000000u | RRR(16, 16, 17));
            out(m, 0x4A000000u | RRR(17, 16, CodeSite)); outStoreWord(m, 17, FIELD(q));
            out(m, 0x52000000u | 16 << 5 | CodeT);
            return 1;
        }
        case 5: case 13: out(m, (k == 5 ? 0x9BA07C00u : 0x9B207C00u) | RRR(16, r, i)); outStoreWord(m, 16, FIELD(macl)); out(m, 0xD360FC00u | 16 << 5 | 16); outStoreWord(m, 16, FIELD(mach)); return 1;
        case 8: out(m, 0x4B000000u | RRR(r, r, i)); return 1;
        case 10: out(m, 0x6B00001Fu | RRR(0, 31, CodeT)); out(m, 0x7A000000u | RRR(r, r, i)); outT(m, IsLower); return 1;
        case 11: out(m, 0x6B000000u | RRR(r, r, i)); outT(m, IsOverflow); return 1;
        case 12: out(m, 0x0B000000u | RRR(r, r, i)); return 1;
        case 14: out(m, 0x7100041Fu | CodeT << 5); out(m, 0x3A000000u | RRR(r, r, i)); outT(m, IsHigherSame); return 1;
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
        switch (o) {
        case 0: case 32: outRight(m, CodeT, r, 31); outLeft(m, r, r, 1); return 1;
        case 1: out(m, 0x12000000u | r << 5 | CodeT); outRight(m, r, r, 1); return 1;
        case 33: out(m, 0x12000000u | r << 5 | CodeT); outRightSigned(m, r, r, 1); return 1;
        case 4: outRight(m, CodeT, r, 31); outTurn(m, r, r, 31); return 1;
        case 5: out(m, 0x12000000u | r << 5 | CodeT); outTurn(m, r, r, 1); return 1;
        case 36: outRight(m, 16, r, 31); out(m, 0x2A000400u | RRR(r, CodeT, r)); outMove(m, CodeT, 16); return 1;
        case 37: out(m, 0x12000000u | r << 5 | 16); out(m, 0x13800400u | RRR(r, CodeT, r)); outMove(m, CodeT, 16); return 1;
        case 8: outLeft(m, r, r, 2); return 1;
        case 9: outRight(m, r, r, 2); return 1;
        case 24: outLeft(m, r, r, 8); return 1;
        case 25: outRight(m, r, r, 8); return 1;
        case 40: outLeft(m, r, r, 16); return 1;
        case 41: outRight(m, r, r, 16); return 1;
        case 16: out(m, 0x71000400u | r << 5 | r); outT(m, IsEqual); return 1;
        case 17: outCompareNothing(m, r); outT(m, IsGreaterEqual); return 1;
        case 21: outCompareNothing(m, r); outT(m, IsGreater); return 1;
        case 10: outStoreWord(m, r, FIELD(mach)); return 1;
        case 26: outStoreWord(m, r, FIELD(macl)); return 1;
        case 42: out(m, 0x93407C00u | r << 5 | CodePr); return 1;
        case 90: outStoreWord(m, r, FIELD(fpul)); return 1;
        case 30: outStoreWord(m, r, FIELD(gbr)); return 1;
        case 2: case 18: case 34: case 82: case 98: case 19: {
            size_t field = o == 2 ? FIELD(mach) : o == 18 ? FIELD(macl) : o == 82 ? FIELD(fpul) : FIELD(gbr);
            uint32_t from = 16;
            if (o == 34) { from = CodePr; field = 0; }
            if (o == 98 && m->isBehind) return 0;
            outAdd(m, 16, r, -4);
            if (o == 98) {
                outMove(m, CodePc, 16); outNumber(m, CodeSite, 262145 | m->sz << 20 | (uint32_t)(m->fb != 0) << 21);
                outWrite(m, StoreWord, CodeSite, CodePc, 0);
            } else outWrite(m, StoreWord, from, 16, field);
            outAdd(m, r, r, -4);
            return 1;
        }
        case 6: case 22: case 38: case 86: case 23:
            outRead(m, LoadWord, 16, r);
            outAdd(m, r, r, 4);
            if (o == 38) { out(m, 0x93407C00u | 16 << 5 | CodePr); return 1; }
            outStoreWord(m, 16, o == 6 ? FIELD(mach) : o == 22 ? FIELD(macl) : o == 86 ? FIELD(fpul) : FIELD(gbr));
            return 1;
        }
        return 0;
    case 5: outAdd(m, 16, i, (int32_t)k * 4); outRead(m, LoadWord, r, 16); return 1;
    case 6:
        switch (k) {
        case 0: case 1: case 2: outRead(m, loads[k], r, i); return 1;
        case 3: outMove(m, r, i); return 1;
        case 4: case 5: case 6: outRead(m, loads[k - 4], r, i); if (r != i) outAdd(m, i, i, 1 << (k - 4)); return 1;
        case 7: out(m, 0x2A2003E0u | i << 16 | r); return 1;
        case 8: out(m, 0x5AC00400u | i << 5 | 16); outMove(m, r, i); out(m, 0x33003C00u | 16 << 5 | r); return 1;
        case 9: outTurn(m, r, i, 16); return 1;
        case 10: out(m, 0x6B00001Fu | RRR(0, 31, CodeT)); out(m, 0x7A000000u | RRR(r, 31, i)); outT(m, IsLower); return 1;
        case 11: out(m, 0x4B0003E0u | i << 16 | r); return 1;
        case 12: out(m, 0x12001C00u | i << 5 | r); return 1;
        case 13: out(m, 0x12003C00u | i << 5 | r); return 1;
        case 14: out(m, 0x13001C00u | i << 5 | r); return 1;
        default: out(m, 0x13003C00u | i << 5 | r); return 1;
        }
    case 7: outAdd(m, r, r, (int8_t)o); return 1;
    case 8:
        switch (r) {
        case 0: case 1: outAdd(m, 16, i, (int32_t)(k << r)); outWrite(m, stores[r], 0, 16, 0); return 1;
        case 4: case 5: outAdd(m, 16, i, (int32_t)(k << (r - 4))); outRead(m, loads[r - 4], 0, 16); return 1;
        case 8: outNumber(m, 16, (uint32_t)(int8_t)o); outCompare(m, 0, 16); outT(m, IsEqual); return 1;
        }
        return 0;
    case 9: a = t + 4 + o * 2; if ((a & 0xFFFFFF) > CODE_REACH || !IN_RAM(a)) return 0; outKnownPlace(m, LoadHalf, r, a); return 1;
    case 12:
        switch (r) {
        case 0: case 1: case 2: outLoadWord(m, 16, FIELD(gbr)); outAdd(m, 16, 16, (int32_t)(o << r)); outWrite(m, stores[r], 0, 16, 0); return 1;
        case 4: case 5: case 6: outLoadWord(m, 16, FIELD(gbr)); outAdd(m, 16, 16, (int32_t)(o << (r - 4))); outRead(m, loads[r - 4], 0, 16); return 1;
        case 7: outNumber(m, 0, (t & ~3u) + 4 + o * 4); return 1;
        case 8: outNumber(m, 16, o); out(m, 0x6A00001Fu | RRR(0, 0, 16)); outT(m, IsEqual); return 1;
        case 9: case 10: case 11: outNumber(m, 16, o); out(m, (r == 9 ? 0x0A000000u : r == 10 ? 0x4A000000u : 0x2A000000u) | RRR(0, 0, 16)); return 1;
        }
        return 0;
    case 13: a = (t & ~3u) + 4 + o * 4; if ((a & 0xFFFFFF) > CODE_REACH || !IN_RAM(a)) return 0; outKnownPlace(m, LoadWord, r, a); return 1;
    case 14: outNumber(m, r, (uint32_t)(int8_t)o); return 1;
    case 15: return makeFloat(m, n);
    }
    return 0;
}

// MARK: - Blocks

typedef struct { uint32_t at, pc; } CodeLink;
static void outLeave(CodeMaker *m) { out(m, 0x14000000u | ((m->code->leave - (m->code->used + m->count)) & 0x3FFFFFF)); }
static void outStop(CodeMaker *m, uint32_t pc, int why) { outNumber(m, CodePc, pc); outNumber(m, CodeSite, (uint32_t)why); outLeave(m); }
static void outGoBack(CodeMaker *m, uint32_t at) { out(m, 0x14000000u | ((at - m->count) & 0x3FFFFFF)); }
static void leadHere(CodeMaker *m, uint32_t at) { m->out[at] |= ((m->count - at) & 0x7FFFF) << 5; }

// What `core` is at, up to the next jump that is always taken. The number of the block; -1: there is no room.
static int makeBlock(CoreCode *code, Core *core, uint32_t start)
{
    static CodeMaker maker;
    CodeMaker *m = &maker;
    CodeLink links[CODE_LONGEST + 1];
    int linkCount = 0, isOver = 0, stops = 0;
    uint32_t t = start, done = 0, number = code->blockCount, mode = (uint32_t)(core->fb != 0) | (uint32_t)core->sz << 1, counting, stale, late;
    const uint8_t *ram = core->ram;
    if (number == CODE_BLOCKS || code->used + CODE_ROOM > CODE_WORDS || code->sourceCount + 2 * CODE_LONGEST > CODE_SOURCES) return -1;
    m->core = core; m->code = code; m->count = 0; m->asideCount = 0; m->flag = IsFlagless; m->fb = (uint32_t)core->fb; m->sz = (uint32_t)core->sz;
    outLoadWord(m, 16, FIELD(epoch));
    out(m, 0x91400000u | (number >> 10) << 10 | CodeEpochs << 5 | 17);
    out(m, 0xB9400000u | (number & 1023) << 10 | 17 << 5 | 17);
    outCompare(m, 16, 17);
    stale = m->count; out(m, 0x54000000u | IsNotEqual);
    counting = m->count; out(m, 0x71000000u | CodeBudget << 5 | CodeBudget);
    late = m->count; out(m, 0x54000000u | IsLess);
    while (!isOver) {
        uint32_t n, next, r, o, kind, target = 0, before = m->count, fb = m->fb, sz = m->sz;
        int asides = m->asideCount, isLinked = 0, isPlain, when = m->flag;
        if (done + 2 > CODE_LONGEST || (t & 0xFFFFFF) > 0xFFFFF0) { links[linkCount++] = (CodeLink){ m->count, t }; out(m, 0); break; }
        n = R16(t); next = R16(t + 2); r = n >> 8 & 15; o = n & 255; kind = n >> 12;
        m->pc = t; m->done = done; m->isBehind = m->restoresPr = 0;
        if (!coreJumps(n)) {
            if (!makeInstruction(m, n, t)) { stops = 1; break; }
            done++; t += 2;
            continue;
        }
        isPlain = kind == 8 && (r == 9 || r == 11);
        if (isPlain) { // only this one
            target = t + 4 + (uint32_t)(int8_t)o * 2;
            m->pc = target; m->done = ++done;
            addAside(m, AsideTaken, 0, 0);
            if (when != IsFlagless) out(m, 0x54000000u | (uint32_t)(when ^ (r == 11)));
            else out(m, (r == 9 ? 0x35000000u : 0x34000000u) | CodeT);
            t += 2;
            continue;
        }
        if (coreJumps(next)) { stops = 1; break; }
        if (kind == 8) { target = t + 4 + (uint32_t)(int8_t)o * 2; outMove(m, CodeSite, CodeT); }
        else if (kind == 10 || kind == 11) {
            target = t + 4 + (uint32_t)((int32_t)(n << 20) >> 20) * 2;
            isLinked = kind == 11;
            if (coreGo(core, target) != 1) { stops = 1; break; }
        } else {
            uint32_t after = mode;
            isLinked = n != 11 && (o == 3 || o == 11);
            if (n == 11) outMove(m, CodePc, CodePr);
            else if (kind == 0) { outNumber(m, CodePc, t + 4); out(m, 0x0B000000u | RRR(CodePc, CodePc, r)); }
            else outMove(m, CodePc, r);
            after = (uint32_t)(m->fb != 0) | m->sz << 1;
            if (next == 0xFBFD) after ^= 1;
            if (next == 0xF3FD) after ^= 2;
            // Where it leads to has to be known in front of the instruction behind it: that is what coreStep wants to begin with.
            out(m, 0x52060400u | CodePc << 5 | 16);
            outRight(m, 17, 16, 12);
            out(m, 0x7140041Fu | 17 << 5);
            addAside(m, AsideStep, 0, 0); out(m, 0x54000000u | IsHigherSame);
            m->aside[m->asideCount++] = (CodeAside){ AsideStep, 1, 0, 0, m->count, 0, t, done };      // an odd one
            out(m, 0x36000000u | 1u << 24 | 16);
            out(m, 0x91400000u | (after * 8) << 10 | CodePages << 5 | CodeSite);
            out(m, 0xF8605800u | 17 << 16 | CodeSite << 5 | 17);
            out(m, 0x53002C00u | 1 << 16 | 16 << 5 | 16);         // ubfx: bits 1 to 11
            out(m, 0xF8605800u | 16 << 16 | 17 << 5 | CodeSite);
            addAside(m, AsideStep, 0, 0); out(m, 0xB4000000u | CodeSite);
        }
        if (isLinked) { out(m, 0xAA0003E0u | CodePr << 16 | CodeTemp); outNumber(m, CodePr, t + 4); m->restoresPr = 1; }
        m->isBehind = 1;
        if (!makeInstruction(m, next, t + 2)) { m->count = before; m->asideCount = asides; m->fb = fb; m->sz = sz; stops = 1; break; }
        m->flag = IsFlagless; m->restoresPr = 0;
        done += 2; t += 4;
        if (kind == 8) { m->pc = target; m->done = done; addAside(m, AsideTaken, 0, 0); out(m, (r == 13 ? 0x35000000u : 0x34000000u) | CodeSite); continue; }
        isOver = 1;
        if (kind == 10 || kind == 11) { links[linkCount++] = (CodeLink){ m->count, target }; out(m, 0); }
        else out(m, 0xD61F0000u | CodeSite << 5);
    }
    if (stops && done) outStop(m, t, CodeStep);
    // Away from the straight way.
    m->out[counting] |= done << 10;
    leadHere(m, late); outAdd(m, CodeBudget, CodeBudget, (int32_t)done);
    leadHere(m, stale); outStop(m, start, CodeDispatch);
    for (int index = 0; index < m->asideCount; index++) {
        CodeAside *aside = &m->aside[index];
        if ((m->out[aside->at] & 0x7E000000u) == 0x36000000u) m->out[aside->at] |= ((m->count - aside->at) & 0x3FFF) << 5; else leadHere(m, aside->at);
        if (aside->kind != AsideStep && aside->kind != AsideTaken) { // the address lies in no memory, or close to its end
            uint32_t end = m->count + 2 + (aside->isPair ? 2 : 0) + (aside->kind != AsideWrite) + 1;
            outRight(m, 17, 17, 24);
            out(m, 0x34000000u | ((end - m->count) & 0x7FFFF) << 5 | 17);
            if (aside->isPair) { out(m, 0x71007C1Fu | 17 << 5); out(m, 0x54000000u | ((end - m->count) & 0x7FFFF) << 5 | IsEqual); }
            if (aside->kind == AsideRead) outNumber(m, aside->to, 0);
            if (aside->kind == AsideReadFloat) out(m, 0x2F00E400u | aside->to);
            outGoBack(m, aside->back);
        }
        if (aside->restoresPr) out(m, 0xAA0003E0u | CodeTemp << 16 | CodePr);
        outAdd(m, CodeBudget, CodeBudget, (int32_t)(done - aside->done));
        if (aside->kind == AsideTaken) { links[linkCount++] = (CodeLink){ m->count, aside->pc }; out(m, 0); } else outStop(m, aside->pc, CodeStep);
    }
    for (int index = 0; index < linkCount; index++) { // where it leads to may be another block some time (codeLink); until then it stops
        m->out[links[index].at] = 0x14000000u | (m->count - links[index].at);
        outNumber(m, CodePc, links[index].pc);
        uint32_t back = (links[index].at - m->count) * 4;
        out(m, 0x10000000u | (back & 3) << 29 | (back >> 2 & 0x7FFFF) << 5 | CodeSite);
        outLeave(m);
    }
    if (m->count >= CODE_ROOM) return -1;
    Block *block = &code->blocks[number];
    *block = (Block){ start, done, (t - start) / 2 + (uint32_t)stops, code->used, code->sourceCount };
    memcpy(code->sources + block->source, ram + (start & 0xFFFFFF), block->words * 2);
    code->sourceCount += block->words;
    // One that begins a little further ahead may still reach into it.
    uint32_t first = start & 0xFFFFFF, last = first + block->words * 2 - 1;
    for (uint32_t part = (first < 7 ? 0 : first - 7) >> 6; part <= last >> 6; part++) code->map[part] = 1;
    if (done) { codeWrite(code, code->used, m->out, m->count); code->used += m->count; }
    CodePage **page = &code->pages[mode * 4096 + (start >> 12 & 4095)];
    if (*page == &code->none) { CodePage *made = calloc(1, sizeof *made); if (!made) return -1; *page = made; }
    (*page)->numbers[start >> 1 & 2047] = number + 1;
    (*page)->go[start >> 1 & 2047] = done && coreGo(core, start) == 1 ? code->code + block->at : NULL;
    code->epochs[number] = core->epoch;
    code->blockCount++;
    return (int)number;
}

// The block for where `core` is, compared with the memory. NULL: there is none.
static Block *findBlock(CoreCode *code, Core *core)
{
    uint32_t pc = (uint32_t)core->pc, mode = (uint32_t)(core->fb != 0) | (uint32_t)core->sz << 1;
    CodePage *page = code->pages[mode * 4096 + (pc >> 12 & 4095)];
    uint32_t number = page->numbers[pc >> 1 & 2047];
    if (number--) {
        Block *block = &code->blocks[number];
        if (code->epochs[number] == core->epoch) return block;
        if (memcmp(core->ram + (pc & 0xFFFFFF), code->sources + block->source, block->words * 2) == 0) { code->epochs[number] = core->epoch; return block; }
        code->epochs[number] = 0;           // what leads there stops there from now on
        page->numbers[pc >> 1 & 2047] = 0;
        page->go[pc >> 1 & 2047] = NULL;
    }
    int made = makeBlock(code, core, pc);
    if (made < 0) { codeFlush(code); made = makeBlock(code, core, pc); }
    return made < 0 ? NULL : &code->blocks[made];
}

// MARK: - In and out

#define TWO(word, a, b, n, place) out(m, (word) | ((uint32_t)(place) & 127) << 15 | (uint32_t)(b) << 10 | (uint32_t)(n) << 5 | (uint32_t)(a))
static void makeWays(CoreCode *code) // void enter(Core *, const uint32_t *code), and where blocks leave
{
    static CodeMaker maker;
    CodeMaker *m = &maker;
    m->count = 0;
    TWO(0xA9800000u, 29, 30, 31, -12);
    for (uint32_t two = 0; two < 5; two++) TWO(0xA9000000u, 19 + two * 2, 20 + two * 2, 31, 2 + two * 2);
    out(m, 0xAA0003E0u | 0 << 16 | CodeCore); out(m, 0xAA0003E0u | 1 << 16 | CodeTemp);
    outLoadPlace(m, 16, FIELD(r));
    for (uint32_t two = 0; two < 16; two += 2) TWO(0x29400000u, two, two + 1, 16, two);
    outLoadPlace(m, 16, FIELD(f)); outLoadWord(m, 17, FIELD(fb)); out(m, 0x8B000800u | RRR(16, 16, 17));
    outFloats(m, 0, 0);
    outLoadPlace(m, CodeRam, FIELD(ram)); outLoadWord(m, CodeBudget, FIELD(budget)); outLoadWord(m, CodeT, FIELD(t));
    outLoadPlace(m, CodePages, FIELD(pages)); outLoadPlace(m, CodeMap, FIELD(map)); outLoadPlace(m, CodePr, FIELD(pr)); outLoadPlace(m, CodeEpochs, FIELD(epochs));
    outNumber(m, CodeLimit, CODE_REACH);
    out(m, 0xD61F0000u | CodeTemp << 5);
    code->leave = m->count;
    outLoadPlace(m, 16, FIELD(r));
    for (uint32_t two = 0; two < 16; two += 2) TWO(0x29000000u, two, two + 1, 16, two);
    outLoadPlace(m, 16, FIELD(f)); outLoadWord(m, 17, FIELD(fb)); out(m, 0x8B000800u | RRR(16, 16, 17));
    outFloats(m, 0, 1);
    outStoreWord(m, CodeBudget, FIELD(budget)); outStoreWord(m, CodeT, FIELD(t));
    #define STORE_PLACE(d, field) out(m, 0xF9000000u | (uint32_t)(field / 8) << 10 | CodeCore << 5 | (d))
    STORE_PLACE(CodePr, FIELD(pr)); STORE_PLACE(CodePc, FIELD(pc)); STORE_PLACE(CodeSite, FIELD(site));
    for (uint32_t two = 0; two < 5; two++) TWO(0xA9400000u, 19 + two * 2, 20 + two * 2, 31, 2 + two * 2);
    TWO(0xA8C00000u, 29, 30, 31, 12);
    out(m, 0xD65F03C0u);
    codeWrite(code, 0, m->out, m->count);
    code->used = code->first = m->count;
}

static CoreCode *codeMake(uint8_t *ram)
{
    if (!codeAngles) {
        codeAngles = malloc(65536 * sizeof *codeAngles);
        if (!codeAngles) return NULL;
        for (int angle = 0; angle < 65536; angle++) { double turned = 2 * 3.141592653589793 * angle / 65536; codeAngles[angle][0] = (float)sin(turned); codeAngles[angle][1] = (float)cos(turned); }
    }
    CoreCode *code = calloc(1, sizeof *code);
    if (!code) return NULL;
    for (int page = 0; page < 4 * 4096; page++) code->pages[page] = &code->none;
    code->ram = ram;
    code->map = calloc(1, 1u << 18);
    code->epochs = calloc(CODE_BLOCKS, 4);
    code->sources = malloc(CODE_SOURCES * 2);
    code->blocks = malloc(CODE_BLOCKS * sizeof *code->blocks);
#ifdef __APPLE__
    code->code = mmap(NULL, CODE_WORDS * 4, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (code->code == MAP_FAILED) code->code = NULL;
#else
    code->code = malloc(CODE_WORDS * 4);
#endif
    if (!code->map || !code->epochs || !code->sources || !code->blocks || !code->code) { codeFree(code); return NULL; }
    makeWays(code);
    return code;
}

// Where jumps lead to JavaScript, as one number. Blocks are made for that, and hardly ever does it change.
static uint64_t codeHooks(const Core *core)
{
    uint64_t sum = 0xCBF29CE484222325u ^ ((uint64_t)core->menuFrom << 32 | core->menuUntil) ^ (uint64_t)core->hasMenuGo << 63;
    struct list_head *one;
    list_for_each(one, &core->hooks->records) {
        const JSMapRecord *record = list_entry(one, JSMapRecord, link);
        if (record->empty) continue;
        sum = (sum ^ (uint64_t)JS_VALUE_GET_TAG(record->key)) * 0x100000001B3u;
        sum = (sum ^ (JS_VALUE_GET_TAG(record->key) == JS_TAG_FLOAT64 ? (union { double d; uint64_t u; }){ JS_VALUE_GET_FLOAT64(record->key) }.u : (uint64_t)(uint32_t)JS_VALUE_GET_INT(record->key))) * 0x100000001B3u;
    }
    return sum;
}

// The code for this one's memory: the game and its menu each have one. NULL: it goes without.
static CoreCode *codeFor(CoreCode **codes, Core *core)
{
    static uint32_t uses;
    int which = codes[0] && codes[0]->ram == core->ram ? 0 : codes[1] && codes[1]->ram == core->ram ? 1 : -1;
    if (core->isOther) return NULL;
    if (which < 0) {
        which = !codes[0] ? 0 : !codes[1] ? 1 : codes[1]->lastUse < codes[0]->lastUse;
        codeFree(codes[which]);
        codes[which] = codeMake(core->ram);
        if (!codes[which]) return NULL;
        codes[which]->hooks = codeHooks(core);
    }
    CoreCode *code = codes[which];
    uint64_t hooks = codeHooks(core);
    if (hooks != code->hooks) { codeFlush(code); code->hooks = hooks; }
    code->lastUse = ++uses;
    if (code->flushes > 1000) return NULL;          // it does nothing else
    if (!++code->epoch) { memset(code->epochs, 0, CODE_BLOCKS * 4); code->epoch = 1; }
    core->epoch = code->epoch; core->map = code->map; core->epochs = code->epochs; core->pages = code->pages; core->angles = codeAngles;
    return code;
}

// Does blocks, one after the other, for `most` instructions. How many it did; *isStep: coreStep has to do the next.
static int64_t codeRun(CoreCode *code, Core *core, int64_t most, int *isStep)
{
    int64_t done = 0;
    *isStep = 1;
    core->site = CodeDispatch;
    for (;;) {
        uint32_t flushes = code->flushes;
        if (core->pc < 0 || !IN_RAM((uint32_t)core->pc) || core->pc >> 24 != 0x0C || core->pc & 1) return done;
        Block *block = findBlock(code, core);
        if (!block || !block->count || block->count > most - done) return done;
        if (core->site > CodeStep && flushes == code->flushes) { // it comes from there for the first time
            uint32_t at = (uint32_t)((const uint32_t *)core->site - code->code), word = 0x14000000u | ((block->at - at) & 0x3FFFFFF);
            codeWrite(code, at, &word, 1);
        }
        core->budget = (int32_t)(most - done);
        ((void (*)(Core *, const uint32_t *))(void *)code->code)(core, code->code + block->at);
        done = most - core->budget;
        if (core->site == CodeStep) return done;
        if (core->pc >> 24 != 0x0C) { *isStep = 0; return done; }
    }
}
