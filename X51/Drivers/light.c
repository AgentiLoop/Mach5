// The green light of a Raspberry Pi.
//
//   echo on > /dev/light        also off, and blink
//   cat /dev/light
#include "Driver.h"

// Pi 5: a pin of the main chip that is always on. The light shines when it is low.
#define PI5_DATA            0x107D517C04
#define PI5_IS_INPUT        0x107D517C08
#define PI5_LIGHT           (1u << 9)

// Pi 4: pin 42, ten pins to a register for what they do, 32 to one for their level.
#define PI4_USE             0xFE200010
#define PI4_SET             0xFE200020
#define PI4_CLEAR           0xFE20002C
#define PI4_LEVEL           0xFE200038
#define PI4_LIGHT           (1u << 10)
#define PI4_USE_SHIFT       6

#define BLINK_MILLISECONDS  250

static int isPi5, isBlinking, isEnding;

static void switchLight(int isOn) {
    if (isPi5) changeRegister(PI5_DATA, PI5_LIGHT, isOn ? 0 : PI5_LIGHT);
    else writeRegister(isOn ? PI4_SET : PI4_CLEAR, PI4_LIGHT);
}
static int isOn(void) { return isPi5 ? !(readRegister(PI5_DATA) & PI5_LIGHT) : (readRegister(PI4_LEVEL) & PI4_LIGHT) != 0; }

static void blink(void *context) {
    while (!isEnding) {
        if (isBlinking) switchLight(!isOn());
        sleepOn(&isBlinking, isBlinking ? BLINK_MILLISECONDS : 0);
    }
}

static int readLight(void *context, DeviceRequest *request) { return answerText(request, isBlinking ? "blink\n" : isOn() ? "on\n" : "off\n"); }

static int writeLight(void *context, DeviceRequest *request) {
    int blinks = isWord(request, "blink"), shines = isWord(request, "on");
    if (!blinks && !shines && !isWord(request, "off")) return -X51ErrorInvalid;
    isBlinking = blinks;
    if (!blinks) switchLight(shines);
    wake(&isBlinking);
    return (int)request->byteCount;
}

static const DeviceCalls calls = { .read = readLight, .write = writeLight };

int startDriver(void) {
    isPi5 = isBoard("Raspberry Pi 5");
    if (!isPi5 && !isBoard("Raspberry Pi 4")) return -X51ErrorNotSupported;
    if (isPi5) changeRegister(PI5_IS_INPUT, PI5_LIGHT, 0);
    else changeRegister(PI4_USE, 7u << PI4_USE_SHIFT, 1u << PI4_USE_SHIFT);
    int status = publishDevice("light", 0666, &calls, NULL);
    return status < 0 ? status : startTask("light", blink, NULL);
}

int stopDriver(void) {
    isEnding = 1;
    isBlinking = 0;
    wake(&isBlinking);
    switchLight(0);
    return 0;
}
