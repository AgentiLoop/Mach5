// The USB controller QEMU's Pi 4 has, a DWC2. A real Pi 4 has it too, but at its USB-C socket: the
// other sockets are another chip's, for which there is no driver. This one is only for QEMU.
//
// It has eight channels, each busy with one transfer at a time. The first is for requests; every
// endpoint that reports something has one of the others.
#include "UsbController.h"

#ifdef USB_DWC2_ADDRESS

#define REGISTER(offset)        (USB_DWC2_ADDRESS + (offset))
#define MEMORY_ACCESS           REGISTER(0x008)
#define MEMORY_ACCESS_BY_ITSELF 0x20u
#define IDENTIFIER              REGISTER(0x040)
#define IDENTIFIER_DWC2         0x4F54u     // the upper half
#define FRAME_NUMBER            REGISTER(0x408)
#define PORT                    REGISTER(0x440)
#define PORT_CONNECTED          0x1u
#define PORT_CONNECTION_CHANGED 0x2u
#define PORT_ENABLED            0x4u        // writing it turns the port off
#define PORT_CHANGES            0x2Au       // written back they are cleared
#define PORT_RESET              0x100u
#define PORT_POWER              0x1000u

#define CHANNEL(number, offset) REGISTER(0x500 + (number) * 0x20 + (offset))
#define CHANNEL_CONTROL         0x00u
#define CHANNEL_RESULT          0x08u
#define CHANNEL_SIZE            0x10u
#define CHANNEL_MEMORY          0x14u
#define CONTROL_READS           (1u << 15)
#define CONTROL_LOW_SPEED       (1u << 17)
#define CONTROL_REPORTS         (3u << 18)  // the endpoint's kind; 0 is for requests
#define CONTROL_ONE_A_FRAME     (1u << 20)
#define CONTROL_ODD_FRAME       (1u << 29)
#define CONTROL_STOP            (1u << 30)
#define CONTROL_START           (1u << 31)
#define RESULT_DONE             0x1u
#define RESULT_HALTED           0x2u
#define RESULT_NOTHING_YET      0x10u
#define SIZE_BYTES              0x7FFFFu
enum { PacketData0 = 0, PacketData1 = 2, PacketSetup = 3 };

#define CHANNEL_COUNT 8u
#define REPORTS_AT_ONCE 8u
#define PORT_EVERY 12u              // looks

struct SharedDevice {
    uint32_t setup[2];
    uint8_t controlData[USB_CONTROL_BYTES];
    uint8_t reports[USB_READER_LIMIT][USB_REPORT_LIMIT];
};
_Static_assert(sizeof(SharedDevice) <= PAGE_SIZE, "one page");

static UsbDevice *devices[USB_SLOT_LIMIT + 1], *rootDevice;
static uint32_t rootFailures;
static UsbDevice *asked;            // whose request the first channel is busy with
static struct { UsbReader *reader; int isBusy; } channels[CHANNEL_COUNT];

// MARK: - Channels

static void startChannel(uint32_t channel, const UsbDevice *device, uint32_t endpoint, uint32_t packetSize, uint32_t packetKind, const void *memory, uint32_t byteCount) {
    uint32_t packetCount = byteCount ? (byteCount + packetSize - 1) / packetSize : 1;
    writeDevice(CHANNEL(channel, CHANNEL_RESULT), ~0u);
    writeDevice(CHANNEL(channel, CHANNEL_SIZE), byteCount | packetCount << 19 | packetKind << 29);
    writeDevice(CHANNEL(channel, CHANNEL_MEMORY), (uint32_t)controllerAddress(memory));
    writeDevice(CHANNEL(channel, CHANNEL_CONTROL), packetSize | endpoint | (device->speed == SpeedLow ? CONTROL_LOW_SPEED : 0) | CONTROL_ONE_A_FRAME | device->slot << 22 | CONTROL_START);
}

