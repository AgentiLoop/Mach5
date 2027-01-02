// USB mice, and other things that move the pointer. Where in its reports a mouse says what, it
// tells in a description, which is read here as far as that goes. Apple's trackpads have no wheel:
// they are told to say where the fingers are, and what those mean is worked out here.
#include "UsbController.h"

#define PAGE_DESKTOP 0x01u
#define PAGE_BUTTONS 0x09u
#define USAGE_POINTER 0x01u
#define USAGE_MOUSE 0x02u
#define USAGE_X 0x30u
#define USAGE_Y 0x31u
#define USAGE_WHEEL 0x38u
#define USAGE_LIMIT 16u
#define SAVED_LIMIT 4u
#define DESCRIPTION_LIMIT 1024u
#define BUTTON_LIMIT 8u
#define LINES_PER_NOTCH 3
#define MAKER_APPLE 0x05ACu
#define TRACKPAD_LIGHTNING 0x0265u  // the Magic Trackpad 2, and the one with USB-C
#define TRACKPAD_USB_C 0x0324u
#define FINGERS_REPORT 2u           // the number of their only report, and of the setting that has the fingers in it
#define FINGERS_START 12u           // bytes; as a mouse they send 8
#define FINGER_BYTES 9u
#define FINGER_LIMIT 5u             // as many as fit into one packet
#define SLOWEST 32                  // points in 256 steps of the trackpad, of which a millimeter has 48
#define FASTEST 96
#define SCROLL_SLOWEST 48           // likewise, for two fingers that scroll
#define SCROLL_FASTEST 192
#define SCROLL_GAIN 9               // so many more for each step a millisecond
#define SPEED_MILLISECONDS 60u      // that fingers are watched for how fast they go: several reports, as they come unevenly
#define SPEED_SHORTEST 16u
#define MOVE_LIMIT 16u
#define COAST_PAUSE 50u             // fingers that rested so long before they left do not throw the page
#define COAST_LEAST 9830            // points a millisecond, in 65536ths: slower than that it stays where it is let go
#define COAST_FASTEST 1048576
#define COAST_END 1638
#define COAST_SLOWS 512             // each millisecond it loses this part of its speed
#define POINTS_PER_LINE 16
#define REST_AFTER_SCROLLING 100u   // milliseconds: fingers do not leave together
#define SCROLL_START 8              // steps of the trackpad: so far two fingers go together before they scroll,
#define POINT_START 24              // one goes beside a resting thumb before it points,
#define CHANGE_WAY 48               // and the farthest goes before it is asked again which of the two it is
#define MAGIC_MOUSE_REPORT 0x29u    // what Apple's mice without a wire send, the first and those since: a head, and then the fingers on them
#define MAGIC_MOUSE_HEAD 6u
#define MAGIC_MOUSE_2_REPORT 0x12u
#define MAGIC_MOUSE_2_HEAD 14u
#define TOUCH_BYTES 8u
#define TOUCH_COMES 0x30u
#define TOUCH_GOES_ON 0x40u
#define TOUCH_START 40              // a millimeter: so far a finger goes on a mouse before it scrolls
#define TOUCH_UNITS_PER_POINT 7
#define SIZE_WITHOUT_DISPLAY_X 1280
#define SIZE_WITHOUT_DISPLAY_Y 800

typedef struct { uint32_t bit, bitCount; int32_t smallest, largest; uint8_t report, isRelative; } Field;    // bitCount 0: there is none
typedef struct { uint32_t time; int way; } Move;              // of both fingers together
typedef struct { int number, x, y, startX, startY; } Finger;    // start: where it was when last asked what the fingers do
typedef enum { FingersUndecided, FingersPoint, FingersScroll } FingerUse;
typedef struct {
    Field x, y, wheel, buttons;
    int hasReportNumbers;
    uint32_t pressed, controllerPlace;
    int isNamed;
    // Of a trackpad that tells its fingers:
    int hasFingers, isContinued;        // the next packet is the rest of a long report
    Finger fingers[FINGER_LIMIT];
    uint32_t fingerCount, scrollTime;
    FingerUse use;
    int leader;                               // the number of the finger that points
    int restX, restY;                         // less than a pointer point, in 256ths
    int restPoints, restLines;                // less than a point that is scrolled, and points short of a line
    Move moves[MOVE_LIMIT];                   // the last ones of two fingers that scroll
    uint32_t moveCount;
#ifdef APPLE_SILICON
    int pairsByCable, cableStatus;
    uint32_t cableTime;
#endif
} Mouse;

