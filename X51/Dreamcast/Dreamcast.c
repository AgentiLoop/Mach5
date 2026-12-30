// The Dreamcast around its processor. See Dreamcast.h.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Dreamcast.h"
#include "Rom.h"

#define SYSTEM(address) machine->system[((address) - 0x5F6000) / 4]
#define GRAPHICS(address) machine->graphics[((address) - 0x5F8000) / 4]

static void markVideo(Dreamcast *machine, uint32_t place) { machine->videoMarks[(place & (DC_VIDEO - 1)) >> 12] = ++machine->writes; }

// MARK: - Interrupts

// The most urgent of all that ask. Holly has three lines of its own, the processor's parts have their priorities in IPRA to IPRC.
static void lookForInterrupts(Dreamcast *machine) {
    static const uint32_t masks[3] = { 0x5F6930, 0x5F6920, 0x5F6910 }, lines[3] = { 6, 4, 2 }, codes[3] = { 0x320, 0x360, 0x3A0 };
    uint32_t line = 0, code = 0;
    for (int which = 0; which < 3; which++) {
        if ((machine->happened & SYSTEM(masks[which])) || (machine->happenedOutside & SYSTEM(masks[which] + 4)) || (machine->failed & SYSTEM(masks[which] + 8))) { line = lines[which]; code = codes[which]; break; }
    }
    for (int index = 0; index < 3; index++) {
        uint32_t own = machine->priorities[1] >> (12 - index * 4) & 15;
        if ((machine->timers[index].control & 0x120) == 0x120 && own > line) { line = own; code = 0x400 + (uint32_t)index * 0x20; }
    }
    for (int index = 0; index < 4; index++) {
        uint32_t own = machine->priorities[3] >> 8 & 15;
        if ((machine->channels[index].control & 6) == 6 && own > line) { line = own; code = 0x640 + (uint32_t)index * 0x20; }
    }
    sh4Ask(&machine->cpu, line, code);
}
static void happens(Dreamcast *machine, int event) { machine->happened |= 1u << event; machine->due[event] = 0; lookForInterrupts(machine); }
void dcTakeBack(Dreamcast *machine, int event) { machine->happened &= ~(1u << event); lookForInterrupts(machine); }
static void lookForSound(Dreamcast *machine) { // its interrupt comes by another way than Holly's own
    uint32_t before = machine->happenedOutside;
    machine->happenedOutside = (before & ~2u) | (aicaAsks(&machine->aica) ? 2 : 0);
    if (machine->happenedOutside != before) lookForInterrupts(machine);
}
static void willHappen(Dreamcast *machine, int event, uint64_t steps) { machine->due[event] = machine->cpu.steps + steps; }

// MARK: - Timers

static void bringTimers(Dreamcast *machine) {
    static const uint8_t shifts[8] = { 4, 6, 8, 10, 12, 4, 4, 4 };      // steps a count: the parts run at a quarter of the processor
    uint64_t passed = machine->cpu.steps - machine->timersAt;
    int hasRunOut = 0;
    machine->timersAt = machine->cpu.steps;
    for (int index = 0; index < 3; index++) {
        if (!(machine->timersOn >> index & 1)) continue;
        uint32_t shift = shifts[machine->timers[index].control & 7];
        uint64_t all = machine->timers[index].rest + passed, counts = all >> shift;
        machine->timers[index].rest = all & ((1u << shift) - 1);
        if (counts <= machine->timers[index].count) { machine->timers[index].count -= (uint32_t)counts; continue; }
        counts -= (uint64_t)machine->timers[index].count + 1;
        machine->timers[index].count = machine->timers[index].constant - (uint32_t)(counts % ((uint64_t)machine->timers[index].constant + 1));
        machine->timers[index].control |= 0x100;
        hasRunOut = 1;
    }
    if (hasRunOut) lookForInterrupts(machine);
}

// MARK: - The monitor

static uint32_t lineSteps(const Dreamcast *machine) {
    uint32_t dots = (GRAPHICS(0x5F80D8) & 0x3FF) + 1, isFast = GRAPHICS(0x5F8044) >> 23 & 1 || GRAPHICS(0x5F80D0) >> 4 & 1;        // VGA, or two fields to a picture
    uint32_t steps = (uint32_t)((uint64_t)dots * DC_CLOCK / (isFast ? 27000000 : 13500000));
    return steps < 500 ? 500 : steps;
}
static void nextLine(Dreamcast *machine) {
    uint32_t count = (GRAPHICS(0x5F80D8) >> 16 & 0x3FF) + 1, places = GRAPHICS(0x5F80CC);
    machine->lineAt += lineSteps(machine);
    if (++machine->line >= count) { machine->line = 0; machine->fields++; }
    if (machine->line == (places & 0x3FF)) happens(machine, DcBlankIn);
    if (machine->line == (places >> 16 & 0x3FF)) happens(machine, DcBlankOut);
}

// MARK: - Controllers

static uint32_t ramWord(const Dreamcast *machine, uint32_t address) { uint32_t word; memcpy(&word, machine->ram + (address & 0xFFFFFC), 4); return word; }
static void setRamWord(Dreamcast *machine, uint32_t address, uint32_t word) { memcpy(machine->ram + (address & 0xFFFFFC), &word, 4); sh4Touch(&machine->cpu, address & ~3u, 4); }

