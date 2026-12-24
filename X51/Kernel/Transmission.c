// Streams between computers: TCP (RFC 793), with the times of RFC 6298 and a careful start
// (RFC 5681). Other computers can only
// open one that a program waits for. What arrives out of order is not kept; the other
// side sends it again.
#include "Network.h"

#define SEGMENT_HEADER      20u
#define LARGEST_SEGMENT     (LONGEST_PAYLOAD - SEGMENT_HEADER)
#define USUAL_SEGMENT       536u    // for one who does not say how much it takes
#define FIRST_SEGMENTS      10u     // sent before anything has been heard
#define TRY_LIMIT           8u
#define OPENING_TRY_LIMIT   4u      // 31 seconds
#define SHORTEST_TIMEOUT    200u    // milliseconds
#define LONGEST_TIMEOUT     60000u
#define LINGER_SECONDS      10u     // answering for a stream that is over
#define ABANDONED_SECONDS   60u     // for the other side to end it too

enum SegmentFlag { FlagFinish = 1, FlagSynchronize = 2, FlagReset = 4, FlagPush = 8, FlagAcknowledge = 16 };
enum Phase { PhaseWaiting, PhaseAnswering, PhaseOpening, PhaseOpen, PhaseOver };   // the first two: another computer opens it

typedef struct Transmission {
    enum Phase phase;
    int isAbandoned;                // the program has closed it
    uint64_t endTime;               // when it is forgotten; 0: not yet known

    // To the other side. `outbound` begins with the byte numbered `firstUnacknowledged`.
    ByteQueue outbound;
    uint32_t firstUnacknowledged, nextToSend;
    uint32_t highestSent;           // one past it; ahead of nextToSend while something is sent again
    uint32_t window, segmentLimit, congestionWindow, congestionLimit;
    uint32_t repeatedAcknowledgments;
    int finishIsAcknowledged;
    uint64_t repeatTime;            // 0: nothing is on its way
    uint32_t tryCount, timeout;     // milliseconds
    uint32_t smoothedTime, timeVariation, timedSequence;    // of answers, in milliseconds
    uint64_t timedSince;            // 0: none is being timed

    // From it.
    ByteQueue inbound;
    uint32_t nextExpected, toldWindow;
    int otherHasFinished, owesAcknowledgment;
} Transmission;

static int32_t difference(uint32_t later, uint32_t earlier) { return (int32_t)(later - earlier); }   // the numbers go round

// MARK: - Sending

static void copyOutbound(const ByteQueue *queue, uint32_t offset, uint8_t *bytes, uint32_t count) {
    uint32_t place = (queue->start + offset) % BYTE_QUEUE_CAPACITY, first = BYTE_QUEUE_CAPACITY - place;
    if (first > count) first = count;
    memcpy(bytes, queue->bytes + place, first);
    memcpy(bytes + first, queue->bytes, count - first);
}

// `offset` and `count`: the part of what is outbound that goes along.
static void sendSegment(Connection *connection, uint32_t flags, uint32_t sequence, uint32_t offset, uint32_t count) {
    Transmission *stream = connection->transmission;
    uint8_t *segment = outgoingPayload();
    uint32_t headerLength = SEGMENT_HEADER + (flags & FlagSynchronize ? 4 : 0);
    stream->toldWindow = queueSpace(&stream->inbound);
    write16(segment, connection->ownPort);
    write16(segment + 2, connection->remotePort);
    write32(segment + 4, sequence);
    write32(segment + 8, flags & FlagAcknowledge ? stream->nextExpected : 0);
    segment[12] = (uint8_t)(headerLength / 4 << 4);
    segment[13] = (uint8_t)flags;
    write16(segment + 14, stream->toldWindow);
    write32(segment + 16, 0);               // the checksum, and nothing urgent
    if (flags & FlagSynchronize) write32(segment + SEGMENT_HEADER, 0x02040000 | LARGEST_SEGMENT);
    if (count) copyOutbound(&stream->outbound, offset, segment + headerLength, count);
    write16(segment + 16, transportChecksum(network.address, connection->remoteAddress, PROTOCOL_STREAM, segment, headerLength + count));
    if (flags & FlagAcknowledge) stream->owesAcknowledgment = 0;
    sendPacket(connection->remoteAddress, PROTOCOL_STREAM, headerLength + count);
}

