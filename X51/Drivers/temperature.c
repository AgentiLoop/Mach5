// How warm a Raspberry Pi's processor is, in degrees Celsius.
//
//   cat /dev/temperature
#include "Temperature.h"

static int readTemperature(void *context, DeviceRequest *request) {
    uint32_t now = temperature();
    if (!now) return -X51ErrorDevice;
    char text[24];
    formatText(text, sizeof text, "%u.%u\n", now / 1000, now % 1000 / 100);
    return answerText(request, text);
}

static const DeviceCalls calls = { .read = readTemperature };

int startDriver(void) {
    return !temperature() ? -X51ErrorNotSupported : publishDevice("temperature", 0444, &calls, NULL);
}
