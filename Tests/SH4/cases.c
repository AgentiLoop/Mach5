// X51/SH4 against what Renesas's manual says, for what programs.py cannot compare. What is not as it should be is said with DIFF.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "SH4.h"

#define BASE 0x8C000000u
#define START (BASE + 0x1000)
#define DATA (BASE + 0x8000)
#define END 0xAFFE, 0x0009          // bra to itself
static SH4 cpu;
static uint8_t *memory;
static uint32_t heard[64][2];       // what the bus was told
static int heardCount;

static void isSo(const char *name, uint32_t got, uint32_t wanted) { if (got != wanted) printf("DIFF %s is %08x, not %08x\n", name, (unsigned)got, (unsigned)wanted); }
static void put(uint32_t address, uint32_t value) { for (int index = 0; index < 4; index++) memory[(address & 0xFFFFF) + index] = (uint8_t)(value >> index * 8); }
static uint32_t get(uint32_t address) { uint32_t value = 0; for (int index = 0; index < 4; index++) value |= (uint32_t)memory[(address & 0xFFFFF) + index] << index * 8; return value; }
static uint32_t hear(void *context, uint32_t address, int bytes) { return address + (uint32_t)bytes; }
static void say(void *context, uint32_t address, uint32_t value, int bytes) { if (heardCount < 64) { heard[heardCount][0] = address; heard[heardCount++][1] = value; } }

// A program at `address`, privileged, with nothing blocked, and exceptions at BASE.
static void at(uint32_t address, const uint16_t *ops, int count) { for (int index = 0; index < count; index++) { memory[(address & 0xFFFFF) + index * 2] = (uint8_t)ops[index]; memory[(address & 0xFFFFF) + index * 2 + 1] = (uint8_t)(ops[index] >> 8); } }
static void begin(const uint16_t *ops, int count) {
    memset(memory, 0, 1 << 20);
    heardCount = 0;
    sh4Reset(&cpu);
    sh4SetStatus(&cpu, SH4Privileged);
    sh4Interrupt(&cpu, 0, 0);
    cpu.vbr = BASE;
    cpu.pc = START;
    at(START, ops, count);
    static const uint16_t end[] = { END };
    at(BASE + 0x100, end, 2);
    at(BASE + 0x600, end, 2);
}
#define PROGRAM(...) do { static const uint16_t ops[] = { __VA_ARGS__, END }; begin(ops, sizeof ops / 2); } while (0)
static void isFault(const char *name, uint32_t code, uint32_t spc) {
    char what[100];
    snprintf(what, sizeof what, "%s: EXPEVT", name); isSo(what, cpu.expevt, code);
    snprintf(what, sizeof what, "%s: PC", name); isSo(what, cpu.pc, BASE + 0x100);
    snprintf(what, sizeof what, "%s: SPC", name); isSo(what, cpu.spc, spc);
    snprintf(what, sizeof what, "%s: SR", name); isSo(what, cpu.sr & (SH4Privileged | SH4Bank | SH4Blocked), SH4Privileged | SH4Bank | SH4Blocked);
}