static int pointerX = -1, pointerY; // of all mice; -1: not known yet
static int pointerScale = 1;        // of the display's size they are for
static struct { int speed, rest, restLines; uint32_t time; } coast;    // what goes on after a flick; in 65536ths of a point, the speed for a millisecond

// MARK: - The description

// What of it goes on from item to item.
typedef struct { uint32_t page, bitCount, count, report; int32_t smallest, largest; } Globals;

static int32_t signedValue(uint32_t value, uint32_t byteCount) {
    uint32_t shift = 32 - 8 * byteCount;
    return byteCount ? (int32_t)(value << shift) >> shift : 0;
}

static void noteField(Field *field, const Globals *globals, uint32_t bit, uint32_t bitCount, int isRelative) {
    if (field->bitCount || bitCount == 0 || bitCount > 32) return;
    *field = (Field){ bit, bitCount, globals->smallest, globals->largest, (uint8_t)globals->report, (uint8_t)isRelative };
}

static int readDescription(Mouse *mouse, const uint8_t *text, uint32_t length) {
    Globals globals = { 0, 0, 0, 0, 0, 0 }, saved[SAVED_LIMIT];
    static uint16_t bits[256];      // how far each report has come
    uint32_t usages[USAGE_LIMIT], usageCount = 0, firstUsage = 0, savedCount = 0, depth = 0, pointerDepth = 0;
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
        case 0x14: globals.smallest = signedValue(value, byteCount); break;
        case 0x24: globals.largest = globals.smallest < 0 ? signedValue(value, byteCount) : (int32_t)value; break;
        case 0x74: globals.bitCount = value; break;
        case 0x84: globals.report = value & 255; mouse->hasReportNumbers = 1; if (!bits[globals.report]) bits[globals.report] = 8; break;
        case 0x94: globals.count = value; break;
        case 0xA4: if (savedCount < SAVED_LIMIT) saved[savedCount++] = globals; break;
        case 0xB4: if (savedCount) globals = saved[--savedCount]; break;
        case 0x08: if (usageCount < USAGE_LIMIT) usages[usageCount++] = fullUsage; break;
        case 0x18: firstUsage = fullUsage; break;
        case 0xA0:
            depth++;
            if (!pointerDepth && value == 1 && usageCount && (usages[0] == (PAGE_DESKTOP << 16 | USAGE_MOUSE) || usages[0] == (PAGE_DESKTOP << 16 | USAGE_POINTER))) pointerDepth = depth;
            break;
        case 0xC0:
            if (depth == pointerDepth) pointerDepth = 0;
            if (depth) depth--;
            break;
        case 0x80: {                // something the device reports
            uint32_t bit = bits[globals.report], isConstant = value & 1, isRelative = value >> 2 & 1;
            if (globals.bitCount > 32 || globals.count > 0xFFFF || bit + globals.bitCount * globals.count > 0xFFFF) return 0;     // a trackpad has one of 1387 bytes
            bits[globals.report] = (uint16_t)(bit + globals.bitCount * globals.count);
            if (!pointerDepth || isConstant) break;
            if (globals.page == PAGE_BUTTONS) {
                if (globals.bitCount == 1) noteField(&mouse->buttons, &globals, bit, globals.count < BUTTON_LIMIT ? globals.count : BUTTON_LIMIT, 0);
                break;
            }
            for (uint32_t index = 0; index < globals.count; index++, bit += globals.bitCount) {
                uint32_t usage = usageCount ? usages[index < usageCount ? index : usageCount - 1] : firstUsage + index;
                if (usage == (PAGE_DESKTOP << 16 | USAGE_X)) noteField(&mouse->x, &globals, bit, globals.bitCount, (int)isRelative);
                if (usage == (PAGE_DESKTOP << 16 | USAGE_Y)) noteField(&mouse->y, &globals, bit, globals.bitCount, (int)isRelative);
                if (usage == (PAGE_DESKTOP << 16 | USAGE_WHEEL)) noteField(&mouse->wheel, &globals, bit, globals.bitCount, (int)isRelative);
            }
            break;
        }
        default: break;
        }
        if ((head & 0x0C) != 0x04 && (head & 0x0C) != 0x08) { usageCount = 0; firstUsage = 0; }     // usages are for one item
    }
    return mouse->x.bitCount && mouse->y.bitCount;
}

