// Bounded AAC-LC input for complete, self-contained MP4 files. The compressed bytes are
// borrowed until closeMp4Audio. No fragmented audio, encryption, external data, or rate edits.
// Packet times include a single edit's media start; negative times are decoder preroll.
#ifndef WEB_MP4_AUDIO_H
#define WEB_MP4_AUDIO_H
#include "Mp4.h"

#define MP4_AUDIO_PACKET_LIMIT (64u << 10)
typedef struct {
    const uint8_t *bytes;
    Mp4Sample *samples;
    uint32_t count, timescale, sampleRate, channels, configurationBytes;
    uint8_t configuration[5];
    uint64_t mediaStart, duration;       // in the audio timescale, after any edit
} Mp4Audio;

static inline void closeMp4Audio(Mp4Audio *audio) { if (audio) { free(audio->samples); free(audio); } }

// MPEG-4 descriptors have a tag and one to four base-128 length bytes, not atom headers.
static inline int mp4AudioDescriptor(Mp4Box *in, unsigned wanted, Mp4Box *out) {
    if (in->length < 2 || in->bytes[0] != wanted) return 0;
    size_t at = 1, length = 0;
    for (unsigned i = 0; i < 4; i++) {
        if (at == in->length) return 0;
        unsigned byte = in->bytes[at++];
        length = (length << 7) | (byte & 127);
        if (!(byte & 128)) {
            if (length > in->length - at) return 0;
            *out = (Mp4Box){ in->bytes + at, length };
            in->bytes += at + length; in->length -= at + length;
            return 1;
        }
    }
    return 0;
}

static inline int mp4AudioConfiguration(Mp4Audio *audio, Mp4Box box) {
    Mp4Box stream, decoder, configuration, sync;
    if (box.length < 4 || mp4Word(box.bytes)) return 0;
    box.bytes += 4; box.length -= 4;
    if (!mp4AudioDescriptor(&box, 3, &stream) || box.length || stream.length < 3 || stream.bytes[2]) return 0;
    stream.bytes += 3; stream.length -= 3;
    if (!mp4AudioDescriptor(&stream, 4, &decoder) || decoder.length < 13 ||
        decoder.bytes[0] != 0x40 || decoder.bytes[1] != 0x15) return 0;
    decoder.bytes += 13; decoder.length -= 13;
    if (!mp4AudioDescriptor(&decoder, 5, &configuration) || decoder.length ||
        !mp4AudioDescriptor(&stream, 6, &sync) || stream.length || sync.length != 1 || sync.bytes[0] != 2) return 0;
    // LC, 1024 samples per packet, indexed frequency, mono/stereo. The optional extension
    // explicitly says that SBR is absent. Other object types and channel layouts fail closed.
    // Normalize bounded zero padding without accepting other extensions.
    size_t configurationBytes = configuration.length;
    if (configurationBytes < 2 || configurationBytes > 16) return 0;
    if (configurationBytes != 5 || configuration.bytes[2] != 0x56 || configuration.bytes[3] != 0xe5 || configuration.bytes[4]) {
        for (size_t i = 2; i < configurationBytes; i++) if (configuration.bytes[i]) return 0;
        configurationBytes = 2;
    }
    unsigned bits = mp4Short(configuration.bytes), frequency = (bits >> 7) & 15;
    static const uint32_t rates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
    if ((bits >> 11) != 2 || frequency >= sizeof rates / sizeof *rates || (bits & 7)) return 0;
    unsigned channels = (bits >> 3) & 15;
    if (channels != 1 && channels != 2) return 0;
    audio->sampleRate = rates[frequency]; audio->channels = channels;
    audio->configurationBytes = (uint32_t)configurationBytes;
    memcpy(audio->configuration, configuration.bytes, configurationBytes);
    return 1;
}

