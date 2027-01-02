// Bluetooth for Apple's keyboards and mice: finds them, pairs with them, and takes what they report. A kernel process looks
// after the chip and all of them. What they report goes the way of USB's (RaspberryPi/Keyboard.c, Mouse.c).
//
// From the Bluetooth Core Specification (commands and events of the controller; L2CAP, the channels over a link) and the
// Human Interface Device Profile (what goes over those). Nothing a device sends counts before its link is encrypted, and only
// one that somebody asked to pair with, or whose key is known, gets a link at all.
#include "Bluetooth.h"
#include "Usb.h"

// What the chip is told.
enum {
    CommandInquire = 0x0401, CommandCall = 0x0405, CommandHangUp = 0x0406, CommandAccept = 0x0409, CommandReject = 0x040A, CommandKeyIs = 0x040B, CommandNoKey = 0x040C,
    CommandDigitsAre = 0x040D, CommandNoDigits = 0x040E, CommandAuthenticate = 0x0411, CommandEncrypt = 0x0413, CommandAskName = 0x0419, CommandAbilitiesAre = 0x042B,
    CommandConfirm = 0x042C, CommandNoCode = 0x042F, CommandNoAbilities = 0x0434, CommandUsualPolicy = 0x080F, CommandEvents = 0x0C01, CommandReset = 0x0C03,
    CommandOwnName = 0x0C13, CommandListen = 0x0C1A, CommandOwnClass = 0x0C24, CommandSimplePairing = 0x0C56, CommandSizes = 0x1005, CommandOwnAddress = 0x1009,
    CommandSetAddress = 0xFC01, CommandCalibrate = 0xFD97, CommandRegion = 0xFE0D
};
enum {
    EventInquiryIsOver = 0x01, EventFound = 0x02, EventConnected = 0x03, EventCalled = 0x04, EventHungUp = 0x05, EventAuthenticated = 0x06, EventName = 0x07, EventEncrypted = 0x08,
    EventDone = 0x0E, EventBegun = 0x0F, EventSent = 0x13, EventWantsDigits = 0x16, EventWantsKey = 0x17, EventNewKey = 0x18, EventWantsAbilities = 0x31,
    EventWantsConfirmation = 0x33, EventWantsCode = 0x34, EventPaired = 0x36, EventShowCode = 0x3B, EventEncryptedToo = 0x59
};
#define REASON_KEY_IS_WRONG     0x05u
#define REASON_KEY_IS_MISSING   0x06u
#define REASON_NO_ANSWER        0x04u
#define REASON_NOT_KNOWN        0x0Fu
#define REASON_USER             0x13u
#define REASON_NO_PAIRING       0x18u
#define CLASS_OF_COMPUTER       0x000104u
#define CLASS_KINDS             0x1F00u
#define CLASS_PERIPHERAL        0x0500u
#define CLASS_KEYBOARD          0x40u
#define CLASS_POINTER           0x80u
#define CLASS_POINTER_KINDS     0x3Cu           // 0: a mouse, or nothing said; others are trackpads and the like

// Channels.
enum { SignalRefused = 1, SignalOpen = 2, SignalOpened = 3, SignalSettings = 4, SignalSettled = 5, SignalClose = 6, SignalClosed = 7, SignalEcho = 8, SignalEchoed = 9, SignalAsk = 10, SignalTold = 11 };
#define CHANNEL_SIGNALS         1u
#define FIRST_CHANNEL           0x40u
#define SERVICE_CONTROL         0x11u
#define SERVICE_REPORTS         0x13u
enum { ChannelControl, ChannelReports, ChannelCount };
#define SETTLED_OURS            1u              // the device has agreed to what we want, which is nothing special
#define SETTLED_THEIRS          2u
#define SETTLED                 3u

// What goes over them: a byte, and then a report.
#define HID_SET_FEATURE         0x53u
#define HID_REPORT_FROM         0xA1u
#define HID_REPORT_TO           0xA2u
#define KEYBOARD_REPORT         1u
#define LIGHT_CAPS_LOCK         2u

#define DEVICE_LIMIT            X51_BLUETOOTH_LIMIT
#define COMMAND_LIMIT           32u
#define OUTGOING_LIMIT          32u
#define OUTGOING_BYTES          64u
#define INQUIRY_LENGTH          8u              // times 1.28 seconds
#define PAIRING_MILLISECONDS    60000u          // somebody has to type a code
#define ATTEMPTS                5u
#define MOUSE_ATTEMPTS          8u

typedef struct { uint16_t remote; uint8_t isAsked, isOpen, settled; } DeviceChannel;
typedef struct {
    int isThere;                        // this place is used
    uint8_t address[6], key[16];        // the address as the chip has it: the last byte first
    uint8_t kind, hasKey, isNew;        // isNew: of the last look around, and not paired
    uint8_t scanRepetition, needsName, wantsCall;
    uint16_t clockOffset, handle;
    char name[40];
    int isConnected, isOurCall, isAuthenticated, isEncrypted, isReady;
    DeviceChannel channels[ChannelCount];
    uint8_t data[BLUETOOTH_DATA_BYTES];     // of a packet that comes in parts
    uint32_t dataLength, dataWanted, unacknowledged;
    UsbReader reader;
    UsbDevice *cable;
    uint8_t cableReady, cablePending, cableKey, cablePairing;
    uint8_t light, mouseTellsFingers;
    uint32_t attempts, mouseAttempts, nextStep;     // milliseconds
} Device;

static Device *devices;
static Device *calling;                 // whom the chip calls or asks for its name now: one at a time
static Device *pairing;
static struct X51Bluetooth bluetooth;   // for programs; the devices are filled in when it is asked for
static const char bluetoothChannel;
static int isStarted, wantsScan, isScanning, isCallingName, listens, hasInput;
static uint32_t pairingEnd, dataCredits, commandCredits, signalNumber;
static uint8_t wantedAddress[6];
static int wantsPairing, wantsForgetting;
static int allowsCablePairing;
static uint8_t ownAddress[6];

static struct { uint32_t length; uint8_t bytes[BLUETOOTH_COMMAND_BYTES]; } *commands;
static uint32_t firstCommand, commandCount;
static struct { Device *device; uint32_t length; uint8_t bytes[OUTGOING_BYTES]; } *outgoing;
static uint32_t firstOutgoing, outgoingCount;
static uint32_t awaited;                // the command somebody waits for; 0: none
static int awaitedStatus;               // 1: not yet; else 0, or one more than the chip's own error
static uint8_t awaitedAnswer[16];

