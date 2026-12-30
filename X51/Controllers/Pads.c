// What game controllers say over USB. Most describe their reports as every USB device for people does; Microsoft's, and the
// Switch's Pro Controller, have languages of their own. Written from public descriptions: the USB HID usage tables, and
// Microsoft's own of its controllers' protocol, [MS-GIPUSB].
#include <string.h>
#include "Pads.h"

#define FULL 32767
#define PAGE_DESKTOP 0x01u
#define PAGE_SIMULATION 0x02u
#define PAGE_BUTTONS 0x09u
#define PAGE_CONSUMER 0x0Cu
#define USAGE(page, number) ((uint32_t)(page) << 16 | (number))
#define SAVED_LIMIT 4u
#define USAGE_LIMIT 40u

// What a field is for: a button's number up to 31, and then these. The first are only names until all of the controller is known.
enum { UseX = 32, UseY, UseZ, UseTiltX, UseTiltY, UseTiltZ, UseGas, UseBrake, UseHat, UseTurn, UseAxis = UseTurn + 3, UseNothing = UseAxis + X51AxisCount };

static int32_t signedOf(uint32_t value, uint32_t bitCount) { return bitCount && bitCount < 32 && value >> (bitCount - 1) & 1 ? (int32_t)(value | ~0u << bitCount) : (int32_t)value; }
static uint32_t wordAt(const uint8_t *bytes) { return bytes[0] | (uint32_t)bytes[1] << 8; }
static int32_t limited(int32_t value, int32_t most) { return value > most ? most : value < -most ? -most : value; }
static uint32_t bitOf(int button) { return 1u << button; }

static void setButtons(struct X51Controller *state, uint32_t buttons) {
    // Whoever only asks for buttons finds the triggers among them.
    if (state->axes[X51AxisLeftTrigger] > FULL / 2) buttons |= bitOf(X51ButtonLeftTrigger);
    if (state->axes[X51AxisRightTrigger] > FULL / 2) buttons |= bitOf(X51ButtonRightTrigger);
    state->buttons = buttons;
}

// MARK: - Descriptions

// The order most makers number them in, from 1 on.
static int buttonFor(uint32_t number) {
    static const uint8_t order[] = { X51ButtonWest, X51ButtonSouth, X51ButtonEast, X51ButtonNorth, X51ButtonLeftShoulder, X51ButtonRightShoulder, X51ButtonLeftTrigger,
        X51ButtonRightTrigger, X51ButtonSelect, X51ButtonStart, X51ButtonLeftStick, X51ButtonRightStick, X51ButtonGuide, X51ButtonTouch };
    if (!number) return UseNothing;
    if (number <= sizeof order) return order[number - 1];
    number += X51ButtonMore - (uint32_t)sizeof order - 1;
    return number < 32 ? (int)number : UseNothing;
}

static int useOf(uint32_t usage, int isRelative) {
    switch (usage) {
    case USAGE(PAGE_DESKTOP, 0x30): return isRelative ? UseTurn : UseX;
    case USAGE(PAGE_DESKTOP, 0x31): return isRelative ? UseTurn + 1 : UseY;
    case USAGE(PAGE_DESKTOP, 0x32): return isRelative ? UseTurn + 2 : UseZ;
    case USAGE(PAGE_DESKTOP, 0x33): return isRelative ? UseTurn + 2 : UseTiltX;
    case USAGE(PAGE_DESKTOP, 0x34): return isRelative ? UseTurn + 2 : UseTiltY;
    case USAGE(PAGE_DESKTOP, 0x35): return isRelative ? UseTurn + 2 : UseTiltZ;
    case USAGE(PAGE_DESKTOP, 0x36): case USAGE(PAGE_DESKTOP, 0x37): case USAGE(PAGE_DESKTOP, 0x38): return isRelative ? UseTurn + 2 : UseNothing;    // a slider, a dial, a wheel
    case USAGE(PAGE_DESKTOP, 0x39): return UseHat;
    case USAGE(PAGE_DESKTOP, 0x3D): return X51ButtonStart;
    case USAGE(PAGE_DESKTOP, 0x3E): return X51ButtonSelect;
    case USAGE(PAGE_DESKTOP, 0x85): case USAGE(PAGE_CONSUMER, 0x223): return X51ButtonGuide;
    case USAGE(PAGE_DESKTOP, 0x90): return X51ButtonUp;
    case USAGE(PAGE_DESKTOP, 0x91): return X51ButtonDown;
    case USAGE(PAGE_DESKTOP, 0x92): return X51ButtonRight;
    case USAGE(PAGE_DESKTOP, 0x93): return X51ButtonLeft;
    case USAGE(PAGE_SIMULATION, 0xC4): return UseGas;
    case USAGE(PAGE_SIMULATION, 0xC5): return UseBrake;
    default: return usage >> 16 == PAGE_BUTTONS ? buttonFor(usage & 0xFFFF) : UseNothing;
    }
}

