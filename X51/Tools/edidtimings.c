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

typedef struct {
    uint32_t minimumVertical, maximumVertical, minimumHorizontal, maximumHorizontal, clock, width;
    uint32_t tmds;
    unsigned scdc, highRate;

} Limits;

// Called only after readTimings validates the entire capture. Missing/ambiguous limits fail closed.
static const char *readLimits(const uint8_t *bytes, size_t length, Limits *limits) {
    memset(limits, 0, sizeof *limits);
    if (!(bytes[20] & 0x80)) return "analog EDID is outside RGB8 HDMI preflight";
    if (bytes[19] == 4 && ((bytes[20] >> 4) & 7) == 1) return "EDID specifies only 6 bits per color";
    unsigned ranges = 0, hdmi = 0, forum = 0;
    uint32_t legacyRate = 0, forumRate = 0;
    for (unsigned offset = 54; offset < 126; offset += 18) {
        const uint8_t *range = bytes + offset;
        if (range[0] || range[1] || range[3] != 0xfd) continue;
        if (++ranges != 1) return "multiple monitor range descriptors";
        if (range[2] || (range[4] & (bytes[19] == 4 ? 0xf0 : 0xff))) return "invalid monitor range header";
        unsigned flags = range[10];
        if (flags != 0 && flags != 2 && !(bytes[19] == 4 && (flags == 1 || flags == 4))) return "unsupported monitor range formula";
        limits->minimumVertical = range[5] + ((range[4] & 1) ? 255u : 0u);
        limits->maximumVertical = range[6] + ((range[4] & 2) ? 255u : 0u);
        limits->minimumHorizontal = (range[7] + ((range[4] & 4) ? 255u : 0u)) * 1000;
        limits->maximumHorizontal = (range[8] + ((range[4] & 8) ? 255u : 0u)) * 1000;
        if (!limits->minimumVertical || limits->minimumVertical > limits->maximumVertical ||
            !limits->minimumHorizontal || limits->minimumHorizontal > limits->maximumHorizontal) return "invalid monitor frequency range";
        if (!range[9] || range[9] == 255) return "monitor pixel clock limit unspecified";
        limits->clock = (uint32_t)range[9] * 10000000;
        if (flags == 4) {
            uint32_t correction = (uint32_t)(range[12] >> 2) * 250000;
            if (range[11] != 0x11 || correction >= limits->clock) return "invalid CVT range precision";
            limits->clock -= correction;
            limits->width = ((uint32_t)(range[12] & 3) * 256 + range[13]) * 8;
        }
    }
    if (!ranges) return "monitor range descriptor missing";
    for (size_t offset = 128; offset < length; offset += 128) {
        const uint8_t *part = bytes + offset;
        if (part[0] != 2 || part[1] != 3) return "unknown extension prevents preflight";
        for (unsigned index = 4; index < part[2];) {
            const uint8_t *block = part + index;
            unsigned tag = block[0] >> 5, size = block[0] & 31;
            index += size + 1;
            if (tag == 7 && size && (block[1] == 0x78 || block[1] == 0x79)) return "HDMI Forum extended data block not supported";
            if (tag != 3) continue;
            if (size < 3) return "truncated vendor identifier";
            unsigned vendor = block[1] | (unsigned)block[2] << 8 | (unsigned)block[3] << 16;
            if (vendor == 0x000c03) {
                if (size < 5) return "truncated HDMI vendor block";
                if (++hdmi != 1) return "multiple HDMI vendor blocks";
                if (size >= 7) legacyRate = (uint32_t)block[7] * 5000000;
            } else if (vendor == 0xc45dd8) {
                if (size < 7) return "truncated HDMI Forum vendor block";
                if (++forum != 1) return "multiple HDMI Forum vendor blocks";
                if (block[4] != 1) return "unsupported HDMI Forum version";
                forumRate = (uint32_t)block[5] * 5000000;
                limits->scdc = (block[6] >> 7) & 1;
                if (forumRate && forumRate <= 340000000) return "invalid HDMI Forum TMDS rate";
            }
        }
    }
    if (!hdmi) return "HDMI vendor block missing; DVI is outside this preflight";
    limits->tmds = forumRate ? forumRate : legacyRate;
    limits->highRate = forumRate != 0 && limits->scdc;
    if (!limits->tmds) return "HDMI TMDS limit unspecified";
    return NULL;
}

