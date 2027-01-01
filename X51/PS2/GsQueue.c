// What the GIF has for the Graphics Synthesizer, done at once or by a thread of its own, which the processors then need not wait for; and before
// that the larger vector unit, likewise. All goes the same way, so that it stays in its order.
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "Gs.h"
#ifndef __APPLE__
#include "X51.h"
#endif

#define ROOM (8u << 20)
#define MOST_UNSAID (128u << 10)        // bytes that may lie there before the thread is woken up for them, which takes long
#define MOST_FIELDS 3                   // that may wait to be drawn
typedef void Perform(Gs *gs, const GsRecord *record, const uint8_t *data);
struct GsQueue {
    Gs *gs;
    Perform *perform;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t came, went;
    uint8_t *bytes;
    _Atomic uint32_t written, done;     // positions, which go on for ever
    _Atomic uint32_t fields;            // that wait
    _Atomic int isAsleep, isWaited, isLeaving;
    uint32_t said;                      // up to where it was told that there is something
    _Atomic uint32_t signalCount;
    struct { uint32_t number; uint64_t value; } signals[16];
};

// In 32 bytes each, so that there is always room for one more head before the end.
static uint32_t sizeOf(const GsRecord *record) { return ((uint32_t)sizeof *record + record->quads * 16 + 31) & ~31u; }

static void perform(Gs *gs, const GsRecord *record, const uint8_t *data) {
    uint64_t quad[2];
    uint32_t name = record->name;
    switch (record->kind) {
    case GsStart:
        gs->color = (gs->color & 0xFFFFFFFFu) | 0x3F80000000000000ull;
        if (record->value >> 63) gsWrite(gs, 0, record->value & 0x7FF);
        break;
    case GsPackedRun:
        for (uint32_t index = 0; index < record->quads; index++) {
            memcpy(quad, data + index * 16, 16);
            gsPacked(gs, record->names >> name * 4 & 15, quad);
            if (++name == record->nameCount) name = 0;
        }
        break;
    case GsListRun:
        for (uint64_t index = 0; index < record->value; index++) {
            uint32_t number = record->names >> name * 4 & 15;
            memcpy(quad, data + index * 8, 8);
            if (number < 14) gsWrite(gs, number, quad[0]);
            if (++name == record->nameCount) name = 0;
        }
        break;
    case GsImageRun: gsImage(gs, data, record->quads * 16); break;
    case GsUnitWords: gs->unit(gs->board, (const uint32_t *)(const void *)data, (uint32_t)record->value); break;
    case GsShowField:
        memcpy(gs->showing, data, sizeof gs->showing);
        if (gs->drawer.show) gs->drawer.show(gs, gs->drawer.context);
        break;
    }
}
static void wake(GsQueue *queue) {
    uint32_t to = atomic_load(&queue->written);
    if (queue->said == to) return;
    queue->said = to;
    if (atomic_load(&queue->isAsleep)) { pthread_mutex_lock(&queue->lock); pthread_cond_signal(&queue->came); pthread_mutex_unlock(&queue->lock); }
}
static void *work(void *context) {
    GsQueue *queue = context;
#ifndef __APPLE__
    x51KeepTime(1);         // who emulates waits for this
#endif
    for (;;) {
        uint32_t at = atomic_load(&queue->done);
        if (at == atomic_load(&queue->written)) {
            pthread_mutex_lock(&queue->lock);
            atomic_store(&queue->isAsleep, 1);
            while (at == atomic_load(&queue->written) && !atomic_load(&queue->isLeaving)) pthread_cond_wait(&queue->came, &queue->lock);
            atomic_store(&queue->isAsleep, 0);
            pthread_mutex_unlock(&queue->lock);
            if (at == atomic_load(&queue->written)) return NULL;
        }
        GsRecord record;
        const uint8_t *from = queue->bytes + at % ROOM;
        memcpy(&record, from, sizeof record);
        queue->perform(queue->gs, &record, from + sizeof record);
        if (queue == queue->gs->front) wake(queue->gs->worker);
        if (record.kind == GsShowField && queue == queue->gs->worker) atomic_fetch_sub(&queue->fields, 1);
        atomic_store(&queue->done, at + sizeOf(&record));
        if (atomic_load(&queue->isWaited)) { pthread_mutex_lock(&queue->lock); pthread_cond_broadcast(&queue->went); pthread_mutex_unlock(&queue->lock); }
    }
}
// Until no more than `bytes` and `fields` wait.
static void waitFor(GsQueue *queue, uint32_t bytes, uint32_t fields) {
    if (atomic_load(&queue->written) - atomic_load(&queue->done) <= bytes && atomic_load(&queue->fields) <= fields) return;
    pthread_mutex_lock(&queue->lock);
    atomic_fetch_add(&queue->isWaited, 1);
    while (atomic_load(&queue->written) - atomic_load(&queue->done) > bytes || atomic_load(&queue->fields) > fields) pthread_cond_wait(&queue->went, &queue->lock);
    atomic_fetch_sub(&queue->isWaited, 1);
    pthread_mutex_unlock(&queue->lock);
}
static void publish(GsQueue *queue, uint32_t to) {
    atomic_store(&queue->written, to);
    if (to - queue->said > MOST_UNSAID) wake(queue);
}
static void append(GsQueue *queue, const GsRecord *record, const uint8_t *data) {
    uint32_t size = sizeOf(record), at = atomic_load(&queue->written), rest = ROOM - at % ROOM;
    if (size > rest) { // it lies in one piece
        GsRecord skip = { .kind = GsSkip, .quads = (rest - (uint32_t)sizeof skip) / 16 };
        if (at - atomic_load(&queue->done) > ROOM - rest) { wake(queue); waitFor(queue, ROOM - rest, MOST_FIELDS); }
        memcpy(queue->bytes + at % ROOM, &skip, sizeof skip);
        publish(queue, at += rest);
    }
    if (at - atomic_load(&queue->done) > ROOM - size) { wake(queue); waitFor(queue, ROOM - size, MOST_FIELDS); }
    memcpy(queue->bytes + at % ROOM, record, sizeof *record);
    if (record->quads) memcpy(queue->bytes + at % ROOM + sizeof *record, data, record->quads * 16);
    publish(queue, at + size);
}