// The memory card (VMU). Its last block says where all is: the table of blocks before it, and before that 13 blocks of the names of files.
void dcMakeCard(uint8_t *card) {
    static const uint16_t places[12] = { 255, 0, 255, 254, 1, 253, 13, 0, 200, 31, 0, 0 };      // its last block, that with all this, the table and how many blocks of it, the names likewise, its icon, blocks for files
    static const uint8_t made[8] = { 0x19, 0x99, 0x01, 0x01, 0, 0, 0, 4 };
    uint8_t *root = card + 255 * 512, *table = card + 254 * 512;
    memset(card, 0, DC_CARD);
    memset(root, 0x55, 16);
    memcpy(root + 0x30, made, 8);
    for (int index = 0; index < 12; index++) { root[0x40 + index * 2] = (uint8_t)places[index]; root[0x41 + index * 2] = (uint8_t)(places[index] >> 8); }
    for (int block = 0; block < 256; block++) { // free, the last one of a file, or which comes next
        uint32_t next = block >= 254 || block == 241 ? 0xFFFA : block > 241 ? (uint32_t)block - 1 : 0xFFFC;
        table[block * 2] = (uint8_t)next; table[block * 2 + 1] = (uint8_t)(next >> 8);
    }
}
int dcIsCard(const uint8_t *card) { for (int index = 0; index < 16; index++) if (card[255 * 512 + index] != 0x55) return 0; return 1; }

static uint32_t describe(uint32_t *answer, const char *name, uint32_t power) { // what a part says of itself, behind what it can do
    static const char maker[] = "X51";
    uint8_t *bytes = (uint8_t *)(answer + 1);
    bytes[16] = 0xFF;
    memset(bytes + 18, ' ', 90); memcpy(bytes + 18, name, strlen(name)); memcpy(bytes + 48, maker, sizeof maker - 1);
    memcpy(bytes + 108, &power, 4);
    answer[0] = 5;
    return 28;
}
// words: what comes with the command. Numbers in them have their highest byte first.
static uint32_t answerCard(Dreamcast *machine, uint32_t command, const uint32_t *words, uint32_t count, uint32_t *answer) {
    enum { Memory = 0x02000000, Screen = 0x04000000, Clock = 0x08000000 };
    uint32_t what = count ? words[0] : 0, place = count > 1 ? words[1] : 0, block = (place >> 24) | (place >> 8 & 0xFF00), phase = place >> 8 & 255;
    answer[0] = 7;
    switch (command) {
    case 1: case 2:
        answer[1] = Memory | Screen | Clock; answer[2] = 0x403F7E7E; answer[3] = 0x00100500; answer[4] = 0x00410F00;
        return describe(answer, "Visual Memory", 0x0082007C);
    case 3: case 4: case 13: case 14: return 0;             // it begins anew, is done with a block, or beeps
    case 9: answer[0] = 8; answer[1] = what; answer[2] = 0xFF; return 2;       // none of its own buttons is held
    case 10:
        answer[0] = 8; answer[1] = what;
        if (what == Memory) { memcpy(answer + 2, machine->card + 255 * 512 + 0x40, 24); return 7; }
        if (what == Screen) { answer[2] = 0x00021F2F; return 2; }
        break;
    case 11:
        if (what != Memory || block > 255 || phase) break;
        answer[0] = 8; answer[1] = what; answer[2] = place;
        memcpy(answer + 3, machine->card + block * 512, 512);
        return 130;
    case 12: // a block comes in four parts
        if (what == Screen) return 0;
        if (what != Memory || block > 255 || phase > 3 || count != 34) break;
        if (memcmp(machine->card + block * 512 + phase * 128, words + 2, 128) != 0) { memcpy(machine->card + block * 512 + phase * 128, words + 2, 128); machine->cardChanges++; }
        return 0;
    }
    answer[0] = what && !(what & (Memory | Screen | Clock)) ? 0xFE : 0xFC;      // it cannot do that, or not so
    return 0;
}
// The vibration pack. It is told how strongly each way, how often to and fro, and whether that gets stronger or weaker with each time.
static uint32_t answerPack(Dreamcast *machine, uint32_t port, uint32_t command, const uint32_t *words, uint32_t count, uint32_t *answer) {
    enum { Vibration = 0x00010000 };
    uint32_t what = count ? words[0] : 0;
    answer[0] = 7;
    if (command == 1 || command == 2) { answer[1] = Vibration; answer[2] = 0x00000101; return describe(answer, "Puru Puru Pack", 0x064000C8); }
    if (command == 3 || command == 4) { machine->rumbles[port].strength = 0; machine->rumbles[port].count++; return 0; }
    if (what != Vibration) { answer[0] = 0xFE; return 0; }
    switch (command) {
    case 9: answer[0] = 8; answer[1] = what; return 2;
    case 10: answer[0] = 8; answer[1] = what; answer[2] = 0x3B07E010; return 2;
    case 11: answer[0] = 8; answer[1] = what; answer[3] = 2 | machine->rumbles[port].stop << 16; return 3;
    case 12: if (count < 3) break; machine->rumbles[port].stop = words[2] >> 16 & 255; return 0;
    case 14: {
        if (count < 2) break;
        uint32_t told = words[1], up = told >> 8 & 7, down = told >> 12 & 7, often = (told >> 16 & 255) + 1, steps = told >> 24, strength = up > down ? up : down;       // often: halves of a time a second
        uint32_t most = machine->rumbles[port].stop * 250 + 250, times = told & 0x8800 && steps ? steps * strength : 1, length = times * 2000 / often;
        machine->rumbles[port].strength = strength;
        machine->rumbles[port].milliseconds = told & 1 || length > most ? most : length;
        machine->rumbles[port].count++;
        return 0;
    }
    }
    answer[0] = 0xFC;
    return 0;
}
static uint32_t answerPad(Dreamcast *machine, uint32_t port, const uint32_t *question, uint32_t *answer) { // how many words
    const DcPad *pad = &machine->pads[port];
    uint32_t command = question[0] & 255, to = question[0] >> 8 & 255, from = question[0] >> 16 & 255, words = 0, parts = (port == 0) | (machine->hasPacks ? 2 : 0), part = to & 0x1F;     // parts: what is in its two places, a bit each
    memset(answer, 0, 132 * 4);
    if (!pad->isThere || (part && !(part < 3 && parts & part))) { answer[0] = 0xFFFFFFFF; return 1; }
    if (part == 2) words = answerPack(machine, port, command, question + 1, question[0] >> 24, answer);
    else if (part) words = answerCard(machine, command, question + 1, question[0] >> 24, answer);
    else if (command == 1 || command == 2) {
        answer[1] = 0x01000000; answer[2] = 0xFE060F00;     // a controller, and what it has
        words = describe(answer, "Dreamcast Controller", 0x01F401AE);
    } else if (command == 9) {
        answer[0] = 8; words = 3;
        answer[1] = 0x01000000;
        answer[2] = (~pad->buttons & 0xFFFF) | (uint32_t)pad->right << 16 | (uint32_t)pad->left << 24;
        answer[3] = pad->x | (uint32_t)pad->y << 8 | 0x80800000u;
    } else answer[0] = command == 3 || command == 4 ? 7 : 0xFD;
    answer[0] |= from << 8 | (to | (part ? 0 : parts)) << 16 | words << 24;       // a controller also says what is in it
    return words + 1;
}
static void askPads(Dreamcast *machine) {
    uint32_t at = SYSTEM(0x5F6C04) & 0x1FFFFFE0, question[256], answer[132];
    for (int count = 0; count < 1024; count++) {
        uint32_t what = ramWord(machine, at), kind = what >> 8 & 7;
        if (kind) at += 4;                                  // a pause, or a reset
        else {
            uint32_t to = ramWord(machine, at + 4), length = (what & 255) + 1;
            memset(question, 0, sizeof question);
            for (uint32_t index = 0; index < length; index++) question[index] = ramWord(machine, at + 8 + index * 4);
            if (question[0] >> 24 >= length) question[0] = (question[0] & 0xFFFFFF) | (length - 1) << 24;
            uint32_t words = answerPad(machine, what >> 16 & 3, question, answer);
            for (uint32_t index = 0; index < words; index++) setRamWord(machine, to + index * 4, answer[index]);
            at += 8 + length * 4;
        }
        if (what >> 31) break;
    }
    willHappen(machine, DcPadDma, 20000);
}

