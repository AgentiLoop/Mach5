// What the kernel, its loadable drivers and cc agree on. Drivers include Driver.h, not this.
#ifndef X51_DRIVER_KERNEL_H
#define X51_DRIVER_KERNEL_H

#include <stdint.h>

// A .driver file: this head, the driver's code and data as they are in memory from its address 0
// on, and then the places in them, a word each, that hold an address and want the driver's own added.
#define X51_DRIVER_MARK 0x44313558u     // "X51D"
#define X51_DRIVER_VERSION 3u          // a kernel takes drivers up to its own; 2: allocateLarge, 3: holdShared
#define X51_LARGEST_DRIVER (4u << 20)
struct X51DriverFile {
    uint32_t mark, version;
    uint32_t fileBytes, memoryBytes;    // what is in the file, a multiple of 8; and with what begins as zeros
    uint32_t start, stop;               // startDriver and stopDriver; stop: 0 if there is none
    uint32_t kernelPlace;               // where the address of the DriverKernel goes
    uint32_t fixupCount;
};

// One read or write of a device in /dev, in the program that asked.
typedef struct {
    uint8_t *bytes;                     // to fill, or to take
    uint32_t byteCount;
    uint32_t *position;                 // 0 when the file was opened; the driver's to use
    int isNonblocking;
} DeviceRequest;

// How a device answers. The results are byte counts, 0 at the end, or errors; all may sleep but
// `ready`. Any but `read` and `write` may be missing, and those are errors then.
typedef struct {
    int (*read)(void *context, DeviceRequest *request);
    int (*write)(void *context, DeviceRequest *request);
    int (*ready)(void *context);        // X51_POLL_READ, X51_POLL_WRITE; missing: always both
    int (*open)(void *context);         // 0 or an error
    void (*close)(void *context);
} DeviceCalls;

// The kernel's functions for drivers; new ones only ever come at the end. Driver.h says what they do.
typedef struct {
    uint32_t version;
    const char *boardName;
    void (*print)(const char *format, ...);
    int (*formatText)(char *text, uint32_t capacity, const char *format, ...);
    void *(*allocate)(uint32_t byteCount);
    void (*release)(void *memory, uint32_t byteCount);
    void (*copyMemory)(void *destination, const void *source, uint32_t byteCount);
    void (*fillMemory)(void *memory, int value, uint32_t byteCount);
    uint32_t (*readRegister)(uint64_t address);
    void (*writeRegister)(uint64_t address, uint32_t value);
    int (*tryRegister)(uint64_t address, uint32_t *value);
    void *(*deviceMemory)(uint64_t address);
    uint64_t (*physicalAddress)(const void *memory);
    void (*settleMemory)(const void *memory, uint32_t byteCount);
    int (*askFirmware)(uint32_t tag, uint32_t *values, uint32_t valueCount);
    int (*handleInterrupt)(uint32_t number, void (*handler)(void *context), void *context);
    uint32_t (*uptimeMilliseconds)(void);
    uint64_t (*uptimeMicroseconds)(void);
    void (*waitMicroseconds)(uint32_t microseconds);
    void (*sleepMilliseconds)(uint32_t milliseconds);
    int (*sleepOn)(const void *channel, uint32_t milliseconds);
    void (*wake)(const void *channel);
    int (*startTask)(const char *name, void (*body)(void *context), void *context);
    int (*publishDevice)(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context);
    void (*addInput)(uint32_t kind, uint32_t code, uint32_t value);
    uint32_t (*clockSeconds)(void);
    void (*setClock)(uint32_t seconds);
    void *(*allocateLarge)(uint32_t byteCount);
    void *(*holdShared)(const void *memory, uint32_t byteCount);
    void (*releaseShared)(void *held);
} DriverKernel;

#endif