static void stopChannel(uint32_t channel) {
    uint32_t control = readDevice(CHANNEL(channel, CHANNEL_CONTROL));
    if (!(control & CONTROL_START)) return;
    writeDevice(CHANNEL(channel, CHANNEL_CONTROL), control | CONTROL_STOP);
    for (uint32_t waited = 0; waited < 10 && !(readDevice(CHANNEL(channel, CHANNEL_RESULT)) & RESULT_HALTED); waited++) sleepMilliseconds(1);
}

// What the endpoint has to say. Most often that is nothing, which it says at once.
static void takeReports(uint32_t channel) {
    for (uint32_t count = 0; count < REPORTS_AT_ONCE; count++) {
        UsbReader *reader = channels[channel].reader;
        if (!reader) return;
        UsbDevice *device = reader->device;
        uint8_t *memory = device->shared->reports[reader - device->readers];
        if (!channels[channel].isBusy) {
            uint32_t endpoint = (reader->endpoint >> 1) << 11 | CONTROL_READS | CONTROL_REPORTS | (readDevice(FRAME_NUMBER) & 1 ? 0 : CONTROL_ODD_FRAME);
            startChannel(channel, device, endpoint, reader->packetSize, reader->nextTransfer ? PacketData1 : PacketData0, memory, reader->packetSize);
            channels[channel].isBusy = 1;
        }
        uint32_t result = readDevice(CHANNEL(channel, CHANNEL_RESULT));
        if (!(result & RESULT_HALTED)) return;
        channels[channel].isBusy = 0;
        if (!(result & RESULT_DONE)) {
            if (!(result & RESULT_NOTHING_YET)) { reader->endpoint = 0; channels[channel].reader = NULL; }     // most often it has been pulled out
            return;
        }
        uint8_t report[USB_REPORT_LIMIT];
        uint32_t missing = readDevice(CHANNEL(channel, CHANNEL_SIZE)) & SIZE_BYTES;
        memcpy(report, memory, sizeof report);
        reader->nextTransfer ^= 1;
        takeUsbReport(reader, report, missing < reader->packetSize ? reader->packetSize - missing : 0);
    }
}

void takeUsbEvents(void) {
    if (asked) {
        uint32_t result = readDevice(CHANNEL(0, CHANNEL_RESULT));
        if (result & RESULT_HALTED) { asked->controlResult = result; asked = NULL; }
    }
    for (uint32_t channel = 1; channel < CHANNEL_COUNT; channel++) takeReports(channel);
}

// MARK: - Requests

static int runStage(UsbDevice *device, int reads, uint32_t packetKind, const void *memory, uint32_t byteCount) {
    device->controlResult = 0;
    startChannel(0, device, reads ? CONTROL_READS : 0, device->controlPacketSize, packetKind, memory, byteCount);
    asked = device;
    uint32_t result = waitForUsbResult(&device->controlResult);
    asked = NULL;
    if (!result) stopChannel(0);
    return result & RESULT_DONE ? 0 : -X51ErrorDevice;
}

int askUsbDevice(UsbDevice *device, uint32_t kindAndRequest, uint32_t value, uint32_t index, void *data, uint32_t byteCount) {
    int reads = (kindAndRequest & USB_FROM_DEVICE) != 0;
    SharedDevice *shared = device->shared;
    if (device->isGone) return -X51ErrorDevice;
    if (byteCount > USB_CONTROL_BYTES) return -X51ErrorInvalid;
    memset(shared->controlData, 0, byteCount);
    if (!reads && byteCount) memcpy(shared->controlData, data, byteCount);
    shared->setup[0] = kindAndRequest | value << 16;
    shared->setup[1] = index | byteCount << 16;
    int status = runStage(device, 0, PacketSetup, shared->setup, sizeof shared->setup);
    if (status == 0 && byteCount) status = runStage(device, reads, PacketData1, shared->controlData, byteCount);
    if (status == 0) status = runStage(device, !(byteCount && reads), PacketData1, shared->setup, 0);
    if (status == 0 && reads && byteCount) memcpy(data, shared->controlData, byteCount);
    return status;
}

// MARK: - Devices

