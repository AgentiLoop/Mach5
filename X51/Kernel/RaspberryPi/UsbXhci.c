// The USB controllers of the xHCI standard: on the Pi 5 the two in RP1, the chip with the sockets,
// on an M1 the chip of a Mac mini's USB-A sockets.
#include "UsbController.h"

#ifdef USB_ADDRESSES

// The controller's registers.
#define CAPABILITY_PARAMETERS_1 0x04u
#define CAPABILITY_PARAMETERS_2 0x08u
#define CAPABILITY_PARAMETERS_3 0x10u
#define CAPABILITY_DOORBELLS    0x14u
#define CAPABILITY_RUNTIME      0x18u
#define OPERATION_COMMAND       0x00u   // from here on after the capabilities
#define OPERATION_STATUS        0x04u
#define OPERATION_COMMAND_RING  0x18u
#define OPERATION_DEVICES       0x30u
#define OPERATION_CONFIGURE     0x38u
#define OPERATION_PORTS         0x400u
#define COMMAND_RUN             1u
#define COMMAND_RESET           2u
#define STATUS_HALTED           1u
#define STATUS_NOT_READY        0x800u
#define RUNTIME_EVENTS          0x20u   // the first interrupter
#define EVENTS_SEGMENT_COUNT    0x08u
#define EVENTS_SEGMENTS         0x10u
#define EVENTS_POSITION         0x18u
#define EVENTS_BUSY             8u

// A port's.
#define PORT_CONNECTED          0x1u
#define PORT_ENABLED            0x2u
#define PORT_RESET              0x10u
#define PORT_POWER              0x200u
#define PORT_CHANGES            0x00FE0000u
#define PORT_KEPT               0x0E00C200u     // what is written back as it was read

// The controller of the maker's own around it (DWC3).
#define DWC3_CONTROL            0xC110u
#define DWC3_USER_CONTROL_1     0xC11Cu
#define DWC3_IDENTIFIER         0xC120u
#define DWC3_IDENTIFIER_OLD     0x5533u
#define DWC3_IDENTIFIER_31      0x3331u
#define DWC3_ROLE_MASK          (3u << 12)
#define DWC3_ROLE_HOST          (1u << 12)
#define DWC3_NO_PARKING         (1u << 17 | 1u << 15)   // the Pi's device tree wants it, at two speeds

// What goes around in rings.
#define ITEM_KIND(kind)         ((uint32_t)(kind) << 10)
#define ITEM_KIND_OF(control)   ((control) >> 10 & 63)
#define ITEM_CYCLE              1u
#define ITEM_TURNS_CYCLE        2u
#define ITEM_REPORTS            0x20u
#define ITEM_HOLDS_DATA         0x40u
#define ITEM_READS              0x10000u
#define ITEM_IS_SOON            (1u << 31)      // of a stream: in the next time there is
enum {
    ItemNormal = 1, ItemSetup = 2, ItemData = 3, ItemStatus = 4, ItemStream = 5, ItemLink = 6, ItemEnableSlot = 9, ItemDisableSlot = 10, ItemAddressDevice = 11,
    ItemConfigureEndpoints = 12, ItemEvaluateContext = 13, ItemResetEndpoint = 14, ItemStopEndpoint = 15, ItemSetPosition = 16,
    EventTransfer = 32, EventCommandDone = 33
};
enum { ResultSuccess = 1, ResultShort = 13, ResultRanDry = 14, ResultMissed = 23, ResultStopped = 26, ResultStoppedShort = 28 };

#ifdef USB_IS_PLAIN
#define OWN_LIMIT 1u
#else
#define OWN_LIMIT 2u
#endif
#ifdef FAR_USB_LIMIT
#define CONTROLLER_LIMIT (OWN_LIMIT + FAR_USB_LIMIT)
#else
#define CONTROLLER_LIMIT OWN_LIMIT
#endif
#define PORT_LIMIT 16u
#define RING_LENGTH 64u
#define EVENT_COUNT 256u
#define QUEUED_REPORTS 8u
#define READER_RING_LENGTH 16u
#define LARGEST_CONTEXT 64u
#define CONTROL_ENDPOINT 1u
#define PORTS_EVERY 12u             // looks
#define PORTS_TOLD_AT 500u          // the look, some seconds after the start

// What a device has in the memory the controller sees: two pages.
struct SharedDevice {
    uint8_t contexts[32 * LARGEST_CONTEXT];
    Item controlItems[RING_LENGTH];
    uint8_t controlData[USB_CONTROL_BYTES];
    struct { Item items[READER_RING_LENGTH]; uint8_t reports[QUEUED_REPORTS][USB_REPORT_LIMIT]; } readers[USB_READER_LIMIT];
    Item writeItems[READER_RING_LENGTH];
    uint8_t writes[QUEUED_REPORTS][USB_REPORT_LIMIT];
};
_Static_assert(sizeof(SharedDevice) <= 2 * PAGE_SIZE, "two pages");

struct UsbController {
    int runs;                       // 0: there is none, or it is gone: its registers may not be touched
    PhysicalAddress base, operation, runtime, doorbells;
    uint32_t contextSize, slotLimit, portCount;
    uint64_t *deviceTable;
    uint8_t *input;                 // the contexts of a command
    Ring commands;
    Item *events;
    uint32_t nextEvent, eventCycle;
    uint64_t commandAddress;        // of the one that is waited for
    volatile uint32_t commandResult;
    uint32_t commandSlot;
    UsbDevice *devices[USB_SLOT_LIMIT + 1], *rootDevices[PORT_LIMIT];
    uint8_t failures[PORT_LIMIT];
};

