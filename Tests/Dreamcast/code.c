// The SH-4 as machine code (Sh4Code.c) against the one that does one instruction after the other: random programs with loops, calls,
// queues, the board, interrupts, exceptions, doubles, and such that change themselves. code [HOW MANY [SEED]]; code -s says how fast both are.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Sh4.h"
#ifdef __APPLE__
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
#else
#include "X51.h"
static double now(void) { struct X51Clock t; x51ReadUptime(&t); return t.uptimeSeconds + t.uptimeMicroseconds / 1e6; }
#endif

#define USED (1 << 18)
#define CODE 0x10000
#define DATA 0x20000
typedef struct { Sh4 cpu; uint32_t sum, isBeyond; } Computer;    // sum: of all the board was told, and when; isBeyond: it used what the SH-4 keeps for itself, which code takes for memory
static Computer one, other;
static uint8_t *ram, *otherRam;
static int bad;
static uint32_t seed = 1;
static uint32_t any(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed >> 3; }
static void look(Computer *computer, uint32_t a) { if (a >> 26 == 0xEC000000u >> 26) computer->isBeyond = 1; }
static void note(Computer *computer, uint32_t value) { computer->sum = (computer->sum ^ value ^ (uint32_t)computer->cpu.steps) * 16777619; }
static uint32_t asked;
static uint32_t readBoard(void *board, uint32_t a, int size) { asked++; Computer *computer = board; look(computer, a); note(computer, a + (uint32_t)size); return computer->sum >> 7 & (size == 4 ? ~0u : (1u << size * 8) - 1); }
static void writeBoard(void *board, uint32_t a, uint32_t value, int size) {
    Computer *computer = board;
    look(computer, a);
    note(computer, a ^ value);
    if (a >> 24 == 0xA0) sh4Ask(&computer->cpu, a & 4 ? 0 : value & 15, 0x320);     // interrupts, and none
}
static void burst(void *board, uint32_t a, const uint32_t words[8]) { note(board, a); for (int index = 0; index < 8; index++) note(board, words[index]); }
static const Sh4Bus bus = { readBoard, writeBoard, burst };

