// What Usb.c, which knows hubs and devices, and the driver of the computer's kind of USB controller
// know of each other: UsbXhci.c, or UsbDwc2.c.
#ifndef X51_USB_CONTROLLER_H
#define X51_USB_CONTROLLER_H

#include "Usb.h"
#include "Translation.h"

enum { SpeedFull = 1, SpeedLow = 2, SpeedHigh = 3, SpeedSuper = 4 };

#define USB_SLOT_LIMIT 16u          // devices on a controller, from 1
#define HUB_PORT_LIMIT 8u
#define USB_READER_LIMIT 4u
#define USB_CONTROL_BYTES 1024u     // the longest a device is asked for at once
#define USB_ATTEMPTS 3u

typedef struct UsbController UsbController;
typedef struct SharedDevice SharedDevice;   // what a device has in the memory the controller sees

// UsbXhci.c's: 16 bytes each, and where they go around.
typedef struct { uint32_t low, high, status, control; } Item;
typedef struct { Item *items; uint32_t length, next, cycle; } Ring;

struct UsbDevice {
    UsbController *controller;
    uint32_t slot, speed, depth, controlPacketSize;
    UsbDevice *hub;                 // it is plugged into, or NULL
    uint32_t hubPort;               // of that, or the controller's
    SharedDevice *shared;
    UsbReader readers[USB_READER_LIMIT];
    uint32_t writeEndpoint, writePacketSize, writeInterval, nextWrite;      // writeEndpoint 0: it is not written to but by its control endpoint
    volatile uint32_t controlResult;    // 0: still under way
    int isGone;                     // it did not answer; it is given up
    // For a hub:
    uint32_t portCount, changedPorts;
    UsbDevice *children[HUB_PORT_LIMIT + 1];
    uint8_t failures[HUB_PORT_LIMIT + 1];
    // UsbXhci.c's:
    uint32_t route, rootPort;
    Ring control, readerRings[USB_READER_LIMIT], writeRing;
};

// What only somebody who looks for a fault wants to know: on the Pi 5 and the M1, which nothing here can be instead of.
#if defined PCI_EXPRESS_ADDRESS || defined APPLE_SILICON
#define tellUsb(...) kernelPrint(__VA_ARGS__)
#else
#define tellUsb(...) ((void)0)
#endif

// MARK: - Usb.c

void *takeUsbMemory(uint32_t pageCount);    // that the controller sees; it is never given back
void takeUsbReport(UsbReader *reader, const uint8_t *report, uint32_t byteCount);
uint32_t waitForUsbResult(volatile uint32_t *result);   // takes events until it is not 0; 0 after a second
// Something has been plugged in and reset. NULL if it cannot be spoken to.
UsbDevice *addUsbDevice(UsbController *controller, UsbDevice *hub, uint32_t port, uint32_t speed);
void removeUsbDevice(UsbDevice *device);
void lookAtUsbDevices(UsbDevice **devices); // by slot; often

#ifdef FAR_USB_LIMIT
// UsbSound.c: loudspeakers. They are written to all the time: a packet every so often, several under way
void openSpeaker(UsbDevice *device, const uint8_t *configuration, uint32_t length);    // if it has any
void leaveSpeaker(const UsbDevice *device);
void tendSpeaker(void);             // often
void readySpeaker(void);            // opens and closes it as it is wanted; from the USB process's loop only
#define STREAM_PACKET_LIMIT 1024u
int startUsbStream(UsbDevice *device, uint32_t endpoint, uint32_t packetSize, uint32_t interval);     // the one there can be
uint8_t *nextUsbPacket(void);       // NULL: enough are under way
void sendUsbPacket(uint32_t byteCount);
void stopUsbStream(void);           // startUsbStream begins it anew
int usbStreamHasFailed(void);       // packets do not get there any more
void hurryUsbStream(void);          // after some were sent
int isFarUsbDevice(const UsbDevice *device);    // in a Thunderbolt device
int openBrightness(UsbReader *reader);      // Brightness.c: is this interface a Thunderbolt display's for that? As openMouse
#endif

static inline uint64_t controllerAddress(const volatile void *memory) { return physicalAddress((const void *)memory) + USB_MEMORY_OFFSET; }
static inline void settleOrder(void) { __asm__ volatile("dsb sy" ::: "memory"); }

// MARK: - The controller's driver, which has askUsbDevice too. Results are 0 or an error.

int startUsbControllers(void);              // is there one?
void takeUsbEvents(void);
void lookAtUsbControllers(uint32_t look);   // at their own ports, and with lookAtUsbDevices at the devices
int openUsbDevice(UsbDevice *device);       // gives it a slot
int addressUsbDevice(UsbDevice *device);
int changeUsbPacketSize(UsbDevice *device); // to controlPacketSize
int startUsbReaders(UsbDevice *device, uint32_t count);
void closeUsbDevice(UsbDevice *device);

#endif