typedef UsbController Controller;
static Controller controllers[CONTROLLER_LIMIT];
#ifdef FAR_USB_LIMIT
#define STREAM_LENGTH 65u           // with the link
#define STREAM_MOST 60u             // packets under way
#define STREAM_MOST_FAILED 8u       // packets, one after the other
static struct { const UsbDevice *device, *known; uint32_t endpoint, waiting, failed, missed, result; Ring ring; uint8_t *packets; } stream;     // known: whose endpoint the controller has
#endif
static void writeWide(PhysicalAddress address, uint64_t value) {
    writeDevice(address, (uint32_t)value);
    writeDevice(address + 4, (uint32_t)(value >> 32));
}

// MARK: - Rings

static void startRing(Ring *ring, Item *items, uint32_t length) {
    memset(items, 0, length * sizeof *items);
    uint64_t start = controllerAddress(items);
    items[length - 1] = (Item){ (uint32_t)start, (uint32_t)(start >> 32), 0, ITEM_KIND(ItemLink) | ITEM_TURNS_CYCLE };
    *ring = (Ring){ items, length, 0, ITEM_CYCLE };
}

// The controller takes an item when its cycle bit has turned: that is written last. Its address.
static uint64_t addItem(Ring *ring, uint64_t parameter, uint32_t status, uint32_t control) {
    volatile Item *item = &ring->items[ring->next];
    item->low = (uint32_t)parameter;
    item->high = (uint32_t)(parameter >> 32);
    item->status = status;
    settleOrder();
    item->control = control | ring->cycle;
    if (++ring->next == ring->length - 1) {
        volatile Item *link = &ring->items[ring->next];
        settleOrder();
        link->control = (link->control & ~ITEM_CYCLE) | ring->cycle;
        ring->next = 0;
        ring->cycle ^= ITEM_CYCLE;
    }
    return controllerAddress(item);
}

static void ringDoorbell(const Controller *controller, uint32_t slot, uint32_t endpoint) {
    settleOrder();
    if (controller->runs) writeDevice(controller->doorbells + slot * 4, endpoint);
}

static void queueReport(UsbDevice *device, uint32_t number, uint32_t buffer) {
    UsbReader *reader = &device->readers[number];
    addItem(&device->readerRings[number], controllerAddress(device->shared->readers[number].reports[buffer]), reader->packetSize, ITEM_KIND(ItemNormal) | ITEM_REPORTS);
}

// MARK: - What the controller says

static void takeTransferEvent(Controller *controller, const Item *event) {
    uint32_t slot = event->control >> 24, endpoint = event->control >> 16 & 31, result = event->status >> 24;
    UsbDevice *device = slot <= USB_SLOT_LIMIT ? controller->devices[slot] : NULL;
    if (!device || device->isGone) return;
    if (endpoint == CONTROL_ENDPOINT) { device->controlResult = result; return; }
#ifdef FAR_USB_LIMIT
    if (device == stream.device && endpoint == stream.endpoint) {
        uint64_t done = (((uint64_t)event->high << 32 | event->low) - controllerAddress(stream.ring.items)) / sizeof(Item);
        if (done < STREAM_LENGTH - 1) stream.waiting = (stream.ring.next + STREAM_LENGTH - 2 - (uint32_t)done) % (STREAM_LENGTH - 1);
        if (result == ResultMissed) stream.missed++;
        else if (result == ResultSuccess || result == ResultShort) stream.failed = 0;
        else if (result != ResultRanDry && (result < ResultStopped || result > ResultStoppedShort)) { stream.failed++; stream.result = result; }
        return;
    }
#endif
    for (uint32_t number = 0; number < USB_READER_LIMIT; number++) {
        UsbReader *reader = &device->readers[number];
        if (reader->endpoint != endpoint) continue;
        if (result != ResultSuccess && result != ResultShort) { reader->endpoint = 0; return; }     // most often it has been pulled out
        uint32_t buffer = reader->nextTransfer, missing = event->status & 0xFFFFFF;
        uint8_t report[USB_REPORT_LIMIT];
        reader->nextTransfer = (buffer + 1) % QUEUED_REPORTS;
        memcpy(report, device->shared->readers[number].reports[buffer], sizeof report);
        queueReport(device, number, buffer);
        ringDoorbell(controller, slot, endpoint);
        takeUsbReport(reader, report, missing < reader->packetSize ? reader->packetSize - missing : 0);
        return;
    }
}

static void takeEvents(Controller *controller) {
    int hasTaken = 0;
    for (;;) {
        const volatile Item *place = &controller->events[controller->nextEvent];
        if ((place->control & ITEM_CYCLE) != controller->eventCycle) break;
        settleOrder();
        Item event = { place->low, place->high, place->status, place->control };
        if (++controller->nextEvent == EVENT_COUNT) { controller->nextEvent = 0; controller->eventCycle ^= ITEM_CYCLE; }
        hasTaken = 1;
        if (ITEM_KIND_OF(event.control) == EventTransfer) takeTransferEvent(controller, &event);
        if (ITEM_KIND_OF(event.control) == EventCommandDone && ((uint64_t)event.high << 32 | event.low) == controller->commandAddress) {
            controller->commandSlot = event.control >> 24;
            controller->commandResult = event.status >> 24;
        }
    }
    if (hasTaken) writeWide(controller->runtime + RUNTIME_EVENTS + EVENTS_POSITION, controllerAddress(&controller->events[controller->nextEvent]) | EVENTS_BUSY);
}

void takeUsbEvents(void) {
    for (uint32_t index = 0; index < CONTROLLER_LIMIT; index++) if (controllers[index].runs) takeEvents(&controllers[index]);
}

