// A worker owns its Facet context and movie bytes. The browser holds no decoder locks while
// work is in flight. A published texture is leased until releaseVideoFrame: the caller must
// finish compositing it on this context before releasing it. No Document or Node is retained.
#ifndef WEB_VIDEO_WORKER_H
#define WEB_VIDEO_WORKER_H
#include <fcntl.h>
#include <pthread.h>
#include "X51.h"
#include "VideoPlayer.h"

typedef struct {
    double position, duration;
    uint32_t width, height, texture;
    int ready, paused, ended, error;
} VideoWorkerState;
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    uint8_t *bytes;
    size_t length;
    int stopped, wantsPause, leased, descriptor;
    uint32_t share, previous;
    double clock;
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
    if (worker->memory) x51UnmapShare(worker->memory);
    free(worker->bytes);
    pthread_cond_destroy(&worker->changed);
    pthread_mutex_destroy(&worker->mutex);
    free(worker);
}

static void *runVideoWorker(void *argument) {
    VideoWorker *worker = argument;
    VideoPlayer player = { 0 };
    worker->descriptor = open("/dev/facet", O_RDWR | O_CLOEXEC);
    if (worker->descriptor >= 0) worker->memory = x51CreateShare(FACET_LONGEST_WORK, X51ShareMain, &worker->share);
    int opened = worker->memory && openVideoPlayer(&player, worker->bytes, worker->length,
        worker->descriptor, worker->share, worker->memory, FACET_LONGEST_WORK, 1, 1, 709);
    pthread_mutex_lock(&worker->mutex);
    if (!opened) worker->state.error = 4;
    else {
        worker->state.duration = player.duration;
        worker->state.width = player.movie->width;
        worker->state.height = player.movie->height;
        worker->state.ready = 1;
    }
    worker->previous = x51Milliseconds();
    while (!worker->stopped) {
        if (!opened || worker->state.error || worker->leased || worker->wantsPause || player.ended) {
            pthread_cond_wait(&worker->changed, &worker->mutex);
            continue;
        }
        clockVideoWorker(worker);
        double now = worker->clock;
        pthread_mutex_unlock(&worker->mutex);
        if (player.paused) pauseVideoPlayer(&player, 0, 0);
        int changed = stepVideoPlayer(&player, now);
        if (changed > 0) {
            FacetWork wait = { worker->share, 1, 0, 0, 0, 0, 0 };
            if (write(worker->descriptor, &wait, sizeof wait) != sizeof wait || wait.failed) changed = -1;
        }
        pthread_mutex_lock(&worker->mutex);
        worker->state.position = player.position;
        worker->state.paused = worker->wantsPause || player.ended || changed < 0;
        worker->state.ended = player.ended;
        if (changed < 0) worker->state.error = 3;
        else if (changed > 0 && !worker->stopped) {
            worker->state.texture = player.texture;
            worker->state.ready = 3;
            worker->leased = 1;
        }
        if (!worker->stopped && !worker->leased && !worker->wantsPause && !player.ended && !worker->state.error) {
            pthread_mutex_unlock(&worker->mutex);
            x51Sleep(4);
            pthread_mutex_lock(&worker->mutex);
        }
    }
    pthread_mutex_unlock(&worker->mutex);
    closeVideoPlayer(&player);
    disposeVideoWorker(worker);
    return NULL;
}

// Copies the fetch result. No decoder or GPU operation occurs on the calling thread.
static inline VideoWorker *openVideoWorker(const void *bytes, size_t length) {
    if (!bytes || !length || length > (256u << 20)) return NULL;
    VideoWorker *worker = calloc(1, sizeof *worker);
    if (!worker) return NULL;
    worker->descriptor = -1;
    worker->wantsPause = worker->state.paused = 1;
    worker->length = length;
    worker->bytes = malloc(length);
    if (!worker->bytes) { free(worker); return NULL; }
    memcpy(worker->bytes, bytes, length);
    if (pthread_mutex_init(&worker->mutex, NULL)) { free(worker->bytes); free(worker); return NULL; }
    if (pthread_cond_init(&worker->changed, NULL)) { pthread_mutex_destroy(&worker->mutex); free(worker->bytes); free(worker); return NULL; }
    pthread_attr_t attributes;
    pthread_t thread;
    if (pthread_attr_init(&attributes)) { disposeVideoWorker(worker); return NULL; }
    int failed = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    if (!failed) failed = pthread_create(&thread, &attributes, runVideoWorker, worker);
    pthread_attr_destroy(&attributes);
    if (failed) { disposeVideoWorker(worker); return NULL; }
    return worker;
}

// The owner serializes these calls. A lease survives Pause; release it only after GPU use ends.
static inline VideoWorkerState pollVideoWorker(VideoWorker *worker) {
    pthread_mutex_lock(&worker->mutex);
    VideoWorkerState state = worker->state;
    pthread_mutex_unlock(&worker->mutex);
    return state;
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
// After detaching the picture and ending its lease, this relinquishes the owner's pointer.
// Cleanup is asynchronous; the caller must never touch worker again.
static inline void closeVideoWorker(VideoWorker *worker) {
    if (!worker) return;
    pthread_mutex_lock(&worker->mutex);
    worker->stopped = 1;
    pthread_cond_signal(&worker->changed);
    pthread_mutex_unlock(&worker->mutex);
}
#endif
