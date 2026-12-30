// The Dreamcast's board with a program of ours (first.s): does it start, and is it told of all that happens?
#include <stdio.h>
#include <string.h>
#include "Dreamcast.h"
#include "Demo.h"
#include "First.h"

static int bad, pictures;
static uint32_t told, toldWords[24];
static void draw(Dreamcast *machine, void *context) { pictures++; told = machine->listBytes; memcpy(toldWords, machine->list, sizeof toldWords); }
static void isSo(const char *name, uint64_t got, uint64_t least, uint64_t most) { if (got < least || got > most) { bad++; printf("DIFF %s is %llx, not %llx to %llx\n", name, (unsigned long long)got, (unsigned long long)least, (unsigned long long)most); } }
static uint32_t word(Dreamcast *machine, uint32_t place) { uint32_t value; memcpy(&value, machine->ram + 0x10000 + place, 4); return value; }

static uint32_t answered[132];
static void card(Dreamcast *machine, const uint32_t *words, uint32_t count) { // asks what is in the first controller
    uint32_t head[2] = { 0x80000000 | (count - 1), 0x0C200000 };
    memcpy(machine->ram + 0x180000, head, 8); memcpy(machine->ram + 0x180008, words, count * 4);
    machine->cpu.bus.write(machine, 0xA05F6C04, 0x0C180000, 4); machine->cpu.bus.write(machine, 0xA05F6C14, 1, 4); machine->cpu.bus.write(machine, 0xA05F6C18, 1, 4);
    memcpy(answered, machine->ram + 0x200000, sizeof answered);
}

