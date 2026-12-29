// What programs call in Sega's ROM. See Rom.h. The calls are those that programmers of the Dreamcast have written down in public.
#include <string.h>
#include "Rom.h"

#define STUBS 0x1000u                   // in the memory, where the ROM has things of its own
enum { CallSystem, CallFont, CallFlash, CallDisc, CallMenu, CALLS };
enum { NoCommand, IsWorking, IsFinished, HasFailed = -1 };

static uint32_t ramWord(const Dreamcast *machine, uint32_t address) { uint32_t word; memcpy(&word, machine->ram + (address & 0xFFFFFC), 4); return word; }
static void setRamWord(Dreamcast *machine, uint32_t address, uint32_t word) { memcpy(machine->ram + (address & 0xFFFFFC), &word, 4); sh4Touch(&machine->cpu, address & ~3u, 4); }

// Copies into the main memory; what would go beyond its end is left out.
static void copyOut(Dreamcast *machine, uint32_t address, const uint8_t *from, uint32_t byteCount) {
    uint32_t place = address & (DC_RAM - 1);
    if (byteCount > DC_RAM - place) byteCount = DC_RAM - place;
    memcpy(machine->ram + place, from, byteCount);
    sh4Touch(&machine->cpu, address, byteCount);
}

// MARK: - Flash

static const struct { uint32_t start, byteCount; } parts[5] = { { 0x1A000, 0x2000 }, { 0x18000, 0x2000 }, { 0x1C000, 0x4000 }, { 0x10000, 0x8000 }, { 0, 0x10000 } };

static uint32_t checkOf(const uint8_t *bytes, int count) { // CRC of 16 bits, as each block has it
    uint32_t sum = 0xFFFF;
    for (int index = 0; index < count; index++) {
        sum ^= (uint32_t)bytes[index] << 8;
        for (int bit = 0; bit < 8; bit++) sum = sum & 0x8000 ? sum << 1 ^ 0x1021 : sum << 1;
    }
    return ~sum & 0xFFFF;
}
void romMakeFlash(uint8_t *flash) { // a console from America, in English
    memset(flash, 0xFF, ROM_FLASH);
    for (uint32_t copy = 0; copy < 2; copy++) memcpy(flash + parts[0].start + copy * 0xA0, "00110Dreamcast  X51 0000", 24);
    memcpy(flash + parts[0].start + 0x56, "\x51\x01\x02\x03\x04\x05\x06\x07", 8);
    uint8_t *settings = flash + parts[2].start, *block = settings + 64, *used = settings + parts[2].byteCount - 64;
    memcpy(settings, "KATANA_FLASH____", 16); settings[16] = 2; settings[17] = 0;
    memset(block, 0, 64);
    block[0] = 5;                       // the block with the settings: a date, language, sound with two channels, a start without a menu
    block[7] = 1;
    uint32_t check = checkOf(block, 62);
    block[62] = (uint8_t)check; block[63] = (uint8_t)(check >> 8);
    used[0] = 0x7F;                     // one is in use
}
static uint32_t callFlash(Dreamcast *machine) {
    uint32_t *r = machine->cpu.r, place = r[4], to = r[5], count = r[6];
    switch (r[7]) {
    case 0:
        if (place > 4) return ~0u;
        setRamWord(machine, to, parts[place].start); setRamWord(machine, to + 4, parts[place].byteCount);
        return 0;
    case 1:
        if (place >= ROM_FLASH || count > ROM_FLASH - place) return ~0u;
        copyOut(machine, to, machine->flash + place, count);
        return count;
    case 2: // only from 1 to 0, as in a real one
        if (place >= ROM_FLASH || count > ROM_FLASH - place) return ~0u;
        for (uint32_t index = 0; index < count; index++) machine->flash[place + index] &= machine->ram[(to + index) & (DC_RAM - 1)];
        return count;
    case 3:
        for (int index = 0; index < 5; index++) if (parts[index].start == place) { memset(machine->flash + place, 0xFF, parts[index].byteCount); return 0; }
        return ~0u;
    }
    return ~0u;
}

// MARK: - The disc

