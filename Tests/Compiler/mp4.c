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
static void compareStreamFragment(Mp4Stream *stream, const Mp4Video *whole, uint32_t *sample) {
    CHECK(stream->fragment && stream->fragment->count && stream->capacity <= MP4_STREAM_LIMIT);
    CHECK(stream->fragment->configurationBytes == whole->configurationBytes &&
        !memcmp(stream->fragment->configuration, whole->configuration, whole->configurationBytes));
    for (uint32_t i = 0; i < stream->fragment->count; i++, (*sample)++) {
        CHECK(*sample < whole->count);
        uint32_t size = MEDIA_VIDEO_FRAME_BYTES + whole->samples[*sample].size;
        uint8_t *a = malloc(size), *b = malloc(size); CHECK(a && b);
        CHECK(mp4VideoPacket(stream->fragment, i, a, size) == size);
        CHECK(mp4VideoPacket(whole, *sample, b, size) == size && !memcmp(a, b, size));
        free(a); free(b);
    }
    size_t used = 99;
    const uint8_t *kept = stream->fragment->bytes;
    CHECK(appendMp4Stream(stream, "unused", 6, &used) == 1 && !used && stream->fragment->bytes == kept);
    CHECK(finishMp4Stream(stream) == 0);
    releaseMp4StreamFragment(stream);
    CHECK(!stream->fragment && !stream->length && !stream->boxStart);
}
static void checkStream(uint8_t *bytes, uint32_t length, const Mp4Video *whole) {
    const uint32_t chunks[] = { 1, 2, 7, 8, 15, 16, 31, 4096, UINT32_MAX };
    for (unsigned i = 0; i < sizeof chunks / sizeof chunks[0]; i++) {
        Mp4Stream stream = { 0 }; uint32_t sample = 0; size_t at = 0, used;
        CHECK(appendMp4Stream(&stream, NULL, 0, &used) == 0 && !used);
        while (at < length) {
            size_t amount = length - at; if (amount > chunks[i]) amount = chunks[i];
            int state = appendMp4Stream(&stream, bytes + at, amount, &used);
            CHECK(state >= 0 && used && used <= amount); at += used;
            if (state == 1) compareStreamFragment(&stream, whole, &sample);
        }
        CHECK(sample == whole->count && finishMp4Stream(&stream) == 1 && finishMp4Stream(&stream) == 1);
        CHECK(appendMp4Stream(&stream, bytes, 1, &used) == -1 && !used);
        closeMp4Stream(&stream); CHECK(!stream.bytes && !stream.initialization);
    }
    // Every split, and every truncated prefix. End is valid only at complete media boundaries.
    for (uint32_t cut = 0; cut <= length; cut++) {
        Mp4Stream stream = { 0 }; uint32_t sample = 0; size_t at = 0, used;
        while (at < cut) {
            int state = appendMp4Stream(&stream, bytes + at, cut - at, &used);
            CHECK(state >= 0 && used); at += used;
            if (state == 1) compareStreamFragment(&stream, whole, &sample);
        }
        int complete = !stream.length && sample;
        // A copy permits testing end-of-input without changing the original stream state.
        Mp4Stream ending = stream;
        CHECK(finishMp4Stream(&ending) == (complete ? 1 : -1));
        while (at < length) {
            int state = appendMp4Stream(&stream, bytes + at, length - at, &used);
            CHECK(state >= 0 && used); at += used;
            if (state == 1) compareStreamFragment(&stream, whole, &sample);
        }
        CHECK(sample == whole->count && finishMp4Stream(&stream) == 1);
        closeMp4Stream(&stream);
    }
    Mp4Box input = { bytes, length }, box; uint32_t kind, initLength = 0, firstLength = 0;
    while (mp4Next(&input, &box, &kind) == 1) {
        if (kind == MP4_TYPE('m','o','o','f') && !initLength) initLength = (uint32_t)(box.bytes - bytes - 8);
        if (kind == MP4_TYPE('m','d','a','t')) { firstLength = (uint32_t)(input.bytes - bytes) - initLength; break; }
    }
    CHECK(initLength && firstLength);
    uint8_t *copy = malloc(initLength); CHECK(copy); memcpy(copy, bytes, initLength);
    Mp4Video *init = openMp4Initialization(copy, initLength); CHECK(init && !init->bytes && !init->samples);
    memset(copy, 0, initLength); free(copy); // no borrowed initialization pointers
    Mp4Video *first = openMp4Fragment(init, bytes + initLength, firstLength); CHECK(first);
    init->continuation = first->continuation; closeMp4Video(first);
    Mp4Continuation saved = init->continuation;
    CHECK(!openMp4Fragment(init, bytes + initLength, firstLength)); // replay
    CHECK(!memcmp(&saved, &init->continuation, sizeof saved));
    uint8_t *fragment = malloc(firstLength); CHECK(fragment); memcpy(fragment, bytes + initLength, firstLength);
    Mp4Box moof = child((Mp4Box){ fragment, firstLength }, "moof");
    uint8_t *sequence = (uint8_t *)child(moof, "mfhd").bytes + 4;
    uint8_t *decode = (uint8_t *)child(child(moof, "traf"), "tfdt").bytes;
    putBig(sequence, saved.sequence + 1);
    CHECK(!openMp4Fragment(init, fragment, firstLength)); // decode overlap despite increasing sequence
    CHECK(!memcmp(&saved, &init->continuation, sizeof saved));
    closeMp4Video(init);
    Mp4Stream longStream = { 0 }; size_t used;
    CHECK(appendMp4Stream(&longStream, bytes, initLength, &used) == 0 && used == initLength);
    uint64_t clock = 0;
    size_t capacity = 0;
    for (uint32_t i = 0; i < 96; i++) {
        putBig(sequence, i + 1);
        CHECK(decode[0] == 1); putBig(decode + 4, (uint32_t)(clock >> 32)); putBig(decode + 8, (uint32_t)clock);
        CHECK(appendMp4Stream(&longStream, fragment, firstLength, &used) == 1 && used == firstLength);
        clock = longStream.fragment->continuation.decodeEnd;
        if (!i) capacity = longStream.capacity;
        CHECK(longStream.capacity == capacity); // no accumulation or 64-mdat whole-file limit
        releaseMp4StreamFragment(&longStream);
    }
    CHECK(finishMp4Stream(&longStream) == 1); closeMp4Stream(&longStream); free(fragment);
    const uint32_t sizes[] = { 0, 7, MP4_STREAM_LIMIT + 1, UINT32_MAX };
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        uint8_t header[8] = { 0, 0, 0, 0, 'f', 'r', 'e', 'e' }; putBig(header, sizes[i]);
        Mp4Stream stream = { 0 };
        CHECK(appendMp4Stream(&stream, header, sizeof header, &used) == -1 && stream.capacity <= 4096);
        CHECK(appendMp4Stream(&stream, bytes, length, &used) == -1 && !used);
        CHECK(finishMp4Stream(&stream) == -1); closeMp4Stream(&stream);
    }
    uint8_t extended[16] = { 0, 0, 0, 1, 'f', 'r', 'e', 'e', 0, 0, 0, 0, 0, 0, 0, 16 };
    Mp4Stream stream = { 0 };
    for (unsigned i = 0; i < sizeof extended; i++) CHECK(appendMp4Stream(&stream, extended + i, 1, &used) == 0 && used == 1);
    CHECK(!stream.length && finishMp4Stream(&stream) == -1); closeMp4Stream(&stream);
    extended[8] = 1;
    CHECK(appendMp4Stream(&stream, extended, sizeof extended, &used) == -1); closeMp4Stream(&stream);
    CHECK(appendMp4Stream(&stream, bytes + initLength, firstLength, &used) == -1); closeMp4Stream(&stream);
    CHECK(appendMp4Stream(&stream, bytes, initLength, &used) == 0);
    CHECK(appendMp4Stream(&stream, bytes, initLength, &used) == -1); closeMp4Stream(&stream);
    puts("mp4: incremental splits, packets, backpressure, ordering, truncation, bounded storage OK");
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
    checkStream(out.bytes, out.length, video);
    closeMp4Video(video);
    if (path) { FILE *file = fopen(path, "wb"); CHECK(file && fwrite(out.bytes, 1, out.length, file) == out.length && !fclose(file)); }
    checkFragmentDamage(out.bytes, out.length); free(out.bytes);
    puts("mp4: fragments, defaults, multiple runs, signed timestamps, malformed input OK");
}
static void shiftedMovie(MovieBytes *out, Mp4Box input, const Mp4Video *video, unsigned version, unsigned depth) {
    CHECK(depth < 8);
    Mp4Box box; uint32_t kind; int state;
    while ((state = mp4Next(&input, &box, &kind)) == 1) {
        if (kind == MP4_TYPE('e','d','t','s') || kind == MP4_TYPE('c','t','t','s')) continue;
        uint32_t start = out->length;
        movieWord(out, 0); movieWord(out, kind);
        if (kind == MP4_TYPE('m','o','o','v') || kind == MP4_TYPE('t','r','a','k') ||
            kind == MP4_TYPE('m','d','i','a') || kind == MP4_TYPE('m','i','n','f') || kind == MP4_TYPE('s','t','b','l')) {
            shiftedMovie(out, box, video, version, depth + 1);
            if (kind == MP4_TYPE('t','r','a','k')) {
                uint32_t edits = beginBox(out, "edts"), list = beginBox(out, "elst");
                movieWord(out, version << 24); movieWord(out, 1);
                if (version) movieWord(out, 0);
                movieWord(out, video->count * video->samples[0].duration);
                if (version) movieWord(out, 0);
                movieWord(out, 1024); movieWord(out, 0x10000);
                endBox(out, list); endBox(out, edits);
            } else if (kind == MP4_TYPE('s','t','b','l')) {
                uint32_t composition = beginBox(out, "ctts");
                movieWord(out, 0); movieWord(out, 1);
                movieWord(out, video->count); movieWord(out, 1024);
                endBox(out, composition);
            }
        } else appendMovie(out, box.bytes, (uint32_t)box.length);
        endBox(out, start);
    }
    CHECK(state == 0);
}
static void checkEdits(uint8_t *bytes, uint32_t length, const Mp4Video *original) {
    for (unsigned version = 0; version <= 1; version++) {
        MovieBytes out = { malloc(1u << 20), 0 }; CHECK(out.bytes);
        appendMovie(&out, bytes, length);
        Mp4Box old = child((Mp4Box){ out.bytes, length }, "moov");
        putBig((uint8_t *)old.bytes - 4, MP4_TYPE('f','r','e','e'));
        Mp4Box moov = child((Mp4Box){ bytes, length }, "moov");
        shiftedMovie(&out, (Mp4Box){ moov.bytes - 8, moov.length + 8 }, original, version, 0);
        moov = child((Mp4Box){ out.bytes, out.length }, "moov");
        uint8_t *header = (uint8_t *)child(moov, "mvhd").bytes;
        putBig(header + (header[0] ? 20 : 12), original->timescale);
        Mp4Box track = child(moov, "trak"), edit = child(child(track, "edts"), "elst");
        Mp4Box table = child(child(child(track, "mdia"), "minf"), "stbl");
        uint8_t *composition = (uint8_t *)child(table, "ctts").bytes;
        Mp4Video *video = openMp4Video(out.bytes, out.length);
        CHECK(video && video->count == original->count);
        uint8_t *packet = malloc(MEDIA_VIDEO_LONGEST_FRAME); CHECK(packet);
        for (uint32_t i = 0; i < video->count; i++) {
            CHECK(video->samples[i].presentationTime == original->samples[i].decodeTime);
            CHECK(video->samples[i].decodeTime == original->samples[i].decodeTime - 1024);
            CHECK(mp4VideoPacket(video, i, packet, MEDIA_VIDEO_LONGEST_FRAME));
            MediaVideoFrame frame; memcpy(&frame, packet, sizeof frame);
            CHECK(frame.presentationTime == video->samples[i].presentationTime);
            CHECK(frame.decodeTime == video->samples[i].decodeTime);
        }
        free(packet); closeMp4Video(video);
        refuseWord(out.bytes, out.length, edit.bytes + 4, 2);
        refuseWord(out.bytes, out.length, edit.bytes + (version ? 24 : 16), 0x20000);
        refuseWord(out.bytes, out.length, edit.bytes + (version ? 12 : 8), 1);
        refuseWord(out.bytes, out.length, edit.bytes + (version ? 20 : 12), 1025);
        refuseWord(out.bytes, out.length, edit.bytes + (version ? 20 : 12), 1023);
        refuseWord(out.bytes, out.length, composition + 12, 0);
        putBig(composition, 0x01000000);
        refuseWord(out.bytes, out.length, composition + 12, UINT32_MAX);
        putBig(composition, 0);
        if (version) refuseWord(out.bytes, out.length, edit.bytes + 16, 0x80000000);
        else {
            putBig(composition + 12, 0x80000000);
            refuseWord(out.bytes, out.length, edit.bytes + 12, 0x80000000);
        }
        free(out.bytes);
    }
    puts("mp4: edit offsets, negative decode times, packet timestamps, invalid edits OK");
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
    checkEdits(bytes, (uint32_t)length, video);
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
