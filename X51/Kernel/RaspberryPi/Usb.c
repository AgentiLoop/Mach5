// USB: finds hubs, keyboards and mice, at the start and whenever they are plugged in. The controller
// is the matter of UsbXhci.c, or UsbDwc2.c in QEMU's Pi 4.
//
// The controllers are looked after by a kernel process, about a hundred times a second, and not by
// interrupts. What they and the processor both write is in two megabytes that are not cached.
#include "UsbController.h"

#define DEEPEST_HUB 5u
#define ANSWER_MILLISECONDS 1000u
#define LOOK_MILLISECONDS 8u
#define COAST_MILLISECONDS 4u       // while something scrolls by itself: several times a picture, or it goes unevenly

static int hasNewInput;

// MARK: - Memory the controllers see

static uint8_t *nextSharedPage, *sharedEnd;

void *takeUsbMemory(uint32_t pageCount) {
    uint8_t *pages = nextSharedPage;
    if (pages + pageCount * PAGE_SIZE > sharedEnd) return NULL;
    nextSharedPage += pageCount * PAGE_SIZE;
    return pages;
}

// MARK: - What the controller says

void takeUsbReport(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    reader->take(reader, report, byteCount);
    hasNewInput = 1;
}

static void takeAllEvents(void) {
    takeUsbEvents();
    if (hasNewInput) { hasNewInput = 0; inputWasAdded(); }
#ifdef FAR_USB_LIMIT
    tendSpeaker();
#endif
}

// Until there is a result; keyboards and mice go on meanwhile. Most come at once.
uint32_t waitForUsbResult(volatile uint32_t *result) {
    uint64_t start = readTimeBase(), patience = start + timeBaseHertz / 2000, limit = start + ticksFromMilliseconds(ANSWER_MILLISECONDS);
    for (;;) {
        takeAllEvents();
        if (*result) return *result;
        uint64_t now = readTimeBase();
        if (now > limit) return 0;
        if (now > patience) sleepMilliseconds(1);
    }
}

// MARK: - Hubs

enum { HubPortReset = 4, HubPortPower = 8, HubPortConnectionChange = 16, HubPortResetChange = 20 };
#define HUB_PORT_CONNECTED      0x1u
#define HUB_PORT_ENABLED        0x2u
#define HUB_PORT_LOW_SPEED      0x200u
#define HUB_PORT_HIGH_SPEED     0x400u
#define REQUEST_HUB_SET         USB_REQUEST(0x23, 3)
#define REQUEST_HUB_CLEAR       USB_REQUEST(0x23, 1)
#define REQUEST_HUB_STATUS      USB_REQUEST(0xA3, 0)
#define REQUEST_HUB_DESCRIPTION USB_REQUEST(0xA0, 6)

static void takeHubReport(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    if (byteCount) reader->device->changedPorts |= report[0];   // the first bit is the hub's own; ports from 1
}

static int openHub(UsbDevice *device, UsbReader *reader) {
    uint8_t description[8];
    int status = askUsbDevice(device, REQUEST_HUB_DESCRIPTION, 0x2900, 0, description, sizeof description);
    if (status < 0) return status;
    device->portCount = description[2] > HUB_PORT_LIMIT - 1 ? HUB_PORT_LIMIT - 1 : description[2];
    reader->take = takeHubReport;
    return 0;
}

static void powerHubPorts(UsbDevice *device) {
    for (uint32_t port = 1; port <= device->portCount; port++) askUsbDevice(device, REQUEST_HUB_SET, HubPortPower, port, NULL, 0);
    sleepMilliseconds(150);
    device->changedPorts = (2u << device->portCount) - 2;
}

static int readHubPort(UsbDevice *hub, uint32_t port, uint32_t *state) { return askUsbDevice(hub, REQUEST_HUB_STATUS, 0, port, state, 4); }

static void lookAtHubPort(UsbDevice *hub, uint32_t port) {
    uint32_t state = 0;
    if (readHubPort(hub, port, &state) < 0) return;
    int hasChanged = state >> HubPortConnectionChange & 1;
    for (uint32_t change = HubPortConnectionChange; change <= HubPortResetChange; change++) if (state >> change & 1) askUsbDevice(hub, REQUEST_HUB_CLEAR, change, port, NULL, 0);
    if (hub->children[port] && (hasChanged || !(state & HUB_PORT_CONNECTED))) { removeUsbDevice(hub->children[port]); hub->children[port] = NULL; }
    if (!(state & HUB_PORT_CONNECTED)) { hub->failures[port] = 0; return; }
    if (hub->children[port] || hub->failures[port] >= USB_ATTEMPTS) return;

    sleepMilliseconds(100);         // until the plug sits still
    if (askUsbDevice(hub, REQUEST_HUB_SET, HubPortReset, port, NULL, 0) < 0) return;
    for (uint32_t waited = 0; waited < 50; waited++) {
        sleepMilliseconds(10);
        if (readHubPort(hub, port, &state) < 0) return;
        if (state >> HubPortResetChange & 1) break;
    }
    askUsbDevice(hub, REQUEST_HUB_CLEAR, HubPortResetChange, port, NULL, 0);
    if (state & HUB_PORT_ENABLED) {
        sleepMilliseconds(10);
        hub->children[port] = addUsbDevice(hub->controller, hub, port, state & HUB_PORT_LOW_SPEED ? SpeedLow : state & HUB_PORT_HIGH_SPEED ? SpeedHigh : SpeedFull);
    }
    if (hub->children[port]) return;
    hub->failures[port]++;
    hub->changedPorts |= 1u << port;    // once more
}