static int hasUse(const Pad *pad, int use) {
    for (int index = 0; index < pad->fieldCount; index++) if (pad->fields[index].use == use) return 1;
    return 0;
}

// Which of the many names for axes are the second stick, and which the triggers, is only seen from all of them. 0: it is of no use.
static int finishPad(Pad *pad, struct X51Controller *state, uint32_t usage) {
    int hasSecond = hasUse(pad, UseZ) && hasUse(pad, UseTiltZ), hasTilt = hasUse(pad, UseTiltX) && hasUse(pad, UseTiltY), kept = 0, isThere = 0;
    for (int index = 0; index < pad->fieldCount; index++) {
        PadField field = pad->fields[index];
        int use = field.use;
        switch (use) {
        case UseX: use = UseAxis + X51AxisLeftX; break;
        case UseY: use = UseAxis + X51AxisLeftY; break;
        case UseZ: use = hasSecond ? UseAxis + X51AxisRightX : hasTilt ? UseAxis + X51AxisLeftTrigger : UseNothing; break;
        case UseTiltZ: use = hasSecond ? UseAxis + X51AxisRightY : hasTilt ? UseAxis + X51AxisRightTrigger : UseNothing; break;
        case UseTiltX: use = !hasTilt ? UseNothing : UseAxis + (hasSecond ? X51AxisLeftTrigger : X51AxisRightX); break;
        case UseTiltY: use = !hasTilt ? UseNothing : UseAxis + (hasSecond ? X51AxisRightTrigger : X51AxisRightY); break;
        case UseGas: use = UseAxis + X51AxisRightTrigger; break;
        case UseBrake: use = UseAxis + X51AxisLeftTrigger; break;
        default: break;
        }
        if (use == UseNothing) continue;
        field.use = (uint8_t)use;
        pad->fields[kept++] = field;
    }
    pad->fieldCount = kept;
    for (int index = 0; index < kept; index++) isThere |= pad->fields[index].use < 32 || pad->fields[index].use == UseHat || pad->fields[index].use >= UseTurn;
    int hasStick = hasUse(pad, UseAxis + X51AxisRightX), turns = hasUse(pad, UseTurn) || hasUse(pad, UseTurn + 2), leans = hasUse(pad, UseAxis) || hasUse(pad, UseHat);
    state->kind = hasStick ? X51ControllerPad : turns && !leans ? X51ControllerPointer : usage == USAGE(PAGE_DESKTOP, 5) ? X51ControllerPad : X51ControllerStick;
    return isThere;
}

typedef struct { uint32_t page, bitCount, count, report; int32_t smallest; uint32_t largest, largestBits; } Globals;

