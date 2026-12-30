// Bounded, self-contained MP4 video input, including single-track movie fragments with
// moof-relative addressing and explicit decode times. No audio, MSE, seeking, encryption,
// external data or changing sample descriptions. One avc1/hvc1 video track; one rate-1 edit
// may shift composition timestamps without trimming samples or changing the duration.
// The file's bytes are borrowed and must stay unchanged until closeMp4Video. Samples stay in
// decode order; their presentation times may differ. Configuration and packets use MediaVideo.h.
// Tables follow ISO BMFF and Apple's QuickTime File Format sample-atom documentation.
#ifndef WEB_MP4_H
#define WEB_MP4_H
#include <stdlib.h>
#include <string.h>
#include "MediaVideo.h"

#define MP4_FILE_LIMIT (256u << 20)
#define MP4_SAMPLE_LIMIT 1000000u
#define MP4_TYPE(a,b,c,d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))
typedef struct { const uint8_t *bytes; size_t length; } Mp4Box;
typedef struct { uint32_t offset, size, duration; int64_t decodeTime, presentationTime; } Mp4Sample;
typedef struct {
    uint32_t trackID, sequence;
    uint64_t decodeEnd;
    int started;
    uint8_t defaults[24];
} Mp4Continuation;
typedef struct {
    const uint8_t *bytes;
    Mp4Sample *samples;
    uint32_t count, timescale, width, height, configurationBytes;
    uint8_t configuration[MEDIA_VIDEO_LONGEST_CONFIG];
    Mp4Continuation continuation;
} Mp4Video;

