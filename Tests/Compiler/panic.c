// A driver that stops X51 when it is read: it uses an address where there is nothing.
#include "Driver.h"
static int readIt(void *context, DeviceRequest *request) { (void)context; (void)request; return *(volatile int *)deviceMemory(0x1000); }
static const DeviceCalls calls = { .read = readIt };
int startDriver(void) { return publishDevice("panic", 0600, &calls, NULL); }