// MARK: - Devices

#define CLASS_KEYBOARDS_AND_MICE 3u
#define CLASS_HUB 9u
#define CLASS_MAKERS_OWN 0xFFu
#define DESCRIPTION_INTERFACE 4u
#define DESCRIPTION_ENDPOINT 5u
#define DESCRIPTION_REPORTS 0x21u

// How often the controller asks: 2 to the power of this eighths of a millisecond.
static uint32_t intervalOf(const UsbDevice *device, uint32_t stated) {
    uint32_t power = 0;
    if (device->speed == SpeedHigh) return stated == 0 ? 0 : stated > 16 ? 15 : stated - 1;
    while (power < 7 && 2u << power <= stated) power++;
    return power + 3;
}

// Goes through what the device says it consists of, and finds drivers.
static uint32_t openInterfaces(UsbDevice *device, const uint8_t *text, uint32_t length) {
    uint32_t count = 0;
    UsbReader *waiting = NULL;      // for its endpoint
    int writer = 0;                 // and another one, to be written to
    for (uint32_t position = 0; position + 2 <= length && text[position] >= 2 && position + text[position] <= length; position += text[position]) {
        const uint8_t *part = text + position;
        if (part[1] == DESCRIPTION_INTERFACE && part[0] >= 9) {
            waiting = NULL;
            writer = 0;
            if (count == USB_READER_LIMIT || part[3] != 0) continue;        // other settings of the same interface
            UsbReader *reader = &device->readers[count];
            if (reader->state) kernelRelease(reader->state, reader->stateSize);     // of an interface without an endpoint
            memset(reader, 0, sizeof *reader);
            reader->device = device;
            reader->interfaceNumber = part[2];
            uint32_t reportsLength = 0;
            for (const uint8_t *next = part + part[0]; next + 9 <= text + length && next[0] >= 2 && next[1] != DESCRIPTION_INTERFACE; next += next[0]) {
                if (next[1] == DESCRIPTION_REPORTS && next[0] >= 9) reportsLength = next[7] | (uint32_t)next[8] << 8;
            }
            int status = -X51ErrorNotSupported;
            if (part[5] == CLASS_HUB) status = openHub(device, reader);
            if (part[5] == CLASS_KEYBOARDS_AND_MICE) {
                status = openKeyboard(reader, part[6], part[7]);
                if (status < 0 && reportsLength) status = openPad(reader, part[5], part[6], part[7], reportsLength);
                if (status < 0 && reportsLength) status = openMouse(reader, part[6], part[7], reportsLength);
#ifdef FAR_USB_LIMIT
                if (status < 0 && reportsLength) status = openBrightness(reader);
#endif
            }
            if (part[5] == CLASS_MAKERS_OWN) status = openPad(reader, part[5], part[6], part[7], 0);
            if (status == 0) waiting = reader;
            writer = status == 0 && reader->isWriter && !device->writeEndpoint;
        } else if (part[1] == DESCRIPTION_ENDPOINT && part[0] >= 7 && waiting && part[2] & 0x80 && (part[3] & 3) == 3) {
            waiting->endpoint = (part[2] & 15u) * 2 + 1;
            waiting->packetSize = (part[4] | (uint32_t)part[5] << 8) & 0x7FF;
            if (waiting->packetSize > USB_REPORT_LIMIT) waiting->packetSize = USB_REPORT_LIMIT;
            waiting->interval = intervalOf(device, part[6]);
            waiting = NULL;
            count++;
        } else if (part[1] == DESCRIPTION_ENDPOINT && part[0] >= 7 && writer && !(part[2] & 0x80) && (part[3] & 3) == 3) {
            device->writeEndpoint = (part[2] & 15u) * 2;
            device->writePacketSize = (part[4] | (uint32_t)part[5] << 8) & 0x7FF;
            if (device->writePacketSize > USB_REPORT_LIMIT) device->writePacketSize = USB_REPORT_LIMIT;
            device->writeInterval = intervalOf(device, part[6]);
            writer = 0;
        }
    }
    return count;
}

