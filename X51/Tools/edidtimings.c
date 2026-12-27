// Inspect a binary EDID capture, optionally selecting a detailed timing by width and height.
// This does not configure hardware. Build on the Mac with clang, or in X51 with cc.
// Field layout cross-check: torvalds/linux include/drm/drm_edid.h and drivers/gpu/drm/drm_edid.c.
// Only progressive, borderless, non-stereo timings with separate digital sync are candidates.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIMING_LIMIT 32
#define EDID_LIMIT (256 * 128)
typedef struct {
    uint32_t clock, width, height, front, sync, back, above, pulse, below;
    unsigned block, offset, preferred, horizontalPositive, verticalPositive;
} Timing;
typedef struct {
    Timing timings[TIMING_LIMIT];
    unsigned count, skipped, unknown;
} Timings;

static int detailedTiming(const uint8_t *bytes, Timing *timing) {
    memset(timing, 0, sizeof *timing);
    timing->clock = (bytes[0] | (uint32_t)bytes[1] << 8) * 10000;
    if (!timing->clock) return 0; // a monitor descriptor, not a timing
    if ((bytes[17] & 0xe0) || (bytes[17] & 0x18) != 0x18 || bytes[15] || bytes[16]) return -1;
    timing->width = bytes[2] | (uint32_t)(bytes[4] & 0xf0) << 4;
    timing->height = bytes[5] | (uint32_t)(bytes[7] & 0xf0) << 4;
    uint32_t horizontalBlank = bytes[3] | (uint32_t)(bytes[4] & 15) << 8;
    uint32_t verticalBlank = bytes[6] | (uint32_t)(bytes[7] & 15) << 8;
    timing->front = bytes[8] | (uint32_t)(bytes[11] & 0xc0) << 2;
    timing->sync = bytes[9] | (uint32_t)(bytes[11] & 0x30) << 4;
    timing->above = bytes[10] >> 4 | (uint32_t)(bytes[11] & 12) << 2;
    timing->pulse = (bytes[10] & 15) | (uint32_t)(bytes[11] & 3) << 4;
    if (!timing->width || !timing->height || !timing->sync || !timing->pulse ||
        horizontalBlank < timing->front + timing->sync || verticalBlank < timing->above + timing->pulse) return -1;
    timing->back = horizontalBlank - timing->front - timing->sync;
    timing->below = verticalBlank - timing->above - timing->pulse;
    timing->horizontalPositive = (bytes[17] >> 1) & 1;
    timing->verticalPositive = (bytes[17] >> 2) & 1;
    return 1;
}

// Validate the complete capture before exposing any candidates. This is not an EDID conformity checker.
static const char *readTimings(const uint8_t *bytes, size_t length, Timings *result) {
    static const uint8_t header[8] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    memset(result, 0, sizeof *result);
    if (length < 128 || length > EDID_LIMIT || length % 128) return "incomplete EDID blocks";
    if (memcmp(bytes, header, sizeof header)) return "wrong EDID header";
    if (bytes[18] != 1 || (bytes[19] != 3 && bytes[19] != 4)) return "only EDID 1.3 and 1.4 are supported";
    if (length / 128 != (unsigned)bytes[126] + 1) return "extension count does not match capture";
    for (size_t block = 0; block < length / 128; block++) {
        const uint8_t *part = bytes + block * 128;
        unsigned sum = 0;
        for (unsigned index = 0; index < 128; index++) sum += part[index];
        if (sum & 255) return "EDID checksum failed";
        if (!block || part[0] != 2 || part[1] != 3) continue;
        unsigned start = part[2];
        if (start && (start < 4 || start > 127)) return "invalid CTA descriptor offset";
        if (!start) {
            for (unsigned index = 4; index < 127; index++) if (part[index]) return "data in empty CTA block";
            continue;
        }
        for (unsigned index = 4; index < start;) {
            unsigned next = index + 1 + (part[index] & 31);
            if (next > start) return "CTA data block overlaps descriptors";
            index = next;
        }
        unsigned end = start + (127 - start) / 18 * 18;
        for (unsigned index = end; index < 127; index++) if (part[index]) return "nonzero CTA trailing bytes";
    }
    for (unsigned block = 0; block < length / 128; block++) {
        const uint8_t *part = bytes + block * 128;
        if (block && (part[0] != 2 || part[1] != 3)) { result->unknown++; continue; }
        unsigned start = block ? part[2] : 54, end = block ? 127 : 126;
        if (!start) continue;
        for (unsigned offset = start; offset + 18 <= end; offset += 18) {
            Timing timing;
            int status = detailedTiming(part + offset, &timing);
            if (status < 0) result->skipped++;
            if (status != 1) continue;
            if (result->count == TIMING_LIMIT) { result->count = 0; return "too many detailed timings"; }
            timing.block = block;
            timing.offset = offset;
            timing.preferred = !block && offset == 54 && (bytes[24] & 2) != 0;
            result->timings[result->count++] = timing;
        }
    }
    return NULL;
}

