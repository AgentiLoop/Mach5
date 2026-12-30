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
    Mp4Stream stream;
    int streaming, inputEnded, reanchor;
    VideoOrder *order;
    uint8_t *packet, *memory;
    int descriptor, paused, ended, failed, opened, drained, started;
    uint32_t share, room, session, firstTexture, matrix, packetRoom, orderRoom;
    uint32_t submitted, presented, pending, used, texture, backend;
    struct { int ready; FacetVideoReply reply; } frames[VIDEO_PLAYER_AHEAD + 1];
    int64_t presentationEnd;
    double position, anchor, duration, overshoot;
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
    if (player->streaming) closeMp4Stream(&player->stream);
    else closeMp4Video(player->movie);
    free(player->order); free(player->packet);
    memset(player, 0, sizeof *player);
    return ok;
}
// Validates each complete input before submitting any of its samples. For a stream, the
// previous fragment has already been presented; presentation intervals must not overlap.
static inline int prepareVideoPlayerMovie(VideoPlayer *player) {
    Mp4Video *movie = player->movie;
    if (movie->count > player->orderRoom) {
        VideoOrder *order = realloc(player->order, (size_t)movie->count * sizeof *order);
        if (!order) return 0;
        player->order = order;
        player->orderRoom = movie->count;
    }
    if (movie->configurationBytes > player->room - 128) return 0;
    uint32_t packetRoom = player->packetRoom;
    for (uint32_t i = 0; i < movie->count; i++) {
        Mp4Sample *sample = &movie->samples[i];
        if (sample->presentationTime < 0 || sample->duration > (uint64_t)(INT64_MAX - sample->presentationTime) ||
            (player->streaming && sample->presentationTime < player->presentationEnd)) return 0;
        player->order[i] = (VideoOrder){ sample->presentationTime, i };
        uint32_t size = MEDIA_VIDEO_FRAME_BYTES + sample->size;
        if (size > player->room - 128) return 0;
        if (size > packetRoom) packetRoom = size;
    }
    qsort(player->order, movie->count, sizeof *player->order, videoOrderCompare);
    uint32_t prefix = 0;
    for (uint32_t i = 0; i < movie->count; i++) {
        if (i && player->order[i].time == player->order[i - 1].time) return 0;
        if (player->order[i].sample >= prefix) prefix = player->order[i].sample + 1;
        if (prefix - i > VIDEO_PLAYER_AHEAD) return 0;
    }
    if (packetRoom > player->packetRoom) {
        uint8_t *packet = realloc(player->packet, packetRoom);
        if (!packet) return 0;
        player->packet = packet;
        player->packetRoom = packetRoom;
    }
    if (!player->opened) {
        FacetVideoReply reply;
        if (!videoPlayerRequest(player, FacetVideoOpen, movie->configuration, movie->configurationBytes, 0, &reply) || reply.status != FacetVideoOK) return 0;
        player->opened = 1; player->backend = reply.backend;
    }
    for (uint32_t i = 0; i < movie->count; i++) {
        Mp4Sample *sample = &movie->samples[i];
        int64_t end = sample->presentationTime + sample->duration;
        if (end > player->presentationEnd) player->presentationEnd = end;
    }
    player->duration = (double)player->presentationEnd / movie->timescale;
    player->submitted = player->presented = player->pending = 0;
    player->drained = 0;
    player->reanchor = player->streaming;
    return 1;
}
// The destination must be zero-initialized or closed. Starts paused at media time zero.
// A streaming player opens its decoder only when its first complete fragment is appended.
static inline int initializeVideoPlayer(VideoPlayer *player, int descriptor, uint32_t share,
                                       void *memory, uint32_t room, uint32_t session,
                                       uint32_t firstTexture, uint32_t matrix) {
    if (!player || descriptor < 0 || !share || !memory || room < 128 || room > FACET_LONGEST_WORK ||
        !session || !firstTexture || firstTexture > UINT32_MAX - VIDEO_PLAYER_AHEAD || (matrix != 601 && matrix != 709)) return 0;
    *player = (VideoPlayer){ .descriptor = descriptor, .share = share, .memory = memory, .room = room,
        .session = session, .firstTexture = firstTexture, .matrix = matrix, .paused = 1 };
    return 1;
}
// Configuration retains the parser's hardware-only policy; no implicit software fallback.
static inline int openVideoPlayer(VideoPlayer *player, const void *bytes, size_t length,
                                  int descriptor, uint32_t share, void *memory, uint32_t room,
                                  uint32_t session, uint32_t firstTexture, uint32_t matrix) {
    if (!initializeVideoPlayer(player, descriptor, share, memory, room, session, firstTexture, matrix)) return 0;
    player->movie = openMp4Video(bytes, length);
    if (player->movie && prepareVideoPlayerMovie(player)) return 1;
    closeVideoPlayer(player);
    return 0;
}
static inline int openStreamingVideoPlayer(VideoPlayer *player, int descriptor, uint32_t share,
                                          void *memory, uint32_t room, uint32_t session,
                                          uint32_t firstTexture, uint32_t matrix) {
    if (!initializeVideoPlayer(player, descriptor, share, memory, room, session, firstTexture, matrix)) return 0;
    player->streaming = 1;
    return 1;
}
// Worker-thread only, serialized with step/close. -1: terminal failure, 0: more bytes needed,
// 1: fragment ready or backpressured. Retain the unconsumed suffix; no caller bytes are borrowed.
// One fragment is retained until its frames have been presented, with the last texture kept
// visible during input starvation. Drain flushes delayed output when Take needs it after the
// fragment's final submission; the decoder session stays open for the next fragment.
static inline int appendVideoPlayer(VideoPlayer *player, const void *bytes, size_t length, size_t *consumed) {
    *consumed = 0;
    if (!player || !player->streaming || player->failed || player->inputEnded) return -1;
    if (player->movie) return 1;
    int state = appendMp4Stream(&player->stream, bytes, length, consumed);
    if (state < 0) goto bad;
    if (state == 1) {
        player->movie = player->stream.fragment;
        if (!prepareVideoPlayerMovie(player)) goto bad;
    }
    return state;
 bad:
    player->failed = 1;
    return -1;
}
// 0: present the pending fragment first; 1: clean EOF; -1: empty/truncated/failed input.
static inline int finishVideoPlayerInput(VideoPlayer *player) {
    if (!player || !player->streaming || player->failed) return -1;
    int state = finishMp4Stream(&player->stream);
    if (state < 0) player->failed = 1;
    if (state == 1) player->inputEnded = 1;
    return state;
}
// now is a finite monotonic clock in seconds, not wall time. Backwards/invalid clocks leave
// state unchanged. Pause freezes media time; a newly appended fragment reanchors on the
// next clock call so time spent waiting for input is not charged to its frames.
static inline int clockVideoPlayer(VideoPlayer *player, double now) {
    if (!player || (!player->opened && !player->streaming) || player->failed || !isfinite(now) || now < player->anchor) return 0;
    if (player->reanchor || !player->movie) player->overshoot = 0;
    if (!player->paused && !player->ended && !player->reanchor && player->movie) {
        double position = player->position + player->overshoot + (now - player->anchor);
        // Decoder startup cannot make the first picture late. Keep nonzero initial timestamps.
        if (!player->started) position = fmin(position, (double)player->order[0].time / player->movie->timescale);
        player->position = fmin(player->duration, position);
        // A ready prefetch keeps this time; starvation/reanchoring discards it.
        player->overshoot = player->streaming ? fmax(0, position - player->duration) : 0;
    }
    player->reanchor = 0;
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
    if (!movie) {
        if (player->inputEnded && player->position >= player->duration) player->ended = 1;
        return 0;
    }
    FacetVideoReply reply;
    for (unsigned turn = 0; turn < VIDEO_PLAYER_AHEAD && player->submitted < movie->count &&
         player->submitted - player->presented < VIDEO_PLAYER_AHEAD; turn++) {
        uint32_t bytes = mp4VideoPacket(movie, player->submitted, player->packet, player->packetRoom);
        if (!bytes || !videoPlayerRequest(player, FacetVideoSubmit, player->packet, bytes, 0, &reply)) goto bad;
        if (reply.status == FacetVideoRetry) break;
        if (reply.status != FacetVideoOK) goto bad;
        player->submitted++; player->pending++;
    }
    for (unsigned turn = 0; turn < VIDEO_PLAYER_AHEAD && player->pending; turn++) {
        unsigned slot = 0;
        while (slot <= VIDEO_PLAYER_AHEAD && (player->frames[slot].ready || player->texture == player->firstTexture + slot)) slot++;
        if (slot > VIDEO_PLAYER_AHEAD) goto bad;
        uint32_t texture = player->firstTexture + slot;
        if (!videoPlayerRequest(player, FacetVideoTake, NULL, 0, texture, &reply)) goto bad;
        if (reply.status == FacetVideoEmpty && player->submitted == movie->count && !player->drained) {
            // Flush delayed output only when Take needs it, not before consuming ready frames.
            if (!videoPlayerRequest(player, FacetVideoDrain, NULL, 0, 0, &reply) || reply.status != FacetVideoOK) goto bad;
            player->drained = 1;
            if (!videoPlayerRequest(player, FacetVideoTake, NULL, 0, texture, &reply)) goto bad;
        }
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
        player->presented++; player->started = 1; changed = 1;
    }
    if (player->presented == movie->count && player->position >= player->duration) {
        if (player->streaming) {
            releaseMp4StreamFragment(&player->stream);
            player->movie = NULL;
        } else player->ended = 1;
    }
    return changed;
bad:
    player->failed = 1;
    return -1;
}
#endif
