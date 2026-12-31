// The Emotion Engine's DMA, and where most of it goes: the GIF, which the Graphics Synthesizer hangs on, and the VIFs, which fill the
// vector units' memory.
#include "Ps2.h"

// MARK: - The GIF

static int isReady(const Ps2 *machine, int path) {
    if (machine->gifActive) return machine->gifActive == path || path == 1;
    return path != 3 || !(machine->isGifMasked || machine->gifMode & 1);
}
// one: how far the path's packet is. isKicked: it is the vector unit's, which has its turn when it likes, and may be another thread.
static uint32_t takeQuads(Ps2 *machine, GifPath *one, int path, int isKicked, const uint8_t *quads, uint32_t count) {
    Gs *gs = &machine->gs;
    void (*send)(Gs *, const GsRecord *, const uint8_t *) = isKicked ? gsPass : gsDo;
    uint32_t used = 0;
    while (used < count) {
        if (!isKicked && !isReady(machine, path)) return used;
        uint64_t quad[2];
        memcpy(quad, quads + used * 16, 16);
        if (!one->left) {
            used++;
            one->left = quad[0] & 0x7FFF; one->isLast = quad[0] >> 15 & 1; one->way = quad[0] >> 58 & 3;
            one->nameCount = quad[0] >> 60 ? (uint32_t)(quad[0] >> 60) : 16; one->names = quad[1]; one->name = 0;
            if (!isKicked) machine->gifActive = path;
            if (one->left) send(gs, &(GsRecord){ .kind = GsStart, .value = quad[0] >> 46 & 1 && one->way == 0 ? (quad[0] >> 47 & 0x7FF) | 1ull << 63 : 0 }, NULL);
        } else {
            // As much as there is of it, in one piece.
            uint64_t registers = (uint64_t)one->left * one->nameCount - one->name, wanted = one->way == 0 ? registers : one->way == 1 ? (registers + 1) / 2 : one->left;
            uint32_t some = count - used < wanted ? count - used : (uint32_t)wanted;
            const uint8_t *data = quads + used * 16;
            GsRecord record = { one->way == 0 ? GsPackedRun : one->way == 1 ? GsListRun : GsImageRun, some, one->name, one->nameCount, one->names, 0 };
            if (one->way >= 2) one->left -= some;
            else {
                uint64_t passed = one->way == 0 ? some : some * 2 < registers ? some * 2 : registers;
                record.value = passed;
                for (uint32_t index = 0, name = one->name; one->way == 0 && index < some; index++) { // what is for the main processor
                    if ((one->names >> name * 4 & 15) == 0xE) { memcpy(quad, data + index * 16, 16); if ((quad[1] & 0xFF) >= 0x60 && (quad[1] & 0xFF) <= 0x62) (isKicked ? gsLateSignal : gsSignal)(gs, quad[1] & 0xFF, quad[0]); }
                    if (++name == one->nameCount) name = 0;
                }
                passed += one->name;
                one->left -= (uint32_t)(passed / one->nameCount); one->name = (uint32_t)(passed % one->nameCount);
            }
            send(gs, &record, data);
            used += some;
        }
        if (!one->left && one->isLast) { if (isKicked) return used; machine->gifActive = 0; }
    }
    return used;
}
uint32_t ps2Gif(Ps2 *machine, int path, const uint8_t *quads, uint32_t count) { return takeQuads(machine, &machine->gif[path - 1], path, 0, quads, count); }
void ps2Kick(void *board, uint32_t place) { // the vector unit's memory goes round
    Ps2 *machine = board;
    const Vu *vu = &machine->vu[1];
    uint32_t left = 1024;
    machine->kicked.left = 0;
    while (left) {
        place &= vu->memoryMask;
        uint32_t room = (vu->memoryMask + 1 - place) / 16, some = room < left ? room : left, used = takeQuads(machine, &machine->kicked, 1, 1, vu->memory + place, some);
        place += used * 16; left -= used;
        if (!machine->kicked.left && machine->kicked.isLast) return;
    }
}

// MARK: - The VIFs

