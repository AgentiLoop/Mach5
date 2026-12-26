// Sounds pages bring: Opus in Ogg files (RFC 7845), as most music and speech on the web is. libopus (Opus/) makes samples of the
// packets, on a thread of its own, so that a page goes on while minutes of music are read.
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "Sound.h"
#include "Opus/include/opus.h"

#define MOST_SECONDS 3600
#define MOST_FRAMES (SOUND_FILE_RATE * 120 / 1000)      // of one packet

typedef struct Job {
    int number, isDone, isUnwanted;
    uint8_t *bytes;
    size_t length;
    Sound sound;
    struct Job *next;
} Job;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static Job *jobs;               // in the order they came
static int isReading, lastNumber;

static uint32_t wordAt(const uint8_t *at) { return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24; }

int isOggOpus(const uint8_t *bytes, size_t length) {
    if (length < 47 || memcmp(bytes, "OggS", 4) != 0) return 0;
    size_t start = 27u + bytes[26];
    return start + 19 <= length && memcmp(bytes + start, "OpusHead", 8) == 0;
}

typedef struct { uint8_t flags, segmentCount; const uint8_t *segments, *body; uint64_t samples; uint32_t stream; size_t bodyLength; } Page;
// The next page; 0: there is none.
static int nextPage(const uint8_t *bytes, size_t length, size_t *at, Page *page) {
    for (; *at + 27 <= length; ++*at) {
        const uint8_t *head = bytes + *at;
        if (memcmp(head, "OggS", 4) != 0 || head[4] != 0) continue;     // what is broken is stepped over
        *page = (Page){ .flags = head[5], .segmentCount = head[26], .segments = head + 27, .body = head + 27 + head[26], .samples = wordAt(head + 6) | (uint64_t)wordAt(head + 10) << 32, .stream = wordAt(head + 14) };
        if (*at + 27 + page->segmentCount > length) return 0;
        for (int index = 0; index < page->segmentCount; index++) page->bodyLength += page->segments[index];
        size_t left = length - *at - 27 - page->segmentCount;
        if (page->bodyLength > left) page->bodyLength = left;           // the file ends early
        *at += 27u + page->segmentCount + page->bodyLength;
        return 1;
    }
    return 0;
}

static int decode(Job *job) {
    const uint8_t *head = job->bytes + 27 + job->bytes[26];
    Sound *sound = &job->sound;
    int channels = head[9], skipped = (head[10] | head[11] << 8) / (48000 / SOUND_FILE_RATE), wrong = 0;
    uint32_t stream = wordAt(job->bytes + 14);
    if (head[8] >> 4 || channels < 1 || channels > SOUND_CHANNELS || head[18]) return 0;
    uint64_t end = 0;
    size_t at = 0;
    Page page;
    while (nextPage(job->bytes, job->length, &at, &page)) if (page.stream == stream && page.samples != UINT64_MAX && page.samples > end) end = page.samples;
    end /= 48000 / SOUND_FILE_RATE;
    if (end <= (uint64_t)skipped || end > (uint64_t)MOST_SECONDS * SOUND_FILE_RATE) return 0;
    size_t length = (size_t)end - (size_t)skipped, made = 0, held = 0, room = 0;
    uint8_t *packet = NULL;             // one that goes on in the next page
    float *samples = malloc(sizeof *samples * MOST_FRAMES * (size_t)channels);
    OpusDecoder *decoder = opus_decoder_create(SOUND_FILE_RATE, channels, &wrong);
    for (int channel = 0; channel < channels; channel++) { sound->samples[channel] = calloc(length, sizeof(float)); if (!sound->samples[channel]) wrong = 1; }
    if (!samples || !decoder || wrong) goto done;
    opus_decoder_ctl(decoder, OPUS_SET_GAIN((int16_t)(head[16] | head[17] << 8)));
    wrong = 1;
    at = 0;
    for (int number = 0; made < length && !job->isUnwanted && nextPage(job->bytes, job->length, &at, &page);) {
        if (page.stream != stream) continue;
        const uint8_t *from = page.body, *last = page.body + page.bodyLength;
        if (!(page.flags & 1)) held = 0;
        for (int index = 0; index < page.segmentCount && from < last;) {
            size_t bytes = 0;
            int isWhole = 0;
            while (index < page.segmentCount && !isWhole) { bytes += page.segments[index]; isWhole = page.segments[index++] < 255; }
            if (bytes > (size_t)(last - from)) { bytes = (size_t)(last - from); isWhole = 0; }
            const uint8_t *whole = from;
            size_t wholeBytes = bytes;
            if (held || !isWhole) {
                if (held + bytes > room) { uint8_t *more = realloc(packet, held + bytes + 4096); if (!more) goto done; packet = more; room = held + bytes + 4096; }
                memcpy(packet + held, from, bytes);
                held += bytes;
                whole = packet; wholeBytes = held;
            }
            from += bytes;
            if (!isWhole) break;
            held = 0;
            if (number++ < 2) continue;         // the header, and what the piece is called
            int count = opus_decode_float(decoder, whole, (opus_int32)wholeBytes, samples, MOST_FRAMES, 0);
            if (count < 0) count = opus_decode_float(decoder, NULL, 0, samples, SOUND_FILE_RATE / 50, 0);      // broken: as it might have gone on
            for (int frame = 0; frame < count; frame++) {
                if (skipped) { skipped--; continue; }
                if (made == length) break;
                for (int channel = 0; channel < channels; channel++) sound->samples[channel][made] = samples[frame * channels + channel];
                made++;
            }
            if (count > 0) wrong = 0;
        }
    }
done:
    if (decoder) opus_decoder_destroy(decoder);
    free(samples);
    free(packet);
    if (!wrong) { sound->channels = channels; sound->length = length; return 1; }
    for (int channel = 0; channel < channels; channel++) { free(sound->samples[channel]); sound->samples[channel] = NULL; }
    return 0;
}

