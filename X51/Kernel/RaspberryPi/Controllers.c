// USB game controllers: pads, levers for arcade cabinets, trackballs and spinners. What their reports mean is known in
// X51/Controllers/Pads.c; here is where they are kept for /dev/controllers, and who asks them.
#include "UsbController.h"
#include "Pads.h"

#define DESCRIPTION_LIMIT 1024u
#define START_PAUSE 40u             // milliseconds between what a controller is told at first; it answers meanwhile

static struct X51Controller controllers[X51_CONTROLLER_LIMIT];
static uint32_t controllerCount;    // that there ever were
static struct { uint32_t low, high, until; int isNew, isOn; } rumbles[X51_CONTROLLER_LIMIT];      // of the motors, for tendPads

void readBoardControllers(struct X51Controller *to) { memcpy(to, controllers, sizeof controllers); }

void rumbleBoardController(const struct X51Rumble *rumble) {
    for (uint32_t place = 0; place < X51_CONTROLLER_LIMIT; place++) {
        if (!controllers[place].kind || (rumble->number && rumble->number != controllers[place].number)) continue;
        rumbles[place].low = rumble->milliseconds ? rumble->low : 0;
        rumbles[place].high = rumble->milliseconds ? rumble->high : 0;
        rumbles[place].until = uptimeMilliseconds() + rumble->milliseconds;
        rumbles[place].isNew = 1;
    }
}

// What the device calls itself. It is asked, so not while a report is taken.
void nameController(UsbReader *reader, uint32_t place) {
    struct X51Controller *one = &controllers[place - 1];
    uint8_t text[18], name[64];
    if (!place || askUsbDevice(reader->device, USB_REQUEST(0x80, 6), 0x0100, 0, text, sizeof text) < 0) return;
    one->maker = text[8] | (uint32_t)text[9] << 8;
    one->model = text[10] | (uint32_t)text[11] << 8;
    // In letters of two bytes; the first two bytes say how long it is.
    memset(name, 0, sizeof name);
    if (!text[15] || askUsbDevice(reader->device, USB_REQUEST(0x80, 6), 0x0300 | text[15], 0x0409, name, sizeof name) < 0) return;
    uint32_t length = 0;
    for (uint32_t at = 2; at + 1 < name[0] && at + 1 < sizeof name && length < sizeof one->name - 1; at += 2) one->name[length++] = name[at + 1] || name[at] < 32 || name[at] > 126 ? '?' : (char)name[at];
    one->name[length] = 0;
}

// A place for one more: its number and 1, or 0.
static uint32_t takePlace(const struct X51Controller *like) {
    for (uint32_t place = 0; place < X51_CONTROLLER_LIMIT; place++) {
        if (controllers[place].kind) continue;
        controllers[place] = *like;
        controllers[place].number = ++controllerCount;
        return place + 1;
    }
    return 0;
}

void leaveController(uint32_t place) { if (place) { memset(&controllers[place - 1], 0, sizeof controllers[0]); memset(&rumbles[place - 1], 0, sizeof rumbles[0]); } }

// MARK: - Pointers

// It gets a place when it is first used: many a keyboard says it has a mouse as well.
void movePointerController(uint32_t *place, int32_t x, int32_t y, int32_t wheel, uint32_t buttons) {
    static const struct X51Controller pointer = { .kind = X51ControllerPointer };
    if (!*place && !(*place = takePlace(&pointer))) return;
    struct X51Controller *one = &controllers[*place - 1];
    one->turned[0] = (int32_t)((uint32_t)one->turned[0] + (uint32_t)x);
    one->turned[1] = (int32_t)((uint32_t)one->turned[1] + (uint32_t)y);
    one->turned[2] = (int32_t)((uint32_t)one->turned[2] + (uint32_t)wheel);
    one->buttons = buttons;
}

// MARK: - Pads and levers

typedef struct { PadSet set; uint32_t places[PADS_TOGETHER], step, stepTime, rumbleCount; int isStarted; } PadReader;