// MARK: - The reports

static int hasField(const Mouse *mouse, const Field *field, const uint8_t *report, uint32_t byteCount) {
    return field->bitCount && field->bit + field->bitCount <= byteCount * 8 && (!mouse->hasReportNumbers || report[0] == field->report);
}

static int32_t fieldValue(const Field *field, const uint8_t *report) {
    uint32_t value = 0;
    for (uint32_t index = 0; index < field->bitCount; index++) value |= (uint32_t)(report[(field->bit + index) / 8] >> (field->bit + index) % 8 & 1) << index;
    if (field->smallest < 0 && field->bitCount < 32 && value >> (field->bitCount - 1)) value |= ~0u << field->bitCount;
    return (int32_t)value;
}

static int moved(const Field *field, int32_t value, int position, int size, int scale) {
    int64_t next = value;
    if (field->isRelative) next = (int64_t)position + (int64_t)value * scale;
    else if (field->largest > field->smallest) next = ((int64_t)value - field->smallest) * (size - 1) / ((int64_t)field->largest - field->smallest);
    return next < 0 ? 0 : next >= size ? size - 1 : (int)next;
}

// MARK: - Fingers

static int32_t signedBits(uint32_t value, uint32_t start, uint32_t count) { return (int32_t)(value << (32 - start - count)) >> (32 - count); }
static int sizeOf(int value) { return value < 0 ? -value : value; }

// Whole points for a way on the trackpad; the faster, the more.
static int pointsOf(int way, int pace, int *rest) {
    int speed = SLOWEST + pace / 2;
    *rest += way * (speed < FASTEST ? speed : FASTEST);
    int points = *rest / 256;
    *rest -= points * 256;
    return points;
}

static void scrollPoints(int points, int *restLines) {
    *restLines += points;
    int lines = *restLines / POINTS_PER_LINE;
    *restLines -= lines * POINTS_PER_LINE;
    if (points) addInputEvent(X51InputScrolled, (uint32_t)points & 0xFFFF, (uint32_t)lines);
}

static void noteMove(Mouse *mouse, int way) {
    if (mouse->moveCount == MOVE_LIMIT) memmove(mouse->moves, mouse->moves + 1, --mouse->moveCount * sizeof *mouse->moves);
    mouse->moves[mouse->moveCount++] = (Move){ uptimeMilliseconds(), way };
}

// Of one finger, in 256ths of a step a millisecond.
static int scrollSpeed(const Mouse *mouse) {
    if (mouse->moveCount < 2) return 0;
    uint32_t last = mouse->moves[mouse->moveCount - 1].time, elapsed = 0;
    int way = 0;
    for (uint32_t index = mouse->moveCount - 1; index > 0 && last - mouse->moves[index - 1].time <= SPEED_MILLISECONDS; index--) {
        way += mouse->moves[index].way;
        elapsed = last - mouse->moves[index - 1].time;
    }
    return way * 128 / (int)(elapsed > SPEED_SHORTEST ? elapsed : SPEED_SHORTEST);
}

static int scrollGain(int speed) {
    int gain = SCROLL_SLOWEST + sizeOf(speed) * SCROLL_GAIN / 256;
    return gain < SCROLL_FASTEST ? gain : SCROLL_FASTEST;
}

