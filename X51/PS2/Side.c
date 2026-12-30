// What the IOP has around it: interrupts, timers, DMA, its end of the way to the main processor, and the controllers.
#include "Ps2.h"

// MARK: - Interrupts and timers

static void look(Ps2 *machine) { iopInterrupt(&machine->iop, machine->sideIsOn && machine->sideInterrupts & machine->sideMask); }
void sideInterrupt(Ps2 *machine, int number) { machine->sideInterrupts |= 1u << number; look(machine); }

static void count(Ps2 *machine, int number, uint64_t steps) {
    static const uint8_t lines[6] = { 4, 5, 6, 14, 15, 16 };
    Ps2Timer *timer = &machine->sideTimers[number];
    if (!steps) return;
    uint64_t limit = number < 3 ? 0x10000 : 0x100000000ull, compare = timer->compare ? timer->compare : limit, before = timer->count, after = before + steps;
    int isDue = 0;
    if (before < compare && after >= compare) {
        timer->mode |= 0x800; isDue |= timer->mode >> 4 & 1;
        if (timer->mode & 8) after = (after - compare) % compare;
    }
    if (after >= limit) { timer->mode |= 0x1000; isDue |= timer->mode >> 5 & 1; after %= limit; }
    timer->count = (uint32_t)after;
    if (!isDue || !(timer->mode & 0x400)) return;
    if (timer->mode & 0x80 && timer->mode & 0x40) timer->mode ^= 0x400; else if (!(timer->mode & 0x40)) timer->mode &= ~0x400u;
    sideInterrupt(machine, lines[number]);
}
static void runTimers(Ps2 *machine) {
    uint64_t passed = machine->iop.cycles - machine->sideTimersAt;
    machine->sideTimersAt = machine->iop.cycles;
    for (int number = 0; number < 6; number++) {
        Ps2Timer *timer = &machine->sideTimers[number];
        uint32_t divider = 1;
        if (timer->mode & 0x100 && (number == 1 || number == 3)) continue;      // by lines
        if (number == 0 && timer->mode & 0x100) divider = 3;
        if (number == 2 && timer->mode & 0x200) divider = 8;
        if (number >= 4) { static const uint16_t dividers[4] = { 1, 8, 16, 256 }; divider = dividers[timer->mode >> 13 & 3]; }
        timer->rest += passed;
        count(machine, number, timer->rest / divider);
        timer->rest %= divider;
    }
}
void sideLine(Ps2 *machine) { for (int number = 1; number < 4; number += 2) if (machine->sideTimers[number].mode & 0x100) count(machine, number, 1); }

// MARK: - DMA

static void lookAtDma(Ps2 *machine) {
    uint32_t first = machine->sideDmaStatus[0], second = machine->sideDmaStatus[1];
    int isDue = (first >> 15 & 1) || (first >> 23 & 1 && (first >> 24 & first >> 16 & 0x7F || second >> 24 & second >> 16 & 0x3F));
    machine->sideDmaStatus[0] = (first & 0x7FFFFFFF) | (uint32_t)isDue << 31;
    if (isDue && !(first >> 31)) sideInterrupt(machine, 3);
}
void sideDmaDone(Ps2 *machine, int channel) {
    machine->sideDma[channel].control &= ~0x01000000u;
    uint32_t bit = channel < 7 ? (uint32_t)channel : (uint32_t)channel - 7, which = channel >= 7;
    if (machine->sideDmaStatus[which] >> (16 + bit) & 1) machine->sideDmaStatus[which] |= 1u << (24 + bit);
    machine->sideDmaStatus[0] &= 0x7FFFFFFF;
    lookAtDma(machine);
}
static uint32_t wordAt(Ps2 *machine, uint32_t address) { uint32_t word; memcpy(&word, machine->iopRam + (address & (PS2_IOP_RAM - 4)), 4); return word; }