int main(void) {
    Dreamcast *machine = dcOpen();
    if (!machine) return 1;
    machine->draw = draw;
    machine->pads[0] = (DcPad){ .isThere = 1, .buttons = DcA | DcLeft, .left = 10, .right = 200, .x = 0, .y = 255 };
    isSo("it fits", (uint64_t)dcStart(machine, first, sizeof first), 1, 1);
    for (int field = 0; field < 60; field++) dcRunField(machine);
    if (machine->cpu.stopped) { bad++; printf("DIFF it stopped: %s, at %x, pc %x\n", machine->cpu.stopped, machine->cpu.stoppedAt, machine->cpu.pc); }
    isSo("a second of 60 fields", machine->cpu.steps, 199000000, 201000000);
    isSo("Holly's interrupts: 60 blanks and a picture", word(machine, first_counts), 60, 61);
    isSo("the timer's: every 16000 steps", word(machine, first_counts + 4), machine->cpu.steps / 16000 - 2, machine->cpu.steps / 16000);
    isSo("pictures", (uint64_t)pictures, 1, 1);
    isSo("the list has", told, 160, 160);
    isSo("its first word", toldWords[0], 0x80000000, 0x80000000); isSo("a corner's color", toldWords[14], 0xFFFF0000, 0xFFFF0000);
    isSo("ends of lists, and the DMA", machine->happened & (1u << DcOpaque | 1u << DcTranslucent | 1u << DcChannelTwo | 1u << DcPadDma), 0, 0);
    isSo("the controller says what it is", word(machine, first_answer), 0x1C210005, 0x1C210005); isSo("a controller", word(machine, first_answer + 4), 0x01000000, 0x01000000);
    isSo("no second one", word(machine, first_answer3), 0xFFFFFFFF, 0xFFFFFFFF);
    isSo("its buttons and triggers", word(machine, first_answer2 + 8), 0x0AC8FFBB, 0x0AC8FFBB); isSo("its stick", word(machine, first_answer2 + 12), 0x8080FF00, 0x8080FF00);
    isSo("registers nobody knows", machine->unknownCount, 0, 0);
    // The memory card: what it is, where all is on it, a block written in four parts and read again.
    {
        #define ASK(...) do { const uint32_t asked[] = { __VA_ARGS__ }; card(machine, asked, sizeof asked / 4); } while (0)
        uint32_t part[37] = { 0 };
        ASK(0x00002101); isSo("a card", answered[0], 0x1C210005, 0x1C210005); isSo("what it can do", answered[1], 0x0E000000, 0x0E000000);
        ASK(0x0200210A, 0x02000000, 0); isSo("where all is", answered[0], 0x07210008, 0x07210008); isSo("the last block", answered[2], 255, 255); isSo("the table", answered[3], 254u << 16 | 255, 254u << 16 | 255); isSo("the names", answered[4], 253u << 16 | 1, 253u << 16 | 1); isSo("free ones for files", answered[6], 31u << 16 | 200, 31u << 16 | 200);
        uint32_t before = machine->cardChanges;
        for (uint32_t phase = 0; phase < 4; phase++) { part[0] = 0x2200210C; part[1] = 0x02000000; part[2] = 0x67000000 | phase << 8; for (uint32_t index = 0; index < 32; index++) part[3 + index] = 0xCAFE0000 + phase * 32 + index; card(machine, part, 35); isSo("a part is taken", answered[0], 0x00210007, 0x00210007); }
        isSo("it says that it has changed", machine->cardChanges - before, 4, 4);
        ASK(0x0200210D, 0x02000000, 0x67000400); isSo("the block is done", answered[0], 0x00210007, 0x00210007);
        ASK(0x0200210B, 0x02000000, 0x67000000); isSo("read again", answered[0], 0x82210008, 0x82210008); for (uint32_t index = 0; index < 128; index++) if (answered[3 + index] != 0xCAFE0000 + index) { isSo("a word of it", answered[3 + index], 0xCAFE0000 + index, 0xCAFE0000 + index); break; }
        ASK(0x0200210B, 0x02000000, 0x00010000); isSo("no block 256", answered[0] & 255, 0xFC, 0xFC); ASK(0x0100210C, 0x02000000); isSo("nor half a command", answered[0] & 255, 0xFC, 0xFC);
        ASK(0x00002201); isSo("nothing in the other place", answered[0], 0xFFFFFFFF, 0xFFFFFFFF);
        // The vibration pack, once it is there: what it is, one time to and fro at 14 a second, on and on until it stops by itself, and an end.
        machine->hasPacks = 1;
        ASK(0x00002001); isSo("a controller with both", answered[0], 0x1C230005, 0x1C230005);
        ASK(0x00002201); isSo("a pack", answered[0], 0x1C220005, 0x1C220005); isSo("that vibrates", answered[1], 0x00010000, 0x00010000);
        uint32_t told_ = machine->rumbles[0].count;
        ASK(0x0200220E, 0x00010000, 0x001B7010); isSo("it is taken", answered[0], 0x00220007, 0x00220007); isSo("how strong", machine->rumbles[0].strength, 7, 7); isSo("how long", machine->rumbles[0].milliseconds, 71, 71);
        ASK(0x0300220C, 0x00010000, 0, 0x00030002); ASK(0x0300220B, 0x00010000, 0); isSo("when it stops", answered[3], 0x00030002, 0x00030002);
        ASK(0x0200220E, 0x00010000, 0x001B0411); isSo("on and on", machine->rumbles[0].milliseconds, 1000, 1000); isSo("weaker", machine->rumbles[0].strength, 4, 4);
        ASK(0x0200220E, 0x00010000, 0x04008210); isSo("weaker each time, at most until it stops", machine->rumbles[0].milliseconds, 1000, 1000);
        ASK(0x0200220E, 0x00010000, 0x00000010); isSo("it is told to stop", machine->rumbles[0].strength, 0, 0); isSo("told so often", machine->rumbles[0].count - told_, 4, 4);
        ASK(0x0100220E, 0x00010000); isSo("half a command", answered[0] & 255, 0xFC, 0xFC); ASK(0x0100220E, 0x02000000); isSo("no memory card", answered[0] & 255, 0xFE, 0xFE);
        isSo("it is formatted", (uint64_t)dcIsCard(machine->card), 1, 1); isSo("free blocks", machine->card[254 * 512 + 199 * 2], 0xFC, 0xFC); isSo("the names' next block", machine->card[254 * 512 + 253 * 2], 252, 252);
        uint32_t random = 1;
        for (int turn = 0; turn < 20000; turn++) { for (int index = 0; index < 37; index++) { random = random * 1103515245 + 12345; part[index] = random >> 3 ^ random << 17; } part[0] = (part[0] & 0xFF00000F) | 0x2100; if (turn & 1) part[1] = 0x02000000; card(machine, part, 35); }
    }
    // The two ways to the same texture memory.
    isSo("32 bits, first half", dcVideoPlace(4), 8, 8); isSo("32 bits, second half", dcVideoPlace(0x400004), 12, 12); isSo("a byte of it", dcVideoPlace(0x400007), 15, 15);
    // The program that comes with Dcast: a picture each field, and the controller moves what is in it.
    float places[4];
    machine->draw = draw; pictures = 0;
    machine->pads[0] = (DcPad){ .isThere = 1, .x = 128, .y = 128 };
    isSo("the demo", (uint64_t)dcStart(machine, demo, sizeof demo), 1, 1);
    isSo("its list", demo_listend - demo_list, 28 * 32, 28 * 32);
    for (int turn = 0; turn < 4; turn++) {
        for (int field = 0; field < 20; field++) dcRunField(machine);
        memcpy(&places[turn], machine->list + 16 * 0 + (demo_plane - demo_list) + 4, 4);
        machine->pads[0].buttons = turn == 0 ? DcRight : turn == 1 ? DcA : 0;
        if (turn == 2) machine->pads[0].x = 0;
    }
    if (machine->cpu.stopped) { bad++; printf("DIFF the demo stopped: %s, at %x\n", machine->cpu.stopped, machine->cpu.stoppedAt); }
    isSo("its pictures", (uint64_t)pictures, 78, 81); isSo("they have", told, 28 * 32, 28 * 32);
    if (places[0] != 260 || places[1] < 350 || places[2] != places[1] + 0 * 5 || places[3] > places[2] - 60) { bad++; printf("DIFF the airplane is at %g, %g, %g, %g\n", (double)places[0], (double)places[1], (double)places[2], (double)places[3]); }
    // Files: a program as ELF has it, in two parts; and any that are cut off or wrong.
    uint8_t file[200] = { 0x7F, 'E', 'L', 'F', 1, 1, 1, [16] = 2, [18] = 42, [20] = 1, [24] = 4, 0, 1, 0x8C, [28] = 52, [42] = 32, [44] = 2,
        [52] = 1, [56] = 120, [60] = 0, 0, 1, 0x8C, [68] = 8, [72] = 12, [84] = 1, [88] = 128, [92] = 0, 0, 2, 0x8C, [100] = 4, [104] = 4, [120] = 9, 0, 9, 0, 0xFE, 0xAF, 9, 0, 1, 2, 3, 4 };
    char problem[100] = "";
    isSo("an ELF program", (uint64_t)dcLoad(machine, file, sizeof file, problem, sizeof problem), 1, 1);
    isSo("where it begins", machine->cpu.pc, 0x8C010004, 0x8C010004); isSo("its first part", word(machine, 4), 0x0009AFFE, 0x0009AFFE); isSo("its second", word(machine, 0x10000), 0x04030201, 0x04030201);
    dcRunField(machine); isSo("it runs", machine->cpu.stopped == NULL, 1, 1);
    for (size_t length = 0; length < 132; length++) if (dcLoad(machine, file, length, problem, sizeof problem) && length > 3) { bad++; printf("DIFF of %d bytes it is taken\n", (int)length); }
    uint32_t random = 1;
    for (int turn = 0; turn < 20000; turn++) { uint8_t other[200]; memcpy(other, file, sizeof other); for (int change = 0; change < 3; change++) { random = random * 1103515245 + 12345; other[24 + (random >> 16) % 92] = (uint8_t)(random >> 8); } dcLoad(machine, other, turn & 1 ? sizeof other : 150, problem, sizeof problem); }
    dcClose(machine);
    printf("board done, %d not right\n", bad);
    return bad != 0;
}
