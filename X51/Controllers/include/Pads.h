// What game controllers say over USB, made into struct X51Controller (Pads.c). The kernel of the Raspberry Pi reads them so, and
// the Mach5 those that macOS has no name for. It only looks at bytes: who asks for them and sends them is somebody else.
#ifndef PADS_H
#define PADS_H

#include "../../Shared/X51Controllers.h"

#define PADS_TOGETHER 4             // behind one plug: boards for arcade cabinets have two players' levers
#define PAD_FIELDS 48
#define PAD_LONGEST_MESSAGE 64

typedef struct { uint16_t bit; uint8_t bitCount, report, use; int32_t smallest, largest; } PadField;
typedef struct { PadField fields[PAD_FIELDS]; int fieldCount; } Pad;
enum PadLanguage { PadDescribed, PadXbox360, PadXboxOne, PadSwitch };     // PadDescribed: it has said itself what its reports are
typedef struct {
    enum PadLanguage language;
    int count, hasReportNumbers;
    Pad pads[PADS_TOGETHER];
    struct X51Controller states[PADS_TOGETHER];
} PadSet;

// Those with a language of their own are known by the numbers of their interface; 0: it is none of them.
int knowPad(PadSet *set, uint32_t maker, uint32_t model, uint32_t kind, uint32_t subkind, uint32_t protocol);
// The others tell of their reports in a description. How many controllers are in it.
int readPadDescription(PadSet *set, uint32_t maker, uint32_t model, const uint8_t *text, uint32_t length);
// What it has to be sent before it says anything: one message after another, `step` from 0. How many bytes; 0: that was all.
uint32_t startPad(const PadSet *set, uint32_t step, uint8_t message[PAD_LONGEST_MESSAGE]);
// Takes a report into `states`. How many bytes it wants to be answered with, mostly 0.
uint32_t takePadReport(PadSet *set, const uint8_t *report, uint32_t byteCount, uint8_t answer[PAD_LONGEST_MESSAGE]);

// What makes its motors run until it is told otherwise, the heavy and the light one from 0 to 65535; 0 for both: they stop. count: another
// number each time. How many bytes; 0: X51 does not know how.
uint32_t rumblePad(const PadSet *set, uint32_t low, uint32_t high, uint32_t count, uint8_t message[PAD_LONGEST_MESSAGE]);

#endif
