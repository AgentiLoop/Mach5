// The fan on a Raspberry Pi 5's cooler. Its speed goes with the processor's temperature, in the steps the computer's
// device tree has for it: without that nobody turns it, and a hot processor is made slower by the firmware.
//
//   cat /dev/fan                the temperature, how strongly the fan is driven (of 255) and its turns a minute
//   echo 255 > /dev/fan         as strongly from now on; `echo auto` goes back to the temperature
#include "Driver.h"

#define TAG_TEMPERATURE     0x00030006
#define RP1                 0x1F00000000        // the chip with the pins
#define CLOCK_CONTROL       (RP1 + 0x18084)     // of its second pulse generator
#define CLOCK_DIVIDER       (RP1 + 0x18088)
#define CLOCK_FRACTION      (RP1 + 0x1808C)
#define CLOCK_IS_ON         (1u << 11)
#define CLOCK_FROM_CRYSTAL  (2u << 5)           // 50 MHz
#define PULSES              (RP1 + 0x9C000)
#define PULSE_UPDATE        (1u << 31)          // of the first register: what was set counts from now on
#define FAN_CHANNEL         3u
#define FAN_CONTROL         (PULSES + 0x14 + FAN_CHANNEL * 16)
#define FAN_RANGE           (PULSES + 0x18 + FAN_CHANNEL * 16)
#define FAN_WIDTH           (PULSES + 0x20 + FAN_CHANNEL * 16)
#define FAN_TURNS           (PULSES + 0x3C)     // RP1's own program counts them
#define FAN_MODE            (1u << 8 | 1u << 3 | 1u)        // from the front of each period, turned around
#define FAN_PERIOD          2078u               // of the crystal: 24 kHz
#define FAN_PIN_CONTROL     (RP1 + 0xD8000 + (45 - 34) * 8 + 4)
#define FAN_PIN_PAD         (RP1 + 0xF8000 + (45 - 34) * 4 + 4)
#define PAD_NO_OUTPUT       (1u << 7)
#define PAD_PULLS           (3u << 2)
#define PAD_PULLS_DOWN      (1u << 2)

#define FALLS               5000u               // thousandths of a degree below a step before the fan gets slower again
static const struct { uint32_t from, drive; } steps[] = { { 0, 0 }, { 50000, 75 }, { 60000, 125 }, { 67500, 175 }, { 75000, 250 } };
#define STEP_COUNT          (sizeof steps / sizeof *steps)

static uint32_t drive, step, isEnding, isRunning;
static int32_t wanted = -1;                     // what somebody said, or -1

static uint32_t temperature(void) { // 0: the firmware does not say
    uint32_t values[2] = { 0, 0 };
    return askFirmware(TAG_TEMPERATURE, values, 2) < 0 ? 0 : values[1];
}

static void driveFan(uint32_t strength) {
    drive = strength > 255 ? 255 : strength;
    writeRegister(FAN_RANGE, FAN_PERIOD);
    writeRegister(FAN_WIDTH, FAN_PERIOD * drive / 255);
    writeRegister(FAN_CONTROL, FAN_MODE);
    changeRegister(PULSES, 0, 1u << FAN_CHANNEL | PULSE_UPDATE);
}

static void watchTemperature(void *context) {
    while (!isEnding) {
        uint32_t now = temperature();
        if (!now) step = STEP_COUNT - 1;        // better too cool than too hot
        while (now && step + 1 < STEP_COUNT && now >= steps[step + 1].from) step++;
        while (now && step && now + FALLS < steps[step].from) step--;
        uint32_t strength = wanted >= 0 ? (uint32_t)wanted : steps[step].drive;
        if (strength != drive) driveFan(strength);
        sleepOn(&isEnding, 2000);
    }
    isRunning = 0;
    wake(&isRunning);
}

static int readFan(void *context, DeviceRequest *request) {
    static char text[80];
    if (*request->position == 0) {
        uint32_t now = temperature();
        formatText(text, sizeof text, "%u.%u degrees, driven %u of 255, %u turns a minute\n", now / 1000, now % 1000 / 100, drive, readRegister(FAN_TURNS));
    }
    return answerText(request, text);
}

static int writeFan(void *context, DeviceRequest *request) {
    uint32_t number = 0, digits = 0;
    if (isWord(request, "auto")) wanted = -1;
    else {
        for (uint32_t index = 0; index < request->byteCount && request->bytes[index] >= '0' && request->bytes[index] <= '9' && digits < 4; index++, digits++) number = number * 10 + request->bytes[index] - '0';
        if (!digits || number > 255) return -X51ErrorInvalid;
        wanted = (int32_t)number;
    }
    wake(&isEnding);
    return (int)request->byteCount;
}

static const DeviceCalls calls = { .read = readFan, .write = writeFan };

int startDriver(void) {
    uint32_t value;
    if (!isBoard("Raspberry Pi 5")) return -X51ErrorNotSupported;
    if (!tryRegister(PULSES, &value)) return -X51ErrorDevice;
    writeRegister(CLOCK_DIVIDER, 1);
    writeRegister(CLOCK_FRACTION, 0);
    writeRegister(CLOCK_CONTROL, CLOCK_FROM_CRYSTAL | CLOCK_IS_ON);
    driveFan(steps[STEP_COUNT - 1].drive);      // until the temperature is known
    changeRegister(FAN_PIN_PAD, PAD_NO_OUTPUT | PAD_PULLS, PAD_PULLS_DOWN);
    changeRegister(FAN_PIN_CONTROL, 0xF01F, 0);
    int status = publishDevice("fan", 0644, &calls, NULL);
    if (status < 0) return status;
    status = startTask("fan", watchTemperature, NULL);
    if (status >= 0) isRunning = 1;
    return status < 0 ? status : 0;
}

int stopDriver(void) { // it goes on turning: nobody watches the temperature any more
    isEnding = 1;
    wake(&isEnding);
    while (isRunning) sleepOn(&isRunning, 100);
    driveFan(255);
    return 0;
}
