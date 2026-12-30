#ifndef X51_CONTROLLERS_H
#define X51_CONTROLLERS_H

#include <stdint.h>

// Game controllers. A read of /dev/controllers gives X51_CONTROLLER_LIMIT of these, as they are now, and never waits; the kind of
// a place where none is plugged in is 0. What turns or rolls has no place but a way: `turned` only grows and shrinks, going round at 32
// bits, so whoever reads takes the difference to the last time, and nothing gets lost.
#define X51_CONTROLLER_LIMIT 8
enum X51ControllerKind {
    X51ControllerPad = 1,       // two sticks, and buttons where the thumbs are
    X51ControllerStick = 2,     // a lever and buttons, as in an arcade
    X51ControllerPointer = 3    // a trackball, a spinner or a mouse: it has only `turned` and buttons, from X51ButtonSouth on in its own order
};
// Buttons by their place, as each maker calls them something else. A bit for each in `buttons`; what else there is follows after the last.
enum X51ControllerButton {
    X51ButtonSouth, X51ButtonEast, X51ButtonWest, X51ButtonNorth, X51ButtonLeftShoulder, X51ButtonRightShoulder, X51ButtonLeftTrigger, X51ButtonRightTrigger,
    X51ButtonSelect, X51ButtonStart, X51ButtonLeftStick, X51ButtonRightStick, X51ButtonUp, X51ButtonDown, X51ButtonLeft, X51ButtonRight, X51ButtonGuide, X51ButtonTouch, X51ButtonMore
};
enum X51ControllerAxis { X51AxisLeftX, X51AxisLeftY, X51AxisRightX, X51AxisRightY, X51AxisLeftTrigger, X51AxisRightTrigger, X51AxisCount };
struct X51Controller {
    uint32_t kind, number;      // number: another each time one is plugged in
    uint32_t maker, model;      // its USB numbers, or 0
    uint32_t buttons;
    int32_t axes[X51AxisCount]; // -32767 to 32767, down and to the right is more; triggers from 0. At rest a stick is only nearly at 0
    int32_t turned[3];          // to the right, down, and a wheel or a dial
    char name[36];              // in UTF-8, with a 0 at the end
};
// Written to /dev/controllers: the motors of one run so strongly for so long, in place of what they did before. All of them stop when whoever
// wrote closes it, also by ending. One that has no motors does nothing.
#define X51_LONGEST_RUMBLE 10000u       // milliseconds
struct X51Rumble { uint32_t number, low, high, milliseconds; };     // number: X51Controller's, or 0 for all; low, high: of the heavy and of the light motor, 0 to 65535

#endif