// The fingers have left: the page goes on as fast as it went, and slows down.
static void startCoasting(const Mouse *mouse) {
    if (!mouse->moveCount || uptimeMilliseconds() - mouse->moves[mouse->moveCount - 1].time > COAST_PAUSE) return;
    int speed = scrollSpeed(mouse);
    speed *= scrollGain(speed);
    if (sizeOf(speed) < COAST_LEAST) return;
    coast.speed = speed > COAST_FASTEST ? COAST_FASTEST : speed < -COAST_FASTEST ? -COAST_FASTEST : speed;
    coast.rest = 0;
    coast.restLines = mouse->restLines;
    coast.time = uptimeMilliseconds();
}

int coastScrolling(void) {
    if (!coast.speed) return 0;
    uint32_t now = uptimeMilliseconds(), elapsed = now - coast.time;
    int64_t way = coast.rest;
    coast.time = now;
    for (; elapsed && coast.speed; elapsed--) {
        way += coast.speed;
        coast.speed -= coast.speed / COAST_SLOWS;
        if (sizeOf(coast.speed) < COAST_END) coast.speed = 0;
    }
    int points = (int)(way / 65536);
    coast.rest = (int)(way - (int64_t)points * 65536);
    scrollPoints(points, &coast.restLines);
    return coast.speed != 0;
}

static void startFingers(Mouse *mouse) {
    for (uint32_t index = 0; index < mouse->fingerCount; index++) {
        mouse->fingers[index].startX = mouse->fingers[index].x;
        mouse->fingers[index].startY = mouse->fingers[index].y;
    }
}

// Fingers that go together scroll; one that goes while the others rest points.
static void decideUse(Mouse *mouse) {
    int farthest = 0, second = 0, number = 0;
    for (uint32_t index = 0; index < mouse->fingerCount; index++) {
        const Finger *finger = &mouse->fingers[index];
        int way = sizeOf(finger->x - finger->startX) + sizeOf(finger->y - finger->startY);
        if (way > farthest) { second = farthest; farthest = way; number = finger->number; }
        else if (way > second) second = way;
    }
    int isTogether = second * 2 >= farthest;
    if (farthest < (mouse->use != FingersUndecided ? CHANGE_WAY : isTogether ? SCROLL_START : POINT_START)) return;
    mouse->use = isTogether ? FingersScroll : FingersPoint;
    mouse->leader = number;
    startFingers(mouse);
}

