// A worker owns its Facet context and movie bytes. The browser holds no decoder locks while
// work is in flight. A published texture is leased until releaseVideoFrame: the caller must
// finish compositing it before releasing it. With a presentation context, takeVideoWorkerFrame
// instead transfers ownership to the caller. No Document or Node is retained.
#ifndef WEB_VIDEO_WORKER_H
#define WEB_VIDEO_WORKER_H
#include <fcntl.h>
#include <pthread.h>
#include "X51.h"
#include "VideoPlayer.h"
#include "AudioPlayer.h"

#define VIDEO_WORKER_INPUT (64u << 10)

typedef struct {
    double position, duration;
    uint32_t width, height, texture;
    int ready, paused, ended, error;
    size_t inputPending;                // mailbox bytes not yet consumed by the parser
} VideoWorkerState;
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    uint8_t *bytes;
    size_t length, offset;
    int streaming, inputEnded;
    int stopped, wantsPause, leased, descriptor, presentation;
    uint32_t share, previous, destination, ownedTexture;
    double clock, gain;
    uint8_t *memory;
    VideoWorkerState state;
} VideoWorker;

// Under the mailbox lock; decoder work never holds this lock. Pause is recorded at the
// caller's clock, including when the worker is asleep while a frame is being displayed.
static inline void clockVideoWorker(VideoWorker *worker) {
    uint32_t now = x51Milliseconds();
    if (!worker->wantsPause && worker->state.ready && !worker->state.ended && !worker->state.error)
        worker->clock += (uint32_t)(now - worker->previous) / 1000.0;
    worker->previous = now;
}

static inline void disposeVideoWorker(VideoWorker *worker) {
    if (worker->descriptor >= 0) close(worker->descriptor);
    if (worker->presentation >= 0) close(worker->presentation);
    if (worker->memory) x51UnmapShare(worker->memory);
    free(worker->bytes);
    pthread_cond_destroy(&worker->changed);
    pthread_mutex_destroy(&worker->mutex);
    free(worker);
}

// Only the worker uses its command share, including for the presentation context.
static inline int forgetVideoWorkerTexture(VideoWorker *worker, uint32_t texture) {
    FacetForgetCommand command = { FacetForgetTexture, sizeof command / 4, texture };
    memcpy(worker->memory, &command, sizeof command);
    FacetWork work = { worker->share, sizeof command, sizeof command, 0, 0, 0, 0 };
    return write(worker->presentation, &work, sizeof work) == sizeof work && !work.failed;
}
// Poll unavailable decoder output at 4 ms, but do not sleep past a known presentation deadline.
static inline unsigned videoWorkerDelay(const VideoPlayer *player, double now) {
    if (!player->movie || player->paused || player->ended || player->failed || player->reanchor) return 4;
    double due = player->duration;
    if (player->presented < player->movie->count) {
        int64_t wanted = player->order[player->presented].time;
        unsigned slot = 0;
        for (; slot <= VIDEO_PLAYER_AHEAD; slot++) if (player->frames[slot].ready &&
            videoPlayerTimeMatches(player->frames[slot].reply.presentationTime, player->frames[slot].reply.timescale,
                                   wanted, player->movie->timescale)) break;
        if (slot > VIDEO_PLAYER_AHEAD) return 4;
        due = (double)wanted / player->movie->timescale;
    }
    double milliseconds = (due - player->position - fmax(0, now - player->anchor)) * 1000;
    if (milliseconds <= 0) return 0;
    if (milliseconds >= 4) return 4;
    return milliseconds < 1 ? 1 : (unsigned)milliseconds;
}



// The worker may parse one following fragment without touching the current decoder or textures.
// Both streams retain their allocations across swaps; each remains bounded by MP4_STREAM_LIMIT.
static inline int prefetchVideoWorkerInput(VideoPlayer *player, Mp4Stream *ahead,
                                          const void *bytes, size_t length, size_t *consumed) {
    *consumed = 0;
    if (!player->movie || ahead->failed) return -1;
    if (ahead->fragment) return 1;
    if (!ahead->initialization) {
        ahead->initialization = malloc(sizeof *ahead->initialization);
        if (!ahead->initialization) return -1;
        *ahead->initialization = *player->stream.initialization;
        ahead->initialization->samples = NULL;
        ahead->initialization->bytes = NULL;
    }
    ahead->initialization->continuation = player->movie->continuation;
    return appendMp4Stream(ahead, bytes, length, consumed);
}
static inline int advanceVideoWorkerInput(VideoPlayer *player, Mp4Stream *ahead) {
    if (player->movie || (!ahead->length && !ahead->fragment)) return 0;
    Mp4Stream previous = player->stream;
    player->stream = *ahead;
    *ahead = previous;
    if (!player->stream.fragment) return 0; // partial input continues in the active parser
    player->movie = player->stream.fragment;
    if (prepareVideoPlayerMovie(player)) {
        player->reanchor = 0; // Complete prefetch: charge handoff time to the existing clock.
        return 1;
    }
    player->failed = 1;
    return -1;
}

