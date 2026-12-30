// What the GIF has for the Graphics Synthesizer, done at once or by a thread of its own, which the processors then need not wait for.
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "Gs.h"

#define ROOM (8u << 20)
#define MOST_FIELDS 2                   // that may wait to be drawn
struct GsQueue {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t came, went;
    uint8_t *bytes;
    _Atomic uint32_t written, done;     // positions, which go on for ever
    _Atomic uint32_t fields;            // that wait
    _Atomic int isAsleep, isWaited, isLeaving;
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
    case GsShowField:
        memcpy(gs->showing, data, sizeof gs->showing);
        if (gs->drawer.show) gs->drawer.show(gs, gs->drawer.context);
        break;
    }
}
static void *work(void *context) {
    Gs *gs = context;
    GsQueue *queue = gs->worker;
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
        perform(gs, &record, from + sizeof record);
        if (record.kind == GsShowField) atomic_fetch_sub(&queue->fields, 1);
        atomic_store(&queue->done, at + sizeOf(&record));
        if (atomic_load(&queue->isWaited)) { pthread_mutex_lock(&queue->lock); pthread_cond_signal(&queue->went); pthread_mutex_unlock(&queue->lock); }
    }
}
// Until no more than `bytes` and `fields` wait.
static void waitFor(GsQueue *queue, uint32_t bytes, uint32_t fields) {
    if (atomic_load(&queue->written) - atomic_load(&queue->done) <= bytes && atomic_load(&queue->fields) <= fields) return;
    pthread_mutex_lock(&queue->lock);
    atomic_store(&queue->isWaited, 1);
    while (atomic_load(&queue->written) - atomic_load(&queue->done) > bytes || atomic_load(&queue->fields) > fields) pthread_cond_wait(&queue->went, &queue->lock);
    atomic_store(&queue->isWaited, 0);
    pthread_mutex_unlock(&queue->lock);
}
static void publish(GsQueue *queue, uint32_t to) {
    atomic_store(&queue->written, to);
    if (atomic_load(&queue->isAsleep)) { pthread_mutex_lock(&queue->lock); pthread_cond_signal(&queue->came); pthread_mutex_unlock(&queue->lock); }
}
static void append(GsQueue *queue, const GsRecord *record, const uint8_t *data) {
    uint32_t size = sizeOf(record), at = atomic_load(&queue->written), rest = ROOM - at % ROOM;
    if (size > rest) { // it lies in one piece
        GsRecord skip = { .kind = GsSkip, .quads = (rest - (uint32_t)sizeof skip) / 16 };
        waitFor(queue, ROOM - rest, MOST_FIELDS);
        memcpy(queue->bytes + at % ROOM, &skip, sizeof skip);
        publish(queue, at += rest);
    }
    waitFor(queue, ROOM - size, MOST_FIELDS);
    memcpy(queue->bytes + at % ROOM, record, sizeof *record);
    if (record->quads) memcpy(queue->bytes + at % ROOM + sizeof *record, data, record->quads * 16);
    publish(queue, at + size);
}

void gsDo(Gs *gs, const GsRecord *record, const uint8_t *data) {
    if (!gs->worker) { perform(gs, record, data); return; }
    GsRecord part = *record;
    while (part.kind == GsImageRun && part.quads > ROOM / 64) { // a large one in pieces
        GsRecord some = part;
        some.quads = ROOM / 64;
        append(gs->worker, &some, data);
        data += some.quads * 16; part.quads -= some.quads;
    }
    append(gs->worker, &part, data);
}
void gsShowField(Gs *gs) {
    uint8_t data[sizeof gs->showing + 8] = { 0 };
    memcpy(data, gs->display, sizeof gs->showing);
    if (gs->worker) { waitFor(gs->worker, ROOM, MOST_FIELDS - 1); atomic_fetch_add(&gs->worker->fields, 1); }
    gsDo(gs, &(GsRecord){ .kind = GsShowField, .quads = sizeof data / 16 }, data);
}
void gsFinish(Gs *gs) { if (gs->worker) waitFor(gs->worker, 0, 0); }

int gsStartThread(Gs *gs) {
    GsQueue *queue = calloc(1, sizeof *queue);
    if (queue) queue->bytes = malloc(ROOM);
    if (!queue || !queue->bytes) { free(queue); return 0; }
    pthread_mutex_init(&queue->lock, NULL); pthread_cond_init(&queue->came, NULL); pthread_cond_init(&queue->went, NULL);
    gs->worker = queue;
    if (pthread_create(&queue->thread, NULL, work, gs)) { gs->worker = NULL; free(queue->bytes); free(queue); return 0; }
    return 1;
}
void gsStopThread(Gs *gs) {
    GsQueue *queue = gs->worker;
    if (!queue) return;
    gsFinish(gs);
    pthread_mutex_lock(&queue->lock);
    atomic_store(&queue->isLeaving, 1);
    pthread_cond_signal(&queue->came);
    pthread_mutex_unlock(&queue->lock);
    pthread_join(queue->thread, NULL);
    gs->worker = NULL;
    free(queue->bytes); free(queue);
}