// One finger moves the pointer, also beside a thumb that rests or holds the button; two scroll, and the page goes with them.
static void takeFingers(Mouse *mouse, const uint8_t *report, uint32_t byteCount, int *x, int *y, int scale) {
    Finger fingers[FINGER_LIMIT];
    uint32_t count = 0, known = 0;
    int wayX = 0, wayY = 0, leaderX = 0, leaderY = 0, sumY = 0, hasLeader = 0, isPressed = report[1] & 1;
    for (const uint8_t *next = report + FINGERS_START; next + FINGER_BYTES <= report + byteCount && count < FINGER_LIMIT; next += FINGER_BYTES) {
        uint32_t places = next[0] | (uint32_t)next[1] << 8 | (uint32_t)next[2] << 16 | (uint32_t)next[3] << 24;
        if (places >> 30 != 2) continue;            // it is only coming or going
        Finger finger = { next[8] & 15, signedBits(places, 0, 13), -signedBits(places, 13, 13), 0, 0 };     // up is more there
        for (uint32_t index = 0; index < mouse->fingerCount; index++) {
            const Finger *before = &mouse->fingers[index];
            if (before->number != finger.number) continue;
            int x = finger.x - before->x, y = finger.y - before->y;
            finger.startX = before->startX;
            finger.startY = before->startY;
            if (sizeOf(x) + sizeOf(y) > sizeOf(wayX) + sizeOf(wayY)) { wayX = x; wayY = y; }
            if (finger.number == mouse->leader) { leaderX = x; leaderY = y; hasLeader = 1; }
            sumY += y;
            known++;
        }
        fingers[count++] = finger;
    }
    int hasChanged = known != count || count != mouse->fingerCount;
    if (known < count || isPressed || (count && uptimeMilliseconds() - mouse->scrollTime >= REST_AFTER_SCROLLING)) coast.speed = 0;      // whoever touches it holds the page
    if (mouse->use == FingersScroll && mouse->fingerCount == 2 && count < 2 && known == count && !isPressed) startCoasting(mouse);
    if (hasChanged) mouse->moveCount = 0;
    memcpy(mouse->fingers, fingers, count * sizeof *fingers);
    mouse->fingerCount = count;
    if (count == 0) mouse->restX = mouse->restY = mouse->restPoints = mouse->restLines = 0;
    if (hasChanged) {       // a thumb that comes or goes does not stop the finger that points
        if (mouse->use != FingersPoint || !hasLeader) mouse->use = FingersUndecided;
        startFingers(mouse);
    }
    if (count == 0 || (known != count && mouse->use != FingersPoint)) return;      // one has just come
    decideUse(mouse);

    if (mouse->use == FingersPoint) mouse->restPoints = mouse->restLines = 0;
    else if (count == 2 && !isPressed) {
        // The faster, the farther. The sum is kept until division, so that nothing of a small step is lost.
        noteMove(mouse, -sumY);
        mouse->restPoints -= sumY * scrollGain(scrollSpeed(mouse));
        if (mouse->use == FingersUndecided) return;
        int points = mouse->restPoints / (2 * 256);
        mouse->restPoints -= points * (2 * 256);
        mouse->scrollTime = uptimeMilliseconds();
        scrollPoints(points, &mouse->restLines);
        return;
    } else if (count > 2) return;
    if (mouse->scrollTime && uptimeMilliseconds() - mouse->scrollTime < REST_AFTER_SCROLLING) return;
    if (mouse->use == FingersPoint && hasLeader && !isPressed) { wayX = leaderX; wayY = leaderY; }     // not the thumb's trembling
    int pace = sizeOf(wayX) > sizeOf(wayY) ? sizeOf(wayX) : sizeOf(wayY);
    *x += pointsOf(wayX, pace, &mouse->restX) * scale;
    *y += pointsOf(wayY, pace, &mouse->restY) * scale;
}

static int within(int position, int size) { return position < 0 ? 0 : position >= size ? size - 1 : position; }