// MARK: - The tile accelerator

// Takes 32 bytes. What they are is only looked at as far as it has to be, to know where a list ends.
static void tellAccelerator(Dreamcast *machine, const uint32_t words[8]) {
    static const uint8_t ends[5] = { DcOpaque, DcOpaqueVolume, DcTranslucent, DcTranslucentVolume, DcPunchThrough };
    uint32_t what = words[0], kind = what >> 29;
    if (machine->listBytes + 32 > DC_LIST) { machine->failed |= 4; lookForInterrupts(machine); return; }       // its memory is full
    memcpy(machine->list + machine->listBytes, words, 32);
    machine->listBytes += 32;
    if (machine->isHalf) { machine->isHalf = 0; return; }
    if (kind == 0) {
        if (machine->listKind) willHappen(machine, ends[machine->listKind - 1], 500);
        if (machine->listKind == 2) machine->volumesEnd = machine->listBytes;
        machine->listKind = 0;
    } else if (kind == 4 || kind == 5) {
        if (!machine->listKind) { uint32_t list = what >> 24 & 7; machine->listKind = (list > 4 ? 0 : list) + 1; if (list == 1 && !machine->volumesEnd) machine->volumesAt = machine->listBytes - 32; }
        int isVolume = machine->listKind == 2 || machine->listKind == 4, isTextured = what >> 3 & 1, colors = what >> 4 & 3, isDouble = what >> 6 & 1;
        machine->corner = kind == 5 || isVolume || (isTextured && (colors == 1 || isDouble)) ? 64 : 32;
        machine->isHalf = kind == 4 && !isVolume && colors == 2 && (isDouble || (isTextured && what >> 2 & 1));
    } else if (kind == 7) machine->isHalf = machine->corner == 64;
}

// MARK: - DMA