// Keep EDID order (base preferred first), not the CTA native flag or the largest size.
static const Timing *chooseTiming(const Timings *timings, unsigned width, unsigned height) {
    for (unsigned index = 0; index < timings->count; index++) {
        const Timing *timing = &timings->timings[index];
        if (timing->width == width && timing->height == height) return timing;
    }
    return NULL;
}

static void printTiming(const Timing *timing) {
    uint32_t horizontal = timing->width + timing->front + timing->sync + timing->back;
    uint32_t vertical = timing->height + timing->above + timing->pulse + timing->below;
    uint32_t millihertz = (uint32_t)(((uint64_t)timing->clock * 1000 + (uint64_t)horizontal * vertical / 2) / ((uint64_t)horizontal * vertical));
    printf("%u x %u: %u.%03u Hz nominal, clock %u Hz%s; block %u byte %u\n",
           timing->width, timing->height, millihertz / 1000, millihertz % 1000, timing->clock,
           timing->preferred ? " (base preferred)" : "", timing->block, timing->offset);
    printf("  H %u/%u/%u/%u total %u %s; V %u/%u/%u/%u total %u %s\n",
           timing->width, timing->front, timing->sync, timing->back, horizontal, timing->horizontalPositive ? "+" : "-",
           timing->height, timing->above, timing->pulse, timing->below, vertical, timing->verticalPositive ? "+" : "-");
}

static unsigned dimension(const char *text) {
    char *end;
    if (*text < '1' || *text > '9') return 0;
    unsigned long value = strtoul(text, &end, 10);
    return *end || value > 4095 ? 0 : (unsigned)value;
}

int main(int count, char **arguments) {
    unsigned width = count == 4 ? dimension(arguments[2]) : 0, height = count == 4 ? dimension(arguments[3]) : 0;
    if ((count != 2 && count != 4) || (count == 4 && (!width || !height))) {
        fprintf(stderr, "usage: edidtimings CAPTURE.bin [WIDTH HEIGHT]\n"); return 2;
    }
    FILE *file = fopen(arguments[1], "rb");
    if (!file) { perror(arguments[1]); return 1; }
    static uint8_t bytes[EDID_LIMIT + 1];
    size_t length = fread(bytes, 1, sizeof bytes, file);
    int failed = ferror(file);
    fclose(file);
    if (failed) { fprintf(stderr, "could not read capture\n"); return 1; }
    Timings timings;
    const char *error = readTimings(bytes, length, &timings);
    if (error) { fprintf(stderr, "%s\n", error); return 1; }
    puts("Advertised detailed timing candidates only; no hardware changed or output verified.");
    puts("VIC-only, standard and established timings are not expanded; range/link/clock limits are not checked.");
    printf("Skipped %u unsupported/invalid detailed timings and %u unknown extensions.\n", timings.skipped, timings.unknown);
    if (width) {
        const Timing *chosen = chooseTiming(&timings, width, height);
        if (!chosen) { fprintf(stderr, "no supported detailed timing for %u x %u; other advertised formats may exist\n", width, height); return 1; }
        printTiming(chosen);
    } else for (unsigned index = 0; index < timings.count; index++) printTiming(&timings.timings[index]);
    return timings.count ? 0 : 1;
}
