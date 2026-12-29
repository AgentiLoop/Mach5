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
int main(int count, char **arguments) {
    CHECK(count == 4);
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