static void *runVideoWorker(void *argument) {
    VideoWorker *worker = argument;
    VideoPlayer player = { 0 };
    AudioPlayer audio = { .sound = -1 };
    Mp4Stream ahead = { 0 };
    worker->descriptor = open("/dev/facet", O_RDWR | O_CLOEXEC);
    if (worker->descriptor >= 0) worker->memory = x51CreateShare(FACET_LONGEST_WORK, X51ShareMain, &worker->share);
    int opened = worker->memory && (worker->streaming ?
        openStreamingVideoPlayer(&player, worker->descriptor, worker->share, worker->memory, FACET_LONGEST_WORK, 1, 1, 709) :
        openVideoPlayer(&player, worker->bytes, worker->length,
            worker->descriptor, worker->share, worker->memory, FACET_LONGEST_WORK, 1, 1, 709));
    if (opened && !worker->streaming)
        opened = openAudioPlayer(&audio, worker->bytes, worker->length, worker->descriptor, worker->share, worker->memory);
    pthread_mutex_lock(&worker->mutex);
    if (!opened) worker->state.error = 4;
    else if (player.movie) {
        worker->state.duration = player.duration;
        worker->state.width = player.movie->width;
        worker->state.height = player.movie->height;
        worker->state.ready = 1;
    }
    worker->previous = x51Milliseconds();
    while (!worker->stopped) {
        if (worker->ownedTexture && !worker->leased) {
            uint32_t texture = worker->ownedTexture;
            worker->ownedTexture = 0;
            pthread_mutex_unlock(&worker->mutex);
            int forgotten = forgetVideoWorkerTexture(worker, texture);
            pthread_mutex_lock(&worker->mutex);
            if (!forgotten) worker->state.error = 3;
            continue;
        }
        if (opened && !worker->state.error && worker->streaming && !player.movie &&
            (ahead.length || ahead.fragment)) {
            pthread_mutex_unlock(&worker->mutex);
            int result = advanceVideoWorkerInput(&player, &ahead);
            pthread_mutex_lock(&worker->mutex);
            if (result < 0) { worker->state.error = 4; worker->state.paused = 1; }
            else if (player.movie) worker->state.duration = player.duration;
        }
        if (opened && !worker->state.error && worker->streaming && !player.movie && !player.inputEnded &&
            (worker->length || worker->inputEnded)) {
            size_t offset = worker->offset, length = worker->length, consumed = 0;
            pthread_mutex_unlock(&worker->mutex);
            int result = length ? appendVideoPlayer(&player, worker->bytes + offset, length - offset, &consumed) :
                finishVideoPlayerInput(&player);
            pthread_mutex_lock(&worker->mutex);
            worker->offset += consumed;
            if (worker->offset == worker->length) worker->offset = worker->length = 0;
            if (result < 0) { worker->state.error = 4; worker->state.paused = 1; }
            else if (player.movie) {
                worker->state.duration = player.duration;
                worker->state.width = player.movie->width;
                worker->state.height = player.movie->height;
                if (!worker->state.ready) worker->state.ready = 1;
            }
            continue;
        }
        if (!opened || worker->state.error || (worker->wantsPause && player.started) || player.ended ||
            (worker->leased && !audio.movie) ||
            (worker->streaming && !player.movie && !player.inputEnded)) {
            pthread_cond_wait(&worker->changed, &worker->mutex);
            continue;
        }
        if (worker->streaming && player.movie && !ahead.fragment && worker->length) {
            size_t offset = worker->offset, length = worker->length, consumed = 0;
            pthread_mutex_unlock(&worker->mutex);
            int result = prefetchVideoWorkerInput(&player, &ahead, worker->bytes + offset, length - offset, &consumed);
            pthread_mutex_lock(&worker->mutex);
            worker->offset += consumed;
            if (worker->offset == worker->length) worker->offset = worker->length = 0;
            if (result < 0) { worker->state.error = 4; worker->state.paused = 1; continue; }
            // At most one mailbox chunk per presentation step; input cannot starve playback.
        }
        clockVideoWorker(worker);
        double now = worker->clock, gain = worker->gain;
        int leased = worker->leased, paused = worker->wantsPause;
        uint32_t destination = worker->destination, adopted = 0;
        pthread_mutex_unlock(&worker->mutex);
        if (player.paused) pauseVideoPlayer(&player, 0, now);
        // Prime the first picture while paused, without starting the sound or media clock.
        // A slow browser may retain a frame while scrolling. Keep audio moving without
        // replacing that leased texture or blocking on the browser's rendering work.
        int changed = leased ? (clockVideoPlayer(&player, now) ? 0 : -1) : stepVideoPlayer(&player, now);
        if (changed >= 0 && player.started && !paused && !stepAudioPlayer(&audio, player.position, gain)) changed = -1;
        if (changed > 0) {
            FacetWork wait = { worker->share, 1, 0, 0, 0, 0, 0 };
            if (write(worker->descriptor, &wait, sizeof wait) != sizeof wait || wait.failed) changed = -1;
        }
        if (changed > 0 && worker->presentation >= 0) {
            uint32_t token[4] = { 0 };
            if (!runVideoTransfer(worker->descriptor, worker->share, worker->memory, FACET_LONGEST_WORK,
                                  FacetTransferExport, player.texture, token)) changed = -1;
            else {
                player.used &= ~(1u << (player.texture - player.firstTexture));
                player.texture = 0;
                if (runVideoTransfer(worker->presentation, worker->share, worker->memory, FACET_LONGEST_WORK,
                                     FacetTransferAdopt, destination, token)) adopted = destination;
                else {
                    runVideoTransfer(worker->descriptor, worker->share, worker->memory, FACET_LONGEST_WORK,
                                     FacetTransferDiscard, 0, token);
                    changed = -1;
                }
            }
        }
        pthread_mutex_lock(&worker->mutex);
        if (!leased) worker->ownedTexture = adopted;
        worker->state.position = player.position;
        worker->state.paused = worker->wantsPause || player.ended || changed < 0;
        worker->state.ended = player.ended;
        if (changed < 0) worker->state.error = 3;
        else if (changed > 0 && !worker->stopped) {
            worker->state.texture = adopted ? adopted : player.texture;
            worker->state.ready = 3;
            worker->leased = 1;
        }
        if (!worker->stopped && (!worker->leased || audio.movie) && !worker->wantsPause && !player.ended && !worker->state.error &&
            !(worker->streaming && !player.movie && !player.inputEnded &&
              (worker->length || worker->inputEnded || ahead.length || ahead.fragment))) {
            clockVideoWorker(worker);
            unsigned delay = worker->leased ? 4 : videoWorkerDelay(&player, worker->clock);
            pthread_mutex_unlock(&worker->mutex);
            if (delay) x51Sleep(delay);
            pthread_mutex_lock(&worker->mutex);
        }
    }
    pthread_mutex_unlock(&worker->mutex);
    if (worker->ownedTexture) forgetVideoWorkerTexture(worker, worker->ownedTexture);
    closeMp4Stream(&ahead);
    closeAudioPlayer(&audio);
    closeVideoPlayer(&player);
    disposeVideoWorker(worker);
    return NULL;
}

