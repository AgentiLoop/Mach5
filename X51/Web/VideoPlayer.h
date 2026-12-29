// Worker-side MP4 playback. Borrows the immutable movie bytes and an exclusively serialized
// Facet context/share; owns one unused session and nine consecutive unused texture names.
// A step never sleeps or spins: at most eight inputs/outputs/presentations. End-of-input drain
// and close can wait for the decoder, so none of these calls belong on the browser/UI thread.
// GPU frames stay on the card. The caller composites texture after step returns 1, on this
// context, before calling step again. An empty drawing batch waits for conversion if needed.
#ifndef WEB_VIDEO_PLAYER_H
#define WEB_VIDEO_PLAYER_H
#include <math.h>
#include "Mp4.h"
#include "Video.h"

#define VIDEO_PLAYER_AHEAD 8u
typedef struct { int64_t time; uint32_t sample; } VideoOrder;
typedef struct {
    Mp4Video *movie;
    VideoOrder *order;
    uint8_t *packet, *memory;
    int descriptor, paused, ended, failed, opened, drained;
    uint32_t share, room, session, firstTexture, matrix, packetRoom;
    uint32_t submitted, presented, pending, used, texture, backend;
    struct { int ready; FacetVideoReply reply; } frames[VIDEO_PLAYER_AHEAD + 1];
    double position, anchor, duration;
} VideoPlayer;