static int runCommand(Controller *controller, uint64_t parameter, uint32_t control) {
    if (!controller->runs) return -X51ErrorDevice;
    controller->commandResult = 0;
    controller->commandAddress = addItem(&controller->commands, parameter, 0, control);
    ringDoorbell(controller, 0, 0);
    return waitForUsbResult(&controller->commandResult) == ResultSuccess ? 0 : -X51ErrorDevice;
}

// MARK: - Contexts: what the controller has to know of a device

static uint32_t *inputContext(Controller *controller, uint32_t index) { return (uint32_t *)(controller->input + (index + 1) * controller->contextSize); }

static void beginInput(Controller *controller, uint32_t added) {
    memset(controller->input, 0, PAGE_SIZE);
    ((uint32_t *)controller->input)[1] = added;
}

static void describeDevice(UsbDevice *device, uint32_t lastContext) {
    uint32_t *context = inputContext(device->controller, 0);
    context[0] = device->route | device->speed << 20 | (device->portCount ? 1u << 26 : 0) | lastContext << 27;
    context[1] = device->rootPort << 16 | device->portCount << 24;
    if (device->speed != SpeedFull && device->speed != SpeedLow) return;
    // A slow device behind a fast hub: that hub speaks for it.
    for (const UsbDevice *child = device; child->hub; child = child->hub) {
        if (child->hub->speed != SpeedHigh) continue;
        context[2] = child->hub->slot | child->hubPort << 8;
        return;
    }
}

enum { EndpointStreams = 1, EndpointWrites = 3, EndpointControl = 4, EndpointReports = 7 };

static void describeEndpoint(Controller *controller, uint32_t endpoint, uint32_t kind, uint32_t packetSize, uint32_t interval, const Ring *ring) {
    uint32_t *context = inputContext(controller, endpoint);
    uint64_t start = controllerAddress(ring->items) | ITEM_CYCLE;
    context[0] = interval << 16;
    context[1] = (kind == EndpointStreams ? 0 : 3u << 1) | kind << 3 | packetSize << 16;        // three attempts
    context[2] = (uint32_t)start;
    context[3] = (uint32_t)(start >> 32);
    context[4] = kind == EndpointControl ? 8 : packetSize | packetSize << 16;
}

static uint32_t endpointState(const UsbDevice *device, uint32_t endpoint) {
    return *(const volatile uint32_t *)(device->shared->contexts + endpoint * device->controller->contextSize) & 7;
}

// After a request that failed the control endpoint has to be told to begin again.
static void recoverControl(UsbDevice *device) {
    enum { StateRunning = 1, StateHalted = 2 };
    Controller *controller = device->controller;
    uint32_t which = device->slot << 24 | CONTROL_ENDPOINT << 16, state = endpointState(device, CONTROL_ENDPOINT);
    if (state == StateHalted) runCommand(controller, 0, ITEM_KIND(ItemResetEndpoint) | which);
    else if (state == StateRunning) runCommand(controller, 0, ITEM_KIND(ItemStopEndpoint) | which);
    startRing(&device->control, device->shared->controlItems, RING_LENGTH);
    runCommand(controller, controllerAddress(device->shared->controlItems) | ITEM_CYCLE, ITEM_KIND(ItemSetPosition) | which);
}

int askUsbDevice(UsbDevice *device, uint32_t kindAndRequest, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    int reads = (kindAndRequest & USB_FROM_DEVICE) != 0;
    uint64_t setup = kindAndRequest | value << 16 | (uint64_t)index << 32 | (uint64_t)byteCount << 48;
    if (device->isGone) return -X51ErrorDevice;
    if (byteCount > USB_CONTROL_BYTES) return -X51ErrorInvalid;
    memset(device->shared->controlData, 0, byteCount);
    if (!reads && byteCount) memcpy(device->shared->controlData, data, byteCount);
    device->controlResult = 0;
    addItem(&device->control, setup, 8, ITEM_KIND(ItemSetup) | ITEM_HOLDS_DATA | (byteCount ? (reads ? 3u : 2u) << 16 : 0));
    if (byteCount) addItem(&device->control, controllerAddress(device->shared->controlData), byteCount, ITEM_KIND(ItemData) | (reads ? ITEM_READS : 0));
    addItem(&device->control, 0, 0, ITEM_KIND(ItemStatus) | ITEM_REPORTS | (byteCount && reads ? 0 : ITEM_READS));
    ringDoorbell(device->controller, device->slot, CONTROL_ENDPOINT);
    if (waitForUsbResult(&device->controlResult) != ResultSuccess) { recoverControl(device); return -X51ErrorDevice; }
    if (reads && byteCount) memcpy(data, device->shared->controlData, byteCount);
    return 0;
}

// MARK: - Devices

int openUsbDevice(UsbDevice *device) {
    static SharedDevice *shared[CONTROLLER_LIMIT][USB_SLOT_LIMIT + 1];     // made when first needed, and kept
    Controller *controller = device->controller;
    if (runCommand(controller, 0, ITEM_KIND(ItemEnableSlot)) < 0 || controller->commandSlot == 0 || controller->commandSlot > USB_SLOT_LIMIT) return -X51ErrorDevice;
    device->slot = controller->commandSlot;
    device->rootPort = device->hub ? device->hub->rootPort : device->hubPort;
    device->route = device->hub ? device->hub->route | device->hubPort << 4 * device->hub->depth : 0;
    SharedDevice **place = &shared[controller - controllers][device->slot];
    if (!*place) *place = takeUsbMemory(2);
    device->shared = *place;
    controller->devices[device->slot] = device;
    if (!device->shared) { closeUsbDevice(device); return -X51ErrorOutOfMemory; }
    memset(device->shared, 0, sizeof *device->shared);
    return 0;
}

