// Host-only DDC model: no hardware access. Run with ASan/UBSan and warnings as errors.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "DriverKernel.h"
#include "X51Errors.h"
#define X51_DRIVER_H
static uint32_t registers[2][22], original[2][22];
static uint8_t edids[2][256];
static unsigned writes, probes, transactions, publications, cursor[2], dataReads;
static unsigned failProbe, failTransaction, failureKind, failPublication;
static int boardMatches = 1;
static uint64_t microseconds;
static const DeviceCalls *publishedCalls[2];
static void *publishedContexts[2];
static int isBoard(const char *name) { assert(!strcmp(name, "Raspberry Pi 5")); return boardMatches; }
static unsigned location(uint64_t address, unsigned *port) {
    assert(address >= 0x107d508200ull && address < 0x107d5082d8ull && !(address & 3));
    unsigned offset = (unsigned)(address - 0x107d508200ull);
    *port = offset / 0x80;
    assert(offset % 0x80 < 0x58);
    return offset % 0x80 / 4;
}
static int tryRegister(uint64_t address, uint32_t *value) {
    unsigned port, index = location(address, &port);
    if (++probes == failProbe) return 0;
    *value = registers[port][index];
    return 1;
}
static uint32_t readRegister(uint64_t address) {
    unsigned port, index = location(address, &port);
    assert(index == 11 || (index >= 12 && index < 20));
    if (index >= 12) dataReads++;
    return registers[port][index];
}
static void writeRegister(uint64_t address, uint32_t value) {
    unsigned port, index = location(address, &port);
    assert(index == 0 || index == 1 || index == 9 || index == 10 || index == 11 || index == 20);
    writes++;
    registers[port][index] = value;
    if (index != 11 || value != 1) return;
    transactions++;
    assert(!(registers[port][10] & 0x40));
    assert((registers[port][20] & 0x42) == 0x40);
    if (transactions == failTransaction) {
        registers[port][11] = failureKind == 1 ? 6 : 1;
        return;
    }
    unsigned count = registers[port][9];
    if ((registers[port][10] & 3) == 0) {
        assert(registers[port][0] == 0xa0 && count == 1);
        cursor[port] = registers[port][1] & 255;
    } else {
        assert((registers[port][10] & 3) == 1 && registers[port][0] == 0xa1 && count == 32);
        assert(cursor[port] + count <= 256);
        for (unsigned byte = 0; byte < count; byte += 4) {
            uint32_t word = 0;
            for (unsigned lane = 0; lane < 4; lane++) word |= (uint32_t)edids[port][cursor[port] + byte + lane] << (8 * lane);
            registers[port][12 + byte / 4] = word;
        }
        cursor[port] += count;
    }
    registers[port][11] = 2;
}
static uint64_t uptimeMicroseconds(void) { return microseconds; }
static void waitMicroseconds(uint32_t count) { assert(count == 10); microseconds += count; }
static int publishDevice(const char *name, uint32_t mode, const DeviceCalls *calls, void *context) {
    assert(publications < 2 && mode == 0400);
    assert(!strcmp(name, publications ? "hdmiedid1" : "hdmiedid0"));
    publishedCalls[publications] = calls;
    publishedContexts[publications++] = context;
    return publications == failPublication ? -X51ErrorNoSpace : 0;
}
#include "../X51/Tools/hdmiedid.c"