static void discard(Job *job) {
    for (Job **place = &jobs; *place; place = &(*place)->next) if (*place == job) { *place = job->next; break; }
    for (int channel = 0; channel < SOUND_CHANNELS; channel++) free(job->sound.samples[channel]);
    free(job->bytes);
    free(job);
}

// Reads all there are, and is over then. The mutex is not held while it reads.
static void *readAll(void *nothing) {
    (void)nothing;
    pthread_mutex_lock(&mutex);
    for (;;) {
        Job *job = jobs;
        while (job && job->isDone) job = job->next;
        if (!job) break;
        pthread_mutex_unlock(&mutex);
        decode(job);
        pthread_mutex_lock(&mutex);
        free(job->bytes);
        job->bytes = NULL;
        job->isDone = 1;
        if (job->isUnwanted) discard(job);
    }
    isReading = 0;
    pthread_mutex_unlock(&mutex);
    return NULL;
}

int beginSound(const uint8_t *bytes, size_t length) {
    Job *job = isOggOpus(bytes, length) ? calloc(1, sizeof *job) : NULL, **last = &jobs;
    if (!job) return -1;
    job->bytes = malloc(length);
    if (!job->bytes) { free(job); return -1; }
    memcpy(job->bytes, bytes, length);
    job->length = length;
    pthread_mutex_lock(&mutex);
    int number = job->number = ++lastNumber, isAlone = 0;
    while (*last) last = &(*last)->next;
    *last = job;
    if (!isReading) {
        pthread_t thread;
        isReading = 1;
        if (pthread_create(&thread, NULL, readAll, NULL) == 0) pthread_detach(thread); else isAlone = 1;
    }
    pthread_mutex_unlock(&mutex);
    if (isAlone) readAll(NULL);         // the page waits for it, then
    return number;
}

int takeSound(int number, Sound *sound) {
    int state = -1;
    pthread_mutex_lock(&mutex);
    for (Job *job = jobs; job; job = job->next) if (job->number == number && !job->isUnwanted) {
        if (!job->isDone) { state = 0; break; }
        state = job->sound.length ? 1 : -1;
        *sound = job->sound;            // theirs now
        memset(&job->sound, 0, sizeof job->sound);
        discard(job);
        break;
    }
    pthread_mutex_unlock(&mutex);
    return state;
}

void endSounds(void) {
    pthread_mutex_lock(&mutex);
    for (Job *job = jobs, *next; job; job = next) {
        next = job->next;
        if (job->isDone) discard(job); else job->isUnwanted = 1;        // whoever reads it does that
    }
    pthread_mutex_unlock(&mutex);
}
