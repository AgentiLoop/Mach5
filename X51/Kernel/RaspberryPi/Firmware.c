// Questions to the firmware, which goes on running on a processor of its own. A message is a list
// of tags in memory; the answers come back in the same places.
#include "Peripherals.h"

#define ANSWERED                0x80000000u
#define PATIENCE_MILLISECONDS   1000u

#ifdef MAILBOX_ADDRESS
#define MAILBOX_READ            (MAILBOX_ADDRESS + 0x00)
#define MAILBOX_READ_STATUS     (MAILBOX_ADDRESS + 0x18)
#define MAILBOX_WRITE           (MAILBOX_ADDRESS + 0x20)
#define MAILBOX_WRITE_STATUS    (MAILBOX_ADDRESS + 0x38)
#define STATUS_FULL             0x80000000u
#define STATUS_EMPTY            0x40000000u
#define CHANNEL_TAGS            8u

// The firmware does not see the processor's cache.
static void settle(const uint32_t *message) {
    for (uint32_t offset = 0; offset < PAGE_SIZE; offset += 16) __asm__ volatile("dc civac, %0" :: "r"((uintptr_t)message + offset) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

int askFirmware(uint32_t *message) {
    uint32_t letter = (uint32_t)physicalAddress(message) | CHANNEL_TAGS;
    uint64_t limit = readTimeBase() + (uint64_t)PATIENCE_MILLISECONDS * (timeBaseFrequency() / 1000);
    settle(message);
    while (readDevice(MAILBOX_WRITE_STATUS) & STATUS_FULL) if (readTimeBase() > limit) return -X51ErrorDevice;
    writeDevice(MAILBOX_WRITE, letter);
    for (;;) {
        while (readDevice(MAILBOX_READ_STATUS) & STATUS_EMPTY) if (readTimeBase() > limit) return -X51ErrorDevice;
        if (readDevice(MAILBOX_READ) == letter) break;
    }
    settle(message);
    return message[1] == ANSWERED ? 0 : -X51ErrorDevice;
}
#else
// The test bench has no firmware: this answers for one, with a frame buffer in memory nobody else
// uses, where QEMU's monitor can read it.
int askFirmware(uint32_t *message) {
    enum { Address = 0x30000000, Width = 1280, Height = 800 };
    for (uint32_t *tag = message + 2; tag[0]; tag += 3 + tag[1] / 4) {
        switch (tag[0]) {
        case 0x00010005: tag[4] = Address; break;                               // memory
        case 0x00040003: tag[3] = Width; tag[4] = Height; break;                // the monitor's size
        case 0x00040001: tag[3] = Address; tag[4] = Width * Height * 4; break;  // the frame buffer
        case 0x00040008: tag[3] = Width * 4; break;                             // a row
        default: break;
        }
    }
    return 0;
}
#endif

int askBoardFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount) {
    if (valueCount == 0 || valueCount > 256) return -X51ErrorInvalid;
#if RASPBERRY_PI == 5
    if (answerForGlass(tag, values, valueCount)) return 0;
#endif
    uint32_t *message = allocatePage();
    if (!message) return -X51ErrorOutOfMemory;
    uint32_t place = addTag(message, tag, valueCount, 0, 0);
    memcpy(message + place, values, valueCount * 4);
    int status = askFirmware(message);
    // Each tag says whether it was understood, and how long its answer is.
    if (status == 0 && message[place - 1] <= ANSWERED) status = -X51ErrorNotSupported;
    if (status == 0) memcpy(values, message + place, valueCount * 4);
    releasePage(message);
    return status;
}

uint32_t addTag(uint32_t *message, uint32_t tag, uint32_t valueCount, uint32_t first, uint32_t second) {
    uint32_t end = message[0] ? message[0] / 4 - 1 : 2, place = end + 3;
    message[1] = 0;
    message[end] = tag;
    message[end + 1] = valueCount * 4;
    message[end + 2] = 0;
    for (uint32_t index = 0; index < valueCount; index++) message[place + index] = index == 0 ? first : index == 1 ? second : 0;
    message[place + valueCount] = 0;        // no more tags
    message[0] = (place + valueCount + 1) * 4;
    return place;
}
