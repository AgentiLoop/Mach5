// Synchronous video requests on an existing /dev/facet context. The caller owns the descriptor,
// share and session/texture names, and serializes this with drawing on that context. Packets are
// MediaVideo.h bytes; retry consumes nothing. This neither chooses a presentation clock nor waits
// for Take's GPU conversion (an empty drawing batch or texture readback does that).
#ifndef WEB_VIDEO_H
#define WEB_VIDEO_H

#include <string.h>
#include <unistd.h>
#include "Facet.h"

// Returns 1 when a service reply was received, even for Retry/Empty/Failed. Returns 0 for a bad
// local argument, a failed transport, or an unsupported service; reply is then Failed/NoBackend.
// memory maps share, has room bytes, and must not overlap packet or reply.
static inline int runVideoRequest(int descriptor, uint32_t share, void *memory, uint32_t room,
                                 enum FacetVideoOperation operation, uint32_t session,
                                 const void *packet, uint32_t packetBytes, uint32_t texture,
                                 uint32_t matrix, FacetVideoReply *reply) {
    if (!reply) return 0;
    memset(reply, 0, sizeof *reply);
    reply->status = FacetVideoFailed;
    if (descriptor < 0 || !share || !memory || room < 128 || room > FACET_LONGEST_WORK ||
        packetBytes > room - 128 || (packetBytes && !packet) || !session ||
        operation < FacetVideoOpen || operation > FacetVideoClose) return 0;
    int hasPacket = operation == FacetVideoOpen || operation == FacetVideoSubmit;
    if ((hasPacket && !packetBytes) || (!hasPacket && packetBytes) ||
        (operation == FacetVideoTake ? (!texture || (matrix != 601 && matrix != 709)) : (texture || matrix))) return 0;
    FacetVideoCommand command = { FacetVideo, sizeof command / 4, operation, session,
        packetBytes ? 128 : 0, packetBytes, texture, matrix, 0, 64 };
    memcpy(memory, &command, sizeof command);
    // A service that does not write a reply must never look like success.
    memset((uint8_t *)memory + 64, 0xFF, sizeof *reply);
    if (packetBytes) memcpy((uint8_t *)memory + 128, packet, packetBytes);
    FacetWork work = { share, 128 + packetBytes, sizeof command, 0, 0, 0, 0 };
    if (write(descriptor, &work, sizeof work) != sizeof work || work.failed) return 0;
    FacetVideoReply received;
    memcpy(&received, (uint8_t *)memory + 64, sizeof received);
    if (received.status > FacetVideoFailed || received.backend > FacetVideoSoftware) return 0;
    *reply = received;
    return 1;
}

// One synchronous ownership transfer, on a worker. Export writes token; Adopt and Discard
// consume it only on success. The caller serializes use of this share, not the destination's.
static inline int runVideoTransfer(int descriptor, uint32_t share, void *memory, uint32_t room,
                                   enum FacetTransferOperation operation, uint32_t name, uint32_t token[4]) {
    if (descriptor < 0 || !share || !memory || room < 80 || room > FACET_LONGEST_WORK || !token ||
        operation < FacetTransferExport || operation > FacetTransferDiscard ||
        (operation == FacetTransferDiscard ? name != 0 : name == 0)) return 0;
    FacetTransferCommand command = { .command = FacetTransfer, .wordCount = sizeof command / 4,
        .operation = operation, .name = name, .replyPlace = operation == FacetTransferExport ? 64 : 0 };
    if (operation != FacetTransferExport) memcpy(command.token, token, sizeof command.token);
    memcpy(memory, &command, sizeof command);
    memset((uint8_t *)memory + 64, 0, 16);
    FacetWork work = { share, 80, sizeof command, 0, 0, 0, 0 };
    if (write(descriptor, &work, sizeof work) != sizeof work || work.failed) return 0;
    if (operation == FacetTransferExport) {
        uint32_t received[4];
        memcpy(received, (uint8_t *)memory + 64, sizeof received);
        if (!(received[0] | received[1] | received[2] | received[3])) return 0;
        memcpy(token, received, sizeof received);
    } else memset(token, 0, 16);
    return 1;
}

#endif
