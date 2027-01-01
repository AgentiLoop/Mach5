// Bluetooth: what the way to the chip, BluetoothRings.c, and what is said over it, Bluetooth.c, know of each other.
#ifndef X51_BLUETOOTH_H
#define X51_BLUETOOTH_H

#include "Peripherals.h"

#define BLUETOOTH_COMMAND_BYTES 258u        // the longest: two bytes that say which, one how long, and the rest
#define BLUETOOTH_DATA_BYTES    1028u       // with its head of four

int startBluetoothRings(void);              // the chip begins anew and is given its program. 0 or an error. Sleeps
int sendToBluetooth(int isData, const uint8_t *bytes, uint32_t length);     // 0, or an error: it takes no more now
int takeFromBluetooth(void);                // how many there were, each handed to one of the two below
const char *bluetoothTrouble(void);         // why it has to be started again; NULL: it does not
int openBluetoothFile(const char *kind, Location *location, uint32_t *length);     // of those for this board and this chip

// Bluetooth.c
void takeBluetoothEvent(const uint8_t *event, uint32_t length);
void takeBluetoothData(const uint8_t *data, uint32_t length);

static inline uint32_t readNumber(const uint8_t *from, uint32_t byteCount) {
    uint32_t value = 0;
    for (uint32_t index = 0; index < byteCount; index++) value |= (uint32_t)from[index] << 8 * index;
    return value;
}
static inline void writeNumber(uint8_t *to, uint32_t byteCount, uint32_t value) {
    for (uint32_t index = 0; index < byteCount; index++) to[index] = (uint8_t)(value >> 8 * index);
}

#endif
