// The clock of the Raspberry Pi 5, which goes on when the computer is off if a battery is plugged
// in beside its USB C socket, and otherwise for as long as there is power. The firmware reads and
// sets it. On a Pi without one only X51's own time can be set.
//
//   cat /dev/clock
//   echo 2026-12-23 14:30 > /dev/clock
#include "Driver.h"

#define TAG_GET_CLOCK 0x00030087
#define TAG_SET_CLOCK 0x00038087
#define CLOCK_TIME 0                // which of its registers: seconds
#define EARLIEST 1767225600u        // 2026: before that nobody has set it

static int hasClock;

// By the calendar everyone uses, from the days of March first so that a leap day comes last.
static uint32_t secondsFrom(int year, int month, int day, int hour, int minute, int second) {
    year -= month <= 2;
    int era = year / 400, yearOfEra = year - era * 400, dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int days = era * 146097 + yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear - 719468;
    return (uint32_t)days * 86400 + (uint32_t)(hour * 3600 + minute * 60 + second);
}

static void addNumber(char **text, int number, int digits) {
    for (int place = digits - 1; place >= 0; place--, number /= 10) (*text)[place] = (char)('0' + number % 10);
    *text += digits;
}

static int readClock(void *context, DeviceRequest *request) {
    uint32_t now = clockSeconds(), days = now / 86400, rest = now % 86400;
    int shifted = (int)days + 719468, era = shifted / 146097, dayOfEra = shifted % 146097;
    int yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365, dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    int part = (5 * dayOfYear + 2) / 153, month = part < 10 ? part + 3 : part - 9;
    char text[24], *end = text;
    addNumber(&end, yearOfEra + era * 400 + (month <= 2), 4); *end++ = '-';
    addNumber(&end, month, 2); *end++ = '-';
    addNumber(&end, dayOfYear - (153 * part + 2) / 5 + 1, 2); *end++ = ' ';
    addNumber(&end, (int)(rest / 3600), 2); *end++ = ':';
    addNumber(&end, (int)(rest / 60 % 60), 2); *end++ = ':';
    addNumber(&end, (int)(rest % 60), 2); *end++ = '\n';
    *end = 0;
    return answerText(request, text);
}

static int writeClock(void *context, DeviceRequest *request) {
    static const int smallest[6] = { 2026, 1, 1, 0, 0, 0 }, largest[6] = { 2099, 12, 31, 23, 59, 59 };
    int numbers[6] = { 0 }, count = 0, isInNumber = 0;
    for (uint32_t index = 0; index < request->byteCount; index++) {
        uint8_t character = request->bytes[index];
        if (character >= '0' && character <= '9') {
            if (!isInNumber && count++ == 6) return -X51ErrorInvalid;
            isInNumber = 1;
            if (numbers[count - 1] < 10000) numbers[count - 1] = numbers[count - 1] * 10 + character - '0';
        } else if (character == '-' || character == ':' || character == ' ' || character == '\n') {
            isInNumber = 0;
        } else {
            return -X51ErrorInvalid;
        }
    }
    if (count < 5) return -X51ErrorInvalid;
    for (int index = 0; index < 6; index++) if (numbers[index] < smallest[index] || numbers[index] > largest[index]) return -X51ErrorInvalid;
    uint32_t values[2] = { CLOCK_TIME, secondsFrom(numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5]) };
    if (values[1] - clockSeconds() + 1 > 2) setClock(values[1]);    // X51's own is finer than a second, and that is not thrown away
    if (hasClock) {
        int status = askFirmware(TAG_SET_CLOCK, values, 2);
        if (status < 0) return status;
    }
    return (int)request->byteCount;
}

static const DeviceCalls calls = { .read = readClock, .write = writeClock };

int startDriver(void) {
    uint32_t values[2] = { CLOCK_TIME, 0 };
    if (!isBoard("Raspberry Pi 5") && !isBoard("Raspberry Pi 4")) return -X51ErrorNotSupported;
    hasClock = askFirmware(TAG_GET_CLOCK, values, 2) == 0;
    if (hasClock && values[1] >= EARLIEST) setClock(values[1]);
    return publishDevice("clock", 0666, &calls, NULL);
}
