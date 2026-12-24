// How another computer of the same network uses this one: what Programs/remote.c, and Tools/remote.c on the Mac,
// have in common. Both know a key of 32 bytes. Each side sends a new point of its own (X25519) and proves
// with the key that it did; what follows is sealed (ChaCha20-Poly1305) with keys only those two can know, also
// if the key is found out later. Without the key nothing can be asked for.
//
// Whoever includes this has a function waitForBytes: 1 when there is something to read, 0 after `milliseconds`.
#ifndef X51_REMOTE_H
#define X51_REMOTE_H

#include <string.h>
#include <unistd.h>
#include "Cryptography.h"

#define REMOTE_PORT 5151
#define REMOTE_KEY_BYTES 32
#define REMOTE_LARGEST 4096         // of the contents of a message
#define REMOTE_PATIENCE 10000       // milliseconds, for the rest of something that has begun

// A message: its kind, the length of its contents in three bytes, the contents, and a tag over all of it.
enum RemoteKind { RemoteCommand = 'C', RemoteInput = 'I', RemoteInputEnd = 'E', RemoteOutput = 'O', RemoteStatus = 'S' };

typedef struct {
    int connection;
    uint8_t sendKey[32], receiveKey[32];
    uint64_t sent, received;
    uint8_t message[4 + REMOTE_LARGEST + 16];       // the last that came: its contents begin at 4
} RemoteChannel;

static int waitForBytes(int connection, int milliseconds);

static int readWhole(int connection, uint8_t *bytes, size_t count) {
    while (count) {
        if (waitForBytes(connection, REMOTE_PATIENCE) <= 0) return 0;
        ssize_t part = read(connection, bytes, count);
        if (part <= 0) return 0;
        bytes += part;
        count -= (size_t)part;
    }
    return 1;
}

static int writeWhole(int connection, const uint8_t *bytes, size_t count) {
    while (count) {
        ssize_t part = write(connection, bytes, count);
        if (part <= 0) return 0;
        bytes += part;
        count -= (size_t)part;
    }
    return 1;
}

static void countAsNonce(uint64_t count, uint8_t nonce[12]) {
    memset(nonce, 0, 12);
    for (int index = 0; index < 8; index++) nonce[index] = (uint8_t)(count >> 8 * index);
}

static int sendMessage(RemoteChannel *channel, enum RemoteKind kind, const void *contents, size_t count) {
    static uint8_t message[4 + REMOTE_LARGEST + 16];
    uint8_t nonce[12];
    if (count > REMOTE_LARGEST) return 0;
    message[0] = (uint8_t)kind;
    message[1] = 0; message[2] = (uint8_t)(count >> 8); message[3] = (uint8_t)count;
    if (count) memcpy(message + 4, contents, count);
    countAsNonce(channel->sent++, nonce);
    seal(channel->sendKey, nonce, message, 4, message + 4, count, message + 4 + count);
    return writeWhole(channel->connection, message, 4 + count + 16);
}

// The kind of the next message, 0 if there is none any more. `count` is that of its contents.
static int receiveMessage(RemoteChannel *channel, size_t *count) {
    uint8_t nonce[12], *message = channel->message;
    if (!readWhole(channel->connection, message, 4)) return 0;
    *count = (size_t)message[1] << 16 | (size_t)message[2] << 8 | message[3];
    if (*count > REMOTE_LARGEST || !readWhole(channel->connection, message + 4, *count + 16)) return 0;
    countAsNonce(channel->received++, nonce);
    return unseal(channel->receiveKey, nonce, message, 4, message + 4, *count, message + 4 + *count) ? message[0] : 0;
}

// The proof that one knows the key, for the points that were sent up to now.
static void prove(const uint8_t *key, const char *who, const uint8_t *points, size_t count, uint8_t proof[32]) {
    uint8_t text[8 + 64] = { 0 };
    memcpy(text, who, strlen(who));
    memcpy(text + 8, points, count);
    authenticate(Hash256, key, REMOTE_KEY_BYTES, text, 8 + count, proof);
}

// `secret`: 32 bytes that were never used before. 0: the other side does not know the key, or has gone.
static int openChannel(RemoteChannel *channel, int connection, const uint8_t *key, const uint8_t secret[32], int isServer) {
    uint8_t points[64], received[64], proof[32], mixed[96], first[32], keys[64];
    uint8_t *own = isServer ? points + 32 : points, *other = isServer ? points : points + 32;
    memset(channel, 0, sizeof *channel);
    channel->connection = connection;
    multiplyPoint(own, secret, basePoint);
    for (int turn = 0; turn < 2; turn++) {      // first the one who asks
        size_t count = turn ? 64 : 32;
        const char *who = turn ? "server" : "client";
        if (turn == isServer) {
            prove(key, who, points, count, proof);
            if (!writeWhole(connection, own, 32) || !writeWhole(connection, proof, 32)) return 0;
        } else {
            if (!readWhole(connection, received, 64)) return 0;
            memcpy(other, received, 32);
            prove(key, who, points, count, proof);
            if (!isSame(proof, received + 32, 32)) return 0;
        }
    }
    multiplyPoint(mixed, secret, other);
    memcpy(mixed + 32, points, 64);
    authenticate(Hash256, key, REMOTE_KEY_BYTES, mixed, sizeof mixed, first);
    expandKey(Hash256, first, "X51 remote", 10, keys, sizeof keys);
    memcpy(isServer ? channel->receiveKey : channel->sendKey, keys, 32);
    memcpy(isServer ? channel->sendKey : channel->receiveKey, keys + 32, 32);
    return 1;
}

#endif
