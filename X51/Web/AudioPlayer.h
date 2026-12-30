// Worker-owned AAC output. Shares the video worker's serialized Facet transport, never its
// browser-thread sound feeder. At most eight packets are decoded per turn, 100 ms ahead.
#ifndef WEB_AUDIO_PLAYER_H
#define WEB_AUDIO_PLAYER_H
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <unistd.h>
#include "X51.h"
#include "Facet.h"
#include "Mp4Audio.h"

typedef struct {
    Mp4Audio *movie;
    uint32_t packet, share, volumeTime;
    uint64_t sample;
    int descriptor, sound, opened, volume;
    uint8_t *memory;
} AudioPlayer;

static inline int audioPlayerRequest(AudioPlayer *player, enum FacetAudioOperation operation,
                                     const void *packet, uint32_t count) {
    uint32_t output = operation == FacetAudioDecode ? 1024 * player->movie->channels * 2 : 0;
    FacetAudioCommand command = { FacetAudio, sizeof command / 4, operation, 1,
        count ? 128 : 0, count, output ? 65664 : 0, output, 0, 64 };
    memcpy(player->memory, &command, sizeof command);
    memset(player->memory + 64, 0xff, sizeof(FacetAudioReply));
    if (count) memcpy(player->memory + 128, packet, count);
    FacetWork work = { player->share, output ? 65664 + output : 128 + count, sizeof command, 0, 0, 0, 0 };
    if (write(player->descriptor, &work, sizeof work) != sizeof work || work.failed) return 0;
    FacetAudioReply reply;
    memcpy(&reply, player->memory + 64, sizeof reply);
    return !reply.status && (operation == FacetAudioClose ||
        (reply.sampleRate == player->movie->sampleRate && reply.channels == player->movie->channels &&
         reply.frames == (output ? 1024u : 0u)));
}
static inline void closeAudioPlayer(AudioPlayer *player) {
    if (player->opened) audioPlayerRequest(player, FacetAudioClose, NULL, 0);
    if (player->sound >= 0) close(player->sound);
    closeMp4Audio(player->movie);
    *player = (AudioPlayer){ .sound = -1 };
}
static inline int openAudioPlayer(AudioPlayer *player, const void *bytes, size_t count,
                                  int descriptor, uint32_t share, uint8_t *memory) {
    *player = (AudioPlayer){ .movie = openMp4Audio(bytes, count), .descriptor = descriptor,
        .share = share, .memory = memory, .sound = -1, .volume = 100 };
    if (!player->movie) return 1; // silent/unsupported audio does not hide the video
    if (!audioPlayerRequest(player, FacetAudioOpen, player->movie->configuration, player->movie->configurationBytes)) return 0;
    player->opened = 1;
    player->sound = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC);
    return player->sound >= 0;
}
static inline void audioPlayerVolume(AudioPlayer *player) {
    uint32_t now = x51Milliseconds();
    if (player->volumeTime && now - player->volumeTime <= 1000) return;
    char path[X51_LONGEST_PATH], value[16] = "";
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/System", home ? home : "/Home");
    int volume = x51GetAttribute(path, "volume", value, sizeof value - 1) > 0 ? atoi(value) : 100;
    player->volume = volume >= 0 && volume <= 100 ? volume : 100;
    player->volumeTime = now | 1;
}
static inline int stepAudioPlayer(AudioPlayer *player, double position, double gain) {
    Mp4Audio *movie = player->movie;
    if (!movie) return 1;
    audioPlayerVolume(player);
    gain *= player->volume * player->volume / 10000.0;
    uint8_t bytes[8192];
    for (unsigned turn = 0; turn < 8 && player->packet < movie->count; turn++) {
        const Mp4Sample *packet = &movie->samples[player->packet];
        double start = (double)packet->presentationTime / movie->timescale;
        double end = fmin((double)movie->duration / movie->timescale, start + (double)packet->duration / movie->timescale);
        if (start > position + 0.10) break;
        if (!audioPlayerRequest(player, FacetAudioDecode, movie->bytes + packet->offset, packet->size)) return 0;
        player->packet++;
        // Decode preroll and late packets to preserve AAC state, but never queue stale sound.
        uint64_t first = (uint64_t)ceil(fmax(0, fmax(start, position - 0.02)) * 22050);
        if (player->sample < first) player->sample = first;
        size_t count = 0;
        const int16_t *pcm = (const int16_t *)(player->memory + 65664);
        while ((double)player->sample / 22050 < end && count + 2 <= sizeof bytes) {
            double at = ((double)player->sample / 22050 - start) * movie->sampleRate;
            unsigned index = at > 1023 ? 1023 : (unsigned)fmax(0, at);
            unsigned next = index < 1023 ? index + 1 : index;
            double fraction = fmin(1, fmax(0, at - index)), value = 0;
            for (unsigned channel = 0; channel < movie->channels; channel++)
                value += pcm[index * movie->channels + channel] * (1 - fraction) + pcm[next * movie->channels + channel] * fraction;
            int sample = (int)(value / movie->channels * gain);
            bytes[count++] = (uint8_t)(sample >> 8); bytes[count++] = (uint8_t)sample;
            player->sample++;
        }
        if (count && write(player->sound, bytes, count) != (ssize_t)count) return 0;
    }
    return 1;
}
#endif
