// What QuickJS has made of the scripts of pages is kept for the next visit: reading that takes a tenth of the time.
//
// QuickJS believes whatever is in such bytecode, so nobody else may write any: each file has a sum in it that only somebody with this
// user's key can make, of its contents and of the script it is of, down to the last letter. Another script, address or QuickJS: another name.
//
// Functions can be asked for their text, so that is in the bytecode, of each function again in the one around it. All of it is
// in the script, too, which is here in any case. So a file only has what is not, and where in the script the rest is.
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "Compiled.h"

#define LEAST_SCRIPT 4096               // bytes; a smaller one is compiled as fast as a file is opened
#define LARGEST_SCRIPT (16u << 20)
#define LARGEST_BYTECODE (256u << 20)
#define MOST_WAITING (96u << 20)        // bytes of all that wait to be written
#define MARK "X51c"
#define HEAD_BYTES 20                   // the mark and the sum

// MARK: - Sums

static uint64_t wordAt(const uint8_t *bytes) { uint64_t word = 0; for (int index = 7; index >= 0; index--) word = word << 8 | bytes[index]; return word; }
static void putWord(uint8_t *bytes, uint64_t word) { for (int index = 0; index < 8; index++) bytes[index] = (uint8_t)(word >> index * 8); }
#define TURN(word, count) ((word) << (count) | (word) >> (64 - (count)))
#define ROUND() (a += b, b = TURN(b, 13), b ^= a, a = TURN(a, 32), c += d, d = TURN(d, 16), d ^= c, a += d, d = TURN(d, 21), d ^= a, c += b, b = TURN(b, 17), b ^= c, c = TURN(c, 32))

void sumWithKey(const uint8_t key[KEPT_KEY_BYTES], const void *bytes, size_t length, uint8_t sum[16]) {
    const uint8_t *from = bytes, *end = from + (length & ~(size_t)7);
    uint64_t first = wordAt(key), second = wordAt(key + 8), last = (uint64_t)length << 56;
    uint64_t a = first ^ 0x736F6D6570736575u, b = second ^ 0x646F72616E646F6Du ^ 0xEE, c = first ^ 0x6C7967656E657261u, d = second ^ 0x7465646279746573u;
    for (; from < end; from += 8) { uint64_t word = wordAt(from); d ^= word; ROUND(); ROUND(); a ^= word; }
    for (size_t index = 0; index < (length & 7); index++) last |= (uint64_t)from[index] << index * 8;
    d ^= last; ROUND(); ROUND(); a ^= last;
    c ^= 0xEE; ROUND(); ROUND(); ROUND(); ROUND();
    putWord(sum, a ^ b ^ c ^ d);
    b ^= 0xDD; ROUND(); ROUND(); ROUND(); ROUND();
    putWord(sum + 8, a ^ b ^ c ^ d);
}

// MARK: - Without what is in the script

#define PIECE 16                        // so many bytes in a row are looked for; what is as long as two of them is found for sure

static size_t putNumber(uint8_t *to, size_t number) {
    size_t count = 0;
    for (; number >= 128; number >>= 7) to[count++] = (uint8_t)(number | 128);
    to[count++] = (uint8_t)number;
    return count;
}
static int takeNumber(const uint8_t **from, const uint8_t *end, size_t *number) {
    *number = 0;
    for (int bits = 0; *from < end && bits < 35; bits += 7) { uint8_t byte = *(*from)++; *number |= (size_t)(byte & 127) << bits; if (byte < 128) return 1; }
    return 0;
}

static uint32_t placeFor(const uint8_t *bytes, int bits) {
    uint64_t words[2];
    memcpy(words, bytes, sizeof words);
    return (uint32_t)((words[0] * 0x9E3779B97F4A7C15u ^ TURN(words[1], 29) * 0xC2B2AE3D27D4EB4Fu) * 0x9E3779B97F4A7C15u >> (64 - bits));
}

