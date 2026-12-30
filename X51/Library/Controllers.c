// Game controllers, for programs that play.
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"

#define LEANING 12000               // of 32767: a stick that is let go is somewhere near the middle

int x51ReadControllers(struct X51Controller *controllers, int capacity) {
    static int device = -1;
    struct X51Controller all[X51_CONTROLLER_LIMIT];
    if (device < 0) device = open("/dev/controllers", O_RDONLY | O_CLOEXEC);
    if (device < 0 || read(device, all, sizeof all) != sizeof all) return -1;
    if (capacity > X51_CONTROLLER_LIMIT) capacity = X51_CONTROLLER_LIMIT;
    memcpy(controllers, all, (size_t)capacity * sizeof *controllers);
    return capacity;
}

int x51RumbleController(uint32_t number, uint32_t low, uint32_t high, uint32_t milliseconds) {
    static int device = -1;
    const struct X51Rumble rumble = { number, low, high, milliseconds };
    if (device < 0) device = open("/dev/controllers", O_WRONLY | O_CLOEXEC);
    return device >= 0 && write(device, &rumble, sizeof rumble) == sizeof rumble ? 0 : -1;
}

uint32_t x51ControllerDirections(const struct X51Controller *controller) {
    int32_t x = controller->axes[X51AxisLeftX], y = controller->axes[X51AxisLeftY], wide = x < 0 ? -x : x, high = y < 0 ? -y : y;
    uint32_t held = controller->buttons & 15u << X51ButtonUp;
    // Only what is more than half of the other counts, so that a stick has eight ways and not mostly the four between them.
    if (wide > LEANING && wide * 2 > high) held |= 1u << (x < 0 ? X51ButtonLeft : X51ButtonRight);
    if (high > LEANING && high * 2 > wide) held |= 1u << (y < 0 ? X51ButtonUp : X51ButtonDown);
    return held;
}