static void startRepeatTimer(Transmission *stream) {
    stream->repeatTime = readTimeBase() + ticksFromMilliseconds(stream->timeout);
    wakeNetworkAt(stream->repeatTime);
}

static void advance(Transmission *stream, uint32_t count) {
    if (!stream->timedSince && stream->nextToSend == stream->highestSent) {     // an answer to something sent twice would tell nothing
        stream->timedSince = readTimeBase();
        stream->timedSequence = stream->nextToSend + count;
    }
    stream->nextToSend += count;
    if (difference(stream->nextToSend, stream->highestSent) > 0) stream->highestSent = stream->nextToSend;
    if (!stream->repeatTime) startRepeatTimer(stream);
}

static void sendOpening(Connection *connection) {
    connection->transmission->nextToSend = connection->transmission->firstUnacknowledged;
    sendSegment(connection, FlagSynchronize | (connection->transmission->phase == PhaseAnswering ? FlagAcknowledge : 0), connection->transmission->nextToSend, 0, 0);
    advance(connection->transmission, 1);
}

// Sends as much as the other side has room for and the way there seems to bear, and its end
// once the program has closed it.
static void transmit(Connection *connection) {
    Transmission *stream = connection->transmission;
    if (stream->phase == PhaseOpen) {
        uint32_t room = stream->window < stream->congestionWindow ? stream->window : stream->congestionWindow;
        uint32_t offset = stream->nextToSend - stream->firstUnacknowledged;
        while (offset < stream->outbound.count && offset < room) {
            uint32_t count = stream->outbound.count - offset;
            if (count > stream->segmentLimit) count = stream->segmentLimit;
            if (count > room - offset) {
                if (offset) break;          // rather a whole one, when there is room again
                count = room - offset;
            }
            sendSegment(connection, FlagAcknowledge | (offset + count == stream->outbound.count ? FlagPush : 0), stream->nextToSend, offset, count);
            advance(stream, count);
            offset += count;
        }
        if (stream->isAbandoned && !stream->finishIsAcknowledged && offset == stream->outbound.count) {
            sendSegment(connection, FlagFinish | FlagAcknowledge, stream->nextToSend, 0, 0);
            advance(stream, 1);
        }
        if (!stream->repeatTime && stream->outbound.count) startRepeatTimer(stream);    // the news that there is room may get lost
    }
    if (stream->phase >= PhaseOpen && stream->owesAcknowledgment) sendSegment(connection, FlagAcknowledge, stream->nextToSend, 0, 0);
}

static void finish(Transmission *stream, uint32_t seconds) {
    stream->phase = PhaseOver;
    stream->repeatTime = 0;
    stream->endTime = readTimeBase() + ticksFromSeconds(seconds);
    wakeNetworkAt(stream->endTime);
}

void breakTransmission(Connection *connection, int error) {
    if (connection->transmission->phase == PhaseOver) return;
    connection->error = error;
    finish(connection->transmission, 0);
    notifyStream(connection);
}

static void abortTransmission(Connection *connection, int error) {
    sendSegment(connection, FlagReset | FlagAcknowledge, connection->transmission->nextToSend, 0, 0);
    breakTransmission(connection, error);
}

