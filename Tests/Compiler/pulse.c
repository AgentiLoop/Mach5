// A driver for the tests (DriverTests.swift): one of its tasks has the interrupt controller say, every
// 10 ms, that a device wants something, which in truth is not there. /dev/pulse counts the
// interrupts, and can be read when there has been another.
#include "Driver.h"

#define INTERRUPT 180
#define MAKE_PENDING (0xFF841200 + INTERRUPT / 32 * 4)     // the Pi 4's
#define MILLISECONDS 10

static uint32_t pulses, isEnding, fromTask;
static const char *const words[] = { "none", "some" };      // addresses that depend on where the driver is
static struct { const char *name; int (*tell)(void); } parts[2];

static int tellPulses(void) { return (int)pulses; }

static void takeInterrupt(void *context) {
    ++*(uint32_t *)context;
    wake(&pulses);
}

static void makePulses(void *context) {
    fromTask = (uint32_t)(uintptr_t)context;
    while (!isEnding) {
        writeRegister(MAKE_PENDING, 1u << INTERRUPT % 32);
        sleepMilliseconds(MILLISECONDS);
    }
}

static int readPulse(void *context, DeviceRequest *request) {
    uint32_t seen = pulses;
    char text[48];
    if (*request->position == 0) while (pulses == seen) {
        if (request->isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(&pulses, 0);
        if (status < 0) return status;
    }
    formatText(text, sizeof text, "%s %d %s\n", words[pulses > 0], parts[1].tell(), parts[1].name);
    return answerText(request, text);
}

static const DeviceCalls calls = { .read = readPulse };

int startDriver(void) {
    if (!isBoard("Raspberry Pi 4")) return -X51ErrorNotSupported;
    parts[1].name = "pulses";
    parts[1].tell = tellPulses;
    int status = handleInterrupt(INTERRUPT, takeInterrupt, &pulses);
    if (status < 0) return status;
    if (handleInterrupt(INTERRUPT, takeInterrupt, NULL) != -X51ErrorBusy) print("the interrupt was given twice\n");
    status = publishDevice("pulse", 0444, &calls, NULL);
    return status < 0 ? status : startTask("pulse", makePulses, (void *)7);
}

int stopDriver(void) {
    isEnding = 1;
    print("pulse: the task had %u\n", fromTask);
    return 0;
}
