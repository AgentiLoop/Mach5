// Keeps memory a program shares with it, and says what is in it when the program is long gone: once.
#include "Driver.h"

static char *held;

static int writeHolder(void *context, DeviceRequest *request) {
    uint32_t address;
    if (request->byteCount != 4 || held) return -X51ErrorInvalid;
    memcpy(&address, request->bytes, 4);
    held = holdShared((const void *)(uintptr_t)address, 100000);
    return held ? 4 : -X51ErrorBadAddress;
}

static int readHolder(void *context, DeviceRequest *request) {
    if (!held) return answerText(request, "holds nothing\n");
    int status = answerText(request, held + 99000);
    if (!status) { releaseShared(held); held = NULL; }      // all of it has been read
    return status;
}

static const DeviceCalls calls = { .read = readHolder, .write = writeHolder };

int startDriver(void) { return publishDevice("holder", 0666, &calls, NULL); }
