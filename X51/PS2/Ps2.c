#include <stdio.h>
#include <stdlib.h>
#include "Ps2.h"

void ps2Unknown(Ps2 *machine, uint32_t address) { machine->unknownCount++; machine->unknownAddress = address; }

// MARK: - Interrupts and timers

void ps2LookAtInterrupts(Ps2 *machine) {
    eeInterrupt(&machine->ee, 0, (machine->interrupts & machine->interruptMask) != 0);
    eeInterrupt(&machine->ee, 1, (machine->dmaStatus & machine->dmaStatus >> 16 & 0x63FF) != 0 || machine->dmaStatus >> 15 & 1);
}
void ps2Interrupt(Ps2 *machine, int number) { machine->interrupts |= 1u << number; ps2LookAtInterrupts(machine); }
static void settleUnit(void *board) { gsFinish(&((Ps2 *)board)->gs); }
static void drawingInterrupt(void *board) { ps2Interrupt(board, 0); }

static void countOn(Ps2 *machine, int number, uint32_t steps) {
    Ps2Timer *timer = &machine->timers[number];
    if (!(timer->mode & 0x80) || !steps) return;
    uint32_t before = timer->count, after = before + steps, compare = timer->compare ? timer->compare : 0x10000;
    if (before < compare && after >= compare) {
        if (timer->mode & 0x100) { if (!(timer->mode & 0x400)) ps2Interrupt(machine, 9 + number); timer->mode |= 0x400; }
        if (timer->mode & 0x40) { timer->count = (after - compare) % compare; return; }
    }
    if (after >= 0x10000) {
        if (timer->mode & 0x200) { if (!(timer->mode & 0x800)) ps2Interrupt(machine, 9 + number); timer->mode |= 0x800; }
        after &= 0xFFFF;
    }
    timer->count = after;
}
static void runTimers(Ps2 *machine) {
    static const uint8_t shifts[4] = { 1, 5, 9, 0 };
    uint64_t passed = machine->ee.cycles - machine->timersAt;
    machine->timersAt = machine->ee.cycles;
    for (int number = 0; number < 4; number++) {
        Ps2Timer *timer = &machine->timers[number];
        uint32_t shift = shifts[timer->mode & 3];
        if (!shift || !(timer->mode & 0x80)) continue;
        timer->rest += passed;
        countOn(machine, number, (uint32_t)(timer->rest >> shift));
        timer->rest &= (1u << shift) - 1;
    }
}
static uint32_t readTimer(Ps2 *machine, uint32_t address) {
    Ps2Timer *timer = &machine->timers[address >> 11 & 3];
    runTimers(machine);
    switch (address >> 4 & 15) { case 0: return timer->count; case 1: return timer->mode; case 2: return timer->compare; case 3: return timer->hold; }
    return 0;
}
static void writeTimer(Ps2 *machine, uint32_t address, uint32_t value) {
    Ps2Timer *timer = &machine->timers[address >> 11 & 3];
    runTimers(machine);
    switch (address >> 4 & 15) {
    case 0: timer->count = value & 0xFFFF; timer->rest = 0; break;
    case 1: timer->mode = (value & 0x3FF) | (timer->mode & 0xC00 & ~value); break;
    case 2: timer->compare = value & 0xFFFF; break;
    case 3: timer->hold = value & 0xFFFF; break;
    }
}

// MARK: - The main processor's registers

