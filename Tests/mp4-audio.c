// Host regression for the guest's bounded AAC demuxer. No codec or speaker is involved.
// clang -O2 -Wall -Wextra -Werror -I X51/Shared Tests/mp4-audio.c -o /tmp/mp4-audio
// /tmp/mp4-audio [local.mp4 ...]; --packets local.mp4 emits timing for comparison to ffprobe.
#include <assert.h>
#include <stdio.h>
#include "../X51/Web/Mp4Audio.h"

static uint8_t fixture[4096];
static size_t used, offsetPlace, sizePlace, timePlace, configurationPlace, editStartPlace;
static void wordAt(size_t at, uint32_t value) { for (unsigned i = 0; i < 4; i++) fixture[at + i] = (uint8_t)(value >> (24 - 8 * i)); }
static void word(uint32_t value) { wordAt(used, value); used += 4; }
static size_t atom(const char *kind) { size_t at = used; word(0); memcpy(fixture + used, kind, 4); used += 4; return at; }
static void end(size_t at) { wordAt(at, (uint32_t)(used - at)); }
static void zero(size_t count) { memset(fixture + used, 0, count); used += count; }
static void makeFixture(int wide, int uniform, int edited) {
    memset(fixture, 0, sizeof fixture); used = 0;
    size_t mdat = atom("mdat"), packet = used; zero(8); end(mdat);
    size_t moov = atom("moov"), mvhd = atom("mvhd"); zero(12); word(48000); word(2048); end(mvhd);
    size_t track = atom("trak");
    if (edited) {
        size_t edts = atom("edts"), elst = atom("elst"); word(0); word(1); word(1024);
        editStartPlace = used; word(1024); word(0x10000); end(elst); end(edts);
    }
    size_t media = atom("mdia"), header = atom("mdhd"); zero(12); word(48000); word(2048); word(0); end(header);
    size_t handler = atom("hdlr"); word(0); word(0); word(MP4_TYPE('s','o','u','n')); end(handler);
    size_t minf = atom("minf"), dinf = atom("dinf"), dref = atom("dref"); word(0); word(1);
    size_t url = atom("url "); word(1); end(url); end(dref); end(dinf);
    size_t table = atom("stbl"), stsd = atom("stsd"); word(0); word(1);
    size_t mp4a = atom("mp4a"); zero(6); fixture[used++] = 0; fixture[used++] = 1; zero(20);
    size_t esds = atom("esds"); word(0);
    const uint8_t descriptor[] = { 3, 25, 0, 1, 0, 4, 17, 0x40, 0x15, 0,0,0, 0,0,0,0, 0,0,0,0, 5,2, 0x11,0x88, 6,1,2 };
    configurationPlace = used + 22;
    memcpy(fixture + used, descriptor, sizeof descriptor); used += sizeof descriptor;
    end(esds); end(mp4a); end(stsd);
    size_t stsz = atom("stsz"); word(0); word(uniform ? 4 : 0); word(2); sizePlace = used;
    if (!uniform) { word(4); word(4); } end(stsz);
    size_t stsc = atom("stsc"); word(0); word(1); word(1); word(2); word(1); end(stsc);
    size_t stts = atom("stts"); word(0); word(1); word(2); timePlace = used; word(1024); end(stts);
    size_t stco = atom(wide ? "co64" : "stco"); word(0); word(1); offsetPlace = used;
    if (wide) word(0); word((uint32_t)packet); end(stco);
    end(table); end(minf); end(media); end(track); end(moov);
}
static void rejected(void) { Mp4Audio *audio = openMp4Audio(fixture, used); assert(!audio); }
static void testFixture(void) {
    for (int wide = 0; wide < 2; wide++) for (int uniform = 0; uniform < 2; uniform++) for (int edited = 0; edited < 2; edited++) {
        makeFixture(wide, uniform, edited);
        Mp4Audio *audio = openMp4Audio(fixture, used); assert(audio);
        assert(audio->count == 2 && audio->channels == 1 && audio->sampleRate == 48000 && audio->timescale == 48000);
        assert(audio->configurationBytes == 2 && audio->configuration[0] == 0x11 && audio->configuration[1] == 0x88);
        assert(audio->samples[0].offset == 8 && audio->samples[1].offset == 12);
        assert(audio->samples[0].size == 4 && audio->samples[1].duration == 1024);
        assert(audio->samples[0].presentationTime == (edited ? -1024 : 0));
        assert(audio->samples[1].presentationTime == (edited ? 0 : 1024));
        assert(audio->duration == (edited ? 1024u : 2048u));
        closeMp4Audio(audio);
        for (size_t length = 0; length < used; length++) assert(!openMp4Audio(fixture, length));
    }
    makeFixture(0, 0, 0); wordAt(offsetPlace, 0); rejected();
    makeFixture(1, 0, 0); wordAt(offsetPlace, 1); rejected();
    makeFixture(0, 0, 0); wordAt(sizePlace, MP4_AUDIO_PACKET_LIMIT + 1); rejected();
    makeFixture(0, 0, 0); wordAt(sizePlace - 4, MP4_SAMPLE_LIMIT + 1); rejected();
    makeFixture(0, 0, 0); wordAt(timePlace, 0); rejected();
    makeFixture(0, 0, 0); wordAt(timePlace, 1025); rejected();
    makeFixture(0, 0, 0); fixture[configurationPlace] = 0xff; rejected();
    makeFixture(0, 0, 0); fixture[configurationPlace + 1] |= 4; rejected();
    makeFixture(0, 0, 1); wordAt(editStartPlace, UINT32_MAX); rejected();
    makeFixture(0, 0, 1); wordAt(editStartPlace + 4, 0); rejected();
    makeFixture(0, 0, 0);
    // Deterministic single-byte mutations and truncations exercise cleanup under sanitizers.
    uint32_t random = 1;
    for (unsigned turn = 0; turn < 10000; turn++) {
        random = random * 1664525u + 1013904223u;
        size_t at = random % used; uint8_t saved = fixture[at];
        fixture[at] ^= (uint8_t)((random >> 16) | 1);
        Mp4Audio *audio = openMp4Audio(fixture, turn & 1 ? used : random % used);
        closeMp4Audio(audio); fixture[at] = saved;
    }
    assert(!openMp4Audio(NULL, 100)); assert(!openMp4Audio(fixture, MP4_FILE_LIMIT + 1));
    puts("AAC demux: 8 valid layouts, all truncations, 10 invalid layouts, 10000 mutations passed");
}
static void localFile(const char *path, int packets) {
    FILE *file = fopen(path, "rb"); assert(file); assert(fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file); assert(length > 0 && length <= MP4_FILE_LIMIT); rewind(file);
    uint8_t *bytes = malloc((size_t)length); assert(bytes);
    assert(fread(bytes, 1, (size_t)length, file) == (size_t)length); fclose(file);
    Mp4Audio *audio = openMp4Audio(bytes, (size_t)length);
    if (!audio) { fprintf(stderr, "Rejected: %s\n", path); free(bytes); exit(1); }
    for (uint32_t i = 0; i < audio->count; i++) {
        Mp4Sample sample = audio->samples[i];
        assert(sample.offset <= (size_t)length && sample.size <= (size_t)length - sample.offset);
        assert(sample.presentationTime == sample.decodeTime);
        if (i) assert(sample.decodeTime == audio->samples[i - 1].decodeTime + audio->samples[i - 1].duration);
        if (packets) printf("%lld,%u,%u,%u\n", (long long)sample.presentationTime, sample.duration, sample.size, sample.offset);
    }
    if (!packets) printf("%s: %u packets, %u Hz, %u channel(s), %.6f seconds\n", path, audio->count,
        audio->sampleRate, audio->channels, (double)audio->duration / audio->timescale);
    closeMp4Audio(audio); free(bytes);
}
static void testConfiguration(void) {
    for (unsigned length = 0; length <= 17; length++) {
        memset(fixture, 0, sizeof fixture); used = 0;
        word(0);
        fixture[used++] = 3; fixture[used++] = (uint8_t)(23 + length);
        fixture[used++] = 0; fixture[used++] = 1; fixture[used++] = 0;
        fixture[used++] = 4; fixture[used++] = (uint8_t)(15 + length);
        fixture[used++] = 0x40; fixture[used++] = 0x15; zero(11);
        fixture[used++] = 5; fixture[used++] = (uint8_t)length;
        size_t configuration = used; zero(length);
        if (length) fixture[configuration] = 0x12;
        if (length > 1) fixture[configuration + 1] = 0x10;
        fixture[used++] = 6; fixture[used++] = 1; fixture[used++] = 2;
        Mp4Audio audio = { 0 };
        int valid = length >= 2 && length <= 16;
        assert(mp4AudioConfiguration(&audio, (Mp4Box){ fixture, used }) == valid);
        if (!valid) continue;
        assert(audio.sampleRate == 44100 && audio.channels == 2);
        assert(audio.configurationBytes == 2 && audio.configuration[0] == 0x12 && audio.configuration[1] == 0x10);
        for (unsigned i = 2; i < length; i++) {
            fixture[configuration + i] = 1;
            assert(!mp4AudioConfiguration(&audio, (Mp4Box){ fixture, used }));
            fixture[configuration + i] = 0;
        }
        if (length == 5) {
            fixture[configuration + 2] = 0x56; fixture[configuration + 3] = 0xe5;
            assert(mp4AudioConfiguration(&audio, (Mp4Box){ fixture, used }));
            assert(audio.configurationBytes == 5);
            fixture[configuration + 4] = 0x80;
            assert(!mp4AudioConfiguration(&audio, (Mp4Box){ fixture, used }));
        }
    }
    puts("AAC configuration: bounded zero padding, absent-SBR extension and invalid extensions passed");
}
int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--packets") == 0) { localFile(argv[2], 1); return 0; }
    testConfiguration();
    testFixture();
    for (int i = 1; i < argc; i++) localFile(argv[i], 0);
    return 0;
}