static int isDue(uint32_t time) { return (int32_t)(uptimeMilliseconds() - time) >= 0; }
static void after(Device *device, uint32_t milliseconds) { device->nextStep = uptimeMilliseconds() + milliseconds; }

// MARK: - Commands

static void command(uint32_t which, const void *bytes, uint32_t length) {
    if (commandCount == COMMAND_LIMIT || length > BLUETOOTH_COMMAND_BYTES - 3) { kernelPrint("Bluetooth: too many commands\n"); return; }
    uint32_t place = (firstCommand + commandCount++) % COMMAND_LIMIT;
    writeNumber(commands[place].bytes, 2, which);
    commands[place].bytes[2] = (uint8_t)length;
    memcpy(commands[place].bytes + 3, bytes, length);
    commands[place].length = length + 3;
}
static void commandFor(uint32_t which, const uint8_t address[6], const void *more, uint32_t length) {
    uint8_t bytes[6 + 24];
    memcpy(bytes, address, 6);
    memcpy(bytes + 6, more, length);
    command(which, bytes, 6 + length);
}
static void commandOn(uint32_t which, const Device *device, uint32_t value) {     // a handle and a byte
    uint8_t bytes[3];
    writeNumber(bytes, 2, device->handle);
    bytes[2] = (uint8_t)value;
    command(which, bytes, which == CommandAuthenticate ? 2 : 3);
}
static void hangUp(Device *device) { if (device->isConnected) commandOn(CommandHangUp, device, REASON_USER); after(device, 5000); }

static void sendAll(void) {
    while (commandCount && commandCredits && sendToBluetooth(0, commands[firstCommand].bytes, commands[firstCommand].length) == 0) {
        commandCredits--;
        commandCount--;
        firstCommand = (firstCommand + 1) % COMMAND_LIMIT;
    }
    while (outgoingCount) {
        Device *device = outgoing[firstOutgoing].device;
        if (device) {
            if (!dataCredits || sendToBluetooth(1, outgoing[firstOutgoing].bytes, outgoing[firstOutgoing].length) < 0) break;
            dataCredits--;
            device->unacknowledged++;
        }
        outgoingCount--;
        firstOutgoing = (firstOutgoing + 1) % OUTGOING_LIMIT;
    }
}

// Until the chip has done it, at the start only. 0 or an error; what the chip answers is in awaitedAnswer.
static int commandAndWait(uint32_t which, const void *bytes, uint32_t length) {
    awaited = which;
    awaitedStatus = 1;
    command(which, bytes, length);
    for (uint32_t waited = 0; waited < 2000 && awaitedStatus == 1; waited += 2) {
        sendAll();
        takeFromBluetooth();
        if (awaitedStatus == 1) sleepMilliseconds(2);
    }
    awaited = 0;
    if (awaitedStatus == 0) return 0;
    kernelPrint("Bluetooth: command %x: %d\n", which, awaitedStatus);
    return awaitedStatus == 1 ? -X51ErrorTimedOut : -X51ErrorDevice;
}

// MARK: - Devices

static Device *findAddress(const uint8_t address[6]) {
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere && memcmp(devices[index].address, address, 6) == 0) return &devices[index];
    return NULL;
}
static Device *findHandle(uint32_t handle) {
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere && devices[index].isConnected && devices[index].handle == handle) return &devices[index];
    return NULL;
}
static Device *addDevice(const uint8_t address[6]) {
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
        Device *device = &devices[index];
        if (device->isThere) continue;
        memset(device, 0, sizeof *device);
        device->isThere = 1;
        memcpy(device->address, address, 6);
        return device;
    }
    return NULL;
}
static void forgetNewDevices(void) {
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isNew && !devices[index].cable && !devices[index].cablePending && !devices[index].isConnected && &devices[index] != calling && &devices[index] != pairing) devices[index].isThere = devices[index].isNew = 0;
}

static void tellAll(void) { notifyStream(&bluetooth); wakeSleepers(&bluetooth); }

static void endPairing(int error) {
    Device *device = pairing;
    if (!device) return;
    pairing = NULL;
    device->cableKey = device->cablePairing = 0;
    bluetooth.isPairing = bluetooth.codeDigits = 0;
    bluetooth.error = (uint32_t)-error;
    if (error) {
        kernelPrint("Bluetooth: %s is not paired: %d\n", device->name, -error);
        device->hasKey = 0;
        device->isNew = 1;
        memset(device->key, 0, sizeof device->key);
        hangUp(device);
    }
    tellAll();
}

static void closeReader(Device *device) {
    device->isReady = 0;
    if (!device->reader.state) return;
    device->reader.leave(&device->reader);      // its keys and buttons are not down any longer
    kernelRelease(device->reader.state, device->reader.stateSize);
    memset(&device->reader, 0, sizeof device->reader);
    hasInput = 1;
    tellAll();
}

static void loseLink(Device *device) {
    closeReader(device);
    dataCredits += device->unacknowledged;      // the chip says nothing more of those
    for (uint32_t index = 0; index < outgoingCount; index++) if (outgoing[(firstOutgoing + index) % OUTGOING_LIMIT].device == device) outgoing[(firstOutgoing + index) % OUTGOING_LIMIT].device = NULL;
    memset(device->channels, 0, sizeof device->channels);
    device->isConnected = device->isAuthenticated = device->isEncrypted = 0;
    device->dataLength = device->dataWanted = device->unacknowledged = device->attempts = 0;
    if (device == pairing && device->cablePairing && !isDue(pairingEnd)) {
        device->wantsCall = 1;
        after(device, 1500);
    } else if (device == pairing) endPairing(-X51ErrorConnectionLost);
}

static void openReader(Device *device) {
    if (device->reader.state) return;
    int status = device->kind == X51BluetoothKeyboard ? openWirelessKeyboard(&device->reader) : openWirelessMouse(&device->reader);
    if (status < 0) { hangUp(device); return; }
    device->isReady = 1;
    device->light = 0;
    device->mouseTellsFingers = 0;
    device->mouseAttempts = 0;
    after(device, 0);
    kernelPrint("Bluetooth: %s is connected\n", device->name);
    if (device == pairing) { device->isNew = 0; endPairing(0); }
    tellAll();
}

// MARK: - Channels

