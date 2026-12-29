// The SH-4 of X51/Dreamcast: what Hitachi's description says of single instructions, and random ones against the engine of the web
// pages (X51/Web/Jit/Sh4.h), whose part Tests/dreamcast.sh puts into Known.h. That one knows neither exceptions nor doubles.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Sh4.h"

typedef struct { uint8_t *ram, *map; int32_t r[16]; union { uint32_t bits[32]; float values[32]; } f; int32_t fb, t, s, q, mq, sz, gbr, mach, macl, fpul; int64_t pr, pc, steps; uint32_t epoch; } KnownCore;
#define likely(x) (x)
#define unlikely(x) (x)
#define no_inline __attribute__((noinline))
#define Core KnownCore
#include "Known.h"

#define USED (1 << 18)             // of the memory, by the programs here
static uint8_t *ram, *otherRam;
static Sh4 cpu;
static int bad;
static uint32_t answer = 0x12345678;         // what the board says
static uint32_t lastAddress, lastValue, burstAddress, burstWords[8];
static uint32_t readBoard(void *board, uint32_t a, int size) { lastAddress = a; return answer; }
static void writeBoard(void *board, uint32_t a, uint32_t value, int size) { lastAddress = a; lastValue = value; }
static void burstBoard(void *board, uint32_t a, const uint32_t words[8]) { burstAddress = a; memcpy(burstWords, words, 32); }
static const Sh4Bus bus = { readBoard, writeBoard, burstBoard };
#define IS(name, got, wanted) do { uint64_t one = (uint64_t)(got), other = (uint64_t)(wanted); if (one != other) { bad++; printf("DIFF %s is %llx, not %llx\n", name, (unsigned long long)one, (unsigned long long)other); } } while (0)

static void begin(const uint16_t *code, int count) {
    sh4Reset(&cpu, ram, NULL, &bus);
    memset(ram, 0, USED);
    for (int index = 0; index < 0x1000; index += 2) ram[0x10000 + index] = 9;     // NOP
    for (int index = 0x600; index < 0x700; index += 2) ram[index] = 9;
    memcpy(ram + 0x10000, code, (size_t)count * 2);
    cpu.pc = 0x8C010000; cpu.vbr = 0x8C000000; sh4SetStatus(&cpu, 0x40000000); cpu.r[15] = 0x8C00F000;
}
#define BEGIN(...) do { const uint16_t code[] = { __VA_ARGS__ }; begin(code, sizeof code / 2); } while (0)