static void checksum(uint8_t *bytes) {
    unsigned sum = 0;
    bytes[127] = 0;
    for (unsigned index = 0; index < 127; index++) sum += bytes[index];
    bytes[127] = (uint8_t)-sum;
}
static void reset(void) {
    writes = probes = transactions = publications = dataReads = 0;
    failProbe = failTransaction = failureKind = failPublication = 0;
    microseconds = 0; boardMatches = 1;
    memset(registers, 0, sizeof registers);
    memset(captures, 0, sizeof captures);
    for (unsigned port = 0; port < 2; port++) {
        for (unsigned index = 0; index < 256; index++) edids[port][index] = (uint8_t)(index + port * 7);
        memset(edids[port], 255, 8); edids[port][0] = edids[port][7] = 0;
        edids[port][126] = 1;
        checksum(edids[port]); checksum(edids[port] + 128);
        registers[port][0] = 0x52; registers[port][1] = 0x99887766;
        registers[port][9] = 7; registers[port][10] = 0x92; registers[port][20] = 0x83;
    }
    memcpy(original, registers, sizeof original);
}
static void restored(unsigned port) {
    for (unsigned index = 0; index < 22; index++) {
        if (index == 11 || (index >= 12 && index < 20)) continue;
        assert(registers[port][index] == original[port][index]);
    }
    assert(registers[port][11] == 0);
}
static void failedCapture(int expected) {
    assert(captureEdid(0x107d508200ull, captures) == expected);
    assert(captures[0].length == 0);
    restored(0);
}
int main(void) {
    unsigned cases = 0;
    reset();
    assert(startDriver() == 0 && publications == 2 && transactions == 32 && dataReads == 128);
    for (unsigned port = 0; port < 2; port++) {
        assert(!captures[port].status && captures[port].length == 256);
        assert(!memcmp(captures[port].bytes, edids[port], 256)); restored(port);
        uint8_t bytes[256]; uint32_t position = 0;
        DeviceRequest request = { .bytes = bytes, .byteCount = 13, .position = &position };
        unsigned before = writes;
        while (position < 256) {
            unsigned start = position;
            int count = publishedCalls[port]->read(publishedContexts[port], &request);
            assert(count > 0 && count <= 13 && !memcmp(bytes, edids[port] + start, (unsigned)count));
        }
        assert(readCapture(captures + port, &request) == 0);
        position = 300; assert(readCapture(captures + port, &request) == 0);
        position = 0; request.byteCount = 0; assert(readCapture(captures + port, &request) == 0);
        captures[port].status = -X51ErrorDevice; assert(readCapture(captures + port, &request) == -X51ErrorDevice);
        assert(writes == before);
    }
    assert(stopDriver() == 0); cases++;
    reset(); edids[0][126] = 0; checksum(edids[0]);
    assert(captureEdid(0x107d508200ull, captures) == 0 && captures[0].length == 128 && transactions == 8); restored(0); cases++;
    for (unsigned kind = 1; kind <= 2; kind++) for (unsigned transaction = 1; transaction <= 16; transaction++) {
        reset(); failTransaction = transaction; failureKind = kind;
        failedCapture(kind == 1 ? -X51ErrorDevice : -X51ErrorTimedOut);
        assert(transactions == transaction && microseconds <= 100000); cases++;
    }
    for (unsigned probe = 1; probe <= 6; probe++) {
        reset(); failProbe = probe; failedCapture(-X51ErrorDevice); assert(writes == 0); cases++;
    }
    reset(); registers[0][11] = 1;
    assert(captureEdid(0x107d508200ull, captures) == -X51ErrorBusy && !writes); cases++;
    reset(); registers[0][10] |= 0x40;
    assert(captureEdid(0x107d508200ull, captures) == -X51ErrorBusy && !writes); cases++;
    reset(); edids[0][0] = 1; checksum(edids[0]); failedCapture(-X51ErrorDamaged); cases++;
    reset(); edids[0][10] ^= 1; failedCapture(-X51ErrorDamaged); cases++;
    reset(); edids[0][140] ^= 1; failedCapture(-X51ErrorDamaged); cases++;
    reset(); edids[0][126] = 2; checksum(edids[0]); failedCapture(-X51ErrorNotSupported); cases++;
    reset(); boardMatches = 0;
    assert(startDriver() == -X51ErrorNotSupported && !probes && !writes && !publications); cases++;
    for (unsigned publication = 1; publication <= 2; publication++) {
        reset(); failPublication = publication;
        assert(startDriver() == -X51ErrorNoSpace && publications == publication);
        for (unsigned port = 0; port < publication; port++) restored(port);
        cases++;
    }
    printf("HDMI EDID: %u fixture cases passed; controller writes bounded and restored; no hardware access.\n", cases);
    return 0;
}
