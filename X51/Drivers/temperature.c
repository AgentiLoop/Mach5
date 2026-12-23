// How warm a Raspberry Pi's processor is, in degrees Celsius.
//
//   cat /dev/temperature
#include "Driver.h"

#define TAG_TEMPERATURE 0x00030006

static int readTemperature(void *context, DeviceRequest *request) {
    uint32_t values[2] = { 0, 0 };          // the sensor, and thousandths of a degree
    int status = askFirmware(TAG_TEMPERATURE, values, 2);
    if (status < 0) return status;
    char text[24];
    formatText(text, sizeof text, "%u.%u\n", values[1] / 1000, values[1] % 1000 / 100);
    return answerText(request, text);
}

static const DeviceCalls calls = { .read = readTemperature };

int startDriver(void) {
    uint32_t values[2] = { 0, 0 };
    int status = askFirmware(TAG_TEMPERATURE, values, 2);
    return status < 0 ? status : publishDevice("temperature", 0444, &calls, NULL);
}
