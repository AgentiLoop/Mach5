// Opt-in Pi 5 DDC snapshot: cc -driver hdmiedid.c; driver load hdmiedid.driver.
// /dev/hdmiedid0 and 1 contain binary EDID for edidtimings, captured once at load.
// Reads the base block and at most one extension; larger EDIDs fail, never truncate.
// DDC transactions write controller registers, not HDMI timing/clock/scanout registers.
// Hardware facts: raspberrypi/linux rpi-6.12.y i2c-brcmstb.c and bcm2712.dtsi.
#include "Driver.h"

typedef struct {
    uint8_t bytes[256];
    uint32_t length;
    int status;
} Capture;
static Capture captures[2];

static int transfer(uint64_t base, int reading, uint8_t *bytes, uint32_t count, uint32_t control) {
    writeRegister(base + 0x2c, 0);
    writeRegister(base, reading ? 0xa1 : 0xa0);
    writeRegister(base + 0x24, count);
    if (!reading) writeRegister(base + 4, bytes[0]); // EDID byte offset, not EEPROM data
    writeRegister(base + 0x28, (control & ~0x43u) | (reading ? 1u : 0u));
    writeRegister(base + 0x2c, 1);
    uint64_t start = uptimeMicroseconds();
    uint32_t status;
    do {
        status = readRegister(base + 0x2c);
        if (status & 2) break;
        waitMicroseconds(10);
    } while (uptimeMicroseconds() - start < 100000);
    int result = !(status & 2) ? -X51ErrorTimedOut : status & 4 ? -X51ErrorDevice : 0;
    if (!result && reading) for (uint32_t index = 0; index < count; index += 4) {
        uint32_t word = readRegister(base + 0x30 + index);
        for (uint32_t byte = 0; byte < 4 && index + byte < count; byte++) bytes[index + byte] = (uint8_t)(word >> (byte * 8));
    }
    writeRegister(base + 0x24, 0);
    writeRegister(base + 0x2c, 0);
    return result;
}

static int captureEdid(uint64_t base, Capture *capture) {
    // Save only the configuration/data registers we change; status is not restorable.
    static const uint32_t offsets[] = { 0, 4, 0x24, 0x28, 0x50 };
    uint32_t saved[5], status;
    capture->length = 0;
    if (!tryRegister(base + 0x2c, &status)) return -X51ErrorDevice;
    if (status & 1) return -X51ErrorBusy;
    for (uint32_t index = 0; index < 5; index++) if (!tryRegister(base + offsets[index], saved + index)) return -X51ErrorDevice;
    // Do not take a controller configured for an interrupt-driven owner.
    if (saved[3] & 0x40) return -X51ErrorBusy;
    writeRegister(base + 0x50, (saved[4] | 0x40u) & ~2u);
    int result = 0;
    uint32_t length = 128;
    for (uint32_t offset = 0; offset < length && !result; offset += 32) {
        uint8_t position = (uint8_t)offset;
        result = transfer(base, 0, &position, 1, saved[3]);
        if (!result) result = transfer(base, 1, capture->bytes + offset, 32, saved[3]);
        if (!result && offset % 128 == 96) {
            uint32_t sum = 0;
            for (uint32_t index = offset - 96; index <= offset + 31; index++) sum += capture->bytes[index];
            if (sum & 255) result = -X51ErrorDamaged;
            if (!result && offset == 96) {
                for (uint32_t index = 0; index < 8; index++) {
                    if (capture->bytes[index] != (index == 0 || index == 7 ? 0 : 255)) result = -X51ErrorDamaged;
                }
                if (!result && capture->bytes[126] > 1) result = -X51ErrorNotSupported;
                if (!result) length = 128u * (1u + capture->bytes[126]);
            }
        }
    }
    for (uint32_t index = 0; index < 5; index++) writeRegister(base + offsets[index], saved[index]);
    if (!result) capture->length = length;
    return result;
}

static int readCapture(void *context, DeviceRequest *request) {
    const Capture *capture = context;
    if (capture->status) return capture->status;
    uint32_t start = *request->position < capture->length ? *request->position : capture->length;
    uint32_t count = capture->length - start;
    if (count > request->byteCount) count = request->byteCount;
    memcpy(request->bytes, capture->bytes + start, count);
    *request->position += count;
    return (int)count;
}
static const DeviceCalls calls = { .read = readCapture };
int startDriver(void) {
    if (!isBoard("Raspberry Pi 5")) return -X51ErrorNotSupported;
    for (uint32_t port = 0; port < 2; port++) {
        captures[port].status = captureEdid(0x107d508200ull + port * 0x80, captures + port);
        int status = publishDevice(port ? "hdmiedid1" : "hdmiedid0", 0400, &calls, captures + port);
        if (status < 0) return status;
    }
    return 0;
}
int stopDriver(void) { return 0; }