// Where the second VIF's work is done by another thread, `vif` is one of two: this side's only knows how long commands are and what its
// registers say, and hands the words on.
static int isAhead(const Ps2 *machine, const Vif *vif) { return machine->gs.front && vif == &machine->vif[1]; }
static void startVu(Ps2 *machine, Vif *vif, int number, uint32_t place, int goesOn) {
    Vu *vu = &machine->vu[number];
    vif->itop = vif->itops;
    int isAlone = !isAhead(machine, vif);
    if (isAlone) vu->itop = vif->itop;
    if (number) {
        vif->top = vif->tops;
        if (isAlone) vu->top = vif->top;
        vif->tops = vif->isDoubled ? vif->base : (vif->base + vif->offset) & 0x3FF;
        vif->isDoubled ^= 1;
    }
    if (!isAlone) return;
    if (goesOn) vu->isRunning = 1; else vuStart(vu, place);
    if (vuRun(vu, 8000000)) { vu->isRunning = 0; ps2Unknown(machine, 0x11008000); }
}

static void putElement(Ps2 *machine, Vif *vif, int number, const uint32_t from[4], int isFilled) {
    Vu *vu = &machine->vu[number];
    uint32_t wide = vif->cycle >> 8 & 0xFF, all = vif->cycle & 0xFF, row = vif->step < 3 ? vif->step : 3, kind = vif->code >> 24 & 15, isMasked = vif->code >> 28 & 1;
    Quad to;
    uint8_t *place = vu->memory + (vif->address * 16 & vu->memoryMask);
    memcpy(&to, place, 16);
    for (uint32_t part = 0; part < 4; part++) {
        uint32_t how = isMasked ? vif->mask >> (row * 4 + part) * 2 & 3 : 0, value = isFilled ? to.w[part] : from[part];
        if (how == 3) continue;
        if (how == 1) value = vif->row[part]; else if (how == 2) value = vif->column[row];
        else if (kind != 15 && !isFilled) { if (vif->mode == 1) value += vif->row[part]; else if (vif->mode == 2) value = vif->row[part] += value; else if (vif->mode == 3) vif->row[part] = value; }
        to.w[part] = value;
    }
    memcpy(place, &to, 16);
    vif->address++; vif->step++; vif->elements--;
    if (!wide) wide = 256;
    if (vif->step >= wide) { if (all > wide) vif->address += all - wide; vif->step = 0; }
}
static void unpack(Ps2 *machine, Vif *vif, int number) { // what is in `rest`, as far as it goes
    uint32_t kind = vif->code >> 24 & 15, count = (kind >> 2) + 1, size = 4u >> (kind & 3), bytes = kind == 15 ? 2 : count * size, isUnsigned = vif->code >> 14 & 1, wide = vif->cycle >> 8 & 0xFF, all = vif->cycle & 0xFF;
    while (vif->elements) {
        uint32_t values[4] = { 0 };
        if (wide > all && vif->step >= all) { putElement(machine, vif, number, values, 1); continue; }
        if (vif->held < bytes) return;
        if (kind == 15) {
            uint32_t color = vif->rest[0] | (uint32_t)vif->rest[1] << 8;
            values[0] = color << 3 & 0xF8; values[1] = color >> 2 & 0xF8; values[2] = color >> 7 & 0xF8; values[3] = color >> 8 & 0x80;
        } else for (uint32_t part = 0; part < count; part++) {
            uint32_t value = 0;
            memcpy(&value, vif->rest + part * size, size);
            if (!isUnsigned && size == 2) value = (uint32_t)(int32_t)(int16_t)value; else if (!isUnsigned && size == 1) value = (uint32_t)(int32_t)(int8_t)value;
            values[part] = value;
        }
        if (count == 1 && kind != 15) values[1] = values[2] = values[3] = values[0]; else if (count == 2) { values[2] = values[0]; values[3] = values[1]; }
        putElement(machine, vif, number, values, 0);
        vif->held -= bytes;
        memmove(vif->rest, vif->rest + bytes, vif->held);
    }
}