int readPadDescription(PadSet *set, uint32_t maker, uint32_t model, const uint8_t *text, uint32_t length) {
    Globals globals = { 0 }, saved[SAVED_LIMIT];
    uint16_t bits[256];             // how far each report has come
    uint32_t usages[USAGE_LIMIT], usageCount = 0, firstUsage = 0, savedCount = 0, depth = 0, padDepth = 0, padUsage = 0;
    memset(set, 0, sizeof *set);
    memset(bits, 0, sizeof bits);
    for (uint32_t position = 0; position < length;) {
        uint32_t head = text[position++], byteCount = head & 3, value = 0;
        if (head == 0xFE) { position += 2 + (position < length ? text[position] : 0); continue; }   // a long item: none is in use
        if (byteCount == 3) byteCount = 4;
        if (position + byteCount > length) break;
        for (uint32_t index = 0; index < byteCount; index++) value |= (uint32_t)text[position + index] << 8 * index;
        position += byteCount;
        uint32_t fullUsage = byteCount == 4 ? value : globals.page << 16 | value;
        switch (head & 0xFC) {
        case 0x04: globals.page = value; break;
        case 0x14: globals.smallest = signedOf(value, byteCount * 8); break;
        case 0x24: globals.largest = value; globals.largestBits = byteCount * 8; break;
        case 0x74: globals.bitCount = value; break;
        case 0x84: globals.report = value & 255; set->hasReportNumbers = 1; if (!bits[globals.report]) bits[globals.report] = 8; break;
        case 0x94: globals.count = value; break;
        case 0xA4: if (savedCount < SAVED_LIMIT) saved[savedCount++] = globals; break;
        case 0xB4: if (savedCount) globals = saved[--savedCount]; break;
        case 0x08: if (usageCount < USAGE_LIMIT) usages[usageCount++] = fullUsage; break;
        case 0x18: firstUsage = fullUsage; break;
        case 0xA0:
            depth++;
            if (!padDepth && value == 1 && usageCount && set->count < PADS_TOGETHER && (usages[0] == USAGE(PAGE_DESKTOP, 4) || usages[0] == USAGE(PAGE_DESKTOP, 5) || usages[0] == USAGE(PAGE_DESKTOP, 8))) { padDepth = depth; padUsage = usages[0]; }
            break;
        case 0xC0:
            if (padDepth && depth == padDepth) {
                padDepth = 0;
                if (finishPad(&set->pads[set->count], &set->states[set->count], padUsage)) set->count++;
                else { memset(&set->pads[set->count], 0, sizeof set->pads[0]); memset(&set->states[set->count], 0, sizeof set->states[0]); }
            }
            if (depth) depth--;
            break;
        case 0x80: {                // something the device reports
            uint32_t bit = bits[globals.report];
            if (globals.bitCount > 32 || globals.count > 0xFFFF || bit + globals.bitCount * globals.count > 0xFFFF) return 0;
            bits[globals.report] = (uint16_t)(bit + globals.bitCount * globals.count);
            if (!padDepth || value & 1 || !(value & 2) || !globals.bitCount) break;      // nobody asks for what never changes, nor for lists of buttons
            Pad *pad = &set->pads[set->count];
            for (uint32_t index = 0; index < globals.count && pad->fieldCount < PAD_FIELDS; index++, bit += globals.bitCount) {
                uint32_t usage = usageCount ? usages[index < usageCount ? index : usageCount - 1] : firstUsage + index;
                int use = useOf(usage, value >> 2 & 1);
                if (use == UseNothing || (use < 32 && globals.bitCount != 1 && usage >> 16 != PAGE_BUTTONS)) continue;
                if ((use < 32 || use < UseTurn) && hasUse(pad, use)) continue;       // the first of two that say the same
                pad->fields[pad->fieldCount++] = (PadField){ (uint16_t)bit, (uint8_t)globals.bitCount, (uint8_t)globals.report, (uint8_t)use, globals.smallest, globals.smallest < 0 ? signedOf(globals.largest, globals.largestBits) : (int32_t)(globals.largest & 0x7FFFFFFF) };
            }
            break;
        }
        default: break;
        }
        if ((head & 0x0C) != 0x04 && (head & 0x0C) != 0x08) { usageCount = 0; firstUsage = 0; }     // usages are for one item
    }
    for (int index = 0; index < set->count; index++) { set->states[index].maker = maker; set->states[index].model = model; }
    return set->count;
}

static void takeDescribed(PadSet *set, const uint8_t *report, uint32_t byteCount) {
    for (int number = 0; number < set->count; number++) {
        const Pad *pad = &set->pads[number];
        struct X51Controller *state = &set->states[number];
        uint32_t buttons = state->buttons;
        int isNew = 0;
        for (int index = 0; index < pad->fieldCount; index++) {
            const PadField *field = &pad->fields[index];
            uint32_t bits = 0;
            if ((set->hasReportNumbers && report[0] != field->report) || (uint32_t)field->bit + field->bitCount > byteCount * 8) continue;
            for (uint32_t bit = 0; bit < field->bitCount; bit++) bits |= (uint32_t)(report[(field->bit + bit) / 8] >> (field->bit + bit) % 8 & 1) << bit;
            int32_t value = field->smallest < 0 ? signedOf(bits, field->bitCount) : (int32_t)bits;
            int64_t range = (int64_t)field->largest - field->smallest, way = (int64_t)value - field->smallest;
            isNew = 1;
            if (field->use < 32) { if (bits) buttons |= bitOf(field->use); else buttons &= ~bitOf(field->use); }
            else if (field->use == UseHat) { // it says one of eight, or of four, from above on to the right, and what is none of them at rest
                static const uint8_t ways[8] = { 1, 1 | 8, 8, 8 | 2, 2, 2 | 4, 4, 4 | 1 };      // up, down, left, right, as the buttons follow each other
                uint32_t held = way >= 0 && way <= range && range == 7 ? ways[way] : way >= 0 && way <= range && range == 3 ? ways[way * 2] : 0;
                buttons = (buttons & ~(15u << X51ButtonUp)) | held << X51ButtonUp;
            } else if (field->use >= UseAxis) {
                int axis = field->use - UseAxis;
                if (range <= 0) continue;
                if (way < 0) way = 0;
                if (way > range) way = range;
                state->axes[axis] = (int32_t)(axis >= X51AxisLeftTrigger ? way * FULL / range : (way * 2 - range) * FULL / range);
            } else state->turned[field->use - UseTurn] = (int32_t)((uint32_t)state->turned[field->use - UseTurn] + (uint32_t)value);
        }
        if (!isNew) continue;
        // A trigger that was let go is no button any more, unless there is a button that says it too.
        for (int side = 0; side < 2; side++) if (!hasUse(pad, X51ButtonLeftTrigger + side)) buttons &= ~bitOf(X51ButtonLeftTrigger + side);
        if (state->kind == X51ControllerPointer) state->buttons = buttons; else setButtons(state, buttons);
    }
}