int addressUsbDevice(UsbDevice *device) {
    Controller *controller = device->controller;
    startRing(&device->control, device->shared->controlItems, RING_LENGTH);
    beginInput(controller, 3);
    describeDevice(device, 1);
    describeEndpoint(controller, CONTROL_ENDPOINT, EndpointControl, device->controlPacketSize, 0, &device->control);
    controller->deviceTable[device->slot] = controllerAddress(device->shared->contexts);
    return runCommand(controller, controllerAddress(controller->input), ITEM_KIND(ItemAddressDevice) | device->slot << 24);
}

int changeUsbPacketSize(UsbDevice *device) {
    Controller *controller = device->controller;
    beginInput(controller, 2);
    describeEndpoint(controller, CONTROL_ENDPOINT, EndpointControl, device->controlPacketSize, 0, &device->control);
    return runCommand(controller, controllerAddress(controller->input), ITEM_KIND(ItemEvaluateContext) | device->slot << 24);
}

int startUsbReaders(UsbDevice *device, uint32_t count) {
    Controller *controller = device->controller;
    uint32_t added = 1, last = 1;
    beginInput(controller, 0);
    for (uint32_t number = 0; number < count; number++) {
        UsbReader *reader = &device->readers[number];
        startRing(&device->readerRings[number], device->shared->readers[number].items, READER_RING_LENGTH);
        describeEndpoint(controller, reader->endpoint, EndpointReports, reader->packetSize, reader->interval, &device->readerRings[number]);
        added |= 1u << reader->endpoint;
        if (reader->endpoint > last) last = reader->endpoint;
    }
    if (device->writeEndpoint) {
        startRing(&device->writeRing, device->shared->writeItems, READER_RING_LENGTH);
        describeEndpoint(controller, device->writeEndpoint, EndpointWrites, device->writePacketSize, device->writeInterval, &device->writeRing);
        added |= 1u << device->writeEndpoint;
        if (device->writeEndpoint > last) last = device->writeEndpoint;
    }
    describeDevice(device, last);
    ((uint32_t *)controller->input)[1] = added;
    int status = runCommand(controller, controllerAddress(controller->input), ITEM_KIND(ItemConfigureEndpoints) | device->slot << 24);
    for (uint32_t number = 0; number < count && status == 0; number++) {
        for (uint32_t buffer = 0; buffer < QUEUED_REPORTS; buffer++) queueReport(device, number, buffer);
        ringDoorbell(controller, device->slot, device->readers[number].endpoint);
    }
    return status;
}

int tellUsbDevice(UsbDevice *device, const void *data, uint32_t byteCount) {
    if (device->isGone || !device->writeEndpoint || byteCount > device->writePacketSize) return -X51ErrorDevice;
    uint8_t *memory = device->shared->writes[device->nextWrite++ % QUEUED_REPORTS];      // few are sent, so the oldest is gone by then
    memcpy(memory, data, byteCount);
    addItem(&device->writeRing, controllerAddress(memory), byteCount, ITEM_KIND(ItemNormal));
    ringDoorbell(device->controller, device->slot, device->writeEndpoint);
    return 0;
}

#ifdef FAR_USB_LIMIT
int startUsbStream(UsbDevice *device, uint32_t endpoint, uint32_t packetSize, uint32_t interval) {
    Controller *controller = device->controller;
    if (!stream.packets) stream.packets = takeUsbMemory((STREAM_LENGTH - 1) * STREAM_PACKET_LIMIT / PAGE_SIZE);
    if (!stream.ring.items) stream.ring.items = takeUsbMemory(1);
    if (!stream.packets || !stream.ring.items) return -X51ErrorOutOfMemory;
    startRing(&stream.ring, stream.ring.items, STREAM_LENGTH);
    beginInput(controller, 1 | 1u << endpoint);
    if (stream.known == device) *(uint32_t *)controller->input = 1u << endpoint;        // in place of the one before
    describeDevice(device, endpoint);
    describeEndpoint(controller, endpoint, EndpointStreams, packetSize, interval, &stream.ring);
    int status = runCommand(controller, controllerAddress(controller->input), ITEM_KIND(ItemConfigureEndpoints) | device->slot << 24);
    stream.device = status < 0 ? NULL : device;
    if (status == 0) stream.known = device;
    stream.endpoint = endpoint;
    stream.waiting = stream.failed = stream.missed = 0;
    return status;
}
void stopUsbStream(void) {
    const UsbDevice *device = stream.device;
    if (!device) return;
    if (!device->isGone) runCommand(device->controller, 0, ITEM_KIND(ItemStopEndpoint) | device->slot << 24 | stream.endpoint << 16);
    if (stream.failed || stream.missed) kernelPrint("USB: the stream stops: %u packets failed at last (%u), %u were too late\n", (unsigned)stream.failed, (unsigned)stream.result, (unsigned)stream.missed);
    stream.device = NULL;
}
int usbStreamHasFailed(void) { return stream.failed >= STREAM_MOST_FAILED; }
uint8_t *nextUsbPacket(void) { return stream.device && stream.waiting < STREAM_MOST ? stream.packets + stream.ring.next * STREAM_PACKET_LIMIT : NULL; }
void sendUsbPacket(uint32_t byteCount) {
    addItem(&stream.ring, controllerAddress(stream.packets + stream.ring.next * STREAM_PACKET_LIMIT), byteCount, ITEM_KIND(ItemStream) | ITEM_REPORTS | ITEM_IS_SOON);
    stream.waiting++;
}
void hurryUsbStream(void) { if (stream.device) ringDoorbell(stream.device->controller, stream.device->slot, stream.endpoint); }
int isFarUsbDevice(const UsbDevice *device) { return device->controller >= controllers + OWN_LIMIT; }
#endif