// Nothing has been heard for too long: goes back to the first byte that is not acknowledged.
static void repeat(Connection *connection) {
    Transmission *stream = connection->transmission;
    uint32_t onTheirWay = stream->nextToSend - stream->firstUnacknowledged;
    if (++stream->tryCount > (stream->phase < PhaseOpen ? OPENING_TRY_LIMIT : TRY_LIMIT)) { abortTransmission(connection, -X51ErrorTimedOut); return; }
    stream->timeout = stream->timeout * 2 < LONGEST_TIMEOUT ? stream->timeout * 2 : LONGEST_TIMEOUT;
    stream->timedSince = stream->repeatTime = 0;
    if (stream->phase < PhaseOpen) { sendOpening(connection); return; }
    if (onTheirWay) {
        stream->congestionLimit = onTheirWay / 2 > 2 * stream->segmentLimit ? onTheirWay / 2 : 2 * stream->segmentLimit;
        stream->congestionWindow = stream->segmentLimit;
    }
    stream->nextToSend = stream->firstUnacknowledged;
    if (!stream->window && stream->outbound.count) {    // one byte, to be told whether there is room
        sendSegment(connection, FlagAcknowledge, stream->nextToSend, 0, 1);
        advance(stream, 1);
        stream->timedSince = 0;
    }
    transmit(connection);
}

// MARK: - What arrives

// From one answer's time, how long to wait for others.
static void learnTime(Transmission *stream) {
    uint32_t time = (uint32_t)((readTimeBase() - stream->timedSince) / (timeBaseHertz / 1000)) + 1;
    stream->timedSince = 0;
    if (!stream->smoothedTime) {
        stream->smoothedTime = time;
        stream->timeVariation = time / 2;
    } else {
        uint32_t error = time > stream->smoothedTime ? time - stream->smoothedTime : stream->smoothedTime - time;
        stream->timeVariation = (3 * stream->timeVariation + error) / 4;
        stream->smoothedTime = (7 * stream->smoothedTime + time) / 8;
    }
}

static void resetTimeout(Transmission *stream) {
    uint32_t timeout = stream->smoothedTime ? stream->smoothedTime + 4 * stream->timeVariation : 1000;
    stream->timeout = timeout < SHORTEST_TIMEOUT ? SHORTEST_TIMEOUT : timeout > LONGEST_TIMEOUT ? LONGEST_TIMEOUT : timeout;
    stream->tryCount = 0;
}

static void takeAcknowledgment(Connection *connection, uint32_t acknowledgment, uint32_t window, int hasContents) {
    Transmission *stream = connection->transmission;
    int32_t advanced = difference(acknowledgment, stream->firstUnacknowledged);
    if (difference(acknowledgment, stream->highestSent) > 0) { stream->owesAcknowledgment = 1; return; }    // never sent
    if (advanced < 0) return;       // old
    int isRepeated = advanced == 0 && !hasContents && window == stream->window && stream->highestSent != stream->firstUnacknowledged;
    if (window && !stream->window) stream->nextToSend = stream->firstUnacknowledged;    // the byte that asked was not taken
    if (!window) stream->tryCount = 0;      // it is there, only full: that may last
    stream->window = window;
    if (isRepeated && window) {
        if (++stream->repeatedAcknowledgments != 3) return;
        // Later ones have arrived, but one is missing: it is sent again at once.
        uint32_t onTheirWay = stream->highestSent - stream->firstUnacknowledged;
        stream->congestionLimit = stream->congestionWindow = onTheirWay / 2 > 2 * stream->segmentLimit ? onTheirWay / 2 : 2 * stream->segmentLimit;
        stream->nextToSend = stream->firstUnacknowledged;
        stream->timedSince = 0;
        return;
    }
    if (!advanced) return;
    stream->repeatedAcknowledgments = 0;
    if (stream->timedSince && difference(acknowledgment, stream->timedSequence) >= 0) learnTime(stream);
    if ((uint32_t)advanced > stream->outbound.count) { stream->finishIsAcknowledged = 1; advanced = (int32_t)stream->outbound.count; }
    stream->outbound.start = (stream->outbound.start + (uint32_t)advanced) % BYTE_QUEUE_CAPACITY;
    stream->outbound.count -= (uint32_t)advanced;
    stream->firstUnacknowledged = acknowledgment;
    if (difference(stream->nextToSend, acknowledgment) < 0) stream->nextToSend = acknowledgment;
    if (stream->congestionWindow < stream->congestionLimit) stream->congestionWindow += stream->segmentLimit;
    else if (stream->congestionWindow < 65535) stream->congestionWindow += stream->segmentLimit * stream->segmentLimit / stream->congestionWindow + 1;
    resetTimeout(stream);
    stream->repeatTime = 0;
    if (stream->nextToSend != stream->firstUnacknowledged) startRepeatTimer(stream);
    if (advanced) notifyStream(connection);     // there is room to write
}