static void integers(void) {
    PROGRAM(0x4104, 0x0229, 0x4305, 0x0429);                // rotl r1; movt r2; rotr r3; movt r4
    cpu.r[1] = 0x80000001; cpu.r[3] = 0x80000001;
    sh4Run(&cpu, 4);
    isSo("ROTL", cpu.r[1], 3); isSo("its T", cpu.r[2], 1); isSo("ROTR", cpu.r[3], 0xC0000000); isSo("its T", cpu.r[4], 1);

    PROGRAM(0x0002, 0x2017);                                // stc sr, r0; div0s r1, r0
    sh4SetStatus(&cpu, SH4Privileged | SH4M | SH4Q | SH4S | SH4T | 0x50);
    sh4Run(&cpu, 1);
    isSo("STC SR", cpu.r[0], 0x40000353);

    PROGRAM(0x3104);                                        // div1 r0, r1: by 0 nothing is borrowed
    cpu.r[1] = 0xEE28E60E; cpu.t = 1;
    sh4Run(&cpu, 1);
    isSo("DIV1", cpu.r[1], 0xDC51CC1D); isSo("its T and Q", sh4Status(&cpu) & (SH4T | SH4Q), SH4Q);

    // The manual's example: 0x71C638E4 / 0x71C7 by sixteen steps, of numbers without signs.
    static uint16_t division[40];
    int length = 0;
    division[length++] = 0x4028; division[length++] = 0x0019;       // shll16 r0; div0u
    for (int index = 0; index < 16; index++) division[length++] = 0x3104;       // div1 r0, r1
    division[length++] = 0x4124; division[length++] = 0x611D;       // rotcl r1; extu.w r1, r1
    division[length++] = 0xAFFE; division[length++] = 0x0009;
    begin(division, length);
    cpu.r[0] = 0x71C7; cpu.r[1] = 0x12345678;
    sh4Run(&cpu, 20);
    isSo("a quotient", cpu.r[1], 0x12345678 / 0x71C7);

    PROGRAM(0x0058, 0x021F);                                // sets; mac.l @r1+, @r2+
    cpu.r[1] = DATA; cpu.r[2] = DATA + 4; put(DATA, 0x7FFFFFFF); put(DATA + 4, 0x7FFFFFFF); cpu.mach = 0xABCD7FFF; cpu.macl = 0xFFFFFFF0;
    sh4Run(&cpu, 2);
    isSo("MAC.L at most", cpu.mach, 0xABCD7FFF); isSo("its lower half", cpu.macl, 0xFFFFFFFF); isSo("its place", cpu.r[1], DATA + 4);
    PROGRAM(0x0058, 0x021F);
    cpu.r[1] = DATA; cpu.r[2] = DATA + 4; put(DATA, 0x80000000); put(DATA + 4, 0x7FFFFFFF); cpu.mach = 0x00008000; cpu.macl = 5;
    sh4Run(&cpu, 2);
    isSo("MAC.L at least", cpu.mach, 0x8000); isSo("its lower half", cpu.macl, 0);
    PROGRAM(0x0058, 0x021F);
    cpu.r[1] = DATA; cpu.r[2] = DATA + 4; put(DATA, 3); put(DATA + 4, (uint32_t)-5); cpu.mach = 0x0000FFFF; cpu.macl = 0xFFFFFFFE;
    sh4Run(&cpu, 2);
    isSo("MAC.L with S", cpu.macl, (uint32_t)-17); isSo("its upper half", cpu.mach, 0xFFFF);
    PROGRAM(0x011F);                                        // mac.l @r1+, @r1+: two that follow each other
    cpu.r[1] = DATA; put(DATA, 1000); put(DATA + 4, 77);
    sh4Run(&cpu, 1);
    isSo("MAC.L with one register", cpu.macl, 77000); isSo("which goes on by two", cpu.r[1], DATA + 8);
    PROGRAM(0x0058, 0x421F);                                // sets; mac.w @r1+, @r2+
    cpu.r[1] = DATA; cpu.r[2] = DATA + 2; put(DATA, 0x7FFF7FFF); cpu.mach = 0x12340000; cpu.macl = 0x7FFFFFF0;
    sh4Run(&cpu, 2);
    isSo("MAC.W at most", cpu.macl, 0x7FFFFFFF); isSo("which MACH tells", cpu.mach, 0x12340001);
    PROGRAM(0x011A, 0x2106, 0x6216);                        // sts macl, r1; mov.l r0, @-r1; mov.l @r1+, r2
    cpu.macl = DATA + 4; cpu.r[0] = 0x01020304;
    sh4Run(&cpu, 3);
    isSo("bytes in memory", memory[0x8000], 4); isSo("back again", cpu.r[2], 0x01020304); isSo("the place", cpu.r[1], DATA + 4);
}

