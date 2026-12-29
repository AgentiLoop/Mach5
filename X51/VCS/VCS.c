// Original 6507, RIOT and TIA prototype, written for X51.
// Hardware reference: Atari's 1979 Stella Programmer's Guide (not Stella emulator code).
#include "VCS.h"
#include <string.h>

static int wrapped(int position) { position %= 160; return position < 0 ? position + 160 : position; }

static int objectPixel(const VCS *machine, int object, int column) {
    const uint8_t *tia = machine->tia;
    int player = object & 1, mode = tia[4 + player] & 7;
    int width = object < 2 ? (mode == 5 ? 2 : mode == 7 ? 4 : 1) : 1 << ((tia[4 + player] >> 4) & 3);
    if (object == 4) {
        if (!((tia[0x27] & 1 ? machine->delayedBall : tia[0x1F]) & 2)) return 0;
        return wrapped(column - machine->position[4]) < (1 << ((tia[0x0A] >> 4) & 3));
    }
    if (object >= 2 && (!(tia[0x1D + player] & 2) || (tia[0x28 + player] & 2))) return 0;
    int copies = mode == 3 || mode == 6 ? 3 : mode == 1 || mode == 2 || mode == 4 ? 2 : 1;
    int spacing = mode == 1 || mode == 3 ? 16 : mode == 4 ? 64 : 32;
    for (int copy = 0; copy < copies; copy++) {
        int offset = wrapped(column - machine->position[object] - copy * spacing);
        if (object >= 2) { if (offset < width) return 1; }
        else if (offset < 8 * width) {
            unsigned bit = (unsigned)(offset / width);
            uint8_t graphics = tia[0x25 + player] & 1 ? machine->delayedPlayers[player] : tia[0x1B + player];
            if (graphics & (1u << (tia[0x0B + player] & 8 ? bit : 7 - bit))) return 1;
        }
    }
    return 0;
}

static uint8_t pixel(VCS *machine, int column) {
    uint8_t *tia = machine->tia;
    int bit = column / 4;
    if (bit >= 20) bit = tia[0x0A] & 1 ? 39 - bit : bit - 20;
    int field = bit < 4 ? (tia[0x0D] >> (bit + 4)) & 1 : bit < 12 ? (tia[0x0E] >> (11 - bit)) & 1 : (tia[0x0F] >> (bit - 12)) & 1;
    int player0 = objectPixel(machine, 0, column), player1 = objectPixel(machine, 1, column);
    int missile0 = objectPixel(machine, 2, column), missile1 = objectPixel(machine, 3, column), ball = objectPixel(machine, 4, column);
    machine->collisions[0] |= (missile0 && player1 ? 128 : 0) | (missile0 && player0 ? 64 : 0);
    machine->collisions[1] |= (missile1 && player0 ? 128 : 0) | (missile1 && player1 ? 64 : 0);
    machine->collisions[2] |= (player0 && field ? 128 : 0) | (player0 && ball ? 64 : 0);
    machine->collisions[3] |= (player1 && field ? 128 : 0) | (player1 && ball ? 64 : 0);
    machine->collisions[4] |= (missile0 && field ? 128 : 0) | (missile0 && ball ? 64 : 0);
    machine->collisions[5] |= (missile1 && field ? 128 : 0) | (missile1 && ball ? 64 : 0);
    machine->collisions[6] |= ball && field ? 128 : 0;
    machine->collisions[7] |= (player0 && player1 ? 128 : 0) | (missile0 && missile1 ? 64 : 0);
    uint8_t fieldColor = ball || !(tia[0x0A] & 2) || (tia[0x0A] & 4) ? tia[8] : tia[column < 80 ? 6 : 7];
    if ((tia[0x0A] & 4) && (field || ball)) return fieldColor & 0xFE;
    if (player0 || missile0) return tia[6] & 0xFE;
    if (player1 || missile1) return tia[7] & 0xFE;
    return (field || ball ? fieldColor : tia[9]) & 0xFE;
}

