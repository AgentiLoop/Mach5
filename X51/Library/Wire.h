// Reading and writing a stream that is open nonblocking. Only for the library itself.
#ifndef X51_WIRE_H
#define X51_WIRE_H
#include <stddef.h>
#include <stdint.h>
int waitForConnection(int connection, uint32_t wanted, int patience);      // 0, or an error, which may be that of the connection
int sendToConnection(int connection, const void *memory, size_t count, int patience);      // all of it: 0, or an error
int receiveFromConnection(int connection, void *memory, size_t capacity, int patience);    // how much, 0 at the end, or an error
#endif
