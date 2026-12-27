// Host-only register fixtures for the read-only Pi 5 diagnostic.
// clang -std=c11 -Wall -Wextra -Werror -I X51/Shared Tests/hdmi-timing.c -o /tmp/hdmi-timing-test
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define X51_DRIVER_H
#define formatText snprintf
typedef struct { int unused; } DeviceRequest;
typedef struct { int (*read)(void *, DeviceRequest *); } DeviceCalls;
static uint32_t values[2][9];
static uint64_t failedAddress;
static unsigned reads, publications;
static int boardMatches = 1;
static int isBoard(const char *name) { assert(!strcmp(name, "Raspberry Pi 5")); return boardMatches; }
static int answerText(DeviceRequest *request, const char *text) { (void)request; return (int)strlen(text); }
static int publishDevice(const char *name, uint32_t mode, const DeviceCalls *calls, void *context) {
    assert(!strcmp(name, "hdmitiming") && mode == 0400 && calls->read && !context);
    publications++;
    return 0;
}
static int tryRegister(uint64_t address, uint32_t *value) {
    static const unsigned offsets[] = {0xec, 0xf0, 0xf4, 0xf8, 0x100, 0x104, 0x114, 0xe8};
    reads++;
    if (address == failedAddress) return 0;
    for (unsigned port = 0; port < 2; port++) {
        if (address == 0x107c720044ull + port * 4) { *value = values[port][0]; return 1; }
        uint64_t base = port ? 0x107c706400ull : 0x107c701400ull;
        for (unsigned field = 0; field < 8; field++) {
            if (address == base + offsets[field]) { *value = values[port][field + 1]; return 1; }
        }
    }
    assert(!"unexpected register read");
    return 0;
}
// No write-register mock: adding a register write makes this test fail to build.
#include "../X51/Tools/hdmitiming.c"

static void check(const char *expected) {
    reads = publications = 0;
    assert(startDriver() == 0 && publications == 1);
    assert(strstr(report, expected));
    assert(reportLength == strlen(report) && reportLength < sizeof report);
    assert(stopDriver() == 0);
}
int main(void) {
    // Captured HDMI0 registers: preserve the observed zero vertical front porch.
    uint32_t capture[] = {0x80010000, 0x0058c780, 0x0094002c, 0x05000438,
                          0x24, 0x05000438, 0x24, 0, 0x000cb00b};
    memcpy(values[0], capture, sizeof capture);
    check("programmed active size per field: 1920 x 1080 (equal fields)");
    assert(strstr(report, "active 1080 front 0 sync 5 back 36 total 1121"));
    assert(reads == 10); // HDMI1 is disabled; none of its timing registers are read.

    // Synthetic 4K fixture, not a hardware mode-switch test.
    values[0][1] = (48u << 16) | 0x4000 | 3840;
    values[0][2] = (80u << 16) | 32;
    values[0][3] = values[0][5] = (5u << 24) | (3u << 16) | 2160;
    values[0][4] = values[0][6] = 54;
    check("programmed active size per field: 3840 x 2160 (equal fields)");
    assert(strstr(report, "active 2160 front 3 sync 5 back 54 total 2222"));
    values[0][7] = 1;
    check("programmed active size per field: 1920 x 2160 (equal fields)");
    values[0][1]++;
    check("invalid active dimensions; no size inferred");
    values[0][6] |= 1u << 16;
    check("unequal or offset fields; no full-frame size inferred");
    failedAddress = 0x107c7014ecull;
    check("timing registers inaccessible");
    failedAddress = 0x107c720044ull;
    check("video control inaccessible");
    assert(reads == 2);
    failedAddress = 0;
    memset(values, 0, sizeof values);
    memcpy(values[1], capture, sizeof capture);
    check("HDMI 1\nVID_CTL 80010000");
    assert(reads == 10);
    boardMatches = 0;
    reads = publications = 0;
    assert(startDriver() == -1 && reads == 0 && publications == 0);
    puts("HDMI timing: 9 fixture cases passed; no hardware writes available.");
    return 0;
}