// MARK: - Languages of their own

int knowPad(PadSet *set, uint32_t maker, uint32_t model, uint32_t kind, uint32_t subkind, uint32_t protocol) {
    memset(set, 0, sizeof *set);
    if (kind == 0xFF && subkind == 0x5D && protocol == 0x01) set->language = PadXbox360;
    else if (kind == 0xFF && subkind == 0x47 && protocol == 0xD0) set->language = PadXboxOne;
    else if (kind == 3 && maker == 0x057E && model == 0x2009) set->language = PadSwitch;      // it describes something else than what it sends
    else return 0;
    set->count = 1;
    set->states[0] = (struct X51Controller){ .kind = X51ControllerPad, .maker = maker, .model = model };
    return 1;
}

uint32_t startPad(const PadSet *set, uint32_t step, uint8_t message[PAD_LONGEST_MESSAGE]) {
    static const uint8_t powerOn[] = { 0x05, 0x20, 0x00, 0x01, 0x00 };
    // Hello, faster, hello again, and to stay on the cable; then its whole reports, please.
    static const uint8_t greetings[] = { 2, 3, 2, 4 }, wholeReports[] = { 0x01, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x03, 0x30 };
    memset(message, 0, PAD_LONGEST_MESSAGE);
    if (set->language == PadXboxOne && step == 0) { memcpy(message, powerOn, sizeof powerOn); return sizeof powerOn; }
    if (set->language != PadSwitch || step > 4) return 0;
    if (step == 4) memcpy(message, wholeReports, sizeof wholeReports); else { message[0] = 0x80; message[1] = greetings[step]; }
    return PAD_LONGEST_MESSAGE;
}

uint32_t rumblePad(const PadSet *set, uint32_t low, uint32_t high, uint32_t count, uint8_t message[PAD_LONGEST_MESSAGE]) {
    memset(message, 0, PAD_LONGEST_MESSAGE);
    if (set->language == PadXbox360) {
        message[1] = 8; message[3] = (uint8_t)(low >> 8); message[4] = (uint8_t)(high >> 8);
        return 8;
    }
    if (set->language != PadXboxOne) return 0;
    // The two in the handles, in hundredths; for 2.55 seconds, without a pause, again and again.
    const uint8_t both[13] = { 0x09, 0x00, (uint8_t)count, 0x09, 0x00, 0x03, 0x00, 0x00, (uint8_t)(low * 100 / 65535), (uint8_t)(high * 100 / 65535), 0xFF, 0x00, 0xEB };
    memcpy(message, both, sizeof both);
    return sizeof both;
}

static uint32_t buttonsOf(uint32_t bits, const uint8_t *order, uint32_t count) { // order: for each bit, from the lowest on
    uint32_t buttons = 0;
    for (uint32_t bit = 0; bit < count; bit++) if (bits >> bit & 1 && order[bit] < 32) buttons |= bitOf(order[bit]);
    return buttons;
}

static void takeSticks(struct X51Controller *state, const uint8_t *from) { // four numbers of 16 bits, and up is more there
    for (int axis = 0; axis < 4; axis++) { int32_t value = signedOf(wordAt(from + axis * 2), 16); state->axes[axis] = limited(axis & 1 ? -value : value, FULL); }
}

