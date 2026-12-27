// Host fixtures for the capture-only timing selector. No device access is used.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined Tests/edid-timings.c -o /tmp/edid-timings-test
#define main edidTimingsMain
#include "../X51/Tools/edidtimings.c"
#undef main
#include <assert.h>

// Exact HDMI0 capture from Docs/RaspberryPi5-LG-Display.md.
static const char *capture =
    "00 ff ff ff ff ff ff 00 1e 6d 06 77 71 02 0c 00 "
    "01 20 01 03 80 3c 22 78 ea 3e 31 ae 50 47 ac 27 "
    "0c 50 54 21 08 00 71 40 81 80 81 c0 a9 c0 d1 c0 "
    "81 00 01 01 01 01 4d d0 00 a0 f0 70 3e 80 30 20 "
    "35 00 58 54 21 00 00 1a a3 66 00 a0 f0 70 1f 80 "
    "30 20 35 00 58 54 21 00 00 1a 00 00 00 fd 00 38 "
    "3d 1e 87 3c 00 0a 20 20 20 20 20 20 00 00 00 fc "
    "00 4c 47 20 48 44 52 20 34 4b 0a 20 20 20 01 39 "
    "02 03 3b 71 4d 90 22 20 1f 12 03 04 01 61 60 5d "
    "5e 5f 23 09 07 07 6d 03 0c 00 20 00 b8 3c 20 00 "
    "60 01 02 03 67 d8 5d c4 01 78 80 03 e3 0f 00 03 "
    "e3 05 c0 00 e6 06 05 01 52 48 5d 02 3a 80 18 71 "
    "38 2d 40 58 2c 45 00 58 54 21 00 00 1e 56 5e 00 "
    "a0 a0 a0 29 50 30 20 35 00 58 54 21 00 00 1a 00 "
    "00 00 ff 00 32 30 31 4e 54 48 4d 50 35 30 35 37 "
    "0a 00 00 00 00 00 00 00 00 00 00 00 00 00 00 df";
static uint8_t original[256];
static unsigned cases;

static void checksum(uint8_t *block) {
    unsigned sum = 0;
    for (unsigned index = 0; index < 127; index++) sum += block[index];
    block[127] = (uint8_t)(0u - sum);
}
static void rejects(const uint8_t *bytes, size_t length, const char *wanted) {
    Timings result;
    const char *error = readTimings(bytes, length, &result);
    assert(error && !strcmp(error, wanted));
    assert(result.count == 0);
    cases++;
}
static void omitted(unsigned offset, uint8_t value) {
    uint8_t bytes[256];
    memcpy(bytes, original, sizeof bytes);
    bytes[54 + offset] = value;
    checksum(bytes);
    Timings result;
    assert(!readTimings(bytes, sizeof bytes, &result));
    assert(result.count == 3 && result.skipped == 1);
    assert(!result.timings[0].preferred && result.timings[0].clock == 262750000);
    cases++;
}

