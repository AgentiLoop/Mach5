// Apple's interrupt controller, as the M1 has it. Reading its event register takes an interrupt and holds it back until it
// is let through again. The processor's timer does not go through it: it comes as the other kind, a fast interrupt.
#include "Peripherals.h"

#define INFORMATION             (INTERRUPTS_ADDRESS + 0x0004)
#define WHO_AM_I                (INTERRUPTS_ADDRESS + 0x2000)
#define EVENT                   (INTERRUPTS_ADDRESS + 0x2004)
#define CALL_TAKEN              (INTERRUPTS_ADDRESS + 0x200C)
#define CALL_HOLD               (INTERRUPTS_ADDRESS + 0x2024)
#define CALL_LET_THROUGH        (INTERRUPTS_ADDRESS + 0x2028)
#define CALL_SEND               (INTERRUPTS_ADDRESS + 0x2008)   // a bit for every processor
#define CALL_OF_OTHERS          1u
#define TARGET                  (INTERRUPTS_ADDRESS + 0x3000)   // a word each: a bit for every processor
#define SOFTWARE_CLEAR          (INTERRUPTS_ADDRESS + 0x4080)   // a bit each, and in the next two
#define HOLD                    (INTERRUPTS_ADDRESS + 0x4100)
#define LET_THROUGH             (INTERRUPTS_ADDRESS + 0x4180)
#define EVENT_FROM_DEVICE       1u
#define EVENT_CALL              4u
#define ALL_CALLS               0x80000001u
#define HANDLER_LIMIT           1024u
#define TIMER_IS_DUE            5u      // it is on, and its time has come

static InterruptHandler handlers[HANDLER_LIMIT];
static struct { void (*handler)(void *context); void *context; } driverHandlers[HANDLER_LIMIT];

static void setBit(PhysicalAddress registers, uint32_t number) { writeDevice(registers + number / 32 * 4, 1u << number % 32); }

void handleInterrupt(uint32_t number, InterruptHandler handler) {
    handlers[number] = handler;
    uint32_t own = readDevice(WHO_AM_I) & 31;
    writeDevice(TARGET + number * 4, 1u << (processorIsSlow(processorNumber()) ? FIRST_FAST : own));       // a slow one would keep the kernel from the others for longer
    setBit(LET_THROUGH, number);
}

int handleBoardInterrupt(uint32_t number, void (*handler)(void *context), void *context) {
    if (number >= HANDLER_LIMIT) return -X51ErrorInvalid;
    if (handlers[number] || (handler && driverHandlers[number].handler)) return -X51ErrorBusy;
    if (!handler) setBit(HOLD, number);
    driverHandlers[number].handler = handler;
    driverHandlers[number].context = context;
    if (handler) handleInterrupt(number, NULL);
    return 0;
}

void prepareProcessorInterrupts(void) { // each has these registers for itself
    writeDevice(CALL_HOLD, ALL_CALLS);
    writeDevice(CALL_TAKEN, ALL_CALLS);
    writeDevice(CALL_LET_THROUGH, CALL_OF_OTHERS);
}
void interruptProcessor(uint32_t number) { writeDevice(CALL_SEND, 1u << (number + FIRST_FAST) % PROCESSOR_LIMIT); }

void initializeInterrupts(void) {
    uint32_t count = readDevice(INFORMATION) & 0xFFFF;
    for (uint32_t number = 0; number < count && number < HANDLER_LIMIT; number += 32) {
        writeDevice(HOLD + number / 8, 0xFFFFFFFF);
        writeDevice(SOFTWARE_CLEAR + number / 8, 0xFFFFFFFF);
    }
    prepareProcessorInterrupts();
}

void handleDeviceInterrupt(void) {
    uint64_t timer;
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(timer));
    if ((timer & 7) == TIMER_IS_DUE) {
        handleTimerInterrupt();
        if (processorNumber() == 0) tendTrial();
        // m1n1's hypervisor goes on saying that the time has come until it looks again, by its own clock or when it is asked for something, as this register.
        if (isGuest) __asm__ volatile("mrs %0, s3_5_c15_c1_1" : "=r"(timer));
    }
    for (uint32_t event; (event = readDevice(EVENT)) != 0;) {
        uint32_t kind = event >> 16 & 0xFF, number = event & 0xFFFF;
        if (kind == EVENT_CALL) { writeDevice(CALL_TAKEN, CALL_OF_OTHERS); writeDevice(CALL_LET_THROUGH, CALL_OF_OTHERS); continue; }     // what it is about whoever goes on sees
        if (kind != EVENT_FROM_DEVICE || number >= HANDLER_LIMIT) continue;
        if (handlers[number]) handlers[number]();
        else if (driverHandlers[number].handler) driverHandlers[number].handler(driverHandlers[number].context);
        else continue;          // nobody wants it: it stays held back
        setBit(LET_THROUGH, number);
    }
}