// Original divider/polynomial audio model; no external emulator code.
static uint16_t polynomial(uint16_t value, unsigned width, unsigned tap) {
    return (uint16_t)((value >> 1) | (((value ^ (value >> tap)) & 1) << (width - 1)));
}

static void audioCycle(VCS *machine) {
    if (++machine->audioClock == 38) {
        machine->audioClock = 0;
        for (int channel = 0; channel < 2; channel++) {
            unsigned mode = machine->tia[0x15 + channel] & 15;
            if (machine->audio[channel].divider) { machine->audio[channel].divider--; continue; }
            machine->audio[channel].divider = machine->tia[0x17 + channel] & 31;
            if (mode >= 12 && ++machine->audio[channel].divideThree < 3) continue;
            if (mode >= 12) machine->audio[channel].divideThree = 0;
            machine->audio[channel].polynomial5 = polynomial(machine->audio[channel].polynomial5, 5, 2);
            machine->audio[channel].divide31 = (machine->audio[channel].divide31 + 1) % 31;
            if (mode == 0 || mode == 11) { machine->audio[channel].output = 1; continue; }
            if ((mode & 3) == 2 && machine->audio[channel].divide31 != 0 && machine->audio[channel].divide31 != 13) continue;
            if ((mode & 3) == 3 && !(machine->audio[channel].polynomial5 & 1)) continue;
            if (mode == 8) {
                machine->audio[channel].polynomial9 = polynomial(machine->audio[channel].polynomial9, 9, 4);
                machine->audio[channel].output = machine->audio[channel].polynomial9 & 1;
            } else if (mode == 9) machine->audio[channel].output = machine->audio[channel].polynomial5 & 1;
            else if (mode < 4) {
                machine->audio[channel].polynomial4 = polynomial(machine->audio[channel].polynomial4, 4, 1);
                machine->audio[channel].output = machine->audio[channel].polynomial4 & 1;
            } else machine->audio[channel].output ^= 1;
        }
    }
    int level = 0;
    for (int channel = 0; channel < 2; channel++) {
        unsigned mode = machine->tia[0x15 + channel] & 15;
        if (mode == 0 || mode == 11 || machine->audio[channel].output)
            level += (machine->tia[0x19 + channel] & 15) * 900;
    }
    machine->sampleTotal += level;
    machine->sampleCycles++;
    machine->sampleClock += 22050;
    if (machine->sampleClock >= 1193182) {
        machine->sampleClock -= 1193182;
        int sample = machine->sampleTotal / machine->sampleCycles;
        // Remove DC from the unipolar output and average cycles before resampling.
        machine->soundFilter += (sample * 256 - machine->soundFilter) / 256;
        sample -= machine->soundFilter / 256;
        if (machine->soundCount < sizeof machine->sound / sizeof machine->sound[0])
            machine->sound[machine->soundCount++] = (int16_t)sample;
        machine->sampleTotal = machine->sampleCycles = 0;
    }
}

#define PADDLE_CYCLES 98        // for each of 255 steps: all of them take about 330 lines

static void cycle(VCS *machine) {
    machine->cycles++;
    audioCycle(machine);
    if (machine->timerRemaining && --machine->timerRemaining == 0) {
        if (machine->timer == 0) { machine->timerFlag = 128; machine->timerInterval = 1; }
        machine->timer--;
        machine->timerRemaining = machine->timerInterval;
    }
    for (int trigger = 0; trigger < 2; trigger++) {
        if (!(machine->tia[1] & 64)) machine->latchedTriggers[trigger] = machine->triggers[trigger];
        else machine->latchedTriggers[trigger] &= machine->triggers[trigger];
    }
    for (int clock = 0; clock < 3; clock++) {
        if (machine->horizontal >= 68) {
            int column = (int)machine->horizontal - 68;
            uint8_t color = (machine->tia[0] | machine->tia[1]) & 2 ? 0 : pixel(machine, column);
            // First milestone: conventional NTSC crop, not automatic PAL/overscan detection.
            if (machine->line >= 40 && machine->line < 40 + VCSHeight)
                machine->picture[(machine->line - 40) * VCSWidth + (unsigned)column] = color;
        }
        if (++machine->horizontal == 228) {
            machine->horizontal = 0;
            machine->waitsForSync = 0;
            machine->line++;
        }
    }
}