int openUsbDevice(UsbDevice *device) {
    static SharedDevice *shared[USB_SLOT_LIMIT + 1];    // made when first needed, and kept
    // A fast hub would have to speak for a slow device; QEMU's hub is not fast.
    if (device->hub && device->hub->speed == SpeedHigh && device->speed != SpeedHigh) return -X51ErrorNotSupported;
    uint32_t slot = 1;
    while (slot <= USB_SLOT_LIMIT && devices[slot]) slot++;
    if (slot > USB_SLOT_LIMIT) return -X51ErrorDevice;
    if (!shared[slot]) shared[slot] = takeUsbMemory(1);
    if (!shared[slot]) return -X51ErrorOutOfMemory;
    device->slot = slot;
    device->shared = shared[slot];
    devices[slot] = device;
    return 0;
}

// The slot is the address too. Until it has one a device listens to 0.
int addressUsbDevice(UsbDevice *device) {
    uint32_t address = device->slot;
    device->slot = 0;
    int status = askUsbDevice(device, USB_REQUEST(0x00, 5), address, 0, NULL, 0);
    device->slot = address;
    return status;
}

int changeUsbPacketSize(UsbDevice *device) { (void)device; return 0; }     // every transfer says it

int startUsbReaders(UsbDevice *device, uint32_t count) {
    for (uint32_t number = 0; number < count; number++) {
        uint32_t channel = 1;
        while (channel < CHANNEL_COUNT && channels[channel].reader) channel++;
        if (channel == CHANNEL_COUNT) return -X51ErrorDevice;
        channels[channel].reader = &device->readers[number];
        channels[channel].isBusy = 0;
    }
    return 0;
}

int tellUsbDevice(UsbDevice *device, const void *data, uint32_t byteCount) { (void)device; (void)data; (void)byteCount; return -X51ErrorNotSupported; }    // it is only QEMU's

void closeUsbDevice(UsbDevice *device) {
    for (uint32_t channel = 1; channel < CHANNEL_COUNT; channel++) {
        if (!channels[channel].reader || channels[channel].reader->device != device) continue;
        channels[channel].reader = NULL;
        stopChannel(channel);
    }
    devices[device->slot] = NULL;
}

// MARK: - The controller

static void changePort(uint32_t cleared, uint32_t set) { writeDevice(PORT, (readDevice(PORT) & ~(PORT_ENABLED | PORT_CHANGES | cleared)) | set); }

static void lookAtPort(void) {
    static const uint8_t speeds[4] = { SpeedHigh, SpeedFull, SpeedLow, SpeedFull };
    uint32_t state = readDevice(PORT);
    if (state & PORT_CHANGES) changePort(0, state & PORT_CHANGES);
    if (rootDevice && (state & PORT_CONNECTION_CHANGED || !(state & PORT_CONNECTED))) { removeUsbDevice(rootDevice); rootDevice = NULL; }
    if (!(state & PORT_CONNECTED)) { rootFailures = 0; return; }
    if (rootDevice || rootFailures >= USB_ATTEMPTS) return;

    sleepMilliseconds(100);         // until the plug sits still
    changePort(0, PORT_RESET);
    sleepMilliseconds(60);
    changePort(PORT_RESET, 0);
    sleepMilliseconds(20);
    state = readDevice(PORT);
    if (state & PORT_ENABLED) rootDevice = addUsbDevice(NULL, NULL, 1, speeds[state >> 17 & 3]);
    if (!rootDevice && ++rootFailures == USB_ATTEMPTS) kernelPrint("USB: what is in the socket does not answer\n");
}

void lookAtUsbControllers(uint32_t look) {
    if (look % PORT_EVERY == 0) lookAtPort();
    lookAtUsbDevices(devices);
}

int startUsbControllers(void) {
    uint32_t identifier;
    if (!readDeviceSafely(IDENTIFIER, &identifier) || identifier >> 16 != IDENTIFIER_DWC2) { kernelPrint("USB: there is no controller\n"); return 0; }
    writeDevice(MEMORY_ACCESS, MEMORY_ACCESS_BY_ITSELF);
    changePort(0, PORT_POWER);
    return 1;
}
#endif