void closeUsbDevice(UsbDevice *device) {
    Controller *controller = device->controller;
#ifdef FAR_USB_LIMIT
    if (device == stream.device) stream.device = NULL;
    if (device == stream.known) stream.known = NULL;
#endif
    runCommand(controller, 0, ITEM_KIND(ItemDisableSlot) | device->slot << 24);
    controller->deviceTable[device->slot] = 0;
    controller->devices[device->slot] = NULL;
}

// MARK: - The controller's own ports

static PhysicalAddress portAddress(const Controller *controller, uint32_t port) { return controller->operation + OPERATION_PORTS + (port - 1) * 16; }

static void lookAtRootPort(Controller *controller, uint32_t port) {
    PhysicalAddress address = portAddress(controller, port);
    uint32_t state = readDevice(address);
    UsbDevice **device = &controller->rootDevices[port - 1];
    int hasChanged = state >> 17 & 1;
    if (state & PORT_CHANGES) writeDevice(address, (state & PORT_KEPT) | (state & PORT_CHANGES));
    if (*device && (hasChanged || !(state & PORT_CONNECTED))) { removeUsbDevice(*device); *device = NULL; }
    if (!(state & PORT_CONNECTED)) { controller->failures[port - 1] = 0; return; }
    if (*device || controller->failures[port - 1] >= USB_ATTEMPTS) return;
    if ((state >> 10 & 15) >= SpeedSuper) return;   // disks and such; a fast hub's slow half has a port of its own

    sleepMilliseconds(100);         // until the plug sits still
    writeDevice(address, (readDevice(address) & PORT_KEPT) | PORT_RESET);
    for (uint32_t waited = 0; waited < 50; waited++) {
        sleepMilliseconds(10);
        state = readDevice(address);
        if (!(state & PORT_RESET) && state & PORT_ENABLED) break;
    }
    writeDevice(address, (state & PORT_KEPT) | (state & PORT_CHANGES));
    if (state & PORT_ENABLED) {
        sleepMilliseconds(10);
        *device = addUsbDevice(controller, NULL, port, state >> 10 & 15);
    }
    if (!*device && ++controller->failures[port - 1] == USB_ATTEMPTS) kernelPrint("USB: what is in socket %u does not answer\n", (unsigned)port);
}

static int startController(Controller *controller, PhysicalAddress base);

#ifdef FAR_USB_LIMIT
// Those in a Thunderbolt device: one that is gone is let go of without touching it.
static void lookForFarControllers(void) {
    static PhysicalAddress tried[FAR_USB_LIMIT];
    int isHeld = 0;
    for (uint32_t index = 0; index < FAR_USB_LIMIT; index++) {
        Controller *controller = &controllers[OWN_LIMIT + index];
        PhysicalAddress address = farUsbController(index);
        if (!address) {
            tried[index] = 0;
            if (!controller->runs) continue;
            controller->runs = 0;
            for (uint32_t port = 0; port < PORT_LIMIT; port++) if (controller->rootDevices[port]) { removeUsbDevice(controller->rootDevices[port]); controller->rootDevices[port] = NULL; }
            continue;
        }
        holdFarUsb(isHeld = 1);
        if (tried[index]) continue;
        tried[index] = address;
        int status = startController(controller, address);
        if (status < 0) { controller->runs = 0; kernelPrint("USB: controller %u in the Thunderbolt device does not start: error %d\n", (unsigned)index + 1, -status); }
        else kernelPrint("USB: controller %u in the Thunderbolt device runs, %u ports\n", (unsigned)index + 1, (unsigned)controller->portCount);
    }
    holdFarUsb(isHeld);
}
#endif

void lookAtUsbControllers(uint32_t look) {
#ifdef FAR_USB_LIMIT
    lookForFarControllers();
#endif
    for (uint32_t index = 0; index < CONTROLLER_LIMIT; index++) {
        if (!controllers[index].runs) continue;
        for (uint32_t port = 1; look == PORTS_TOLD_AT && port <= controllers[index].portCount; port++) {
            tellUsb("USB: controller %u, status %x, port %u: %x\n", (unsigned)index + 1, readDevice(controllers[index].operation + OPERATION_STATUS), (unsigned)port, readDevice(portAddress(&controllers[index], port)));
        }
        for (uint32_t port = 1; look % PORTS_EVERY == 0 && port <= controllers[index].portCount; port++) lookAtRootPort(&controllers[index], port);
        lookAtUsbDevices(controllers[index].devices);
    }
}

// MARK: - Start

static int waitForBits(PhysicalAddress address, uint32_t bits, uint32_t wanted) {
    for (uint32_t waited = 0; waited < 100; waited++) {
        if ((readDevice(address) & bits) == wanted) return 0;
        sleepMilliseconds(5);
    }
    return -X51ErrorDevice;
}