static void sendData(Device *device, uint32_t channel, const uint8_t *bytes, uint32_t length) {
    if (outgoingCount == OUTGOING_LIMIT || length > OUTGOING_BYTES - 8) { kernelPrint("Bluetooth: too much to send\n"); return; }
    uint32_t place = (firstOutgoing + outgoingCount++) % OUTGOING_LIMIT;
    uint8_t *to = outgoing[place].bytes;
    writeNumber(to, 2, device->handle | 0x2000);        // the start of a packet, and all of it
    writeNumber(to + 2, 2, length + 4);
    writeNumber(to + 4, 2, length);
    writeNumber(to + 6, 2, channel);
    memcpy(to + 8, bytes, length);
    outgoing[place].length = length + 8;
    outgoing[place].device = device;
}
static void signal(Device *device, uint32_t kind, uint32_t number, const void *bytes, uint32_t length) {
    uint8_t message[OUTGOING_BYTES - 8];
    if (length > sizeof message - 4) length = sizeof message - 4;
    message[0] = (uint8_t)kind;
    message[1] = (uint8_t)number;
    writeNumber(message + 2, 2, length);
    memcpy(message + 4, bytes, length);
    sendData(device, CHANNEL_SIGNALS, message, length + 4);
}
static uint32_t nextSignal(void) { return signalNumber = signalNumber % 255 + 1; }
static uint32_t ownChannel(const Device *device, uint32_t which) { return FIRST_CHANNEL + (uint32_t)(device - devices) * ChannelCount + which; }
static DeviceChannel *findChannel(Device *device, uint32_t own) {
    uint32_t which = own - ownChannel(device, 0);
    return which < ChannelCount ? &device->channels[which] : NULL;
}
static int isUsable(const DeviceChannel *channel) { return channel->isOpen && channel->settled == SETTLED; }

static void openChannel(Device *device, uint32_t which) {
    uint8_t bytes[4];
    writeNumber(bytes, 2, which == ChannelControl ? SERVICE_CONTROL : SERVICE_REPORTS);
    writeNumber(bytes + 2, 2, ownChannel(device, which));
    device->channels[which] = (DeviceChannel){ .isAsked = 1 };
    signal(device, SignalOpen, nextSignal(), bytes, 4);
}
static void beginSettings(Device *device, const DeviceChannel *channel) {     // nothing but the usual
    uint8_t bytes[4] = { 0 };
    writeNumber(bytes, 2, channel->remote);
    signal(device, SignalSettings, nextSignal(), bytes, 4);
}
static void lookAtChannels(Device *device) {
    if (isUsable(&device->channels[ChannelControl]) && isUsable(&device->channels[ChannelReports]) && device->isEncrypted) openReader(device);
    else if (device->isOurCall && isUsable(&device->channels[ChannelControl]) && !device->channels[ChannelReports].isAsked) after(device, 0);
}

static void takeSignal(Device *device, uint32_t kind, uint32_t number, const uint8_t *bytes, uint32_t length) {
    uint8_t answer[16] = { 0 };
    DeviceChannel *channel;
    switch (kind) {
    case SignalOpen: {
        if (length < 4) break;
        uint32_t service = readNumber(bytes, 2), which = service == SERVICE_REPORTS ? ChannelReports : ChannelControl;
        channel = &device->channels[which];
        uint32_t result = service != SERVICE_CONTROL && service != SERVICE_REPORTS ? 2 : channel->isAsked || channel->isOpen ? 4 : 0;
        if (!result) *channel = (DeviceChannel){ .remote = (uint16_t)readNumber(bytes + 2, 2), .isOpen = 1 };
        writeNumber(answer, 2, result ? 0 : ownChannel(device, which));
        memcpy(answer + 2, bytes + 2, 2);
        writeNumber(answer + 4, 2, result);
        signal(device, SignalOpened, number, answer, 8);
        if (!result) { beginSettings(device, channel); if (device->isEncrypted) after(device, 2000); }
        break;
    }
    case SignalOpened: {
        if (length < 8 || !(channel = findChannel(device, readNumber(bytes + 2, 2))) || !channel->isAsked || channel->isOpen) break;
        uint32_t result = readNumber(bytes + 4, 2);
        if (result == 1) { after(device, 3000); break; }        // it thinks about it
        if (result) { kernelPrint("Bluetooth: %s opens no channel: %u\n", device->name, (unsigned)result); *channel = (DeviceChannel){ 0 }; after(device, 1000); break; }
        channel->remote = (uint16_t)readNumber(bytes, 2);
        channel->isOpen = 1;
        beginSettings(device, channel);
        break;
    }
    case SignalSettings:
        if (length < 4 || !(channel = findChannel(device, readNumber(bytes, 2))) || !channel->isOpen) break;
        writeNumber(answer, 2, channel->remote);
        answer[2] = bytes[2] & 1;                               // more of them come
        signal(device, SignalSettled, number, answer, 6);
        if (!(bytes[2] & 1)) channel->settled |= SETTLED_THEIRS;
        lookAtChannels(device);
        break;
    case SignalSettled:
        if (length < 6 || !(channel = findChannel(device, readNumber(bytes, 2))) || !channel->isOpen) break;
        if (readNumber(bytes + 4, 2) == 0) channel->settled |= SETTLED_OURS;
        lookAtChannels(device);
        break;
    case SignalClose:
        if (length < 4 || !(channel = findChannel(device, readNumber(bytes, 2)))) break;
        signal(device, SignalClosed, number, bytes, 4);
        *channel = (DeviceChannel){ 0 };
        closeReader(device);
        after(device, 2000);
        break;
    case SignalEcho: signal(device, SignalEchoed, number, bytes, length); break;
    case SignalAsk: {
        if (length < 2) break;
        uint32_t what = readNumber(bytes, 2);
        memcpy(answer, bytes, 2);
        if (what == 3) answer[4] = 1u << CHANNEL_SIGNALS;       // the channels that are always there
        else if (what != 2) answer[2] = 1;                      // 2: what more we can do, which is nothing
        signal(device, SignalTold, number, answer, what == 2 ? 8 : what == 3 ? 12 : 4);
        break;
    }
    case SignalRefused: case SignalClosed: case SignalEchoed: case SignalTold: break;
    default: signal(device, SignalRefused, number, answer, 2); break;
    }
}

static void tellMouse(Device *device) {         // to say where fingers are on it: the newer ones and the first want different words
    static const uint8_t newer[4] = { HID_SET_FEATURE, 0xF1, 2, 1 }, first[3] = { HID_SET_FEATURE, 0xD7, 1 };
    if (device->mouseAttempts++ & 1) sendData(device, device->channels[ChannelControl].remote, first, sizeof first);
    else sendData(device, device->channels[ChannelControl].remote, newer, sizeof newer);
    after(device, 500);
}