static void exceptions(void) {
    PROGRAM(0x0009, 0xC310);                                // nop; trapa #16
    cpu.r[15] = 0x1234; cpu.r[1] = 7;
    sh4Run(&cpu, 2);
    isFault("TRAPA", 0x160, START + 4); isSo("TRA", cpu.tra, 0x40); isSo("SGR", cpu.sgr, 0x1234); isSo("the other bank", cpu.otherR[1], 7);
    PROGRAM(0xFFFD); sh4Run(&cpu, 1); isFault("an undefined one", 0x180, START);
    PROGRAM(0xA000, 0xFFFD); sh4Run(&cpu, 1); isFault("one in a slot", 0x1A0, START);
    PROGRAM(0xA000, 0x400E); sh4Run(&cpu, 1); isFault("LDC SR in a slot", 0x1A0, START);
    PROGRAM(0xA000, 0xC300); sh4Run(&cpu, 1); isFault("TRAPA in a slot", 0x1A0, START); isSo("which tells no number", cpu.tra, 0);
    PROGRAM(0xA000, 0xD001); sh4Run(&cpu, 1); isFault("a constant in a slot", 0x1A0, START);
    PROGRAM(0x8F01, 0x8900); cpu.t = 1; sh4Run(&cpu, 1); isFault("a branch in the slot of one that does not jump", 0x1A0, START);
    PROGRAM(0xB010, 0x6112); cpu.r[1] = DATA + 2; cpu.pr = 0x55; sh4Run(&cpu, 1); isFault("a wrong address in a slot", 0x0E0, START); isSo("PR as it was", cpu.pr, 0x55); isSo("TEA", cpu.tea, DATA + 2); isSo("PTEH", cpu.pteh, DATA);
    PROGRAM(0x2116); cpu.r[1] = DATA + 1; sh4Run(&cpu, 1); isFault("a wrong address to write", 0x100, START); isSo("the register as it was", cpu.r[1], 0) ; isSo("in its bank", cpu.otherR[1], DATA + 1);
    PROGRAM(0x01C3); cpu.r[1] = DATA + 1; sh4Run(&cpu, 1); isFault("MOVCA.L", 0x100, START);
    PROGRAM(0x0009); cpu.pc++; sh4Run(&cpu, 1); isFault("an odd PC", 0x0E0, START + 1);
    PROGRAM(0x0009); sh4SetStatus(&cpu, 0); sh4Run(&cpu, 1); isFault("a user where it may not be", 0x0E0, START); isSo("SSR", cpu.ssr, 0);
    PROGRAM(0x0002); sh4SetStatus(&cpu, 0); cpu.pc &= 0x1FFFFFFF; sh4Run(&cpu, 1); isFault("STC SR of a user", 0x180, START & 0x1FFFFFFF);
    PROGRAM(0x0012); sh4SetStatus(&cpu, 0); cpu.pc &= 0x1FFFFFFF; cpu.gbr = 9; sh4Run(&cpu, 1); isSo("STC GBR of a user", cpu.r[0], 9);
    PROGRAM(0xF000); sh4SetStatus(&cpu, SH4Privileged | SH4NoFloats); sh4Run(&cpu, 1); isFault("floats that are off", 0x800, START);
    PROGRAM(0xA000, 0x005A); sh4SetStatus(&cpu, SH4Privileged | SH4NoFloats); sh4Run(&cpu, 1); isFault("STS FPUL in a slot, too", 0x820, START);

    PROGRAM(0xC300); sh4SetStatus(&cpu, SH4Privileged | SH4Blocked); cpu.vbr = 0x1000; // nobody can hear of it
    sh4Run(&cpu, 1);
    isSo("a reset: PC", cpu.pc, 0xA0000000); isSo("its EXPEVT", cpu.expevt, 0x20); isSo("its SR", sh4Status(&cpu), 0x700000F0); isSo("its VBR", cpu.vbr, 0); isSo("its FPSCR", cpu.fpscr, 0x00040001);

    // RTE: what is in its slot has the new status, and goes on in the other bank.
    PROGRAM(0x002B, 0x0102);                                // rte; stc sr, r1
    sh4SetStatus(&cpu, SH4Privileged | SH4Bank | SH4Blocked); cpu.r[1] = 5; cpu.spc = START + 0x100; cpu.ssr = SH4Privileged | SH4T | 0x30;
    sh4Run(&cpu, 1);
    isSo("RTE: PC", cpu.pc, START + 0x100); isSo("the status in its slot", cpu.r[1], 0x40000031); isSo("the bank that is left", cpu.otherR[1], 5);

    // LDC.L from a register that is another one afterwards.
    PROGRAM(0x4107);                                        // ldc.l @r1+, sr
    cpu.r[1] = DATA; cpu.otherR[1] = 77; put(DATA, 0xFFFFFFFF);
    sh4Run(&cpu, 1);
    isSo("LDC.L SR", sh4Status(&cpu), 0x700083F3); isSo("its new r1", cpu.r[1], 77); isSo("its old one", cpu.otherR[1], DATA + 4);
    PROGRAM(0x0038, 0x0009);                                // ldtlb
    cpu.pteh = 0x1234; cpu.ptel = 0x5678; cpu.mmucr = 5 << 10;
    sh4Run(&cpu, 1);
    isSo("LDTLB", cpu.tlb[5][0] << 16 | cpu.tlb[5][1], 0x12345678);
}