static uint16_t *at;
static void put(uint32_t n) { *at++ = (uint16_t)n; }
// r0-r7 are for numbers, r8-r11 lead to the memory, r12 to where they began, r13 to the queues, r14 to the board, r15 is the stack.
static uint32_t number(void) { return any() & 7; }
static uint32_t place(void) { return 8 + (any() & 3); }
static void piece(int isBehind) { // isBehind: one that only is a single instruction
    static const uint8_t two[] = { 0x23, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x32, 0x33, 0x34, 0x34, 0x35, 0x36, 0x37, 0x38, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x4C, 0x4D, 0x63, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x07 };
    static const uint8_t single[] = { 0x00, 0x20, 0x01, 0x21, 0x04, 0x05, 0x24, 0x25, 0x08, 0x09, 0x18, 0x19, 0x28, 0x29, 0x10, 0x11, 0x15, 0x0A, 0x1A, 0x5A, 0x3E, 0x4E, 0x8E, 0x9E, 0xFE, 0xFA };
    static const uint8_t taken[] = { 0x0A, 0x1A, 0x2A, 0x5A, 0x6A, 0x3A, 0xFA, 0x02, 0x12, 0x22, 0x32, 0x42, 0x82, 0x92, 0xF2, 0x29 };
    uint32_t a = number(), b = number(), p = place(), kind = any() % (isBehind ? 15 : 27) - 2;
    uint32_t n = two[any() % sizeof two];
    switch ((int)kind) {
    case -1: put((any() & 1 ? 0x50E0 | a << 8 : 0x1E00 | a << 4) | (any() & 15)); break;                // the board, or a queue
    case -2: put(0x1D00 | a << 4 | (any() & 15)); break;
    case 24: put(0x6006 | p << 8 | p << 4); put(0x60C3 | p << 8); break;       // over its own address
    case 0: case 1: case 2: put((n & 0xF0) << 8 | a << 8 | b << 4 | (n & 15)); break;
    case 3: put(0x4000 | a << 8 | single[any() % sizeof single]); break;
    case 4: put(a << 8 | taken[any() % sizeof taken]); break;
    case 5: { static const uint16_t some[] = { 0x0008, 0x0018, 0x0019, 0x0028, 0x0048, 0x0058, 0x0009, 0x0093, 0x00A3, 0x00B3 }; put(some[any() % 10]); break; }
    case 6: put(0x7000 | a << 8 | (any() & 255)); break;
    case 7: put((any() & 1 ? 0xE000 : 0xD000) | a << 8 | (any() & 15)); break;      // a word further on, whatever it is
    case 8: { static const uint8_t some[] = { 0xC4, 0xC5, 0xC6, 0xC0, 0xC1, 0xC2, 0xC7, 0xC8, 0xC9, 0xCA, 0xCB, 0x88 }; put((uint32_t)some[any() % 12] << 8 | (any() & 31)); break; }
    case 9: put((any() & 1 ? 0x5000 | a << 8 | p << 4 : 0x1000 | p << 8 | a << 4) | (any() & 15)); break;
    case 10: { // plain floats
        static const uint8_t some[] = { 0, 1, 2, 3, 4, 5, 12, 14, 0, 1, 2, 14 };
        put(0xF000 | (any() & 0xFF0) | some[any() % 12]); break; }
    case 11: put(0xF00D | (any() & 0xFF0)); break;                  // also those there are not, and doubles
    case 12: { static const uint8_t some[] = { 8, 10, 9, 11 }; uint32_t k = some[any() & 3], f = any() & 15; put(0xF000 | (k == 8 || k == 9 ? f << 8 | p << 4 : p << 8 | f << 4) | k); break; }
    case 13: put(0x6000 | a << 8 | p << 4 | (any() % 3)); break;
    case 14: put(0x2000 | p << 8 | a << 4 | (any() % 3)); break;
    case 15: put(0x6006 | a << 8 | p << 4); if (any() & 1) put(0x2006 | p << 8 | b << 4); break;
    case 16: put((any() & 1 ? 0x6004 : 0x6005) | a << 8 | p << 4); put(0x60C3 | p << 8); break;       // odd again: back to the beginning
    case 17: put(0xE000 | (any() & 0x78)); put((any() & 1 ? 0x000C | a << 8 | p << 4 : 0x0004 | p << 8 | a << 4) | (any() % 3)); break;
    case 18: put(0x2F06 | a << 4); put(any() & 1 ? 0x4F22 : 0x4F12); put(any() & 1 ? 0x4F26 : 0x4F16); put(0x60F6 | b << 8); break;       // the stack
    case 19: put(0x1D00 | a << 4 | (any() & 15)); if (any() & 1) put(0x0D83); if (any() & 1) put(0xFD0A | (any() & 0xF0)); break;       // the queues
    case 20: put(any() & 1 ? 0x5E00 | (any() & 15) | (a << 8 & 0) | 0x00E0 : 0x1E00 | a << 4 | (any() & 15)); at[-1] = (uint16_t)(at[-1] >> 12 == 5 ? 0x50E0 | a << 8 | (any() & 15) : at[-1]); break;    // the board
    case 21: { static const uint16_t some[] = { 0xF3FD, 0xFBFD, 0xF3FD, 0xFBFD, 0x0020, 0xF1FD, 0xF5FD, 0xF0FD, 0xF4ED }; put(some[any() % 9]); break; }
    case 22: { uint32_t k = any() % 6; // MAC, TAS, bytes by GBR, FPSCR and SR, a trap
        if (k == 0) put(0x000F | p << 8 | place() << 4); else if (k == 1) { put(0x400F | p << 8 | p << 4); }
        else if (k == 2) put(0x401B | p << 8); else if (k == 3) { put(0xE000 | (any() & 0x7F)); put(0xCC00 | (any() & 3) << 8 | (any() & 255)); }
        else if (k == 4) { put(0x406A | a << 8); } else put(0xC300 | (any() & 15)); break; }
    case 23: // it writes an instruction further on
        put(0x9000 | a << 8 | 2); put(0xA001); put(0x7001); put(0x7000 | b << 8 | (any() & 255)); put(0xC700 | (any() & 7)); put(0x2001 | a << 4); break;
    }
}
static void program(void) {
    uint16_t *start = (uint16_t *)(void *)(ram + CODE);
    at = start;
    uint32_t length = 100 + any() % 400;
    while (at < start + length) {
        uint32_t what = any() % 14;
        if (what < 9) piece(0);
        else if (what == 9) { put((any() & 1 ? 0x8900 : 0x8B00) | (any() & 7)); }
        else if (what == 10) { put((any() & 1 ? 0x8D00 : 0x8F00) | (any() & 7)); piece(1); }
        else if (what == 11) { put((any() & 1 ? 0xA000 : 0xB000) | (any() & 15)); piece(1); }
        else if (what == 12) { put(0xC700 | (any() & 7)); put((any() & 1 ? 0x400B : 0x402B)); piece(1); }     // by an address
        else { // a loop
            uint16_t *head;
            put(0xE700 | (1 + any() % 9)); head = at;
            piece(0); at[0] = 0; piece(any() & 1);
            put(0x4710); put(0x8B00 | ((uint32_t)(head - at) - 2 & 255));
        }
    }
    put(0xAFFE); put(9);
    // Exceptions go on behind what they came from, interrupts are taken back.
    static const uint16_t handler[] = { 0x2F06, 0x0042, 0x7002, 0x404E, 0x60F6, 0x002B, 0x0009 }, interrupt[] = { 0x1E01, 0x002B, 0x0009 };
    memcpy(ram + 0x100, handler, sizeof handler); memcpy(ram + 0x600, interrupt, sizeof interrupt);
}