static void takePacket(Device *device, uint32_t own, const uint8_t *bytes, uint32_t length) {
    if (own == CHANNEL_SIGNALS) {
        while (length >= 4) {
            uint32_t count = readNumber(bytes + 2, 2);
            if (count > length - 4) return;
            takeSignal(device, bytes[0], bytes[1], bytes + 4, count);
            bytes += 4 + count;
            length -= 4 + count;
        }
        return;
    }
    if (!device->isReady || own != ownChannel(device, ChannelReports) || length < 2 || bytes[0] != HID_REPORT_FROM) return;
    if (device->kind == X51BluetoothKeyboard) {
        if (bytes[1] != KEYBOARD_REPORT) return;
        device->reader.take(&device->reader, bytes + 2, length - 2);
    } else {
        if (bytes[1] == 0x12 || bytes[1] == 0x29 || bytes[1] == 0x31) device->mouseTellsFingers = 1;
        device->reader.take(&device->reader, bytes + 1, length - 1);
    }
    hasInput = 1;
}

void takeBluetoothData(const uint8_t *data, uint32_t length) {
    if (length < 4) return;
    uint32_t head = readNumber(data, 2), count = readNumber(data + 2, 2);
    Device *device = findHandle(head & 0xFFF);
    if (!device || count != length - 4) return;
    data += 4;
    if ((head >> 12 & 3) != 1) {        // not the rest of one
        device->dataLength = device->dataWanted = 0;
        if (count < 4) return;
        device->dataWanted = readNumber(data, 2) + 4;
        if (device->dataWanted > sizeof device->data) { device->dataWanted = 0; return; }
    }
    if (!device->dataWanted || count > device->dataWanted - device->dataLength) { device->dataWanted = 0; return; }
    memcpy(device->data + device->dataLength, data, count);
    device->dataLength += count;
    if (device->dataLength < device->dataWanted) return;
    uint32_t whole = device->dataWanted;
    device->dataWanted = device->dataLength = 0;
    takePacket(device, readNumber(device->data + 2, 2), device->data + 4, whole - 4);
}

// MARK: - Links

static void callDevice(Device *device) {
    uint8_t more[7] = { 0x18, 0xCC, device->scanRepetition, 0, 0, 0, 1 };      // all kinds of packets; it may choose who leads
    if (device->clockOffset) writeNumber(more + 4, 2, device->clockOffset | 0x8000);
    calling = device;
    isCallingName = 0;
    device->wantsCall = 0;
    device->isOurCall = 1;
    commandFor(CommandCall, device->address, more, sizeof more);
}

static void endCall(Device *device, uint32_t reason) {        // it did not become a link
    if (calling == device) calling = NULL;
    if (device == pairing && device->cablePairing && !isDue(pairingEnd)) {
        device->wantsCall = 1;
        after(device, 1500);
    } else if (device == pairing) endPairing(reason == REASON_NO_ANSWER ? -X51ErrorTimedOut : -X51ErrorRefused);
}

static void showCode(uint32_t code, uint32_t digits) {
    bluetooth.code = code;
    bluetooth.codeDigits = digits;
    tellAll();
}

static void answerCall(const uint8_t *event) {          // an address, a class, and what kind of link
    Device *device = findAddress(event);
    if (device && !device->cable && event[9] == 1 && (device->hasKey || device == pairing)) {
        device->isOurCall = 0;
        commandFor(CommandAccept, event, &(uint8_t){ 0 }, 1);       // and X51 leads
    } else commandFor(CommandReject, event, &(uint8_t){ REASON_NOT_KNOWN }, 1);
}

static void addFound(const uint8_t *found) {            // an address, how it listens, two unused, a class, a clock
    uint32_t class = readNumber(found + 9, 3);
    if ((class & CLASS_KINDS) != CLASS_PERIPHERAL || !(class & (CLASS_KEYBOARD | CLASS_POINTER))) return;
    if (!(class & CLASS_KEYBOARD) && (class & CLASS_POINTER_KINDS) && (class & CLASS_POINTER_KINDS) != 0x14) return;
    Device *device = findAddress(found);
    if (!device) {
        if (!(device = addDevice(found))) return;
        device->isNew = device->needsName = 1;
        formatText(device->name, sizeof device->name, "%s", class & CLASS_KEYBOARD ? "Keyboard" : (class & CLASS_POINTER_KINDS) == 0x14 ? "Trackpad" : "Mouse");
    }
    device->kind = class & CLASS_KEYBOARD ? X51BluetoothKeyboard : X51BluetoothMouse;
    device->scanRepetition = found[6];
    device->clockOffset = (uint16_t)(readNumber(found + 12, 2) & 0x7FFF);
}

static void sendDigits(Device *device) {                // how devices without simple pairing are paired
    uint8_t more[17] = { 4, '0', '0', '0', '0' };
    uint32_t word = 0;
    if (device->kind == X51BluetoothKeyboard) {
        if (!readRandomWord(&word)) { commandFor(CommandNoDigits, device->address, NULL, 0); return; }
        uint32_t code = word % 10000;
        showCode(code, 4);
        for (uint32_t index = 4; index; index--, code /= 10) more[index] = (uint8_t)('0' + code % 10);
    }
    commandFor(CommandDigitsAre, device->address, more, sizeof more);
}

static void takeLink(const uint8_t *event) {            // how it went, a handle, an address, and what kind
    Device *device = findAddress(event + 3);
    if (!device || event[9] != 1) return;
    if (calling == device) calling = NULL;
    if (event[0]) { if (!device->isConnected) endCall(device, event[0]); return; }
    if (device->isConnected) loseLink(device);
    device->isConnected = 1;
    device->attempts = 0;
    device->handle = (uint16_t)(readNumber(event + 1, 2) & 0xFFF);
    after(device, 0);
}

static void takeEncryption(Device *device, uint32_t reason, uint32_t isOn) {
    if (!device) return;
    if (reason || !isOn) { if (device->isConnected) hangUp(device); return; }
    if (device->isEncrypted) return;
    if (!device->hasKey) { hangUp(device); return; }
    device->isEncrypted = 1;
    device->attempts = 0;
    after(device, device->isOurCall ? 0 : 1000);        // one that calls opens its channels itself
    lookAtChannels(device);
}

static void takeStatus(uint32_t which, uint32_t status) {       // of a command that goes on
    if (which == awaited) awaitedStatus = status ? (int)status + 1 : 0;
    if (!status) return;
    if (which == CommandInquire) { isScanning = 0; tellAll(); }
    if (which == CommandCall && calling && !isCallingName) { if (status == 0x0B) calling = NULL; else endCall(calling, status); }
    if (which == CommandAskName && calling && isCallingName) { calling->needsName = 0; calling = NULL; }
}