// Copies the fetch result and retains the presentation descriptor. No decoder or GPU operation
// occurs on the calling thread. destination is an unused name reserved by the presentation owner.
// presentation -1 and destination 0 select the original worker-context lease interface.
static inline VideoWorker *createVideoWorker(const void *bytes, size_t length, int streaming, int presentation, uint32_t destination) {
    if ((streaming ? bytes != NULL || length != 0 : !bytes || !length || length > (256u << 20)) || presentation < -1 ||
        (presentation >= 0 ? !destination : destination != 0)) return NULL;
    VideoWorker *worker = calloc(1, sizeof *worker);
    if (!worker) return NULL;
    worker->descriptor = worker->presentation = -1;
    worker->destination = destination;
    worker->gain = 1;
    worker->wantsPause = worker->state.paused = 1;
    worker->streaming = streaming;
    worker->length = length;
    worker->bytes = malloc(streaming ? VIDEO_WORKER_INPUT : length);
    if (!worker->bytes) { free(worker); return NULL; }
    if (length) memcpy(worker->bytes, bytes, length);
    if (pthread_mutex_init(&worker->mutex, NULL)) { free(worker->bytes); free(worker); return NULL; }
    if (pthread_cond_init(&worker->changed, NULL)) { pthread_mutex_destroy(&worker->mutex); free(worker->bytes); free(worker); return NULL; }
    if (presentation >= 0) {
        worker->presentation = dup(presentation);
        if (worker->presentation < 0) { disposeVideoWorker(worker); return NULL; }
    }
    pthread_attr_t attributes;
    pthread_t thread;
    if (pthread_attr_init(&attributes)) { disposeVideoWorker(worker); return NULL; }
    int failed = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    if (!failed) failed = pthread_create(&thread, &attributes, runVideoWorker, worker);
    pthread_attr_destroy(&attributes);
    if (failed) { disposeVideoWorker(worker); return NULL; }
    return worker;
}
static inline VideoWorker *openPresentedVideoWorker(const void *bytes, size_t length, int presentation, uint32_t destination) {
    return createVideoWorker(bytes, length, 0, presentation, destination);
}
static inline VideoWorker *openVideoWorker(const void *bytes, size_t length) {
    return openPresentedVideoWorker(bytes, length, -1, 0);
}
// One bounded mailbox chunk plus active and prefetched fragments. The owner serializes all
// calls, including close. Parsing, decoder work and EOF validation stay on the worker thread.
static inline VideoWorker *openStreamingVideoWorker(int presentation, uint32_t destination) {
    return createVideoWorker(NULL, 0, 1, presentation, destination);
}
// 1: copied a prefix, 0: backpressure, -1: closed input or failure. Retry the unconsumed suffix.
// The occupied buffer stays immutable until the worker has consumed it outside the lock.
static inline int appendVideoWorker(VideoWorker *worker, const void *bytes, size_t length, size_t *consumed) {
    *consumed = 0;
    if (!worker || !bytes || !length) return -1;
    pthread_mutex_lock(&worker->mutex);
    int result = -1;
    if (worker->streaming && !worker->stopped && !worker->inputEnded && !worker->state.error) {
        result = 0;
        if (!worker->length) {
            *consumed = length < VIDEO_WORKER_INPUT ? length : VIDEO_WORKER_INPUT;
            memcpy(worker->bytes, bytes, *consumed);
            worker->length = *consumed;
            result = 1;
            pthread_cond_signal(&worker->changed);
        }
    }
    pthread_mutex_unlock(&worker->mutex);
    return result;
}
// Marks EOF after the accepted bytes, without waiting for pending frames. poll reports an
// empty or truncated stream as an error; ended is published only after the final frame.
static inline int finishVideoWorkerInput(VideoWorker *worker) {
    if (!worker) return 0;
    pthread_mutex_lock(&worker->mutex);
    int ok = worker->streaming && !worker->stopped && !worker->state.error;
    if (ok) { worker->inputEnded = 1; pthread_cond_signal(&worker->changed); }
    pthread_mutex_unlock(&worker->mutex);
    return ok;
}