uint8_t vcsRead(VCS *machine, uint16_t address) {
    while (machine->waitsForSync) cycle(machine);
    cycle(machine);
    address &= 0x1FFF;
    uint8_t value = machine->bus;
    if (address & 0x1000) {
        if (machine->cartridgeSize == 8192 && (address == 0x1FF8 || address == 0x1FF9)) machine->cartridgeBank = address & 1;
        value = machine->cartridge[machine->cartridgeBank * 4096 + (address & (machine->cartridgeSize == 2048 ? 2047 : 4095))];
    } else if (!(address & 0x80)) {
        unsigned reg = address & 15;
        if (reg < 8) value = (value & 63) | machine->collisions[reg];
        else if (reg < 12) { // a paddle lets a capacitor fill, the slower the further it is turned; a program counts the lines until it is full
            value &= 127;
            if (machine->hasPaddles && !(machine->tia[1] & 128) && machine->cycles - machine->chargedSince >= (uint64_t)machine->paddles[reg - 8] * PADDLE_CYCLES) value |= 128;
        }
        else if (reg < 14) value = (value & 127) | (machine->latchedTriggers[reg - 12] & 128);
    } else if (!(address & 0x200)) value = machine->ram[address & 127];
    else if (!(address & 4)) {
        switch (address & 3) {
        case 0: value = (machine->portA & machine->directionA) | (machine->joystick & ~machine->directionA); break;
        case 1: value = machine->directionA; break;
        case 2: value = (machine->portB & machine->directionB) | (machine->switches & ~machine->directionB); break;
        case 3: value = machine->directionB; break;
        }
    } else if (address & 1) value = machine->timerFlag;
    else { value = machine->timer; machine->timerFlag = 0; }
    machine->bus = value;
    return value;
}

void vcsWrite(VCS *machine, uint16_t address, uint8_t value) {
    cycle(machine); // RDY stops reads only, including on a read-modify-write instruction.
    machine->bus = value;
    address &= 0x1FFF;
    if (address & 0x1000) {
        if (machine->cartridgeSize == 8192 && (address == 0x1FF8 || address == 0x1FF9)) machine->cartridgeBank = address & 1;
        return;
    }
    if (!(address & 0x80)) {
        unsigned reg = address & 63;
        if (reg == 0 && (value & 2) && !(machine->tia[0] & 2)) { machine->frames++; machine->line = 0; }
        if (reg == 1 && machine->tia[1] & 128 && !(value & 128)) machine->chargedSince = machine->cycles;
        if (reg == 2) machine->waitsForSync = machine->horizontal != 0;
        if (reg == 3) machine->horizontal = 0;
        if (reg >= 0x10 && reg <= 0x14) machine->position[reg - 0x10] = machine->horizontal < 68 ? 3 : wrapped((int)machine->horizontal - 68 + (reg < 0x12 ? 5 : 4));
        if (reg == 0x1B) machine->delayedPlayers[1] = machine->tia[0x1C];
        if (reg == 0x1C) { machine->delayedPlayers[0] = machine->tia[0x1B]; machine->delayedBall = machine->tia[0x1F]; }
        if (reg == 0x2A) for (int object = 0; object < 5; object++) {
            int motion = machine->tia[0x20 + object] >> 4;
            if (motion >= 8) motion -= 16;
            machine->position[object] = wrapped(machine->position[object] - motion);
        }
        if (reg == 0x2B) memset(machine->tia + 0x20, 0, 5);
        if (reg == 0x2C) memset(machine->collisions, 0, sizeof machine->collisions);
        machine->tia[reg] = value;
        for (int player = 0; player < 2; player++) if (machine->tia[0x28 + player] & 2) {
            int mode = machine->tia[4 + player] & 7;
            machine->position[player + 2] = wrapped(machine->position[player] + (mode == 5 ? 8 : mode == 7 ? 16 : 4));
        }
    } else if (!(address & 0x200)) machine->ram[address & 127] = value;
    else if (address & 0x10) {
        static const unsigned intervals[] = { 1, 8, 64, 1024 };
        machine->timer = value;
        machine->timerFlag = 0;
        machine->timerRemaining = machine->timerInterval = intervals[address & 3];
    } else if (!(address & 4)) {
        switch (address & 3) {
        case 0: machine->portA = value; break; case 1: machine->directionA = value; break;
        case 2: machine->portB = value; break; case 3: machine->directionB = value; break;
        }
    }
}