static void writeOut(Dreamcast *machine, uint32_t address, const uint32_t words[8]);
static uint32_t readBoard(void *board, uint32_t address, int size);
static void sendChannelTwo(Dreamcast *machine) {
    uint32_t from = machine->channels[2].from, to = SYSTEM(0x5F6800), count = SYSTEM(0x5F6804) & 0xFFFFE0, words[8];
    int stays = (to & 0x01000000) == 0;         // the accelerator is one place, texture memory is many
    if (!count) count = 1 << 24;
    for (uint32_t done = 0; done < count; done += 32, from += 32) {
        for (uint32_t index = 0; index < 8; index++) words[index] = ramWord(machine, from + index * 4);
        writeOut(machine, to, words);
        if (!stays) to += 32;
    }
    machine->channels[2].from = from; machine->channels[2].count = 0; machine->channels[2].control |= 2;
    SYSTEM(0x5F6800) = to; SYSTEM(0x5F6804) = 0; SYSTEM(0x5F6808) = 0;
    willHappen(machine, DcChannelTwo, count / 8 + 100);
}

// Between the main memory and what lies on another bus, a whole piece at once.
static void sendAway(Dreamcast *machine, uint32_t other, uint32_t own, uint32_t count, int isBack) {
    uint32_t words[8];
    for (uint32_t done = 0; done < count; done += 32) {
        for (uint32_t index = 0; index < 8; index++) if (isBack) setRamWord(machine, own + done + index * 4, readBoard(machine, (other & 0x1FFFFFE0) + done + index * 4, 4)); else words[index] = ramWord(machine, own + done + index * 4);
        if (!isBack) writeOut(machine, (other & 0x1FFFFFE0) + done, words);
    }
}
static void sendSound(Dreamcast *machine, uint32_t base) { // one of four channels, of which the first is for sound
    uint32_t other = SYSTEM(base), own = SYSTEM(base + 4), count = SYSTEM(base + 8) & 0x01FFFFE0, index = (base - 0x5F7800) / 0x20;
    sendAway(machine, other, own, count, SYSTEM(base + 12) & 1);
    SYSTEM(base) = other + count; SYSTEM(base + 4) = own + count; SYSTEM(base + 8) = 0; SYSTEM(base + 24) = 0;
    if (SYSTEM(base + 8) >> 31) SYSTEM(base + 20) = 0;
    willHappen(machine, DcSoundDma + (int)index, count / 4 + 200);
}
static void sendVideo(Dreamcast *machine) {
    uint32_t other = SYSTEM(0x5F7C00), own = SYSTEM(0x5F7C04), count = SYSTEM(0x5F7C08) & 0xFFFFE0;
    sendAway(machine, other, own, count, SYSTEM(0x5F7C0C) & 1);
    SYSTEM(0x5F7C08) = 0; SYSTEM(0x5F7C18) = 0;
    willHappen(machine, DcVideoDma, count / 4 + 200);
}
// Lists of polygons that the program has put into drawers: from each drawer, one after the other, all that hang on it.
static void sendSorted(Dreamcast *machine) {
    uint32_t drawers = SYSTEM(0x5F6810), base = SYSTEM(0x5F6814), isWide = SYSTEM(0x5F6818) & 1, factor = SYSTEM(0x5F681C) & 1 ? 32 : 1, words[8], sent = 0;
    for (int count = 0; count < 65536 && sent < DC_LIST; count++) {
        uint32_t link = isWide ? ramWord(machine, drawers) : ramWord(machine, drawers) >> (drawers & 2) * 8 & 0xFFFF;
        drawers += isWide ? 4 : 2;
        while (link != 1 && link != 2 && sent < DC_LIST) {
            uint32_t from = base + link * factor, size = ramWord(machine, from + 0x18), next = ramWord(machine, from + 0x1C);
            for (uint32_t piece = 0; piece < (size ? size : 256) && sent < DC_LIST; piece++, sent += 32) {
                for (uint32_t index = 0; index < 8; index++) words[index] = ramWord(machine, from + piece * 32 + index * 4);
                writeOut(machine, 0x10000000, words);
            }
            link = next;
        }
        if (link == 2) break;
    }
    SYSTEM(0x5F6810) = drawers; SYSTEM(0x5F6820) = 0;
    willHappen(machine, DcSortDma, sent / 8 + 200);
}

// MARK: - Pictures of films

// They come as blocks of 16 x 16 dots: 64 bytes for how blue, 64 for how red, and four times 64 for how light, and become a texture.
static void tellFilm(Dreamcast *machine, const uint32_t words[8]) {
    uint32_t control = GRAPHICS(0x5F814C), across = (control & 63) + 1, down = (control >> 8 & 63) + 1, isFull = control >> 24 & 1;
    memcpy(machine->film.block + machine->film.count % 384, words, 32);
    machine->film.count += 32;
    if (isFull || machine->film.count % 384) { if (isFull) { machine->unknownCount++; machine->unknownAddress = 0x005F814C; } return; }
    uint32_t number = machine->film.count / 384 - 1, left = number % across * 16, top = number / across % down * 16;
    const uint8_t *u = machine->film.block, *v = u + 64, *light = v + 64;
    for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 16; x += 2) {
        const uint8_t *own = light + (y / 8 * 2 + x / 8) * 64 + (y & 7) * 8 + (x & 7);
        uint8_t four[4] = { u[y / 2 * 8 + x / 2], own[0], v[y / 2 * 8 + x / 2], own[1] };
        memcpy(machine->video + ((machine->film.base + ((top + y) * across * 16 + left + x) * 2) & (DC_VIDEO - 4)), four, 4);
    }
    for (uint32_t y = 0; y < 16; y++) markVideo(machine, machine->film.base + (top + y) * across * 32);
    if (number + 1 == across * down) { machine->film.count = 0; willHappen(machine, DcYuvDone, 1000); }
}

