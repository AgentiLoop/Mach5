// USB keyboards, in the simple form each has for a computer that is only starting: a byte of
// modifiers, one of nothing, and the six keys that are down.
#include "Usb.h"

#define KEY_COUNT 6u
#define FIRST_KEY 4u                // the numbers before are troubles, such as too many keys at once
#define KEY_CAPS_LOCK 0x39u
#define LIGHT_CAPS_LOCK 2u
#define REPEAT_AFTER 400u           // milliseconds
#define REPEAT_EVERY 33u

#define KEY_F1 0x3Au
#define KEY_F2 0x3Bu
#define FN_IS_HELD 2u               // in the byte behind the keys

typedef struct { uint8_t keys[KEY_COUNT], light, shownLight, hasFn; } Keyboard;

static uint32_t modifiers;          // as in input events; one state for all keyboards
static uint32_t repeatedKey;        // 0: none
static uint32_t repeatTime;

static int hasKey(const uint8_t *keys, uint8_t key) {
    for (uint32_t index = 0; index < KEY_COUNT; index++) if (keys[index] == key) return 1;
    return 0;
}

static void takeKeys(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    Keyboard *keyboard = reader->state;
    if (byteCount < 2 + KEY_COUNT) return;
    uint8_t keys[KEY_COUNT];
    memcpy(keys, report + 2, KEY_COUNT);
    if (keyboard->hasFn && byteCount > 2 + KEY_COUNT && !(report[2 + KEY_COUNT] & FN_IS_HELD)) {
        for (uint32_t index = 0; index < KEY_COUNT; index++) keys[index] = keys[index] == KEY_F1 ? X51_KEY_DARKER : keys[index] == KEY_F2 ? X51_KEY_BRIGHTER : keys[index];
    }
    if (keys[0] && keys[0] < FIRST_KEY) return;
    uint32_t held = report[0] | report[0] >> 4;     // left and right are alike
    modifiers = (modifiers & X51_MODIFIER_CAPS_LOCK) | (held & 2 ? X51_MODIFIER_SHIFT : 0) | (held & 1 ? X51_MODIFIER_CONTROL : 0)
        | (held & 4 ? X51_MODIFIER_OPTION : 0) | (held & 8 ? X51_MODIFIER_COMMAND : 0);
    for (uint32_t index = 0; index < KEY_COUNT; index++) {
        uint8_t key = keyboard->keys[index];
        if (key < FIRST_KEY || hasKey(keys, key)) continue;
        if (key == repeatedKey) repeatedKey = 0;
        addInputEvent(X51InputKeyUp, key, modifiers);
    }
    for (uint32_t index = 0; index < KEY_COUNT; index++) {
        uint8_t key = keys[index];
        if (key < FIRST_KEY || hasKey(keyboard->keys, key)) continue;
        if (key == KEY_CAPS_LOCK) { modifiers ^= X51_MODIFIER_CAPS_LOCK; continue; }
        repeatedKey = key;
        repeatTime = uptimeMilliseconds() + REPEAT_AFTER;
        addInputEvent(X51InputKeyDown, key, modifiers);
    }
    memcpy(keyboard->keys, keys, KEY_COUNT);
}

uint32_t heldModifiers(void) { return modifiers; }

void repeatKeys(void) {
    if (!repeatedKey || (int32_t)(uptimeMilliseconds() - repeatTime) < 0) return;
    repeatTime = uptimeMilliseconds() + REPEAT_EVERY;
    addInputEvent(X51InputKeyDown, repeatedKey, modifiers);
}

static void tendKeyboard(UsbReader *reader) {
    Keyboard *keyboard = reader->state;
    keyboard->light = modifiers & X51_MODIFIER_CAPS_LOCK ? LIGHT_CAPS_LOCK : 0;
    if (keyboard->light == keyboard->shownLight) return;
    keyboard->shownLight = keyboard->light;
    askUsbDevice(reader->device, USB_REQUEST(0x21, 9), 0x0200, reader->interfaceNumber, &keyboard->light, 1);
}

static void leaveKeyboard(UsbReader *reader) {
    static const uint8_t nothing[2 + KEY_COUNT];
    takeKeys(reader, nothing, sizeof nothing);
}

int openKeyboard(UsbReader *reader, uint32_t subclass, uint32_t protocol) {
    if (subclass != 1 || protocol != 1) return -X51ErrorNotSupported;
    int status = askUsbDevice(reader->device, USB_REQUEST(0x21, 11), 0, reader->interfaceNumber, NULL, 0);     // the simple form
    if (status < 0) return status;
    askUsbDevice(reader->device, USB_REQUEST(0x21, 10), 0, reader->interfaceNumber, NULL, 0);      // only when something changes
    reader->state = kernelAllocate(reader->stateSize = sizeof(Keyboard));
    if (!reader->state) return -X51ErrorOutOfMemory;
    reader->take = takeKeys;
    reader->tend = tendKeyboard;
    reader->leave = leaveKeyboard;
    return 0;
}

int openWirelessKeyboard(UsbReader *reader) {
    reader->state = kernelAllocate(reader->stateSize = sizeof(Keyboard));
    if (!reader->state) return -X51ErrorOutOfMemory;
    ((Keyboard *)reader->state)->hasFn = 1;
    reader->take = takeKeys;
    reader->leave = leaveKeyboard;
    return 0;
}