// The length of all, and then again and again: how many bytes come here, these, how many follow from the script, and from where.
uint8_t *packAgainst(const uint8_t *text, size_t textLength, const uint8_t *bytes, size_t length, size_t before, size_t *packedLength) {
    int bits = 10;
    while (bits < 24 && ((size_t)1 << bits) < textLength / PIECE * 2) bits++;
    uint32_t *places = calloc((size_t)1 << bits, sizeof *places);       // one more than where in the script a piece is; 0: none
    uint8_t *packed = malloc(before + length + length / 8 + 64);        // what is copied is longer than what says so
    size_t done = before, start = 0, at = 0;
    if (!places || !packed) { free(places); free(packed); return NULL; }
    for (size_t place = 0; place + PIECE <= textLength; place += PIECE) { uint32_t *one = &places[placeFor(text + place, bits)]; if (!*one) *one = (uint32_t)place + 1; }
    done += putNumber(packed + done, length);
    while (at + PIECE <= length) {
        size_t place = places[placeFor(bytes + at, bits)];
        if (!place-- || memcmp(text + place, bytes + at, PIECE) != 0) { at++; continue; }
        size_t back = 0, count = PIECE;
        while (back < at - start && back < place && text[place - back - 1] == bytes[at - back - 1]) back++;
        while (at + count < length && place + count < textLength && text[place + count] == bytes[at + count]) count++;
        at -= back;
        done += putNumber(packed + done, at - start);
        memcpy(packed + done, bytes + start, at - start);
        done += at - start;
        done += putNumber(packed + done, count + back);
        done += putNumber(packed + done, place - back);
        start = at += count + back;
    }
    done += putNumber(packed + done, length - start);
    memcpy(packed + done, bytes + start, length - start);
    free(places);
    *packedLength = done + length - start;
    return packed;
}

uint8_t *unpackAgainst(const uint8_t *text, size_t textLength, const uint8_t *packed, size_t packedLength, size_t *length) {
    const uint8_t *from = packed, *end = packed + packedLength;
    size_t whole, count, place, done = 0;
    if (!takeNumber(&from, end, &whole) || !whole || whole > LARGEST_BYTECODE) return NULL;
    uint8_t *bytes = malloc(whole);
    while (bytes) {
        if (!takeNumber(&from, end, &count) || count > (size_t)(end - from) || count > whole - done) break;
        memcpy(bytes + done, from, count);
        from += count;
        done += count;
        if (done == whole && from == end) { *length = whole; return bytes; }
        if (!takeNumber(&from, end, &count) || !takeNumber(&from, end, &place) || count > whole - done || place > textLength || count > textLength - place) break;
        memcpy(bytes + done, text + place, count);
        done += count;
    }
    free(bytes);
    return NULL;
}

// MARK: - Written when there is time

typedef struct Job {
    struct Job *next;
    uint8_t *text, *bytes, key[KEPT_KEY_BYTES], name[16];
    size_t textLength, length;
    void (*keep)(uint64_t name, const void *bytes, size_t length);
} Job;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t isDone = PTHREAD_COND_INITIALIZER;
static Job *jobs, **lastJob = &jobs;
static size_t waiting;
static int isWriting;

static void freeJob(Job *job) { free(job->text); free(job->bytes); free(job); }

// What the sum in a file is of: which script it is for, and all that follows.
static void sumOfFile(const uint8_t key[KEPT_KEY_BYTES], const uint8_t name[16], const uint8_t *packed, size_t length, uint8_t sum[16]) {
    uint8_t both[33] = "f";
    memcpy(both + 1, name, 16);
    sumWithKey(key, packed, length, both + 17);
    sumWithKey(key, both, sizeof both, sum);
}

static void writeJob(const Job *job) {
    size_t length;
    uint8_t *file = packAgainst(job->text, job->textLength, job->bytes, job->length, HEAD_BYTES, &length);
    if (!file) return;
    memcpy(file, MARK, 4);
    sumOfFile(job->key, job->name, file + HEAD_BYTES, length - HEAD_BYTES, file + 4);
    job->keep(wordAt(job->name) | 1, file, length);
    free(file);
}

static void *writeAll(void *nothing) {
    (void)nothing;
    pthread_mutex_lock(&mutex);
    while (jobs) {
        Job *job = jobs;
        jobs = job->next;
        if (!jobs) lastJob = &jobs;
        pthread_mutex_unlock(&mutex);
        writeJob(job);
        pthread_mutex_lock(&mutex);
        waiting -= job->textLength + job->length;
        freeJob(job);
    }
    isWriting = 0;
    pthread_cond_signal(&isDone);
    pthread_mutex_unlock(&mutex);
    return NULL;
}