// MARK: - Registers of the board

static uint32_t readSystem(Dreamcast *machine, uint32_t address) {
    switch (address) {
    case 0x5F6900: return machine->happened | (machine->happenedOutside ? 1u << 30 : 0) | (machine->failed ? 1u << 31 : 0);
    case 0x5F6904: return machine->happenedOutside;
    case 0x5F6908: return machine->failed;
    case 0x5F688C: case 0x5F6880: return 0;         // nothing waits
    case 0x5F689C: return 0x0B;
    case 0x5F6C18: return machine->due[DcPadDma] != 0;
    }
    return SYSTEM(address);
}
static void writeSystem(Dreamcast *machine, uint32_t address, uint32_t value) {
    switch (address) {
    case 0x5F6900: machine->happened &= ~value; lookForInterrupts(machine); return;
    case 0x5F6904: return;
    case 0x5F6908: machine->failed &= ~value; lookForInterrupts(machine); return;
    }
    SYSTEM(address) = value;
    if (address >= 0x5F6910 && address < 0x5F693C) lookForInterrupts(machine);
    if (address == 0x5F6808 && value & 1) sendChannelTwo(machine);
    if (address == 0x5F6C18 && value & 1 && SYSTEM(0x5F6C14) & 1) askPads(machine);
    if (address == 0x5F6820 && value & 1) sendSorted(machine);
    if (address >= 0x5F7800 && address < 0x5F7880 && (address & 0x1C) == 0x18 && value & 1 && SYSTEM(address - 4) & 1) sendSound(machine, address & ~0x1Fu);
    if (address == 0x5F7C18 && value & 1 && SYSTEM(0x5F7C14) & 1) sendVideo(machine);
}
static uint32_t readGraphics(Dreamcast *machine, uint32_t address) {
    if (address == 0x5F810C) { // SPG_STATUS
        uint32_t places = GRAPHICS(0x5F80DC), start = places & 0x3FF, end = places >> 16 & 0x3FF;
        int isBlank = start < end ? machine->line >= start && machine->line < end : machine->line >= start || machine->line < end;
        return machine->line | (machine->fields & 1) << 10 | (uint32_t)isBlank << 11 | (uint32_t)(machine->line < 3) << 13;
    }
    return GRAPHICS(address);
}
static void writeGraphics(Dreamcast *machine, uint32_t address, uint32_t value) {
    if (address <= 0x5F8004 || address == 0x5F810C) return;
    if (address >= 0x5F9000 || address == 0x5F8108) if (GRAPHICS(address) != value) machine->paletteMark = ++machine->writes;
    GRAPHICS(address) = value;
    if (address == 0x5F8144 && value >> 31) { machine->listBytes = machine->listKind = machine->volumesAt = machine->volumesEnd = 0; machine->isHalf = 0; GRAPHICS(address) = 0; }
    if (address == 0x5F8148) { machine->film.base = value & 0x7FFFF8; machine->film.count = 0; }
    if (address == 0x5F8014) {
        if (machine->draw) machine->draw(machine, machine->context);
        willHappen(machine, DcRenderVideo, 200000); willHappen(machine, DcRenderIsp, 200000); willHappen(machine, DcRenderDone, 200000);
    }
}

// MARK: - Registers of the processor's parts