void takeBluetoothEvent(const uint8_t *event, uint32_t length) {
    static const uint8_t least[256] = {         // how many bytes each must have
        [EventInquiryIsOver] = 1, [EventFound] = 1, [EventConnected] = 11, [EventCalled] = 10, [EventHungUp] = 4, [EventAuthenticated] = 3, [EventName] = 7, [EventEncrypted] = 4,
        [EventDone] = 3, [EventBegun] = 4, [EventSent] = 1, [EventWantsDigits] = 6, [EventWantsKey] = 6, [EventNewKey] = 23, [EventWantsAbilities] = 6,
        [EventWantsConfirmation] = 10, [EventWantsCode] = 6, [EventPaired] = 7, [EventShowCode] = 10, [EventEncryptedToo] = 5
    };
    if (length < 2 || event[1] != length - 2 || event[1] < least[event[0]]) return;
    uint32_t kind = event[0];
    length -= 2;
    event += 2;
    Device *device;
    switch (kind) {
    case EventInquiryIsOver: isScanning = 0; tellAll(); break;
    case EventFound: for (uint32_t index = 0; index < event[0] && 1 + (index + 1) * 14 <= length; index++) addFound(event + 1 + index * 14); break;
    case EventConnected: takeLink(event); break;
    case EventCalled: answerCall(event); break;
    case EventHungUp:
        if (event[0] || !(device = findHandle(readNumber(event + 1, 2) & 0xFFF))) break;
        kernelPrint("Bluetooth: %s is gone: %x\n", device->name, event[3]);
        loseLink(device);
        break;
    case EventAuthenticated:
        if (!(device = findHandle(readNumber(event + 1, 2) & 0xFFF)) || device->isEncrypted) break;
        if (!event[0]) { device->isAuthenticated = 1; commandOn(CommandEncrypt, device, 1); after(device, 5000); break; }
        if (event[0] == 0x23 || event[0] == 0x2A) { after(device, 1000); break; }       // the device does the same just now
        if (device == pairing && device->cableKey && (event[0] == REASON_KEY_IS_WRONG || event[0] == REASON_KEY_IS_MISSING)) {
            device->cableKey = device->hasKey = 0;    // some firmware takes the host address but makes its key by radio
            memset(device->key, 0, sizeof device->key);
            after(device, 0);
            break;
        }
        kernelPrint("Bluetooth: %s does not prove who it is: %x\n", device->name, event[0]);
        if (device == pairing) endPairing(-X51ErrorAccessDenied); else hangUp(device);
        break;
    case EventName:
        device = findAddress(event + 1);
        if (calling == device) calling = NULL;
        if (!device) break;
        device->needsName = 0;
        if (!event[0] && length > 7 && event[7]) {
            uint32_t count = 0;
            for (; count < sizeof device->name - 1 && 7 + count < length && event[7 + count]; count++) device->name[count] = event[7 + count] < 32 || event[7 + count] == 127 ? '?' : (char)event[7 + count];
            while (count && 7 + count < length && (event[7 + count] & 0xC0) == 0x80) count--;      // not half a letter
            device->name[count] = 0;
        }
        tellAll();
        break;
    case EventEncrypted: case EventEncryptedToo: takeEncryption(findHandle(readNumber(event + 1, 2) & 0xFFF), event[0], event[3]); break;
    case EventDone: {
        uint32_t which = readNumber(event + 1, 2);
        commandCredits = event[0] ? 1 : 0;
        if (which && which == awaited && length >= 4) {
            memset(awaitedAnswer, 0, sizeof awaitedAnswer);
            memcpy(awaitedAnswer, event + 4, length - 4 < sizeof awaitedAnswer ? length - 4 : sizeof awaitedAnswer);
            awaitedStatus = event[3] ? event[3] + 1 : 0;
        }
        break;
    }
    case EventBegun: commandCredits = event[1] ? 1 : 0; takeStatus(readNumber(event + 2, 2), event[0]); break;
    case EventSent:
        for (uint32_t index = 0; index < event[0] && 1 + (index + 1) * 4 <= length; index++) {
            uint32_t count = readNumber(event + 1 + index * 4 + 2, 2);
            if (!(device = findHandle(readNumber(event + 1 + index * 4, 2) & 0xFFF))) continue;
            if (count > device->unacknowledged) count = device->unacknowledged;
            device->unacknowledged -= count;
            dataCredits += count;
        }
        break;
    case EventWantsKey:
        device = findAddress(event);
        if (device && device->hasKey && (device != pairing || device->cableKey)) commandFor(CommandKeyIs, event, device->key, 16);
        else commandFor(CommandNoKey, event, NULL, 0);
        break;
    case EventNewKey:
        device = findAddress(event);
        if (!device || (!device->hasKey && device != pairing)) break;
        memcpy(device->key, event + 6, 16);
        device->hasKey = 1;
        break;
    case EventWantsAbilities:       // a display, somebody who can say yes, and that the key is kept; a keyboard has to prove itself by a code
        device = findAddress(event);
        if (device && device == pairing) commandFor(CommandAbilitiesAre, event, (uint8_t[3]){ 1, 0, device->kind == X51BluetoothKeyboard ? 5 : 4 }, 3);
        else commandFor(CommandNoAbilities, event, &(uint8_t){ REASON_NO_PAIRING }, 1);
        break;
    case EventWantsConfirmation:    // it was asked for: somebody has chosen just this device
        device = findAddress(event);
        commandFor(device && device == pairing ? CommandConfirm : CommandConfirm + 1, event, NULL, 0);
        break;
    case EventWantsCode: commandFor(CommandNoCode, event, NULL, 0); break;
    case EventWantsDigits:
        device = findAddress(event);
        if (device && device == pairing) sendDigits(device); else commandFor(CommandNoDigits, event, NULL, 0);
        break;
    case EventShowCode: if (pairing && findAddress(event) == pairing) showCode(readNumber(event + 6, 4), 6); break;
    case EventPaired:
        if (!pairing || findAddress(event + 1) != pairing) break;
        showCode(0, 0);
        if (event[0]) endPairing(-X51ErrorAccessDenied);
        break;
    default: break;
    }
}

// MARK: - What is to be done