static int isForUnit(uint32_t command) { return (command >= 0x01 && command <= 0x05) || (command >= 0x14 && command < 0x50) || command >= 0x60; }
static void handOn(Ps2 *machine, const uint32_t *words, uint32_t count) {
    while (count) {
        uint32_t whole[256], some = count < 256 ? count : 256;
        memcpy(whole, words, some * 4);
        gsDo(&machine->gs, &(GsRecord){ .kind = GsUnitWords, .quads = (some + 3) / 4, .value = some }, (const uint8_t *)whole);
        words += some; count -= some;
    }
}

// The beginning of a command. 0: it has to wait.
static int begin(Ps2 *machine, Vif *vif, int number, uint32_t code) {
    uint32_t command = code >> 24 & 0x7F, count = code >> 16 & 0xFF;
    if ((command == 0x11 || command == 0x13) && number && (machine->gifActive == 2 || (machine->gifActive == 3 && command == 0x13 && machine->dma[2].control & 0x100))) return 0;
    if ((command == 0x50 || command == 0x51) && machine->gifActive == 3) return 0;
    vif->code = code; vif->left = 0;
    switch (command) {
    case 0x00: case 0x10: case 0x11: case 0x13: break;
    case 0x01: vif->cycle = code & 0xFFFF; break;
    case 0x02: vif->offset = code & 0x3FF; vif->isDoubled = 0; vif->tops = vif->base; break;
    case 0x03: vif->base = code & 0x3FF; break;
    case 0x04: vif->itops = code & 0x3FF; break;
    case 0x05: vif->mode = code & 3; break;
    case 0x06: machine->isGifMasked = code >> 15 & 1; break;
    case 0x07: vif->mark = code & 0xFFFF; break;
    case 0x14: case 0x15: startVu(machine, vif, number, code & 0xFFFF, 0); break;
    case 0x17: startVu(machine, vif, number, 0, 1); break;
    case 0x20: vif->left = 1; break;
    case 0x30: case 0x31: vif->left = 4; break;
    case 0x4A: vif->left = (count ? count : 256) * 2; vif->address = (code & 0xFFFF) * 8; break;
    case 0x50: case 0x51: vif->left = ((code & 0xFFFF) ? code & 0xFFFF : 0x10000) * 4; vif->held = 0; break;
    default:
        if (command < 0x60) { ps2Unknown(machine, 0x10003C80); break; }
        {
            uint32_t kind = code >> 24 & 15, size = kind == 15 ? 2 : ((kind >> 2) + 1) * (4u >> (kind & 3)), wide = vif->cycle >> 8 & 0xFF, all = vif->cycle & 0xFF, read;
            vif->elements = count ? count : 256; vif->step = vif->held = 0;
            read = wide <= all || !wide ? vif->elements : all * (vif->elements / wide) + (vif->elements % wide < all ? vif->elements % wide : all);
            vif->address = (code & 0x3FF) + (number && code >> 15 & 1 ? vif->tops : 0);
            vif->left = (read * size + 3) / 4;
            if (!vif->left && !isAhead(machine, vif)) unpack(machine, vif, number);
        }
        break;
    }
    vif->isActive = vif->left != 0;
    if (isAhead(machine, vif) && isForUnit(command)) handOn(machine, &code, 1);
    return 1;
}
static uint32_t goOn(Ps2 *machine, Vif *vif, int number, const uint32_t *words, uint32_t count) { // the command's data
    uint32_t command = vif->code >> 24 & 0x7F, some = count < vif->left ? count : vif->left;
    if (isAhead(machine, vif) && isForUnit(command)) {
        handOn(machine, words, some);
        if (command == 0x20) vif->mask = words[0];
    } else if (command >= 0x60) {
        for (uint32_t index = 0; index < some; index++) { memcpy(vif->rest + vif->held, &words[index], 4); vif->held += 4; unpack(machine, vif, number); if (!vif->elements) vif->held = 0; }
    } else if (command == 0x50 || command == 0x51) {
        for (uint32_t index = 0; index < some;) {
            if (!vif->held && some - index >= 4) {
                uint32_t quads = (some - index) / 4, taken = ps2Gif(machine, 2, (const uint8_t *)(words + index), quads);
                index += taken * 4;
                if (taken < quads) { some = index; break; }
            } else {
                memcpy(vif->rest + vif->held, &words[index], 4);
                if (vif->held == 12 && !ps2Gif(machine, 2, vif->rest, 1)) { some = index; break; }
                vif->held = (vif->held + 4) & 15; index++;
            }
        }
    } else for (uint32_t index = 0; index < some; index++) switch (command) {
        case 0x20: vif->mask = words[index]; break;
        case 0x30: vif->row[4 - vif->left + index] = words[index]; break;
        case 0x31: vif->column[4 - vif->left + index] = words[index]; break;
        case 0x4A: memcpy(machine->vu[number].program + (vif->address & machine->vu[number].programMask), &words[index], 4); vif->address += 4; machine->vu[number].isNewProgram = 1; break;
    }
    vif->left -= some;
    if (!vif->left) vif->isActive = 0;
    return some;
}
uint32_t ps2Vif(Ps2 *machine, int number, const uint32_t *words, uint32_t count) {
    Vif *vif = &machine->vif[number];
    uint32_t used = 0;
    while (used < count && !vif->isStopped) {
        if (vif->isActive) {
            uint32_t some = goOn(machine, vif, number, words + used, count - used);
            used += some;
            if (!some) break;
        } else {
            if (!begin(machine, vif, number, words[used])) break;
            if (words[used++] >> 31) vif->wantsStop = 1;
        }
        if (vif->wantsStop && !vif->isActive) { vif->wantsStop = 0; vif->isStopped = 1; ps2Interrupt(machine, 4 + number); }
    }
    return used;
}
void ps2UnitWords(void *board, const uint32_t *words, uint32_t count) { // from this side's VIF; nothing in it waits
    Ps2 *machine = board;
    for (uint32_t used = 0; used < count;) {
        if (machine->behind.isActive) used += goOn(machine, &machine->behind, 1, words + used, count - used); else begin(machine, &machine->behind, 1, words[used++] & 0x7FFFFFFF);
    }
}
uint32_t ps2VifRead(Ps2 *machine, uint32_t address) {
    const Vif *vif = &machine->vif[address >> 10 & 1];
    uint32_t number = address >> 4 & 31;
    if (number >= 16 && isAhead(machine, vif)) { gsFinish(&machine->gs); vif = &machine->behind; }
    if (number >= 16) return number < 20 ? vif->row[number & 3] : number < 24 ? vif->column[number & 3] : 0;
    switch (number) {
    case 0: return (vif->isActive ? 1 : 0) | (uint32_t)(vif->mark >> 16) << 6 | (uint32_t)vif->isDoubled << 7 | (vif->isStopped ? 1u << 10 | 1u << 11 : 0) | (address & 0x400 && machine->gs.bus & 1 ? 1u << 23 | 16u << 24 : 0);
    case 2: return vif->errors;
    case 3: return vif->mark & 0xFFFF;
    case 4: return vif->cycle;
    case 5: return vif->mode;
    case 6: return vif->elements;
    case 7: return vif->mask;
    case 8: return vif->code;
    case 9: return vif->itops;
    case 10: return vif->base;
    case 11: return vif->offset;
    case 12: return vif->tops;
    case 13: return vif->itop;
    case 14: return vif->top;
    }
    return 0;
}
void ps2VifWrite(Ps2 *machine, uint32_t address, uint32_t value) {
    int which = address >> 10 & 1;
    Vif *vif = &machine->vif[which];
    uint32_t number = address >> 4 & 31;
    if (isAhead(machine, vif) && (number >= 16 || (number == 1 && value & 1))) { // both sides have these
        gsFinish(&machine->gs);
        if (number == 1) memset(&machine->behind, 0, sizeof machine->behind); else if (number < 24) (number < 20 ? machine->behind.row : machine->behind.column)[number & 3] = value;
    }
    if (number == 1) {
        if (value & 1) memset(vif, 0, sizeof *vif);
        if (value & 6) vif->isStopped = 1;
        if (value & 8) vif->isStopped = 0;
    } else if (number == 2) vif->errors = value & 7;
    else if (number == 3) vif->mark = value & 0xFFFF;
    else if (number >= 16 && number < 20) vif->row[number & 3] = value;
    else if (number >= 20 && number < 24) vif->column[number & 3] = value;
}

