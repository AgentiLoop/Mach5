// The loudspeakers in a Thunderbolt display: a USB device (Audio 1.0) behind a USB controller in it. Sound.c gives pieces of
// samples, SOUND_RATE a second; here they become as many as the device takes, and go to it in a packet every so often.
// Everything but speakerTakes and givePieceToSpeaker is for the USB process.
#include "UsbController.h"

#define CLASS_SOUND             1u
#define SOUND_CONTROL           1u              // kinds of its interfaces
#define SOUND_STREAM            2u
#define DESCRIPTION_INTERFACE   4u
#define DESCRIPTION_ENDPOINT    5u
#define DESCRIPTION_SOUND       0x24u
#define UNIT_CHANGES            6u              // of a control interface: volume and such
#define STREAM_GENERAL          1u              // of a stream interface
#define STREAM_FORMAT           2u
#define REQUEST_SET_SETTING     USB_REQUEST(0x01, 11)
#define REQUEST_SET             USB_REQUEST(0x21, 1)
#define REQUEST_LOWEST          USB_REQUEST(0xA1, 0x82)
#define REQUEST_HIGHEST         USB_REQUEST(0xA1, 0x83)
#define REQUEST_SET_RATE        USB_REQUEST(0x22, 1)
#define CHANGES_MUTE            1u
#define CHANGES_VOLUME          2u
#define VOLUME_BELOW_HIGHEST    (10 * 256)      // 10 decibels
#define RATE                    48000u
#define ATTEMPTS                3u

typedef struct {
    uint32_t interface, setting, terminal, sampleBytes, rateCount, address, packetSize, interval;      // address: the endpoint's. 0: no stream was found
    uint32_t controlInterface, unit, changes[3];        // unit 0: none
} Format;

volatile int speakerIsThere, speakerIsWanted;
static UsbDevice *speaker;
static int isOpen;                      // it is told to listen: only while there is something to hear
static Format format;
static uint32_t eighths;                // of a millisecond between two packets

// MARK: - What the device says of itself

static int hasRate(const uint8_t *part, uint32_t length) {
    uint32_t count = part[7];
    #define RATE_AT(place) (part[place] | (uint32_t)part[(place) + 1] << 8 | (uint32_t)part[(place) + 2] << 16)
    if (!count) return length >= 14 && RATE_AT(8) <= RATE && RATE_AT(11) >= RATE;
    for (uint32_t index = 0; index < count && 11 + 3 * index <= length; index++) if (RATE_AT(8 + 3 * index) == RATE) return 1;
    return 0;
}
// The first setting that takes two channels of 16 or 24 bits, RATE a second.
static Format readFormat(const uint8_t *text, uint32_t length) {
    Format found = { .address = 0 }, now = found;
    uint32_t kind = 0;
    for (uint32_t place = 0; place + 2 <= length && text[place] >= 2 && place + text[place] <= length; place += text[place]) {
        const uint8_t *part = text + place;
        uint32_t size = part[0];
        if (part[1] == DESCRIPTION_INTERFACE && size >= 9) {
            kind = part[5] == CLASS_SOUND && part[7] == 0 ? part[6] : 0;
            now = (Format){ .interface = part[2], .setting = part[3] };
            if (kind == SOUND_CONTROL) found.controlInterface = part[2];
        } else if (found.address) continue;
        else if (kind == SOUND_STREAM && part[1] == DESCRIPTION_SOUND && part[2] == STREAM_GENERAL && size >= 7) now.terminal = part[3];
        else if (kind == SOUND_STREAM && part[1] == DESCRIPTION_SOUND && part[2] == STREAM_FORMAT && size >= 11) {
            int isRight = part[3] == 1 && part[4] == 2 && ((part[5] == 2 && part[6] == 16) || (part[5] == 3 && part[6] == 24)) && hasRate(part, size);
            now.sampleBytes = isRight ? part[5] : 0;
            now.rateCount = part[7];
        } else if (kind == SOUND_STREAM && part[1] == DESCRIPTION_ENDPOINT && size >= 7 && now.sampleBytes && !(part[2] & 0x80) && (part[3] & 3) == 1) {
            now.address = part[2];
            now.packetSize = (part[4] | (uint32_t)part[5] << 8) & 0x7FF;
            now.interval = part[6];
            now.controlInterface = found.controlInterface;
            found = now;
        }
    }
    if (!found.address) return found;
    kind = 0;
    for (uint32_t place = 0; place + 2 <= length && text[place] >= 2 && place + text[place] <= length; place += text[place]) {     // what changes that stream's volume
        const uint8_t *part = text + place;
        if (part[1] == DESCRIPTION_INTERFACE && part[0] >= 9) kind = part[5] == CLASS_SOUND ? part[6] : 0;
        if (kind != SOUND_CONTROL || part[1] != DESCRIPTION_SOUND || part[0] < 7 || part[2] != UNIT_CHANGES || part[4] != found.terminal || !part[5]) continue;
        found.unit = part[3];
        for (uint32_t channel = 0; channel < 3 && 6 + channel * part[5] < part[0]; channel++) found.changes[channel] = part[6 + channel * part[5]];
    }
    return found;
}