static void tendDevice(Device *device) {
    if (!device->isConnected) return;
    if (device->isReady) {
        uint8_t light = heldModifiers() & X51_MODIFIER_CAPS_LOCK ? LIGHT_CAPS_LOCK : 0;
        if (device->kind == X51BluetoothKeyboard && light != device->light) {
            device->light = light;
            sendData(device, device->channels[ChannelReports].remote, (uint8_t[3]){ HID_REPORT_TO, KEYBOARD_REPORT, light }, 3);
        }
        if (device->kind == X51BluetoothMouse && !device->mouseTellsFingers && device->mouseAttempts < MOUSE_ATTEMPTS && isDue(device->nextStep)) tellMouse(device);
        return;
    }
    if (!isDue(device->nextStep)) return;
    if (device->attempts++ >= ATTEMPTS) {
        kernelPrint("Bluetooth: %s does not go on\n", device->name);
        device->attempts = 0;
        if (device == pairing) endPairing(-X51ErrorTimedOut); else hangUp(device);
        return;
    }
    if (!device->isEncrypted) {
        if (device->isAuthenticated) commandOn(CommandEncrypt, device, 1); else commandOn(CommandAuthenticate, device, 0);
        after(device, device == pairing ? PAIRING_MILLISECONDS : 5000);
        return;
    }
    for (uint32_t which = 0; which < ChannelCount; which++) {
        if (isUsable(&device->channels[which])) continue;
        if (!device->channels[which].isOpen) openChannel(device, which);
        break;
    }
    after(device, 2000);
}

static void tendCalls(void) {
    if (pairing && isDue(pairingEnd)) endPairing(-X51ErrorTimedOut);
    if (calling || isScanning) return;
    if (pairing && !pairing->isConnected && pairing->wantsCall && isDue(pairing->nextStep)) { callDevice(pairing); return; }
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
        Device *device = &devices[index];
        if (!device->isThere || device->cable || device == pairing || device->isConnected) continue;
        if (device->wantsCall && device->hasKey) { callDevice(device); return; }
        if (device->needsName) {
            uint8_t more[4] = { device->scanRepetition, 0, 0, 0 };
            if (device->clockOffset) writeNumber(more + 2, 2, device->clockOffset | 0x8000);
            calling = device;
            isCallingName = 1;
            commandFor(CommandAskName, device->address, more, sizeof more);
            return;
        }
    }
}

static int hasNewName(void) {       // one is still to be asked for
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere && devices[index].needsName) return 1;
    return 0;
}

static void tendWishes(void) {
    if (!pairing && !wantsPairing && !wantsForgetting && !calling && !isScanning) {
        for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
            Device *device = &devices[index];
            if (!device->isThere || !device->cablePending) continue;
            device->cablePending = 0;
            pairing = device;
            bluetooth.isPairing = 1;
            bluetooth.error = 0;
            pairingEnd = uptimeMilliseconds() + PAIRING_MILLISECONDS;
            device->hasKey = device->cableKey = device->cablePairing = device->wantsCall = 1;
            after(device, 500);
            tellAll();
            break;
        }
    }
    if (wantsScan && !isScanning && !calling && !pairing) {
        static const uint8_t everybody[5] = { 0x33, 0x8B, 0x9E, INQUIRY_LENGTH, 0 };
        wantsScan = 0;
        isScanning = 1;
        forgetNewDevices();
        command(CommandInquire, everybody, sizeof everybody);
    }
    if (wantsForgetting) {
        Device *device = findAddress(wantedAddress);
        if (device == pairing) endPairing(-X51ErrorInterrupted);
        if (device) {
            device->cableReady = device->cablePending = device->cableKey = device->cablePairing = 0;
            device->hasKey = device->wantsCall = 0;
            device->isNew = 1;
            memset(device->key, 0, sizeof device->key);
            hangUp(device);
        }
        wantsForgetting = 0;
        tellAll();
    }
    if (wantsPairing && !isScanning && (!calling || calling == findAddress(wantedAddress)) && !pairing) {
        Device *device = findAddress(wantedAddress);
        wantsPairing = 0;
        bluetooth.error = 0;
        if (!device) bluetooth.error = X51ErrorNotFound;
        else if (device->cable) bluetooth.error = X51ErrorBusy;
        else if (device->isReady) {}
        else if (device->isConnected) {     // as what it was; once more without that
            device->hasKey = 0;
            device->isNew = 1;
            if (isDue(device->nextStep)) hangUp(device);
            wantsPairing = 1;
            return;
        } else {
            pairing = device;
            bluetooth.isPairing = 1;
            pairingEnd = uptimeMilliseconds() + PAIRING_MILLISECONDS;
            device->hasKey = device->needsName = 0;
            device->wantsCall = 1;
            after(device, 0);
        }
        tellAll();
    }
    // Those that are paired call when they are used; for nobody else does the chip listen.
    int shouldListen = pairing != NULL;
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere && devices[index].hasKey) shouldListen = 1;
    if (shouldListen != listens) { listens = shouldListen; command(CommandListen, &(uint8_t){ listens ? 2 : 0 }, 1); }
}

// MARK: - The start

// What was measured of this board when it was made, from the device tree, and what its antennas may do, from a file.
static int calibrate(void) {
    uint32_t length = 0;
    uint8_t part[233];
    const uint8_t *measured = readDeviceTree("arm-io/bluetooth", "bluetooth-taurus-calibration-bf", &length);
    int status = 0;
    if (!measured) kernelPrint("Bluetooth: the device tree has not what was measured\n");
    else for (uint32_t offset = 0, left = (length + 229) / 230; left-- && status == 0; offset += 230) {
        memset(part, 0, sizeof part);
        part[0] = 3;
        writeNumber(part + 1, 2, left);
        memcpy(part + 3, measured + offset, length - offset < 230 ? length - offset : 230);
        status = commandAndWait(CommandCalibrate, part, 233);
    }
    if (status == -X51ErrorTimedOut) return status;     // what the chip refuses it can do without
    Location location;
    if ((status = openBluetoothFile("ptb", &location, &length)) < 0) return status;
    for (uint32_t offset = 0, left = (length + 206) / 207; left-- && status == 0; offset += 207) {
        memset(part, 0, sizeof part);
        writeNumber(part, 2, left);
        status = readVolumeNode(location, offset, part + 2, length - offset < 207 ? length - offset : 207);
        if (status >= 0) status = commandAndWait(CommandRegion, part, 209);
    }
    releaseNode(location);
    return status == -X51ErrorTimedOut ? status : 0;
}

