// How warm a Raspberry Pi 5's processor is. The firmware says it, too, but takes 2 ms for that and sometimes 100, in which nobody else can
// have the kernel; so its sensor is read, at the place and with the numbers that the computer's device tree has for it.
#ifndef TEMPERATURE_H
#define TEMPERATURE_H

#include "Driver.h"

#define TAG_TEMPERATURE     0x00030006
#define SENSOR              0x107D542200
#define SENSOR_IS_RIGHT     (1u << 16 | 1u << 10)

static uint32_t temperature(void) { // thousandths of a degree; 0: nobody says
    uint32_t sensor = 0, values[2] = { 0, 0 };
    if (isBoard("Raspberry Pi 5") && tryRegister(SENSOR, &sensor) && (sensor & SENSOR_IS_RIGHT) == SENSOR_IS_RIGHT && (sensor & 1023) < 800) return 450320 - (sensor & 1023) * 550;        // as the firmware says it
    return askFirmware(TAG_TEMPERATURE, values, 2) < 0 ? 0 : values[1];
}

#endif