// MARK: - Between both halves

int ps2QueuePut(Ps2Queue *queue, uint32_t word) { if (queue->count == 64) return 0; queue->words[(queue->first + queue->count++) & 63] = word; return 1; }
uint32_t ps2QueueTake(Ps2Queue *queue) { uint32_t word = queue->words[queue->first]; queue->first = (queue->first + 1) & 63; queue->count--; return word; }

// MARK: - The channels

enum { ToVif0, Vif1, ToGif, FromPictures, ToPictures, FromSide, ToSide, BothSides, FromScratch, ToScratch };
static int channelAt(uint32_t address) {
    if (address < 0x1000B000) return (int)(address >> 12) - 0x10008;
    if (address < 0x1000C000) return address & 0x400 ? ToPictures : FromPictures;
    if (address < 0x1000D000) return FromSide + (int)(address >> 10 & 3);
    return address & 0x400 ? ToScratch : FromScratch;
}
uint32_t ps2DmaRead(Ps2 *machine, uint32_t address) {
    if (address >= 0x1000E000) switch (address) {
        case 0x1000E000: return machine->dmaControl;
        case 0x1000E010: return machine->dmaStatus;
        case 0x1000E020: return machine->dmaPriority;
        case 0x1000E030: return machine->dmaSkip;
        case 0x1000E040: return machine->dmaRingSize;
        case 0x1000E050: return machine->dmaRing;
        case 0x1000E060: return machine->dmaStall;
        default: return 0;
    }
    int number = channelAt(address);
    if (number < 0 || number > 9) return 0;
    const Ps2Dma *channel = &machine->dma[number];
    switch (address >> 4 & 15) { case 0: return channel->control; case 1: return channel->place; case 2: return channel->count; case 3: return channel->tag; case 4: return channel->stack[0]; case 5: return channel->stack[1]; case 8: return channel->inside; }
    return 0;
}
void ps2DmaWrite(Ps2 *machine, uint32_t address, uint32_t value) {
    if (address >= 0x1000E000) {
        switch (address) {
        case 0x1000E000: machine->dmaControl = value; break;
        case 0x1000E010: machine->dmaStatus = ((machine->dmaStatus & 0xFFFF) & ~value) | ((machine->dmaStatus ^ value) & 0x63FF0000); ps2LookAtInterrupts(machine); break;
        case 0x1000E020: machine->dmaPriority = value; break;
        case 0x1000E030: machine->dmaSkip = value; break;
        case 0x1000E040: machine->dmaRingSize = value & 0x7FFFFFF0; break;
        case 0x1000E050: machine->dmaRing = value & 0x7FFFFFF0; break;
        case 0x1000E060: machine->dmaStall = value; break;
        }
        return;
    }
    int number = channelAt(address);
    if (number < 0 || number > 9) return;
    Ps2Dma *channel = &machine->dma[number];
    switch (address >> 4 & 15) {
    case 0:
        if (channel->control & 0x100) { channel->control = (channel->control & ~0x100u) | (value & 0x100); return; }       // while it runs it can only be stopped
        channel->control = value;
        if (value & 0x100) { channel->isStarted = 0; channel->used = channel->tagLeft = 0; machine->ee.until = 0; }       // it begins at once: programs change what is behind it soon
        break;
    case 1: channel->place = value & ~15u; break;
    case 2: channel->count = value & 0xFFFF; break;
    case 3: channel->tag = value & ~15u; break;
    case 4: channel->stack[0] = value & ~15u; break;
    case 5: channel->stack[1] = value & ~15u; break;
    case 8: channel->inside = value & 0x3FF0; break;
    }
}
static uint8_t *placeAt(Ps2 *machine, uint32_t address, uint32_t *room) { // room: how many quads lie there one after the other
    if (address >> 31 || (address & 0x70000000) == 0x70000000) { *room = (0x4000 - (address & 0x3FF0)) / 16; return machine->scratch + (address & 0x3FF0); }
    address &= 0x1FFFFFF0;
    if (address >= 0x11000000 && address < 0x11010000) { *room = 1; uint32_t place = address & 0xFFFF; if (place >= 0x8000) gsFinish(&machine->gs); return machine->vuMemory + (place < 0x4000 ? place & 0xFFF : place < 0x8000 ? 0x1000 + (place & 0xFFF) : place - 0x6000); }
    *room = (PS2_RAM - (address & (PS2_RAM - 16))) / 16;
    return machine->ram + (address & (PS2_RAM - 16));
}
static void finish(Ps2 *machine, int number) {
    machine->dma[number].control &= ~0x100u;
    machine->dmaStatus |= 1u << number;
    ps2LookAtInterrupts(machine);
}
// How the next piece is found, by a tag that lies in memory. `isGiven`: it came with the data.
static void useTag(Ps2 *machine, int number, uint64_t tag) {
    Ps2Dma *channel = &machine->dma[number];
    uint32_t id = tag >> 28 & 7, address = (uint32_t)(tag >> 32) & ~15u;
    channel->control = (channel->control & 0xFFFF) | ((uint32_t)tag & 0xFFFF0000u);
    channel->count = tag & 0xFFFF;
    channel->isEnding = tag >> 31 & 1 && channel->control & 0x80;
    if (number == FromSide || number == FromScratch) { channel->place = address; if (id == 7) channel->isEnding = 1; return; }
    uint32_t next = channel->tag + 16;
    switch (id) {
    case 0: channel->place = address; channel->tag = next; channel->isEnding = 1; break;
    case 1: channel->place = next; channel->tag = next + channel->count * 16; break;
    case 2: channel->place = next; channel->tag = address; break;
    case 3: case 4: channel->place = address; channel->tag = next; break;
    case 5: {
        uint32_t depth = channel->control >> 4 & 3;
        channel->place = next; channel->tag = address;
        if (depth < 2) { channel->stack[depth] = next + channel->count * 16; channel->control += 16; }
        break;
    }
    case 6: {
        uint32_t depth = channel->control >> 4 & 3;
        channel->place = next;
        if (depth) { channel->tag = channel->stack[depth - 1]; channel->control -= 16; } else channel->isEnding = 1;
        break;
    }
    case 7: channel->place = next; channel->isEnding = 1; break;
    }
}
static int drainOf(const Ps2 *machine) { uint32_t which = machine->dmaControl >> 2 & 3; return which == 2 ? Vif1 : which == 3 ? ToGif : -1; }