int main(void) {
    for (unsigned index = 0; index < sizeof original; index++) original[index] = (uint8_t)strtoul(capture + index * 3, NULL, 16);
    Timings result;
    assert(!readTimings(original, sizeof original, &result));
    assert(result.count == 4 && !result.skipped && !result.unknown);
    const Timing *timing = chooseTiming(&result, 3840, 2160);
    assert(timing && timing->preferred && timing->clock == 533250000 && timing->block == 0 && timing->offset == 54);
    assert(timing->front == 48 && timing->sync == 32 && timing->back == 80);
    assert(timing->above == 3 && timing->pulse == 5 && timing->below == 54);
    assert(timing->horizontalPositive && !timing->verticalPositive);
    timing = chooseTiming(&result, 2560, 1440);
    assert(timing && timing->clock == 241500000 && !timing->preferred && timing->block == 1 && timing->offset == 77);
    assert(timing->front == 48 && timing->sync == 32 && timing->back == 80);
    assert(timing->above == 3 && timing->pulse == 5 && timing->below == 33);
    timing = chooseTiming(&result, 1920, 1080);
    assert(timing && timing->clock == 148500000 && !timing->preferred);
    assert(timing->above == 4 && timing->pulse == 5 && timing->below == 36);
    assert(!chooseTiming(&result, 1280, 720)); // VIC-only here; do not invent a detailed descriptor.
    cases++;

    rejects(original, 0, "incomplete EDID blocks");
    rejects(original, 127, "incomplete EDID blocks");
    rejects(original, 255, "incomplete EDID blocks");
    rejects(original, 128, "extension count does not match capture");
    uint8_t bytes[EDID_LIMIT + 1];
    memcpy(bytes, original, sizeof original);
    rejects(bytes, sizeof bytes, "incomplete EDID blocks");
    bytes[0] = 1; rejects(bytes, 256, "wrong EDID header"); bytes[0] = 0;
    bytes[18] = 2; rejects(bytes, 256, "only EDID 1.3 and 1.4 are supported"); bytes[18] = 1;
    bytes[128 + 127] ^= 1; rejects(bytes, 256, "EDID checksum failed"); bytes[255] ^= 1;
    bytes[126] = 2; rejects(bytes, 256, "extension count does not match capture"); bytes[126] = 1;
    bytes[130] = 3; checksum(bytes + 128); rejects(bytes, 256, "invalid CTA descriptor offset");
    bytes[130] = 0; checksum(bytes + 128); rejects(bytes, 256, "data in empty CTA block");
    bytes[130] = 5; bytes[132] = 31; checksum(bytes + 128); rejects(bytes, 256, "CTA data block overlaps descriptors");
    memcpy(bytes, original, 256); bytes[254] = 1; checksum(bytes + 128); rejects(bytes, 256, "nonzero CTA trailing bytes");
    omitted(17, 0x9a); // interlaced
    omitted(17, 0x3a); omitted(17, 0x5a); // stereo encodings
    omitted(17, 0x12); // composite sync
    omitted(15, 1); omitted(16, 1); // borders
    omitted(9, 0); omitted(10, 0x30); // missing sync pulses
    omitted(3, 1); omitted(6, 1); // negative back porch would otherwise underflow

    memcpy(bytes, original, 256); bytes[24] &= (uint8_t)~2u; checksum(bytes);
    assert(!readTimings(bytes, 256, &result) && !result.timings[0].preferred); cases++;
    memcpy(bytes, original, 256); bytes[19] = 4; checksum(bytes);
    assert(!readTimings(bytes, 256, &result) && result.count == 4); cases++;
    memcpy(bytes, original, 256); bytes[128] = 0x70; checksum(bytes + 128);
    assert(!readTimings(bytes, 256, &result) && result.count == 2 && result.unknown == 1); cases++;
    memcpy(bytes, original, 256); memset(bytes + 128, 0, 128); bytes[128] = 2; bytes[129] = 3; checksum(bytes + 128);
    assert(!readTimings(bytes, 256, &result) && result.count == 2); cases++;
    memcpy(bytes, original, 128); bytes[126] = 0; checksum(bytes);
    assert(!readTimings(bytes, 128, &result) && result.count == 2); cases++;

    // More candidates than the fixed list holds must fail, never silently truncate it.
    memcpy(bytes, original, 128); bytes[126] = 6; checksum(bytes);
    for (unsigned block = 1; block <= 6; block++) {
        uint8_t *part = bytes + block * 128;
        memset(part, 0, 128); part[0] = 2; part[1] = 3; part[2] = 4;
        for (unsigned slot = 0; slot < 6; slot++) memcpy(part + 4 + 18 * slot, original + 54, 18);
        checksum(part);
    }
    rejects(bytes, 7 * 128, "too many detailed timings");
    assert(dimension("3840") == 3840 && !dimension("0") && !dimension("-1") && !dimension("4096") && !dimension("1440x")); cases++;

    // Deterministic malformed captures, with checksums repaired to exercise descriptor bounds too.
    uint32_t state = 1;
    for (unsigned round = 0; round < 50000; round++) {
        memcpy(bytes, original, 256);
        for (unsigned change = 0; change < 8; change++) {
            state = state * 1664525u + 1013904223u;
            unsigned offset = state >> 24;
            state = state * 1664525u + 1013904223u;
            bytes[offset] = (uint8_t)(state >> 24);
        }
        checksum(bytes); checksum(bytes + 128);
        const char *error = readTimings(bytes, 256, &result);
        assert(result.count <= TIMING_LIMIT && (!error || !result.count));
        for (unsigned index = 0; index < result.count; index++) {
            timing = &result.timings[index];
            assert(timing->width && timing->height && timing->sync && timing->pulse);
            assert(timing->front + timing->sync + timing->back <= 4095);
            assert(timing->above + timing->pulse + timing->below <= 4095);
        }
    }
    printf("EDID timing selection: %u fixture cases and 50000 malformed captures passed; no hardware access.\n", cases);
    return 0;
}
