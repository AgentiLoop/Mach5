// Reads original silent MP4 fixtures, checks their packets against independently encoded samples,
// and writes the fixture that video.c decodes and compares with the reference pixels in X51.
// Also runs on the host with address/undefined-behavior sanitizers.
#include <stdio.h>
#include "Mp4.h"

#define CHECK(condition) do { if (!(condition)) { printf("mp4 failed at %d\n", __LINE__); exit(1); } } while (0)
static void putBig(uint8_t *p, uint32_t value) { for (int i = 3; i >= 0; i--) { p[i] = (uint8_t)value; value >>= 8; } }
static uint8_t *readPart(FILE *file, uint32_t *size) {
    CHECK(fread(size, 4, 1, file) == 1 && *size && *size <= MEDIA_VIDEO_LONGEST_FRAME);
    uint8_t *bytes = malloc(*size);
    CHECK(bytes && fread(bytes, 1, *size, file) == *size);
    return bytes;
}
static void writePart(FILE *file, const void *bytes, uint32_t size) {
    CHECK(fwrite(&size, 4, 1, file) == 1 && fwrite(bytes, 1, size, file) == size);
}
static Mp4Box child(Mp4Box box, const char *name) {
    Mp4Box found;
    CHECK(mp4Child(box, mp4Word((const uint8_t *)name), &found) == 1);
    return found;
}
static void refuseWord(uint8_t *bytes, size_t size, const uint8_t *at, uint32_t value) {
    uint8_t *where = bytes + (at - bytes);
    uint32_t saved = mp4Word(where);
    putBig(where, value);
    Mp4Video *video = openMp4Video(bytes, size);
    CHECK(!video);
    putBig(where, saved);
}
static void checkDamage(uint8_t *bytes, size_t size) {
    CHECK(!openMp4Video(NULL, size) && !openMp4Video(bytes, MP4_FILE_LIMIT + 1u));
    Mp4Box file = { bytes, size }, moov = child(file, "moov"), track = child(moov, "trak");
    Mp4Box media = child(track, "mdia"), minf = child(media, "minf"), table = child(minf, "stbl");
    Mp4Box sizes = child(table, "stsz"), mapping = child(table, "stsc"), times = child(table, "stts");
    refuseWord(bytes, size, bytes, 7);
    refuseWord(bytes, size, moov.bytes - 4, MP4_TYPE('m','o','o','f'));
    refuseWord(bytes, size, child(media, "mdhd").bytes, 0x02000000);
    refuseWord(bytes, size, sizes.bytes + 8, MP4_SAMPLE_LIMIT + 1);
    refuseWord(bytes, size, sizes.bytes + 4, MEDIA_VIDEO_LONGEST_FRAME);
    refuseWord(bytes, size, mapping.bytes + 8, 0);
    refuseWord(bytes, size, mapping.bytes + 12, UINT32_MAX);
    refuseWord(bytes, size, mapping.bytes + 16, 2);
    refuseWord(bytes, size, times.bytes + 8, UINT32_MAX);
    refuseWord(bytes, size, times.bytes + 12, 0);
    Mp4Box chunks;
    int wide = mp4Child(table, MP4_TYPE('c','o','6','4'), &chunks);
    CHECK(wide >= 0);
    if (!wide) chunks = child(table, "stco");
    refuseWord(bytes, size, chunks.bytes + 8, UINT32_MAX);
    Mp4Box dref = child(child(minf, "dinf"), "dref");
    refuseWord(bytes, size, dref.bytes + 16, 0); // external URL
    Mp4Box description = child(table, "stsd"), sample = { description.bytes + 8, description.length - 8 }, entry;
    uint32_t kind;
    CHECK(mp4Next(&sample, &entry, &kind) == 1);
    refuseWord(bytes, size, entry.bytes - 4, MP4_TYPE('e','n','c','v'));
    // Truncations and deterministic bit changes must never read outside their supplied buffers.
    for (size_t length = 0; length < size; length++) {
        uint8_t *shorter = malloc(length ? length : 1);
        CHECK(shorter); memcpy(shorter, bytes, length);
        Mp4Video *video = openMp4Video(shorter, length);
        closeMp4Video(video); free(shorter);
    }
    for (size_t at = 0; at < size; at++) {
        bytes[at] ^= 0x80;
        Mp4Video *video = openMp4Video(bytes, size);
        closeMp4Video(video);
        bytes[at] ^= 0x80;
    }
    uint8_t extended[16] = { 0, 0, 0, 1, 'f', 'r', 'e', 'e', 0, 0, 0, 0, 0, 0, 0, 16 };
    Mp4Box input = { extended, sizeof extended }, output;
    CHECK(mp4Next(&input, &output, &kind) == 1 && !input.length && !output.length);
    extended[15] = 17; input = (Mp4Box){ extended, sizeof extended };
    CHECK(mp4Next(&input, &output, &kind) == -1);
}
typedef struct { uint8_t *bytes; uint32_t length; } MovieBytes;
static void appendMovie(MovieBytes *movie, const void *bytes, uint32_t size) {
    CHECK(size <= (1u << 20) - movie->length);
    memcpy(movie->bytes + movie->length, bytes, size); movie->length += size;
}
static void movieWord(MovieBytes *movie, uint32_t value) {
    uint8_t bytes[4]; putBig(bytes, value); appendMovie(movie, bytes, 4);
}
static uint32_t beginBox(MovieBytes *movie, const char *kind) {
    uint32_t at = movie->length; movieWord(movie, 0); appendMovie(movie, kind, 4); return at;
}
static void endBox(MovieBytes *movie, uint32_t at) { putBig(movie->bytes + at, movie->length - at); }
// Keep the original codec configuration, but replace all sample tables with empty tables.
static void initialization(MovieBytes *out, Mp4Box input, uint32_t trackID, uint32_t duration, unsigned depth) {
    CHECK(depth < 8);
    Mp4Box box; uint32_t kind; int state;
    while ((state = mp4Next(&input, &box, &kind)) == 1) {
        if (kind == MP4_TYPE('m','d','a','t') || kind == MP4_TYPE('e','d','t','s') ||
            kind == MP4_TYPE('c','t','t','s') || kind == MP4_TYPE('s','t','s','s')) continue;
        uint32_t start = out->length;
        movieWord(out, 0); movieWord(out, kind);
        if (kind == MP4_TYPE('m','o','o','v') || kind == MP4_TYPE('t','r','a','k') ||
            kind == MP4_TYPE('m','d','i','a') || kind == MP4_TYPE('m','i','n','f') || kind == MP4_TYPE('s','t','b','l')) {
            initialization(out, box, trackID, duration, depth + 1);
            if (kind == MP4_TYPE('m','o','o','v')) {
                uint32_t extends = beginBox(out, "mvex"), defaults = beginBox(out, "trex");
                movieWord(out, 0); movieWord(out, trackID); movieWord(out, 1);
                movieWord(out, duration); movieWord(out, 0); movieWord(out, 0);
                endBox(out, defaults); endBox(out, extends);
            }
        } else if (kind == MP4_TYPE('s','t','s','z')) {
            movieWord(out, 0); movieWord(out, 0); movieWord(out, 0);
        } else if (kind == MP4_TYPE('s','t','s','c') || kind == MP4_TYPE('s','t','t','s') ||
                   kind == MP4_TYPE('s','t','c','o') || kind == MP4_TYPE('c','o','6','4')) {
            movieWord(out, 0); movieWord(out, 0);
        } else appendMovie(out, box.bytes, (uint32_t)box.length);
        endBox(out, start);
    }
    CHECK(state == 0);
}
static void checkFragmentDamage(uint8_t *bytes, uint32_t length) {
    Mp4Box file = { bytes, length }, box, fragment = { 0 }; uint32_t kind;
    while (mp4Next(&file, &box, &kind) == 1) if (kind == MP4_TYPE('m','o','o','f')) { fragment = box; break; }
    CHECK(fragment.bytes);
    Mp4Box track = child(fragment, "traf"), header = child(track, "tfhd"), decode = child(track, "tfdt");
    // The first fragment has two runs, so find the first without the unique-child helper.
    Mp4Box run = { 0 };
    while (mp4Next(&track, &box, &kind) == 1) if (kind == MP4_TYPE('t','r','u','n')) { run = box; break; }
    CHECK(run.bytes);
    refuseWord(bytes, length, header.bytes + 4, 0);
    refuseWord(bytes, length, header.bytes, 0x020001); // unsupported absolute base
    refuseWord(bytes, length, decode.bytes, 0x02000000);
    refuseWord(bytes, length, decode.bytes - 4, MP4_TYPE('f','r','e','e')); // missing decode time
    refuseWord(bytes, length, run.bytes + 4, MP4_SAMPLE_LIMIT + 1);
    refuseWord(bytes, length, run.bytes + 8, 0); // points into moof, not media data
    refuseWord(bytes, length, run.bytes + 8, 0x80000000);
    refuseWord(bytes, length, run.bytes, 0x01000F05); // incompatible sample/first-sample flags
    refuseWord(bytes, length, run.bytes + 12, 0); // zero duration
    refuseWord(bytes, length, run.bytes + 16, MEDIA_VIDEO_LONGEST_FRAME);
    refuseWord(bytes, length, run.bytes + 20, 0x10000); // first sample is not a sync sample
    uint32_t saved = mp4Word((uint8_t *)run.bytes + 24);
    putBig((uint8_t *)run.bytes + 24, UINT32_MAX); // signed composition offset in version 1
    Mp4Video *negative = openMp4Video(bytes, length);
    CHECK(negative && negative->samples[0].presentationTime == -1);
    closeMp4Video(negative);
    putBig((uint8_t *)run.bytes + 24, saved);
    for (uint32_t cut = 0; cut < length; cut++) {
        uint8_t *shorter = malloc(cut ? cut : 1); CHECK(shorter);
        memcpy(shorter, bytes, cut); closeMp4Video(openMp4Video(shorter, cut)); free(shorter);
    }
    for (uint32_t at = 0; at < length; at++) {
        bytes[at] ^= 0x80; closeMp4Video(openMp4Video(bytes, length)); bytes[at] ^= 0x80;
    }
}
static void checkFragments(uint8_t *bytes, uint32_t length, const Mp4Video *original, const char *path) {
    MovieBytes out = { malloc(1u << 20), 0 }; CHECK(out.bytes);
    Mp4Box root = { bytes, length }, header = child(child(child(root, "moov"), "trak"), "tkhd");
    uint32_t trackID = mp4Word(header.bytes + (header.bytes[0] ? 20 : 12));
    initialization(&out, root, trackID, original->samples[0].duration, 0);
    // Three fragments: explicit fields, tfhd defaults, then trex defaults. The first uses
    // two runs, the second of which has no data offset (it follows the preceding run).
    for (uint32_t first = 0; first < original->count; first += 3) {
        uint32_t fragment = beginBox(&out, "moof"), sequence = beginBox(&out, "mfhd");
        movieWord(&out, 0); movieWord(&out, first / 3 + 1); endBox(&out, sequence);
        uint32_t track = beginBox(&out, "traf"), tfhd = beginBox(&out, "tfhd");
        movieWord(&out, first == 3 ? 0x02003A : 0x020000); movieWord(&out, trackID);
        if (first == 3) { movieWord(&out, 1); movieWord(&out, original->samples[first].duration); movieWord(&out, 1); movieWord(&out, 0); }
        endBox(&out, tfhd);
        uint32_t decode = beginBox(&out, "tfdt");
        movieWord(&out, first ? 0 : 0x01000000);
        if (!first) movieWord(&out, 0);
        movieWord(&out, (uint32_t)original->samples[first].decodeTime); endBox(&out, decode);
        uint32_t offsetPlace = 0;
        for (uint32_t runIndex = 0; runIndex < (first ? 1u : 2u); runIndex++) {
            uint32_t run = beginBox(&out, "trun"), count = first ? 3 : runIndex ? 2 : 1;
            movieWord(&out, (first ? 0x200 : 0x01000F00) | (runIndex ? 0 : 1)); movieWord(&out, count);
            if (!runIndex) { offsetPlace = out.length; movieWord(&out, 0); }
            for (uint32_t i = 0; i < count; i++) {
                const Mp4Sample *sample = &original->samples[first + (runIndex ? 1 : 0) + i];
                if (!first) movieWord(&out, sample->duration);
                movieWord(&out, sample->size);
                if (!first) { movieWord(&out, 0); movieWord(&out, (uint32_t)(sample->presentationTime - sample->decodeTime)); }
            }
            endBox(&out, run);
        }
        endBox(&out, track); endBox(&out, fragment);
        putBig(out.bytes + offsetPlace, out.length + 8 - fragment);
        uint32_t data = beginBox(&out, "mdat");
        for (uint32_t i = first; i < first + 3; i++) appendMovie(&out, bytes + original->samples[i].offset, original->samples[i].size);
        endBox(&out, data);
    }
    Mp4Video *video = openMp4Video(out.bytes, out.length);
    CHECK(video && video->count == original->count && video->timescale == original->timescale);
    CHECK(video->configurationBytes == original->configurationBytes && !memcmp(video->configuration, original->configuration, video->configurationBytes));
    for (uint32_t i = 0; i < video->count; i++) {
        const Mp4Sample *a = &video->samples[i], *b = &original->samples[i];
        CHECK(a->size == b->size && a->duration == b->duration && a->decodeTime == b->decodeTime && a->presentationTime == b->presentationTime);
        CHECK(!memcmp(out.bytes + a->offset, bytes + b->offset, a->size));
    }
    closeMp4Video(video);
    if (path) { FILE *file = fopen(path, "wb"); CHECK(file && fwrite(out.bytes, 1, out.length, file) == out.length && !fclose(file)); }
    checkFragmentDamage(out.bytes, out.length); free(out.bytes);
    puts("mp4: fragments, defaults, multiple runs, signed timestamps, malformed input OK");
}
int main(int count, char **arguments) {
    CHECK(count == 4 || count == 5);
    FILE *file = fopen(arguments[1], "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long length = ftell(file);
    CHECK(length > 0 && length < (1 << 20) && !fseek(file, 0, SEEK_SET));
    uint8_t *bytes = malloc((size_t)length);
    CHECK(bytes && fread(bytes, 1, (size_t)length, file) == (size_t)length);
    fclose(file);
    checkDamage(bytes, (size_t)length);
    Mp4Video *video = openMp4Video(bytes, (size_t)length);
    CHECK(video && video->count == 9 && video->width == 64 && video->height == 64);
    checkFragments(bytes, (uint32_t)length, video, count == 5 ? arguments[4] : NULL);
    FILE *reference = fopen(arguments[2], "rb"), *output = fopen(arguments[3], "wb");
    CHECK(reference && output);
    uint32_t size;
    uint8_t *expected = readPart(reference, &size);
    CHECK(size == video->configurationBytes && !memcmp(expected, video->configuration, size));
    writePart(output, video->configuration, video->configurationBytes); free(expected);
    uint8_t *packet = malloc(MEDIA_VIDEO_LONGEST_FRAME);
    CHECK(packet && !mp4VideoPacket(video, video->count, packet, MEDIA_VIDEO_LONGEST_FRAME));
    CHECK(!mp4VideoPacket(video, 0, packet, MEDIA_VIDEO_FRAME_BYTES));
    for (uint32_t i = 0; i < video->count; i++) {
        expected = readPart(reference, &size);
        uint32_t made = mp4VideoPacket(video, i, packet, MEDIA_VIDEO_LONGEST_FRAME);
        CHECK(made == size && !memcmp(packet + MEDIA_VIDEO_FRAME_BYTES, expected + MEDIA_VIDEO_FRAME_BYTES, size - MEDIA_VIDEO_FRAME_BYTES));
        MediaVideoFrame actual, wanted;
        memcpy(&actual, packet, sizeof actual); memcpy(&wanted, expected, sizeof wanted);
        CHECK(actual.version == wanted.version && actual.timescale && wanted.timescale);
        CHECK(actual.presentationTime * wanted.timescale == wanted.presentationTime * actual.timescale);
        CHECK(actual.duration * wanted.timescale == wanted.duration * actual.timescale);
        CHECK(actual.flags == (MediaVideoHasDecodeTime | MediaVideoHasDuration));
        CHECK(actual.decodeTime == (int64_t)i * actual.duration);
        writePart(output, packet, made); free(expected);
        expected = readPart(reference, &size);
        CHECK(size == 64 * 64 * 4);
        writePart(output, expected, size); free(expected);
    }
    CHECK(fgetc(reference) == EOF);
    fclose(reference); CHECK(!fclose(output));
    free(packet); closeMp4Video(video); free(bytes);
    puts("mp4: bounds, malformed input, configuration, samples, timestamps OK");
    return 0;
}
