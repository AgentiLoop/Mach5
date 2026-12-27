// How fast a Raspberry Pi 5's processor runs. The firmware starts it at the slowest it has, and leaves it to X51 to ask for more:
// this asks for the most, and for the least again while the processor is too hot.
//
//   cat /dev/speed              megahertz, and the temperature
//   echo 1500 > /dev/speed      never more than that from now on; `echo auto`: as much as there is
#include "Driver.h"

#define TAG_TEMPERATURE     0x00030006
#define TAG_CLOCK           0x00030002
#define TAG_CLOCK_MOST      0x00030004
#define TAG_CLOCK_LEAST     0x00030007
#define TAG_CLOCK_SET       0x00038002
#define PROCESSOR_CLOCK     3u
#define TOO_HOT             82000u          // thousandths of a degree; from 80000 on the firmware takes some of it away itself
#define COOL_AGAIN          74000u

static uint32_t least, most, limit, isHot, isEnding, isRunning;

static uint32_t clockOf(uint32_t tag) { // 0: the firmware does not say
    uint32_t values[2] = { PROCESSOR_CLOCK, 0 };
    return askFirmware(tag, values, 2) < 0 ? 0 : values[1] / 1000000;
}
static uint32_t temperature(void) {
    uint32_t values[2] = { 0, 0 };
    return askFirmware(TAG_TEMPERATURE, values, 2) < 0 ? 0 : values[1];
}

static void chooseClock(void) {
    uint32_t now = temperature();
    if (!now || now >= TOO_HOT) isHot = 1; else if (now <= COOL_AGAIN) isHot = 0;
    uint32_t wanted = isHot ? least : limit;
    if (clockOf(TAG_CLOCK) == wanted) return;
    uint32_t values[3] = { PROCESSOR_CLOCK, wanted * 1000000, 0 };
    askFirmware(TAG_CLOCK_SET, values, 3);
}

static void watchClock(void *context) {
    while (!isEnding) { chooseClock(); sleepOn(&isEnding, 1000); }
    isRunning = 0;
    wake(&isRunning);
}

static int readSpeed(void *context, DeviceRequest *request) {
    static char text[80];
    if (*request->position == 0) {
        uint32_t now = temperature();
        formatText(text, sizeof text, "%u of %u MHz, %u.%u degrees%s\n", clockOf(TAG_CLOCK), most, now / 1000, now % 1000 / 100, isHot ? ", too hot" : "");
    }
    return answerText(request, text);
}

static int writeSpeed(void *context, DeviceRequest *request) {
    uint32_t number = 0;
    if (isWord(request, "auto")) number = most;
    else for (uint32_t index = 0; index < request->byteCount && index < 5 && request->bytes[index] >= '0' && request->bytes[index] <= '9'; index++) number = number * 10 + request->bytes[index] - '0';
    if (number < least || number > most) return -X51ErrorInvalid;
    limit = number;
    wake(&isEnding);
    return (int)request->byteCount;
}

static const DeviceCalls calls = { .read = readSpeed, .write = writeSpeed };

int startDriver(void) {
    if (!isBoard("Raspberry Pi 5")) return -X51ErrorNotSupported;
    least = clockOf(TAG_CLOCK_LEAST);
    most = limit = clockOf(TAG_CLOCK_MOST);
    if (!least || most < least) return -X51ErrorDevice;
    int status = publishDevice("speed", 0644, &calls, NULL);
    if (status == 0) status = startTask("speed", watchClock, NULL);
    if (status >= 0) isRunning = 1;
    return status < 0 ? status : 0;
}

int stopDriver(void) { // nobody watches the temperature any more
    uint32_t values[3] = { PROCESSOR_CLOCK, least * 1000000, 0 };
    isEnding = 1;
    wake(&isEnding);
    while (isRunning) sleepOn(&isRunning, 100);
    askFirmware(TAG_CLOCK_SET, values, 3);
    return 0;
}