// Progressive RGB, eight bits per color, no pixel repetition. Passing is NOT permission to modeset.
static const char *preflightTiming(const Timing *timing, const Limits *limits) {
    if (!timing->width || !timing->height || !timing->clock || !timing->sync || !timing->pulse) return "zero active size, clock or sync";
    if (timing->width > 16383 || timing->front > 8191 || timing->sync > 2047 || timing->back > 2047 ||
        timing->height > 8191 || timing->above > 127 || timing->pulse > 31 || timing->below > 511) return "timing exceeds HDMI register field";
    uint64_t horizontal = (uint64_t)timing->width + timing->front + timing->sync + timing->back;
    uint64_t vertical = (uint64_t)timing->height + timing->above + timing->pulse + timing->below;
    if (horizontal / 2 > 16383) return "horizontal total exceeds HDMI sync offset field";
    if (timing->clock > 600000000) return "clock exceeds Pi 5 600 MHz ceiling";
    if (timing->clock > limits->clock) return "clock exceeds monitor range limit";
    if (limits->width && timing->width > limits->width) return "width exceeds CVT range limit";
    if (timing->clock < horizontal * limits->minimumHorizontal || timing->clock > horizontal * limits->maximumHorizontal) return "horizontal frequency outside monitor range";
    if (timing->clock < horizontal * vertical * limits->minimumVertical || timing->clock > horizontal * vertical * limits->maximumVertical) return "vertical frequency outside monitor range";
    if (timing->clock > limits->tmds) return "RGB8 clock exceeds advertised TMDS limit";
    if (timing->clock > 340000000 && !limits->scdc) return "RGB8 above 340 MHz requires advertised SCDC support";
    if (timing->clock > 340000000 && !limits->highRate) return "RGB8 above 340 MHz requires a nonzero HDMI Forum TMDS rate";
    return NULL;
}

static int printPreflight(const Timing *timing, const Limits *limits) {
    const char *error = preflightTiming(timing, limits);
    if (error) printf("  REJECTED by conservative preflight: %s\n", error);
    else printf("  Metadata/register preflight passed; %s\n", timing->clock > 340000000 ?
                "SCDC scrambling and 1:40 clock ratio required, NOT configured." : "no high-rate scrambling required.");
    return error == NULL;
}

int main(int count, char **arguments) {
    int preflight = count > 1 && !strcmp(arguments[1], "--pi5-rgb8");
    if (preflight) { count--; arguments++; }
    unsigned width = count == 4 ? dimension(arguments[2]) : 0, height = count == 4 ? dimension(arguments[3]) : 0;
    if ((count != 2 && count != 4) || (count == 4 && (!width || !height))) {
        fprintf(stderr, "usage: edidtimings [--pi5-rgb8] CAPTURE.bin [WIDTH HEIGHT]\n"); return 2;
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
    puts("VIC-only, standard and established timings are not expanded.");
    Limits limits;
    if (preflight) {
        error = readLimits(bytes, length, &limits);
        if (error) { fprintf(stderr, "Preflight unavailable: %s\n", error); return 1; }
        printf("Conservative RGB8 limits: H %u..%u Hz, V %u..%u Hz, pixel %u Hz, TMDS %u Hz, SCDC %s.\n",
               limits.minimumHorizontal, limits.maximumHorizontal, limits.minimumVertical, limits.maximumVertical,
               limits.clock, limits.tmds, limits.scdc ? "advertised" : "not advertised");
        puts("PLL, PHY, scanout, bandwidth, infoframes, SCDC negotiation and receiver lock remain unverified.");
    } else puts("Range/link/clock limits are not checked (use --pi5-rgb8 for conservative metadata/register checks).");
    printf("Skipped %u unsupported/invalid detailed timings and %u unknown extensions.\n", timings.skipped, timings.unknown);
    if (width) {
        const Timing *chosen = chooseTiming(&timings, width, height);
        if (!chosen) { fprintf(stderr, "no supported detailed timing for %u x %u; other advertised formats may exist\n", width, height); return 1; }
        printTiming(chosen);
        return preflight && !printPreflight(chosen, &limits) ? 1 : 0;
    }
    unsigned passed = 0;
    for (unsigned index = 0; index < timings.count; index++) {
        printTiming(&timings.timings[index]);
        if (!preflight || printPreflight(&timings.timings[index], &limits)) passed++;
    }
    return passed ? 0 : 1;
}