static int startController(Controller *controller, PhysicalAddress base) {
    static uint8_t *room[CONTROLLER_LIMIT];     // kept: a Thunderbolt device may come again
    static uint32_t roomPages[CONTROLLER_LIMIT];
    memset(controller, 0, sizeof *controller);
#ifndef USB_IS_PLAIN
    uint32_t identifier;
    if (!readDeviceSafely(base + DWC3_IDENTIFIER, &identifier) || (identifier >> 16 != DWC3_IDENTIFIER_OLD && identifier >> 16 != DWC3_IDENTIFIER_31)) return -X51ErrorNotFound;
    uint32_t role = readDevice(base + DWC3_CONTROL);
    if ((role & DWC3_ROLE_MASK) != DWC3_ROLE_HOST) writeDevice(base + DWC3_CONTROL, (role & ~DWC3_ROLE_MASK) | DWC3_ROLE_HOST);
    writeDevice(base + DWC3_USER_CONTROL_1, readDevice(base + DWC3_USER_CONTROL_1) | DWC3_NO_PARKING);
#endif

    uint32_t parameters1 = readDevice(base + CAPABILITY_PARAMETERS_1), parameters2 = readDevice(base + CAPABILITY_PARAMETERS_2);
    controller->base = base;
    controller->operation = base + (readDevice(base) & 0xFF);
    controller->runtime = base + (readDevice(base + CAPABILITY_RUNTIME) & ~31u);
    controller->doorbells = base + (readDevice(base + CAPABILITY_DOORBELLS) & ~3u);
    controller->contextSize = readDevice(base + CAPABILITY_PARAMETERS_3) & 4 ? 64 : 32;
    controller->slotLimit = (parameters1 & 0xFF) < USB_SLOT_LIMIT ? parameters1 & 0xFF : USB_SLOT_LIMIT;
    controller->portCount = parameters1 >> 24 < PORT_LIMIT ? parameters1 >> 24 : PORT_LIMIT;

    writeDevice(controller->operation + OPERATION_COMMAND, readDevice(controller->operation + OPERATION_COMMAND) & ~COMMAND_RUN);
    int status = waitForBits(controller->operation + OPERATION_STATUS, STATUS_HALTED, STATUS_HALTED);
    if (status < 0) return status;
    writeDevice(controller->operation + OPERATION_COMMAND, COMMAND_RESET);
    status = waitForBits(controller->operation + OPERATION_COMMAND, COMMAND_RESET, 0);
    if (status == 0) status = waitForBits(controller->operation + OPERATION_STATUS, STATUS_NOT_READY, 0);
    if (status < 0) return status;

    // One page has the table of devices, the first event segment's description and the list of scratch pages.
    uint32_t scratchCount = (parameters2 >> 21 & 31) << 5 | parameters2 >> 27;
    uint32_t which = (uint32_t)(controller - controllers), pages = 5 + scratchCount;
    if (scratchCount > PAGE_SIZE / 8) return -X51ErrorOutOfMemory;
    if (roomPages[which] < pages) { room[which] = takeUsbMemory(pages); roomPages[which] = room[which] ? pages : 0; }
    uint8_t *tables = room[which];
    if (!tables) return -X51ErrorOutOfMemory;
    memset(tables, 0, pages * PAGE_SIZE);
    Item *commands = (Item *)(tables + 2 * PAGE_SIZE);
    controller->events = (Item *)(tables + 3 * PAGE_SIZE);
    controller->input = tables + 4 * PAGE_SIZE;
    controller->deviceTable = (uint64_t *)tables;
    uint64_t *scratchList = (uint64_t *)(tables + PAGE_SIZE), *segment = (uint64_t *)(tables + PAGE_SIZE / 2);
    for (uint32_t index = 0; index < scratchCount; index++) {
        scratchList[index] = controllerAddress(tables + (5 + index) * PAGE_SIZE);
    }
    if (scratchCount) controller->deviceTable[0] = controllerAddress(scratchList);
    segment[0] = controllerAddress(controller->events);
    segment[1] = EVENT_COUNT;
    controller->eventCycle = ITEM_CYCLE;
    startRing(&controller->commands, commands, RING_LENGTH);
    settleOrder();

    PhysicalAddress events = controller->runtime + RUNTIME_EVENTS;
    writeDevice(controller->operation + OPERATION_CONFIGURE, controller->slotLimit);
    writeWide(controller->operation + OPERATION_DEVICES, controllerAddress(controller->deviceTable));
    writeWide(controller->operation + OPERATION_COMMAND_RING, controllerAddress(commands) | ITEM_CYCLE);
    writeDevice(events + EVENTS_SEGMENT_COUNT, 1);
    writeWide(events + EVENTS_POSITION, controllerAddress(controller->events));
    writeWide(events + EVENTS_SEGMENTS, controllerAddress(segment));
    writeDevice(controller->operation + OPERATION_COMMAND, COMMAND_RUN);
    status = waitForBits(controller->operation + OPERATION_STATUS, STATUS_HALTED, 0);
    for (uint32_t port = 1; port <= controller->portCount; port++) writeDevice(portAddress(controller, port), (readDevice(portAddress(controller, port)) & PORT_KEPT) | PORT_POWER);
    controller->runs = status == 0;
    return status;
}

#ifdef PCI_EXPRESS_ADDRESS
// RP1 is a device on PCI Express. The firmware leaves the link to it up (config.txt), but neither
// the buses numbered nor RP1 at an address, and its windows are not where the device tree has them.
#define LINK_CONTROL            (PCI_EXPRESS_ADDRESS + 0x4008)
#define LINK_CONTROL_BITS       0x3480u     // devices reach memory; what is not there reads as ones
#define LINK_STATUS             (PCI_EXPRESS_ADDRESS + 0x4068)
#define LINK_IS_UP              0x30u
#define LINK_ERRORS             (PCI_EXPRESS_ADDRESS + 0x40A4)
#define LINK_ERRORS_HIDDEN      (1u << 13 | 1u << 19)   // otherwise a read that fails stops the processor
#define LINK_ERROR_VALUE        (PCI_EXPRESS_ADDRESS + 0x4170)
#define CONFIGURATION_INDEX     (PCI_EXPRESS_ADDRESS + 0x9000)
#define CONFIGURATION_DATA      (PCI_EXPRESS_ADDRESS + 0x8000)
#define FIRST_BUS               (1u << 20)
#define RP1_IDENTIFIER          0x00011DE4u

