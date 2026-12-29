// Original silent fixtures and reference pixels are made by VideoDecoderTests on the Mac.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "MediaVideo.h"
#include "Video.h"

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
static void readPicture(const void *expected) {
    FacetTexelsCommand command = { FacetTakeTexels, sizeof command / 4, 7, 0, 0, 0, 64, 128 };
    memcpy(memory, &command, sizeof command);
    FacetWork work = { share, 128 + 64 * 64 * 4, sizeof command, 0, 0, 0, 0 };
    CHECK(write(descriptor, &work, sizeof work) == sizeof work && !work.failed);
    CHECK(!memcmp(memory + 128, expected, 64 * 64 * 4));
}
int main(int count, char **arguments) {
    CHECK(count == 2);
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
    close(descriptor);
    x51UnmapShare(memory);
    for (int index = 0; index < 9; index++) { free(packets[index]); free(pictures[index]); }
    free(config);
    puts("guest video: hardware, 9 frames, timestamps, retry, pixels, cleanup OK");
    return 0;
}