static int differ(const char *when, uint32_t turn) {
    const Sh4 *a = &one.cpu, *b = &other.cpu;
    size_t head = offsetof(Sh4, stoppedAt) + 4;
    Sh4 mine = *a, its = *b;
    mine.stopped = its.stopped = NULL;
    if (memcmp(&mine, &its, head) == 0 && one.sum == other.sum && memcmp(ram, otherRam, USED) == 0) return 0;
    if (bad++ < 8) {
        printf("DIFF seed %u, %s: steps %u, pc %x and %x, sr %x and %x, t %u and %u, fpscr %x and %x, pr %x and %x, board %x and %x\n", (unsigned)turn, when, (unsigned)a->steps, a->pc, b->pc, a->sr, b->sr, a->t, b->t, a->fpscr, b->fpscr, a->pr, b->pr, one.sum, other.sum);
        for (int index = 0; index < 16; index++) if (a->r[index] != b->r[index]) printf("  r%d %x and %x\n", index, a->r[index], b->r[index]);
        for (int index = 0; index < 32; index++) if (a->f.bits[index] != b->f.bits[index]) printf("  f%d %x and %x\n", index, a->f.bits[index], b->f.bits[index]);
        for (int index = 0; index < USED; index++) if (ram[index] != otherRam[index]) { printf("  memory at %x\n", index); break; }
    }
    return 1;
}

static void compared(uint32_t count, uint32_t first, Sh4Code *code) {
    uint64_t steps = 0;
    uint32_t stops = 0;
    for (uint32_t turn = first; turn < first + count; turn++) {
        seed = turn * 2654435761u | 1; for (int index = 0; index < 4; index++) any();
        memset(ram, 0, USED);
        for (uint32_t index = DATA - 0x800; index < DATA + 0x1000; index += 4) { uint32_t value = any() * 11; float f = (float)((int)value >> (any() & 31)); memcpy(ram + index, any() & 1 ? (void *)&value : (void *)&f, 4); }
        program();
        memcpy(otherRam, ram, USED);
        for (int which = 0; which < 2; which++) {
            Computer *computer = which ? &other : &one;
            Sh4 *cpu = &computer->cpu;
            uint32_t kept = seed;
            computer->sum = computer->isBeyond = 0;
            sh4Reset(cpu, which ? otherRam : ram, computer, &bus);
            sh4SetStatus(cpu, Sh4Supervisor | (any() & 1) << 4);
            sh4SetFloatStatus(cpu, (any() & 1 ? Sh4Flushes : 0) | (any() & 1) | (any() % 4 ? 0 : Sh4Double) | (any() % 3 ? 0 : Sh4Pairs));
            for (int index = 0; index < 32; index++) cpu->f.values[index] = (float)((int)any() - (1 << 28)) / (float)(1 << (any() & 31) % 30);
            for (int index = 0; index < 8; index++) { cpu->r[index] = any() & 1 ? any() * 9 : any() & 63; cpu->otherR[index] = any(); }
            cpu->r[8] = cpu->r[9] = cpu->r[10] = cpu->r[11] = cpu->r[12] = 0x8C000000 | DATA; cpu->r[9] += 0x100; cpu->r[10] = 0x0D000000 | DATA; cpu->r[11] = 0xAC000200 | DATA;
            cpu->r[13] = 0xE2000000; cpu->r[14] = 0xA05F6900; cpu->r[15] = 0x8C01F700; cpu->gbr = cpu->r[12]; cpu->vbr = 0x8C000000; cpu->pc = 0x8C000000 | CODE; cpu->pr = cpu->pc + 40;
            cpu->queueAreas[0] = any() & 1 ? 0x10 : 0x0C; cpu->queueAreas[1] = 0x10;
            if (!which) seed = kept;
        }
        sh4UseCode(&one.cpu, code);
        for (int part = 0; part < 12; part++) {
            sh4Run(&one.cpu, 1 + any() % 700);
            if (other.cpu.steps < one.cpu.steps) sh4Run(&other.cpu, one.cpu.steps - other.cpu.steps);
            if (other.cpu.stopped || one.cpu.stopped || other.isBeyond) { stops++; break; }     // an odd place, which only the slow one sees
            if (differ("after a part", turn)) break;
            if (part == 5) { // the program is changed from outside
                uint32_t to = CODE + (any() % 200) * 2; uint16_t n = (uint16_t)(0x7000 | number() << 8 | (any() & 255));
                sh4Write(&one.cpu, 0x8C000000 + to, n, 2); sh4Write(&other.cpu, 0x8C000000 + to, n, 2);
            }
        }
        steps += one.cpu.steps;
    }
    printf("%u random programs, %u million steps, %u of them stopped\n", (unsigned)count, (unsigned)(steps / 1000000), (unsigned)stops);
}