static void putContents(Dreamcast *machine, uint32_t to, int isSecond) { // which tracks there are, in one of its two parts
    const Disc *disc = machine->disc;
    uint32_t first = 0, last = 0, end = isSecond || !disc->isDense ? disc->end : DISC_DENSE - 11400;
    for (uint32_t index = 0; index < DISC_TRACKS; index++) {
        const DiscTrack *track = &disc->tracks[index];
        int isThere = (int)index < disc->trackCount && (!disc->isDense || (track->start >= DISC_DENSE) == isSecond);
        setRamWord(machine, to + index * 4, isThere ? (track->isData ? 0x41000000 : 0x01000000) | track->start : 0xFFFFFFFF);
        if (isThere) { if (!first) first = index + 1; last = index + 1; }
    }
    uint32_t kind = last && disc->tracks[last - 1].isData ? 0x41000000 : 0x01000000;
    setRamWord(machine, to + 396, (first && disc->tracks[first - 1].isData ? 0x41000000 : 0x01000000) | first << 16);
    setRamWord(machine, to + 400, kind | last << 16);
    setRamWord(machine, to + 404, kind | end);
}
static void doCommand(Dreamcast *machine, uint32_t command, uint32_t at) {
    uint32_t words[4], steps = 20000;
    for (uint32_t index = 0; index < 4; index++) words[index] = at ? ramWord(machine, at + index * 4) : 0;
    memset(machine->disc_.answer, 0, sizeof machine->disc_.answer);
    machine->disc_.state = IsFinished;
    switch (command) {
    case 16: case 17: case 28: case 29: { // read, by the processor or by DMA; 28 and 29 only when the program asks for each part
        uint8_t bytes[DISC_SECTOR];
        uint32_t count = words[1] & 0xFFFF, to = words[2];
        if (command >= 28) { machine->disc_.sector = words[0]; machine->disc_.left = count * DISC_SECTOR; machine->disc_.offset = 0; machine->disc_.state = 3; break; }
        for (uint32_t index = 0; index < count; index++) {
            if (!discRead(machine->disc, words[0] + index, bytes)) { machine->disc_.state = HasFailed; machine->disc_.answer[0] = 5; break; }       // it was asked for something that is not there
            copyOut(machine, to + index * DISC_SECTOR, bytes, DISC_SECTOR);
            machine->disc_.answer[2] += DISC_SECTOR;
        }
        steps += count * 28000;         // eight times as fast as the real one
        if (command == 17) machine->due[DcDiscDma] = machine->cpu.steps + steps;
        break;
    }
    case 18: putContents(machine, words[0], 0); break;
    case 19: putContents(machine, words[1], words[0] == 1); break;
    case 34: { uint8_t none[128] = { 0, 0x15 }; copyOut(machine, words[2], none, words[1] < sizeof none ? words[1] : sizeof none); break; }     // no music is played
    case 35: setRamWord(machine, words[2], words[0] ? 0 : machine->disc->end); break;
    default: break;                     // music, waiting and turning: at once
    }
    machine->disc_.until = machine->cpu.steps + steps;
}
static uint32_t callDisc(Dreamcast *machine) {
    uint32_t *r = machine->cpu.r;
    if (r[6]) return 0;
    switch (r[7]) {
    case 0:
        if (!machine->disc || machine->disc_.state == IsWorking) return 0;
        if (!++machine->disc_.number) machine->disc_.number = 1;
        doCommand(machine, r[4], r[5]);
        return machine->disc_.number;
    case 1: {
        if (r[4] != machine->disc_.number || machine->disc_.state == NoCommand) return NoCommand;
        int isThere = machine->cpu.steps >= machine->disc_.until;
        for (uint32_t index = 0; index < 4; index++) setRamWord(machine, r[5] + index * 4, isThere ? machine->disc_.answer[index] : 0);
        if (!isThere) return IsWorking;
        uint32_t state = (uint32_t)machine->disc_.state;
        if (state != 3) machine->disc_.state = NoCommand;
        return state;
    }
    case 2: return 0;
    case 3: case 9: machine->disc_.state = NoCommand; machine->disc_.left = 0; return 0;
    case 4:
        setRamWord(machine, r[4], machine->disc ? 1 : 7);       // it stands still, or there is none
        setRamWord(machine, r[4] + 4, !machine->disc ? 0 : machine->disc->isDense ? 0x80 : 0x10);
        return 0;
    case 5: // for an interrupt that says that a DMA is over: it is taken back, and what was asked for is called
        dcTakeBack(machine, DcDiscDma);
        if (r[4]) { r[1] = r[4]; r[4] = r[5]; }
        return 0;
    case 6: { // a part of what is read in parts: where to, and how much
        uint32_t to = ramWord(machine, r[5]), count = ramWord(machine, r[5] + 4);
        uint8_t bytes[DISC_SECTOR];
        if (r[4] != machine->disc_.number || machine->disc_.state != 3 || count > machine->disc_.left) return ~0u;
        for (uint32_t done = 0; done < count;) {
            uint32_t part = DISC_SECTOR - machine->disc_.offset;
            if (part > count - done) part = count - done;
            if (!discRead(machine->disc, machine->disc_.sector, bytes)) { machine->disc_.state = HasFailed; return ~0u; }
            copyOut(machine, to + done, bytes + machine->disc_.offset, part);
            done += part; machine->disc_.offset += part;
            if (machine->disc_.offset == DISC_SECTOR) { machine->disc_.offset = 0; machine->disc_.sector++; }
        }
        machine->disc_.left -= count; machine->disc_.answer[2] += count;
        if (!machine->disc_.left) machine->disc_.state = IsFinished;
        machine->disc_.until = machine->cpu.steps + count * 14;
        machine->due[DcDiscDma] = machine->disc_.until;
        return 0;
    }
    case 7: setRamWord(machine, r[5], machine->cpu.steps >= machine->disc_.until ? machine->disc_.left : machine->disc_.left + 32); return machine->cpu.steps < machine->disc_.until;
    case 8: if (r[4] != machine->disc_.number) return ~0u; machine->disc_.state = NoCommand; machine->disc_.left = 0; return 0;
    case 10:
        if (ramWord(machine, r[4]) == 1) for (uint32_t index = 1; index < 4; index++) setRamWord(machine, r[4] + index * 4, (const uint32_t[]){ 0, 8192, 1024, DISC_SECTOR }[index]);
        return 0;
    }
    return 0;
}

