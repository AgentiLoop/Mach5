// The Dreamcast around its processor: memory, Holly's interrupts, timers, DMA, controllers, and what the graphics chip is told.
// Its sound chip is in Aica.c. What Sega's ROM does for programs is in Rom.c.
#ifndef DREAMCAST_H
#define DREAMCAST_H

#include <stddef.h>
#include "Aica.h"
#include "Disc.h"
#include "Sh4.h"

#define DC_RAM (16u << 20)
#define DC_VIDEO (8u << 20)
#define DC_SOUND (2u << 20)
#define DC_LIST (4u << 20)              // bytes that the tile accelerator is told for one picture, at most
#define DC_CLOCK 200000000u             // steps a second

enum { DcC = 1, DcB = 2, DcA = 4, DcStart = 8, DcUp = 16, DcDown = 32, DcLeft = 64, DcRight = 128, DcZ = 256, DcY = 512, DcX = 1024, DcD = 2048 };
typedef struct { int isThere; uint32_t buttons; uint8_t left, right, x, y; } DcPad;     // left, right: triggers, 0 to 255; x, y: 128 is the middle

#define DC_CARD (128u << 10)            // bytes of a memory card, in 256 blocks

enum { DcRenderVideo, DcRenderIsp, DcRenderDone, DcBlankIn, DcBlankOut, DcLineBlank, DcYuvDone, DcOpaque, DcOpaqueVolume, DcTranslucent, DcTranslucentVolume, DcVideoDma, DcPadDma,
       DcPadsLate, DcDiscDma, DcSoundDma, DcOtherDma, DcChannelTwo = 19, DcSortDma, DcPunchThrough, DC_EVENTS };       // Holly's, by their bits

typedef struct Dreamcast {
    Sh4 cpu;
    Sh4Code *code;                      // NULL: the processor does one instruction after the other
    uint8_t *ram, *video, *sound;       // video: as the bus of 64 bits has it
    uint32_t writes, videoMarks[DC_VIDEO >> 12], paletteMark;      // writes: counted; when each 4 KB of the texture memory, and the palette, was changed last
    uint32_t system[0x1000 / 4 * 2];    // 0x005F6000 to 0x005F7FFF
    uint32_t graphics[0x2000 / 4];      // 0x005F8000 to 0x005F9FFF
    Aica aica;
    uint64_t soundAt;                   // steps that it has been brought to, times its rate
    uint32_t happened, happenedOutside, failed;     // ISTNRM, ISTEXT, ISTERR
    uint64_t due[DC_EVENTS];            // when it will have happened, or 0
    struct { uint32_t constant, count, control; uint64_t rest; } timers[3];
    uint32_t timersOn;
    uint64_t timersAt;                  // the step they have been brought to
    uint16_t priorities[4];             // ICR, IPRA, IPRB, IPRC
    struct { uint32_t from, to, count, control; } channels[4];
    uint32_t channelControl;
    uint64_t lineAt;                    // when the line began that is shown
    uint32_t line, fields;
    uint32_t clock;                     // the seconds since 1950 when the program began
    DcPad pads[4];
    int hasPacks;                       // each controller has a vibration pack in its second place
    struct { uint32_t strength, milliseconds, count, stop; } rumbles[4];       // what the packs were told last: strength 0 to 7, 0 stops it; count: how often; stop: when it ends by itself, in quarters of a second and one more
    uint8_t *card;                      // the memory card in the first controller; it stays from one program to the next
    uint32_t cardChanges;               // counted, for whoever keeps it in a file
    uint8_t *list;                      // what the tile accelerator was told, 32 bytes each
    uint32_t listBytes, listKind, corner;       // listKind: + 1, 0 none; corner: how many bytes the next corner has
    uint32_t volumesAt, volumesEnd;     // where in `list` the volumes for what is solid are
    int isHalf;                         // the second half of 64 bytes comes next
    uint8_t *flash;                     // 128 KB: the settings; it stays from one program to the next
    Disc *disc;                         // NULL: there is none. It belongs to whoever put it in
    struct { uint32_t number, sector, offset, left, answer[4]; int state; uint64_t until; } disc_;      // what it was told to do last
    struct { uint32_t base, count; uint8_t block[384]; } film;      // pictures of films, on their way into texture memory
    void (*draw)(struct Dreamcast *machine, void *context);     // a picture is to be made of `list`
    void *context;
    uint32_t wideAt;                    // where in `ram` the program on the disc has the 320 by which it makes its scene as wide as the picture; 0: it is not known
    int isWide;                         // for a picture that is shown as 16 to 9: 240 is there, so that the scene is squeezed and has more at its sides
    uint32_t unknownCount, unknownAddress;      // registers that nobody here knows
} Dreamcast;

Dreamcast *dcOpen(void);                // NULL: there is no memory
void dcClose(Dreamcast *machine);
int dcStart(Dreamcast *machine, const void *program, size_t byteCount);     // as Sega's ROM leaves it to a program at 0x8C010000. 0: it is too large
int dcLoad(Dreamcast *machine, const void *file, size_t byteCount, char *problem, size_t room);     // the same with a file: an ELF program, or one as it lies in memory. 0: `problem` says why
int dcBoot(Dreamcast *machine, char *problem, size_t room);     // from `disc`. 0: `problem` says why
void dcTakeBack(Dreamcast *machine, int event);      // it has not happened any more
void dcRunField(Dreamcast *machine);    // until the next picture of the monitor begins
void dcMakeCard(uint8_t *card);         // an empty one, as a program would format it
int dcIsCard(const uint8_t *card);       // whether it is formatted
uint32_t dcVideoPlace(uint32_t address);        // where a byte of the bus of 32 bits is in `video`

#endif