void keepCompiled(int isWaitedFor) {
    pthread_t thread;
    pthread_mutex_lock(&mutex);
    if (jobs && !isWriting && pthread_create(&thread, NULL, writeAll, NULL) == 0) { pthread_detach(thread); isWriting = 1; }
    while (isWaitedFor && isWriting) pthread_cond_wait(&isDone, &mutex);
    pthread_mutex_unlock(&mutex);
}

static void addJob(JSContext *context, const ScriptHost *host, const uint8_t name[16], const char *text, size_t length, JSValueConst code) {
    size_t size = 0;
    pthread_mutex_lock(&mutex);
    int isRoom = waiting < MOST_WAITING;
    pthread_mutex_unlock(&mutex);
    if (!isRoom) return;
    uint8_t *made = JS_WriteObject(context, &size, code, JS_WRITE_OBJ_BYTECODE);
    if (!made) { JS_FreeValue(context, JS_GetException(context)); return; }
    Job *job = size <= LARGEST_BYTECODE ? calloc(1, sizeof *job) : NULL;
    if (job) {
        *job = (Job){ .text = malloc(length), .bytes = malloc(size), .textLength = length, .length = size, .keep = host->keep };
        memcpy(job->key, host->keptKey, sizeof job->key);
        memcpy(job->name, name, sizeof job->name);
        if (job->text && job->bytes) {
            memcpy(job->text, text, length);
            memcpy(job->bytes, made, size);
            pthread_mutex_lock(&mutex);
            *lastJob = job;
            lastJob = &job->next;
            waiting += length + size;
            pthread_mutex_unlock(&mutex);
        } else freeJob(job);
    }
    js_free(context, made);
}

// MARK: - Reading

static JSValue readKept(JSContext *context, const ScriptHost *host, const uint8_t name[16], const char *text, size_t length) {
    size_t fileLength = 0, size = 0;
    uint8_t *file = (uint8_t *)host->recall(wordAt(name) | 1, &fileLength), sum[16], *bytes = NULL;
    JSValue code = JS_UNDEFINED;
    if (file && fileLength > HEAD_BYTES && memcmp(file, MARK, 4) == 0) {
        sumOfFile(host->keptKey, name, file + HEAD_BYTES, fileLength - HEAD_BYTES, sum);
        if (memcmp(sum, file + 4, sizeof sum) == 0) bytes = unpackAgainst((const uint8_t *)text, length, file + HEAD_BYTES, fileLength - HEAD_BYTES, &size);
    }
    free(file);
    if (bytes) code = JS_ReadObject(context, bytes, size, JS_READ_OBJ_BYTECODE);
    free(bytes);
    if (JS_IsException(code)) { JS_FreeValue(context, JS_GetException(context)); code = JS_UNDEFINED; }      // compiled, it says what is wrong
    return code;
}

JSValue compiledScript(JSContext *context, const ScriptHost *host, uint64_t maker, const char *text, size_t length, const char *address, int isModule) {
    uint8_t name[16];
    int isKept = host->keptKey && host->keep && host->recall && length >= LEAST_SCRIPT && length <= LARGEST_SCRIPT && strncmp(address, "http", 4) == 0;
    if (isKept) {
        Buffer all = { 0 };
        uint8_t head[1 + 1 + 8 + 16] = { 's', (uint8_t)isModule };
        putWord(head + 2, maker);
        sumWithKey(host->keptKey, text, length, head + 10);
        addToBuffer(&all, head, sizeof head);
        addToBuffer(&all, address, strlen(address));
        sumWithKey(host->keptKey, all.bytes, all.length, name);
        freeBuffer(&all);
        JSValue code = readKept(context, host, name, text, length);
        if (!JS_IsUndefined(code)) return code;
    }
    JSValue code = JS_Eval(context, text, length, address, (isModule ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL) | JS_EVAL_FLAG_COMPILE_ONLY);
    if (isKept && !JS_IsException(code)) addJob(context, host, name, text, length, code);
    return code;
}