static uint32_t readWord(Ps2 *machine, uint32_t address) {
    if (address < 0x10002000) return readTimer(machine, address);
    if (address < 0x10003000) return (uint32_t)ipuRead(&machine->ipu, address);
    if (address < 0x10003800) switch (address) {
        case 0x10003010: return machine->gifMode;
        case 0x10003020: return (machine->gifMode & 1) | (uint32_t)machine->isGifMasked << 1 | (machine->gifMode & 4) | (machine->gifActive ? 1u << 9 | (uint32_t)machine->gifActive << 10 : 0) | (uint32_t)(machine->gs.bus & 1) << 12 | (machine->dma[2].control & 0x100 && machine->isGifMasked ? 16u << 24 : 0);
        default: return 0;
    }
    if (address < 0x10004000) return ps2VifRead(machine, address);
    if (address >= 0x10008000 && address < 0x1000F000) return ps2DmaRead(machine, address);
    switch (address) {
    case 0x1000F000: return machine->interrupts;
    case 0x1000F010: return machine->interruptMask;
    case 0x1000F130: return 0;
    case 0x1000F200: return machine->mainMessage;
    case 0x1000F210: return machine->sideMessage;
    case 0x1000F220: return machine->mainFlags;
    case 0x1000F230: return machine->sideFlags;
    case 0x1000F240: return machine->sifControl | 0xF0000102;
    case 0x1000F260: return 0;
    case 0x1000F400: case 0x1000F410: case 0x1000F430: case 0x1000F480: return 0;
    case 0x1000F440:
        if (!(machine->memorySetup >> 6 & 15)) switch (machine->memorySetup >> 16 & 0xFFF) {
            case 0x21: if (machine->memoryDevices < 2) { machine->memoryDevices++; return 0x1F; } return 0;
            case 0x23: return 0x0D0D;
            case 0x24: return 0x0090;
            case 0x40: return machine->memorySetup & 0x1F;
        }
        return 0;
    case 0x1000F520: case 0x1000F590: return machine->dmaHeld;
    }
    ps2Unknown(machine, address);
    return 0;
}
static void writeWord(Ps2 *machine, uint32_t address, uint32_t value) {
    if (address < 0x10002000) { writeTimer(machine, address, value); return; }
    if (address < 0x10003000) { if (ipuWrite(&machine->ipu, address, value)) ps2Interrupt(machine, 8); return; }
    if (address < 0x10003800) {
        if (address == 0x10003000) { machine->gifControl = value & 8; if (value & 1) { memset(machine->gif, 0, sizeof machine->gif); machine->gifActive = 0; } }
        else if (address == 0x10003010) machine->gifMode = value & 5;
        return;
    }
    if (address < 0x10004000) { ps2VifWrite(machine, address, value); return; }
    if (address >= 0x10008000 && address < 0x1000F000) { ps2DmaWrite(machine, address, value); return; }
    switch (address) {
    case 0x1000F000: machine->interrupts &= ~value; ps2LookAtInterrupts(machine); return;
    case 0x1000F010: machine->interruptMask ^= value & 0x7FFF; ps2LookAtInterrupts(machine); return;
    case 0x1000F180: if (machine->said) machine->said(machine->context, (char)value); return;
    case 0x1000F200: machine->mainMessage = value; return;
    case 0x1000F220: machine->mainFlags |= value; return;
    case 0x1000F230: machine->sideFlags &= ~value; return;
    case 0x1000F240: machine->sifControl = (machine->sifControl & ~0x100u) | (value & 0x100); return;
    case 0x1000F430:
        if ((value >> 16 & 0xFFF) == 0x21 && (value >> 6 & 15) == 1 && !(machine->memoryAnswer >> 7 & 1)) machine->memoryDevices = 0;
        machine->memorySetup = value & 0x7FFFFFFF;
        return;
    case 0x1000F440: machine->memoryAnswer = value; return;
    case 0x1000F590: machine->dmaHeld = value; return;
    case 0x1000F100: case 0x1000F110: case 0x1000F120: case 0x1000F130: case 0x1000F140: case 0x1000F150: case 0x1000F210: case 0x1000F260:
    case 0x1000F400: case 0x1000F410: case 0x1000F420: case 0x1000F450: case 0x1000F460: case 0x1000F470: case 0x1000F480: case 0x1000F490: case 0x1000F500: case 0x1000F510: return;
    }
    ps2Unknown(machine, address);
}
// Only those with 128 bits, and what the IOP has: its registers lie at 1F801000 for both.
static uint8_t *otherPlace(Ps2 *machine, uint32_t address) {
    if (address >= 0x11000000 && address < 0x11010000) {
        uint32_t place = address & 0xFFFF;
        if (place >= 0x8000) { gsFinish(&machine->gs); machine->vu[1].isNewProgram = 1; }      // the larger unit may be behind; and it may be its program
        return machine->vuMemory + (place < 0x4000 ? place & 0xFFF : place < 0x8000 ? 0x1000 + (place & 0xFFF) : place - 0x6000);
    }
    return NULL;
}
static uint32_t physical(uint32_t address) { return address >= 0x20000000 && address < 0x40000000 ? address & 0x1FFFFFF : address & 0x1FFFFFFF; }

