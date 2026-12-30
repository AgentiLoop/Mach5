// The disc drive, and the small processor beside it that has the clock and the settings.
#include "Ps2.h"

#define SIDE_CLOCK (PS2_CLOCK / 8)
enum { IsReady = 0x40, IsBusy = 0x80 };
enum { DataReady = 1, IsDone = 2 };

static void remind(Ps2 *machine, uint8_t reason) { machine->drive.reason |= reason; sideInterrupt(machine, 2); }

void driveReset(Ps2 *machine) {
    memset(&machine->drive, 0, sizeof machine->drive);
    machine->drive.answer = 0x4E;
}

// MARK: - The disc

static uint8_t kindOf(const Ps2 *machine) { return !machine->disc ? 0 : ps2DiscIsCd(machine->disc) ? 0x12 : 0x14; }
static uint32_t given(const Ps2 *machine, int at) { const uint8_t *bytes = machine->drive.given + at; return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24; }
static uint8_t tens(uint32_t value) { return (uint8_t)(value / 10 << 4 | value % 10); }
static void after(Ps2 *machine, uint32_t microseconds) { machine->drive.due = machine->iop.cycles + (uint64_t)SIDE_CLOCK / 1000000 * microseconds; }

static void order(Ps2 *machine, uint8_t command) {
    machine->drive.command = command; machine->drive.error = 0; machine->drive.answer = IsBusy;
    machine->drive.isReading = 0; machine->drive.bytesAt = machine->drive.bytesCount = 0;
    switch (command) {
    case 0x06: case 0x08:
        machine->drive.sector = given(machine, 0); machine->drive.sectorsLeft = given(machine, 4);
        machine->drive.sectorSize = command == 0x08 ? 2064 : machine->drive.given[10] == 1 ? 2328 : machine->drive.given[10] == 2 ? 2340 : 2048;
        machine->drive.isReading = 1; machine->drive.state = 0x06;
        after(machine, 1000);
        break;
    case 0x05: machine->drive.state = 0x0A; after(machine, 1000); break;
    case 0x02: machine->drive.state = 0x0A; after(machine, 1000); break;
    case 0x03: machine->drive.state = 0; after(machine, 1000); break;
    case 0x09: machine->drive.isReading = 1; machine->drive.sectorsLeft = 1; machine->drive.sectorSize = 2064; after(machine, 1000); break;
    default: after(machine, 100); break;
    }
    machine->drive.givenCount = 0;
}
static void finish(Ps2 *machine, uint8_t error) {
    machine->drive.due = 0; machine->drive.isReading = 0; machine->drive.error = error; machine->drive.answer = 0x4E;
    if (machine->drive.state == 0x06) machine->drive.state = 0x0A;
    remind(machine, error ? IsDone | 1 : IsDone);
}
static int fetch(Ps2 *machine) { // the next sector, with what lies around it on the disc
    uint8_t *to = machine->drive.bytes;
    uint32_t sector = machine->drive.sector;
    memset(to, 0, sizeof machine->drive.bytes);
    if (machine->drive.command == 0x09) { // what is on it
        to[0] = 0x04; to[1] = 0x02; to[2] = 0xF2; to[4] = 0x86; to[5] = 0x72; to[17] = 0x03;
        return 1;
    }
    if (!machine->disc) return 0;
    if (machine->drive.command == 0x08) {
        uint32_t number = sector + 0x30000;
        to[0] = 0x20; to[1] = (uint8_t)(number >> 16); to[2] = (uint8_t)(number >> 8); to[3] = (uint8_t)number;
        return ps2DiscRead(machine->disc, sector, to + 12);
    }
    uint32_t place = sector + 150, start = machine->drive.sectorSize == 2048 ? 0 : 12;
    if (start) { to[0] = tens(place / 4500); to[1] = tens(place / 75 % 60); to[2] = tens(place % 75); to[3] = 2; }
    return ps2DiscRead(machine->disc, sector, to + start);
}
void driveRun(Ps2 *machine) {
    if (!machine->drive.due || machine->iop.cycles < machine->drive.due) return;
    if (!machine->drive.isReading) { finish(machine, 0); return; }
    if (machine->drive.bytesAt == machine->drive.bytesCount) {
        if (!machine->drive.sectorsLeft) { finish(machine, 0); return; }
        if (!fetch(machine)) { finish(machine, 0x30); return; }
        machine->drive.bytesAt = 0; machine->drive.bytesCount = machine->drive.sectorSize;
        machine->drive.sector++; machine->drive.sectorsLeft--;
    }
    Ps2SideDma *channel = &machine->sideDma[3];
    machine->drive.answer = IsBusy;
    if (!(channel->control >> 24 & 1)) return;
    if (!channel->left) channel->left = (channel->size & 0xFFFF) * (channel->size >> 16 ? channel->size >> 16 : 1) * 4;
    uint32_t some = machine->drive.bytesCount - machine->drive.bytesAt, space = PS2_IOP_RAM - (channel->place & (PS2_IOP_RAM - 1));
    if (some > channel->left) some = channel->left;
    if (some > space) some = space;
    memcpy(machine->iopRam + (channel->place & (PS2_IOP_RAM - 1)), machine->drive.bytes + machine->drive.bytesAt, some);
    machine->drive.bytesAt += some; channel->place += some; channel->left -= some;
    if (!channel->left) sideDmaDone(machine, 3);
    if (machine->drive.bytesAt == machine->drive.bytesCount) after(machine, machine->drive.command == 0x08 ? 370 : 560);     // four times, 24 times
}

// MARK: - Clock and settings

