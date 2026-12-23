// The interrupt controller, a GIC-400: which device wants something, and who sees to it. All goes
// to the first processor, one at a time.
#include "Peripherals.h"

#define DISTRIBUTOR             INTERRUPTS_ADDRESS
#define DISTRIBUTOR_CONTROL     (DISTRIBUTOR + 0x000)
#define DISTRIBUTOR_TYPE        (DISTRIBUTOR + 0x004)
#define DISTRIBUTOR_ENABLE      (DISTRIBUTOR + 0x100)   // a bit each
#define DISTRIBUTOR_DISABLE     (DISTRIBUTOR + 0x180)
#define DISTRIBUTOR_PRIORITY    (DISTRIBUTOR + 0x400)   // a byte each
#define DISTRIBUTOR_TARGET      (DISTRIBUTOR + 0x800)   // a byte each: a bit for every processor

#ifdef INTERRUPTS_PROCESSOR_PART
#define PROCESSOR_PART          INTERRUPTS_PROCESSOR_PART
#else
#define PROCESSOR_PART          (INTERRUPTS_ADDRESS + 0x1000)
#endif
#define PROCESSOR_CONTROL       (PROCESSOR_PART + 0x00)
#define PROCESSOR_MASK          (PROCESSOR_PART + 0x04)
#define PROCESSOR_ACKNOWLEDGE   (PROCESSOR_PART + 0x0C)
#define PROCESSOR_END           (PROCESSOR_PART + 0x10)

#define FIRST_SHARED 32u        // those before are each processor's own
#define NO_INTERRUPT 1020u      // from here on
#define HANDLER_LIMIT 320u
#define TIMER_INTERRUPT 27u     // the processor's virtual timer

static InterruptHandler handlers[HANDLER_LIMIT];
static struct { void (*handler)(void *context); void *context; } driverHandlers[HANDLER_LIMIT];

static void setByte(PhysicalAddress registers, uint32_t number, uint32_t value) {
    PhysicalAddress address = registers + (number & ~3u);
    uint32_t shift = (number & 3) * 8;
    writeDevice(address, (readDevice(address) & ~(0xFFu << shift)) | value << shift);
}

void handleInterrupt(uint32_t number, InterruptHandler handler) {
    handlers[number] = handler;
    setByte(DISTRIBUTOR_PRIORITY, number, 0x80);
    if (number >= FIRST_SHARED) setByte(DISTRIBUTOR_TARGET, number, 1);
    writeDevice(DISTRIBUTOR_ENABLE + number / 32 * 4, 1u << number % 32);
}

int handleBoardInterrupt(uint32_t number, void (*handler)(void *context), void *context) {
    if (number < FIRST_SHARED || number >= HANDLER_LIMIT) return -X51ErrorInvalid;
    if (handlers[number] || (handler && driverHandlers[number].handler)) return -X51ErrorBusy;
    if (!handler) writeDevice(DISTRIBUTOR_DISABLE + number / 32 * 4, 1u << number % 32);
    driverHandlers[number].handler = handler;
    driverHandlers[number].context = context;
    if (handler) handleInterrupt(number, NULL);
    return 0;
}

void initializeInterrupts(void) {
    uint32_t lineCount = ((readDevice(DISTRIBUTOR_TYPE) & 31) + 1) * 32;
    writeDevice(DISTRIBUTOR_CONTROL, 0);
    for (uint32_t number = FIRST_SHARED; number < lineCount; number += 32) writeDevice(DISTRIBUTOR_DISABLE + number / 8, 0xFFFFFFFF);
    writeDevice(DISTRIBUTOR_CONTROL, 1);
    writeDevice(PROCESSOR_MASK, 0xFF);      // none is too unimportant
    writeDevice(PROCESSOR_CONTROL, 1);
    handleInterrupt(TIMER_INTERRUPT, handleTimerInterrupt);
}

void handleDeviceInterrupt(void) {
    for (;;) {
        uint32_t taken = readDevice(PROCESSOR_ACKNOWLEDGE), number = taken & 0x3FF;
        if (number >= NO_INTERRUPT) return;
        if (number < HANDLER_LIMIT && handlers[number]) handlers[number]();
        else if (number < HANDLER_LIMIT && driverHandlers[number].handler) driverHandlers[number].handler(driverHandlers[number].context);
        writeDevice(PROCESSOR_END, taken);
    }
}