static void interrupts(void) {
    PROGRAM(0x0009, 0x0009, 0x0009);
    sh4SetStatus(&cpu, SH4Privileged | 0x50);
    sh4Interrupt(&cpu, 5, 0x320); sh4Run(&cpu, 1); isSo("one that is not enough", cpu.pc, START + 2);
    sh4Interrupt(&cpu, 6, 0x320); sh4Run(&cpu, 1);
    isSo("one that is: PC", cpu.pc, BASE + 0x600); isSo("its SPC", cpu.spc, START + 2); isSo("INTEVT", cpu.intevt, 0x320); isSo("the mask stays", cpu.sr & SH4Mask, 0x50); isSo("SSR", cpu.ssr, 0x40000050);
    sh4Run(&cpu, 1); isSo("no second one while it is blocked", cpu.spc, START + 2);
    PROGRAM(0xA010, 0x0009); sh4Run(&cpu, 1); sh4Interrupt(&cpu, 15, 0x200); sh4Run(&cpu, 1); isSo("after a branch, not before its slot", cpu.spc, START + 0x24);
    PROGRAM(0x001B, 0x7101);                                // sleep; add #1, r1
    isSo("instructions until it sleeps", sh4Run(&cpu, 100), 1); isSo("none while it does", sh4Run(&cpu, 100), 0);
    sh4SetStatus(&cpu, SH4Privileged | SH4Blocked);
    sh4Interrupt(&cpu, 1, 0x400); sh4Run(&cpu, 1);
    isSo("it wakes, also if it is blocked", cpu.pc, BASE + 0x600); isSo("and goes on after that", cpu.spc, START + 2);
}

static void places(void) {
    PROGRAM(0x2102, 0x6212, 0x2310, 0x6430);                // mov.l r0, @r1; mov.l @r1, r2; mov.b r1, @r3; mov.b @r3, r4
    cpu.bus = (SH4Bus){ NULL, hear, say, NULL };
    cpu.r[0] = 0xCAFEF00D; cpu.r[1] = 0xA05F6900; cpu.r[3] = 0xFF800031;
    sh4Run(&cpu, 4);
    isSo("a write to the bus", heard[0][0], 0x005F6900); isSo("what", heard[0][1], 0xCAFEF00D); isSo("a read from it", cpu.r[2], 0x005F6904);
    isSo("the processor's own", heard[1][0], 0xFF800031); isSo("one byte of it", heard[1][1], 0); isSo("a byte from it", cpu.r[4], 0x32);
    PROGRAM(0x2102, 0x7120, 0x2102, 0x0183);                // two store queues; pref @r1
    cpu.r[0] = 0x01020304; cpu.r[1] = 0xE0000044; cpu.qacr[0] = 0xC; cpu.qacr[1] = 0x10;
    sh4Run(&cpu, 4);
    isSo("a queue is sent", heard[0][0], 0x10000060); isSo("four bytes at a time", (uint32_t)heardCount, 8); isSo("and what it held", heard[1][1], 0x01020304); isSo("next to that", heard[2][1], 0);
    PROGRAM(0x2102, 0x0183);
    cpu.r[0] = 0x11223344; cpu.r[1] = 0xE0009008; cpu.qacr[0] = 0xC;
    sh4Run(&cpu, 2);
    isSo("a queue to memory", get(BASE + 0x9008), 0x11223344);
    PROGRAM(0x2102, 0x6212);
    static uint8_t *own; own = memory; sh4Map(&cpu, 0x0C100000, 1 << 20, own, 1);
    cpu.r[0] = 5; cpu.r[1] = BASE + 0x108000; put(DATA, 9);
    sh4Run(&cpu, 2);
    isSo("what is only read", cpu.r[2], 9); isSo("goes to the bus", heard[0][1], 5);
    sh4Map(&cpu, 0x0C100000, 1 << 20, NULL, 0);
}