static uint8_t fetch(VCS *machine) { uint8_t value = vcsRead(machine, machine->programCounter); machine->programCounter++; return value; }
static uint16_t fetchWord(VCS *machine) { uint16_t low = fetch(machine); return low | (uint16_t)fetch(machine) << 8; }
static void idle(VCS *machine) { (void)vcsRead(machine, machine->programCounter); }
static void flags(VCS *machine, unsigned mask, unsigned value) { machine->status = (uint8_t)((machine->status & ~mask) | value); }
static void zeroNegative(VCS *machine, uint8_t value) { flags(machine, VCSZero | VCSNegative, (value ? 0 : VCSZero) | (value & VCSNegative)); }
static void push(VCS *machine, uint8_t value) { vcsWrite(machine, 0x100 | machine->stack, value); machine->stack--; }
static uint8_t pull(VCS *machine) { machine->stack++; return vcsRead(machine, 0x100 | machine->stack); }

enum { Immediate, ZeroPage, ZeroPageX, ZeroPageY, Absolute, AbsoluteX, AbsoluteY, IndirectX, IndirectY };
static uint16_t operand(VCS *machine, int mode, int writes) {
    uint16_t base, address;
    uint8_t low;
    switch (mode) {
    case Immediate: return machine->programCounter++;
    case ZeroPage: return fetch(machine);
    case ZeroPageX: case ZeroPageY:
        low = fetch(machine); (void)vcsRead(machine, low);
        return (uint8_t)(low + (mode == ZeroPageX ? machine->x : machine->y));
    case Absolute: return fetchWord(machine);
    case AbsoluteX: case AbsoluteY:
        base = fetchWord(machine); address = (uint16_t)(base + (mode == AbsoluteX ? machine->x : machine->y)); break;
    case IndirectX:
        low = fetch(machine); (void)vcsRead(machine, low); low += machine->x;
        base = vcsRead(machine, low); return base | (uint16_t)vcsRead(machine, (uint8_t)(low + 1)) << 8;
    default:
        low = fetch(machine); base = vcsRead(machine, low); base |= (uint16_t)vcsRead(machine, (uint8_t)(low + 1)) << 8;
        address = (uint16_t)(base + machine->y); break;
    }
    if (writes || (base & 0xFF00) != (address & 0xFF00)) (void)vcsRead(machine, (base & 0xFF00) | (address & 255));
    return address;
}

static void compare(VCS *machine, uint8_t left, uint8_t right) {
    flags(machine, VCSCarry, left >= right ? VCSCarry : 0);
    zeroNegative(machine, (uint8_t)(left - right));
}

static void add(VCS *machine, uint8_t value, int subtracts) {
    unsigned before = machine->accumulator, carry = machine->status & VCSCarry;
    unsigned result = before + (subtracts ? value ^ 255u : value) + carry;
    unsigned overflow = ((before ^ result) & (subtracts ? before ^ value : ~(before ^ value)) & 128) ? VCSOverflow : 0;
    zeroNegative(machine, (uint8_t)result);
    flags(machine, VCSCarry | VCSOverflow, (result > 255 ? VCSCarry : 0) | overflow);
    if (machine->status & VCSDecimal) {
        if (subtracts) {
            int low = (int)(before & 15) - (value & 15) - (int)(1 - carry);
            int high = (int)(before >> 4) - (value >> 4);
            if (low < 0) { low -= 6; high--; }
            if (high < 0) high -= 6;
            result = ((unsigned)high << 4) | ((unsigned)low & 15);
        } else {
            unsigned low = (before & 15) + (value & 15) + carry;
            if (low >= 10) low = ((low + 6) & 15) + 16;
            unsigned adjusted = (before & 240) + (value & 240) + low;
            flags(machine, VCSNegative | VCSOverflow, (adjusted & 128) | ((~(before ^ value) & (before ^ adjusted) & 128) ? VCSOverflow : 0));
            if (adjusted >= 160) adjusted += 96;
            flags(machine, VCSCarry, adjusted > 255 ? VCSCarry : 0);
            result = adjusted;
        }
    }
    machine->accumulator = (uint8_t)result;
}

