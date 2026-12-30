// Starts a PlayStation 2 with somebody's ROM and says what comes of it: boot ROM FIELDS [PICTURE.ppm [FIELD=BUTTONS...]]
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "Ps2.h"
#include "raster.h"

static void say(void *context, char letter) { putchar(letter); }
static uint8_t *readFile(const char *path, size_t *size) {
    FILE *from = fopen(path, "rb");
    if (!from) return NULL;
    fseek(from, 0, SEEK_END); *size = (size_t)ftell(from); rewind(from);
    uint8_t *bytes = malloc(*size + 1);
    if (fread(bytes, 1, *size, from) != *size) return NULL;
    fclose(from);
    return bytes;
}
int main(int count, char **arguments) {
    char problem[200];
    size_t size;
    uint8_t *bytes = count > 2 ? readFile(arguments[1], &size) : NULL;
    if (!bytes) { fprintf(stderr, "usage: boot ROM FIELDS [PICTURE.ppm [FIELD=BUTTONS...]]\n"); return 2; }
    Ps2 *machine = ps2Open();
    if (!machine || !ps2SetRom(machine, bytes, size, problem, sizeof problem)) { fprintf(stderr, "%s\n", problem); return 1; }
    machine->said = say; machine->clock = 1767225600;
    const char *settings = getenv("PS2_SETTINGS_FILE");
    uint8_t *kept = settings ? readFile(settings, &size) : NULL;
    if (kept && size == PS2_SETTINGS) memcpy(machine->settings, kept, size);
    if (getenv("PS2_ELF")) { uint8_t *program = readFile(getenv("PS2_ELF"), &size); if (!program || !ps2SetProgram(machine, program, size, problem, sizeof problem)) { fprintf(stderr, "no program\n"); return 1; } }
    if (getenv("PS2_DISC")) { machine->disc = ps2DiscOpen(getenv("PS2_DISC"), problem, sizeof problem); machine->startsDisc = 1; if (!machine->disc) { fprintf(stderr, "%s\n", problem); return 1; } }
    if (getenv("PS2_CARD_FILE")) { uint8_t *card = readFile(getenv("PS2_CARD_FILE"), &size); if (card && size == PS2_CARD) memcpy(machine->card, card, size); free(card); }
    rasterOpen(&machine->gs);
    if (getenv("PS2_THREAD") && !gsStartThreads(&machine->gs, atoi(getenv("PS2_THREAD")))) return 1;
    ps2Reset(machine);
    clock_t before = clock();
    int fields = atoi(arguments[2]), loud = 0, field = 0;
    for (; field < fields && !machine->ee.stopped; field++) {
        for (int index = 4; index < count; index++) { int at, buttons; if (sscanf(arguments[index], "%d=%d", &at, &buttons) == 2 && field >= at && field < at + 6) machine->pads[0].buttons = (uint16_t)buttons; else if (field == at + 6) machine->pads[0].buttons = 0; }
        ps2RunField(machine);
        static int16_t heard[4096][2];
        for (uint32_t number = 0, got = spuTake(&machine->spu, heard, 4096); number < got; number++) if (abs(heard[number][0]) > loud) loud = abs(heard[number][0]);
        if (getenv("PS2_TRACE") && field % atoi(getenv("PS2_TRACE")) == 0) fprintf(stderr, "%d: ee %08x iop %08x drawn %u unknown %u %08x flags %x %x\n", field, machine->ee.pc, machine->iop.pc, machine->gs.drawn, machine->unknownCount, machine->unknownAddress, machine->mainFlags, machine->sideFlags);
    }
    gsFinish(&machine->gs);
    double took = (double)(clock() - before) / CLOCKS_PER_SEC;
    printf("\n%d fields, %.1f ms each, ee %08x iop %08x, %u drawn, %u unknown, last %08x, loudest %d%s%s\n", field, took * 1000 / (field ? field : 1), machine->ee.pc, machine->iop.pc, machine->gs.drawn, machine->unknownCount, machine->unknownAddress, loud, machine->ee.stopped ? ", stopped: " : "", machine->ee.stopped ? machine->ee.stopped : "");
    if (machine->vu[0].unknown || machine->vu[1].unknown) printf("a VU has %s\n", machine->vu[0].unknown ? machine->vu[0].unknown : machine->vu[1].unknown);
    static uint32_t colors[2048 * 1024];
    int width, height, circuits = rasterShow(&machine->gs, colors, 2048 * 1024, &width, &height);
    printf("%d circuits, %d x %d\n", circuits, width, height);
    FILE *to = count > 3 && circuits ? fopen(arguments[3], "wb") : NULL;
    if (to) { fprintf(to, "P6 %d %d 255\n", width, height); for (int index = 0; index < width * height; index++) fwrite(&colors[index], 1, 3, to); fclose(to); }
    if (getenv("PS2_DUMP")) { FILE *dump = fopen(getenv("PS2_DUMP"), "wb"); fwrite(machine->ram, 1, PS2_RAM, dump); fwrite(machine->iopRam, 1, PS2_IOP_RAM, dump); fwrite(machine->gs.memory, 1, GS_MEMORY, dump); fclose(dump); }
    printf("%u changes of the memory card\n", machine->cardChanges);
    if (getenv("PS2_CARD_AFTER")) { FILE *card = fopen(getenv("PS2_CARD_AFTER"), "wb"); fwrite(machine->card, 1, PS2_CARD, card); fclose(card); }
    int hasStopped = machine->ee.stopped != NULL;
    ps2Close(machine); free(bytes); free(kept);
    return hasStopped;
}