// In the head every PCI device has, the link's own end (at PCI_EXPRESS_ADDRESS) and RP1.
#define HEAD_COMMAND            0x04u
#define HEAD_ADDRESSES          0x10u
#define HEAD_BUSES              0x18u
#define HEAD_MEMORY             0x20u
#define HEAD_FAST_MEMORY        0x24u
#define MAY_ANSWER              2u          // for memory
#define MAY_ASK                 4u

// From the processor to PCI: from RP1_ADDRESS on it is PCI's address 0, 4 GB.
#define WINDOW_OUT              (PCI_EXPRESS_ADDRESS + 0x400C)
#define WINDOW_OUT_RANGE        (PCI_EXPRESS_ADDRESS + 0x4070)
#define WINDOW_OUT_START_HIGH   (PCI_EXPRESS_ADDRESS + 0x4080)
#define WINDOW_OUT_END_HIGH     (PCI_EXPRESS_ADDRESS + 0x4084)
// And back, ten of them.
#define WINDOW_IN(number)       (PCI_EXPRESS_ADDRESS + ((number) <= 3 ? 0x402C + 8 * ((number) - 1) : 0x40D4 + 8 * ((number) - 4)))
#define WINDOW_IN_TARGET(number) (PCI_EXPRESS_ADDRESS + ((number) <= 3 ? 0x40AC + 8 * ((number) - 1) : 0x410C + 8 * ((number) - 4)))
#define WINDOW_IN_COUNT         10u
#define WINDOW_IS_OPEN          1u
#define SIZE_4_MEGABYTES        7u
#define SIZE_64_GIGABYTES       21u

#define RP1_PIN_CONTROL(pin)    (RP1_ADDRESS + 0xD8000 + ((pin) - 34) * 8 + 4)      // the third bank, from pin 34
#define RP1_PIN_PAD(pin)        (RP1_ADDRESS + 0xF8000 + ((pin) - 34) * 4 + 4)
#define PIN_USB_POWER           2u          // what pins 42 and 43 are for
#define PAD_IS_INPUT            0x40u
#define PAD_NO_OUTPUT           0x80u

#define DWC3_RESET              (1u << 11)

static void changeDevice(PhysicalAddress address, uint32_t cleared, uint32_t set) { writeDevice(address, (readDevice(address) & ~cleared) | set); }

static void tellWindows(const char *when) {
    kernelPrint("USB: %s: buses %x, out %x %x %x %x %x\n", when, readDevice(PCI_EXPRESS_ADDRESS + HEAD_BUSES), readDevice(WINDOW_OUT), readDevice(WINDOW_OUT + 4),
                readDevice(WINDOW_OUT_RANGE), readDevice(WINDOW_OUT_START_HIGH), readDevice(WINDOW_OUT_END_HIGH));
    for (uint32_t number = 1; number <= 3; number++) {
        kernelPrint("USB:   in %u: %x %x to %x %x\n", (unsigned)number, readDevice(WINDOW_IN(number)), readDevice(WINDOW_IN(number) + 4), readDevice(WINDOW_IN_TARGET(number)), readDevice(WINDOW_IN_TARGET(number) + 4));
    }
}

static void openWindowIn(uint32_t number, uint64_t from, uint32_t size, uint64_t to) {
    writeDevice(WINDOW_IN(number), (uint32_t)from | size);
    writeDevice(WINDOW_IN(number) + 4, (uint32_t)(from >> 32));
    writeDevice(WINDOW_IN_TARGET(number), (uint32_t)to | WINDOW_IS_OPEN);
    writeDevice(WINDOW_IN_TARGET(number) + 4, (uint32_t)(to >> 32));
}

// As the device tree has them.
static void setWindows(void) {
    uint32_t start = (uint32_t)(RP1_ADDRESS >> 20), end = start + 0xFFF;
    changeDevice(LINK_CONTROL, 0, LINK_CONTROL_BITS);
    writeDevice(WINDOW_OUT, 0);
    writeDevice(WINDOW_OUT + 4, 0);
    changeDevice(WINDOW_OUT_RANGE, 0xFFF0FFF0u, (end & 0xFFF) << 20 | (start & 0xFFF) << 4);
    changeDevice(WINDOW_OUT_START_HIGH, 0xFF, start >> 12);
    changeDevice(WINDOW_OUT_END_HIGH, 0xFF, end >> 12);
    openWindowIn(1, 0, SIZE_4_MEGABYTES, RP1_ADDRESS);
    openWindowIn(2, USB_MEMORY_OFFSET, SIZE_64_GIGABYTES, 0);
    for (uint32_t number = 3; number <= WINDOW_IN_COUNT; number++) {
        changeDevice(WINDOW_IN(number), 31, 0);
        changeDevice(WINDOW_IN_TARGET(number), WINDOW_IS_OPEN, 0);
    }
}