static void runChannel(Ps2 *machine, int number, uint32_t budget) {
    Ps2Dma *channel = &machine->dma[number];
    uint32_t way = channel->control >> 2 & 3, room;
    int isDrain = number == drainOf(machine);
    if (!channel->isStarted) { // what is left of a chain goes on
        uint32_t id = channel->control >> 28 & 7;
        channel->isStarted = 1;
        channel->isEnding = way != 1 || (channel->count && number != FromSide && (id == 0 || id == 7));
    }
    while (budget) {
        if (channel->tagLeft) {
            channel->tagLeft -= (int)ps2Vif(machine, number, channel->tagWords + 2 - channel->tagLeft, (uint32_t)channel->tagLeft);
            if (channel->tagLeft) return;
        }
        if (!channel->count) {
            uint64_t tag;
            if (channel->isEnding) { finish(machine, number); return; }
            if (number == FromSide) {
                if (machine->sif[0].count < 4) return;
                tag = ps2QueueTake(&machine->sif[0]); tag |= (uint64_t)ps2QueueTake(&machine->sif[0]) << 32;
                ps2QueueTake(&machine->sif[0]); ps2QueueTake(&machine->sif[0]);
            } else if (number == FromScratch) { memcpy(&tag, machine->scratch + (channel->inside & 0x3FF0), 8); channel->inside = (channel->inside + 16) & 0x3FF0; }
            else {
                if (isDrain) {
                    if (channel->tag == machine->dma[FromScratch].place) { if (!(machine->dmaStatus & 0x4000)) { machine->dmaStatus |= 0x4000; ps2LookAtInterrupts(machine); } return; }
                    channel->tag = machine->dmaRing | (channel->tag & machine->dmaRingSize);
                }
                const uint8_t *from = placeAt(machine, channel->tag, &room);
                memcpy(&tag, from, 8);
                if (channel->control & 0x40 && number <= Vif1) { memcpy(channel->tagWords, from + 8, 8); channel->tagLeft = 2; }
            }
            useTag(machine, number, tag);
            if (isDrain && ((tag >> 28 & 7) == 1 || (tag >> 28 & 7) == 2 || (tag >> 28 & 7) == 7)) channel->place = machine->dmaRing | (channel->place & machine->dmaRingSize);
            budget--;
            continue;
        }
        if (isDrain && way == 1 && channel->place - machine->dmaRing <= machine->dmaRingSize) {
            channel->place = machine->dmaRing | (channel->place & machine->dmaRingSize);
            if (channel->place == machine->dma[FromScratch].place) return;
        }
        // References to what another channel is still bringing wait for that.
        if ((channel->control >> 28 & 7) == 4 && way == 1 && (machine->dmaControl >> 6 & 3) == (uint32_t)(number == Vif1 ? 1 : number == ToGif ? 2 : number == ToSide ? 3 : 4) && channel->place >= machine->dmaStall) {
            if (!(machine->dmaStatus & 0x2000)) { machine->dmaStatus |= 0x2000; ps2LookAtInterrupts(machine); }
            return;
        }
        uint8_t *memory = placeAt(machine, channel->place, &room);
        uint32_t some = channel->count < budget ? channel->count : budget, done;
        if (some > room) some = room;
        if (isDrain && way == 1) some = 1;
        switch (number) {
        case ToVif0: case Vif1:
            if (number == Vif1 && !(channel->control & 1)) { gsDownload(&machine->gs, memory, some * 16); done = some; break; }
            done = channel->used + ps2Vif(machine, number, (const uint32_t *)(void *)memory + channel->used, some * 4 - channel->used);
            channel->used = done & 3; done /= 4;
            break;
        case ToGif: done = ps2Gif(machine, 3, memory, some); break;
        case FromSide:
            if (machine->sif[0].count < 4) return;
            for (int index = 0; index < 4; index++) { uint32_t word = ps2QueueTake(&machine->sif[0]); memcpy(memory + index * 4, &word, 4); }
            done = 1;
            break;
        case ToSide:
            if (machine->sif[1].count > 60) return;
            for (int index = 0; index < 4; index++) { uint32_t word; memcpy(&word, memory + index * 4, 4); ps2QueuePut(&machine->sif[1], word); }
            done = 1;
            break;
        case FromScratch: case ToScratch: {
            uint8_t *inside = machine->scratch + (channel->inside & 0x3FF0);
            int isRing = number == FromScratch && drainOf(machine) >= 0;
            if (isRing) { channel->place = machine->dmaRing | (channel->place & machine->dmaRingSize); memory = placeAt(machine, channel->place, &room); }
            memcpy(number == FromScratch ? memory : inside, number == FromScratch ? inside : memory, 16);
            channel->inside = (channel->inside + 16) & 0x3FF0;
            done = 1;
            if (way == 2 && (channel->count - 1) % ((machine->dmaSkip >> 16 & 0xFF) ? machine->dmaSkip >> 16 & 0xFF : 1) == 0) channel->place += (machine->dmaSkip & 0xFF) * 16;
            break;
        }
        default: { // the picture decoder's
            int isDone;
            done = number == FromPictures ? ipuTake(&machine->ipu, memory, some, &isDone) : ipuPut(&machine->ipu, memory, some, &isDone);
            if (isDone) ps2Interrupt(machine, 8);
            break;
        }
        }
        channel->place += done * 16; channel->count -= done; budget -= done ? done : budget;
        if (number == FromScratch && drainOf(machine) >= 0) channel->place = machine->dmaRing | (channel->place & machine->dmaRingSize);
        if ((machine->dmaControl >> 4 & 3) == (uint32_t)(number == FromSide ? 1 : number == FromScratch ? 2 : number == FromPictures ? 3 : 4)) machine->dmaStall = channel->place;
        if (!done) return;
        if (!channel->count && channel->isEnding) { finish(machine, number); return; }
    }
}
void ps2RunDma(Ps2 *machine, uint32_t quads) {
    if (!(machine->dmaControl & 1) || machine->dmaHeld >> 16 & 1) return;
    for (int number = 0; number < 10; number++) if (machine->dma[number].control & 0x100) runChannel(machine, number, quads);
}