static void single(const char *name, uint16_t op, uint32_t fpscr, uint32_t left, uint32_t right, uint32_t wanted, uint32_t status) { // op FR1, FR2
    begin(&op, 1);
    sh4SetFloatStatus(&cpu, fpscr);
    cpu.f[0] = 0x40000000; cpu.f[1] = right; cpu.f[2] = left;
    sh4Run(&cpu, 1);
    char what[100];
    snprintf(what, sizeof what, "%s", name); isSo(what, cpu.f[2], wanted);
    snprintf(what, sizeof what, "%s: FPSCR", name); isSo(what, cpu.fpscr, status);
}
static void twice(const char *name, uint16_t op, uint32_t fpscr, uint64_t left, uint64_t right, uint64_t wanted, uint32_t status) { // the same of DR2, DR4
    op = 0xF420 | (op & 15);
    begin(&op, 1);
    sh4SetFloatStatus(&cpu, fpscr | SH4Double);
    cpu.f[2] = (uint32_t)(right >> 32); cpu.f[3] = (uint32_t)right; cpu.f[4] = (uint32_t)(left >> 32); cpu.f[5] = (uint32_t)left;
    sh4Run(&cpu, 1);
    char what[100];
    snprintf(what, sizeof what, "%s: upper half", name); isSo(what, cpu.f[4], (uint32_t)(wanted >> 32));
    snprintf(what, sizeof what, "%s: lower half", name); isSo(what, cpu.f[5], (uint32_t)wanted);
    snprintf(what, sizeof what, "%s: FPSCR", name); isSo(what, cpu.fpscr, status | SH4Double);
}