static inline int videoOrderCompare(const void *a, const void *b) {
    const VideoOrder *left = a, *right = b;
    return left->time < right->time ? -1 : left->time > right->time;
}
static inline int videoPlayerRequest(VideoPlayer *player, enum FacetVideoOperation operation,
                                    const void *packet, uint32_t bytes, uint32_t texture, FacetVideoReply *reply) {
    return runVideoRequest(player->descriptor, player->share, player->memory, player->room,
        operation, player->session, packet, bytes, texture, texture ? player->matrix : 0, reply);
}
// Idempotent for a zero-initialized player. Returns 0 if the transport could not confirm cleanup;
// in that case the owner must close the borrowed context before reusing its names.
static inline int closeVideoPlayer(VideoPlayer *player) {
    if (!player) return 1;
    int ok = 1;
    FacetVideoReply reply;
    if (player->opened) ok = videoPlayerRequest(player, FacetVideoClose, NULL, 0, 0, &reply) && reply.status == FacetVideoOK;
    for (unsigned i = 0; i <= VIDEO_PLAYER_AHEAD; i++) if (player->used & (1u << i)) {
        FacetForgetCommand command = { FacetForgetTexture, sizeof command / 4, player->firstTexture + i };
        memcpy(player->memory, &command, sizeof command);
        FacetWork work = { player->share, sizeof command, sizeof command, 0, 0, 0, 0 };
        if (write(player->descriptor, &work, sizeof work) != sizeof work || work.failed) ok = 0;
    }
    closeMp4Video(player->movie); free(player->order); free(player->packet);
    memset(player, 0, sizeof *player);
    return ok;
}
// The destination must be zero-initialized or closed. Starts paused at media time zero.
// Rejects duplicate/negative PTS and reorder depth beyond the eight-frame budget, before Open.
// Configuration retains the parser's hardware-only policy; no implicit software fallback.
static inline int openVideoPlayer(VideoPlayer *player, const void *bytes, size_t length,
                                  int descriptor, uint32_t share, void *memory, uint32_t room,
                                  uint32_t session, uint32_t firstTexture, uint32_t matrix) {
    if (!player || descriptor < 0 || !share || !memory || room < 128 || room > FACET_LONGEST_WORK ||
        !session || !firstTexture || firstTexture > UINT32_MAX - VIDEO_PLAYER_AHEAD || (matrix != 601 && matrix != 709)) return 0;
    *player = (VideoPlayer){ .descriptor = descriptor, .share = share, .memory = memory, .room = room,
        .session = session, .firstTexture = firstTexture, .matrix = matrix, .paused = 1 };
    player->movie = openMp4Video(bytes, length);
    if (!player->movie) goto bad;
    Mp4Video *movie = player->movie;
    player->order = malloc((size_t)movie->count * sizeof *player->order);
    if (!player->order || movie->configurationBytes > room - 128) goto bad;
    for (uint32_t i = 0; i < movie->count; i++) {
        Mp4Sample *sample = &movie->samples[i];
        if (sample->presentationTime < 0) goto bad;
        player->order[i] = (VideoOrder){ sample->presentationTime, i };
        uint32_t size = MEDIA_VIDEO_FRAME_BYTES + sample->size;
        if (size > room - 128) goto bad;
        if (size > player->packetRoom) player->packetRoom = size;
        double end = ((double)sample->presentationTime + sample->duration) / movie->timescale;
        if (end > player->duration) player->duration = end;
    }
    qsort(player->order, movie->count, sizeof *player->order, videoOrderCompare);
    uint32_t prefix = 0;
    for (uint32_t i = 0; i < movie->count; i++) {
        if (i && player->order[i].time == player->order[i - 1].time) goto bad;
        if (player->order[i].sample >= prefix) prefix = player->order[i].sample + 1;
        if (prefix - i > VIDEO_PLAYER_AHEAD) goto bad;
    }
    player->packet = malloc(player->packetRoom);
    if (!player->packet) goto bad;
    FacetVideoReply reply;
    if (!videoPlayerRequest(player, FacetVideoOpen, movie->configuration, movie->configurationBytes, 0, &reply) || reply.status != FacetVideoOK) goto bad;
    player->opened = 1; player->backend = reply.backend;
    return 1;
bad:
    closeVideoPlayer(player);
    return 0;
}
// now is a finite monotonic clock in seconds, not wall time. Backwards/invalid clocks leave
// state unchanged. Pause freezes media time, resume excludes the paused wall-clock interval.
static inline int clockVideoPlayer(VideoPlayer *player, double now) {
    if (!player || !player->opened || player->failed || !isfinite(now) || now < player->anchor) return 0;
    if (!player->paused && !player->ended) {
        player->position = fmin(player->duration, player->position + now - player->anchor);
    }
    player->anchor = now;
    return 1;
}
static inline int pauseVideoPlayer(VideoPlayer *player, int paused, double now) {
    if (!clockVideoPlayer(player, now)) return 0;
    player->paused = paused != 0;
    return 1;
}
static inline int videoPlayerTimeMatches(int64_t time, uint32_t scale, int64_t other, uint32_t otherScale) {
    if (!scale || scale > INT32_MAX || time < 0) return 0;
    return time / scale == other / otherScale &&
        (time % scale) * otherScale == (other % otherScale) * scale;
}
// -1: failure (close it), 0: unchanged/waiting/paused/ended, 1: texture now holds a due frame.
// Late frames are skipped only after their decoder output has arrived. Future frames are never
// exposed. Retrying Submit/Take does not advance any index or replace the visible texture.
static inline int stepVideoPlayer(VideoPlayer *player, double now) {
    if (!clockVideoPlayer(player, now)) return -1;
    if (player->paused || player->ended) return 0;
    Mp4Video *movie = player->movie;
    FacetVideoReply reply;
    for (unsigned turn = 0; turn < VIDEO_PLAYER_AHEAD && player->submitted < movie->count &&
         player->submitted - player->presented < VIDEO_PLAYER_AHEAD; turn++) {
        uint32_t bytes = mp4VideoPacket(movie, player->submitted, player->packet, player->packetRoom);
        if (!bytes || !videoPlayerRequest(player, FacetVideoSubmit, player->packet, bytes, 0, &reply)) goto bad;
        if (reply.status == FacetVideoRetry) break;
        if (reply.status != FacetVideoOK) goto bad;
        player->submitted++; player->pending++;
    }
    if (player->submitted == movie->count && !player->drained) {
        if (!videoPlayerRequest(player, FacetVideoDrain, NULL, 0, 0, &reply) || reply.status != FacetVideoOK) goto bad;
        player->drained = 1;
    }
    for (unsigned turn = 0; turn < VIDEO_PLAYER_AHEAD && player->pending; turn++) {
        unsigned slot = 0;
        while (slot <= VIDEO_PLAYER_AHEAD && (player->frames[slot].ready || player->texture == player->firstTexture + slot)) slot++;
        if (slot > VIDEO_PLAYER_AHEAD) goto bad;
        uint32_t texture = player->firstTexture + slot;
        if (!videoPlayerRequest(player, FacetVideoTake, NULL, 0, texture, &reply)) goto bad;
        if (reply.status == FacetVideoEmpty || reply.status == FacetVideoRetry) {
            if (player->drained && reply.status == FacetVideoEmpty) goto bad;
            break;
        }
        if (reply.status != FacetVideoOK) goto bad;
        player->used |= 1u << slot;
        if (!reply.timescale || reply.timescale > INT32_MAX || reply.presentationTime < 0 ||
            reply.width != movie->width || reply.height != movie->height) goto bad;
        player->frames[slot].reply = reply; player->frames[slot].ready = 1; player->pending--;
    }
    int changed = 0;
    for (unsigned turn = 0; turn < VIDEO_PLAYER_AHEAD && player->presented < movie->count; turn++) {
        int64_t wanted = player->order[player->presented].time;
        if ((double)wanted / movie->timescale > player->position) break;
        unsigned slot = 0;
        for (; slot <= VIDEO_PLAYER_AHEAD; slot++) if (player->frames[slot].ready &&
            videoPlayerTimeMatches(player->frames[slot].reply.presentationTime, player->frames[slot].reply.timescale, wanted, movie->timescale)) break;
        if (slot > VIDEO_PLAYER_AHEAD) {
            if (!player->pending && player->submitted - player->presented == VIDEO_PLAYER_AHEAD) goto bad;
            if (player->drained && !player->pending) goto bad;
            break;
        }
        player->texture = player->firstTexture + slot; player->frames[slot].ready = 0;
        player->presented++; changed = 1;
    }
    if (player->presented == movie->count && player->position >= player->duration) player->ended = 1;
    return changed;
bad:
    player->failed = 1;
    return -1;
}
#endif