static void takeContents(Connection *connection, uint32_t sequence, const uint8_t *bytes, uint32_t count, int isLast) {
    Transmission *stream = connection->transmission;
    if (!count && !isLast) return;
    stream->owesAcknowledgment = 1;
    int32_t known = difference(stream->nextExpected, sequence);     // that much of it has come before
    if (stream->otherHasFinished || known < 0 || known > (int32_t)count) return;
    if (stream->isAbandoned && count > (uint32_t)known) { abortTransmission(connection, 0); return; }    // nobody will read it
    uint32_t taken = putInQueue(&stream->inbound, bytes + known, count - (uint32_t)known);
    stream->nextExpected += taken;
    if (isLast && (uint32_t)known + taken == count) {
        stream->otherHasFinished = 1;
        stream->nextExpected++;
    }
    if (taken || stream->otherHasFinished) notifyStream(connection);
}

static uint32_t segmentLimitIn(const uint8_t *options, uint32_t length) {
    for (uint32_t place = 0; place < length && options[place];) {
        if (options[place] == 1) { place++; continue; }
        if (place + 1 >= length || options[place + 1] < 2 || place + options[place + 1] > length) break;
        if (options[place] == 2 && options[place + 1] == 4) {
            uint32_t limit = read16(options + place + 2);
            return limit < 64 ? 64 : limit > LARGEST_SEGMENT ? LARGEST_SEGMENT : limit;
        }
        place += options[place + 1];
    }
    return USUAL_SEGMENT;
}

// To one who sends to a stream that is not there.
static void refuse(uint32_t destination, const uint8_t *segment, uint32_t contentsLength) {
    uint8_t reply[SEGMENT_HEADER];
    uint32_t flags = segment[13];
    if (flags & FlagReset) return;
    memset(reply, 0, sizeof reply);
    write16(reply, read16(segment + 2));
    write16(reply + 2, read16(segment));
    if (flags & FlagAcknowledge) write32(reply + 4, read32(segment + 8));
    else write32(reply + 8, read32(segment + 4) + contentsLength + ((flags & FlagSynchronize) != 0) + ((flags & FlagFinish) != 0));
    reply[12] = SEGMENT_HEADER / 4 << 4;
    reply[13] = flags & FlagAcknowledge ? FlagReset : FlagReset | FlagAcknowledge;
    write16(reply + 16, transportChecksum(network.address, destination, PROTOCOL_STREAM, reply, sizeof reply));
    memcpy(outgoingPayload(), reply, sizeof reply);
    sendPacket(destination, PROTOCOL_STREAM, sizeof reply);
}

// Now that the other side has said what it takes.
static void beginStream(Connection *connection, uint32_t acknowledgment, uint32_t window) {
    Transmission *stream = connection->transmission;
    stream->firstUnacknowledged = acknowledgment;
    stream->window = window;
    stream->congestionWindow = FIRST_SEGMENTS * stream->segmentLimit;
    stream->congestionLimit = 65535;
    if (!stream->tryCount && stream->timedSince) learnTime(stream);
    resetTimeout(stream);
    stream->timedSince = stream->repeatTime = 0;
    stream->phase = PhaseOpen;
    notifyStream(connection);
}

static uint32_t waitedPort;             // the last a program waited at: it will do so again in a moment

// Another computer opens a stream. The one that waits for it, if there is one and it is a computer of this network.
static Connection *findWaiting(uint32_t source, uint32_t port, uint32_t flags) {
    if ((flags & (FlagSynchronize | FlagAcknowledge | FlagReset | FlagFinish)) != FlagSynchronize || (source ^ network.address) & network.mask) return NULL;
    for (Connection *connection = allConnections; connection; connection = connection->next) {
        if (connection->transmission && connection->transmission->phase == PhaseWaiting && connection->ownPort == port) return connection;
    }
    return NULL;
}