static uint32_t readParts(Dreamcast *machine, uint32_t address) {
    if (address >= 0xFFD80000u && address < 0xFFD80030u) {
        bringTimers(machine);
        uint32_t place = address & 0xFF, index = place < 8 ? 0 : (place - 8) / 12, which = place < 8 ? 0 : (place - 8) % 12;
        if (place == 0) return 0;
        if (place == 4) return machine->timersOn;
        if (index > 2) return 0;
        return which == 0 ? machine->timers[index].constant : which == 4 ? machine->timers[index].count : machine->timers[index].control;
    }
    if (address >= 0xFFA00000u && address < 0xFFA00040u) {
        uint32_t index = address >> 4 & 3;
        switch (address & 12) { case 0: return machine->channels[index].from; case 4: return machine->channels[index].to; case 8: return machine->channels[index].count; }
        return machine->channels[index].control;
    }
    switch (address) {
    case 0xFF00001Cu: return machine->cpu.cacheControl;
    case 0xFF000020u: return machine->cpu.trapNumber;
    case 0xFF000024u: return machine->cpu.exceptionCode;
    case 0xFF000028u: return machine->cpu.interruptCode;
    case 0xFF000030u: return 0x040205C1;            // which SH-4 it is
    case 0xFF000038u: return machine->cpu.queueAreas[0];
    case 0xFF00003Cu: return machine->cpu.queueAreas[1];
    case 0xFF800030u: return 0x300;                 // a television cable
    case 0xFFA00040u: return machine->channelControl;
    case 0xFFD00000u: case 0xFFD00004u: case 0xFFD00008u: case 0xFFD0000Cu: return machine->priorities[address >> 2 & 3];
    case 0xFFE80010u: return 0x60;                  // the serial line has sent all
    }
    machine->unknownCount++; machine->unknownAddress = address;
    return 0;
}
static void writeParts(Dreamcast *machine, uint32_t address, uint32_t value) {
    if (address >= 0xFFD80000u && address < 0xFFD80030u) {
        bringTimers(machine);
        uint32_t place = address & 0xFF, index = place < 8 ? 0 : (place - 8) / 12, which = place < 8 ? 0 : (place - 8) % 12;
        if (place == 0) return;
        if (place == 4) { machine->timersOn = value & 7; return; }
        if (index > 2) return;
        if (which == 0) machine->timers[index].constant = value;
        else if (which == 4) machine->timers[index].count = value;
        else { machine->timers[index].control = (value & 0xFF) | (value & machine->timers[index].control & 0x100); lookForInterrupts(machine); }
        return;
    }
    if (address >= 0xFFA00000u && address < 0xFFA00040u) {
        uint32_t index = address >> 4 & 3;
        switch (address & 12) {
        case 0: machine->channels[index].from = value; return;
        case 4: machine->channels[index].to = value; return;
        case 8: machine->channels[index].count = value & 0xFFFFFF; return;
        }
        machine->channels[index].control = (value & ~2u) | (value & machine->channels[index].control & 2);
        lookForInterrupts(machine);
        return;
    }
    switch (address) {
    case 0xFF00001Cu: machine->cpu.cacheControl = value & 0x89AF; return;
    case 0xFF000020u: machine->cpu.trapNumber = value & 0x3FC; return;
    case 0xFF000024u: machine->cpu.exceptionCode = value & 0xFFF; return;
    case 0xFF000028u: machine->cpu.interruptCode = value & 0xFFF; return;
    case 0xFF000038u: machine->cpu.queueAreas[0] = value & 0x1C; return;
    case 0xFF00003Cu: machine->cpu.queueAreas[1] = value & 0x1C; return;
    case 0xFFA00040u: machine->channelControl = value; return;
    case 0xFFD00000u: case 0xFFD00004u: case 0xFFD00008u: case 0xFFD0000Cu: machine->priorities[address >> 2 & 3] = (uint16_t)value; lookForInterrupts(machine); return;
    }
    machine->unknownCount++; machine->unknownAddress = address;
}

// MARK: - The bus

// Texture memory is two halves side by side: the bus of 64 bits takes a word of each in turn, the one of 32 one half after the other.
uint32_t dcVideoPlace(uint32_t address) { return (address & 0x3FFFFC) << 1 | (address >> 22 & 1) << 2 | (address & 3); }

static uint8_t *memoryAt(Dreamcast *machine, uint32_t address) { // of 29 bits; NULL: no memory
    switch (address >> 24) {
    case 0x04: case 0x06: return machine->video + (address & (DC_VIDEO - 1));
    case 0x05: case 0x07: return machine->video + dcVideoPlace(address & (DC_VIDEO - 1));
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: return machine->ram + (address & (DC_RAM - 1));
    case 0x00: if (address >= 0x00800000 && address < 0x00A00000) return machine->sound + (address & (DC_SOUND - 1)); break;
    }
    return NULL;
}
static uint32_t readBoard(void *board, uint32_t address, int size) {
    Dreamcast *machine = board;
    uint32_t value = 0, place = address & 0x1FFFFFFF, mask = size == 4 ? 0xFFFFFFFFu : (1u << size * 8) - 1;
    if (address >= 0xE0000000u) return address >= 0xFF000000u ? readParts(machine, address) & mask : 0;
    if (address >> 26 == 0x1F) return 0;
    const uint8_t *from = memoryAt(machine, place);
    if (from) { memcpy(&value, from, (size_t)size); return value; }
    if (place >= 0x5F6000 && place < 0x5F8000) return readSystem(machine, place & ~3u) >> (place & 3) * 8 & mask;
    if (place >= 0x5F8000 && place < 0x5FA000) return readGraphics(machine, place & ~3u) >> (place & 3) * 8 & mask;
    if (place >= 0x200000 && place < 0x200000 + ROM_FLASH) { memcpy(&value, machine->flash + (place - 0x200000), (size_t)size); return value; }
    if (place == 0x710000 || place == 0x710004) { uint32_t seconds = machine->clock + (uint32_t)(machine->cpu.steps / DC_CLOCK); return place & 4 ? seconds & 0xFFFF : seconds >> 16; }
    if (place >= 0x700000 && place < 0x710000) return aicaRead(&machine->aica, place & 0xFFFF, size);
    machine->unknownCount++; machine->unknownAddress = address;
    return 0;
}
static void writeBoard(void *board, uint32_t address, uint32_t value, int size) {
    Dreamcast *machine = board;
    uint32_t place = address & 0x1FFFFFFF;
    if (address >= 0xE0000000u) { if (address >= 0xFF000000u) writeParts(machine, address, value); return; }      // under that: the cache's own tables
    uint8_t *to = memoryAt(machine, place);
    if (to) { memcpy(to, &value, (size_t)size); if (place >> 26 == 1) markVideo(machine, (uint32_t)(to - machine->video)); return; }
    if (place >= 0x5F6000 && place < 0x5F8000) { writeSystem(machine, place & ~3u, value); return; }
    if (place >= 0x5F8000 && place < 0x5FA000) { writeGraphics(machine, place & ~3u, value); return; }
    if (place >= ROM_CALLS && place < ROM_CALLS + 32) { romCall(machine, (place - ROM_CALLS) / 4); return; }
    if (place >= 0x710000 && place < 0x71000C) return;      // the clock is not set from here
    if (place >= 0x700000 && place < 0x710000) { aicaWrite(&machine->aica, place & 0xFFFF, value, size); lookForSound(machine); return; }
    machine->unknownCount++; machine->unknownAddress = address;
}
static void writeOut(Dreamcast *machine, uint32_t address, const uint32_t words[8]) { // to what is no main memory
    uint32_t place = address & 0x1FFFFFE0;
    if (place >> 26 == 4) { // the accelerator: lists, pictures of films, or straight into texture memory
        if (place & 0x01000000) { memcpy(machine->video + (place & (DC_VIDEO - 1)), words, 32); markVideo(machine, place); }
        else if (place & 0x00800000) tellFilm(machine, words);
        else tellAccelerator(machine, words);
        return;
    }
    for (uint32_t index = 0; index < 8; index++) writeBoard(machine, place + index * 4, words[index], 4);
}
static void burstBoard(void *board, uint32_t address, const uint32_t words[8]) { writeOut(board, address, words); }