static int prepareDevice(UsbDevice *device) {
    device->controlPacketSize = device->speed == SpeedHigh ? 64 : 8;
    int status = addressUsbDevice(device);
    if (status < 0) return status;
    sleepMilliseconds(10);

    uint8_t text[8];
    status = askUsbDevice(device, USB_REQUEST(0x80, 6), 0x0100, 0, text, sizeof text);
    if (status < 0) return status;
    if (text[7] != device->controlPacketSize && (text[7] == 16 || text[7] == 32 || text[7] == 64)) {
        device->controlPacketSize = text[7];
        status = changeUsbPacketSize(device);
        if (status < 0) return status;
    }
    uint8_t head[9];
    status = askUsbDevice(device, USB_REQUEST(0x80, 6), 0x0200, 0, head, sizeof head);
    if (status < 0) return status;
    uint32_t length = head[2] | (uint32_t)head[3] << 8;
    if (length > USB_CONTROL_BYTES) length = USB_CONTROL_BYTES;
    uint8_t *configuration = kernelAllocate(USB_CONTROL_BYTES);
    if (!configuration) return -X51ErrorOutOfMemory;
    status = askUsbDevice(device, USB_REQUEST(0x80, 6), 0x0200, 0, configuration, length);
    if (status == 0) status = askUsbDevice(device, USB_REQUEST(0x00, 9), head[5], 0, NULL, 0);
    uint32_t count = status == 0 ? openInterfaces(device, configuration, length) : 0;
#ifdef FAR_USB_LIMIT
    if (status == 0 && count == 0) openSpeaker(device, configuration, length);
#endif
    kernelRelease(configuration, USB_CONTROL_BYTES);
    if (status < 0 || count == 0) return status;            // nothing X51 has a use for: it is left alone
    status = startUsbReaders(device, count);
    if (status == 0 && device->portCount) powerHubPorts(device);
    return status;
}

void removeUsbDevice(UsbDevice *device) {
    for (uint32_t port = 1; port <= device->portCount; port++) if (device->children[port]) removeUsbDevice(device->children[port]);
    device->isGone = 1;
#ifdef FAR_USB_LIMIT
    leaveSpeaker(device);
#endif
    for (uint32_t number = 0; number < USB_READER_LIMIT; number++) {
        UsbReader *reader = &device->readers[number];
        if (!reader->state) continue;
        if (reader->leave) { reader->leave(reader); inputWasAdded(); }
        kernelRelease(reader->state, reader->stateSize);
    }
    closeUsbDevice(device);
    kernelRelease(device, sizeof *device);
}

UsbDevice *addUsbDevice(UsbController *controller, UsbDevice *hub, uint32_t port, uint32_t speed) {
    if (hub && hub->depth == DEEPEST_HUB) return NULL;
    UsbDevice *device = kernelAllocate(sizeof *device);
    if (!device) return NULL;
    device->controller = controller;
    device->speed = speed;
    device->hub = hub;
    device->hubPort = port;
    device->depth = hub ? hub->depth + 1 : 0;
    if (openUsbDevice(device) < 0) { kernelRelease(device, sizeof *device); return NULL; }
    int status = prepareDevice(device);
    uint32_t readerCount = 0;
    for (uint32_t number = 0; number < USB_READER_LIMIT; number++) if (device->readers[number].endpoint) readerCount++;
    tellUsb("USB: port %u%s, speed %u: error %d, %u in use, %u ports\n", (unsigned)port, hub ? " of a hub" : "", (unsigned)speed, -status, (unsigned)readerCount, (unsigned)device->portCount);
    (void)readerCount;
    if (status == 0) return device;
    removeUsbDevice(device);
    return NULL;
}

void lookAtUsbDevices(UsbDevice **devices) {
    for (uint32_t slot = 1; slot <= USB_SLOT_LIMIT; slot++) {
        UsbDevice *device = devices[slot];
        if (!device) continue;
        for (uint32_t port = 1; port <= device->portCount && device->changedPorts; port++) {
            if (!(device->changedPorts >> port & 1)) continue;
            device->changedPorts &= ~(1u << port);
            lookAtHubPort(device, port);
        }
        for (uint32_t number = 0; number < USB_READER_LIMIT; number++) if (device->readers[number].endpoint && device->readers[number].tend) device->readers[number].tend(&device->readers[number]);
    }
}

static void runUsb(void) {
#ifdef FAR_USB_LIMIT
    currentThread->keepsTime = 1;   // a loudspeaker waits for nobody
#endif
    for (uint32_t look = 0;; look++) {
        takeAllEvents();
        repeatKeys();
        int isCoasting = coastScrolling();
        inputWasAdded();
        lookAtUsbControllers(look);
#ifdef FAR_USB_LIMIT
        readySpeaker();
#endif
        sleepMilliseconds(isCoasting ? COAST_MILLISECONDS : LOOK_MILLISECONDS);
    }
}

void startUsb(void) {
    nextSharedPage = kernelAddress(SHARED_MEMORY_ADDRESS);
    sharedEnd = nextSharedPage + SHARED_MEMORY_SIZE;
    // Start.S has it uncached; whoever was here before may have left something in the cache.
    for (uint8_t *line = nextSharedPage; line < sharedEnd; line += 16) __asm__ volatile("dc civac, %0" :: "r"(line) : "memory");
    settleOrder();
    memset(nextSharedPage, 0, SHARED_MEMORY_SIZE);
    if (startUsbControllers()) startKernelProcess("USB", runUsb);
}
