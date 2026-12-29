// Runs what programs.py made with X51/SH4: run IMAGE RESULT STEPS LEFTOUT. The image is at the start of a Dreamcast's memory. LEFTOUT
// gets the numbers of the programs that came to do what QEMU does in another way than the manual, so that they are not compared.
#include <stdio.h>
#include <stdlib.h>
#include "SH4.h"

static SH4 cpu;
static int isDenormal(int number) { // the value of a register, or of the first half of a double
    uint32_t bits = cpu.f[number] & 0x7FFFFFFF;
    return cpu.fpscr & SH4Double ? bits < 0x00100000 && (bits || cpu.f[number + 1]) : bits && bits < 0x00800000;
}
static int isNaN(int number) {
    uint32_t bits = cpu.f[number] & 0x7FFFFFFF;
    return cpu.fpscr & SH4Double ? bits > 0x7FF00000 || (bits == 0x7FF00000 && cpu.f[number + 1]) : bits > 0x7F800000;
}
static int isWrong(uint32_t address, uint32_t odd) { return address & odd || (address >> 31 && !(cpu.sr & SH4Privileged)); }
static int isElse(uint32_t op) {
    int n = op >> 8 & 15, m = op >> 4 & 15, kind = op & 15;
    if ((op & 0xF00F) == 0x3004) return n == m || !cpu.r[m];                 // DIV1 by itself or by 0: T and Q
    if ((op & 0xB00F) == 0x000F) { // MAC: one register twice; which of two wrong addresses is told; what is in MACH besides the 1
        uint32_t odd = op >> 12 ? 1 : 3;
        return n == m || (isWrong(cpu.r[n], odd) && isWrong(cpu.r[m], odd)) || (op >> 12 && cpu.sr & SH4S);
    }
    if (op >> 12 != 15) return 0;
    if (cpu.sr & SH4NoFloats) return op == 0xFFFD || op == 0xFBFD;          // which goes wrong first
    if (cpu.fpscr & SH4Double) { n &= 14; if (kind != 13) m &= 14; }
    if (kind == 13 && m == 3 && isNaN(n)) return 1;                         // FTRC, which gives the largest number for one of them
    if (kind == 13) return m != 0 && m != 1 && m != 2 && m != 4 && m != 5 && m != 15 && (m == 10 ? !(cpu.fpul & 0x7F800000) && cpu.fpul & 0x7FFFFFFF : isDenormal(n));
    if (kind == 4 && (isNaN(n) || isNaN(m))) return 1;                  // FCMP/EQ: which it says is invalid
    return (kind < 6 && (isDenormal(n) || isDenormal(m))) || (kind == 14 && (isDenormal(0) || isDenormal(n) || isDenormal(m)));     // which it neither takes for 0 nor for an error
}
static int isSmallest(uint32_t op) { // 6.7: what was rounded up to the smallest normal number is that, also with DN; there it is 0 already
    uint32_t bits = cpu.f[op >> 8 & (cpu.fpscr & SH4Double ? 14 : 15)] & 0x7FFFFFFF;
    return op >> 12 == 15 && ((op & 15) < 4 || (op & 15) == 14 || (op & 0xFF) == 0xBD) && (bits == (cpu.fpscr & SH4Double ? 0x00100000 : 0x00800000) || (cpu.fpul & 0x7FFFFFFF) == 0x00800000);
}

int main(int count, char **words) {
    uint8_t *memory = calloc(16, 1 << 20);
    FILE *file = count > 4 ? fopen(words[1], "rb") : NULL, *leftOut = count > 4 ? fopen(words[4], "w") : NULL;
    if (!memory || !file || !leftOut) return 2;
    size_t size = fread(memory, 1, 16 << 20, file);
    fclose(file);
    sh4Reset(&cpu);
    sh4Map(&cpu, 0x0C000000, 16 << 20, memory, 0);
    cpu.pc = 0x8C000000;
    for (int left = atoi(words[3]), last = -1; left > 0; left--) {
        uint32_t place = (cpu.pc & 0x1FFFFFFF) - 0x0C000000;
        int isInside = place >= 0x100000 && place + 4 <= size, number = isInside ? (int)((place - 0x100000) / 512) : -1;
        uint32_t op = isInside ? memory[place] | (uint32_t)memory[place + 1] << 8 : 0, after = isInside ? memory[place + 2] | (uint32_t)memory[place + 3] << 8 : 0;
        int isOther = isElse(op) || isElse(after);
        sh4Run(&cpu, 1);
        if (isInside && number != last && (isOther || isSmallest(op) || isSmallest(after))) fprintf(leftOut, "%d\n", last = number);
    }
    fclose(leftOut);
    file = fopen(words[2], "wb");
    if (!file || fwrite(memory, 1, size, file) != size) return 2;
    return fclose(file) != 0;
}