void receiveSegment(uint32_t source, uint32_t destination, const uint8_t *segment, uint32_t length) {
    if (length < SEGMENT_HEADER || transportChecksum(source, destination, PROTOCOL_STREAM, segment, length)) return;
    uint32_t headerLength = (uint32_t)(segment[12] >> 4) * 4, flags = segment[13], sequence = read32(segment + 4), acknowledgment = read32(segment + 8), window = read16(segment + 14);
    if (headerLength < SEGMENT_HEADER || headerLength > length) return;
    const uint8_t *contents = segment + headerLength;
    uint32_t count = length - headerLength;
    Connection *connection = allConnections;
    while (connection && !(connection->kind == X51ConnectionStream && connection->ownPort == read16(segment + 2) && connection->remotePort == read16(segment) && connection->remoteAddress == source)) connection = connection->next;
    Transmission *stream = connection ? connection->transmission : NULL;
    if (!stream && (connection = findWaiting(source, read16(segment + 2), flags))) {
        stream = connection->transmission;
        connection->remoteAddress = source;
        connection->remotePort = read16(segment);
        stream->nextExpected = sequence + 1;
        stream->segmentLimit = segmentLimitIn(segment + SEGMENT_HEADER, headerLength - SEGMENT_HEADER);
        stream->phase = PhaseAnswering;
        sendOpening(connection);
        return;
    }
    if (!stream && flags == FlagSynchronize && waitedPort && read16(segment + 2) == waitedPort) return;     // it asks again by itself
    if (!stream || (stream->phase == PhaseOver && connection->error)) { refuse(source, segment, count); return; }

    if (stream->phase == PhaseAnswering) {
        if (flags & FlagReset) { if (sequence == stream->nextExpected) breakTransmission(connection, -X51ErrorConnectionLost); return; }
        if (flags & FlagSynchronize || !(flags & FlagAcknowledge) || acknowledgment != stream->nextToSend) return;     // the answer is repeated by itself
        beginStream(connection, acknowledgment, window);
    }

    if (stream->phase == PhaseOpening) {
        int answersThis = flags & FlagAcknowledge && acknowledgment == stream->nextToSend;
        if (flags & FlagReset) { if (answersThis) breakTransmission(connection, -X51ErrorRefused); return; }
        if (!(flags & FlagSynchronize) || !answersThis) return;
        stream->nextExpected = sequence + 1;
        stream->segmentLimit = segmentLimitIn(segment + SEGMENT_HEADER, headerLength - SEGMENT_HEADER);
        beginStream(connection, acknowledgment, window);
        stream->owesAcknowledgment = 1;
        return;
    }
    if (flags & FlagReset) {
        // Only one that is in step: anyone could send others.
        if (difference(sequence, stream->nextExpected) >= 0 && difference(sequence, stream->nextExpected) <= (int32_t)stream->toldWindow) breakTransmission(connection, -X51ErrorConnectionLost);
        return;
    }
    if (flags & FlagSynchronize) { stream->owesAcknowledgment = 1; return; }    // its answer to the opening again
    if (!(flags & FlagAcknowledge)) return;
    takeAcknowledgment(connection, acknowledgment, window, count || flags & FlagFinish);
    takeContents(connection, sequence, contents, count, (flags & FlagFinish) != 0);
    if (stream->phase == PhaseOpen && stream->otherHasFinished && stream->finishIsAcknowledged) finish(stream, LINGER_SECONDS);
}

uint64_t tendTransmissions(uint64_t now) {
    uint64_t next = 0;
    for (Connection *connection = allConnections, *following; connection; connection = following) {
        Transmission *stream = connection->transmission;
        following = connection->next;
        if (!stream) continue;
        if (stream->isAbandoned && stream->endTime && now >= stream->endTime) {
            if (stream->phase == PhaseOver) { closeTransmission(connection); continue; }
            abortTransmission(connection, -X51ErrorTimedOut);
        }
        if (stream->repeatTime && now >= stream->repeatTime) repeat(connection);
        if (!connection->error) transmit(connection);
        uint64_t times[] = { stream->repeatTime, stream->isAbandoned ? stream->endTime : 0 };
        for (int index = 0; index < 2; index++) if (times[index] && (!next || times[index] < next)) next = times[index];
    }
    return next;
}