static inline uint32_t mp4Word(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline uint32_t mp4Short(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline uint64_t mp4Wide(const uint8_t *p) { return (uint64_t)mp4Word(p) << 32 | mp4Word(p + 4); }
static inline void mp4Put(uint8_t *p, uint64_t word, unsigned count) { for (unsigned i = 0; i < count; i++) { p[i] = (uint8_t)word; word >>= 8; } }
// 1: a box, 0: end, -1: truncated or invalid. No pointer is advanced before its size is checked.
static inline int mp4Next(Mp4Box *in, Mp4Box *box, uint32_t *kind) {
    if (!in->length) return 0;
    if (in->length < 8) return -1;
    uint64_t size = mp4Word(in->bytes);
    size_t header = 8;
    if (size == 1) { if (in->length < 16) return -1; size = mp4Wide(in->bytes + 8); header = 16; }
    else if (!size) size = in->length;
    if (size < header || size > in->length) return -1;
    *kind = mp4Word(in->bytes + 4);
    *box = (Mp4Box){ in->bytes + header, (size_t)size - header };
    in->bytes += (size_t)size; in->length -= (size_t)size;
    return 1;
}
static inline int mp4Child(Mp4Box in, uint32_t wanted, Mp4Box *out) {
    Mp4Box box; uint32_t kind; int state, found = 0; unsigned count = 0;
    *out = (Mp4Box){ 0 };
    while ((state = mp4Next(&in, &box, &kind)) == 1) {
        if (++count > 4096) return -1;
        if (kind == wanted) { if (found) return -1; *out = box; found = 1; }
    }
    return state < 0 ? -1 : found;
}
static inline int mp4Table(Mp4Box box, uint32_t stride, uint32_t *count) {
    if (box.length < 8 || mp4Word(box.bytes)) return 0;
    *count = mp4Word(box.bytes + 4);
    return *count <= MP4_SAMPLE_LIMIT && box.length - 8 == (uint64_t)*count * stride;
}
static inline int mp4Parameter(Mp4Video *video, Mp4Box *in, unsigned *count) {
    if (in->length < 2) return 0;
    uint32_t size = mp4Short(in->bytes);
    if (!size || size > in->length - 2 || *count == MEDIA_VIDEO_MOST_PARAMETERS ||
        size + 4 > MEDIA_VIDEO_LONGEST_CONFIG - video->configurationBytes) return 0;
    mp4Put(video->configuration + video->configurationBytes, size, 4);
    memcpy(video->configuration + video->configurationBytes + 4, in->bytes + 2, size);
    video->configurationBytes += size + 4; ++*count;
    in->bytes += size + 2; in->length -= size + 2;
    return 1;
}
static inline int mp4Configuration(Mp4Video *video, Mp4Box box, int hevc) {
    if (box.length < (hevc ? 23u : 7u) || box.bytes[0] != 1) return 0;
    unsigned nalLength = (box.bytes[hevc ? 21 : 4] & 3u) + 1, count = 0;
    if (nalLength == 3) return 0;
    video->configurationBytes = MEDIA_VIDEO_CONFIG_BYTES;
    if (hevc) {
        unsigned arrays = box.bytes[22]; box.bytes += 23; box.length -= 23;
        for (unsigned i = 0; i < arrays; i++) {
            if (box.length < 3) return 0;
            unsigned type = box.bytes[0] & 63u, number = mp4Short(box.bytes + 1);
            if (type != 32 && type != 33 && type != 34) return 0;
            box.bytes += 3; box.length -= 3;
            for (unsigned j = 0; j < number; j++) if (!mp4Parameter(video, &box, &count)) return 0;
        }
    } else {
        unsigned profile = box.bytes[1], number = box.bytes[5] & 31u;
        box.bytes += 6; box.length -= 6;
        if (!number) return 0;
        for (unsigned i = 0; i < number; i++) if (!mp4Parameter(video, &box, &count)) return 0;
        if (!box.length || !(number = box.bytes[0])) return 0;
        box.bytes++; box.length--;
        for (unsigned i = 0; i < number; i++) if (!mp4Parameter(video, &box, &count)) return 0;
        if (box.length) {
            if ((profile != 100 && profile != 110 && profile != 122 && profile != 144) || box.length < 4) return 0;
            number = box.bytes[3]; box.bytes += 4; box.length -= 4;
            for (unsigned i = 0; i < number; i++) if (!mp4Parameter(video, &box, &count)) return 0;
        }
    }
    if (box.length || !count) return 0;
    uint32_t words[6] = { MEDIA_VIDEO_VERSION, video->configurationBytes, hevc ? MediaVideoHEVC : MediaVideoH264, nalLength, count, 0 };
    for (unsigned i = 0; i < 6; i++) mp4Put(video->configuration + i * 4, words[i], 4);
    return 1;
}
static inline void closeMp4Video(Mp4Video *video) { if (video) { free(video->samples); free(video); } }
// Each fragment is independent of file offsets outside this buffer. Only one traf is accepted;
// base-data-offset and implicit decode times are deliberately unsupported. Two passes bound
// allocation before materializing samples, including runs using only default values.
static inline int mp4Fragments(Mp4Video *video, size_t length, const Mp4Box *data, uint32_t dataCount) {
    Mp4Continuation continuation = video->continuation;
    Mp4Box defaults = { continuation.defaults, sizeof continuation.defaults };
    uint32_t total = 0;
    for (unsigned pass = 0; pass < 2; pass++) {
        Mp4Box file = { video->bytes, length }, fragment;
        uint32_t kind, made = 0, previousSequence = continuation.sequence;
        uint64_t previousEnd = continuation.decodeEnd;
        int state, started = continuation.started;
        while (file.length) {
            size_t base = (size_t)(file.bytes - video->bytes);
            if (mp4Next(&file, &fragment, &kind) != 1) return 0;
            if (kind != MP4_TYPE('m','o','o','f')) continue;
            Mp4Box header, track, decode, child;
            if (mp4Child(fragment, MP4_TYPE('m','f','h','d'), &header) != 1 || header.length != 8 || mp4Word(header.bytes)) return 0;
            uint32_t sequence = mp4Word(header.bytes + 4);
            if (started && sequence <= previousSequence) return 0;
            previousSequence = sequence;
            if (mp4Child(fragment, MP4_TYPE('t','r','a','f'), &track) != 1 ||
                mp4Child(track, MP4_TYPE('t','f','h','d'), &header) != 1 || header.length < 8 ||
                mp4Word(header.bytes + 4) != continuation.trackID ||
                mp4Child(track, MP4_TYPE('t','f','d','t'), &decode) != 1 || decode.length < 8) return 0;
            uint32_t flags = mp4Word(header.bytes);
            if (flags & ~0x02003Au) return 0;
            size_t at = 8;
            uint32_t duration = mp4Word(defaults.bytes + 12), size = mp4Word(defaults.bytes + 16), sampleFlags = mp4Word(defaults.bytes + 20);
            if (flags & 2) { if (header.length - at < 4 || mp4Word(header.bytes + at) != 1) return 0; at += 4; }
            if (flags & 8) { if (header.length - at < 4) return 0; duration = mp4Word(header.bytes + at); at += 4; }
            if (flags & 16) { if (header.length - at < 4) return 0; size = mp4Word(header.bytes + at); at += 4; }
            if (flags & 32) { if (header.length - at < 4) return 0; sampleFlags = mp4Word(header.bytes + at); at += 4; }
            if (at != header.length || (mp4Word(decode.bytes) != 0 && mp4Word(decode.bytes) != 0x01000000) ||
                decode.length != (decode.bytes[0] ? 12u : 8u)) return 0;
            uint64_t clock = decode.bytes[0] ? mp4Wide(decode.bytes + 4) : mp4Word(decode.bytes + 4);
            if (clock > INT64_MAX || (started && clock < previousEnd)) return 0;
            uint64_t offset = 0;
            unsigned runs = 0;
            while ((state = mp4Next(&track, &child, &kind)) == 1) {
                if (kind == MP4_TYPE('s','e','n','c') || kind == MP4_TYPE('s','a','i','z') ||
                    kind == MP4_TYPE('s','a','i','o') || kind == MP4_TYPE('s','b','g','p') || kind == MP4_TYPE('s','g','p','d')) return 0;
                if (kind != MP4_TYPE('t','r','u','n')) continue;
                if (++runs > 4096 || child.length < 8) return 0;
                uint32_t fields = mp4Word(child.bytes), count = mp4Word(child.bytes + 4);
                if ((fields & ~0x01000F05u) || !count || count > MP4_SAMPLE_LIMIT - made ||
                    ((fields & 4) && (fields & 0x400))) return 0;
                at = 8;
                if (fields & 1) {
                    if (child.length - at < 4) return 0;
                    uint32_t raw = mp4Word(child.bytes + at); at += 4;
                    int64_t relative = raw > INT32_MAX ? (int64_t)raw - 0x100000000LL : raw;
                    int64_t absolute = (int64_t)base + relative;
                    if (absolute < 0) return 0;
                    offset = (uint64_t)absolute;
                } else if (runs == 1) return 0;
                uint32_t firstFlags = sampleFlags;
                if (fields & 4) { if (child.length - at < 4) return 0; firstFlags = mp4Word(child.bytes + at); at += 4; }
                unsigned stride = ((fields & 0x100) ? 4 : 0) + ((fields & 0x200) ? 4 : 0) +
                    ((fields & 0x400) ? 4 : 0) + ((fields & 0x800) ? 4 : 0);
                if (child.length - at != (uint64_t)count * stride) return 0;
                for (uint32_t i = 0; i < count; i++, made++) {
                    uint32_t span = duration, bytes = size, attributes = i ? sampleFlags : firstFlags;
                    int64_t composition = 0;
                    if (fields & 0x100) { span = mp4Word(child.bytes + at); at += 4; }
                    if (fields & 0x200) { bytes = mp4Word(child.bytes + at); at += 4; }
                    if (fields & 0x400) { attributes = mp4Word(child.bytes + at); at += 4; }
                    if (fields & 0x800) {
                        uint32_t raw = mp4Word(child.bytes + at); at += 4;
                        composition = (fields & 0x01000000) && raw > INT32_MAX ? (int64_t)raw - 0x100000000LL : raw;
                    }
                    if (!span || !bytes || bytes > MEDIA_VIDEO_LONGEST_FRAME - MEDIA_VIDEO_FRAME_BYTES ||
                        offset > length || bytes > length - offset || clock > (uint64_t)INT64_MAX - span ||
                        (composition > 0 && clock > (uint64_t)(INT64_MAX - composition)) ||
                        (!continuation.started && !made && ((attributes & 0x10000) || (attributes & 0x03000000) == 0x01000000))) return 0;
                    int inside = 0;
                    for (uint32_t part = 0; part < dataCount; part++) {
                        size_t start = (size_t)(data[part].bytes - video->bytes);
                        if (offset >= start && offset - start <= data[part].length && bytes <= data[part].length - (offset - start)) { inside = 1; break; }
                    }
                    if (!inside) return 0;
                    if (pass) video->samples[made] = (Mp4Sample){ (uint32_t)offset, bytes, span, (int64_t)clock, (int64_t)clock + composition };
                    offset += bytes; clock += span;
                }
            }
            if (state < 0 || !runs) return 0;
            previousEnd = clock; started = 1;
        }
        if (!pass) {
            if (!made) return 0;
            total = made;
            video->samples = calloc(total, sizeof *video->samples);
            if (!video->samples) return 0;
        } else {
            if (made != total) return 0;
            video->continuation.sequence = previousSequence;
            video->continuation.decodeEnd = previousEnd;
            video->continuation.started = started;
        }
    }
    video->count = total;
    return 1;
}
// NULL: malformed, unsupported, over a resource limit, or no memory. No partial output escapes.
static inline Mp4Video *mp4OpenInput(const void *bytes, size_t length, int initialization) {
    if (!bytes || length > MP4_FILE_LIMIT || length < 8) return NULL;
    Mp4Video *video = calloc(1, sizeof *video);
    if (!video) return NULL;
    video->bytes = bytes;
    Mp4Box file = { bytes, length }, moov = { 0 }, data[64], box, track = { 0 }, media, table, edits = { 0 }, extends;
    uint32_t kind, dataCount = 0, boxCount = 0, movieScale = 0, fragments = 0, tracks = 0; int state;
    while ((state = mp4Next(&file, &box, &kind)) == 1) {
        if (++boxCount > 4096) goto bad;
        if (kind == MP4_TYPE('m','o','o','f')) { if (!moov.bytes) goto bad; fragments++; }
        if (kind == MP4_TYPE('m','o','o','v')) { if (moov.bytes) goto bad; moov = box; }
        if (kind == MP4_TYPE('m','d','a','t')) { if (dataCount == 64) goto bad; data[dataCount++] = box; }
    }
    if (state < 0 || !moov.bytes || (!initialization && !dataCount) || (initialization && (dataCount || fragments))) goto bad;
    int fragmented = mp4Child(moov, MP4_TYPE('m','v','e','x'), &extends);
    if (fragmented < 0 || (!fragmented && (fragments || initialization))) goto bad;
    if (mp4Child(moov, MP4_TYPE('m','v','h','d'), &box) != 1 || box.length < 20 || box.bytes[0] > 1) goto bad;
    if (box.bytes[0] && box.length < 32) goto bad;
    movieScale = mp4Word(box.bytes + (box.bytes[0] ? 20 : 12));
    if (!movieScale) goto bad;
    file = moov; boxCount = 0;
    while ((state = mp4Next(&file, &box, &kind)) == 1) {
        if (++boxCount > 4096) goto bad;
        if (kind != MP4_TYPE('t','r','a','k')) continue;
        tracks++;
        Mp4Box mdia, handler;
        if (mp4Child(box, MP4_TYPE('m','d','i','a'), &mdia) != 1 ||
            mp4Child(mdia, MP4_TYPE('h','d','l','r'), &handler) != 1 || handler.length < 12) goto bad;
        if (mp4Word(handler.bytes + 8) == MP4_TYPE('v','i','d','e')) { if (track.bytes) goto bad; track = box; }
    }
    if (state < 0 || !track.bytes) goto bad;
    if (mp4Child(track, MP4_TYPE('e','d','t','s'), &edits) < 0 ||
        mp4Child(track, MP4_TYPE('m','d','i','a'), &media) != 1 ||
        mp4Child(media, MP4_TYPE('m','d','h','d'), &box) != 1 || box.length < 24 || box.bytes[0] > 1) goto bad;
    if (box.bytes[0] && box.length < 36) goto bad;
    video->timescale = mp4Word(box.bytes + (box.bytes[0] ? 20 : 12));
    if (!video->timescale || video->timescale > INT32_MAX) goto bad;
    if (mp4Child(media, MP4_TYPE('m','i','n','f'), &media) != 1) goto bad;
    Mp4Box dinf, dref, reference;
    uint32_t references;
    if (mp4Child(media, MP4_TYPE('d','i','n','f'), &dinf) != 1 ||
        mp4Child(dinf, MP4_TYPE('d','r','e','f'), &dref) != 1 || dref.length < 8 ||
        mp4Word(dref.bytes) || (references = mp4Word(dref.bytes + 4)) != 1) goto bad;
    dref.bytes += 8; dref.length -= 8;
    if (mp4Next(&dref, &reference, &kind) != 1 || dref.length || kind != MP4_TYPE('u','r','l',' ') ||
        reference.length != 4 || mp4Word(reference.bytes) != 1) goto bad;
    if (mp4Child(media, MP4_TYPE('s','t','b','l'), &table) != 1) goto bad;
    Mp4Box sizes, chunks, mapping, times, composition, sync, description;
    if (mp4Child(table, MP4_TYPE('s','t','s','z'), &sizes) != 1 || sizes.length < 12 || mp4Word(sizes.bytes) ||
        mp4Child(table, MP4_TYPE('s','t','s','c'), &mapping) != 1 ||
        mp4Child(table, MP4_TYPE('s','t','t','s'), &times) != 1 ||
        mp4Child(table, MP4_TYPE('c','t','t','s'), &composition) < 0 ||
        mp4Child(table, MP4_TYPE('s','t','s','s'), &sync) < 0 ||
        mp4Child(table, MP4_TYPE('s','t','s','d'), &description) != 1) goto bad;
    int wide = mp4Child(table, MP4_TYPE('c','o','6','4'), &chunks);
    if (wide < 0) goto bad;
    if (wide) { if (mp4Child(table, MP4_TYPE('s','t','c','o'), &box) != 0) goto bad; }
    else if (mp4Child(table, MP4_TYPE('s','t','c','o'), &chunks) != 1) goto bad;
    if (description.length < 8 || mp4Word(description.bytes) || mp4Word(description.bytes + 4) != 1) goto bad;
    description.bytes += 8; description.length -= 8;
    if (mp4Next(&description, &box, &kind) != 1 || description.length || box.length < 78 || mp4Short(box.bytes + 6) != 1) goto bad;
    int hevc = kind == MP4_TYPE('h','v','c','1');
    if (!hevc && kind != MP4_TYPE('a','v','c','1')) goto bad;
    video->width = mp4Short(box.bytes + 24); video->height = mp4Short(box.bytes + 26);
    if (!video->width || !video->height) goto bad;
    box.bytes += 78; box.length -= 78;
    if (mp4Child(box, hevc ? MP4_TYPE('h','v','c','C') : MP4_TYPE('a','v','c','C'), &description) != 1 ||
        !mp4Configuration(video, description, hevc)) goto bad;
    uint32_t uniformSize = mp4Word(sizes.bytes + 4), chunkCount, mappingCount, timeCount;
    video->count = mp4Word(sizes.bytes + 8);
    if (fragmented) {
        if ((!initialization && !fragments) || tracks != 1 || edits.bytes || video->count || uniformSize || sizes.length != 12 || composition.bytes || sync.bytes ||
            !mp4Table(chunks, wide ? 8 : 4, &chunkCount) || chunkCount ||
            !mp4Table(mapping, 12, &mappingCount) || mappingCount || !mp4Table(times, 8, &timeCount) || timeCount ||
            mp4Child(track, MP4_TYPE('t','k','h','d'), &box) != 1 || box.length < 24 || box.bytes[0] > 1) goto bad;
        uint32_t trackID = mp4Word(box.bytes + (box.bytes[0] ? 20 : 12));
        Mp4Box defaults;
        if (!trackID || mp4Child(extends, MP4_TYPE('t','r','e','x'), &defaults) != 1 || defaults.length != 24 ||
            mp4Word(defaults.bytes) || mp4Word(defaults.bytes + 4) != trackID || mp4Word(defaults.bytes + 8) != 1) goto bad;
        video->continuation.trackID = trackID;
        memcpy(video->continuation.defaults, defaults.bytes, sizeof video->continuation.defaults);
        if (initialization) video->bytes = NULL;
        else if (!mp4Fragments(video, length, data, dataCount)) goto bad;
        return video;
    }
    if (!video->count || video->count > MP4_SAMPLE_LIMIT || sizes.length - 12 != (uniformSize ? 0 : (uint64_t)video->count * 4) ||
        !mp4Table(chunks, wide ? 8 : 4, &chunkCount) || !chunkCount ||
        !mp4Table(mapping, 12, &mappingCount) || !mappingCount ||
        !mp4Table(times, 8, &timeCount) || !timeCount) goto bad;
    video->samples = calloc(video->count, sizeof *video->samples);
    if (!video->samples) goto bad;
    uint32_t sample = 0, map = 0;
    for (uint32_t i = 0; i < mappingCount; i++) {
        const uint8_t *entry = mapping.bytes + 8 + i * 12;
        uint32_t first = mp4Word(entry);
        if (!first || first > chunkCount || (!i && first != 1) || (i && first <= mp4Word(entry - 12)) ||
            !mp4Word(entry + 4) || mp4Word(entry + 8) != 1) goto bad;
    }
    for (uint32_t chunk = 1; chunk <= chunkCount; chunk++) {
        if (map + 1 < mappingCount && chunk == mp4Word(mapping.bytes + 8 + (map + 1) * 12)) map++;
        uint32_t count = mp4Word(mapping.bytes + 12 + map * 12);
        if (count > video->count - sample) goto bad;
        const uint8_t *offsetBytes = chunks.bytes + 8 + (chunk - 1) * (wide ? 8 : 4);
        uint64_t offset = wide ? mp4Wide(offsetBytes) : mp4Word(offsetBytes);
        for (uint32_t i = 0; i < count; i++, sample++) {
            uint32_t size = uniformSize ? uniformSize : mp4Word(sizes.bytes + 12 + sample * 4);
            if (!size || size > MEDIA_VIDEO_LONGEST_FRAME - MEDIA_VIDEO_FRAME_BYTES || offset > length || size > length - offset) goto bad;
            int inside = 0;
            for (uint32_t part = 0; part < dataCount; part++) {
                size_t start = (size_t)(data[part].bytes - video->bytes);
                if (offset >= start && offset - start <= data[part].length && size <= data[part].length - (offset - start)) { inside = 1; break; }
            }
            if (!inside) goto bad;
            video->samples[sample].offset = (uint32_t)offset; video->samples[sample].size = size;
            offset += size;
        }
    }
    if (sample != video->count) goto bad;
    sample = 0; int64_t clock = 0;
    for (uint32_t i = 0; i < timeCount; i++) {
        uint32_t count = mp4Word(times.bytes + 8 + i * 8), duration = mp4Word(times.bytes + 12 + i * 8);
        if (!count || count > video->count - sample || !duration) goto bad;
        for (uint32_t j = 0; j < count; j++, sample++) {
            video->samples[sample].duration = duration;
            video->samples[sample].decodeTime = video->samples[sample].presentationTime = clock;
            clock += duration; // bounded by MP4_SAMPLE_LIMIT * UINT32_MAX, well below INT64_MAX
        }
    }
    if (sample != video->count) goto bad;
    if (composition.bytes) {
        if (composition.length < 8 || composition.bytes[0] > 1 || (mp4Word(composition.bytes) & 0xFFFFFF)) goto bad;
        uint32_t count = mp4Word(composition.bytes + 4);
        if (count > video->count || composition.length - 8 != (uint64_t)count * 8) goto bad;
        sample = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t run = mp4Word(composition.bytes + 8 + i * 8), raw = mp4Word(composition.bytes + 12 + i * 8);
            int64_t offset = composition.bytes[0] && raw > INT32_MAX ? (int64_t)raw - 0x100000000LL : (int64_t)raw;
            if (!run || run > video->count - sample) goto bad;
            for (uint32_t j = 0; j < run; j++, sample++) video->samples[sample].presentationTime += offset;
        }
        if (sample != video->count) goto bad;
    }
    if (sync.bytes) {
        uint32_t count, previous = 0;
        if (!mp4Table(sync, 4, &count) || !count || mp4Word(sync.bytes + 8) != 1) goto bad;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t number = mp4Word(sync.bytes + 8 + i * 4);
            if (number <= previous || number > video->count) goto bad;
            previous = number;
        }
    }
    if (edits.bytes) {
        if (mp4Child(edits, MP4_TYPE('e','l','s','t'), &box) != 1 || box.length < 8 ||
            box.bytes[0] > 1 || (mp4Word(box.bytes) & 0xFFFFFF) || mp4Word(box.bytes + 4) != 1) goto bad;
        int version = box.bytes[0];
        if (box.length != (version ? 28u : 20u)) goto bad;
        uint64_t duration = version ? mp4Wide(box.bytes + 8) : mp4Word(box.bytes + 8);
        uint64_t start = version ? mp4Wide(box.bytes + 16) : mp4Word(box.bytes + 12);
        if (start > (version ? (uint64_t)INT64_MAX : INT32_MAX) || mp4Word(box.bytes + (version ? 24 : 16)) != 0x10000 ||
            duration > UINT32_MAX || (uint64_t)clock > UINT64_MAX / movieScale || duration * video->timescale != (uint64_t)clock * movieScale) goto bad;
        if (start) for (uint32_t i = 0; i < video->count; i++) {
            Mp4Sample *sample = &video->samples[i];
            if (sample->presentationTime < (int64_t)start ||
                sample->presentationTime - (int64_t)start > clock - sample->duration) goto bad;
            sample->presentationTime -= (int64_t)start;
            sample->decodeTime -= (int64_t)start;
        }
    }
    return video;
bad:
    closeMp4Video(video);
    return NULL;
}
static inline Mp4Video *openMp4Video(const void *bytes, size_t length) { return mp4OpenInput(bytes, length, 0); }
// Owns all metadata; initialization bytes can be released immediately.
static inline Mp4Video *openMp4Initialization(const void *bytes, size_t length) { return mp4OpenInput(bytes, length, 1); }
// One complete moof/mdat pair, borrowed until close. Input metadata is unchanged on failure.
// Copy the returned continuation into the initialization after accepting a fragment.
static inline Mp4Video *openMp4Fragment(const Mp4Video *initialization, const void *bytes, size_t length) {
    if (!initialization || !initialization->continuation.trackID || !bytes || length > MP4_FILE_LIMIT) return NULL;
    Mp4Box input = { bytes, length }, fragment, data;
    uint32_t kind;
    if (mp4Next(&input, &fragment, &kind) != 1 || kind != MP4_TYPE('m','o','o','f') ||
        mp4Next(&input, &data, &kind) != 1 || kind != MP4_TYPE('m','d','a','t') || input.length) return NULL;
    Mp4Video *video = malloc(sizeof *video);
    if (!video) return NULL;
    *video = *initialization;
    video->samples = NULL; video->count = 0; video->bytes = bytes;
    if (!mp4Fragments(video, length, &data, 1)) { closeMp4Video(video); return NULL; }
    return video;
}
// 0: index out of range or too little room. No decoder state changes here, so Retry can reuse it.
static inline uint32_t mp4VideoPacket(const Mp4Video *video, uint32_t index, void *packet, uint32_t room) {
    if (!video || index >= video->count || !packet) return 0;
    const Mp4Sample *sample = &video->samples[index];
    uint32_t size = MEDIA_VIDEO_FRAME_BYTES + sample->size;
    if (size > room) return 0;
    uint8_t *out = packet;
    mp4Put(out, MEDIA_VIDEO_VERSION, 4); mp4Put(out + 4, size, 4);
    mp4Put(out + 8, (uint64_t)sample->presentationTime, 8); mp4Put(out + 16, (uint64_t)sample->decodeTime, 8);
    mp4Put(out + 24, sample->duration, 8); mp4Put(out + 32, video->timescale, 4);
    mp4Put(out + 36, MediaVideoHasDecodeTime | MediaVideoHasDuration, 4);
    memcpy(out + MEDIA_VIDEO_FRAME_BYTES, video->bytes + sample->offset, sample->size);
    return size;
}
// Incremental input owns one initialization and at most one moof/mdat pair. Zero-initialize
// before use. A ready fragment remains borrowed from this object until releaseMp4StreamFragment.
// Explicit box sizes only; unknown top-level boxes and changes of initialization are rejected.
#define MP4_STREAM_LIMIT (32u << 20)
typedef struct {
    uint8_t *bytes;
    size_t length, capacity, boxStart, target;
    Mp4Video *initialization, *fragment;
    int failed, finished;
} Mp4Stream;
static inline void closeMp4Stream(Mp4Stream *stream) {
    closeMp4Video(stream->fragment); closeMp4Video(stream->initialization);
    free(stream->bytes); memset(stream, 0, sizeof *stream);
}
static inline void releaseMp4StreamFragment(Mp4Stream *stream) {
    if (!stream->fragment) return;
    stream->initialization->continuation = stream->fragment->continuation;
    closeMp4Video(stream->fragment); stream->fragment = NULL;
    stream->length = stream->boxStart = stream->target = 0;
}
// Returns -1 on terminal failure, 0 for more input, 1 for a ready fragment. Reports the exact
// consumed prefix, including on failure. While ready, consumes nothing: the caller must retain
// the unconsumed suffix and release the fragment only after submitting all its packets.
static inline int appendMp4Stream(Mp4Stream *stream, const void *bytes, size_t length, size_t *consumed) {
    *consumed = 0;
    if (stream->failed) return -1;
    if (stream->fragment) return 1;
    if ((!bytes && length) || (stream->finished && length)) goto bad;
    const uint8_t *input = bytes;
    while (*consumed < length) {
        size_t available = stream->length - stream->boxStart;
        size_t header = 8, wanted;
        if (available >= 8 && mp4Word(stream->bytes + stream->boxStart) == 1) header = 16;
        if (available < header) wanted = stream->boxStart + header;
        else {
            if (!stream->target) {
                const uint8_t *box = stream->bytes + stream->boxStart;
                uint64_t size = header == 16 ? mp4Wide(box + 8) : mp4Word(box);
                if (size < header || size > MP4_STREAM_LIMIT - stream->boxStart) goto bad;
                uint32_t kind = mp4Word(box + 4);
                if (stream->boxStart) {
                    if (kind != MP4_TYPE('m','d','a','t')) goto bad;
                } else if (kind == MP4_TYPE('m','o','o','v')) {
                    if (stream->initialization) goto bad;
                } else if (kind == MP4_TYPE('m','o','o','f')) {
                    if (!stream->initialization) goto bad;
                } else if (kind != MP4_TYPE('f','t','y','p') && kind != MP4_TYPE('s','t','y','p') &&
                           kind != MP4_TYPE('s','i','d','x') && kind != MP4_TYPE('f','r','e','e') && kind != MP4_TYPE('s','k','i','p')) goto bad;
                stream->target = stream->boxStart + (size_t)size;
            }
            wanted = stream->target;
        }
        if (wanted > MP4_STREAM_LIMIT) goto bad;
        if (wanted > stream->capacity) {
            size_t capacity = stream->capacity ? stream->capacity : 4096;
            while (capacity < wanted) capacity *= 2;
            uint8_t *grown = realloc(stream->bytes, capacity);
            if (!grown) goto bad;
            stream->bytes = grown; stream->capacity = capacity;
        }
        size_t take = wanted - stream->length;
        if (take > length - *consumed) take = length - *consumed;
        memcpy(stream->bytes + stream->length, input + *consumed, take);
        stream->length += take; *consumed += take;
        // Inspect a completed header even if it is the last byte supplied in this call.
        if (!stream->target && stream->length == wanted) {
            available = stream->length - stream->boxStart;
            const uint8_t *box = stream->bytes + stream->boxStart;
            header = mp4Word(box) == 1 ? 16 : 8;
            if (available < header) continue;
            uint64_t size = header == 16 ? mp4Wide(box + 8) : mp4Word(box);
            if (size < header || size > MP4_STREAM_LIMIT - stream->boxStart) goto bad;
            // The next turn validates the kind and computes the body target. For empty boxes
            // there may be no next input byte, so process them here too.
            if (size != header) continue;
            stream->target = stream->length;
        }
        if (!stream->target || stream->length != stream->target) continue;
        uint32_t kind = mp4Word(stream->bytes + stream->boxStart + 4);
        if (stream->boxStart) {
            if (kind != MP4_TYPE('m','d','a','t')) goto bad;
            stream->fragment = openMp4Fragment(stream->initialization, stream->bytes, stream->length);
            if (!stream->fragment) goto bad;
            return 1;
        }
        if (kind == MP4_TYPE('m','o','o','v')) {
            if (stream->initialization) goto bad;
            stream->initialization = openMp4Initialization(stream->bytes, stream->length);
            if (!stream->initialization) goto bad;
        } else if (kind == MP4_TYPE('m','o','o','f')) {
            if (!stream->initialization) goto bad;
            stream->boxStart = stream->length; stream->target = 0;
            continue;
        } else if (kind != MP4_TYPE('f','t','y','p') && kind != MP4_TYPE('s','t','y','p') &&
                   kind != MP4_TYPE('s','i','d','x') && kind != MP4_TYPE('f','r','e','e') && kind != MP4_TYPE('s','k','i','p')) goto bad;
        stream->length = stream->target = 0;
    }
    return 0;
bad:
    stream->failed = 1;
    return -1;
}
// 1: clean end, 0: release pending fragment first, -1: truncated/empty/failed stream.
static inline int finishMp4Stream(Mp4Stream *stream) {
    if (stream->failed) return -1;
    if (stream->fragment) return 0;
    if (stream->length || !stream->initialization || !stream->initialization->continuation.started) {
        stream->failed = 1; return -1;
    }
    stream->finished = 1;
    return 1;
}
#endif