static void nameDay(int64_t seconds, uint8_t to[7]) { // second, minute, hour, nothing, day, month, year of the century
    int64_t days = seconds / 86400, rest = seconds % 86400;
    int year = 1970, month = 0;
    static const uint8_t lengths[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    while (days >= 365 + (year % 4 == 0)) days -= 365 + (year++ % 4 == 0);
    while (days >= lengths[month] + (month == 1 && year % 4 == 0)) { days -= lengths[month] + (month == 1 && year % 4 == 0); month++; }
    to[0] = tens((uint32_t)rest % 60); to[1] = tens((uint32_t)rest / 60 % 60); to[2] = tens((uint32_t)rest / 3600); to[3] = 0; to[4] = tens((uint32_t)days + 1); to[5] = tens((uint32_t)month + 1); to[6] = tens((uint32_t)year % 100);
}
static uint32_t configPlace(const Ps2 *machine) { // where a part of the settings lies: later consoles have it elsewhere
    static const uint16_t places[2][3] = { { 0x280, 0x300, 0x200 }, { 0x270, 0x2B0, 0x200 } };
    char version[5] = "";
    for (uint32_t at = 0; at + 16 < PS2_ROM; at += 16) if (!memcmp(machine->rom + at, "ROMVER\0\0", 8)) {
        // The list of files has their sizes; they lie one after the other, each at the next 16 bytes.
        uint32_t place = 0, entry = at;
        while (entry >= 16 && memcmp(machine->rom + entry, "RESET\0", 6)) entry -= 16;
        for (; entry < at; entry += 16) { uint32_t size; memcpy(&size, machine->rom + entry + 12, 4); place += (size + 15) & ~15u; }
        if (place + 4 < PS2_ROM) memcpy(version, machine->rom + place, 4);
        break;
    }
    return places[strcmp(version, "0170") >= 0][machine->drive.configArea < 3 ? machine->drive.configArea : 2];
}
static void sideOrder(Ps2 *machine, uint8_t command) {
    const uint8_t *in = machine->drive.sideGiven;
    uint8_t *out = machine->drive.sideAnswer;
    uint32_t count = 1;
    memset(out, 0, sizeof machine->drive.sideAnswer);
    switch (command) {
    case 0x03: if (in[0] == 0) { out[0] = 3; out[1] = 6; out[2] = 2; out[3] = 0; count = 4; } break;       // which version it is
    case 0x05: out[0] = 0; break;
    case 0x08: nameDay(machine->clock + machine->fields / (machine->isPal ? 50 : 60) + 9 * 3600, out + 1); count = 8; break;     // Japan's time, from which the browser reckons
    case 0x0A: { uint32_t place = ((uint32_t)in[0] << 8 | in[1]) * 2 % PS2_SETTINGS; out[1] = machine->settings[place]; out[2] = machine->settings[place + 1]; count = 3; break; }
    case 0x0B: { uint32_t place = ((uint32_t)in[0] << 8 | in[1]) * 2 % PS2_SETTINGS; machine->settings[place] = in[2]; machine->settings[place + 1] = in[3]; machine->settingChanges++; break; }
    case 0x12: memcpy(out + 1, machine->settings + 0x1C0, 8); count = 9; break;
    case 0x17: if (in[0] % 8 == 0) memcpy(out + 1, machine->settings + 0x1A0 + (in[0] & 8), 8); count = 9; break;
    case 0x36: out[1] = 0; count = 15; break;
    case 0x40: machine->drive.configWay = in[0]; machine->drive.configArea = in[1]; machine->drive.configLeft = in[2]; machine->drive.configAt = 0; break;
    case 0x41: case 0x42: {
        uint32_t place = configPlace(machine) + (uint32_t)machine->drive.configAt * 16;
        int isInside = machine->drive.configAt < machine->drive.configLeft && place + 16 <= PS2_SETTINGS;
        if (command == 0x41) { if (isInside) memcpy(out, machine->settings + place, 16); count = 16; } else if (isInside) { memcpy(machine->settings + place, in, 16); machine->settingChanges++; }
        machine->drive.configAt++;
        break;
    }
    case 0x43: break;
    case 0x84: case 0x85: count = 9; break;             // what a memory card has to show, which ours need not
    }
    machine->drive.sideCommand = command; machine->drive.sideAnswerCount = count; machine->drive.sideAnswerAt = 0; machine->drive.sideGivenCount = 0;
}

uint32_t driveRead(Ps2 *machine, uint32_t address) {
    switch (address & 0xFF) {
    case 0x04: return machine->drive.command;
    case 0x05: return machine->drive.answer;
    case 0x06: return machine->drive.error;
    case 0x08: return machine->drive.reason;
    case 0x0A: return machine->drive.state;
    case 0x0B: return machine->drive.state;
    case 0x0F: return kindOf(machine);
    case 0x13: return 4;
    case 0x16: return machine->drive.sideCommand;
    case 0x17: return machine->drive.sideAnswerAt < machine->drive.sideAnswerCount ? 0 : IsReady;
    case 0x18: return machine->drive.sideAnswerAt < machine->drive.sideAnswerCount ? machine->drive.sideAnswer[machine->drive.sideAnswerAt++] : 0;
    }
    return 0;
}
void driveWrite(Ps2 *machine, uint32_t address, uint8_t value) {
    switch (address & 0xFF) {
    case 0x04: order(machine, value); break;
    case 0x05: if (machine->drive.givenCount < sizeof machine->drive.given) machine->drive.given[machine->drive.givenCount++] = value; break;
    case 0x07: if (machine->drive.due) finish(machine, 1); break;
    case 0x08: machine->drive.reason &= (uint8_t)~value; break;
    case 0x16: sideOrder(machine, value); break;
    case 0x17: if (machine->drive.sideGivenCount < sizeof machine->drive.sideGiven) machine->drive.sideGiven[machine->drive.sideGivenCount++] = value; break;
    }
}
