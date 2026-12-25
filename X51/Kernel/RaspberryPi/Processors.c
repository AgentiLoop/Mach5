// The other three processors: how each board starts them. They begin at otherProcessorStart (Start.S).
#include "Peripherals.h"
#include "Translation.h"

extern uint8_t otherProcessorStart[];

#if RASPBERRY_PI == 4
// They look at a place each in low memory, which the firmware keeps, for where to go.
#define START_PLACES 0xD8u
extern uint64_t kernelLevel2Memory[512];    // Start.S

static int startProcessor(uint32_t number, PhysicalAddress start) {
    volatile uint64_t *place = kernelAddress(START_PLACES + number * 8);
    kernelLevel2Memory[0] = 0 | BLOCK_MEMORY;       // nobody else goes there
    __asm__ volatile("dsb ishst; isb" ::: "memory");
    *place = start;
    __asm__ volatile("dc civac, %0; dsb sy; sev" :: "r"(place) : "memory");     // their caches are off
    kernelLevel2Memory[0] = 0;
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
    return 0;
}
#else
// The firmware's PSCI, as the boards' device trees say.
#define PSCI_START_PROCESSOR 0xC4000003u

static int startProcessor(uint32_t number, PhysicalAddress start) {
    register uint64_t request __asm__("x0") = PSCI_START_PROCESSOR;
    register uint64_t processor __asm__("x1") = RASPBERRY_PI == 5 ? number << 8 : number;
    register uint64_t address __asm__("x2") = start;
    register uint64_t context __asm__("x3") = 0;
    __asm__ volatile("smc #0" : "+r"(request), "+r"(processor), "+r"(address), "+r"(context)
                     :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    return (int)request;
}
#endif

void startOtherProcessors(int isAsked) {
    static int areStarted;
    // Not yet tried on a Pi 5: there the program `processors` asks, on a computer that already works.
    if (areStarted || (RASPBERRY_PI == 5 && !isAsked)) return;
    areStarted = 1;
    for (uint32_t number = 1; number < PROCESSOR_LIMIT; number++) {
        int status = startProcessor(number, physicalAddress(otherProcessorStart));
        if (status) kernelPrint("Processor %u does not start: %d\n", (unsigned)number, status);
    }
}