// MARK: - Opening

static void setVolume(UsbDevice *device) {
    uint32_t where = format.unit << 8 | format.controlInterface;
    uint8_t off = 0;
    if (!format.unit) return;
    for (uint32_t channel = 0; channel < 3; channel++) {
        if (format.changes[channel] & CHANGES_MUTE) askUsbDevice(device, REQUEST_SET, 1u << 8 | channel, where, &off, 1);
        int16_t lowest = 0, highest = 0;
        if (!(format.changes[channel] & CHANGES_VOLUME) || askUsbDevice(device, REQUEST_LOWEST, 2u << 8 | channel, where, &lowest, 2) < 0 || askUsbDevice(device, REQUEST_HIGHEST, 2u << 8 | channel, where, &highest, 2) < 0) continue;
        int32_t wanted = highest - VOLUME_BELOW_HIGHEST;
        int16_t volume = (int16_t)(wanted < lowest ? lowest : wanted);
        int status = askUsbDevice(device, REQUEST_SET, 2u << 8 | channel, where, &volume, 2);
        kernelPrint("USB: loudspeaker %u: volume from %d to %d, now %d (256 are a decibel): error %d\n", (unsigned)channel, lowest, highest, volume, -status);
    }
}
static int beginStream(UsbDevice *device) {
    uint32_t power = 0;
    while (1u << power < eighths) power++;
    int status = startUsbStream(device, (format.address & 15) * 2, format.packetSize, power);
    if (status == 0) status = askUsbDevice(device, REQUEST_SET_SETTING, format.setting, format.interface, NULL, 0);
    if (status == 0) {                      // an LG UltraFine 5K has only this one, and is silent at times until it is told
        uint8_t rate[3] = { RATE & 0xFF, RATE >> 8 & 0xFF, RATE >> 16 };
        status = askUsbDevice(device, REQUEST_SET_RATE, 1u << 8, format.address, rate, 3);
        if (format.rateCount == 1) status = 0;
    }
    return status;
}
static void endStream(UsbDevice *device) {
    isOpen = 0;
    stopUsbStream();
    askUsbDevice(device, REQUEST_SET_SETTING, 0, format.interface, NULL, 0);
}
void openSpeaker(UsbDevice *device, const uint8_t *configuration, uint32_t length) {
    Format found = readFormat(configuration, length);
    if (!found.address || speaker || !isFarUsbDevice(device) || (device->speed != SpeedHigh && device->speed != SpeedFull)) return;
    uint32_t power = found.interval ? found.interval - 1 : 0;
    if (device->speed == SpeedFull) power += 3;
    if (power > 3 || (RATE << power) % 8000) return;
    eighths = 1u << power;
    if (RATE * eighths / 8000 * 2 * found.sampleBytes > found.packetSize || found.packetSize > STREAM_PACKET_LIMIT) return;
    format = found;
    int status = beginStream(device);
    kernelPrint("USB: loudspeakers, %u a second of %u bits, a packet every %u/8 ms: error %d\n", RATE, (unsigned)found.sampleBytes * 8, (unsigned)eighths, -status);
    if (status < 0) return;
    setVolume(device);
    endStream(device);
    speaker = device;
    speakerIsThere = 1;
    wakeSound();
}
void leaveSpeaker(const UsbDevice *device) {
    if (device != speaker) return;
    speaker = NULL;
    speakerIsThere = isOpen = 0;
    wakeSound();
}
// Not within another request. It opens the stream for what is to be heard, closes it afterwards, and begins anew if nothing gets there.
void readySpeaker(void) {
    static uint32_t failures;
    if (speaker && isOpen && (!speakerIsWanted || usbStreamHasFailed())) endStream(speaker);
    if (!speaker || isOpen || !speakerIsWanted) return;
    int status = beginStream(speaker);
    if (status == 0) { isOpen = 1; failures = 0; return; }
    kernelPrint("USB: the loudspeakers do not listen: error %d\n", -status);
    endStream(speaker);
    if (++failures < ATTEMPTS) return;
    failures = 0;
    leaveSpeaker(speaker);                  // the computer's own has it then
}