static void takeMovement(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    Mouse *mouse = reader->state;
    struct X51DisplaySizes sizes;
    memset(&sizes, 0, sizeof sizes);
    uint32_t shown = readDisplaySizes(&sizes);
    int width = sizes.count ? (int)sizes.sizes[shown].width : SIZE_WITHOUT_DISPLAY_X, height = sizes.count ? (int)sizes.sizes[shown].height : SIZE_WITHOUT_DISPLAY_Y;
    int scale = sizes.count ? (int)sizes.sizes[shown].scale : 1, left = 0, top = 0;
#ifdef APPLE_SILICON
    struct X51DisplayInformation part;
    uint32_t partLeft, partTop;
    if (readMainPart(&part, &partLeft, &partTop)) { left = (int)partLeft; top = (int)partTop; width = (int)part.width; height = (int)part.height; scale = (int)part.scale; }
#endif
    if (pointerX < 0) { pointerX = left + width / 2; pointerY = top + height / 2; }      // where the window server puts it
    else if (scale != pointerScale) { pointerX = pointerX / pointerScale * scale; pointerY = pointerY / pointerScale * scale; }     // and leaves it
    pointerScale = scale;
    if (sizes.count) readPointerRoom(&width, &height);
    if (byteCount == 0) return;
    if (mouse->hasFingers) {
        int isRest = mouse->isContinued;
        mouse->isContinued = byteCount == reader->packetSize;
        if (isRest) return;
    }

    int x = pointerX, y = pointerY;
    if (mouse->hasFingers && report[0] == FINGERS_REPORT && byteCount >= FINGERS_START) {
        takeFingers(mouse, report, byteCount, &x, &y, scale);
        x = within(x, width);
        y = within(y, height);
    } else {
        if (hasField(mouse, &mouse->x, report, byteCount)) x = moved(&mouse->x, fieldValue(&mouse->x, report), x, width, scale);
        if (hasField(mouse, &mouse->y, report, byteCount)) y = moved(&mouse->y, fieldValue(&mouse->y, report), y, height, scale);
    }
#ifdef APPLE_SILICON
    keepPointerInSight(&x, &y);
#endif
    int hasMoved = x != pointerX || y != pointerY;
    pointerX = x;
    pointerY = y;
    uint32_t place = (uint32_t)x << 16 | (uint32_t)y;
    if (hasMoved) addInputEvent(X51InputPointerMoved, 0, place);
    if (hasField(mouse, &mouse->buttons, report, byteCount)) {
        uint32_t pressed = (uint32_t)fieldValue(&mouse->buttons, report), changed = pressed ^ mouse->pressed;
        mouse->pressed = pressed;
        if (changed) coast.speed = 0;
        for (uint32_t button = 0; button < BUTTON_LIMIT; button++) {
            if (changed >> button & 1) addInputEvent(pressed >> button & 1 ? X51InputButtonDown : X51InputButtonUp, button | heldModifiers() << 8, place);
        }
    }
    int32_t notches = hasField(mouse, &mouse->wheel, report, byteCount) ? fieldValue(&mouse->wheel, report) : 0;       // away from the user is up
    if (mouse->x.isRelative && mouse->y.isRelative && !mouse->hasFingers) { // for a game it is a trackball, or a spinner that only knows one way
        movePointerController(&mouse->controllerPlace, hasField(mouse, &mouse->x, report, byteCount) ? fieldValue(&mouse->x, report) : 0, hasField(mouse, &mouse->y, report, byteCount) ? fieldValue(&mouse->y, report) : 0, notches, mouse->pressed);
    }
    if (notches) {
        coast.speed = 0;
        addInputEvent(X51InputScrolled, 0, (uint32_t)(-notches * LINES_PER_NOTCH));
    }
}

static void tendMouse(UsbReader *reader) {
    Mouse *mouse = reader->state;
#ifdef APPLE_SILICON
    if (mouse->pairsByCable && mouse->cableStatus != 1 && (int32_t)(uptimeMilliseconds() - mouse->cableTime) >= 0) {
        int status = pairBluetoothCable(reader->device);
        if (status < 0 && status != mouse->cableStatus) kernelPrint("Bluetooth: trackpad cable pairing: error %d\n", -status);
        mouse->cableStatus = status;
        mouse->cableTime = uptimeMilliseconds() + (status < 0 ? 5000 : 1000);
    }
#endif
    if (!mouse->controllerPlace || mouse->isNamed) return;
    mouse->isNamed = 1;
    nameController(reader, mouse->controllerPlace);
}

static void leaveMouse(UsbReader *reader) {
    Mouse *mouse = reader->state;
#ifdef APPLE_SILICON
    if (mouse->pairsByCable) leaveBluetoothCable(reader->device);
#endif
    leaveController(mouse->controllerPlace);
    for (uint32_t button = 0; button < BUTTON_LIMIT; button++) {
        if (mouse->pressed >> button & 1) addInputEvent(X51InputButtonUp, button | heldModifiers() << 8, (uint32_t)pointerX << 16 | (uint32_t)pointerY);
    }
}

