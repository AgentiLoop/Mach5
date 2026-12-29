// What programs call in Sega's ROM, done here instead: none of that ROM is needed, or in here. And the flash memory with the settings.
#ifndef ROM_H
#define ROM_H

#include "Dreamcast.h"

#define ROM_CALLS 0x18000000u           // where nothing is on the board: what is written there calls one of these
#define ROM_FLASH (128u << 10)

void romMakeFlash(uint8_t *flash);
void romPutCalls(Dreamcast *machine);           // into the memory, for a program that starts
void romCall(Dreamcast *machine, uint32_t which);
#endif
