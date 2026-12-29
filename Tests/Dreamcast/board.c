// The Dreamcast's board with a program of ours (first.s): does it start, and is it told of all that happens?
#include <stdio.h>
#include <string.h>
#include "Dreamcast.h"
#include "First.h"

static int bad, pictures;
static uint32_t told, toldWords[24];
static void draw(Dreamcast *machine, void *context) { pictures++; told = machine->listBytes; memcpy(toldWords, machine->list, sizeof toldWords); }
static void isSo(const char *name, uint64_t got, uint64_t least, uint64_t most) { if (got < least || got > most) { bad++; printf("DIFF %s is %llx, not %llx to %llx\n", name, (unsigned long long)got, (unsigned long long)least, (unsigned long long)most); } }
static uint32_t word(Dreamcast *machine, uint32_t place) { uint32_t value; memcpy(&value, machine->ram + 0x10000 + place, 4); return value; }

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
    isSo("the controller says what it is", word(machine, first_answer), 0x1C200005, 0x1C200005); isSo("a controller", word(machine, first_answer + 4), 0x01000000, 0x01000000);
    isSo("no second one", word(machine, first_answer3), 0xFFFFFFFF, 0xFFFFFFFF);
    isSo("its buttons and triggers", word(machine, first_answer2 + 8), 0x0AC8FFBB, 0x0AC8FFBB); isSo("its stick", word(machine, first_answer2 + 12), 0x8080FF00, 0x8080FF00);
    isSo("registers nobody knows", machine->unknownCount, 0, 0);
    // The two ways to the same texture memory.
    isSo("32 bits, first half", dcVideoPlace(4), 8, 8); isSo("32 bits, second half", dcVideoPlace(0x400004), 12, 12); isSo("a byte of it", dcVideoPlace(0x400007), 15, 15);
    dcClose(machine);
    printf("board done, %d not right\n", bad);
    return bad != 0;
}