static void sendToMain(Ps2 *machine) { // each piece has a tag for both sides
    Ps2SideDma *channel = &machine->sideDma[9];
    for (int budget = 0; budget < 64; budget++) {
        if (!channel->left) {
            if (channel->isEnding) { channel->isEnding = 0; sideDmaDone(machine, 9); return; }
            if (machine->sif[0].count > 60) return;
            uint32_t head = wordAt(machine, channel->tag);
            channel->left = (wordAt(machine, channel->tag + 4) + 3) & 0xFFFFFC; channel->place = head & 0xFFFFFF; channel->isEnding = head >> 30 != 0;
            for (uint32_t index = 0; index < 4; index++) ps2QueuePut(&machine->sif[0], index < 2 ? wordAt(machine, channel->tag + 8 + index * 4) : 0);
            channel->tag += 16;
            continue;
        }
        if (!ps2QueuePut(&machine->sif[0], wordAt(machine, channel->place))) return;
        channel->place += 4; channel->left--;
    }
}
static void takeFromMain(Ps2 *machine) {
    Ps2SideDma *channel = &machine->sideDma[10];
    for (int budget = 0; budget < 64; budget++) {
        if (!channel->left) {
            if (channel->isEnding) { channel->isEnding = 0; sideDmaDone(machine, 10); return; }
            if (machine->sif[1].count < 4) return;
            uint32_t head = ps2QueueTake(&machine->sif[1]);
            channel->size = ps2QueueTake(&machine->sif[1]) & 0xFFFFFF;
            channel->left = (channel->size + 3) & ~3u;
            ps2QueueTake(&machine->sif[1]); ps2QueueTake(&machine->sif[1]);
            channel->place = head & 0xFFFFFF; channel->isEnding = head >> 30 != 0;
            continue;
        }
        if (!machine->sif[1].count) return;
        uint32_t word = ps2QueueTake(&machine->sif[1]);
        if (channel->size) { memcpy(machine->iopRam + (channel->place & (PS2_IOP_RAM - 4)), &word, 4); channel->place += 4; channel->size--; }
        channel->left--;
    }
}
static void runDma(Ps2 *machine) {
    for (int number = 0; number < 13; number++) {
        Ps2SideDma *channel = &machine->sideDma[number];
        if (!(channel->control >> 24 & 1)) continue;
        uint32_t words = (channel->size & 0xFFFF ? channel->size & 0xFFFF : 0x10000) * (channel->size >> 16 ? channel->size >> 16 : 1);
        uint8_t *memory = machine->iopRam + (channel->place & (PS2_IOP_RAM - 4));
        uint32_t most = (PS2_IOP_RAM - (channel->place & (PS2_IOP_RAM - 4))) / 4;
        switch (number) {
        case 3: // the disc drive, which starts it when a sector is there
            break;
        case 4: case 7: {
            int core = number == 7;
            if (!channel->left) channel->left = words * 2 + 1;       // in halfwords, and 1 so that the end is seen in the next slice
            if (channel->left == 1) { channel->left = 0; machine->spu.registers[(core * 0x400 + 0x344) >> 1] |= 0x80; sideDmaDone(machine, number); break; }
            uint32_t some = channel->left - 1 < most * 2 ? channel->left - 1 : most * 2;
            some = spuTransfer(&machine->spu, core, (uint16_t *)(void *)memory, some, channel->control & 1);
            channel->left -= some; channel->place += some * 2;
            break;
        }
        case 9: sendToMain(machine); break;
        case 10: takeFromMain(machine); break;
        case 11: {
            uint32_t bytes = words * 4, space = sizeof machine->sio.in - machine->sio.inCount;
            if (bytes > most * 4) bytes = most * 4;
            if (bytes > space) bytes = space;
            machine->sio.chunk = (channel->size & 0xFFFF) * 4;
            memcpy(machine->sio.in + machine->sio.inCount, memory, bytes);
            machine->sio.inCount += bytes;
            sideDmaDone(machine, number);
            break;
        }
        case 12:
            if (words > most) words = most;
            for (uint32_t index = 0; index < words * 4; index++) memory[index] = machine->sio.outAt < machine->sio.outCount ? machine->sio.out[machine->sio.outAt++] : 0;
            sideDmaDone(machine, number);
            break;
        case 6: // an empty list for the PlayStation's own graphics
            for (uint32_t place = channel->place, left = words; left; left--, place -= 4) { uint32_t link = left == 1 ? 0xFFFFFF : (place - 4) & 0x1FFFFF; memcpy(machine->iopRam + (place & (PS2_IOP_RAM - 4)), &link, 4); }
            sideDmaDone(machine, number);
            break;
        default: sideDmaDone(machine, number); break;       // nobody is there
        }
    }
}
static uint32_t *dmaRegister(Ps2 *machine, uint32_t address) {
    uint32_t place = address & 0xFFF, number = place < 0x100 ? (place - 0x80) >> 4 : 7 + ((place - 0x500) >> 4);
    Ps2SideDma *channel = &machine->sideDma[number];
    switch (place & 12) { case 0: return &channel->place; case 4: return &channel->size; case 8: return &channel->control; }
    return &channel->tag;
}