// Loops that only wait are done once in each run, and those that do anything else as ever. What they leave is the same.
static void waits(Sh4Code *code) {
    static const struct { const char *name; uint16_t code[8]; int isWaiting; } loops[] = {
        { "a register is read", { 0x6012, 0xC808, 0x89FC }, 1 }, { "by a branch with one behind it", { 0x6012, 0xC808, 0x8DFC, 0x0009 }, 1 }, { "for ever", { 0xAFFE, 0x0009 }, 1 },
        { "it counts", { 0x6012, 0x7201, 0xC808, 0x89FB }, 0 }, { "it counts down", { 0x4210, 0x8BFD }, 0 }, { "it counts behind the branch", { 0x6012, 0xC808, 0x8DFC, 0x7201 }, 0 },
        { "it writes", { 0x6012, 0x2122, 0xC808, 0x89FB }, 0 }, { "it goes through memory", { 0x6014, 0xC808, 0x89FC }, 0 }, { "through a copy", { 0x6323, 0x7301, 0x6012, 0xC808, 0x89FA }, 1 }, { "by its copy", { 0x7301, 0x6233, 0x6012, 0xC808, 0x89FA }, 0 },
        { "floats", { 0xF010, 0x6012, 0xC808, 0x89FB }, 0 } };
    for (size_t index = 0; index < sizeof loops / sizeof loops[0]; index++) for (int skips = 0; skips < 2; skips++) {
        memset(ram, 0, USED); memcpy(ram + CODE, loops[index].code, 16);
        sh4Reset(&one.cpu, ram, &one, &bus); sh4UseCode(&one.cpu, code); one.cpu.skipsWaiting = skips;
        sh4SetStatus(&one.cpu, Sh4Supervisor); one.cpu.pc = 0x8C000000 | CODE; one.cpu.r[1] = 0x8C020000; one.cpu.r[2] = 0x40000000;
        for (int turn = 0; turn < 10; turn++) sh4Run(&one.cpu, 5000);
        // Done once in a run, code goes through sh4Next or a block a few times; a counter that ran all the time says otherwise.
        int isLate = one.cpu.steps > 50000 + 64 * 10;
        if (one.cpu.stopped || isLate || one.cpu.steps < 50000) { bad++; printf("DIFF of a loop, %s: %u steps%s\n", loops[index].name, (unsigned)one.cpu.steps, one.cpu.stopped ? ", stopped" : ""); }
        if (!loops[index].isWaiting && one.cpu.r[2] == 0x40000000 && loops[index].code[1] == 0x7201) { bad++; printf("DIFF of a loop, %s: it did not\n", loops[index].name); }
        if (loops[index].code[1] == 0x7201 && one.cpu.r[2] - 0x40000000 < 12000) { bad++; printf("DIFF of a loop, %s: only %u times\n", loops[index].name, one.cpu.r[2] - 0x40000000); }
        if (loops[index].code[0] == 0x4210 && 0x40000000 - one.cpu.r[2] < 24000) { bad++; printf("DIFF of a loop, %s: only %u times\n", loops[index].name, 0x40000000 - one.cpu.r[2]); }
        if (loops[index].code[3] == 0x7201 && one.cpu.r[2] - 0x40000000 < 12000) { bad++; printf("DIFF of a loop, %s: only %u times\n", loops[index].name, one.cpu.r[2] - 0x40000000); }
        if (loops[index].code[0] == 0x7301 && one.cpu.r[3] < 9000) { bad++; printf("DIFF of a loop, %s: only %u times\n", loops[index].name, one.cpu.r[3]); }
        if (loops[index].code[0] == 0x6014 && one.cpu.r[1] - 0x8C020000 < 12000) { bad++; printf("DIFF of a loop, %s: only %u times\n", loops[index].name, one.cpu.r[1] - 0x8C020000); }
    }
    // How often the board is asked: every time, or once in a run.
    for (int skips = 0; skips < 2; skips++) {
        static const uint16_t asks[] = { 0x6012, 0x2008, 0x8BFC, 0xAFFB, 0x0009 };
        memset(ram, 0, USED); memcpy(ram + CODE, asks, sizeof asks);
        one.sum = 1; one.isBeyond = 0; asked = 0;
        sh4Reset(&one.cpu, ram, &one, &bus); sh4UseCode(&one.cpu, code); one.cpu.skipsWaiting = skips;
        sh4SetStatus(&one.cpu, Sh4Supervisor); one.cpu.pc = 0x8C000000 | CODE; one.cpu.r[1] = 0xA05F6900;
        for (int turn = 0; turn < 10; turn++) sh4Run(&one.cpu, 5000);
        if (skips ? asked > 40 || asked < 10 : asked < 15000) { bad++; printf("DIFF the board was asked %u times%s\n", asked, skips ? ", though it only waits" : ""); }
    }
}