static void directed(void) {
    sh4Reset(&cpu, ram, NULL, &bus);
    IS("where it begins", cpu.pc, 0xA0000000); IS("its status", sh4Status(&cpu), 0x700000F0); IS("that of its floats", cpu.fpscr, 0x40001);
    BEGIN(0xC310, 0x0009); cpu.r[0] = 5; cpu.otherR[0] = 7; sh4SetStatus(&cpu, 0x40000001); sh4Run(&cpu, 1);
    IS("trap", cpu.pc, 0x8C000100); IS("trap's code", cpu.exceptionCode, 0x160); IS("trap's number", cpu.trapNumber, 0x40); IS("trap's way back", cpu.spc, 0x8C010002); IS("trap's status", cpu.ssr, 0x40000001); IS("trap's SR", sh4Status(&cpu), 0x70000001); IS("the other bank", cpu.r[0], 7); IS("SGR", cpu.sgr, 0x8C00F000);
    memcpy(ram + 0x100, (const uint16_t[]){ 0x002B, 0x7001 }, 4); sh4Run(&cpu, 2);
    IS("RTE", cpu.pc, 0x8C010002); IS("behind RTE is the old bank", cpu.r[0], 6); IS("status again", sh4Status(&cpu), 0x40000001);
    BEGIN(0xFFFF); sh4Run(&cpu, 1); IS("illegal", cpu.exceptionCode, 0x180); IS("illegal's place", cpu.spc, 0x8C010000);
    BEGIN(0xB010, 0xA000); cpu.pr = 77; sh4Run(&cpu, 2); IS("illegal behind a jump", cpu.exceptionCode, 0x1A0); IS("its place", cpu.spc, 0x8C010000); IS("PR as it was", cpu.pr, 77);
    BEGIN(0x0002); sh4SetStatus(&cpu, 0); sh4Run(&cpu, 1); IS("the user may not", cpu.exceptionCode, 0x180);
    BEGIN(0x0012); sh4SetStatus(&cpu, 0); cpu.gbr = 99; sh4Run(&cpu, 1); IS("but this", cpu.r[0], 99);
    BEGIN(0xF00C); sh4SetStatus(&cpu, 0x40008000); sh4Run(&cpu, 1); IS("no floats", cpu.exceptionCode, 0x800);
    BEGIN(0xA001, 0x005A); sh4SetStatus(&cpu, 0x40008000); sh4Run(&cpu, 1); IS("nor behind a jump", cpu.exceptionCode, 0x820);
    BEGIN(0x7001, 0x7001); sh4SetStatus(&cpu, 0x40000030); sh4Ask(&cpu, 3, 0x320); sh4Run(&cpu, 1); IS("not urgent enough", cpu.pc, 0x8C010002);
    sh4Ask(&cpu, 4, 0x360); sh4Run(&cpu, 1); IS("an interrupt", cpu.pc, 0x8C000602); IS("its code", cpu.interruptCode, 0x360); IS("its way back", cpu.spc, 0x8C010002);
    BEGIN(0x001B, 0x7001); sh4Run(&cpu, 100); IS("asleep", cpu.steps, 100); IS("behind it", cpu.pc, 0x8C010002); sh4Ask(&cpu, 1, 0x3A0); sh4Run(&cpu, 1); IS("awake", cpu.pc, 0x8C000602); IS("where it slept", cpu.spc, 0x8C010002);
    // Store queues.
    BEGIN(0x2102, 0x0183); cpu.r[0] = 0xCAFE; cpu.r[1] = 0xE2000024; cpu.queueAreas[1] = 0x10; sh4Run(&cpu, 2); IS("a queue goes to", burstAddress, 0x12000020); IS("with", burstWords[1], 0xCAFE);
    BEGIN(0x2102, 0x0183); cpu.r[0] = 0xCAFE; cpu.r[1] = 0xE0002000; cpu.queueAreas[0] = 0x0C; sh4Run(&cpu, 2); IS("a queue to memory", *(uint32_t *)(void *)(ram + 0x2000), 0xCAFE);
    // The cache as memory.
    BEGIN(0x2102, 0x6212); cpu.r[0] = 0x55AA; cpu.r[1] = 0x7C002010; cpu.cacheControl = 0x20; sh4Run(&cpu, 2); IS("memory in the cache", cpu.r[2], 0x55AA); IS("its second half", cpu.cacheMemory[0x1010], 0xAA);
    BEGIN(0x6212); cpu.r[1] = 0xA05F6900; sh4Run(&cpu, 1); IS("the board", cpu.r[2], 0x12345678); IS("its address", lastAddress, 0xA05F6900);
    BEGIN(0x6212); cpu.r[1] = 0x8C000002; sh4Run(&cpu, 1); IS("an odd place", cpu.stopped != NULL, 1);
    // MAC with and without a limit.
    BEGIN(0x021F); cpu.r[1] = 0x8C002000; cpu.r[2] = 0x8C002004; ((int32_t *)(void *)(ram + 0x2000))[0] = -3; ((int32_t *)(void *)(ram + 0x2000))[1] = 1000; cpu.macl = 5; sh4Run(&cpu, 1); IS("MAC.L", (uint64_t)cpu.mach << 32 | cpu.macl, (uint64_t)-2995ll); IS("its place", cpu.r[1], 0x8C002004);
    for (int sign = 0; sign < 2; sign++) { BEGIN(0x0058, 0x021F); cpu.r[1] = 0x8C002000; cpu.r[2] = 0x8C002004; ((int32_t *)(void *)(ram + 0x2000))[0] = sign ? INT32_MIN : INT32_MAX; ((int32_t *)(void *)(ram + 0x2000))[1] = INT32_MAX; sh4Run(&cpu, 2); IS("MAC.L's limit", (uint64_t)cpu.mach << 32 | cpu.macl, sign ? 0xFFFF800000000000ull : 0x7FFFFFFFFFFFull); }
    BEGIN(0x0058, 0x421F); cpu.r[1] = 0x8C002000; cpu.r[2] = 0x8C002002; ((int16_t *)(void *)(ram + 0x2000))[0] = 1000; ((int16_t *)(void *)(ram + 0x2000))[1] = 1000; cpu.macl = 0x7FFFFFF0; sh4Run(&cpu, 2); IS("MAC.W's limit", cpu.macl, 0x7FFFFFFF); IS("and its sign", cpu.mach, 1);
    // 1000000007 / 12345, signed: DIV0S and 32 steps.
    { uint16_t code[70] = { 0xE200, 0x2217 }; int at = 0; code[at++] = 0x0019; for (int bit = 0; bit < 32; bit++) { code[at++] = 0x4024; code[at++] = 0x3214; } code[at++] = 0x4024; begin(code, at); cpu.r[0] = 1000000007; cpu.r[1] = 12345; cpu.r[2] = 0; sh4Run(&cpu, (uint64_t)at); IS("a division", cpu.r[0], 1000000007 / 12345); }
    // Doubles.
    BEGIN(0xF42D, 0xF240, 0xF243, 0xF26D, 0xF23D, 0x005A); sh4SetFloatStatus(&cpu, 0x80000); cpu.fpul = 9; { double seven = 7; uint64_t bits; memcpy(&bits, &seven, 8); cpu.f.bits[2] = (uint32_t)(bits >> 32); cpu.f.bits[3] = (uint32_t)bits; }
    sh4Run(&cpu, 1); IS("9 as a double", cpu.f.bits[4], 0x40220000); sh4Run(&cpu, 1); IS("7 + 9", cpu.f.bits[2], 0x40300000); sh4Run(&cpu, 1); { double wanted = 16.0 / 9; uint64_t bits; memcpy(&bits, &wanted, 8); IS("by 9", (uint64_t)cpu.f.bits[2] << 32 | cpu.f.bits[3], bits); wanted = sqrt(wanted); sh4Run(&cpu, 1); memcpy(&bits, &wanted, 8); IS("its root", (uint64_t)cpu.f.bits[2] << 32 | cpu.f.bits[3], bits); } sh4Run(&cpu, 2); IS("whole", cpu.r[0], 1);
    BEGIN(0xF2AD, 0xF2BD); sh4SetFloatStatus(&cpu, 0x80000); cpu.fpul = 0x3FC00000; sh4Run(&cpu, 1); IS("1.5 wide", cpu.f.bits[2], 0x3FF80000); cpu.fpul = 0; sh4Run(&cpu, 1); IS("and narrow", cpu.fpul, 0x3FC00000);
    BEGIN(0xF100); sh4SetFloatStatus(&cpu, 0x80000); sh4Run(&cpu, 1); IS("no odd doubles", cpu.exceptionCode, 0x180);
    for (int down = 0; down < 2; down++) { BEGIN(0xF013); sh4SetFloatStatus(&cpu, (uint32_t)down); cpu.f.values[0] = 2; cpu.f.values[1] = 3; sh4Run(&cpu, 1); IS("2 / 3 rounded", cpu.f.bits[0], down ? 0x3F2AAAAA : 0x3F2AAAAB); }
    for (int flush = 0; flush < 2; flush++) { BEGIN(0xF010); sh4SetFloatStatus(&cpu, flush ? 0x40000 : 0); cpu.f.bits[0] = 5; cpu.f.bits[1] = 6; sh4Run(&cpu, 1); IS("what is nearly nothing", cpu.f.bits[0], flush ? 0 : 11); }
    BEGIN(0xF03D, 0x005A); cpu.f.values[0] = 3e9f; sh4Run(&cpu, 2); IS("too large", cpu.r[0], 0x7FFFFFFF); BEGIN(0xF03D, 0x005A); cpu.f.bits[0] = 0x7FC00000; sh4Run(&cpu, 2); IS("no number", cpu.r[0], 0x80000000);
}

