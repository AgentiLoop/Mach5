// The USB controllers of the xHCI standard: on the Pi 5 the two in RP1, the chip with the sockets.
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
enum {
    ItemNormal = 1, ItemSetup = 2, ItemData = 3, ItemStatus = 4, ItemLink = 6, ItemEnableSlot = 9, ItemDisableSlot = 10, ItemAddressDevice = 11,
    ItemConfigureEndpoints = 12, ItemEvaluateContext = 13, ItemResetEndpoint = 14, ItemStopEndpoint = 15, ItemSetPosition = 16,
    EventTransfer = 32, EventCommandDone = 33
};
enum { ResultSuccess = 1, ResultShort = 13 };

#define CONTROLLER_LIMIT 2u
#define PORT_LIMIT 16u
#define RING_LENGTH 64u
#define EVENT_COUNT 256u
#define QUEUED_REPORTS 8u
#define READER_RING_LENGTH 16u
#define LARGEST_CONTEXT 64u
#define CONTROL_ENDPOINT 1u
#define PORTS_EVERY 12u             // looks

// What a device has in the memory the controller sees: two pages.
struct SharedDevice {
    uint8_t contexts[32 * LARGEST_CONTEXT];
    Item controlItems[RING_LENGTH];
    uint8_t controlData[USB_CONTROL_BYTES];
    struct { Item items[READER_RING_LENGTH]; uint8_t reports[QUEUED_REPORTS][USB_REPORT_LIMIT]; } readers[USB_READER_LIMIT];
};
_Static_assert(sizeof(SharedDevice) <= 2 * PAGE_SIZE, "two pages");

struct UsbController {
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
static uint32_t controllerCount;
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
    writeDevice(controller->doorbells + slot * 4, endpoint);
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
    for (uint32_t index = 0; index < controllerCount; index++) takeEvents(&controllers[index]);
}

static int runCommand(Controller *controller, uint64_t parameter, uint32_t control) {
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

enum { EndpointControl = 4, EndpointReports = 7 };

static void describeEndpoint(Controller *controller, uint32_t endpoint, uint32_t kind, uint32_t packetSize, uint32_t interval, const Ring *ring) {
    uint32_t *context = inputContext(controller, endpoint);
    uint64_t start = controllerAddress(ring->items) | ITEM_CYCLE;
    context[0] = interval << 16;
    context[1] = 3u << 1 | kind << 3 | packetSize << 16;        // three attempts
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
    describeDevice(device, last);
    ((uint32_t *)controller->input)[1] = added;
    int status = runCommand(controller, controllerAddress(controller->input), ITEM_KIND(ItemConfigureEndpoints) | device->slot << 24);
    for (uint32_t number = 0; number < count && status == 0; number++) {
        for (uint32_t buffer = 0; buffer < QUEUED_REPORTS; buffer++) queueReport(device, number, buffer);
        ringDoorbell(controller, device->slot, device->readers[number].endpoint);
    }
    return status;
}

void closeUsbDevice(UsbDevice *device) {
    Controller *controller = device->controller;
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

void lookAtUsbControllers(uint32_t look) {
    for (uint32_t index = 0; index < controllerCount; index++) {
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
    uint32_t identifier;
    if (!readDeviceSafely(base + DWC3_IDENTIFIER, &identifier) || (identifier >> 16 != DWC3_IDENTIFIER_OLD && identifier >> 16 != DWC3_IDENTIFIER_31)) return -X51ErrorNotFound;
    uint32_t role = readDevice(base + DWC3_CONTROL);
    if ((role & DWC3_ROLE_MASK) != DWC3_ROLE_HOST) writeDevice(base + DWC3_CONTROL, (role & ~DWC3_ROLE_MASK) | DWC3_ROLE_HOST);
    writeDevice(base + DWC3_USER_CONTROL_1, readDevice(base + DWC3_USER_CONTROL_1) | DWC3_NO_PARKING);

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
    uint8_t *tables = takeUsbMemory(2);
    Item *commands = takeUsbMemory(1);
    controller->events = takeUsbMemory(1);
    controller->input = takeUsbMemory(1);
    if (!tables || !commands || !controller->events || !controller->input || scratchCount > PAGE_SIZE / 8) return -X51ErrorOutOfMemory;
    controller->deviceTable = (uint64_t *)tables;
    uint64_t *scratchList = (uint64_t *)(tables + PAGE_SIZE), *segment = (uint64_t *)(tables + PAGE_SIZE / 2);
    for (uint32_t index = 0; index < scratchCount; index++) {
        void *page = takeUsbMemory(1);
        if (!page) return -X51ErrorOutOfMemory;
        scratchList[index] = controllerAddress(page);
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
    return status;
}

#ifdef PCI_EXPRESS_ADDRESS
// RP1 is a device on PCI Express, which the firmware has set up and left as it is (config.txt).
#define LINK_STATUS             (PCI_EXPRESS_ADDRESS + 0x4068)
#define LINK_IS_UP              0x30u
#define CONFIGURATION_INDEX     (PCI_EXPRESS_ADDRESS + 0x9000)
#define CONFIGURATION_DATA      (PCI_EXPRESS_ADDRESS + 0x8000)
#define FIRST_BUS               (1u << 20)
#define RP1_IDENTIFIER          0x00011DE4u
#define MAY_ANSWER_AND_ASK      6u          // for memory

#define RP1_PIN_CONTROL(pin)    (RP1_ADDRESS + 0xD8000 + ((pin) - 34) * 8 + 4)      // the third bank, from pin 34
#define RP1_PIN_PAD(pin)        (RP1_ADDRESS + 0xF8000 + ((pin) - 34) * 4 + 4)
#define PIN_USB_POWER           2u          // what pins 42 and 43 are for
#define PAD_IS_INPUT            0x40u
#define PAD_NO_OUTPUT           0x80u

static int reachRP1(void) {
    uint32_t value;
    if (!readDeviceSafely(LINK_STATUS, &value) || (value & LINK_IS_UP) != LINK_IS_UP) { kernelPrint("USB: RP1 cannot be reached\n"); return 0; }
    writeDevice(CONFIGURATION_INDEX, FIRST_BUS);
    if (readDevice(CONFIGURATION_DATA) == RP1_IDENTIFIER) writeDevice(CONFIGURATION_DATA + 4, (readDevice(CONFIGURATION_DATA + 4) & 0xFFFF) | MAY_ANSWER_AND_ASK);
    for (uint32_t pin = 42; pin <= 43; pin++) {
        if (!readDeviceSafely(RP1_PIN_CONTROL(pin), &value)) { kernelPrint("USB: RP1 does not answer\n"); return 0; }
        writeDevice(RP1_PIN_PAD(pin), (readDevice(RP1_PIN_PAD(pin)) & ~PAD_NO_OUTPUT) | PAD_IS_INPUT);
        writeDevice(RP1_PIN_CONTROL(pin), (value & ~0xF01Fu) | PIN_USB_POWER);
    }
    return 1;
}
#else
static int reachRP1(void) { return 1; }
#endif

int startUsbControllers(void) {
    static const PhysicalAddress addresses[CONTROLLER_LIMIT] = USB_ADDRESSES;
    if (!reachRP1()) return 0;
    for (uint32_t index = 0; index < CONTROLLER_LIMIT; index++) {
        int status = startController(&controllers[controllerCount], addresses[index]);
        if (status == 0) controllerCount++;
        else { kernelPrint("USB: controller %u does not start: error %d\n", (unsigned)index + 1, -status); memset(&controllers[controllerCount], 0, sizeof controllers[0]); }
    }
    return controllerCount != 0;
}
#endif