// MARK: - All of them

void romPutCalls(Dreamcast *machine) {
    static const uint8_t places[CALLS] = { 0xB0, 0xB4, 0xB8, 0xBC, 0xE0 };
    for (uint32_t which = 0; which < CALLS; which++) {
        const uint16_t code[4] = { 0xD001, 0x2002, 0x412B, 0x0009 };        // mov.l the word below,r0; mov.l r0,@r0; jmp @r1; nop. r1 leads back, or to what is called first
        const uint32_t stub = 0x8C000000 | (STUBS + which * 16);
        memcpy(machine->ram + STUBS + which * 16, code, sizeof code);
        setRamWord(machine, stub + 8, 0xA0000000 | ROM_CALLS | which * 4);
        setRamWord(machine, 0x8C000000 | places[which], stub);
    }
    setRamWord(machine, 0x8C0000C0, ramWord(machine, 0x8C0000BC));
    // Whose console it is, as the ROM leaves it: its number, where it was sold, and the settings. Some programs look there themselves.
    memcpy(machine->ram + 0x68, machine->flash + 0x1A056, 8);
    memcpy(machine->ram + 0x70, machine->flash + parts[0].start, 5);
    memcpy(machine->ram + 0x78, machine->flash + parts[2].start + 64 + 2, 8);
}
void romCall(Dreamcast *machine, uint32_t which) {
    uint32_t *r = machine->cpu.r, answer = 0, asked = r[1];
    r[1] = machine->cpu.pr;
    switch (which) {
    case CallSystem: // the console's own number, for whoever asks
        if (r[7] == 3) answer = 0x8C000068;
        break;
    case CallFont: answer = asked == 0 ? 0xA0100020 : 0; break;
    case CallFlash: answer = callFlash(machine); break;
    case CallDisc: answer = callDisc(machine); break;
    case CallMenu: if (r[4] <= 1 && !machine->cpu.stopped) { machine->cpu.stopped = "it wants back to the console's menu"; machine->cpu.stoppedAt = machine->cpu.pr; } break;
    }
    r[0] = answer;
}