// The firmware may have left it running, and then it does not always stop when told to: its core is
// reset, and gets back what the firmware had set for the bus and the wires.
static void quietController(PhysicalAddress base) {
    static const uint16_t kept[] = { 0xC100, 0xC104, 0xC12C, 0xC200, 0xC2C0, 0xC630 };
    uint32_t values[sizeof kept / sizeof *kept], identifier = readDevice(base + DWC3_IDENTIFIER);
    if (identifier >> 16 != DWC3_IDENTIFIER_OLD) return;
    PhysicalAddress operation = base + (readDevice(base) & 0xFF);
    if (readDevice(operation + OPERATION_STATUS) & STATUS_HALTED) return;
    writeDevice(operation + OPERATION_COMMAND, readDevice(operation + OPERATION_COMMAND) & ~COMMAND_RUN);
    if (waitForBits(operation + OPERATION_STATUS, STATUS_HALTED, STATUS_HALTED) == 0) return;
    for (uint32_t index = 0; index < sizeof kept / sizeof *kept; index++) values[index] = readDevice(base + kept[index]);
    changeDevice(base + DWC3_CONTROL, 0, DWC3_RESET);
    sleepMilliseconds(20);
    changeDevice(base + DWC3_CONTROL, DWC3_RESET | DWC3_ROLE_MASK, DWC3_ROLE_HOST);
    sleepMilliseconds(100);
    for (uint32_t index = 0; index < sizeof kept / sizeof *kept; index++) writeDevice(base + kept[index], values[index]);
    kernelPrint("USB: a controller was running and was reset: status %x\n", readDevice(operation + OPERATION_STATUS));
}

int rp1Answers;

static int reachRP1(void) {
    static const PhysicalAddress controllerAddresses[] = USB_ADDRESSES;
    uint32_t value;
    if (!readDeviceSafely(LINK_STATUS, &value) || (value & LINK_IS_UP) != LINK_IS_UP) { kernelPrint("USB: RP1 cannot be reached: link %x\n", value); return 0; }
    kernelPrint("USB: link %x\n", value);
    tellWindows("found");
    changeDevice(LINK_ERRORS, 0, LINK_ERRORS_HIDDEN);
    writeDevice(LINK_ERROR_VALUE, ~0u);

    writeDevice(PCI_EXPRESS_ADDRESS + HEAD_BUSES, 0x00010100);      // RP1 is alone on bus 1
    writeDevice(CONFIGURATION_INDEX, FIRST_BUS);
    if (!readDeviceSafely(CONFIGURATION_DATA, &value) || value != RP1_IDENTIFIER) { kernelPrint("USB: RP1 is not on its bus: %x\n", value); return 0; }
    kernelPrint("USB: RP1 found: command %x, at %x %x %x\n", readDevice(CONFIGURATION_DATA + HEAD_COMMAND), readDevice(CONFIGURATION_DATA + HEAD_ADDRESSES),
                readDevice(CONFIGURATION_DATA + HEAD_ADDRESSES + 4), readDevice(CONFIGURATION_DATA + HEAD_ADDRESSES + 8));

    // Nothing may be under way while the addresses change. The second is that of the devices, 4 MB.
    writeDevice(CONFIGURATION_DATA + HEAD_COMMAND, 0);
    setWindows();
    writeDevice(CONFIGURATION_DATA + HEAD_ADDRESSES + 4, 0);
    writeDevice(CONFIGURATION_DATA + HEAD_ADDRESSES + 8, 0x400000);
    writeDevice(CONFIGURATION_DATA + HEAD_ADDRESSES, 0x410000);
    writeDevice(PCI_EXPRESS_ADDRESS + HEAD_MEMORY, 0x00400000);     // PCI's first 5 MB are behind the link
    writeDevice(PCI_EXPRESS_ADDRESS + HEAD_FAST_MEMORY, 0x0000FFF0);    // and nothing else
    changeDevice(PCI_EXPRESS_ADDRESS + HEAD_COMMAND, 0xFFFF0000, MAY_ANSWER | MAY_ASK);
    writeDevice(CONFIGURATION_DATA + HEAD_COMMAND, MAY_ANSWER);
    tellWindows("set");
    if (!readDeviceSafely(RP1_ADDRESS, &value) || value == ~0u) { kernelPrint("USB: RP1 does not answer\n"); return 0; }
    kernelPrint("USB: RP1 answers: %x\n", value);
    rp1Answers = 1;

    for (uint32_t index = 0; index < sizeof controllerAddresses / sizeof *controllerAddresses; index++) quietController(controllerAddresses[index]);
    writeDevice(CONFIGURATION_DATA + HEAD_COMMAND, MAY_ANSWER | MAY_ASK);
    for (uint32_t pin = 42; pin <= 43; pin++) {
        uint32_t control = readDevice(RP1_PIN_CONTROL(pin)), pad = readDevice(RP1_PIN_PAD(pin));
        writeDevice(RP1_PIN_PAD(pin), (pad & ~PAD_NO_OUTPUT) | PAD_IS_INPUT);
        writeDevice(RP1_PIN_CONTROL(pin), (control & ~0xF01Fu) | PIN_USB_POWER);
        kernelPrint("USB: power pin %u: %x %x, now %x %x, state %x\n", (unsigned)pin, control, pad, readDevice(RP1_PIN_CONTROL(pin)), readDevice(RP1_PIN_PAD(pin)), readDevice(RP1_PIN_CONTROL(pin) - 4));
    }
    return 1;
}
#elif defined APPLE_SILICON
static int reachRP1(void) { return reachUsbControllers(); }
#else
static int reachRP1(void) { return 1; }
#endif

int startUsbControllers(void) {
    static const PhysicalAddress addresses[OWN_LIMIT] = USB_ADDRESSES;
    uint32_t count = 0;
    if (!reachRP1()) return 0;
    for (uint32_t index = 0; index < OWN_LIMIT; index++) {
        int status = startController(&controllers[count], addresses[index]);
        if (status == 0) { tellUsb("USB: controller %u runs, %u ports\n", (unsigned)index + 1, (unsigned)controllers[count].portCount); count++; }
        else kernelPrint("USB: controller %u does not start: error %d\n", (unsigned)index + 1, -status);
    }
    return count != 0;
}
#endif