// The owner serializes these calls. A lease survives Pause; release it only after GPU use ends.
static inline VideoWorkerState pollVideoWorker(VideoWorker *worker) {
    pthread_mutex_lock(&worker->mutex);
    VideoWorkerState state = worker->state;
    state.inputPending = worker->streaming ? worker->length - worker->offset : 0;
    pthread_mutex_unlock(&worker->mutex);
    return state;
}
// Takes an adopted frame without a GPU wait. The caller now owns it, even after worker close,
// and must eventually forget it on the presentation context. nextTexture is another reserved,
// unused name, distinct from the frame being taken. An invalid name leaves the mailbox alone.
static inline VideoWorkerState takeVideoWorkerFrame(VideoWorker *worker, uint32_t nextTexture) {
    pthread_mutex_lock(&worker->mutex);
    VideoWorkerState state = worker->state;
    state.inputPending = worker->streaming ? worker->length - worker->offset : 0;
    if (worker->presentation >= 0 && worker->leased && nextTexture && nextTexture != state.texture) {
        worker->ownedTexture = 0;
        worker->destination = nextTexture;
        worker->leased = 0;
        worker->state.texture = 0;
        pthread_cond_signal(&worker->changed);
    } else state.texture = 0;
    pthread_mutex_unlock(&worker->mutex);
    return state;
}
static inline void volumeVideoWorker(VideoWorker *worker, double gain) {
    pthread_mutex_lock(&worker->mutex);
    worker->gain = isfinite(gain) && gain >= 0 && gain <= 1 ? gain : 0;
    pthread_mutex_unlock(&worker->mutex);
}
static inline void pauseVideoWorker(VideoWorker *worker, int paused) {
    pthread_mutex_lock(&worker->mutex);
    clockVideoWorker(worker);
    worker->wantsPause = paused != 0;
    worker->state.paused = paused != 0 || worker->state.ended || worker->state.error;
    pthread_cond_signal(&worker->changed);
    pthread_mutex_unlock(&worker->mutex);
}
static inline void releaseVideoFrame(VideoWorker *worker) {
    pthread_mutex_lock(&worker->mutex);
    worker->leased = 0;
    worker->state.texture = 0;
    pthread_cond_signal(&worker->changed);
    pthread_mutex_unlock(&worker->mutex);
}
// After detaching a leased picture, this relinquishes the owner's pointer. Adopted frames still
// in the mailbox are discarded; frames taken by takeVideoWorkerFrame belong only to the caller.
// Cleanup is asynchronous; the caller must never touch worker again.
static inline void closeVideoWorker(VideoWorker *worker) {
    if (!worker) return;
    pthread_mutex_lock(&worker->mutex);
    worker->stopped = 1;
    pthread_cond_signal(&worker->changed);
    pthread_mutex_unlock(&worker->mutex);
}
#endif