// Has a trackpad of Apple's tell its fingers. One that refuses stays the mouse it is.
static void askForFingers(UsbReader *reader, Mouse *mouse) {
    uint8_t text[18], setting[2] = { FINGERS_REPORT, 1 };
    if (askUsbDevice(reader->device, USB_REQUEST(0x80, 6), 0x0100, 0, text, sizeof text) < 0) return;
    uint32_t maker = text[8] | (uint32_t)text[9] << 8, model = text[10] | (uint32_t)text[11] << 8;
#ifdef APPLE_SILICON
    mouse->pairsByCable = maker == MAKER_APPLE && model == TRACKPAD_LIGHTNING && reader->interfaceNumber == 0;
#endif
    if (mouse->hasReportNumbers && maker == MAKER_APPLE && (model == TRACKPAD_LIGHTNING || model == TRACKPAD_USB_C)) {
        mouse->hasFingers = askUsbDevice(reader->device, USB_REQUEST(0x21, 9), 0x0300 | FINGERS_REPORT, reader->interfaceNumber, setting, sizeof setting) == 0;
    }
    tellUsb("USB: pointer %04x:%04x, interface %u, %s\n", (unsigned)maker, (unsigned)model, (unsigned)reader->interfaceNumber, mouse->hasFingers ? "tells its fingers" : mouse->wheel.bitCount ? "with a wheel" : "without a wheel");
}

int openMouse(UsbReader *reader, uint32_t subclass, uint32_t protocol, uint32_t descriptionLength) {
    Mouse *mouse = kernelAllocate(sizeof *mouse);
    uint8_t *description = kernelAllocate(DESCRIPTION_LIMIT);
    int isSimple = subclass == 1 && protocol == 2, status = -X51ErrorOutOfMemory;
    if (!mouse || !description) goto finished;
    if (descriptionLength > DESCRIPTION_LIMIT) descriptionLength = DESCRIPTION_LIMIT;
    status = askUsbDevice(reader->device, USB_REQUEST(0x81, 6), 0x2200, reader->interfaceNumber, description, descriptionLength);
    if (status == 0 && !readDescription(mouse, description, descriptionLength)) status = -X51ErrorNotSupported;
    if (status == 0 && isSimple) askUsbDevice(reader->device, USB_REQUEST(0x21, 11), 1, reader->interfaceNumber, NULL, 0);     // as described
    if (status < 0 && isSimple) {   // the form every mouse has: buttons, x, y
        memset(mouse, 0, sizeof *mouse);
        mouse->buttons = (Field){ 0, 3, 0, 1, 0, 0 };
        mouse->x = (Field){ 8, 8, -127, 127, 0, 1 };
        mouse->y = (Field){ 16, 8, -127, 127, 0, 1 };
        status = askUsbDevice(reader->device, USB_REQUEST(0x21, 11), 0, reader->interfaceNumber, NULL, 0);
    }
    if (status == 0) {
        askUsbDevice(reader->device, USB_REQUEST(0x21, 10), 0, reader->interfaceNumber, NULL, 0);  // only when something changes
        askForFingers(reader, mouse);
        reader->state = mouse;
        reader->stateSize = sizeof *mouse;
        reader->take = takeMovement;
        reader->tend = tendMouse;
        reader->leave = leaveMouse;
    }
finished:
    if (description) kernelRelease(description, DESCRIPTION_LIMIT);
    if (status < 0 && mouse) kernelRelease(mouse, sizeof *mouse);
    return status;
}

// MARK: - Apple's mice without a wire: a finger that goes over them scrolls