// MARK: - Controllers

static void answerPad(Ps2 *machine, int port, const uint8_t *in, uint32_t count, uint8_t *out) {
    const Ps2Pad *pad = &machine->pads[port];
    uint8_t command = count > 1 ? in[1] : 0, first = count > 3 ? in[3] : 0;
    int isConfiguring = machine->padStates[port].isConfiguring, isAnalog = machine->padStates[port].isAnalog, hasPressure = machine->padStates[port].hasPressure;
    uint8_t answer[21] = { 0xFF, isConfiguring ? 0xF3 : !isAnalog ? 0x41 : hasPressure ? 0x79 : 0x73, 0x5A };
#define ANSWER(...) do { static const uint8_t bytes[6] = { __VA_ARGS__ }; memcpy(answer + 3, bytes, 6); } while (0)
    if (command == 0x42 || (command == 0x43 && !isConfiguring)) {
        uint16_t buttons = (uint16_t)~pad->buttons;
        answer[3] = (uint8_t)buttons; answer[4] = (uint8_t)(buttons >> 8);
        answer[5] = pad->rightX; answer[6] = pad->rightY; answer[7] = pad->leftX; answer[8] = pad->leftY;
        static const uint16_t pressed[12] = { Ps2Right, Ps2Left, Ps2Up, Ps2Down, Ps2Triangle, Ps2Circle, Ps2Cross, Ps2Square, Ps2L1, Ps2R1, Ps2L2, Ps2R2 };
        for (int index = 0; index < 12; index++) answer[9 + index] = pad->buttons & pressed[index] ? 255 : 0;
        if (!isAnalog && !isConfiguring) memset(answer + 5, 0, 16);
    }
    if (command == 0x43) machine->padStates[port].isConfiguring = first == 1;
    else if (isConfiguring) switch (command) {
    case 0x40: ANSWER(0, 0, 2, 0, 0, 0x5A); break;
    case 0x41: if (isAnalog) ANSWER(0xFF, 0xFF, 3, 0, 0, 0x5A); else ANSWER(0, 0, 0, 0, 0, 0); break;
    case 0x44: machine->padStates[port].isAnalog = first == 1; machine->padStates[port].hasPressure = 0; machine->padStates[port].isLocked = count > 4 && in[4] == 3; ANSWER(0, 0, 0, 0, 0, 0); break;
    case 0x45: ANSWER(3, 2, 0, 2, 1, 0); answer[5] = (uint8_t)isAnalog; break;
    case 0x46: if (first) ANSWER(0, 0, 1, 1, 1, 0x14); else ANSWER(0, 0, 1, 2, 0, 0x0A); break;
    case 0x47: ANSWER(0, 0, 2, 0, 1, 0); break;
    case 0x4C: if (first) ANSWER(0, 0, 0, 7, 0, 0); else ANSWER(0, 0, 0, 4, 0, 0); break;
    case 0x4D: for (uint32_t index = 0; index < 6; index++) { answer[3 + index] = machine->padStates[port].motors[index]; if (3 + index < count) machine->padStates[port].motors[index] = in[3 + index]; } break;
    case 0x4F: machine->padStates[port].hasPressure = count > 5 && in[5] & 2; ANSWER(0, 0, 0, 0, 0, 0x5A); break;
    }
    memcpy(out, answer, count < sizeof answer ? count : sizeof answer);
}
static void talk(Ps2 *machine) { // all orders one after the other
    uint32_t from = 0, isMissing = 0;
    machine->sio.outCount = machine->sio.outAt = 0;
    memset(machine->sio.out, 0, sizeof machine->sio.out);
    for (int number = 0; number < 16 && machine->sio.orders[number]; number++) {
        uint32_t order = machine->sio.orders[number], port = order & 3, size = order >> 8 & 0x1FF, answered = order >> 18 & 0x1FF, room = machine->sio.chunk ? machine->sio.chunk : answered;
        if (from + size > sizeof machine->sio.in || machine->sio.outCount + room > sizeof machine->sio.out) break;
        const uint8_t *in = machine->sio.in + from;
        uint8_t *out = machine->sio.out + machine->sio.outCount;
        if (port < 2 && size && in[0] == 1 && machine->pads[port].isThere) answerPad(machine, (int)port, in, size, out); else if (port == 2 && machine->hasCard && size && size <= room && in[0] == 0x81) cardAnswer(machine, in, size, out); else { isMissing |= 1u << port; memset(out, 0xFF, answered < room ? answered : room); }
        from += machine->sio.chunk ? machine->sio.chunk : size; machine->sio.outCount += room;
    }
    machine->sio.answers[0] = 0x1100 | (isMissing & 3) << 16 | (isMissing ? 0xC000 : 0); machine->sio.answers[1] = 0xF; machine->sio.answers[2] = 0;     // from bit 16 on: at which port nobody has answered
    machine->sio.inCount = machine->sio.chunk = 0;
    machine->sio.state |= 1;
    sideInterrupt(machine, 17);
}
static uint32_t readSio(Ps2 *machine, uint32_t place) {
    if (place < 0x40) return machine->sio.orders[place >> 2];
    if (place < 0x60) return machine->sio.ways[(place - 0x40) >> 2];
    switch (place) {
    case 0x64: return machine->sio.outAt < machine->sio.outCount ? machine->sio.out[machine->sio.outAt++] : 0;
    case 0x68: return machine->sio.control;
    case 0x6C: return machine->sio.answers[0];
    case 0x70: return machine->sio.answers[1];
    case 0x74: return machine->sio.answers[2];
    case 0x80: return machine->sio.state;
    }
    return 0;
}
static void writeSio(Ps2 *machine, uint32_t place, uint32_t value) {
    if (place < 0x40) machine->sio.orders[place >> 2] = value;
    else if (place < 0x60) machine->sio.ways[(place - 0x40) >> 2] = value;
    else if (place == 0x60) { if (machine->sio.inCount < sizeof machine->sio.in) machine->sio.in[machine->sio.inCount++] = (uint8_t)value; }
    else if (place == 0x68) { machine->sio.control = value & ~0xDu; if (value & 0xC) machine->sio.inCount = machine->sio.outCount = machine->sio.outAt = machine->sio.chunk = 0; if (value & 1) talk(machine); }
    else if (place == 0x80) machine->sio.state &= ~value;
}