static int startChip(void) {
    static const uint8_t events[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xBF, 0x3D }, ownName[248] = "X51";
    uint8_t bytes[6];
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere) { loseLink(&devices[index]); if (devices[index].hasKey) devices[index].wantsCall = 1; }
    calling = NULL;
    endPairing(-X51ErrorDevice);
    commandCount = firstCommand = outgoingCount = firstOutgoing = 0;
    isScanning = listens = 0;
    commandCredits = 1;
    dataCredits = 0;
    int status = startBluetoothRings();
    if (status == 0) status = calibrate();
    uint32_t length = 0;
    const uint8_t *own = readDeviceTree("chosen", "mac-address-bluetooth0", &length);
    if (status == 0 && own && length == 6) {
        for (uint32_t index = 0; index < 6; index++) bytes[index] = own[5 - index];
        status = commandAndWait(CommandSetAddress, bytes, 6);
    }
    if (status == 0) status = commandAndWait(CommandReset, NULL, 0);
    if (status == 0) status = commandAndWait(CommandSizes, NULL, 0);
    if (status == 0) dataCredits = readNumber(awaitedAnswer + 3, 2);
    if (status == 0) status = commandAndWait(CommandOwnAddress, NULL, 0);
    if (status == 0) memcpy(ownAddress, awaitedAnswer, sizeof ownAddress);
    if (status == 0) kernelPrint("Bluetooth: this is %02x:%02x:%02x:%02x:%02x:%02x, with room for %u packets\n", awaitedAnswer[5], awaitedAnswer[4], awaitedAnswer[3], awaitedAnswer[2], awaitedAnswer[1], awaitedAnswer[0], (unsigned)dataCredits);
    if (status == 0) status = commandAndWait(CommandEvents, events, sizeof events);
    if (status == 0) status = commandAndWait(CommandSimplePairing, &(uint8_t){ 1 }, 1);
    writeNumber(bytes, 3, CLASS_OF_COMPUTER);
    if (status == 0) status = commandAndWait(CommandOwnClass, bytes, 3);
    if (status == 0) status = commandAndWait(CommandOwnName, ownName, sizeof ownName);
    writeNumber(bytes, 2, 5);           // who leads may change, and a device may rest between its reports
    if (status == 0) status = commandAndWait(CommandUsualPolicy, bytes, 2);
    return status;
}

static void giveUp(int status) {
    kernelPrint("Bluetooth: it does not work: error %d\n", -status);
    bluetooth.state = X51RadioFailed;
    bluetooth.error = (uint32_t)-status;
    wantsScan = wantsPairing = wantsForgetting = 0;
    tellAll();
    endKernelProcess();
}

static void runBluetooth(void) {
    int status = startChip();
    if (status < 0) giveUp(status);
    bluetooth.state = X51RadioIdle;
    tellAll();
    for (;;) {
        takeFromBluetooth();
        const char *trouble = bluetoothTrouble();
        if (trouble) {
            kernelPrint("Bluetooth: the chip is started again: %s\n", trouble);
            for (uint32_t attempts = 0; (status = startChip()) < 0; sleepMilliseconds(2000)) if (++attempts == ATTEMPTS) giveUp(status);
            continue;
        }
        tendWishes();
        tendCalls();
        uint32_t connected = 0;
        for (uint32_t index = 0; index < DEVICE_LIMIT; index++) if (devices[index].isThere) { tendDevice(&devices[index]); connected += devices[index].isConnected != 0; }
        sendAll();
        repeatKeys();
        coastScrolling();
        if (hasInput || inputIsWaiting()) { hasInput = 0; inputWasAdded(); }
        sleepOn(&bluetoothChannel, 0, readTimeBase() + ticksFromMilliseconds(connected || calling || commandCount ? 4 : 20));
    }
}

// MARK: - For programs

static int begin(void) {
    uint32_t length = 0;
    if (!readDeviceTree("arm-io/bluetooth", "name", &length)) return -X51ErrorNotSupported;
    if (!devices) devices = kernelAllocate(DEVICE_LIMIT * sizeof *devices);
    if (!commands) commands = kernelAllocate(COMMAND_LIMIT * sizeof *commands);
    if (!outgoing) outgoing = kernelAllocate(OUTGOING_LIMIT * sizeof *outgoing);
    return devices && commands && outgoing ? 0 : -X51ErrorOutOfMemory;
}
static int start(void) {
    if (isStarted) return bluetooth.state == X51RadioFailed ? -(int)bluetooth.error : 0;
    isStarted = 1;
    bluetooth.state = X51RadioStarting;
    startKernelProcess("Bluetooth", runBluetooth);
    return 0;
}

static void copyAddress(uint8_t to[6], const uint8_t from[6]) { for (uint32_t index = 0; index < 6; index++) to[index] = from[5 - index]; }     // people write the first byte first

// Only the USB process calls these. The physical cable authorizes this device, not strangers found by radio.
int pairBluetoothCable(UsbDevice *usb) {
    if (!allowsCablePairing) return 0;       // init has not opened Bluetooth yet; its files may not be mounted
    int status = start();
    if (status < 0) return status;
    if (bluetooth.state != X51RadioIdle || pairing || wantsPairing || wantsForgetting || calling || isScanning) return 0;
    uint8_t report[77] = { 0 }, host[25] = { 0 }, check[25] = { 0 }, address[6], key[16] = { 0 };
    status = askUsbDevice(usb, USB_REQUEST(0xA1, 1), 0x0334, 0, report, sizeof report);
    if (status < 0) return status;
    if (report[0] != 0x34 || !memcmp(report + 4, (uint8_t[6]){ 0 }, 6) || !memcmp(report + 4, (uint8_t[6]){ 255, 255, 255, 255, 255, 255 }, 6)) return -X51ErrorInvalid;
    copyAddress(address, report + 4);
    if (!memcmp(address, ownAddress, 6)) return -X51ErrorInvalid;
    Device *device = findAddress(address);
    if (device && (device->cable || device->cablePending)) return device->cable == usb && device->cableReady ? 1 : 0;
    if (device && device->isConnected) { hangUp(device); return 0; }
    status = askUsbDevice(usb, USB_REQUEST(0xA1, 1), 0x0335, 0, host, sizeof host);
    if (status < 0) return status;
    if (host[0] != 0x35) return -X51ErrorInvalid;
    for (uint32_t index = 0; index < sizeof key; index += 4) {
        uint32_t word;
        if (!readRandomWord(&word)) { memset(key, 0, sizeof key); return -X51ErrorDevice; }
        writeNumber(key + index, 4, word);
    }
    device = findAddress(address);       // USB requests sleep
    if (pairing || wantsPairing || wantsForgetting || calling || isScanning || (device && (device->isConnected || device->cable || device->cablePending))) { memset(key, 0, sizeof key); return 0; }
    if (!device && !(device = addDevice(address))) { memset(key, 0, sizeof key); return -X51ErrorOutOfMemory; }
    device->cable = usb;
    device->isNew = 1;
    device->needsName = device->wantsCall = 0;
    device->kind = X51BluetoothMouse;
    device->scanRepetition = 1;
    device->clockOffset = 0;
    copyText(device->name, "Magic Trackpad", sizeof device->name);
    copyAddress(host + 3, ownAddress);
    memcpy(host + 9, key, sizeof key);    // USB and HCI carry the key least-significant byte first
    status = askUsbDevice(usb, USB_REQUEST(0x21, 9), 0x0335, 0, host, sizeof host);
    if (status == 0) status = askUsbDevice(usb, USB_REQUEST(0xA1, 1), 0x0335, 0, check, sizeof check);
    if (status == 0 && (check[0] != 0x35 || memcmp(check + 3, host + 3, 6))) status = -X51ErrorDevice;
    if (status == 0) {
        memcpy(device->key, key, sizeof key);
        device->hasKey = 0;
        device->cableReady = 1;
        kernelPrint("Bluetooth: Magic Trackpad is prepared; unplug its USB cable to pair\n");
    } else device->cable = NULL;
    memset(key, 0, sizeof key);
    memset(host, 0, sizeof host);
    memset(check, 0, sizeof check);
    tellAll();
    return status < 0 ? status : 1;
}