static void floats(void) {
    enum { Add = 0xF210, Subtract = 0xF211, Multiply = 0xF212, Divide = 0xF213, MultiplyAdd = 0xF21E, Root = 0xF26D, D = SH4FlushDenormals, Z = SH4ToZero };
    // Cause and flag: inexact 0x1004, underflow 0x2008, overflow 0x4010, division by 0 0x8020, invalid 0x10040, error 0x20000.
    single("exact", Add, 0, 0x3F800000, 0x3F800000, 0x40000000, 0);
    single("half of the last bit", Add, 0, 0x3F800000, 0x33800000, 0x3F800000, 0x1004);
    single("a little more than that", Add, 0, 0x3F800000, 0x33800001, 0x3F800001, 0x1004);
    single("the same towards 0", Add, Z, 0x3F800000, 0x33800001, 0x3F800000, 0x1004 | Z);
    single("a tiny bit less than 1", Subtract, Z, 0x3F800000, 0x00800000, 0x3F7FFFFF, 0x1004 | Z);
    single("too large", Multiply, 0, 0x7F7FFFFF, 0x40000000, 0x7F800000, 0x5014);
    single("too large towards 0", Multiply, Z, 0x7F7FFFFF, 0xC0000000, 0xFF7FFFFF, 0x5014 | Z);
    single("a denormalized one that comes out", Multiply, 0, 0x00800000, 0x3F000000, 0x00400000, 0);          // exact: no underflow is told
    single("one that is not exact", Multiply, 0, 0x00800001, 0x3F000000, 0x00400000, 0x300C);
    single("one that becomes 0", Multiply, D, 0x80800000, 0x3F000000, 0x80000000, 0x300C | D);
    single("one that goes in", Add, 0, 0x3F800000, 0x00000001, 0x3F800000, 0x20000);                          // an error: it stays as it was
    isSo("which is told", cpu.expevt, 0x120);
    single("one that goes in as 0", Add, D, 0x3F800000, 0x00000001, 0x3F800000, D);
    single("two of these", Multiply, D, 0x80000001, 0x007FFFFF, 0x80000000, D);
    single("the manual's example in 6.7", Multiply, 0, 0x00FFF000, 0x3F000800, 0x00800000, 0x1004);
    single("infinite less infinite", Add, 0, 0x7F800000, 0xFF800000, 0x7FBFFFFF, 0x10040);
    single("a quiet NaN", Add, 0, 0x7F800001, 0x3F800000, 0x7FBFFFFF, 0);
    single("a signaling one", Add, 0, 0x7FC00000, 0x3F800000, 0x7FBFFFFF, 0x10040);
    single("one that is to be told", Add, 0x800, 0x7FC00000, 0x3F800000, 0x7FC00000, 0x10840);
    isSo("and is", cpu.expevt, 0x120);
    single("a division by 0", Divide, 0, 0xBF800000, 0x00000000, 0xFF800000, 0x8020);
    single("0 by 0", Divide, 0, 0, 0, 0x7FBFFFFF, 0x10040);
    single("a third", Divide, 0, 0x3F800000, 0x40400000, 0x3EAAAAAB, 0x1004);
    single("a third towards 0", Divide, Z, 0xBF800000, 0x40400000, 0xBEAAAAAA, 0x1004 | Z);
    single("a root", Root, 0, 0x40000000, 0, 0x3FB504F3, 0x1004);
    single("a root towards 0", Root, Z, 0x40400000, 0, 0x3FDDB3D7, 0x1004 | Z);
    single("a root of less than 0", Root, 0, 0xBF800000, 0, 0x7FBFFFFF, 0x10040);
    single("a root of -0", Root, 0, 0x80000000, 0, 0x80000000, 0);
    single("rounded once", MultiplyAdd, 0, 0xC0000000, 0x3F800001, 0x34800000, 0);                            // 2 * 1.0000001 - 2
    single("whether or not it is inexact", Add, 0x80, 0x3F800000, 0x3F800000, 0x3F800000, 0x80);              // with the enable bit it is always told
    isSo("which it is", cpu.expevt, 0x120);
    twice("a double", Add, 0, 0x3FF0000000000000, 0x3CA0000000000001, 0x3FF0000000000001, 0x1004);
    twice("a double towards 0", Add, Z, 0x3FF0000000000000, 0x3CA0000000000001, 0x3FF0000000000000, 0x1004 | Z);
    twice("a double's third", Divide, 0, 0x3FF0000000000000, 0x4008000000000000, 0x3FD5555555555555, 0x1004);
    twice("a tiny product", Multiply, 0, 0x0010000000000001, 0x3FE0000000000000, 0x0008000000000000, 0x300C);
    twice("a tiny product towards 0", Multiply, Z, 0x0010000000000003, 0x3FE0000000000000, 0x0008000000000001, 0x300C | Z);
    twice("a double's division by 0", Divide, 0, 0x4000000000000000, 0x8000000000000000, 0xFFF0000000000000, 0x8020);
    twice("a double's quiet NaN", Add, 0, 0x7FF0000000000001, 0, 0x7FF7FFFFFFFFFFFF, 0);

    PROGRAM(0xF135, 0xF234, 0xF33D);                        // fcmp/gt fr3, fr1; fcmp/eq fr3, fr2; ftrc fr3, fpul
    cpu.f[1] = 0x3F800000; cpu.f[2] = cpu.f[3] = 0x7F800001; cpu.t = 1;
    sh4Run(&cpu, 1); isSo("more than a NaN", cpu.t, 0); isSo("which is invalid", cpu.fpscr & 0x3F000, 0x10000);
    sh4Run(&cpu, 1); isSo("the same as a NaN", cpu.t, 0); isSo("which is not", cpu.fpscr & 0x3F000, 0);
    sh4Run(&cpu, 1); isSo("a NaN as a whole number", cpu.fpul, 0x80000000);
    PROGRAM(0xF13D); cpu.f[1] = 0xC0490FDB; sh4Run(&cpu, 1); isSo("-pi as one", cpu.fpul, (uint32_t)-3); isSo("without a word", cpu.fpscr & 0x3F000, 0);
    PROGRAM(0xF13D); cpu.f[1] = 0x4F000000; sh4Run(&cpu, 1); isSo("2^31 as one", cpu.fpul, 0x7FFFFFFF);

    // Pairs: the lower register is at the lower address.
    PROGRAM(0xF3FD, 0xF018, 0xF11B, 0xF3FD, 0xF1FC);        // fschg; fmov @r1, dr0; fmov dr0… (fmov dr1x, @-r1); fschg
    cpu.r[1] = DATA; put(DATA, 0x11); put(DATA + 4, 0x22);
    sh4Run(&cpu, 2);
    isSo("a pair", cpu.f[0], 0x11); isSo("its second one", cpu.f[1], 0x22);
    PROGRAM(0xF3FD, 0xF119, 0xF21C, 0xF23B);                // fschg; fmov @r1+, xd0; fmov xd0, dr2; fmov xd2, @-r2
    cpu.r[1] = DATA; cpu.r[2] = DATA + 0x20; put(DATA, 0x33); put(DATA + 4, 0x44); cpu.f[18] = 0x55; cpu.f[19] = 0x66;
    sh4Run(&cpu, 4);
    isSo("behind", cpu.f[17], 0x44); isSo("the register", cpu.r[1], DATA + 8); isSo("a pair from there", cpu.f[2] << 16 | cpu.f[3], 0x330044); isSo("a pair to memory", get(DATA + 0x18), 0x55); isSo("and its second", get(DATA + 0x1C), 0x66);
    PROGRAM(0xF3FD, 0xF018); cpu.r[1] = DATA + 4; sh4Run(&cpu, 2); isFault("a pair where only one may be", 0x0E0, START + 2);
    PROGRAM(0xFBFD, 0x0009); cpu.f[3] = 1; cpu.f[19] = 2; sh4Run(&cpu, 1); isSo("FRCHG", cpu.f[3] << 4 | cpu.f[19], 0x21);

    // Those for space.
    static const float vector[4] = { 1, 2, 3, 1 }, matrix[16] = { 2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 10, 20, 30, 1 };
    PROGRAM(0xF5FD, 0xF5ED);                                // ftrv xmtrx, fv4; fipr fv4, fv4
    memcpy(&cpu.f[4], vector, 16); memcpy(&cpu.f[16], matrix, 64);
    sh4Run(&cpu, 1);
    float results[4]; memcpy(results, &cpu.f[4], 16);
    if (results[0] != 12 || results[1] != 26 || results[2] != 42 || results[3] != 1) printf("DIFF a corner is %g %g %g %g\n", results[0], results[1], results[2], results[3]);
    sh4Run(&cpu, 1); memcpy(results, &cpu.f[4], 16);
    if (results[3] != 144 + 676 + 1764 + 1) printf("DIFF its length is %g\n", results[3]);
    isSo("which is never exact", cpu.fpscr & 0x3F000, 0x1000);
    PROGRAM(0xF2FD, 0xF17D);                                // fsca fpul, dr2; fsrra fr1
    cpu.f[1] = 0x40800000; cpu.fpul = 0xABCD4000;
    sh4Run(&cpu, 2);
    isSo("the sine of a quarter", cpu.f[2], 0x3F800000); isSo("its cosine", cpu.f[3], 0); isSo("one by the root of 4", cpu.f[1], 0x3F000000);
    PROGRAM(0xF2FD); cpu.fpul = 0x2000; sh4Run(&cpu, 1); isSo("the sine of an eighth", cpu.f[2], 0x3F3504F3); isSo("its cosine", cpu.f[3], 0x3F3504F3);
    PROGRAM(0xF2FD); cpu.fpul = 0xC000 + 0x1000; sh4Run(&cpu, 1); isSo("after three quarters", cpu.f[2], 0xBF6C835E); isSo("its cosine", cpu.f[3], 0x3EC3EF15);
}

int main(void) {
    memory = malloc(1 << 20);
    if (!memory) return 1;
    sh4Map(&cpu, 0x0C000000, 1 << 20, memory, 0);
    integers();
    exceptions();
    interrupts();
    places();
    floats();
    printf("sh4 done\n");
    return 0;
}