static void give(GsQueue *queue, const GsRecord *record, const uint8_t *data) {
    GsRecord part = *record;
    while (part.kind == GsImageRun && part.quads > ROOM / 64) { // a large one in pieces
        GsRecord some = part;
        some.quads = ROOM / 64;
        append(queue, &some, data);
        data += some.quads * 16; part.quads -= some.quads;
    }
    append(queue, &part, data);
}
void gsPass(Gs *gs, const GsRecord *record, const uint8_t *data) { if (gs->worker && record->kind != GsUnitWords) give(gs->worker, record, data); else perform(gs, record, data); }
void gsDo(Gs *gs, const GsRecord *record, const uint8_t *data) { if (gs->front) give(gs->front, record, data); else gsPass(gs, record, data); }
// Only the main processor's side says this: whoever has the first queue that there is.
void gsWake(Gs *gs) { if (gs->front) wake(gs->front); else if (gs->worker) wake(gs->worker); }
void gsShowField(Gs *gs) {
    uint8_t data[sizeof gs->showing + 8] = { 0 };
    memcpy(data, gs->display, sizeof gs->showing);
    gsWake(gs);
    if (gs->worker) {
        if (atomic_load(&gs->worker->fields) >= MOST_FIELDS) gs->heldUp++;
        waitFor(gs->worker, ROOM, MOST_FIELDS - 1);
        atomic_fetch_add(&gs->worker->fields, 1);
    }
    gsDo(gs, &(GsRecord){ .kind = GsShowField, .quads = sizeof data / 16 }, data);
    gsWake(gs);
}
void gsFinish(Gs *gs) {
    gsWake(gs);
    if (gs->front) waitFor(gs->front, 0, 0);
    if (gs->worker) waitFor(gs->worker, 0, 0);
}

void gsLateSignal(Gs *gs, uint32_t number, uint64_t value) {
    GsQueue *queue = gs->front;
    if (!queue) { gsSignal(gs, number, value); return; }
    pthread_mutex_lock(&queue->lock);
    uint32_t count = atomic_load(&queue->signalCount);
    if (count < 16) { queue->signals[count].number = number; queue->signals[count].value = value; atomic_store(&queue->signalCount, count + 1); }
    pthread_mutex_unlock(&queue->lock);
}
void gsHearSignals(Gs *gs) {
    GsQueue *queue = gs->front;
    if (!queue || !atomic_load(&queue->signalCount)) return;
    pthread_mutex_lock(&queue->lock);
    for (uint32_t index = 0; index < atomic_load(&queue->signalCount); index++) gsSignal(gs, queue->signals[index].number, queue->signals[index].value);
    atomic_store(&queue->signalCount, 0);
    pthread_mutex_unlock(&queue->lock);
}

static GsQueue *start(Gs *gs, Perform *perform) {
    GsQueue *queue = calloc(1, sizeof *queue);
    if (queue) queue->bytes = malloc(ROOM);
    if (!queue || !queue->bytes) { free(queue); return NULL; }
    queue->gs = gs; queue->perform = perform;
    pthread_mutex_init(&queue->lock, NULL); pthread_cond_init(&queue->came, NULL); pthread_cond_init(&queue->went, NULL);
    if (pthread_create(&queue->thread, NULL, work, queue)) { free(queue->bytes); free(queue); return NULL; }
    return queue;
}
static void stop(GsQueue *queue) {
    if (!queue) return;
    pthread_mutex_lock(&queue->lock);
    atomic_store(&queue->isLeaving, 1);
    pthread_cond_signal(&queue->came);
    pthread_mutex_unlock(&queue->lock);
    pthread_join(queue->thread, NULL);
    free(queue->bytes); free(queue);
}
int gsStartThreads(Gs *gs, int count) {
    if (!(gs->worker = start(gs, perform))) return 0;
    if (count > 1) gs->front = start(gs, gsPass);
    return 1;
}
void gsStopThreads(Gs *gs) {
    gsFinish(gs);
    stop(gs->front); gs->front = NULL;
    stop(gs->worker); gs->worker = NULL;
}
