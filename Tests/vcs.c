// Original, self-contained regression fixtures; no third-party ROMs or test code.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined Tests/vcs.c X51/VCS/VCS.c -o /tmp/vcs-test && /tmp/vcs-test
#include "../X51/VCS/VCS.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static VCS machine;
static uint8_t cartridge[4096];
static void load(const uint8_t *code, size_t size) {
    memset(cartridge, 0xEA, sizeof cartridge);
    if (size) memcpy(cartridge, code, size);
    cartridge[4092] = 0; cartridge[4093] = 0xF0;
    assert(vcsLoad(&machine, cartridge, sizeof cartridge));
    assert(machine.programCounter == 0xF000 && machine.stack == 0xFD && machine.cycles == 7);
}
static void instruction(uint8_t opcode, uint8_t low, uint8_t high) {
    machine.cartridge[0] = opcode; machine.cartridge[1] = low; machine.cartridge[2] = high;
    machine.programCounter = 0xF000; machine.stopped = 0;
    vcsStep(&machine);
    assert(!machine.stopped);
}
static void arithmetic(void) {
    load(NULL, 0);
    for (unsigned subtract = 0; subtract < 2; subtract++) for (unsigned a = 0; a < 256; a++)
        for (unsigned b = 0; b < 256; b++) for (unsigned carry = 0; carry < 2; carry++) {
            machine.accumulator = (uint8_t)a; machine.status = (uint8_t)(VCSUnused | carry);
            unsigned result = a + (subtract ? b ^ 255 : b) + carry;
            instruction(subtract ? 0xE9 : 0x69, (uint8_t)b, 0);
            assert(machine.accumulator == (uint8_t)result);
            assert(!!(machine.status & VCSCarry) == (result > 255));
            assert(!!(machine.status & VCSZero) == ((uint8_t)result == 0));
            assert((machine.status & VCSNegative) == (result & 128));
            int signedA = a < 128 ? (int)a : (int)a - 256, signedB = b < 128 ? (int)b : (int)b - 256;
            int signedResult = subtract ? signedA - signedB - (1 - (int)carry) : signedA + signedB + (int)carry;
            assert(!!(machine.status & VCSOverflow) == (signedResult < -128 || signedResult > 127));
        }
    for (unsigned subtract = 0; subtract < 2; subtract++) for (int a = 0; a < 100; a++)
        for (int b = 0; b < 100; b++) for (int carry = 0; carry < 2; carry++) {
            machine.accumulator = (uint8_t)((a / 10) * 16 + a % 10);
            machine.status = (uint8_t)(VCSUnused | VCSDecimal | carry);
            instruction(subtract ? 0xE9 : 0x69, (uint8_t)((b / 10) * 16 + b % 10), 0);
            int result = subtract ? a - b - (1 - carry) : a + b + carry;
            assert(!!(machine.status & VCSCarry) == (subtract ? result >= 0 : result >= 100));
            result = (result + 100) % 100;
            assert(machine.accumulator == (uint8_t)((result / 10) * 16 + result % 10));
        }
    machine.accumulator = 0x50; machine.status = VCSUnused | VCSDecimal;
    instruction(0x69, 0x50, 0);
    assert(machine.accumulator == 0 && (machine.status & (VCSCarry | VCSZero | VCSNegative | VCSOverflow)) == (VCSCarry | VCSNegative | VCSOverflow));
}
static void addressing(void) {
    const uint8_t code[] = { 0xA2,0xFF,0x9A,0xA9,0x42,0x48,0xA9,0,0x68,0x20,0x10,0xF0,0xEA,0x4C,0x0C,0xF0,0xE8,0x60 };
    load(code, sizeof code);
    for (int count = 0; count < 6; count++) vcsStep(&machine);
    assert(machine.accumulator == 0x42 && machine.stack == 0xFF);
    uint64_t before = machine.cycles; vcsStep(&machine);
    assert(machine.programCounter == 0xF010 && machine.cycles - before == 6);
    vcsStep(&machine); before = machine.cycles; vcsStep(&machine);
    assert(machine.programCounter == 0xF00C && machine.stack == 0xFF && machine.x == 0 && machine.cycles - before == 6);
    machine.x = 1; machine.cartridge[0x100] = 0x91;
    before = machine.cycles; instruction(0xBD, 0xFF, 0xF0);
    assert(machine.accumulator == 0x91 && machine.cycles - before == 5);
    machine.ram[0] = 0x23; before = machine.cycles; instruction(0xB5, 0x7F, 0);
    assert(machine.accumulator == 0x23 && machine.cycles - before == 4);
    machine.ram[0x7E] = 0xFF; machine.ram[0x7F] = 0xF0; machine.y = 1;
    before = machine.cycles; instruction(0xB1, 0xFE, 0);
    assert(machine.accumulator == 0x91 && machine.cycles - before == 6);
    machine.cartridge[0x2FF] = 0x34; machine.cartridge[0x200] = 0xF1; machine.cartridge[0x300] = 0xF2;
    before = machine.cycles; instruction(0x6C, 0xFF, 0xF2);
    assert(machine.programCounter == 0xF134 && machine.cycles - before == 5);
    machine.cartridge[0xFE] = 0xD0; machine.cartridge[0xFF] = 0xFE; machine.programCounter = 0xF0FE; machine.status = VCSUnused;
    before = machine.cycles; vcsStep(&machine);
    assert(machine.programCounter == 0xF0FE && machine.cycles - before == 4);
    machine.cartridge[0xFFE] = 0x40; machine.cartridge[0xFFF] = 0xF1;
    machine.cartridge[0x140] = 0x40; // RTI
    machine.stack = 0xFF; machine.status = VCSUnused | VCSCarry;
    before = machine.cycles; instruction(0, 0xEA, 0);
    assert(machine.programCounter == 0xF140 && machine.cycles - before == 7);
    assert((machine.ram[0x7D] & (VCSBreak | VCSUnused | VCSCarry)) == (VCSBreak | VCSUnused | VCSCarry));
    vcsStep(&machine);
    assert(machine.programCounter == 0xF002 && machine.stack == 0xFF && machine.status == (VCSUnused | VCSCarry));
}
static void allDocumentedOpcodes(void) {
    // Row: high nibble; bits: documented low nibbles. Exactly 151 documented instructions.
    static const uint16_t documented[] = {
        0x6763,0x6363,0x7773,0x6363,0x7763,0x6363,0x7763,0x6363,
        0x7572,0x2773,0x7777,0x7773,0x7773,0x6363,0x7773,0x6363
    };
    int count = 0;
    for (unsigned opcode = 0; opcode < 256; opcode++) {
        load(NULL, 0);
        machine.cartridge[0] = (uint8_t)opcode; machine.cartridge[1] = 0x80; machine.cartridge[2] = 0xF0;
        vcsStep(&machine);
        int supported = !!(documented[opcode >> 4] & (1u << (opcode & 15)));
        if ((!machine.stopped) != supported) fprintf(stderr, "opcode %02X: stopped=%d expected=%d\n", opcode, machine.stopped, supported);
        assert((!machine.stopped) == supported);
        count += supported;
    }
    assert(count == 151);
}
static void hardware(void) {
    load(NULL, 0);
    vcsWrite(&machine, 0x80, 0xA5);
    assert(vcsRead(&machine, 0x180) == 0xA5 && vcsRead(&machine, 0x580) == 0xA5);
    assert(vcsRead(&machine, 0xF000) == vcsRead(&machine, 0x1000));
    uint8_t small[2048]; memset(small, 0xEA, sizeof small); small[2044] = 0; small[2045] = 0xF8;
    assert(vcsLoad(&machine, small, sizeof small));
    assert(machine.programCounter == 0xF800 && vcsRead(&machine, 0x1000) == vcsRead(&machine, 0x1800));
    assert(!vcsLoad(&machine, small, 1024) && machine.programCounter == 0xF800);
    machine.joystick = 0xEF; assert(vcsRead(&machine, 0x280) == 0xEF);
    vcsWrite(&machine, 0x281, 0xF0); vcsWrite(&machine, 0x280, 0x50);
    assert(vcsRead(&machine, 0x280) == 0x5F);
    machine.switches = 0xFE; assert(vcsRead(&machine, 0x282) == 0xFE);
    machine.triggers[0] = 0; assert(!(vcsRead(&machine, 0x0C) & 128));
    vcsWrite(&machine, 1, 64); machine.triggers[0] = 128;
    assert(!(vcsRead(&machine, 0x0C) & 128));
    vcsWrite(&machine, 1, 0); assert(vcsRead(&machine, 0x0C) & 128);
    vcsWrite(&machine, 0x295, 1);
    for (int tick = 0; tick < 7; tick++) (void)vcsRead(&machine, 0xF800);
    assert(machine.timer == 1);
    (void)vcsRead(&machine, 0xF800); assert(machine.timer == 0);
    for (int tick = 0; tick < 8; tick++) (void)vcsRead(&machine, 0xF800);
    assert(machine.timer == 255 && machine.timerFlag == 128 && machine.timerInterval == 1);
    assert(vcsRead(&machine, 0x284) == 254 && machine.timerFlag == 0);
    vcsWrite(&machine, 2, 0);
    unsigned line = machine.line;
    (void)vcsRead(&machine, 0xF800);
    assert(machine.line == line + 1 && machine.horizontal == 3);
    // Mid-line background change is visible on the next color clocks, not retroactively.
    machine.line = 40; machine.horizontal = 68; machine.tia[9] = 0x24;
    vcsWrite(&machine, 9, 0x46); (void)vcsRead(&machine, 0xF800);
    assert(machine.picture[0] == 0x24 && machine.picture[2] == 0x24 && machine.picture[3] == 0x46);
    memset(machine.tia, 0, sizeof machine.tia); memset(machine.collisions, 0, sizeof machine.collisions);
    machine.line = 40; machine.horizontal = 68; machine.tia[0x0D] = 0x10; machine.tia[8] = 0x86;
    machine.position[0] = 0; machine.tia[0x1B] = 0x80; machine.tia[6] = 0x42;
    (void)vcsRead(&machine, 0xF800);
    assert(machine.picture[0] == 0x42 && machine.picture[1] == 0x86 && (machine.collisions[2] & 128));
    vcsWrite(&machine, 0x2C, 0); assert(machine.collisions[2] == 0);
    machine.tia[0x0A] = 4; machine.line = 40; machine.horizontal = 68;
    (void)vcsRead(&machine, 0xF800); assert(machine.picture[0] == 0x86);
    machine.tia[1] = 2; machine.line = 40; machine.horizontal = 68;
    (void)vcsRead(&machine, 0xF800); assert(machine.picture[0] == 0);
    load((const uint8_t[]){ 0x4C,0,0xF0 }, 3);
    uint64_t before = machine.cycles; assert(vcsRunFrame(&machine));
    assert(machine.cycles - before >= 262 * 76 && machine.cycles - before < 262 * 76 + 3);
    machine.cartridge[0] = 2; machine.programCounter = 0xF000;
    assert(!vcsRunFrame(&machine) && machine.stoppedAt == 0xF000 && machine.stoppedOpcode == 2);
}
int main(void) {
    allDocumentedOpcodes(); arithmetic(); addressing(); hardware();
    puts("VCS: 151 opcode decode checks, exhaustive binary arithmetic, valid BCD arithmetic, bus/timer/video fixtures passed");
    return 0;
}
