// How bright a Thunderbolt display is. An LG UltraFine takes that as a USB device in it (the USB Monitor Control class: a
// report of six bytes, the brightness and how long the change may take). Others have other reports, and are left alone.
// An older one (043e:9a40) refuses most requests for a while after its start, or takes a brightness then and does nothing: so
// it is asked until it says that it has it. A time for the change is never sent: that one answered nothing any more after it.
// Everything but readBrightness and setBrightness is for the USB process.
#include "UsbController.h"

#define MAKER_LG                0x043Eu
#define REQUEST_DESCRIPTION     USB_REQUEST(0x80, 6)
#define REQUEST_REPORTS         USB_REQUEST(0x81, 6)
#define REQUEST_GET_REPORT      USB_REQUEST(0xA1, 1)
#define REQUEST_SET_REPORT      USB_REQUEST(0x21, 9)
#define REPORT_FEATURE          0x0300u
#define REPORT_BYTES            6u
#define DARKEST                 400u            // in hundredths of a candela a square meter; it still shows a picture then
#define BRIGHTEST               54000u

#define LEAST_AT_START          50
#define PAUSE_MILLISECONDS      50u
#define MOST_ATTEMPTS           1200u           // a minute

static UsbReader *display;              // NULL: there is none
static uint32_t attempts, nextAttempt;
static volatile int isThere, shown, wanted = -1, settled;     // 0 to 100. wanted -1: as the display has it itself; settled: the last one it has, or does not take
static int told;                        // the last one it was sent

static int askBrightness(void) {
    uint8_t report[REPORT_BYTES];
    int status = askUsbDevice(display->device, REQUEST_GET_REPORT, REPORT_FEATURE, display->interfaceNumber, report, sizeof report);
    if (status < 0) return status;
    uint32_t brightness = report[0] | (uint32_t)report[1] << 8 | (uint32_t)report[2] << 16 | (uint32_t)report[3] << 24;
    if (brightness < DARKEST) brightness = DARKEST;
    if (brightness > BRIGHTEST) brightness = BRIGHTEST;
    shown = (int)(((brightness - DARKEST) * 100 + (BRIGHTEST - DARKEST) / 2) / (BRIGHTEST - DARKEST));
    return 0;
}
static int tellBrightness(int percent) {
    uint32_t brightness = DARKEST + (BRIGHTEST - DARKEST) * (uint32_t)percent / 100;
    uint8_t report[REPORT_BYTES] = { (uint8_t)brightness, (uint8_t)(brightness >> 8), (uint8_t)(brightness >> 16) };
    return askUsbDevice(display->device, REQUEST_SET_REPORT, REPORT_FEATURE, display->interfaceNumber, report, sizeof report);
}
static void tendBrightness(UsbReader *reader) {
    static int last;
    int next = wanted;
    if (next != last) { last = next; attempts = 0; }
    if ((isThere && (next < 0 || next == settled)) || attempts == MOST_ATTEMPTS || (int32_t)(uptimeMilliseconds() - nextAttempt) < 0) return;
    nextAttempt = uptimeMilliseconds() + PAUSE_MILLISECONDS;
    attempts++;
    if (isThere && next != told) {
        if (tellBrightness(next) == 0) told = next;
    } else if (askBrightness() == 0) {
        if (!isThere) kernelPrint("USB: the display's brightness is %d of 100\n", shown);
        isThere = 1;
        if (next < 0 || shown == next) { settled = next; attempts = 0; return; }
        told = -1;                      // it is sent once more
    }
    if (attempts < MOST_ATTEMPTS) return;
    kernelPrint("USB: the display does not %s its brightness\n", isThere ? "change" : "say");
    settled = next;
}
static void takeBrightness(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {}     // what it has just been told
static void leaveBrightness(UsbReader *reader) {
    display = NULL;
    isThere = 0;
}

int openBrightness(UsbReader *reader) {
    static const uint8_t monitorControl[4] = { 0x05, 0x80, 0x09, 0x01 };
    uint8_t text[18];
    if (display || !isFarUsbDevice(reader->device)) return -X51ErrorNotSupported;
    int status = askUsbDevice(reader->device, REQUEST_DESCRIPTION, 0x0100, 0, text, sizeof text);
    if (status < 0) return status;
    if ((text[8] | (uint32_t)text[9] << 8) != MAKER_LG) return -X51ErrorNotSupported;
    status = askUsbDevice(reader->device, REQUEST_REPORTS, 0x2200, reader->interfaceNumber, text, sizeof monitorControl);
    if (status < 0) return status;
    if (memcmp(text, monitorControl, sizeof monitorControl) != 0) return -X51ErrorNotSupported;
    reader->stateSize = 16;             // nothing is kept there, but without it nobody says that the display is gone
    reader->state = kernelAllocate(reader->stateSize);
    if (!reader->state) return -X51ErrorOutOfMemory;
    told = settled = -1;
    attempts = 0;
    nextAttempt = uptimeMilliseconds();
    reader->take = takeBrightness;
    reader->tend = tendBrightness;
    reader->leave = leaveBrightness;
    display = reader;
    return 0;
}

int readBrightness(void) { return !isThere ? -X51ErrorNotFound : wanted >= 0 && wanted != settled ? wanted : shown; }
int setBrightness(uint32_t percent) {
    if (percent > 100) return -X51ErrorInvalid;
    wanted = (int)percent;
    return 0;
}

// Before the Mac restarts: the display keeps what it has, and takes nothing for a while after its start. So it is not left dark.
void brightenForStart(void) {
    if (!isThere || readBrightness() >= LEAST_AT_START) return;
    wanted = LEAST_AT_START;
    for (uint32_t waited = 0; isThere && settled != wanted && waited < 1000; waited += 10) sleepMilliseconds(10);
}