static void takeXbox360(struct X51Controller *state, const uint8_t *report, uint32_t byteCount) {
    static const uint8_t order[16] = { X51ButtonUp, X51ButtonDown, X51ButtonLeft, X51ButtonRight, X51ButtonStart, X51ButtonSelect, X51ButtonLeftStick, X51ButtonRightStick,
        X51ButtonLeftShoulder, X51ButtonRightShoulder, X51ButtonGuide, 32, X51ButtonSouth, X51ButtonEast, X51ButtonWest, X51ButtonNorth };
    if (byteCount < 14 || report[0] != 0 || report[1] != 20) return;
    for (int side = 0; side < 2; side++) state->axes[X51AxisLeftTrigger + side] = report[4 + side] * FULL / 255;
    takeSticks(state, report + 6);
    setButtons(state, buttonsOf(wordAt(report + 2), order, 16));
}

static uint32_t takeXboxOne(struct X51Controller *state, const uint8_t *report, uint32_t byteCount, uint8_t *answer) {
    static const uint8_t order[16] = { 32, 32, X51ButtonStart, X51ButtonSelect, X51ButtonSouth, X51ButtonEast, X51ButtonWest, X51ButtonNorth,
        X51ButtonUp, X51ButtonDown, X51ButtonLeft, X51ButtonRight, X51ButtonLeftShoulder, X51ButtonRightShoulder, X51ButtonLeftStick, X51ButtonRightStick };
    uint32_t guide = state->buttons & bitOf(X51ButtonGuide);
    if (byteCount >= 18 && report[0] == 0x20) {
        for (int side = 0; side < 2; side++) state->axes[X51AxisLeftTrigger + side] = limited((int32_t)wordAt(report + 6 + side * 2) * FULL / 1023, FULL);
        takeSticks(state, report + 10);
        setButtons(state, buttonsOf(wordAt(report + 4), order, 16) | guide);
    }
    if (byteCount < 5 || report[0] != 0x07) return 0;
    state->buttons = (state->buttons & ~bitOf(X51ButtonGuide)) | (report[4] & 1 ? bitOf(X51ButtonGuide) : 0);
    if (!(report[1] & 0x10)) return 0;
    const uint8_t taken[13] = { 0x01, 0x20, report[2], 0x09, 0x00, 0x07, 0x20, report[3] };    // or it says so again and again
    memcpy(answer, taken, sizeof taken);
    return sizeof taken;
}

static void takeSwitch(struct X51Controller *state, const uint8_t *report, uint32_t byteCount) {
    static const uint8_t order[24] = { X51ButtonWest, X51ButtonNorth, X51ButtonSouth, X51ButtonEast, 32, 32, X51ButtonRightShoulder, X51ButtonRightTrigger,
        X51ButtonSelect, X51ButtonStart, X51ButtonRightStick, X51ButtonLeftStick, X51ButtonGuide, X51ButtonTouch, 32, 32,
        X51ButtonDown, X51ButtonUp, X51ButtonRight, X51ButtonLeft, 32, 32, X51ButtonLeftShoulder, X51ButtonLeftTrigger };
    if (byteCount < 12 || report[0] != 0x30) return;
    for (int side = 0; side < 2; side++) {
        const uint8_t *from = report + 6 + side * 3;
        int32_t x = from[0] | (from[1] & 15) << 8, y = from[1] >> 4 | from[2] << 4;     // 12 bits each, and a stick reaches about 1400 from the middle
        state->axes[side * 2] = limited((x - 2048) * FULL / 1400, FULL);
        state->axes[side * 2 + 1] = limited((2048 - y) * FULL / 1400, FULL);
    }
    uint32_t buttons = buttonsOf(report[3] | (uint32_t)report[4] << 8 | (uint32_t)report[5] << 16, order, 24);
    for (int side = 0; side < 2; side++) state->axes[X51AxisLeftTrigger + side] = buttons & bitOf(X51ButtonLeftTrigger + side) ? FULL : 0;     // they are only buttons
    state->buttons = buttons;
}

uint32_t takePadReport(PadSet *set, const uint8_t *report, uint32_t byteCount, uint8_t answer[PAD_LONGEST_MESSAGE]) {
    if (!byteCount) return 0;
    switch (set->language) {
    case PadXbox360: takeXbox360(&set->states[0], report, byteCount); return 0;
    case PadXboxOne: return takeXboxOne(&set->states[0], report, byteCount, answer);
    case PadSwitch: takeSwitch(&set->states[0], report, byteCount); return 0;
    default: takeDescribed(set, report, byteCount); return 0;
    }
}