// MARK: - Its registers

const uint8_t *sideProgram(void *board, uint32_t address) {
    Ps2 *machine = board;
    if (address >= 0x1FC00000) return machine->rom + (address & 0x3F0000);
    if (address >= 0x1E000000 && address < 0x1E800000 && machine->moreRoms[address >> 22 & 1]) return machine->moreRoms[address >> 22 & 1] + (address & 0x3F0000);
    return NULL;
}
static uint32_t readSide(Ps2 *machine, uint32_t address) { // a word, but where there are only halves or bytes
    if (address >= 0x1F801080 && address < 0x1F8010F0) return *dmaRegister(machine, address);
    if (address >= 0x1F801500 && address < 0x1F801560) return *dmaRegister(machine, address);
    if ((address >= 0x1F801100 && address < 0x1F801130) || (address >= 0x1F801480 && address < 0x1F8014B0)) {
        Ps2Timer *timer = &machine->sideTimers[(address >> 4 & 3) + (address & 0x400 ? 3 : 0)];
        runTimers(machine);
        switch (address & 12) { case 0: return timer->count; case 4: { uint32_t mode = timer->mode; timer->mode &= ~0x1800u; return mode; } case 8: return timer->compare; }
        return 0;
    }
    if (address >= 0x1F808200 && address < 0x1F808284) return readSio(machine, address - 0x1F808200);
    switch (address) {
    case 0x1A000004: return 0x10000;    // whoever starts the picture's clock is ready
    case 0x1D000000: return machine->mainMessage;
    case 0x1D000010: return machine->sideMessage;
    case 0x1D000020: return machine->mainFlags;
    case 0x1D000030: return machine->sideFlags;
    case 0x1D000040: return machine->sifControl | 0xF0000002;
    case 0x1D000060: return 0;
    case 0x1F801070: return machine->sideInterrupts;
    case 0x1F801074: return machine->sideMask;
    case 0x1F801078: { uint32_t wasOn = machine->sideIsOn; machine->sideIsOn = 0; look(machine); return wasOn; }
    case 0x1F8010F0: return machine->sideDmaPriority[0];
    case 0x1F8010F4: return machine->sideDmaStatus[0];
    case 0x1F801570: return machine->sideDmaPriority[1];
    case 0x1F801574: return machine->sideDmaStatus[1];
    case 0x1F801578: return machine->sideDmaOn;
    case 0x1F801814: return 0x1FFFFFFF;
    }
    if (address >= 0x1F801600 && address < 0x1F801660) switch (address & 0xFF) { // USB, an OHCI: two sockets with nothing in them
        case 0x00: return 0x10;
        case 0x08: case 0x0C: case 0x50: case 0x54: case 0x58: return 0;
        case 0x14: return machine->sideRegisters[0x610 >> 2];
        case 0x3C: return (uint32_t)(machine->iop.cycles / (PS2_CLOCK / 8 / 1000)) & 0xFFFF;
        case 0x48: return 0x02000202;
    }
    if (address >= 0x1F801000 && address < 0x1F803000) return address == 0x1F801450 ? machine->sideRegisters[(address - 0x1F801000) >> 2] & ~8u : machine->sideRegisters[(address - 0x1F801000) >> 2];
    return 0;           // nothing is plugged in, and nothing at the FireWire
}
static void writeSide(Ps2 *machine, uint32_t address, uint32_t value) {
    if ((address >= 0x1F801080 && address < 0x1F8010F0) || (address >= 0x1F801500 && address < 0x1F801560)) {
        uint32_t *to = dmaRegister(machine, address);
        *to = value;
        if ((address & 12) == 8 && value >> 24 & 1) {
            int number = (int)(address < 0x1F801100 ? (address - 0x1F801080) >> 4 : 7 + ((address - 0x1F801500) >> 4));
            machine->sideDma[number].left = 0; machine->sideDma[number].isEnding = 0;
            if (number == 4 || number == 7) machine->spu.registers[((number == 7) * 0x400 + 0x344) >> 1] &= (uint16_t)~0x80;
        }
        return;
    }
    if ((address >= 0x1F801100 && address < 0x1F801130) || (address >= 0x1F801480 && address < 0x1F8014B0)) {
        int number = (int)(address >> 4 & 3) + (address & 0x400 ? 3 : 0);
        Ps2Timer *timer = &machine->sideTimers[number];
        runTimers(machine);
        switch (address & 12) {
        case 0: timer->count = number < 3 ? value & 0xFFFF : value; break;
        case 4: timer->mode = (value & 0xE3FF) | 0x400; timer->count = 0; timer->rest = 0; break;
        case 8: timer->compare = number < 3 ? value & 0xFFFF : value; if (!(timer->mode & 0x80)) timer->mode |= 0x400; break;
        }
        return;
    }
    if (address >= 0x1F808200 && address < 0x1F808284) { writeSio(machine, address - 0x1F808200, value); return; }
    switch (address) {
    case 0x1D000010: machine->sideMessage = value; return;
    case 0x1D000020: machine->mainFlags &= ~value; return;
    case 0x1D000030: machine->sideFlags |= value; return;
    case 0x1D000040: {
        uint32_t bits = value & 0xF0;
        if (value & 0xA0) machine->sifControl = (machine->sifControl & ~0xF000u) | 0x2000;
        machine->sifControl = machine->sifControl & bits ? machine->sifControl & ~bits : machine->sifControl | bits;
        return;
    }
    case 0x1F801070: machine->sideInterrupts &= value; look(machine); return;
    case 0x1F801074: machine->sideMask = value; look(machine); return;
    case 0x1F801078: machine->sideIsOn = value & 1; look(machine); return;
    case 0x1F8010F0: machine->sideDmaPriority[0] = value; return;
    case 0x1F8010F4: machine->sideDmaStatus[0] = (machine->sideDmaStatus[0] & 0x80000000u) | (value & 0xFFFFFF) | (machine->sideDmaStatus[0] & ~value & 0x7F000000); lookAtDma(machine); return;
    case 0x1F801570: machine->sideDmaPriority[1] = value; return;
    case 0x1F801574: machine->sideDmaStatus[1] = (value & 0xFFFFFF) | (machine->sideDmaStatus[1] & ~value & 0x7F000000); lookAtDma(machine); return;
    case 0x1F801578: machine->sideDmaOn = value; return;
    }
    if (address == 0x1F801610 || address == 0x1F801614) { // which interrupts are wanted, and no longer
        uint32_t *wanted = &machine->sideRegisters[0x610 >> 2];
        *wanted = address == 0x1F801610 ? *wanted | value : *wanted & ~value;
        return;
    }
    if (address >= 0x1F801000 && address < 0x1F803000) machine->sideRegisters[(address - 0x1F801000) >> 2] = value;
}
uint32_t sideRead(void *board, uint32_t address, int size) {
    Ps2 *machine = board;
    uint32_t value = 0;
    if (address >= 0x1FC00000 && address < 0x20000000) { memcpy(&value, machine->rom + (address & (PS2_ROM - 1)), (size_t)size); return value; }
    if (address >= 0x1F800000 && address < 0x1F800400) { memcpy(&value, machine->scratchSide + (address & 1023), (size_t)size); return value; }
    if (address >= 0x1E000000 && address < 0x1E800000) { const uint8_t *page = sideProgram(machine, address); if (page) memcpy(&value, page + (address & 0xFFFF), (size_t)size); return value; }
    if (address >= 0x1F402000 && address < 0x1F402100) return driveRead(machine, address);
    if (address >= 0x1F900000 && address < 0x1F900800) { value = spuRead(&machine->spu, address); return size == 4 ? value | (uint32_t)spuRead(&machine->spu, address + 2) << 16 : value; }
    value = readSide(machine, address & ~3u);
    return size == 4 ? value : value >> (address & 3) * 8 & (size == 1 ? 0xFF : 0xFFFF);
}
void sideWrite(void *board, uint32_t address, uint32_t value, int size) {
    Ps2 *machine = board;
    if (address >= 0x1F800000 && address < 0x1F800400) { memcpy(machine->scratchSide + (address & 1023), &value, (size_t)size); return; }
    if (address >= 0x1F402000 && address < 0x1F402100) { driveWrite(machine, address, (uint8_t)value); return; }
    if (address >= 0x1F900000 && address < 0x1F900800) { spuWrite(&machine->spu, address, (uint16_t)value); if (size == 4) spuWrite(&machine->spu, address + 2, (uint16_t)(value >> 16)); return; }
    if (size < 4 && address != 0x1F808260) { // a part of a register keeps the others
        uint32_t shift = (address & 3) * 8, mask = (size == 1 ? 0xFFu : 0xFFFFu) << shift, whole = 0;
        address &= ~3u; value = value << shift & mask;
        int isClearing = address == 0x1F8010F4 || address == 0x1F801574;
        if (isClearing) whole = readSide(machine, address) & 0xFFFFFF;
        else if (address == 0x1F801070) whole = 0xFFFFFFFF;
        else if (address != 0x1F801078 && address < 0x1F808000 && address >= 0x1F801000 && !((address & 0xF80) == 0x100 && (address & 12) == 4)) whole = readSide(machine, address);
        value |= whole & ~mask;
    }
    writeSide(machine, address & ~3u, value);
}