static Quad readBoard(void *board, uint32_t address, int size) {
    Ps2 *machine = board;
    Quad value = { { 0, 0 } };
    address = physical(address);
    uint8_t *place = otherPlace(machine, address);
    if (place) { memcpy(&value, place, (size_t)size); return value; }
    if (address >= 0x10000000 && address < 0x10010000) {
        if (address >= 0x10004000 && address < 0x10008000) { if ((address & 0xF000) == 0x5000 && machine->gs.bus & 1) gsDownload(&machine->gs, value.b, 16); else if ((address & 0xF010) == 0x7000) { int isDone; ipuTake(&machine->ipu, value.b, 1, &isDone); if (isDone) ps2Interrupt(machine, 8); } return value; }
        if (address >= 0x10002000 && address < 0x10003000 && size == 8) { value.d[0] = ipuRead(&machine->ipu, address); return value; }
        value.w[0] = readWord(machine, address & ~3u);
        if (size < 4) value.w[0] >>= (address & 3) * 8;
    } else if (address >= 0x12000000 && address < 0x12002000) value.d[0] = gsReadControl(&machine->gs, address & 0x1FF0) >> (address & 7) * 8;
    else if (address >= 0x1A000000 && address < 0x1FC00000 && size <= 4) value.w[0] = address >= 0x1F800000 || address < 0x1E000000 ? sideRead(machine, address, size) : 0;
    else if (address < 0x1E000000 || address >= 0x1F800000) ps2Unknown(machine, address);
    return value;
}
static void writeBoard(void *board, uint32_t address, const Quad *value, int size) {
    Ps2 *machine = board;
    address = physical(address);
    uint8_t *place = otherPlace(machine, address);
    if (place) { memcpy(place, value, (size_t)size); return; }
    if (address >= 0x10000000 && address < 0x10010000) {
        if (address >= 0x10004000 && address < 0x10008000 && size == 16) {
            if (address < 0x10006000) ps2Vif(machine, address >> 12 & 1, value->w, 4); else if (address < 0x10007000) ps2Gif(machine, 3, value->b, 1); else { int isDone; ipuPut(&machine->ipu, value->b, 1, &isDone); if (isDone) ps2Interrupt(machine, 8); }
            return;
        }
        if (size < 4) { // a part of a register; none of those that change with every write is written so
            uint32_t shift = (address & 3) * 8, mask = size == 1 ? 0xFFu : 0xFFFFu, whole = address >= 0x10008000 && address < 0x1000F000 && (address & 0xF000) != 0xE000 ? readWord(machine, address & ~3u) : 0;
            writeWord(machine, address & ~3u, (whole & ~(mask << shift)) | (value->w[0] & mask) << shift);
        } else writeWord(machine, address & ~3u, value->w[0]);
    } else if (address >= 0x12000000 && address < 0x12002000) {
        uint64_t whole = value->d[0];
        if (size == 4 && (address & 0x1000) == 0) { uint64_t old = gsReadControl(&machine->gs, address & 0x1FF0); whole = address & 4 ? (old & 0xFFFFFFFF) | whole << 32 : (old & 0xFFFFFFFF00000000ull) | (uint32_t)whole; }
        gsWriteControl(&machine->gs, address & 0x1FF0, whole);
    } else if (address >= 0x1A000000 && address < 0x1FC00000 && size <= 4) sideWrite(machine, address, value->w[0], size);
    else ps2Unknown(machine, address);
}
static int dmaIsDone(void *board) { Ps2 *machine = board; return (~machine->dmaPriority | machine->dmaStatus) % 1024 == 1023; }
static void startSmallVu(void *board, uint32_t place) { // it has ended before the main processor goes on
    Ps2 *machine = board;
    vuStart(&machine->vu[0], place & 0x1FF);
    if (vuRun(&machine->vu[0], 4000000)) { machine->vu[0].isRunning = 0; ps2Unknown(machine, 0x11000000); }
}