// MARK: - All of it

Dreamcast *dcOpen(void) {
    Dreamcast *machine = calloc(1, sizeof *machine);
    if (!machine) return NULL;
    machine->ram = calloc(1, DC_RAM + 8); machine->video = calloc(1, DC_VIDEO); machine->sound = calloc(1, DC_SOUND); machine->list = malloc(DC_LIST); machine->flash = malloc(ROM_FLASH); machine->card = malloc(DC_CARD);
    if (!machine->ram || !machine->video || !machine->sound || !machine->list || !machine->flash || !machine->card) { dcClose(machine); return NULL; }
    romMakeFlash(machine->flash);
    dcMakeCard(machine->card);
    machine->code = sh4MakeCode();
    return machine;
}
void dcClose(Dreamcast *machine) {
    if (!machine) return;
    sh4FreeCode(machine->code);
    free(machine->ram); free(machine->video); free(machine->sound); free(machine->list); free(machine->flash); free(machine->card); free(machine);
}

int dcStart(Dreamcast *machine, const void *program, size_t byteCount) {
    static const Sh4Bus bus = { readBoard, writeBoard, burstBoard };
    if (byteCount > DC_RAM - 0x10000) return 0;
    Dreamcast empty = { .code = machine->code, .ram = machine->ram, .video = machine->video, .sound = machine->sound, .list = machine->list, .draw = machine->draw, .context = machine->context, .flash = machine->flash, .card = machine->card, .cardChanges = machine->cardChanges, .hasPacks = machine->hasPacks, .disc = machine->disc, .clock = machine->clock };
    empty.writes = machine->writes + 1;
    for (int port = 0; port < 4; port++) { empty.rumbles[port].stop = 19; empty.rumbles[port].count = machine->rumbles[port].count + 1; }     // 5 seconds; and they stand still
    memcpy(empty.pads, machine->pads, sizeof empty.pads);
    *machine = empty;
    memset(machine->ram, 0, DC_RAM); memset(machine->video, 0, DC_VIDEO); memset(machine->sound, 0, DC_SOUND);
    for (uint32_t page = 0; page < DC_VIDEO >> 12; page++) machine->videoMarks[page] = machine->writes;
    machine->paletteMark = machine->writes;
    aicaReset(&machine->aica, machine->sound);
    romPutCalls(machine);
    memcpy(machine->ram + 0x10000, program, byteCount);
    GRAPHICS(0x5F8000) = 0x17FD11DB; GRAPHICS(0x5F8004) = 0x11;
    GRAPHICS(0x5F80CC) = 0x00150104; GRAPHICS(0x5F80D0) = 0x100; GRAPHICS(0x5F80D8) = 0x01060359; GRAPHICS(0x5F80DC) = 0x00120102;      // NTSC
    for (int index = 0; index < 3; index++) machine->timers[index].constant = machine->timers[index].count = 0xFFFFFFFF;
    sh4Reset(&machine->cpu, machine->ram, machine, &bus);
    sh4UseCode(&machine->cpu, machine->code);
    machine->cpu.skipsWaiting = 1;
    sh4SetStatus(&machine->cpu, Sh4Supervisor | Sh4Mask);
    machine->cpu.pc = 0x8C010000; machine->cpu.vbr = 0x8C00F400; machine->cpu.r[15] = 0x8C00F400;
    return 1;
}