void leaveBluetoothCable(UsbDevice *usb) {
    if (!devices) return;
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
        Device *device = &devices[index];
        if (device->cable != usb) continue;
        device->cable = NULL;
        device->cablePending = device->cableReady;
        device->cableReady = 0;
    }
    wakeSleepers(&bluetoothChannel);
}

static int waitWhile(int (*goesOn)(void)) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(40000);
    wakeSleepers(&bluetoothChannel);
    while (goesOn()) {
        if (bluetooth.state == X51RadioFailed) return -(int)bluetooth.error;
        int status = sleepOn(&bluetooth, 1, limit);
        if (status < 0) return status;
        if (status == 1) return -X51ErrorTimedOut;
    }
    return 0;
}
static int looksAround(void) { return wantsScan || isScanning || hasNewName(); }
static int beginsPairing(void) { return wantsPairing; }
static int forgets(void) { return wantsForgetting; }

static int getState(uintptr_t address) {
    struct X51Bluetooth told = bluetooth;
    told.deviceCount = 0;
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
        const Device *device = &devices[index];
        if (!device->isThere || (!device->hasKey && !device->isNew)) continue;
        struct X51BluetoothDevice *to = &told.devices[told.deviceCount++];
        copyAddress(to->address, device->address);
        to->kind = device->kind;
        to->isPaired = device->hasKey && device != pairing;
        to->isConnected = device->isReady != 0;
        copyText(to->name, device->name, sizeof to->name);
    }
    return copyToUser(address, &told, sizeof told);
}

static int getKeys(uintptr_t address) {
    if (pairing) return -X51ErrorBusy;
    for (uint32_t index = 0; index < DEVICE_LIMIT; index++) {
        if (devices[index].isThere && (devices[index].cable || devices[index].cablePending)) return -X51ErrorBusy;
    }
    struct X51BluetoothKeys keys;
    memset(&keys, 0, sizeof keys);
    for (uint32_t index = 0; index < DEVICE_LIMIT && keys.count < X51_BLUETOOTH_KEY_LIMIT; index++) {
        const Device *device = &devices[index];
        if (!device->isThere || !device->hasKey || device == pairing || device->cable || device->cablePending) continue;
        copyAddress(keys.keys[keys.count].address, device->address);
        keys.keys[keys.count].kind = device->kind;
        memcpy(keys.keys[keys.count].key, device->key, 16);
        copyText(keys.keys[keys.count++].name, device->name, sizeof device->name);
    }
    int status = copyToUser(address, &keys, sizeof keys);
    memset(&keys, 0, sizeof keys);
    return status;
}

static int setKeys(uintptr_t address) {
    struct X51BluetoothKeys keys;
    int status = copyFromUser(&keys, address, sizeof keys);
    if (status < 0) return status;
    if (keys.count > X51_BLUETOOTH_KEY_LIMIT) return -X51ErrorInvalid;
    for (uint32_t index = 0; index < keys.count; index++) {
        uint8_t own[6];
        if (keys.keys[index].kind != X51BluetoothKeyboard && keys.keys[index].kind != X51BluetoothMouse) return -X51ErrorInvalid;
        copyAddress(own, keys.keys[index].address);
        Device *device = findAddress(own);
        if (device && (device->hasKey || device == pairing || device->cable || device->cablePending)) continue;
        if (!device && !(device = addDevice(own))) return -X51ErrorOutOfMemory;
        device->kind = keys.keys[index].kind;
        device->scanRepetition = 1;
        device->hasKey = device->wantsCall = 1;
        device->isNew = device->needsName = 0;
        memcpy(device->key, keys.keys[index].key, 16);
        keys.keys[index].name[sizeof device->name - 1] = 0;
        copyText(device->name, keys.keys[index].name, sizeof device->name);
    }
    memset(&keys, 0, sizeof keys);
    return start();
}

int controlBluetooth(uint32_t operation, uintptr_t address) {
    int status = begin();
    if (status < 0) return status;
    allowsCablePairing = 1;
    if (operation == X51BluetoothGet) return getState(address);
    if (operation == X51BluetoothGetKeys) return getKeys(address);
    if (operation == X51BluetoothSetKeys) return setKeys(address);
    uint8_t given[6];
    if (operation != X51BluetoothScan && (status = copyFromUser(given, address, sizeof given)) < 0) return status;
    if ((status = start()) < 0) return status;
    if (operation == X51BluetoothScan) { wantsScan = 1; return waitWhile(looksAround); }
    if (wantsForgetting || ((pairing || wantsPairing) && operation == X51BluetoothPair)) return -X51ErrorBusy;
    if (wantsPairing) { wantsPairing = 0; bluetooth.error = X51ErrorInterrupted; tellAll(); }        // it has not begun yet
    copyAddress(wantedAddress, given);
    if (!findAddress(wantedAddress)) return -X51ErrorNotFound;
    if (operation == X51BluetoothPair) { wantsPairing = 1; return waitWhile(beginsPairing); }
    wantsForgetting = 1;
    return waitWhile(forgets);
}
