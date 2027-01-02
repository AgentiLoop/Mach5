// USB: what Usb.c and the drivers of the devices know of each other. All of it
// runs in one kernel process, so nothing here happens at the same time as anything else.
#ifndef X51_USB_H
#define X51_USB_H

#include "Peripherals.h"

#define USB_REPORT_LIMIT 64u        // bytes

typedef struct UsbDevice UsbDevice;
typedef struct UsbReader UsbReader;

// An endpoint that reports something now and then.
struct UsbReader {
    UsbDevice *device;
    uint32_t endpoint;              // the controller's number for it; 0: not used
    uint32_t packetSize, interval;
    uint32_t interfaceNumber;
    void (*take)(UsbReader *reader, const uint8_t *report, uint32_t byteCount);
    void (*tend)(UsbReader *reader);    // now and then, when it may ask the device something; or NULL
    void (*leave)(UsbReader *reader);   // the device is gone; or NULL
    int isWriter;                   // it wants to be written to as well: the device then has one endpoint for that
    void *state;                    // the driver's, kernelAllocate(stateSize)
    uint32_t stateSize;
    uint32_t nextTransfer;          // the controller's driver's
};

// A request on the device's control endpoint. How many bytes it is asked for or given is
// `byteCount`; 0 or an error. It sleeps.
int askUsbDevice(UsbDevice *device, uint32_t kindAndRequest, uint32_t value, uint32_t index, void *data, uint32_t byteCount);
#define USB_REQUEST(kind, request) ((uint32_t)(kind) | (uint32_t)(request) << 8)
#define USB_FROM_DEVICE 0x80u
// To the endpoint of the device's one reader that is a writer. It does not wait; 0 or an error.
int tellUsbDevice(UsbDevice *device, const void *data, uint32_t byteCount);

// Is this interface a keyboard or a pointer? `reader` is then filled in, but for the endpoint.
int openKeyboard(UsbReader *reader, uint32_t subclass, uint32_t protocol);
int openMouse(UsbReader *reader, uint32_t subclass, uint32_t protocol, uint32_t descriptionLength);
int openPad(UsbReader *reader, uint32_t kind, uint32_t subclass, uint32_t protocol, uint32_t descriptionLength);      // a game controller
// The same for Apple's that are not on a wire: nobody asks them by USB, and their reports come without the number of a keyboard's, with that of a mouse's.
int openWirelessKeyboard(UsbReader *reader);
int openWirelessMouse(UsbReader *reader);
#ifdef APPLE_SILICON
int pairBluetoothCable(UsbDevice *device);      // USB process: 0 to try later, 1 prepared, or an error
void leaveBluetoothCable(UsbDevice *device);    // no more USB requests; starts the radio handoff
#endif
void movePointerController(uint32_t *place, int32_t x, int32_t y, int32_t wheel, uint32_t buttons);  // of a mouse, which may be a trackball or a spinner in an arcade; place: 0 at first, and its own
void nameController(UsbReader *reader, uint32_t place);
void leaveController(uint32_t place);
uint32_t heldModifiers(void);       // on any keyboard, as in input events
void repeatKeys(void);              // of all keyboards; often
int coastScrolling(void);           // lets what a trackpad has flicked go on; often. Whether it still does

#endif