static uint8_t shift(VCS *machine, uint8_t value, unsigned operation) {
    unsigned carry = machine->status & VCSCarry, outgoing;
    if (operation < 2) { outgoing = value >> 7; value = (uint8_t)((value << 1) | (operation == 1 ? carry : 0)); }
    else { outgoing = value & 1; value = (uint8_t)((value >> 1) | (operation == 3 ? carry << 7 : 0)); }
    flags(machine, VCSCarry, outgoing); zeroNegative(machine, value); return value;
}

void vcsStep(VCS *machine) {
    if (machine->stopped) return;
    uint16_t at = machine->programCounter;
    uint8_t opcode = fetch(machine), value;
    uint16_t address, target;
    unsigned operation = opcode >> 5, modeBits = (opcode >> 2) & 7;
    if ((opcode & 3) == 1 && opcode != 0x89) {
        static const int modes[] = { IndirectX, ZeroPage, Immediate, Absolute, IndirectY, ZeroPageX, AbsoluteY, AbsoluteX };
        address = operand(machine, modes[modeBits], operation == 4);
        if (operation == 4) { vcsWrite(machine, address, machine->accumulator); return; }
        value = vcsRead(machine, address);
        switch (operation) {
        case 0: machine->accumulator |= value; zeroNegative(machine, machine->accumulator); break;
        case 1: machine->accumulator &= value; zeroNegative(machine, machine->accumulator); break;
        case 2: machine->accumulator ^= value; zeroNegative(machine, machine->accumulator); break;
        case 3: add(machine, value, 0); break;
        case 5: machine->accumulator = value; zeroNegative(machine, value); break;
        case 6: compare(machine, machine->accumulator, value); break;
        case 7: add(machine, value, 1); break;
        }
        return;
    }
    if ((opcode & 0x1F) == 0x10) {
        static const unsigned masks[] = { VCSNegative, VCSOverflow, VCSCarry, VCSZero };
        int8_t distance = (int8_t)fetch(machine);
        if (!!(machine->status & masks[opcode >> 6]) == !!(opcode & 0x20)) {
            idle(machine); target = (uint16_t)(machine->programCounter + distance);
            if ((target & 0xFF00) != (machine->programCounter & 0xFF00))
                (void)vcsRead(machine, (machine->programCounter & 0xFF00) | (target & 255));
            machine->programCounter = target;
        }
        return;
    }
    if ((opcode & 3) == 2) {
        if (operation < 4 && modeBits == 2) {
            idle(machine); machine->accumulator = shift(machine, machine->accumulator, operation); return;
        }
        int mode = -1;
        if (modeBits == 1) mode = ZeroPage;
        if (modeBits == 3) mode = Absolute;
        if (modeBits == 5) mode = operation == 4 || operation == 5 ? ZeroPageY : ZeroPageX;
        if (modeBits == 7 && operation != 4) mode = operation == 5 ? AbsoluteY : AbsoluteX;
        if (modeBits == 0 && operation == 5) mode = Immediate;
        if (mode >= 0) {
            address = operand(machine, mode, operation != 5);
            if (operation == 4) { vcsWrite(machine, address, machine->x); return; }
            value = vcsRead(machine, address);
            if (operation == 5) { machine->x = value; zeroNegative(machine, value); return; }
            vcsWrite(machine, address, value);
            if (operation < 4) value = shift(machine, value, operation);
            else { value += operation == 6 ? -1 : 1; zeroNegative(machine, value); }
            vcsWrite(machine, address, value); return;
        }
    }
    switch (opcode) {
    case 0x00:
        (void)fetch(machine); push(machine, (uint8_t)(machine->programCounter >> 8)); push(machine, (uint8_t)machine->programCounter);
        push(machine, machine->status | VCSBreak | VCSUnused); machine->status |= VCSInterrupt;
        address = vcsRead(machine, 0xFFFE); machine->programCounter = address | (uint16_t)vcsRead(machine, 0xFFFF) << 8; return;
    case 0x20:
        value = fetch(machine); (void)vcsRead(machine, 0x100 | machine->stack);
        push(machine, (uint8_t)(machine->programCounter >> 8)); push(machine, (uint8_t)machine->programCounter);
        machine->programCounter = value | (uint16_t)fetch(machine) << 8; return;
    case 0x40:
        idle(machine); (void)vcsRead(machine, 0x100 | machine->stack); machine->status = (pull(machine) & ~VCSBreak) | VCSUnused;
        address = pull(machine); machine->programCounter = address | (uint16_t)pull(machine) << 8; return;
    case 0x60:
        idle(machine); (void)vcsRead(machine, 0x100 | machine->stack);
        address = pull(machine); address |= (uint16_t)pull(machine) << 8; (void)vcsRead(machine, address);
        machine->programCounter = (uint16_t)(address + 1); return;
    case 0x4C: machine->programCounter = fetchWord(machine); return;
    case 0x6C:
        address = fetchWord(machine); target = vcsRead(machine, address);
        machine->programCounter = target | (uint16_t)vcsRead(machine, (address & 0xFF00) | ((address + 1) & 255)) << 8; return;
    case 0x08: idle(machine); push(machine, machine->status | VCSBreak | VCSUnused); return;
    case 0x48: idle(machine); push(machine, machine->accumulator); return;
    case 0x28: case 0x68:
        idle(machine); (void)vcsRead(machine, 0x100 | machine->stack); value = pull(machine);
        if (opcode == 0x28) machine->status = (value & ~VCSBreak) | VCSUnused;
        else { machine->accumulator = value; zeroNegative(machine, value); } return;
    case 0x24: case 0x2C:
        value = vcsRead(machine, operand(machine, opcode == 0x24 ? ZeroPage : Absolute, 0));
        flags(machine, VCSNegative | VCSOverflow | VCSZero, (value & 192) | (machine->accumulator & value ? 0 : VCSZero)); return;
    case 0x84: case 0x94: case 0x8C:
        address = operand(machine, opcode == 0x84 ? ZeroPage : opcode == 0x94 ? ZeroPageX : Absolute, 1);
        vcsWrite(machine, address, machine->y); return;
    case 0xA0: case 0xA4: case 0xB4: case 0xAC: case 0xBC:
        address = operand(machine, opcode == 0xA0 ? Immediate : opcode == 0xA4 ? ZeroPage : opcode == 0xB4 ? ZeroPageX : opcode == 0xAC ? Absolute : AbsoluteX, 0);
        machine->y = vcsRead(machine, address); zeroNegative(machine, machine->y); return;
    case 0xC0: case 0xC4: case 0xCC: case 0xE0: case 0xE4: case 0xEC:
        address = operand(machine, (opcode & 15) == 0 ? Immediate : (opcode & 15) == 4 ? ZeroPage : Absolute, 0);
        compare(machine, opcode & 32 ? machine->x : machine->y, vcsRead(machine, address)); return;
    case 0x18: idle(machine); machine->status &= ~VCSCarry; return;
    case 0x38: idle(machine); machine->status |= VCSCarry; return;
    case 0x58: idle(machine); machine->status &= ~VCSInterrupt; return;
    case 0x78: idle(machine); machine->status |= VCSInterrupt; return;
    case 0xB8: idle(machine); machine->status &= ~VCSOverflow; return;
    case 0xD8: idle(machine); machine->status &= ~VCSDecimal; return;
    case 0xF8: idle(machine); machine->status |= VCSDecimal; return;
    case 0xAA: idle(machine); machine->x = machine->accumulator; zeroNegative(machine, machine->x); return;
    case 0xA8: idle(machine); machine->y = machine->accumulator; zeroNegative(machine, machine->y); return;
    case 0x8A: idle(machine); machine->accumulator = machine->x; zeroNegative(machine, machine->accumulator); return;
    case 0x98: idle(machine); machine->accumulator = machine->y; zeroNegative(machine, machine->accumulator); return;
    case 0xBA: idle(machine); machine->x = machine->stack; zeroNegative(machine, machine->x); return;
    case 0x9A: idle(machine); machine->stack = machine->x; return;
    case 0xCA: idle(machine); machine->x--; zeroNegative(machine, machine->x); return;
    case 0xE8: idle(machine); machine->x++; zeroNegative(machine, machine->x); return;
    case 0x88: idle(machine); machine->y--; zeroNegative(machine, machine->y); return;
    case 0xC8: idle(machine); machine->y++; zeroNegative(machine, machine->y); return;
    case 0xEA: idle(machine); return;
    default: machine->stopped = 1; machine->stoppedAt = at; machine->stoppedOpcode = opcode; return;
    }
}