// MARK: - Samples

#define PIECE_COUNT             4u
static int32_t pieces[PIECE_COUNT][SPEAKER_PIECE];
static uint32_t given, taken, place;    // pieces since the start; place: in the one that is taken
static int32_t near[4];                 // around where it is: between the second and the third
static uint32_t between;                // how far, of RATE

int32_t *speakerTakes(void) { return speakerIsThere && given - taken < PIECE_COUNT ? pieces[given % PIECE_COUNT] : NULL; }
void givePieceToSpeaker(void) { given++; }

static int32_t nextSample(void) {
    if (given == taken) return 0;
    int32_t sample = pieces[taken % PIECE_COUNT][place];
    if (++place == SPEAKER_PIECE) { place = 0; taken++; }
    return sample;
}
static int32_t nextForDevice(void) {    // on a curve through the four
    int64_t part = ((int64_t)between << 16) / RATE;
    int64_t third = -(int64_t)near[0] + 3ll * near[1] - 3ll * near[2] + near[3], second = 2ll * near[0] - 5ll * near[1] + 4ll * near[2] - near[3], first = (int64_t)near[2] - near[0];
    int64_t value = near[1] + ((((((third * part) >> 16) + second) * part >> 16) + first) * part >> 17);
    for (between += SOUND_RATE; between >= RATE; between -= RATE) { near[0] = near[1]; near[1] = near[2]; near[2] = near[3]; near[3] = nextSample(); }
    return (int32_t)(value > 0x7FFFFF ? 0x7FFFFF : value < -0x7FFFFF ? -0x7FFFFF : value);
}
void tendSpeaker(void) {
    static int isBegun;
    if (!speaker || !speakerIsWanted) { isBegun = 0; given = taken = place = 0; return; }
    if (!isOpen) { isBegun = 0; return; }
    if (!isBegun && given - taken < PIECE_COUNT) return;        // all of them at first, so that none is missed
    isBegun = 1;
    int hasSent = 0;
    for (uint8_t *packet; (packet = nextUsbPacket()); hasSent = 1) {
        uint32_t count = RATE * eighths / 8000, length = 0;
        if (given - taken < 2) break;                   // a packet takes far less than a piece
        for (uint32_t index = 0; index < 2 * count; index++) {
            static int32_t sample;
            if (!(index & 1)) sample = nextForDevice();
            if (format.sampleBytes == 3) packet[length++] = (uint8_t)sample;
            packet[length++] = (uint8_t)(sample >> 8);
            packet[length++] = (uint8_t)(sample >> 16);
        }
        sendUsbPacket(length);
    }
    if (hasSent) hurryUsbStream();
}