static void fast(Sh4Code *code) { // a loop of memory, whole numbers, floats, and a call
    static const uint16_t loop[] = { 0x6216, 0x7301, 0xF128, 0xF212, 0xF120, 0x323C, 0x2422, 0xB005, 0x4210, 0x8BF5, 0xAFF4, 0x6153, 0x0009, 0x0009, 0x633C, 0x000B, 0x7501 - 0x7501 + 0x0009 };
    for (int hasCode = 0; hasCode < 2; hasCode++) {
        if (hasCode && !code) return;
        memset(ram, 0, USED); memcpy(ram + CODE, loop, sizeof loop);
        sh4Reset(&one.cpu, ram, &one, &bus); if (hasCode) sh4UseCode(&one.cpu, code);
        sh4SetStatus(&one.cpu, Sh4Supervisor); one.cpu.pc = 0x8C000000 | CODE;
        one.cpu.r[5] = one.cpu.r[2] = 0x8C020000; one.cpu.r[4] = 0x8C030000;
        double start = now();
        for (int turn = 0; turn < (hasCode ? 200000 : 40000); turn++) { one.cpu.r[1] = 0x8C020000; sh4Run(&one.cpu, 500); }      // as the board runs it
        double took = now() - start;
        printf("%s: %d million steps a second%s\n", hasCode ? "machine code" : "one after the other", (int)((double)one.cpu.steps / took / 1e6), one.cpu.stopped ? ", but it stopped" : "");
    }
}

int main(int count, char **arguments) {
    ram = calloc(1, (1 << 24) + 8); otherRam = calloc(1, (1 << 24) + 8);
    Sh4Code *code = sh4MakeCode();
    if (!code) printf("DIFF there is no machine code here\n");
    if (count > 1 && strcmp(arguments[1], "-s") == 0) fast(code);
    else { compared(count > 1 ? (uint32_t)atoi(arguments[1]) : 2000, count > 2 ? (uint32_t)atoi(arguments[2]) : 1, code); waits(code); printf("code done, %d not right\n", bad); }
    sh4FreeCode(code);
    return bad != 0;
}