// MARK: - Programs

static uint32_t wordAt(const uint8_t *bytes) { return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }
int ps2SetProgram(Ps2 *machine, const uint8_t *bytes, size_t size, char *problem, size_t room) {
    if (size < 52 || memcmp(bytes, "\177ELF\1\1", 6) || (bytes[18] | bytes[19] << 8) != 8) { snprintf(problem, room, "It is no program for a PlayStation 2."); return 0; }
    uint32_t table = wordAt(bytes + 28), count = bytes[44] | (uint32_t)bytes[45] << 8;
    for (uint32_t index = 0; index < count; index++) {
        if ((uint64_t)table + (index + 1) * 32 > size) { snprintf(problem, room, "The program is not whole."); return 0; }
        const uint8_t *part = bytes + table + index * 32;
        if (wordAt(part) != 1) continue;
        if ((uint64_t)wordAt(part + 4) + wordAt(part + 16) > size || (uint64_t)(wordAt(part + 8) & 0x1FFFFFFF) + wordAt(part + 20) > PS2_RAM || wordAt(part + 16) > wordAt(part + 20)) { snprintf(problem, room, "The program is not whole."); return 0; }
    }
    machine->program = bytes; machine->programSize = size;
    return 1;
}
// The kernel has everything ready and begins EELOAD, which would bring the browser. In its place comes what is wanted.
#define LOADER 0x82000u
static void startWanted(void *board) {
    static const char browser[] = "rom0:OSDSYS";
    Ps2 *machine = board;
    if (machine->hasStarted) return;
    machine->hasStarted = 1;
    if (machine->program) {
        const uint8_t *bytes = machine->program;
        uint32_t table = wordAt(bytes + 28), count = bytes[44] | (uint32_t)bytes[45] << 8;
        for (uint32_t index = 0; index < count; index++) {
            const uint8_t *part = bytes + table + index * 32;
            uint32_t to = wordAt(part + 8) & 0x1FFFFFFF;
            if (wordAt(part) != 1) continue;
            memset(machine->ram + to, 0, wordAt(part + 20));
            memcpy(machine->ram + to, bytes + wordAt(part + 4), wordAt(part + 16));
        }
        machine->ee.pc = wordAt(bytes + 24); machine->ee.next = machine->ee.pc + 4;
    } else if (machine->startsDisc && machine->disc) {
        char name[64];
        if (!ps2DiscProgram(machine->disc, name, sizeof name)) return;
        for (uint32_t place = LOADER; place < 0x100000 - sizeof name; place++) if (!memcmp(machine->ram + place, browser, sizeof browser - 1)) strcpy((char *)machine->ram + place, name);
    }
}

// MARK: - The machine

