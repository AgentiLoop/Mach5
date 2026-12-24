// The console on the display (Messages.c).
#ifndef MACH5_MESSAGES_H
#define MACH5_MESSAGES_H

#include <stdint.h>

void showMessage(uint8_t byte);     // what the serial console gets, for the display: there now, or the next time
void prepareMessages(void);         // once there is memory: makes the picture they are drawn in
void startMessages(void);           // on the display, with what was said before; the keyboard types at the console
void stopMessages(void);            // another picture is on the display

#endif