static uint32_t seed = 1;
static uint8_t seenKinds[16][16];
static uint32_t any(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint32_t word(void) { static const uint32_t some[] = { 0, 1, 0xFFFFFFFF, 0x80000000, 0x7FFFFFFF, 32, 0xFFFFFFE0, 0xFF, 0x8000 }; return any() % 3 ? any() : some[any() % 9]; }
static int isNan(uint32_t bits) { return (bits & 0x7FFFFFFF) > 0x7F800000; }
static float sensible(void) { return (float)((double)(int32_t)any() / (1 << (any() % 28))); }

static void compared(long count) {
    long tried = 0, beyond = 0;
    answer = 0;             // as the other one has it, which knows no board
    KnownCore core;
    for (long turn = 0; turn < count; turn++) {
        uint32_t n = any() & 0xFFFF, address = 0x8C020000 + (any() & 0xFFFC), kind = n >> 12, to = n >> 8 & 15, o = n & 255;
        if (coreJumps(n) || n >> 8 == 0xC3) continue;
        begin((const uint16_t[]){ (uint16_t)n }, 1);
        memset(&core, 0, sizeof core); core.ram = otherRam;
        for (int index = 0; index < 16; index++) cpu.r[index] = word();
        // What is an address in some instruction is one here.
        if ((kind <= 2 || kind == 4 || kind == 5 || kind == 6 || kind == 8 || kind == 15) && any() % 4) { cpu.r[to] = address; cpu.r[n >> 4 & 15] = address + (any() & 0xFC); if (kind == 0 || kind == 15) cpu.r[0] = any() & 0xFC; }
        for (int index = 0; index < 32; index++) cpu.f.values[index] = sensible();
        cpu.gbr = 0x8C024000 + (any() & 0xFC); cpu.mach = word(); cpu.macl = word(); cpu.fpul = word(); cpu.pr = any() | 1; cpu.t = any() & 1;
        cpu.sr |= (any() & 1 ? Sh4S : 0) | (any() & 1 ? Sh4Q : 0) | (any() & 1 ? Sh4M : 0);
        sh4SetFloatStatus(&cpu, 0x40000 | (any() & 1) << 20 | (any() & 1) << 21);
        if (kind == 12 && to >= 12) cpu.r[0] = any() & 0xFFF;
        for (uint32_t index = 0x20000; index < 0x40000; index += 4) if (index < 0x20400 || any() % 64 == 0) { uint32_t value = any(); memcpy(ram + index, &value, 4); }
        memcpy(otherRam, ram, USED);
        memcpy(core.r, cpu.r, 64);
        core.fb = cpu.fpscr & Sh4FloatBank ? 16 : 0;
        for (int index = 0; index < 16; index++) { core.f.bits[core.fb + index] = cpu.f.bits[index]; core.f.bits[16 - core.fb + index] = cpu.f.bits[16 + index]; }
        core.t = (int32_t)cpu.t; core.s = cpu.sr >> 1 & 1; core.q = cpu.sr >> 8 & 1; core.mq = cpu.sr >> 9 & 1; core.sz = cpu.fpscr >> 20 & 1;
        core.gbr = (int32_t)cpu.gbr; core.mach = (int32_t)cpu.mach; core.macl = (int32_t)cpu.macl; core.fpul = (int32_t)cpu.fpul; core.pr = cpu.pr;
        // Where that one is known to be another: what it says of the status, FPSCR's other bits, and @Rn+ into Rn.
        if ((kind == 0 && (o == 0x02 || o == 0x6A)) || (kind == 4 && (o == 0x0E || o == 0x62 || o == 0x66 || o == 0x6A || o == 0x07))) continue;
        if (kind == 15 && (n & 15) == 14) continue;     // it rounds twice; FMAC only once
        if (kind == 15 && o == 0x7D && cpu.f.values[to] < 0) continue;      // no number; that one says infinite
        if (!coreInstruction(&core, n, 0x8C010000)) continue;
        lastAddress = 0;
        sh4Run(&cpu, 1);
        if (lastAddress >= 0xE0000000u) { beyond++; continue; }     // the processor's own registers, which are memory to that one
        if (cpu.stopped) { // an odd place, where that one has written
            uint32_t near = cpu.stoppedAt & 0xFFFFE0; near = near < 32 ? 0 : near - 32;
            memcpy(otherRam + near, ram + near, near + 96 > 1 << 24 ? (1 << 24) - near : 96);
            continue;
        }
        tried++; seenKinds[n >> 12][n & 15] = 1;
        int same = cpu.pc == 0x8C010002 && cpu.t == (uint32_t)core.t && (cpu.sr >> 1 & 1) == (uint32_t)core.s && (cpu.sr >> 8 & 1) == (uint32_t)core.q && (cpu.sr >> 9 & 1) == (uint32_t)core.mq && cpu.gbr == (uint32_t)core.gbr
            && cpu.mach == (uint32_t)core.mach && cpu.macl == (uint32_t)core.macl && cpu.fpul == (uint32_t)core.fpul && cpu.pr == (uint32_t)core.pr && memcmp(cpu.r, core.r, 64) == 0 && (cpu.fpscr >> 20 & 1) == (uint32_t)core.sz && (cpu.fpscr & Sh4FloatBank ? 16 : 0) == core.fb;
        for (int index = 0; index < 32; index++) { uint32_t one = cpu.f.bits[index], other = core.f.bits[index < 16 ? core.fb + index : 16 - core.fb + index - 16]; if (one != other && !(isNan(one) && isNan(other))) same = 0; }
        if (memcmp(ram, otherRam, USED)) same = 0;
        if (!same && bad++ < 20) printf("DIFF %04x: pc %x, t %x and %x, r%d %x and %x, fr%d %x and %x, fpul %x and %x, macl %x and %x, exception %x\n", n, cpu.pc, cpu.t, core.t, to, cpu.r[to], core.r[to], to, cpu.f.bits[to], core.f.bits[core.fb + (int)to], cpu.fpul, core.fpul, cpu.macl, core.macl, cpu.exceptionCode);
    }
    printf("%ld random instructions compared, %ld left out\n", tried, beyond);
    int kinds = 0;
    for (int index = 0; index < 256; index++) kinds += seenKinds[index / 16][index % 16];
    printf("%d of 256 kinds were among them\n", kinds);
}

int main(int count, char **arguments) {
    ram = calloc(1, 1 << 24); otherRam = calloc(1, 1 << 24);
    directed();
    if (count > 2) seed = (uint32_t)atoi(arguments[2]);
    compared(count > 1 ? atol(arguments[1]) : 100000);
    printf("sh4 done, %d not right\n", bad);
    return bad != 0;
}