static void scrollByTouch(Mouse *mouse, const uint8_t *touches, uint32_t byteCount) {
    Finger fingers[FINGER_LIMIT];
    uint32_t count = 0;
    int way = 0, farthest = 0;
    for (const uint8_t *next = touches; next + TOUCH_BYTES <= touches + byteCount && count < FINGER_LIMIT; next += TOUCH_BYTES) {
        uint32_t places = next[0] | (uint32_t)next[1] << 8 | (uint32_t)next[2] << 16, state = next[7] & 0xF0;
        if (state != TOUCH_COMES && state != TOUCH_GOES_ON) continue;
        Finger finger = { (next[6] << 2 | next[5] >> 6) & 15, signedBits(places, 0, 12), -signedBits(places, 12, 12), 0, 0 };
        finger.startY = finger.y;
        for (uint32_t index = 0; index < mouse->fingerCount; index++) {
            const Finger *before = &mouse->fingers[index];
            if (before->number != finger.number) continue;
            finger.startY = before->startY;
            if (sizeOf(finger.y - before->y) > sizeOf(way)) way = finger.y - before->y;
            if (sizeOf(finger.y - finger.startY) > farthest) farthest = sizeOf(finger.y - finger.startY);
        }
        fingers[count++] = finger;
    }
    memcpy(mouse->fingers, fingers, count * sizeof *fingers);
    mouse->fingerCount = count;
    if (!count) { mouse->use = FingersUndecided; mouse->restPoints = mouse->restLines = 0; return; }
    if (mouse->use != FingersScroll) {
        if (farthest < TOUCH_START) return;
        mouse->use = FingersScroll;
    }
    mouse->restPoints -= way;
    int points = mouse->restPoints / TOUCH_UNITS_PER_POINT;
    mouse->restPoints -= points * TOUCH_UNITS_PER_POINT;
    if (!points) return;
    mouse->restLines += points;
    int lines = mouse->restLines / POINTS_PER_LINE;
    mouse->restLines -= lines * POINTS_PER_LINE;
    addInputEvent(X51InputScrolled, (uint32_t)points & 0xFFFF, (uint32_t)lines);
}

// Both kinds of report become one with the buttons in the first byte and the way in the last four.
static void takeWirelessMovement(UsbReader *reader, const uint8_t *report, uint32_t byteCount) {
    uint8_t plain[6] = { 0 };
    uint32_t head;
    if (report && byteCount >= 4 && report[0] == 0x31) {     // the Lightning trackpad: the same fingers, a shorter head
        if ((byteCount - 4) % FINGER_BYTES) return;
        uint8_t fingers[FINGERS_START + FINGER_LIMIT * FINGER_BYTES] = { FINGERS_REPORT };
        uint32_t count = (byteCount - 4) / FINGER_BYTES;
        if (count > FINGER_LIMIT) count = FINGER_LIMIT;
        fingers[1] = report[1];
        memcpy(fingers + FINGERS_START, report + 4, count * FINGER_BYTES);
        Mouse *mouse = reader->state;
        mouse->hasFingers = mouse->hasReportNumbers = 1;
        mouse->buttons = (Field){ 8, 1, 0, 1, FINGERS_REPORT, 0 };
        mouse->x = mouse->y = (Field){ 0 };
        takeMovement(reader, fingers, FINGERS_START + count * FINGER_BYTES);
        return;
    }
    if (byteCount >= MAGIC_MOUSE_2_HEAD && report[0] == MAGIC_MOUSE_2_REPORT) {
        head = MAGIC_MOUSE_2_HEAD;
        plain[0] = report[1] & 3;
        memcpy(plain + 2, report + 2, 4);
    } else if (byteCount >= MAGIC_MOUSE_HEAD && report[0] == MAGIC_MOUSE_REPORT) {
        head = MAGIC_MOUSE_HEAD;
        int32_t x = signedBits(report[1] | (report[3] >> 2 & 3u) << 8, 0, 10), y = signedBits(report[2] | (report[3] >> 4 & 3u) << 8, 0, 10);
        plain[0] = report[3] & 3;
        plain[2] = (uint8_t)x; plain[3] = (uint8_t)(x >> 8);
        plain[4] = (uint8_t)y; plain[5] = (uint8_t)(y >> 8);
    } else return;
    takeMovement(reader, plain, sizeof plain);
    scrollByTouch(reader->state, report + head, byteCount - head);
}

int openWirelessMouse(UsbReader *reader) {
    Mouse *mouse = kernelAllocate(reader->stateSize = sizeof *mouse);
    if (!mouse) return -X51ErrorOutOfMemory;
    mouse->buttons = (Field){ 0, 2, 0, 1, 0, 0 };
    mouse->x = (Field){ 16, 16, -32768, 32767, 0, 1 };
    mouse->y = (Field){ 32, 16, -32768, 32767, 0, 1 };
    reader->state = mouse;
    reader->take = takeWirelessMovement;
    reader->leave = leaveMouse;
    return 0;
}