static void takeReport(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    PadReader *pads = reader->state;
    uint8_t answer[PAD_LONGEST_MESSAGE];
    uint32_t length = takePadReport(&pads->set, report, byteCount, answer);
    if (length) tellUsbDevice(reader->device, answer, length);
    for (int index = 0; index < pads->set.count; index++) if (pads->places[index]) {
        struct X51Controller *one = &controllers[pads->places[index] - 1];
        const struct X51Controller *state = &pads->set.states[index];
        one->buttons = state->buttons;
        memcpy(one->axes, state->axes, sizeof one->axes);
        memcpy(one->turned, state->turned, sizeof one->turned);
    }
}

// Only pads with a language of their own have motors that X51 knows, and those are alone behind their plug.
static void tendMotors(UsbReader *reader) {
    PadReader *pads = reader->state;
    uint8_t message[PAD_LONGEST_MESSAGE];
    if (!pads->places[0]) return;
    uint32_t place = pads->places[0] - 1;
    if (rumbles[place].isOn && !rumbles[place].isNew && (int32_t)(uptimeMilliseconds() - rumbles[place].until) >= 0) { rumbles[place].low = rumbles[place].high = 0; rumbles[place].isNew = 1; }
    if (!rumbles[place].isNew) return;
    rumbles[place].isNew = 0;
    rumbles[place].isOn = (rumbles[place].low | rumbles[place].high) != 0;
    uint32_t length = rumblePad(&pads->set, rumbles[place].low, rumbles[place].high, pads->rumbleCount++, message);
    if (length) tellUsbDevice(reader->device, message, length);
}

static void tendPads(UsbReader *reader) {
    PadReader *pads = reader->state;
    uint8_t message[PAD_LONGEST_MESSAGE];
    if (pads->isStarted) { tendMotors(reader); return; }
    if (uptimeMilliseconds() - pads->stepTime < START_PAUSE) return;
    uint32_t length = startPad(&pads->set, pads->step++, message);
    pads->stepTime = uptimeMilliseconds();
    if (length) tellUsbDevice(reader->device, message, length); else pads->isStarted = 1;
}

static void leavePads(UsbReader *reader) {
    PadReader *pads = reader->state;
    for (int index = 0; index < PADS_TOGETHER; index++) leaveController(pads->places[index]);
}

int openPad(UsbReader *reader, uint32_t kind, uint32_t subclass, uint32_t protocol, uint32_t descriptionLength) {
    PadReader *pads = kernelAllocate(sizeof *pads);
    uint8_t *description = kernelAllocate(DESCRIPTION_LIMIT), text[18];
    int status = -X51ErrorOutOfMemory;
    if (pads && description) {
        status = askUsbDevice(reader->device, USB_REQUEST(0x80, 6), 0x0100, 0, text, sizeof text);
        uint32_t maker = text[8] | (uint32_t)text[9] << 8, model = text[10] | (uint32_t)text[11] << 8;
        if (status == 0 && !knowPad(&pads->set, maker, model, kind, subclass, protocol)) {
            if (descriptionLength > DESCRIPTION_LIMIT) descriptionLength = DESCRIPTION_LIMIT;
            status = descriptionLength ? askUsbDevice(reader->device, USB_REQUEST(0x81, 6), 0x2200, reader->interfaceNumber, description, descriptionLength) : -X51ErrorNotSupported;
            if (status == 0 && !readPadDescription(&pads->set, maker, model, description, descriptionLength)) status = -X51ErrorNotSupported;
        }
        if (status == 0) {
            tellUsb("USB: %d game controllers, %04x:%04x\n", pads->set.count, (unsigned)maker, (unsigned)model);
            for (int index = 0; index < pads->set.count; index++) nameController(reader, pads->places[index] = takePlace(&pads->set.states[index]));
            reader->isWriter = pads->set.language != PadDescribed;
            reader->state = pads;
            reader->stateSize = sizeof *pads;
            reader->take = takeReport;
            reader->tend = tendPads;
            reader->leave = leavePads;
        }
    }
    if (description) kernelRelease(description, DESCRIPTION_LIMIT);
    if (status < 0 && pads) kernelRelease(pads, sizeof *pads);
    return status;
}