static uint32_t halfAt(const uint8_t *bytes) { return bytes[0] | (uint32_t)bytes[1] << 8; }
static uint32_t wordAt(const uint8_t *bytes) { return halfAt(bytes) | halfAt(bytes + 2) << 16; }
int dcLoad(Dreamcast *machine, const void *file, size_t byteCount, char *problem, size_t room) {
    const uint8_t *bytes = file;
    if (!byteCount) { snprintf(problem, room, "It is empty."); return 0; }
    if (byteCount < 4 || memcmp(bytes, "\177ELF", 4) != 0) { if (dcStart(machine, file, byteCount)) return 1; snprintf(problem, room, "It is larger than the Dreamcast's memory."); return 0; }
    if (byteCount < 52 || bytes[4] != 1 || bytes[5] != 1 || halfAt(bytes + 18) != 42) { snprintf(problem, room, "It is a program for another processor."); return 0; }
    uint32_t table = wordAt(bytes + 28), size = halfAt(bytes + 42), count = halfAt(bytes + 44), parts = 0;
    dcStart(machine, "", 0);
    for (uint32_t index = 0; index < count; index++) {
        uint64_t at = (uint64_t)table + (uint64_t)index * size;
        if (size < 32 || at + 32 > byteCount) { snprintf(problem, room, "It is not whole."); return 0; }
        uint32_t from = wordAt(bytes + at + 4), to = wordAt(bytes + at + 8), length = wordAt(bytes + at + 16), all = wordAt(bytes + at + 20), place = to & (DC_RAM - 1);
        if (wordAt(bytes + at) != 1 || !all) continue;
        if ((to & 0x1C000000) != 0x0C000000 || length > all || all > DC_RAM - place) { snprintf(problem, room, "It wants to be where the Dreamcast has no memory."); return 0; }
        if ((uint64_t)from + length > byteCount) { snprintf(problem, room, "It is not whole."); return 0; }
        memcpy(machine->ram + place, bytes + from, length);
        parts++;
    }
    if (!parts) { snprintf(problem, room, "There is no program in it."); return 0; }
    machine->cpu.pc = wordAt(bytes + 24);
    return 1;
}

// By the disc's number and version. The program writes its 320 itself when it begins.
static uint32_t wideAt(const uint8_t *head) {
    static const struct { const char *name; uint32_t at; } known[] = { { "MK-51035  V1.004", 0x2B08B0 } };        // Crazy Taxi, America
    for (size_t index = 0; index < sizeof known / sizeof known[0]; index++) if (memcmp(head + 0x40, known[index].name, 16) == 0) return known[index].at;
    return 0;
}
static void widen(Dreamcast *machine) {
    const float usual = 320, squeezed = 240, *from = machine->isWide ? &usual : &squeezed, *to = machine->isWide ? &squeezed : &usual;
    if (machine->wideAt && memcmp(machine->ram + machine->wideAt, from, 4) == 0) memcpy(machine->ram + machine->wideAt, to, 4);
}

int dcBoot(Dreamcast *machine, char *problem, size_t room) {
    const DiscTrack *track = machine->disc ? discDataTrack(machine->disc) : NULL;
    uint8_t head[16 * DISC_SECTOR];
    char name[17];
    uint32_t sector, byteCount;
    if (!track) { snprintf(problem, room, "There are no data on this disc."); return 0; }
    for (uint32_t index = 0; index < 16; index++) if (!discRead(machine->disc, track->start + index, head + index * DISC_SECTOR)) { snprintf(problem, room, "The disc is not whole."); return 0; }
    if (memcmp(head, "SEGA SEGAKATANA ", 16) != 0) { snprintf(problem, room, "It is no disc for the Dreamcast."); return 0; }
    memcpy(name, head + 0x60, 16); name[16] = 0;
    for (int index = 15; index >= 0 && name[index] == ' '; index--) name[index] = 0;
    if (!discFind(machine->disc, name, &sector, &byteCount)) { snprintf(problem, room, "Its program %s is not on it.", name); return 0; }
    if (byteCount > DC_RAM - 0x10000 - DISC_SECTOR) { snprintf(problem, room, "Its program is larger than the memory."); return 0; }
    dcStart(machine, "", 0);
    memcpy(machine->ram + 0x8000, head, sizeof head);
    machine->wideAt = wideAt(head);
    for (uint32_t done = 0; done < byteCount; done += DISC_SECTOR) if (!discRead(machine->disc, sector + done / DISC_SECTOR, machine->ram + 0x10000 + done)) { snprintf(problem, room, "Its program is not whole."); return 0; }
    return 1;
}

void dcRunField(Dreamcast *machine) {
    uint32_t field = machine->fields;
    widen(machine);
    while (machine->fields == field && !machine->cpu.stopped) {
        uint64_t now = machine->cpu.steps, until = machine->lineAt + lineSteps(machine);
        for (int event = 0; event < DC_EVENTS; event++) {
            if (!machine->due[event]) continue;
            if (machine->due[event] <= now) happens(machine, event); else if (machine->due[event] < until) until = machine->due[event];
        }
        if (until > now + 500) until = now + 500;        // so that timers are not late by more
        if (until > now) sh4Run(&machine->cpu, until - now);
        bringTimers(machine);
        uint32_t samples = (uint32_t)((machine->cpu.steps * AICA_RATE - machine->soundAt) / DC_CLOCK);
        if (samples) { machine->soundAt += (uint64_t)samples * DC_CLOCK; aicaRun(&machine->aica, samples); lookForSound(machine); }
        while (machine->cpu.steps >= machine->lineAt + lineSteps(machine)) nextLine(machine);
    }
}
