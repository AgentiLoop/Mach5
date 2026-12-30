// Original silent fixtures and reference pixels are made by VideoDecoderTests on the Mac.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "MediaVideo.h"
#include "VideoWorker.h"

#define ROOM (1u << 20)
#define CHECK(condition) do { if (!(condition)) { printf("video failed at %d\n", __LINE__); exit(1); } } while (0)
static int descriptor;
static uint32_t share;
static uint8_t *memory;
static FacetVideoReply reply;

static void *readPart(FILE *file, uint32_t *length) {
    CHECK(fread(length, 4, 1, file) == 1 && *length && *length <= ROOM - 128);
    void *bytes = malloc(*length);
    CHECK(bytes && fread(bytes, 1, *length, file) == *length);
    return bytes;
}
static void request(enum FacetVideoOperation operation, const void *packet, uint32_t length, enum FacetVideoStatus status) {
    CHECK(runVideoRequest(descriptor, share, memory, ROOM, operation, 1, packet, length,
                          operation == FacetVideoTake ? 7 : 0, operation == FacetVideoTake ? 709 : 0, &reply));
    CHECK(reply.status == status);
}
static uint32_t shownTexture = 7;
static void readPicture(const void *expected) {
    FacetTexelsCommand command = { FacetTakeTexels, sizeof command / 4, shownTexture, 0, 0, 0, 64, 128 };
    memcpy(memory, &command, sizeof command);
    FacetWork work = { share, 128 + 64 * 64 * 4, sizeof command, 0, 0, 0, 0 };
    CHECK(write(descriptor, &work, sizeof work) == sizeof work && !work.failed);
    CHECK(!memcmp(memory + 128, expected, 64 * 64 * 4));
}
static int hasVideoTexture(uint32_t texture) {
    FacetTexelsCommand command = { FacetTakeTexels, sizeof command / 4, texture, 0, 0, 0, 64, 128 };
    memcpy(memory, &command, sizeof command);
    FacetWork work = { share, 128 + 64 * 64 * 4, sizeof command, 0, 0, 0, 0 };
    CHECK(write(descriptor, &work, sizeof work) == sizeof work);
    return !work.failed;
}
static VideoWorkerState waitVideoTexture(VideoWorker *worker) {
    VideoWorkerState state;
    uint32_t until = x51Milliseconds() + 10000;
    do {
        state = pollVideoWorker(worker);
        CHECK(!state.error);
        if (!state.texture) x51Sleep(1);
    } while (!state.texture && (int32_t)(until - x51Milliseconds()) > 0);
    CHECK(state.texture && state.ready == 3);
    pauseVideoWorker(worker, 1);
    return pollVideoWorker(worker);
}
static void waitVideoTextureGone(uint32_t texture) {
    uint32_t until = x51Milliseconds() + 10000;
    while (hasVideoTexture(texture) && (int32_t)(until - x51Milliseconds()) > 0) x51Sleep(1);
    CHECK(!hasVideoTexture(texture));
}
static void checkPresentedWorker(const void *bytes, size_t length, void **pictures) {
    CHECK(!openPresentedVideoWorker(bytes, length, descriptor, 0));
    CHECK(!openPresentedVideoWorker(bytes, length, -1, 100));
    int borrowed = dup(descriptor);
    CHECK(borrowed >= 0);
    VideoWorker *worker = openPresentedVideoWorker(bytes, length, borrowed, 100);
    CHECK(worker);
    close(borrowed); // the worker must retain the original context, not this descriptor number
    int other = open("/dev/facet", O_RDWR | O_CLOEXEC);
    CHECK(other >= 0);
    pauseVideoWorker(worker, 0);
    VideoWorkerState state = waitVideoTexture(worker);
    CHECK(state.texture == 100 && state.paused && state.position == 0 && hasVideoTexture(100));
    uint8_t first[64 * 64 * 4];
    memcpy(first, memory + 128, sizeof first);
    CHECK(!memcmp(first, pictures[0], sizeof first));
    // Keep the first publication leased while play calls advance the worker clock.
    // Even when later frames are due, neither the mailbox nor its GPU pixels may change.
    for (unsigned turn = 0; turn < 32; turn++) {
        pauseVideoWorker(worker, 0);
        x51Sleep(4);
        VideoWorkerState held = pollVideoWorker(worker);
        CHECK(!held.error && !held.ended && !held.paused && held.ready == 3);
        CHECK(held.texture == state.texture && held.position == state.position);
        CHECK(hasVideoTexture(100) && !memcmp(first, memory + 128, sizeof first));
        CHECK(!takeVideoWorkerFrame(worker, turn & 1 ? 0 : 100).texture);
    }
    pauseVideoWorker(worker, 1);
    FacetTexelsCommand texels = { FacetTakeTexels, sizeof texels / 4, 100, 0, 0, 0, 64, 128 };
    memcpy(memory, &texels, sizeof texels);
    FacetWork work = { share, 128 + sizeof first, sizeof texels, 0, 0, 0, 0 };
    CHECK(write(other, &work, sizeof work) == sizeof work && work.failed);
    close(other);
    CHECK(!takeVideoWorkerFrame(worker, 0).texture);
    CHECK(!takeVideoWorkerFrame(worker, 100).texture);
    CHECK(pollVideoWorker(worker).texture == 100);
    state = takeVideoWorkerFrame(worker, 101);
    CHECK(state.texture == 100 && state.position == 0 && state.paused && !pollVideoWorker(worker).texture);
    CHECK(!takeVideoWorkerFrame(worker, 102).texture);
    puts("guest startup publication: exact first frame, repeated play, delayed pickup, single transfer OK");
    uint32_t aim;
    uint8_t *pixels = x51CreateShare(sizeof first, X51ShareVideo, &aim);
    CHECK(pixels);
    FacetCanvasCommand canvas = { .command = FacetShowCanvas, .wordCount = sizeof canvas / 4,
        .name = state.texture, .isWeakened = 1, .shownWidth = 64, .shownHeight = 64,
        .clip = { 0, 0, 64, 64 }, .width = 64, .height = 64, .rowPixels = 64,
        .groundColor = 0xFF000000, .isAim = 1 };
    memcpy(memory, &canvas, sizeof canvas);
    work = (FacetWork){ share, sizeof canvas, sizeof canvas, 0, aim, 0, 0 };
    CHECK(write(descriptor, &work, sizeof work) == sizeof work && !work.failed);
    for (unsigned pixel = 0; pixel < 64 * 64; pixel++) {
        const uint8_t *reference = first + ((63 - pixel / 64) * 64 + pixel % 64) * 4;
        CHECK(pixels[pixel * 4] == 255 && pixels[pixel * 4 + 1] == reference[0] &&
              pixels[pixel * 4 + 2] == reference[1] && pixels[pixel * 4 + 3] == reference[2]);
    }
    x51UnmapShare(pixels);
    pauseVideoWorker(worker, 0);
    state = waitVideoTexture(worker);
    CHECK(state.texture == 101 && hasVideoTexture(100));
    CHECK(!memcmp(first, memory + 128, sizeof first));
    releaseVideoFrame(worker); // unclaimed frames are cleaned on the worker, even while paused
    waitVideoTextureGone(101);
    pauseVideoWorker(worker, 0);
    state = waitVideoTexture(worker);
    CHECK(state.texture == 101);
    closeVideoWorker(worker); // unclaimed frame is discarded; claimed first frame survives
    waitVideoTextureGone(101);
    CHECK(hasVideoTexture(100) && !memcmp(first, memory + 128, sizeof first));
    FacetForgetCommand forget = { FacetForgetTexture, sizeof forget / 4, 100 };
    memcpy(memory, &forget, sizeof forget);
    work = (FacetWork){ share, sizeof forget, sizeof forget, 0, 0, 0, 0 };
    CHECK(write(descriptor, &work, sizeof work) == sizeof work && !work.failed);
    CHECK(!hasVideoTexture(100));
    worker = openPresentedVideoWorker(bytes, length, descriptor, 100);
    CHECK(worker);
    closeVideoWorker(worker); // cancellation before opening the decoder or publishing a frame
    puts("guest publication: retained context, ownership, GPU pixels, release, cancellation OK");
}
static void checkStreamingWorker(const uint8_t *bytes, size_t length, void **pictures) {
    Mp4Stream parser = { 0 };
    size_t first = 0;
    CHECK(appendMp4Stream(&parser, bytes, length, &first) == 1 && first < length);
    closeMp4Stream(&parser);
    for (unsigned pass = 0; pass < 3; pass++) {
        VideoWorker *worker = openStreamingVideoWorker(descriptor, 100);
        CHECK(worker);
        size_t offset = 0, consumed;
        uint32_t until = x51Milliseconds() + 10000;
        while (offset < first && (int32_t)(until - x51Milliseconds()) > 0) {
            size_t chunk = pass == 0 ? 1 : pass == 1 ? 37 : first;
            if (chunk > first - offset) chunk = first - offset;
            uint8_t *copy = malloc(chunk);
            CHECK(copy);
            memcpy(copy, bytes + offset, chunk);
            int result = appendVideoWorker(worker, copy, chunk, &consumed);
            memset(copy, 0, chunk); free(copy);
            CHECK(result >= 0 && consumed <= chunk && consumed <= VIDEO_WORKER_INPUT);
            CHECK((result == 1) == (consumed != 0));
            offset += consumed;
            if (!result) x51Sleep(1);
        }
        CHECK(offset == first);
        VideoWorkerState state;
        do { state = pollVideoWorker(worker); CHECK(!state.error); if (!state.ready) x51Sleep(1); }
        while (!state.ready && (int32_t)(until - x51Milliseconds()) > 0);
        CHECK(state.ready == 1 && state.paused && !state.texture && state.width == 64 && state.height == 64);
        CHECK(!state.inputPending);
        // A complete paused fragment prevents consumption of the next mailbox chunk.
        CHECK(appendVideoWorker(worker, bytes + offset, length - offset, &consumed) == 1);
        CHECK(consumed && consumed <= VIDEO_WORKER_INPUT);
        CHECK(pollVideoWorker(worker).inputPending == consumed);
        CHECK(takeVideoWorkerFrame(worker, 0).inputPending == consumed);
        offset += consumed;
        CHECK(appendVideoWorker(worker, bytes, 1, &consumed) == 0 && !consumed);
        pauseVideoWorker(worker, 0);
        int last = -1, frames = 0;
        until = x51Milliseconds() + 10000;
        do {
            if (offset < length) {
                int result = appendVideoWorker(worker, bytes + offset, length - offset, &consumed);
                CHECK(result >= 0 && consumed <= VIDEO_WORKER_INPUT);
                offset += consumed;
            }
            state = pollVideoWorker(worker);
            CHECK(!state.error && !state.ended);
            if (state.texture) {
                CHECK(hasVideoTexture(state.texture));
                int matched = -1;
                for (int i = 0; i < 9; i++) if (!memcmp(memory + 128, pictures[i], 64 * 64 * 4)) matched = i;
                if (matched <= last) printf("worker pixels: pass=%u frame=%d matched=%d last=%d time=%.9g duration=%.9g\n", pass, frames, matched, last, state.position, state.duration);
                CHECK(matched > last);
                last = matched; frames++;
                if (frames == 1) {
                    pauseVideoWorker(worker, 1);
                    VideoWorkerState held = pollVideoWorker(worker);
                    x51Sleep(20);
                    VideoWorkerState after = pollVideoWorker(worker);
                    CHECK(after.paused && after.texture == held.texture && after.position == held.position);
                    pauseVideoWorker(worker, 0);
                }
                releaseVideoFrame(worker);
            }
            x51Sleep(1);
        } while ((offset < length || last != 8 || state.position < state.duration) && (int32_t)(until - x51Milliseconds()) > 0);
        CHECK(offset == length && last == 8 && frames >= 2 && state.position == state.duration);
        // Exhausted input is starvation, not EOF, and must not advance the media position.
        double held = state.position;
        x51Sleep(30);
        state = pollVideoWorker(worker);
        if (state.error || state.ended || state.position != held || state.texture) printf("worker starvation: pass=%u error=%d ended=%d position=%.17g held=%.17g texture=%u duration=%.17g\n", pass, state.error, state.ended, state.position, held, state.texture, state.duration);
        CHECK(!state.error && !state.ended && state.position == held && !state.texture && !state.inputPending);
        CHECK(finishVideoWorkerInput(worker) && finishVideoWorkerInput(worker));
        CHECK(appendVideoWorker(worker, bytes, 1, &consumed) == -1 && !consumed);
        until = x51Milliseconds() + 10000;
        do { state = pollVideoWorker(worker); CHECK(!state.error); if (!state.ended) x51Sleep(1); }
        while (!state.ended && (int32_t)(until - x51Milliseconds()) > 0);
        CHECK(state.ended && state.paused && state.position == state.duration);
        closeVideoWorker(worker);
        waitVideoTextureGone(100);
    }
    for (unsigned pass = 0; pass < 4; pass++) {
        VideoWorker *worker = openStreamingVideoWorker(descriptor, 100);
        CHECK(worker);
        size_t consumed;
        if (pass == 1) CHECK(appendVideoWorker(worker, bytes, 1, &consumed) == 1 && consumed == 1);
        if (pass < 2) {
            CHECK(finishVideoWorkerInput(worker));
            uint32_t until = x51Milliseconds() + 10000;
            VideoWorkerState state;
            do { state = pollVideoWorker(worker); if (!state.error) x51Sleep(1); }
            while (!state.error && (int32_t)(until - x51Milliseconds()) > 0);
            CHECK(state.error == 4 && !state.ready && state.paused && !state.ended);
        }
        if (pass == 3) {
            CHECK(appendVideoWorker(worker, bytes, first, &consumed) == 1 && consumed == first);
            pauseVideoWorker(worker, 0);
            CHECK(waitVideoTexture(worker).texture == 100);
        }
        closeVideoWorker(worker);
        waitVideoTextureGone(100);
    }
    puts("guest streaming worker: chunks, owned input, backpressure, pixels, pause, starvation, EOF, cancellation OK");
}
static void checkWorkerDeadlines(void) {
    Mp4Video movie = { .count = 1, .timescale = 1000 };
    VideoOrder order = { .time = 100, .sample = 0 };
    VideoPlayer player = { .movie = &movie, .order = &order, .duration = 0.2, .position = 0.0975 };
    CHECK(videoWorkerDelay(&player, 0) == 4); // no decoded output: keep polling bounded
    player.frames[0].ready = 1;
    player.frames[0].reply.presentationTime = 1;
    player.frames[0].reply.timescale = 10;
    CHECK(videoWorkerDelay(&player, 0) == 2);
    CHECK(videoWorkerDelay(&player, 0.001) == 1);
    CHECK(videoWorkerDelay(&player, 0.002) == 1); // sub-millisecond deadlines still yield
    CHECK(videoWorkerDelay(&player, 0.003) == 0);
    CHECK(videoWorkerDelay(&player, 0.1) == 0);
    player.frames[0].reply.presentationTime = 2;
    CHECK(videoWorkerDelay(&player, 0.003) == 4); // another frame is not the next deadline
    player.frames[0].reply.presentationTime = 1;
    player.position = 0;
    CHECK(videoWorkerDelay(&player, 0) == 4);
    player.position = 0.1975; player.presented = 1;
    CHECK(videoWorkerDelay(&player, 0) == 2); // final frame's duration / fragment boundary
    CHECK(videoWorkerDelay(&player, 0.003) == 0);
    player.paused = 1; CHECK(videoWorkerDelay(&player, 0.003) == 4); player.paused = 0;
    player.ended = 1; CHECK(videoWorkerDelay(&player, 0.003) == 4); player.ended = 0;
    player.failed = 1; CHECK(videoWorkerDelay(&player, 0.003) == 4); player.failed = 0;
    player.reanchor = 1; CHECK(videoWorkerDelay(&player, 0.003) == 4); player.reanchor = 0;
    player.movie = NULL; CHECK(videoWorkerDelay(&player, 0.003) == 4);
}
static void checkStartupClock(void) {
    Mp4Video movie = { .count = 3, .timescale = 1000, .width = 64, .height = 64 };
    VideoOrder order[] = { { 0, 0 }, { 33, 1 }, { 66, 2 } };
    for (int streaming = 0; streaming < 2; streaming++) {
        VideoPlayer player = { .movie = &movie, .order = order, .opened = 1, .paused = 1,
            .streaming = streaming, .duration = 0.1, .submitted = 3, .firstTexture = 20 };
        CHECK(pauseVideoPlayer(&player, 0, 10));
        CHECK(clockVideoPlayer(&player, 15) && player.position == 0);
        CHECK(pauseVideoPlayer(&player, 1, 16));
        CHECK(pauseVideoPlayer(&player, 0, 19) && player.position == 0);
        CHECK(!clockVideoPlayer(&player, 18) && player.anchor == 19);
        for (unsigned frame = 0; frame < 3; frame++) {
            player.frames[frame].ready = 1;
            player.frames[frame].reply.presentationTime = order[frame].time;
            player.frames[frame].reply.timescale = 1000;
        }
        CHECK(stepVideoPlayer(&player, 20) == 1 && player.presented == 1 && player.position == 0);
        CHECK(stepVideoPlayer(&player, 20.034) == 1 && player.presented == 2);
        CHECK(stepVideoPlayer(&player, 20.067) == 1 && player.presented == 3);
    }
    puts("guest startup clock: delayed first output, pause, invalid time, ordered presentation OK");
}
static void checkPlayerBufferReuse(void) {
    checkStartupClock();
    checkWorkerDeadlines();
    Mp4Sample samples[4] = { 0 };
    Mp4Video movie = { .samples = samples, .timescale = 30 };
    VideoPlayer player = { .movie = &movie, .room = ROOM, .opened = 1 };
    const uint32_t counts[] = { 2, 1, 4, 3 }, sizes[] = { 40, 20, 80, 60 };
    uint32_t orderRoom = 0, packetRoom = 0;
    for (unsigned pass = 0; pass < 4; pass++) {
        movie.count = counts[pass];
        for (uint32_t i = 0; i < movie.count; i++)
            samples[i] = (Mp4Sample){ .size = sizes[pass], .duration = 1, .presentationTime = i };
        VideoOrder *order = player.order;
        uint8_t *packet = player.packet;
        CHECK(prepareVideoPlayerMovie(&player));
        if (movie.count <= orderRoom) CHECK(player.order == order);
        else orderRoom = movie.count;
        if (MEDIA_VIDEO_FRAME_BYTES + sizes[pass] <= packetRoom) CHECK(player.packet == packet);
        else packetRoom = MEDIA_VIDEO_FRAME_BYTES + sizes[pass];
        CHECK(player.orderRoom == orderRoom && player.packetRoom == packetRoom);
        for (uint32_t i = 0; i < movie.count; i++) CHECK(player.order[i].time == i && player.order[i].sample == i);
        memset(player.packet, 0x5A, packetRoom);
    }
    free(player.order); free(player.packet);
}
static void checkLongStreamingPlayback(const uint8_t *bytes, size_t length, void **pictures) {
    checkPlayerBufferReuse();
    Mp4Stream parser = { 0 };
    size_t first, consumed;
    CHECK(appendMp4Stream(&parser, bytes, length, &first) == 1 && parser.fragment->count == 3);
    size_t fragmentLength = parser.length, initializationLength = first - fragmentLength;
    uint8_t *fragment = malloc(fragmentLength);
    CHECK(fragment && initializationLength);
    memcpy(fragment, parser.bytes, fragmentLength);
    closeMp4Stream(&parser);
    Mp4Box root = { fragment, fragmentLength }, moof, sequence, track, decode;
    CHECK(mp4Child(root, MP4_TYPE('m','o','o','f'), &moof) == 1);
    CHECK(mp4Child(moof, MP4_TYPE('m','f','h','d'), &sequence) == 1 && sequence.length == 8);
    CHECK(mp4Child(moof, MP4_TYPE('t','r','a','f'), &track) == 1);
    CHECK(mp4Child(track, MP4_TYPE('t','f','d','t'), &decode) == 1 && decode.length == 12 && decode.bytes[0] == 1);
    for (unsigned prefetch = 0; prefetch < 2; prefetch++) {
        VideoPlayer player = { 0 };
        Mp4Stream ahead = { 0 };
        CHECK(openStreamingVideoPlayer(&player, descriptor, share, memory, ROOM, 1, 20, 709));
        CHECK(appendVideoPlayer(&player, bytes, initializationLength, &consumed) == 0 && consumed == initializationLength);
        double now = 10;
        CHECK(pauseVideoPlayer(&player, 0, now));
        uint64_t clock = 0;
        size_t capacity = 0, aheadCapacity = 0, partial = 0;
        uint8_t *buffers[2] = { 0 };
        uint32_t packetRoom = 0, orderRoom = 0;
        for (uint32_t segment = 0; segment < 96; segment++) {
            if (!prefetch || !segment) {
                for (unsigned byte = 0; byte < 4; byte++)
                    ((uint8_t *)sequence.bytes)[4 + byte] = (uint8_t)((segment + 1) >> (24 - byte * 8));
                for (unsigned byte = 0; byte < 8; byte++)
                    ((uint8_t *)decode.bytes)[4 + byte] = (uint8_t)(clock >> (56 - byte * 8));
                CHECK(appendVideoPlayer(&player, fragment, fragmentLength, &consumed) == 1 && consumed == fragmentLength);
            }
            CHECK(player.opened && player.backend == FacetVideoHardware && player.movie->count == 3);
            CHECK(player.movie->continuation.sequence == segment + 1);
            clock = player.movie->continuation.decodeEnd;
            if (!segment) {
                capacity = player.stream.capacity; packetRoom = player.packetRoom; orderRoom = player.orderRoom;
                buffers[0] = player.stream.bytes;
            }
            CHECK(player.stream.capacity == capacity && capacity <= MP4_STREAM_LIMIT && player.packetRoom == packetRoom);
            CHECK(player.orderRoom == orderRoom);
            CHECK(appendVideoPlayer(&player, fragment, fragmentLength, &consumed) == 1 && !consumed);
            CHECK(finishVideoPlayerInput(&player) == 0 && !player.inputEnded);
            CHECK(clockVideoPlayer(&player, now));
            if (prefetch && segment < 95) {
                for (unsigned byte = 0; byte < 4; byte++)
                    ((uint8_t *)sequence.bytes)[4 + byte] = (uint8_t)((segment + 2) >> (24 - byte * 8));
                for (unsigned byte = 0; byte < 8; byte++)
                    ((uint8_t *)decode.bytes)[4 + byte] = (uint8_t)(clock >> (56 - byte * 8));
                // Alternate complete prefetch with a one-byte-short fragment at the boundary.
                partial = segment % 2 ? fragmentLength - 1 : fragmentLength;
                VideoPlayer before;
                memcpy(&before, &player, sizeof player);
                CHECK(prefetchVideoWorkerInput(&player, &ahead, fragment, partial, &consumed) == (segment % 2 ? 0 : 1));
                CHECK(consumed == partial && !memcmp(&before, &player, sizeof player));
                if (!segment) { buffers[1] = ahead.bytes; aheadCapacity = ahead.capacity; }
                CHECK(buffers[0] != buffers[1] && aheadCapacity == capacity);
                CHECK(player.stream.bytes == buffers[segment % 2] && ahead.bytes == buffers[1 - segment % 2]);
                CHECK(ahead.capacity == aheadCapacity && ahead.capacity <= MP4_STREAM_LIMIT);
                CHECK(advanceVideoWorkerInput(&player, &ahead) == 0 && player.movie == before.movie);
                if (ahead.fragment)
                    CHECK(prefetchVideoWorkerInput(&player, &ahead, fragment, fragmentLength, &consumed) == 1 && !consumed);
            }
            for (uint32_t frame = 0; frame < 3; frame++) {
                double due = (double)player.order[frame].time / player.movie->timescale;
                now += fmax(0, due - player.position) + 0.000001;
                int changed = 0;
                for (unsigned turn = 0; turn < 10000 && !changed; turn++) {
                    changed = stepVideoPlayer(&player, now);
                    CHECK(changed >= 0 && player.submitted - player.presented <= VIDEO_PLAYER_AHEAD);
                    CHECK(player.pending <= VIDEO_PLAYER_AHEAD && player.used < (1u << (VIDEO_PLAYER_AHEAD + 1)));
                    if (!changed) usleep(100);
                }
                CHECK(changed == 1 && player.presented == frame + 1);
                shownTexture = player.texture; readPicture(pictures[frame]);
            }
            now += player.duration - player.position + 0.000001;
            CHECK(stepVideoPlayer(&player, now) == 0 && !player.movie && !player.stream.fragment && !player.stream.length);
            CHECK(!player.pending && !player.ended && player.opened && player.texture == shownTexture);
            for (unsigned slot = 0; slot <= VIDEO_PLAYER_AHEAD; slot++) CHECK(!player.frames[slot].ready);
            if (segment % 16 == 15) {
                double held = player.position;
                now += 100;
                CHECK(stepVideoPlayer(&player, now) == 0 && player.position == held && !player.ended);
                readPicture(pictures[2]);
            }
            if (prefetch && segment < 95) {
                CHECK(advanceVideoWorkerInput(&player, &ahead) == (segment % 2 ? 0 : 1));
                CHECK(!ahead.fragment && !ahead.length && !ahead.failed);
                CHECK(player.stream.bytes == buffers[1 - segment % 2] && ahead.bytes == buffers[segment % 2]);
                if (partial < fragmentLength) {
                    CHECK(!player.movie && player.stream.length == partial);
                    CHECK(appendVideoPlayer(&player, fragment + partial, fragmentLength - partial, &consumed) == 1);
                    CHECK(consumed == fragmentLength - partial);
                }
                CHECK(player.movie && player.texture == shownTexture);
                readPicture(pictures[2]);
            }
        }
        CHECK(finishVideoPlayerInput(&player) == 1);
        CHECK(stepVideoPlayer(&player, now) == 0 && player.ended);
        closeMp4Stream(&ahead);
        CHECK(closeVideoPlayer(&player));
        request(FacetVideoTake, NULL, 0, FacetVideoMissing);
        for (uint32_t texture = 20; texture <= 28; texture++) CHECK(!hasVideoTexture(texture));
        if (prefetch) puts("guest long prefetch: 96 fragments, 288 exact pictures, stable dual buffers, full/partial swaps, cleanup OK");
        else puts("guest long stream: 96 fragments, 288 exact pictures, stable buffers, bounded queues, starvation, cleanup OK");
    }
    // Exercise the actual mailbox, worker thread and presentation-context transfer path.
    CHECK(appendMp4Stream(&parser, bytes, length, &first) == 1);
    uint64_t decodeSpan = parser.fragment->continuation.decodeEnd;
    uint32_t timescale = parser.fragment->timescale;
    double fragmentDuration = (double)decodeSpan / timescale;
    CHECK(decodeSpan && fragmentDuration > 0);
    closeMp4Stream(&parser);
    VideoWorker *worker = openStreamingVideoWorker(descriptor, 100);
    CHECK(worker);
    size_t offset = 0;
    uint32_t until = x51Milliseconds() + 10000;
    while (offset < initializationLength && (int32_t)(until - x51Milliseconds()) > 0) {
        int result = appendVideoWorker(worker, bytes + offset, initializationLength - offset, &consumed);
        CHECK(result >= 0 && consumed <= VIDEO_WORKER_INPUT);
        offset += consumed;
        if (!result) x51Sleep(1);
    }
    CHECK(offset == initializationLength);
    pauseVideoWorker(worker, 0);
    unsigned frames = 0, backpressure = 0;
    double previousPosition = 0;
    uint8_t *mailbox = worker->bytes;
    for (unsigned batch = 0; batch < 6; batch++) {
        unsigned segment = batch * 16;
        offset = 0;
        int lastPicture = -1, finished = 0;
        unsigned batchFrames = frames;
        until = x51Milliseconds() + 15000;
        do {
            if (segment < (batch + 1) * 16) {
                if (!offset) {
                    for (unsigned byte = 0; byte < 4; byte++)
                        ((uint8_t *)sequence.bytes)[4 + byte] = (uint8_t)((segment + 1) >> (24 - byte * 8));
                    uint64_t clock = decodeSpan * segment;
                    for (unsigned byte = 0; byte < 8; byte++)
                        ((uint8_t *)decode.bytes)[4 + byte] = (uint8_t)(clock >> (56 - byte * 8));
                }
                size_t chunk = fragmentLength - offset;
                if (segment % 2 && chunk > 37) chunk = 37;
                int result = appendVideoWorker(worker, fragment + offset, chunk, &consumed);
                CHECK(result >= 0 && consumed <= chunk && consumed <= VIDEO_WORKER_INPUT);
                CHECK((result == 1) == (consumed != 0));
                if (!result) backpressure++;
                offset += consumed;
                if (offset == fragmentLength) { segment++; offset = 0; }
            } else if (batch == 5 && !finished) {
                CHECK(finishVideoWorkerInput(worker));
                CHECK(appendVideoWorker(worker, fragment, 1, &consumed) == -1 && !consumed);
                finished = 1;
            }
            VideoWorkerState state = pollVideoWorker(worker);
            CHECK(!state.error && state.position >= previousPosition);
            previousPosition = state.position;
            pthread_mutex_lock(&worker->mutex);
            CHECK(worker->bytes == mailbox && worker->length <= VIDEO_WORKER_INPUT && worker->offset <= worker->length);
            pthread_mutex_unlock(&worker->mutex);
            if (state.texture) {
                shownTexture = state.texture;
                CHECK(hasVideoTexture(state.texture));
                lastPicture = -1;
                for (unsigned picture = 0; picture < 3; picture++)
                    if (!memcmp(memory + 128, pictures[picture], 64 * 64 * 4)) lastPicture = (int)picture;
                CHECK(lastPicture >= 0);
                frames++;
                if (frames == batchFrames + 1) {
                    pauseVideoWorker(worker, 1);
                    VideoWorkerState held = pollVideoWorker(worker);
                    x51Sleep(5);
                    VideoWorkerState after = pollVideoWorker(worker);
                    CHECK(after.paused && after.position == held.position && after.texture == held.texture);
                    readPicture(pictures[lastPicture]);
                    pauseVideoWorker(worker, 0);
                }
                releaseVideoFrame(worker);
            }
            double expected = fragmentDuration * (batch + 1) * 16;
            if (segment == (batch + 1) * 16 && fabs(state.duration - expected) < 0.000001 &&
                state.position == state.duration && !state.texture && (batch < 5 || state.ended)) {
                CHECK(frames > batchFrames && lastPicture == 2);
                CHECK(state.ended == (batch == 5));
                if (batch < 5) {
                    x51Sleep(20);
                    VideoWorkerState starved = pollVideoWorker(worker);
                    CHECK(!starved.error && !starved.ended && !starved.texture && starved.position == state.position);
                } else CHECK(state.paused && finished);
                break;
            }
            x51Sleep(1);
        } while ((int32_t)(until - x51Milliseconds()) > 0);
        CHECK((int32_t)(until - x51Milliseconds()) > 0);
    }
    CHECK(backpressure);
    closeVideoWorker(worker);
    waitVideoTextureGone(100);
    printf("THREADED_STREAM frames=%u backpressure=%u fragments=96\n", frames, backpressure);
    puts("guest long worker: 96 fragments, mailbox bounds, GPU pixels, pause, starvation recovery, EOF OK");
    free(fragment);
}
static void checkWorkerPrefetch(const uint8_t *bytes, size_t length, void **pictures) {
    for (unsigned pass = 0; pass < 4; pass++) {
        VideoPlayer player = { 0 };
        Mp4Stream ahead = { 0 };
        size_t offset = 0, consumed;
        CHECK(openStreamingVideoPlayer(&player, descriptor, share, memory, ROOM, 1, 20, 709));
        CHECK(appendVideoPlayer(&player, bytes, length, &offset) == 1 && offset < length);
        CHECK(pauseVideoPlayer(&player, 0, 10));
        double now = 10;
        unsigned picture = 0, fragments = 0;
        while (player.movie) {
            Mp4Video *current = player.movie;
            uint8_t *activeBytes = player.stream.bytes;
            uint32_t submitted = player.submitted, presented = player.presented;
            double duration = player.duration;
            if (offset < length) {
                size_t chunk = pass == 1 ? 1 : length - offset;
                uint8_t *copy = malloc(chunk);
                CHECK(copy);
                memcpy(copy, bytes + offset, chunk);
                if (pass == 2) memset(copy, 0, chunk);
                int result = prefetchVideoWorkerInput(&player, &ahead, copy, chunk, &consumed);
                memset(copy, 0, chunk); free(copy);
                CHECK(player.movie == current && player.stream.bytes == activeBytes &&
                      player.submitted == submitted && player.presented == presented && player.duration == duration);
                CHECK(player.stream.capacity <= MP4_STREAM_LIMIT && ahead.capacity <= MP4_STREAM_LIMIT);
                if (pass == 2) { CHECK(result == -1 && ahead.failed); break; }
                CHECK(result == (pass == 1 ? 0 : 1) && consumed && consumed <= chunk);
                offset += consumed;
                CHECK(advanceVideoWorkerInput(&player, &ahead) == 0 && player.movie == current);
                if (ahead.fragment) {
                    CHECK(prefetchVideoWorkerInput(&player, &ahead, bytes + offset, length - offset, &consumed) == 1 && !consumed);
                    CHECK(ahead.fragment->continuation.sequence > current->continuation.sequence);
                }
                if (pass == 3) break; // cancellation with both owned fragments alive
            }
            uint32_t count = current->count;
            for (uint32_t frame = 0; frame < count; frame++) {
                double due = (double)player.order[frame].time / current->timescale;
                now += fmax(0, due - player.position) + 0.000001;
                int changed = 0;
                for (unsigned turn = 0; turn < 10000 && !changed; turn++) {
                    changed = stepVideoPlayer(&player, now);
                    CHECK(changed >= 0 && player.pending <= VIDEO_PLAYER_AHEAD);
                    if (!changed) usleep(100);
                }
                CHECK(changed == 1 && player.presented == frame + 1 && picture < 9);
                shownTexture = player.texture; readPicture(pictures[picture++]);
            }
            CHECK(!player.pending && player.presented == count);
            // All output is already received: reaching the boundary needs no decoder flush.
            player.drained = 0;
            now += player.duration - player.position + 0.007;
            CHECK(stepVideoPlayer(&player, now) == 0 && !player.movie && !player.drained);
            CHECK(player.position == duration); // Public time stays within the current input.
            fragments++;
            Mp4Video *prefetched = ahead.fragment;
            uint8_t *prefetchedBytes = ahead.bytes;
            size_t partial = ahead.length;
            int advanced = advanceVideoWorkerInput(&player, &ahead);
            CHECK(advanced == (prefetched ? 1 : 0));
            if (prefetched || partial) {
                CHECK(player.stream.bytes == prefetchedBytes && ahead.bytes == activeBytes);
                CHECK(!ahead.fragment && !ahead.length);
            }
            if (prefetched) CHECK(player.movie == prefetched);
            else if (partial) {
                CHECK(!player.movie && player.stream.length == partial);
                CHECK(appendVideoPlayer(&player, bytes + offset, length - offset, &consumed) == 1 && consumed);
                offset += consumed;
            }
            double held = player.position;
            now += 0.005; // A ready prefetch must charge handoff work, unlike input starvation.
            CHECK(clockVideoPlayer(&player, now));
            CHECK(fabs(player.position - (held + (prefetched ? 0.012 : 0))) < 0.000000001);
            CHECK(pauseVideoPlayer(&player, 1, now));
            held = player.position;
            now += 0.05;
            CHECK(clockVideoPlayer(&player, now) && player.position == held);
            CHECK(pauseVideoPlayer(&player, 0, now));
        }
        if (pass < 2) {
            CHECK(picture == 9 && fragments >= 2 && offset == length);
            CHECK(finishVideoPlayerInput(&player) == 1);
            CHECK(stepVideoPlayer(&player, now) == 0 && player.ended);
        }
        closeMp4Stream(&ahead);
        CHECK(closeVideoPlayer(&player));
        request(FacetVideoTake, NULL, 0, FacetVideoMissing);
        for (uint32_t texture = 20; texture <= 28; texture++) CHECK(!hasVideoTexture(texture));
    }
    puts("guest prefetch: full/partial swaps, bounded input, backpressure, exact pixels, malformed input, cancellation OK");
}
static void checkStreamingPlayback(const uint8_t *bytes, size_t length, void **pictures) {
    checkWorkerPrefetch(bytes, length, pictures);
    checkLongStreamingPlayback(bytes, length, pictures);
    checkStreamingWorker(bytes, length, pictures);
    for (unsigned pass = 0; pass < 3; pass++) {
        VideoPlayer player = { 0 };
        CHECK(openStreamingVideoPlayer(&player, descriptor, share, memory, ROOM, 1, 20, 709));
        CHECK(!player.opened && pauseVideoPlayer(&player, 0, 10));
        CHECK(stepVideoPlayer(&player, 20) == 0 && !player.position && !player.ended);
        size_t offset = 0, consumed;
        unsigned picture = 0, fragments = 0;
        double now = 20;
        while (offset < length) {
            size_t chunk = pass == 0 ? 1 : pass == 1 ? 37 : length;
            if (chunk > length - offset) chunk = length - offset;
            uint8_t *copy = malloc(chunk);
            CHECK(copy);
            memcpy(copy, bytes + offset, chunk);
            int ready = appendVideoPlayer(&player, copy, chunk, &consumed);
            memset(copy, 0, chunk); free(copy);
            CHECK(ready >= 0 && consumed && consumed <= chunk);
            offset += consumed;
            CHECK(player.stream.capacity <= MP4_STREAM_LIMIT && !player.ended);
            if (!ready) continue;
            fragments++;
            CHECK(player.opened && player.backend == FacetVideoHardware);
            CHECK(appendVideoPlayer(&player, bytes + offset, length - offset, &consumed) == 1 && !consumed);
            CHECK(finishVideoPlayerInput(&player) == 0 && !player.inputEnded);
            double held = player.position;
            now += 100;
            CHECK(clockVideoPlayer(&player, now) && player.position == held);
            uint32_t count = player.movie->count;
            for (uint32_t index = 0; index < count; index++) {
                double due = (double)player.order[index].time / player.movie->timescale;
                now += fmax(0, due - player.position) + 0.000001;
                int changed = 0;
                for (unsigned turn = 0; turn < 10000 && !changed; turn++) {
                    changed = stepVideoPlayer(&player, now);
                    CHECK(changed >= 0 && player.submitted - player.presented <= VIDEO_PLAYER_AHEAD);
                    if (!changed) usleep(100);
                }
                CHECK(changed == 1 && player.presented == index + 1 && picture < 9);
                shownTexture = player.texture; readPicture(pictures[picture++]);
                CHECK(pauseVideoPlayer(&player, 1, now));
                held = player.position;
                now += 10;
                CHECK(stepVideoPlayer(&player, now) == 0 && player.position == held && player.texture == shownTexture);
                CHECK(pauseVideoPlayer(&player, 0, now));
            }
            now += player.duration - player.position + 0.000001;
            CHECK(stepVideoPlayer(&player, now) == 0 && !player.movie && !player.stream.fragment && !player.stream.length);
            CHECK(!player.ended && !player.pending && player.texture == shownTexture);
            held = player.position;
            now += 100;
            CHECK(stepVideoPlayer(&player, now) == 0 && player.position == held && !player.ended);
            readPicture(pictures[picture - 1]);
        }
        CHECK(picture == 9 && fragments >= 2 && !player.inputEnded);
        CHECK(finishVideoPlayerInput(&player) == 1 && finishVideoPlayerInput(&player) == 1);
        int finalStep = stepVideoPlayer(&player, now);
        if (finalStep || !player.ended) printf("stream end: step=%d paused=%d ended=%d input=%d movie=%p position=%.17g duration=%.17g now=%.17g anchor=%.17g\n", finalStep, player.paused, player.ended, player.inputEnded, player.movie, player.position, player.duration, now, player.anchor);
        CHECK(finalStep == 0 && player.ended);
        CHECK(appendVideoPlayer(&player, bytes, 1, &consumed) == -1 && !consumed);
        CHECK(closeVideoPlayer(&player) && closeVideoPlayer(&player));
        request(FacetVideoTake, NULL, 0, FacetVideoMissing);
        for (uint32_t texture = 20; texture <= 28; texture++) CHECK(!hasVideoTexture(texture));
    }
    VideoPlayer player = { 0 };
    size_t consumed;
    for (unsigned pass = 0; pass < 3; pass++) {
        CHECK(openStreamingVideoPlayer(&player, descriptor, share, memory, ROOM, 1, 20, 709));
        if (pass == 0) CHECK(finishVideoPlayerInput(&player) == -1 && player.failed);
        if (pass == 1) {
            CHECK(appendVideoPlayer(&player, bytes, 1, &consumed) == 0 && consumed == 1);
            CHECK(finishVideoPlayerInput(&player) == -1 && player.failed);
        }
        if (pass == 2) {
            CHECK(appendVideoPlayer(&player, bytes, length, &consumed) == 1);
            CHECK(pauseVideoPlayer(&player, 0, 0));
            CHECK(stepVideoPlayer(&player, 0) >= 0); // cancellation with queued decoder output
        }
        CHECK(closeVideoPlayer(&player) && closeVideoPlayer(&player));
        request(FacetVideoTake, NULL, 0, FacetVideoMissing);
        for (uint32_t texture = 20; texture <= 28; texture++) CHECK(!hasVideoTexture(texture));
    }
    puts("guest streaming: chunks, owned input, pixels, backpressure, starvation, pause, EOF, cancellation OK");
}
static void checkPlayback(const char *path, void **pictures) {
    FILE *file = fopen(path, "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long length = ftell(file);
    CHECK(length > 0 && length < ROOM && !fseek(file, 0, SEEK_SET));
    void *bytes = malloc((size_t)length);
    CHECK(bytes && fread(bytes, 1, (size_t)length, file) == (size_t)length);
    fclose(file);
    VideoPlayer player = { 0 };
    CHECK(!openVideoPlayer(&player, bytes, (size_t)length, descriptor, share, memory, 128, 1, 20, 709));
    for (int pass = 0; pass < 3; pass++) {
        CHECK(openVideoPlayer(&player, bytes, (size_t)length, descriptor, share, memory, ROOM, 1, 20, 709));
        CHECK(player.backend == FacetVideoHardware && player.paused && !player.texture);
        CHECK(stepVideoPlayer(&player, 10) == 0 && !player.submitted);
        CHECK(!pauseVideoPlayer(&player, 0, NAN));
        CHECK(pauseVideoPlayer(&player, 0, 10));
        double elapsed = 0;
        for (unsigned i = 0; i < 9; i++) {
            double due = (double)player.order[i].time / player.movie->timescale;
            double now = player.anchor + fmax(0, due - player.position) + 0.000001;
            int changed = 0;
            for (unsigned turn = 0; turn < 10000 && !changed; turn++) {
                changed = stepVideoPlayer(&player, now);
                CHECK(changed >= 0 && player.submitted - player.presented <= VIDEO_PLAYER_AHEAD);
                if (!changed) usleep(100);
            }
            CHECK(changed == 1 && player.presented == i + 1 && player.texture);
            shownTexture = player.texture; readPicture(pictures[i]);
            CHECK(stepVideoPlayer(&player, now) == 0);
            if (i == 2) {
                CHECK(pauseVideoPlayer(&player, 1, now));
                double held = player.position;
                CHECK(stepVideoPlayer(&player, now + 100) == 0 && player.position == held && player.texture == shownTexture);
                CHECK(stepVideoPlayer(&player, now + 99) == -1 && !player.failed);
                CHECK(pauseVideoPlayer(&player, 0, now + 100));
                elapsed += 100;
            }
            if (pass == 1 && i == 3) break; // closing while decoded future textures are queued
        }
        if (pass != 1) {
            CHECK(!player.ended);
            CHECK(stepVideoPlayer(&player, 10 + elapsed + player.duration + 0.01) == 0 && player.ended);
            CHECK(stepVideoPlayer(&player, 1000) == 0);
        }
        CHECK(closeVideoPlayer(&player) && closeVideoPlayer(&player));
        request(FacetVideoTake, NULL, 0, FacetVideoMissing);
        for (uint32_t texture = 20; texture <= 28; texture++) {
            FacetTexelsCommand command = { FacetTakeTexels, sizeof command / 4, texture, 0, 0, 0, 64, 128 };
            memcpy(memory, &command, sizeof command);
            FacetWork work = { share, 128 + 64 * 64 * 4, sizeof command, 0, 0, 0, 0 };
            CHECK(write(descriptor, &work, sizeof work) == sizeof work && work.failed);
        }
    }
    if (strstr(path, "-fragmented.mp4")) checkStreamingPlayback(bytes, (size_t)length, pictures);
    checkPresentedWorker(bytes, (size_t)length, pictures);
    VideoWorker *worker = openVideoWorker(bytes, (size_t)length);
    CHECK(worker);
    memset(bytes, 0, (size_t)length); // the worker must own its copy before Open returns
    VideoWorkerState state = { 0 };
    uint32_t until = x51Milliseconds() + 10000;
    do { state = pollVideoWorker(worker); if (!state.ready && !state.error) x51Sleep(1); }
    while (!state.ready && !state.error && (int32_t)(until - x51Milliseconds()) > 0);
    CHECK(state.ready == 1 && state.paused && !state.error && state.width == 64 && state.height == 64);
    pauseVideoWorker(worker, 0);
    do { state = pollVideoWorker(worker); if (!state.texture && !state.error) x51Sleep(1); }
    while (!state.texture && !state.error && (int32_t)(until - x51Milliseconds()) > 0);
    CHECK(state.texture && state.ready == 3 && !state.error);
    pauseVideoWorker(worker, 1);
    x51Sleep(100);
    VideoWorkerState held = pollVideoWorker(worker);
    CHECK(held.paused && held.texture == state.texture && held.position == state.position);
    // Composite directly from the leased GPU texture into a video share. Pixel inspection is
    // only a test oracle: the worker and presentation command have no CPU frame readback.
    uint32_t aim;
    uint8_t *pixels = x51CreateShare(64 * 64 * 4, X51ShareVideo, &aim);
    CHECK(pixels);
    FacetCanvasCommand canvas = { .command = FacetShowCanvas, .wordCount = sizeof canvas / 4,
        .name = state.texture, .isWeakened = 1, .shownWidth = 64, .shownHeight = 64,
        .clip = { 0, 0, 64, 64 }, .width = 64, .height = 64, .rowPixels = 64,
        .groundColor = 0xFF000000, .isAim = 1 };
    memcpy(worker->memory, &canvas, sizeof canvas);
    FacetWork work = { worker->share, sizeof canvas, sizeof canvas, 0, aim, 0, 0 };
    CHECK(write(worker->descriptor, &work, sizeof work) == sizeof work && !work.failed);
    FacetTexelsCommand texels = { FacetTakeTexels, sizeof texels / 4, state.texture, 0, 0, 0, 64, 128 };
    memcpy(worker->memory, &texels, sizeof texels);
    work = (FacetWork){ worker->share, 128 + 64 * 64 * 4, sizeof texels, 0, 0, 0, 0 };
    CHECK(write(worker->descriptor, &work, sizeof work) == sizeof work && !work.failed);
    for (unsigned pixel = 0; pixel < 64 * 64; pixel++) {
        const uint8_t *reference = worker->memory + 128 + ((63 - pixel / 64) * 64 + pixel % 64) * 4;
        CHECK(pixels[pixel * 4] == 255 && pixels[pixel * 4 + 1] == reference[0] &&
            pixels[pixel * 4 + 2] == reference[1] && pixels[pixel * 4 + 3] == reference[2]);
    }
    x51UnmapShare(pixels);
    releaseVideoFrame(worker);
    x51Sleep(100);
    held = pollVideoWorker(worker);
    CHECK(held.paused && !held.texture && held.position == state.position);
    pauseVideoWorker(worker, 0);
    until = x51Milliseconds() + 10000;
    do {
        state = pollVideoWorker(worker);
        CHECK(!state.error);
        if (state.texture) releaseVideoFrame(worker);
        if (!state.ended) x51Sleep(1);
    } while (!state.ended && (int32_t)(until - x51Milliseconds()) > 0);
    CHECK(state.ended && state.paused && state.position == state.duration);
    closeVideoWorker(worker);
    worker = openVideoWorker(bytes, (size_t)length); // malformed input fails asynchronously
    CHECK(worker);
    until = x51Milliseconds() + 10000;
    do { state = pollVideoWorker(worker); if (!state.error) x51Sleep(1); }
    while (!state.error && (int32_t)(until - x51Milliseconds()) > 0);
    CHECK(state.error == 4 && !state.ready);
    closeVideoWorker(worker);
    worker = openVideoWorker(bytes, (size_t)length);
    CHECK(worker);
    closeVideoWorker(worker); // cancel before the worker has opened its context
    free(bytes);
    puts("guest worker: owned bytes, leased GPU presentation, pause, resume, end, cancellation OK");
    puts("guest player: clock, pause, resume, deadlines, pixels, end, cleanup OK");
}
int main(int count, char **arguments) {
    CHECK(count == 2 || count == 3);
    FILE *file = fopen(arguments[1], "rb");
    CHECK(file);
    descriptor = open("/dev/facet", O_RDWR | O_CLOEXEC);
    CHECK(descriptor >= 0);
    memory = x51CreateShare(ROOM, X51ShareMain, &share);
    CHECK(memory);
    uint32_t configBytes, lengths[9], pixelBytes;
    void *config = readPart(file, &configBytes), *packets[9], *pictures[9];
    for (int index = 0; index < 9; index++) {
        packets[index] = readPart(file, &lengths[index]);
        pictures[index] = readPart(file, &pixelBytes);
        CHECK(pixelBytes == 64 * 64 * 4);
    }
    CHECK(fgetc(file) == EOF);
    fclose(file);
    CHECK(!runVideoRequest(-1, share, memory, ROOM, FacetVideoOpen, 1, config, configBytes, 0, 0, &reply));
    CHECK(reply.status == FacetVideoFailed && reply.backend == FacetVideoNoBackend);
    CHECK(!runVideoRequest(descriptor, share, memory, 127, FacetVideoOpen, 1, config, configBytes, 0, 0, &reply));
    CHECK(!runVideoRequest(descriptor, share, memory, ROOM, FacetVideoSubmit, 1, config, ROOM, 0, 0, &reply));
    request(FacetVideoTake, NULL, 0, FacetVideoMissing);
    request(FacetVideoOpen, config, configBytes, FacetVideoOK);
    CHECK(reply.backend == FacetVideoHardware && !reply.detail);
    request(FacetVideoTake, NULL, 0, FacetVideoEmpty);
    request(FacetVideoSubmit, config, 1, FacetVideoFailed);
    for (int index = 0; index < 8; index++) request(FacetVideoSubmit, packets[index], lengths[index], FacetVideoOK);
    request(FacetVideoSubmit, packets[8], lengths[8], FacetVideoRetry);
    request(FacetVideoDrain, NULL, 0, FacetVideoOK);
    for (int index = 0; index < 9; index++) {
        if (index == 8) {
            request(FacetVideoTake, NULL, 0, FacetVideoEmpty);
            request(FacetVideoSubmit, packets[index], lengths[index], FacetVideoOK);
            request(FacetVideoDrain, NULL, 0, FacetVideoOK);
        }
        request(FacetVideoTake, NULL, 0, FacetVideoOK);
        MediaVideoFrame frame;
        memcpy(&frame, packets[index], sizeof frame);
        CHECK(reply.backend == FacetVideoHardware && reply.width == 64 && reply.height == 64);
        CHECK(reply.timescale && reply.presentationTime * frame.timescale == frame.presentationTime * reply.timescale);
        CHECK(reply.flags == MediaVideoHasDuration && reply.durationScale);
        CHECK(reply.duration * frame.timescale == frame.duration * reply.durationScale);
        readPicture(pictures[index]);
    }
    request(FacetVideoTake, NULL, 0, FacetVideoEmpty);
    request(FacetVideoClose, NULL, 0, FacetVideoOK);
    request(FacetVideoTake, NULL, 0, FacetVideoMissing);
    readPicture(pictures[8]);
    request(FacetVideoOpen, config, configBytes, FacetVideoOK);
    request(FacetVideoSubmit, packets[0], lengths[0], FacetVideoOK);
    close(descriptor); // Closing the context must discard the pending session.
    descriptor = open("/dev/facet", O_RDWR | O_CLOEXEC);
    CHECK(descriptor >= 0);
    request(FacetVideoTake, NULL, 0, FacetVideoMissing);
    request(FacetVideoOpen, config, configBytes, FacetVideoOK);
    request(FacetVideoClose, NULL, 0, FacetVideoOK);
    if (count == 3) checkPlayback(arguments[2], pictures);
    close(descriptor);
    x51UnmapShare(memory);
    for (int index = 0; index < 9; index++) { free(packets[index]); free(pictures[index]); }
    free(config);
    puts("guest video: hardware, 9 frames, timestamps, retry, pixels, cleanup OK");
    return 0;
}