void vcsReset(VCS *machine) {
    machine->cartridgeBank = machine->cartridgeSize == 8192 ? 1 : 0;
    machine->accumulator = machine->x = machine->y = machine->stack = 0;
    machine->status = VCSUnused | VCSInterrupt;
    machine->stopped = machine->waitsForSync = 0;
    machine->cycles = machine->horizontal = machine->line = machine->frames = 0;
    machine->timer = machine->timerFlag = 0;
    machine->timerInterval = machine->timerRemaining = 1024;
    machine->portA = machine->portB = machine->directionA = machine->directionB = machine->bus = 0;
    machine->joystick = machine->switches = 255;
    machine->chargedSince = 0;
    memset(machine->triggers, 128, sizeof machine->triggers);
    memset(machine->latchedTriggers, 128, sizeof machine->latchedTriggers);
    memset(machine->ram, 0, sizeof machine->ram);
    memset(machine->tia, 0, sizeof machine->tia);
    memset(machine->audio, 0, sizeof machine->audio);
    for (int channel = 0; channel < 2; channel++) {
        machine->audio[channel].polynomial4 = 15;
        machine->audio[channel].polynomial5 = 31;
        machine->audio[channel].polynomial9 = 511;
    }
    machine->audioClock = machine->sampleClock = machine->soundCount = 0;
    machine->sampleTotal = machine->sampleCycles = machine->soundFilter = 0;
    memset(machine->collisions, 0, sizeof machine->collisions);
    memset(machine->position, 0, sizeof machine->position);
    memset(machine->delayedPlayers, 0, sizeof machine->delayedPlayers);
    machine->delayedBall = 0;
    memset(machine->picture, 0, sizeof machine->picture);
    machine->programCounter = 0;
    idle(machine); idle(machine);
    for (int index = 0; index < 3; index++) { (void)vcsRead(machine, 0x100 | machine->stack); machine->stack--; }
    uint16_t low = vcsRead(machine, 0xFFFC);
    machine->programCounter = low | (uint16_t)vcsRead(machine, 0xFFFD) << 8;
}

int vcsLoad(VCS *machine, const uint8_t *cartridge, size_t size) {
    if (!cartridge || (size != 2048 && size != 4096 && size != 8192)) return 0;
    memcpy(machine->cartridge, cartridge, size);
    machine->cartridgeSize = (int)size;
    vcsReset(machine);
    return 1;
}

int vcsRunFrame(VCS *machine) {
    uint64_t end = machine->cycles + 262 * 76;
    unsigned frame = machine->frames;
    while (!machine->stopped && machine->cycles < end && machine->frames == frame) vcsStep(machine);
    return !machine->stopped;
}
