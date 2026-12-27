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

static void expectsReason(const char *actual, const char *wanted) {
    if (wanted) assert(actual && !strcmp(actual, wanted));
    else assert(!actual);
    cases++;
}
static Limits checkedLimits(uint8_t *bytes, const char *wanted) {
    checksum(bytes); checksum(bytes + 128);
    Timings timings;
    assert(!readTimings(bytes, 256, &timings));
    Limits limits;
    expectsReason(readLimits(bytes, 256, &limits), wanted);
    return limits;
}
static void changedLimit(unsigned offset, uint8_t value, const char *wanted) {
    uint8_t bytes[256];
    memcpy(bytes, original, sizeof bytes);
    bytes[offset] = value;
    checkedLimits(bytes, wanted);
}
// A separate CTA layout makes short and repeated vendor blocks independently testable.
static void vendorCapture(uint8_t *bytes, unsigned hdmiSize, unsigned forumSize, unsigned repeat) {
    memcpy(bytes, original, 128);
    memset(bytes + 128, 0, 128);
    bytes[128] = 2; bytes[129] = 3;
    unsigned end = 132;
    for (unsigned index = 0; index < repeat; index++) {
        if (hdmiSize) {
            bytes[end++] = (uint8_t)(0x60 | hdmiSize);
            memcpy(bytes + end, original + 151, hdmiSize);
            end += hdmiSize;
        }
        if (forumSize) {
            bytes[end++] = (uint8_t)(0x60 | forumSize);
            memcpy(bytes + end, original + 165, forumSize);
            end += forumSize;
        }
    }
    bytes[130] = (uint8_t)(end - 128);
}
static void preflightTests(void) {
    uint8_t bytes[256];
    memcpy(bytes, original, sizeof bytes);
    Limits limits = checkedLimits(bytes, NULL), changed;
    assert(limits.minimumVertical == 56 && limits.maximumVertical == 61);
    assert(limits.minimumHorizontal == 30000 && limits.maximumHorizontal == 135000);
    assert(limits.clock == 600000000 && limits.tmds == 600000000 && limits.scdc && limits.highRate);
    Timings timings;
    assert(!readTimings(bytes, sizeof bytes, &timings));
    for (unsigned index = 0; index < timings.count; index++)
        expectsReason(preflightTiming(&timings.timings[index], &limits), index == 1 ? "vertical frequency outside monitor range" : NULL);
    Timing base = *chooseTiming(&timings, 3840, 2160), timing;
    changedLimit(20, 0, "analog EDID is outside RGB8 HDMI preflight");
    changedLimit(93, 0xfc, "monitor range descriptor missing");
    changedLimit(92, 1, "invalid monitor range header");
    changedLimit(94, 1, "invalid monitor range header");
    changedLimit(95, 0, "invalid monitor frequency range");
    changedLimit(96, 55, "invalid monitor frequency range");
    changedLimit(97, 136, "invalid monitor frequency range");
    changedLimit(98, 0, "invalid monitor frequency range");
    changedLimit(99, 0, "monitor pixel clock limit unspecified");
    changedLimit(99, 255, "monitor pixel clock limit unspecified");
    changedLimit(100, 3, "unsupported monitor range formula");
    changedLimit(100, 4, "unsupported monitor range formula");
    changedLimit(128, 0x70, "unknown extension prevents preflight");
    changedLimit(168, 2, "unsupported HDMI Forum version");
    changedLimit(169, 68, "invalid HDMI Forum TMDS rate");
    changedLimit(173, 0x79, "HDMI Forum extended data block not supported");
    changedLimit(173, 0x78, "HDMI Forum extended data block not supported");
    memcpy(bytes, original, 256); memcpy(bytes + 108, bytes + 90, 18);
    checkedLimits(bytes, "multiple monitor range descriptors");
    memcpy(bytes, original, 256); bytes[19] = 4; bytes[20] = 0x90;
    checkedLimits(bytes, "EDID specifies only 6 bits per color");
    bytes[20] = 0xa0; bytes[94] = 15;
    changed = checkedLimits(bytes, NULL);
    assert(changed.minimumVertical == 311 && changed.maximumVertical == 316);
    assert(changed.minimumHorizontal == 285000 && changed.maximumHorizontal == 390000);
    bytes[94] = 0; bytes[100] = 1; checkedLimits(bytes, NULL);
    bytes[100] = 4; bytes[101] = 0x11; bytes[102] = 0x11; bytes[103] = 0x40;
    changed = checkedLimits(bytes, NULL);
    assert(changed.clock == 599000000 && changed.width == 2560);
    expectsReason(preflightTiming(&base, &changed), "width exceeds CVT range limit");
    bytes[101] = 0x10; checkedLimits(bytes, "invalid CVT range precision");
    bytes[101] = 0x11; bytes[99] = 1; bytes[102] = 252;
    checkedLimits(bytes, "invalid CVT range precision");
    vendorCapture(bytes, 13, 7, 1); checkedLimits(bytes, NULL);
    vendorCapture(bytes, 13, 0, 1); changed = checkedLimits(bytes, NULL);
    assert(changed.tmds == 300000000 && !changed.highRate);
    expectsReason(preflightTiming(&base, &changed), "RGB8 clock exceeds advertised TMDS limit");
    vendorCapture(bytes, 0, 7, 1); checkedLimits(bytes, "HDMI vendor block missing; DVI is outside this preflight");
    vendorCapture(bytes, 2, 0, 1); checkedLimits(bytes, "truncated vendor identifier");
    vendorCapture(bytes, 4, 0, 1); checkedLimits(bytes, "truncated HDMI vendor block");
    vendorCapture(bytes, 5, 0, 1); checkedLimits(bytes, "HDMI TMDS limit unspecified");
    vendorCapture(bytes, 13, 6, 1); checkedLimits(bytes, "truncated HDMI Forum vendor block");
    vendorCapture(bytes, 13, 0, 2); checkedLimits(bytes, "multiple HDMI vendor blocks");
    vendorCapture(bytes, 0, 7, 2); checkedLimits(bytes, "multiple HDMI Forum vendor blocks");
    memcpy(bytes, original, 256); bytes[170] = 0; changed = checkedLimits(bytes, NULL);
    expectsReason(preflightTiming(&base, &changed), "RGB8 above 340 MHz requires advertised SCDC support");
    memcpy(bytes, original, 256); bytes[157] = 120; bytes[169] = 0; changed = checkedLimits(bytes, NULL);
    expectsReason(preflightTiming(&base, &changed), "RGB8 above 340 MHz requires a nonzero HDMI Forum TMDS rate");
    changed = limits; changed.clock = base.clock - 1;
    expectsReason(preflightTiming(&base, &changed), "clock exceeds monitor range limit");
    changed.clock = base.clock; expectsReason(preflightTiming(&base, &changed), NULL);
    changed = limits; changed.maximumHorizontal = 133312;
    expectsReason(preflightTiming(&base, &changed), "horizontal frequency outside monitor range");
    changed.maximumHorizontal++; expectsReason(preflightTiming(&base, &changed), NULL);
    changed = limits; changed.minimumHorizontal = 133313;
    expectsReason(preflightTiming(&base, &changed), "horizontal frequency outside monitor range");
    changed = limits; changed.minimumVertical = 60;
    expectsReason(preflightTiming(&base, &changed), "vertical frequency outside monitor range");
    changed = limits; changed.maximumVertical = 59;
    expectsReason(preflightTiming(&base, &changed), "vertical frequency outside monitor range");
    // Isolate register and source-clock bounds from the monitor's ranges.
    changed = limits; changed.minimumHorizontal = changed.minimumVertical = 0;
    changed.maximumHorizontal = changed.maximumVertical = 1000000;
    changed.clock = changed.tmds = 1000000000;
    timing = base; timing.clock = 600000000; expectsReason(preflightTiming(&timing, &changed), NULL);
    timing.clock++; expectsReason(preflightTiming(&timing, &changed), "clock exceeds Pi 5 600 MHz ceiling");
    changed.scdc = changed.highRate = 0;
    timing.clock = 340000000; expectsReason(preflightTiming(&timing, &changed), NULL);
    timing.clock++; expectsReason(preflightTiming(&timing, &changed), "RGB8 above 340 MHz requires advertised SCDC support");
    changed.scdc = changed.highRate = 1;
    for (unsigned index = 0; index < 8; index++) {
        timing = base;
        uint32_t *fields[] = { &timing.width, &timing.front, &timing.sync, &timing.back, &timing.height, &timing.above, &timing.pulse, &timing.below };
        static const uint32_t maxima[] = { 16383, 8191, 2047, 2047, 8191, 127, 31, 511 };
        *fields[index] = maxima[index]; expectsReason(preflightTiming(&timing, &changed), NULL);
        (*fields[index])++; expectsReason(preflightTiming(&timing, &changed), "timing exceeds HDMI register field");
    }
    timing = base; timing.clock = 0;
    expectsReason(preflightTiming(&timing, &limits), "zero active size, clock or sync");
    // Keep the valid timing descriptors, fuzz only range and link metadata so preflight is reached.
    uint32_t state = 17;
    for (unsigned round = 0; round < 20000; round++) {
        memcpy(bytes, original, sizeof bytes);
        for (unsigned index = 94; index <= 107; index++) {
            state = state * 1664525u + 1013904223u; bytes[index] = (uint8_t)(state >> 24);
        }
        for (unsigned index = 156; index <= 171; index++) {
            if (index == 164) continue;
            state = state * 1664525u + 1013904223u; bytes[index] = (uint8_t)(state >> 24);
        }
        checksum(bytes); checksum(bytes + 128);
        assert(!readTimings(bytes, sizeof bytes, &timings));
        if (!readLimits(bytes, sizeof bytes, &changed)) {
            assert(changed.clock && changed.tmds);
            for (unsigned index = 0; index < timings.count; index++) (void)preflightTiming(&timings.timings[index], &changed);
        }
    }
}

int main(void) {
    for (unsigned index = 0; index < sizeof original; index++) original[index] = (uint8_t)strtoul(capture + index * 3, NULL, 16);
    preflightTests();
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
        if (!error) {
            Limits limits;
            if (!readLimits(bytes, 256, &limits))
                for (unsigned index = 0; index < result.count; index++) (void)preflightTiming(&result.timings[index], &limits);
        }
    }
    printf("EDID timing selection: %u fixture cases, 50000 malformed captures and 20000 metadata mutations passed; no hardware access.\n", cases);
    return 0;
}