// MARK: - For programs

static void discardTransmission(Connection *connection) {
    destroyQueue(&connection->transmission->inbound);
    destroyQueue(&connection->transmission->outbound);
    kernelRelease(connection->transmission, sizeof *connection->transmission);
    connection->transmission = NULL;
}

int openTransmission(Connection *connection, int isNonblocking, int isWaiting) {
    Transmission *stream = connection->transmission = kernelAllocate(sizeof *stream);
    if (!stream) return -X51ErrorOutOfMemory;
    if (initializeQueue(&stream->inbound) < 0 || initializeQueue(&stream->outbound) < 0) { discardTransmission(connection); return -X51ErrorOutOfMemory; }
    stream->firstUnacknowledged = stream->nextToSend = stream->highestSent = nextRandomNumber();
    stream->segmentLimit = USUAL_SEGMENT;
    resetTimeout(stream);
    stream->phase = isWaiting ? PhaseWaiting : PhaseOpening;
    if (isWaiting) waitedPort = connection->ownPort; else sendOpening(connection);
    while (!isNonblocking && stream->phase < PhaseOpen) {
        int status = sleepOn(connection, 1, 0);
        if (status < 0) { discardTransmission(connection); return status; }
    }
    int error = connection->error;
    if (error) discardTransmission(connection);
    return error;
}

void closeTransmission(Connection *connection) {
    Transmission *stream = connection->transmission;
    int isFirstTime = !stream->isAbandoned;
    stream->isAbandoned = 1;
    // Broken, never open, or already forgotten: nothing is left to say.
    if (connection->error || stream->phase < PhaseOpen || !isFirstTime) {
        discardTransmission(connection);
        discardConnection(connection);
        return;
    }
    if (stream->inbound.count) { abortTransmission(connection, -X51ErrorConnectionLost); return; }    // the other side learns that it was not read
    stream->endTime = readTimeBase() + ticksFromSeconds(ABANDONED_SECONDS);
    transmit(connection);
    wakeNetworkAt(stream->endTime);
}

int readTransmission(Connection *connection, uint8_t *bytes, uint32_t capacity, int isNonblocking) {
    Transmission *stream = connection->transmission;
    while (!stream->inbound.count) {
        if (connection->error) return connection->error;
        if (stream->otherHasFinished) return 0;
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(connection, 1, 0);
        if (status < 0) return status;
    }
    uint32_t count = takeFromQueue(&stream->inbound, bytes, capacity), space = queueSpace(&stream->inbound);
    // Told only when it is worth a segment.
    if (!stream->otherHasFinished && !connection->error && space - stream->toldWindow >= BYTE_QUEUE_CAPACITY / 2) sendSegment(connection, FlagAcknowledge, stream->nextToSend, 0, 0);
    return (int)count;
}

int writeTransmission(Connection *connection, const uint8_t *bytes, uint32_t count, int isNonblocking) {
    Transmission *stream = connection->transmission;
    uint32_t written = 0;
    while (written < count) {
        if (connection->error) return written ? (int)written : connection->error;
        uint32_t portion = stream->phase < PhaseOpen ? 0 : putInQueue(&stream->outbound, bytes + written, count - written);
        written += portion;
        if (portion) { transmit(connection); continue; }
        if (isNonblocking) return written ? (int)written : -X51ErrorWouldBlock;
        int status = sleepOn(connection, 1, 0);
        if (status < 0) return written ? (int)written : status;
    }
    return (int)written;
}

int transmissionReadiness(const Connection *connection) {
    const Transmission *stream = connection->transmission;
    if (connection->error) return X51_POLL_READ | X51_POLL_WRITE | X51_POLL_HANGUP;
    return (stream->inbound.count || stream->otherHasFinished ? X51_POLL_READ : 0) | (stream->phase >= PhaseOpen && queueSpace(&stream->outbound) ? X51_POLL_WRITE : 0);
}