// NULL means absent, unsupported, malformed, over a bound, or allocation failure.
static inline Mp4Audio *openMp4Audio(const void *bytes, size_t length) {
    if (!bytes || length < 8 || length > MP4_FILE_LIMIT) return NULL;
    Mp4Audio *audio = calloc(1, sizeof *audio);
    if (!audio) return NULL;
    audio->bytes = bytes;
    Mp4Box file = { bytes, length }, moov = { 0 }, data[64], box, track = { 0 }, media, table, edits;
    uint32_t kind, dataCount = 0, boxes = 0; int state;
    while ((state = mp4Next(&file, &box, &kind)) == 1) {
        if (++boxes > 4096 || kind == MP4_TYPE('m','o','o','f')) goto bad;
        if (kind == MP4_TYPE('m','o','o','v')) { if (moov.bytes) goto bad; moov = box; }
        if (kind == MP4_TYPE('m','d','a','t')) { if (dataCount == 64) goto bad; data[dataCount++] = box; }
    }
    if (state < 0 || !moov.bytes || !dataCount || mp4Child(moov, MP4_TYPE('m','v','e','x'), &box) != 0 ||
        mp4Child(moov, MP4_TYPE('m','v','h','d'), &box) != 1 || box.length < 20 || box.bytes[0] > 1 ||
        (box.bytes[0] && box.length < 32)) goto bad;
    uint32_t movieScale = mp4Word(box.bytes + (box.bytes[0] ? 20 : 12));
    if (!movieScale) goto bad;
    file = moov;
    while ((state = mp4Next(&file, &box, &kind)) == 1) {
        if (kind != MP4_TYPE('t','r','a','k')) continue;
        Mp4Box mdia, handler;
        if (mp4Child(box, MP4_TYPE('m','d','i','a'), &mdia) != 1 ||
            mp4Child(mdia, MP4_TYPE('h','d','l','r'), &handler) != 1 || handler.length < 12) goto bad;
        if (mp4Word(handler.bytes + 8) == MP4_TYPE('s','o','u','n')) { if (track.bytes) goto bad; track = box; }
    }
    if (state < 0 || !track.bytes || mp4Child(track, MP4_TYPE('e','d','t','s'), &edits) < 0 ||
        mp4Child(track, MP4_TYPE('m','d','i','a'), &media) != 1 ||
        mp4Child(media, MP4_TYPE('m','d','h','d'), &box) != 1 || box.length < 24 || box.bytes[0] > 1 ||
        (box.bytes[0] && box.length < 36)) goto bad;
    audio->timescale = mp4Word(box.bytes + (box.bytes[0] ? 20 : 12));
    if (!audio->timescale || audio->timescale > INT32_MAX || mp4Child(media, MP4_TYPE('m','i','n','f'), &media) != 1) goto bad;
    Mp4Box dinf, dref, reference;
    if (mp4Child(media, MP4_TYPE('d','i','n','f'), &dinf) != 1 ||
        mp4Child(dinf, MP4_TYPE('d','r','e','f'), &dref) != 1 || dref.length < 8 || mp4Word(dref.bytes) || mp4Word(dref.bytes + 4) != 1) goto bad;
    dref.bytes += 8; dref.length -= 8;
    if (mp4Next(&dref, &reference, &kind) != 1 || dref.length || kind != MP4_TYPE('u','r','l',' ') ||
        reference.length != 4 || mp4Word(reference.bytes) != 1 || mp4Child(media, MP4_TYPE('s','t','b','l'), &table) != 1) goto bad;
    Mp4Box sizes, chunks, mapping, times, description;
    if (mp4Child(table, MP4_TYPE('s','t','s','z'), &sizes) != 1 || sizes.length < 12 || mp4Word(sizes.bytes) ||
        mp4Child(table, MP4_TYPE('s','t','s','c'), &mapping) != 1 || mp4Child(table, MP4_TYPE('s','t','t','s'), &times) != 1 ||
        mp4Child(table, MP4_TYPE('c','t','t','s'), &box) != 0 || mp4Child(table, MP4_TYPE('s','t','s','d'), &description) != 1) goto bad;
    // Only the constant one-packet roll dependency is understood. Sequential playback
    // decodes from packet zero; seeking must also decode the preceding packet.
    Mp4Box groups, rolls;
    int hasGroups = mp4Child(table, MP4_TYPE('s','b','g','p'), &groups);
    int hasRolls = mp4Child(table, MP4_TYPE('s','g','p','d'), &rolls);
    if (hasGroups < 0 || hasRolls < 0 || hasGroups != hasRolls) goto bad;
    if (hasGroups && (groups.length != 20 || mp4Word(groups.bytes) ||
        mp4Word(groups.bytes + 4) != MP4_TYPE('r','o','l','l') || mp4Word(groups.bytes + 8) != 1 ||
        mp4Word(groups.bytes + 12) != mp4Word(sizes.bytes + 8) || mp4Word(groups.bytes + 16) != 1 ||
        rolls.length != 18 || mp4Word(rolls.bytes) != 0x01000000 ||
        mp4Word(rolls.bytes + 4) != MP4_TYPE('r','o','l','l') || mp4Word(rolls.bytes + 8) != 2 ||
        mp4Word(rolls.bytes + 12) != 1 || mp4Short(rolls.bytes + 16) != 0xffff)) goto bad;
    Mp4Box rest = table;
    while ((state = mp4Next(&rest, &box, &kind)) == 1)
        if (kind == MP4_TYPE('s','e','n','c') || kind == MP4_TYPE('s','a','i','z') || kind == MP4_TYPE('s','a','i','o')) goto bad;
    if (state < 0) goto bad;
    int wide = mp4Child(table, MP4_TYPE('c','o','6','4'), &chunks);
    if (wide < 0 || (wide && mp4Child(table, MP4_TYPE('s','t','c','o'), &box) != 0) ||
        (!wide && mp4Child(table, MP4_TYPE('s','t','c','o'), &chunks) != 1)) goto bad;
    if (description.length < 8 || mp4Word(description.bytes) || mp4Word(description.bytes + 4) != 1) goto bad;
    description.bytes += 8; description.length -= 8;
    if (mp4Next(&description, &box, &kind) != 1 || description.length || kind != MP4_TYPE('m','p','4','a') ||
        box.length < 28 || mp4Short(box.bytes + 6) != 1 || mp4Word(box.bytes + 8)) goto bad;
    box.bytes += 28; box.length -= 28;
    if (mp4Child(box, MP4_TYPE('s','i','n','f'), &reference) != 0 ||
        mp4Child(box, MP4_TYPE('e','s','d','s'), &description) != 1 || !mp4AudioConfiguration(audio, description)) goto bad;
    uint32_t uniform = mp4Word(sizes.bytes + 4), chunkCount, mapCount, timeCount;
    audio->count = mp4Word(sizes.bytes + 8);
    if (!audio->count || audio->count > MP4_SAMPLE_LIMIT || sizes.length - 12 != (uniform ? 0 : (uint64_t)audio->count * 4) ||
        !mp4Table(chunks, wide ? 8 : 4, &chunkCount) || !chunkCount || !mp4Table(mapping, 12, &mapCount) || !mapCount ||
        !mp4Table(times, 8, &timeCount) || !timeCount) goto bad;
    audio->samples = calloc(audio->count, sizeof *audio->samples);
    if (!audio->samples) goto bad;
    for (uint32_t i = 0; i < mapCount; i++) {
        const uint8_t *entry = mapping.bytes + 8 + i * 12;
        uint32_t first = mp4Word(entry);
        if (!first || first > chunkCount || (!i && first != 1) || (i && first <= mp4Word(entry - 12)) ||
            !mp4Word(entry + 4) || mp4Word(entry + 8) != 1) goto bad;
    }
    uint32_t sample = 0, map = 0;
    for (uint32_t chunk = 1; chunk <= chunkCount; chunk++) {
        if (map + 1 < mapCount && chunk == mp4Word(mapping.bytes + 8 + (map + 1) * 12)) map++;
        uint32_t count = mp4Word(mapping.bytes + 12 + map * 12);
        if (count > audio->count - sample) goto bad;
        const uint8_t *offsetBytes = chunks.bytes + 8 + (chunk - 1) * (wide ? 8 : 4);
        uint64_t offset = wide ? mp4Wide(offsetBytes) : mp4Word(offsetBytes);
        for (uint32_t i = 0; i < count; i++, sample++) {
            uint32_t size = uniform ? uniform : mp4Word(sizes.bytes + 12 + sample * 4);
            if (!size || size > MP4_AUDIO_PACKET_LIMIT || offset > length || size > length - offset) goto bad;
            int inside = 0;
            for (uint32_t part = 0; part < dataCount; part++) {
                size_t start = (size_t)(data[part].bytes - audio->bytes);
                if (offset >= start && offset - start <= data[part].length && size <= data[part].length - (offset - start)) { inside = 1; break; }
            }
            if (!inside) goto bad;
            audio->samples[sample].offset = (uint32_t)offset; audio->samples[sample].size = size; offset += size;
        }
    }
    if (sample != audio->count) goto bad;
    sample = 0; uint64_t clock = 0;
    for (uint32_t i = 0; i < timeCount; i++) {
        uint32_t count = mp4Word(times.bytes + 8 + i * 8), span = mp4Word(times.bytes + 12 + i * 8);
        if (!count || count > audio->count - sample || !span || (uint64_t)span * audio->sampleRate > (uint64_t)1024 * audio->timescale) goto bad;
        for (uint32_t j = 0; j < count; j++, sample++) {
            audio->samples[sample].duration = span;
            audio->samples[sample].decodeTime = audio->samples[sample].presentationTime = (int64_t)clock;
            clock += span;
        }
    }
    if (sample != audio->count) goto bad;
    audio->duration = clock;
    if (edits.bytes) {
        if (mp4Child(edits, MP4_TYPE('e','l','s','t'), &box) != 1 || box.length < 8 || box.bytes[0] > 1 ||
            (mp4Word(box.bytes) & 0xFFFFFF) || mp4Word(box.bytes + 4) != 1) goto bad;
        int version = box.bytes[0];
        if (box.length != (version ? 28u : 20u) || mp4Word(box.bytes + (version ? 24 : 16)) != 0x10000) goto bad;
        uint64_t duration = version ? mp4Wide(box.bytes + 8) : mp4Word(box.bytes + 8);
        uint64_t start = version ? mp4Wide(box.bytes + 16) : mp4Word(box.bytes + 12);
        if (start >= clock || duration > UINT64_MAX / audio->timescale) goto bad;
        uint64_t scaled = duration * audio->timescale;
        // Movie timescales can round an edit's end up by less than one movie tick.
        uint64_t span = scaled / movieScale;
        if (!span || span > clock - start + (audio->timescale - 1) / movieScale) goto bad;
        audio->mediaStart = start; audio->duration = span < clock - start ? span : clock - start;
        for (uint32_t i = 0; i < audio->count; i++) {
            audio->samples[i].decodeTime -= (int64_t)start;
            audio->samples[i].presentationTime -= (int64_t)start;
        }
    }
    return audio;
bad:
    closeMp4Audio(audio);
    return NULL;
}
#endif