static void mapMemory(Ps2 *machine) {
    memset(machine->reads, 0, sizeof machine->reads); memset(machine->writes, 0, sizeof machine->writes);
    static const uint32_t views[] = { 0, 0x20000000, 0x30000000, 0x80000000, 0xA0000000 };
    for (int view = 0; view < 5; view++) for (uint32_t page = 0; page < PS2_RAM >> 16; page++) machine->reads[(views[view] >> 16) + page] = machine->writes[(views[view] >> 16) + page] = machine->ram + (page << 16);
    for (uint32_t view = 0; view < 3; view++) {
        uint32_t base = view == 0 ? 0 : view == 1 ? 0x8000 : 0xA000;
        for (uint32_t page = 0; page < PS2_ROM >> 16; page++) {
            machine->reads[base + 0x1FC0 + page] = machine->rom + (page << 16);
            for (uint32_t number = 0; number < 2; number++) if (machine->moreRoms[number]) machine->reads[base + 0x1E00 + number * 0x40 + page] = machine->moreRoms[number] + (page << 16);
        }
        for (uint32_t page = 0; page < PS2_IOP_RAM >> 16; page++) machine->reads[base + 0x1C00 + page] = machine->writes[base + 0x1C00 + page] = machine->iopRam + (page << 16);
    }
    machine->reads[0x7000] = machine->writes[0x7000] = machine->scratch;
    machine->reads[0xFFFF] = machine->writes[0xFFFF] = machine->ram + 0x70000;         // the kernel's stack: the last 32 KB are those at 78000
}
Ps2 *ps2Open(void) {
    Ps2 *machine = calloc(1, sizeof *machine);
    if (!machine) return NULL;
    machine->ram = calloc(1, PS2_RAM); machine->iopRam = calloc(1, PS2_IOP_RAM); machine->rom = calloc(1, PS2_ROM); machine->scratch = calloc(1, 65536); machine->vuMemory = calloc(1, 0xA000); machine->card = malloc(PS2_CARD);
    if (!machine->ram || !machine->iopRam || !machine->rom || !machine->scratch || !machine->vuMemory || !machine->card || !gsOpen(&machine->gs) || !spuOpen(&machine->spu)) { ps2Close(machine); return NULL; }
    ps2CardFormat(machine->card);
    machine->gs.interrupt = drawingInterrupt; machine->gs.board = machine; machine->gs.unit = ps2UnitWords;
    machine->ee.reads = machine->reads; machine->ee.writes = machine->writes; machine->ee.board = machine;
    machine->ee.read = readBoard; machine->ee.write = writeBoard; machine->ee.isTrue = dmaIsDone; machine->ee.startVu = startSmallVu; machine->ee.watched = LOADER; machine->ee.arrived = startWanted; machine->ee.vu = &machine->vu[0];
    machine->iop.memory = machine->iopRam; machine->iop.board = machine; machine->iop.read = sideRead; machine->iop.write = sideWrite; machine->iop.program = sideProgram;
    Vu *small = &machine->vu[0], *large = &machine->vu[1];
    small->program = machine->vuMemory; small->memory = machine->vuMemory + 0x1000; small->programMask = small->memoryMask = 0xFFF; small->other = large; small->settle = settleUnit; small->context = machine;
    large->program = machine->vuMemory + 0x2000; large->memory = machine->vuMemory + 0x6000; large->programMask = large->memoryMask = 0x3FFF; large->isVu1 = 1; large->kick = ps2Kick; large->context = machine;
    machine->pads[0] = (Ps2Pad){ 1, 0, 128, 128, 128, 128 };
    return machine;
}
void ps2Close(Ps2 *machine) {
    if (!machine) return;
    gsClose(&machine->gs); spuClose(&machine->spu);
    free(machine->ram); free(machine->iopRam); free(machine->rom); free(machine->scratch); free(machine->vuMemory); free(machine->card); free(machine->moreRoms[0]); free(machine->moreRoms[1]);
    free(machine);
}
int ps2SetRom(Ps2 *machine, const uint8_t *bytes, size_t size, char *problem, size_t room) {
    size_t at = 0;
    while (at < 0x4000 && at + 16 <= size && memcmp(bytes + at, "RESET\0\0\0\0", 10)) at += 16;      // the first file's name
    if (size != PS2_ROM || at >= 0x4000) { snprintf(problem, room, "It is no ROM of a PlayStation 2, which has 4 MB."); return 0; }
    memcpy(machine->rom, bytes, size);
    return 1;
}
int ps2SetMoreRom(Ps2 *machine, int number, const uint8_t *bytes, size_t size) {
    if (size > PS2_ROM || (!machine->moreRoms[number] && !(machine->moreRoms[number] = calloc(1, PS2_ROM)))) return 0;
    memset(machine->moreRoms[number], 0, PS2_ROM);
    memcpy(machine->moreRoms[number], bytes, size);
    return 1;
}
void ps2Reset(Ps2 *machine) {
    gsFinish(&machine->gs);
    memset(machine->ram, 0, PS2_RAM); memset(machine->iopRam, 0, PS2_IOP_RAM); memset(machine->scratch, 0, 65536); memset(machine->vuMemory, 0, 0xA000);
    mapMemory(machine);
    eeReset(&machine->ee); vuReset(&machine->vu[0]); vuReset(&machine->vu[1]);
    gsReset(&machine->gs); memset(machine->gs.display, 0, sizeof machine->gs.display); machine->gs.status = 0;
    machine->interrupts = machine->interruptMask = machine->dmaControl = machine->dmaStatus = machine->dmaPriority = machine->dmaSkip = machine->dmaRingSize = machine->dmaRing = machine->dmaStall = 0;
    machine->dmaHeld = 0x1201;
    memset(machine->dma, 0, sizeof machine->dma); memset(machine->timers, 0, sizeof machine->timers); machine->timersAt = 0;
    machine->memorySetup = machine->memoryAnswer = machine->memoryDevices = 0;
    memset(machine->gif, 0, sizeof machine->gif); memset(machine->vif, 0, sizeof machine->vif); memset(&machine->behind, 0, sizeof machine->behind); memset(&machine->kicked, 0, sizeof machine->kicked);
    ipuReset(&machine->ipu);
    machine->gifActive = machine->isGifMasked = 0; machine->gifMode = machine->gifControl = 0;
    machine->mainMessage = machine->sideMessage = machine->mainFlags = machine->sideFlags = machine->sifControl = 0;
    memset(machine->sif, 0, sizeof machine->sif);
    iopReset(&machine->iop); sideReset(machine); driveReset(machine); spuReset(&machine->spu);
    machine->hasStarted = machine->line = machine->isOddField = 0; machine->fields = machine->unknownCount = 0;
}

