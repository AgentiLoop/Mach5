// The smallest driver worth having: /dev/note keeps a line until the next one. It needs no device,
// so it works on every computer with cc. In a Terminal:
//   cd /Home; cp /System/Examples/note.c .; cc -driver note.c; driver load note.driver
//   echo remember this > /dev/note; cat /dev/note; driver remove note
// All that a driver can use is in /System/Compiler/Headers/Driver.h. The drivers for the Raspberry
// Pi, with registers and tasks, are in /System/Sources/Drivers.
#include "Driver.h"

static char note[256];

static int readNote(void *context, DeviceRequest *request) { return answerText(request, note); }

static int writeNote(void *context, DeviceRequest *request) {
    if (request->byteCount >= sizeof note) return -X51ErrorInvalid;
    memcpy(note, request->bytes, request->byteCount);
    note[request->byteCount] = 0;
    return (int)request->byteCount;
}

static const DeviceCalls calls = { .read = readNote, .write = writeNote };

int startDriver(void) { return publishDevice("note", 0666, &calls, NULL); }