void sideReset(Ps2 *machine) {
    machine->sideInterrupts = machine->sideMask = machine->sideIsOn = machine->sideDmaOn = 0;
    memset(machine->sideDmaPriority, 0, sizeof machine->sideDmaPriority); memset(machine->sideDmaStatus, 0, sizeof machine->sideDmaStatus); memset(machine->sideDma, 0, sizeof machine->sideDma);
    memset(machine->sideTimers, 0, sizeof machine->sideTimers); machine->sideTimersAt = 0;
    memset(machine->sideRegisters, 0, sizeof machine->sideRegisters); memset(machine->scratchSide, 0, sizeof machine->scratchSide);
    memset(&machine->sio, 0, sizeof machine->sio); memset(machine->padStates, 0, sizeof machine->padStates);
    machine->cardState.at = 0; machine->cardState.ending = 0x55;
}
#define SAMPLE_CYCLES (PS2_CLOCK / 8 / SPU_RATE)
void sideRun(Ps2 *machine) {
    runTimers(machine);
    runDma(machine);
    driveRun(machine);
    while (machine->spu.heardAt + SAMPLE_CYCLES <= machine->iop.cycles) { spuStep(&machine->spu); machine->spu.heardAt += SAMPLE_CYCLES; }
    if (machine->spu.hasInterrupt) { machine->spu.hasInterrupt = 0; sideInterrupt(machine, 9); }
}