static uint32_t linesOf(const Ps2 *machine) { return machine->isPal ? 625 : 525; }        // of two fields
static uint32_t lineCycles(const Ps2 *machine) { return machine->isPal ? PS2_CLOCK / 15625 : PS2_CLOCK / 15734; }
uint32_t ps2FieldLength(const Ps2 *machine) { return (uint32_t)((uint64_t)linesOf(machine) * lineCycles(machine) / 2 * 1000000 / PS2_CLOCK); }

static void runSlice(Ps2 *machine, uint64_t until) {
    eeRun(&machine->ee, until);
    runTimers(machine);
    iopRun(&machine->iop, machine->ee.cycles / 8);
    if (machine->iop.stopped && !machine->ee.stopped) { machine->ee.stopped = machine->iop.stopped; machine->ee.stoppedAt = machine->iop.stoppedAt; }
    sideRun(machine);
    gsHearSignals(&machine->gs);
    ps2RunDma(machine, PS2_SLICE / 2);
}
// From one end of the picture to the next.
void ps2RunField(Ps2 *machine) {
    machine->isPal = (machine->gs.display[1] >> 13 & 3) == 3;
    int lines = (int)(linesOf(machine) + (uint32_t)machine->isOddField) / 2, seen = machine->isPal ? 288 : 240;
    for (machine->line = 0; machine->line < lines && !machine->ee.stopped; machine->line++) {
        if (machine->line == 0) { ps2Interrupt(machine, 3); sideInterrupt(machine, 11); }
        if (machine->line == seen) {
            machine->isOddField ^= 1;
            machine->gs.status = (machine->gs.status & ~0x2000ull) | (uint64_t)machine->isOddField << 13 | 8;
            if (!(machine->gs.mask >> 11 & 1)) ps2Interrupt(machine, 0);
            // Programs wait for this one in a loop although it also interrupts them: they have to see it before that takes it away.
            machine->ee.notBefore = machine->ee.cycles + 32 * EE_CYCLES;
            ps2Interrupt(machine, 2); sideInterrupt(machine, 0);
            gsShowField(&machine->gs);
        }
        uint64_t end = machine->ee.cycles + lineCycles(machine);
        while (machine->ee.cycles < end && !machine->ee.stopped) {
            uint64_t next = machine->ee.cycles + PS2_SLICE;
            runSlice(machine, next < end ? next : end);
        }
        machine->gs.status |= 4;
        if (!(machine->gs.mask >> 10 & 1)) ps2Interrupt(machine, 0);
        for (int number = 0; number < 4; number++) if ((machine->timers[number].mode & 3) == 3) countOn(machine, number, 1);
        sideLine(machine);
        gsWake(&machine->gs);
    }
    machine->fields++;
}
