// Internet addresses, and the names computers have (RFC 1035).
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "Wire.h"
#include "X51.h"

#define NAME_PORT 53
#define ANSWER_MILLISECONDS 3000
#define TRY_COUNT 3
#define WAITING_PORTION 40     // milliseconds

char *x51AddressText(uint32_t address, char text[X51_ADDRESS_TEXT]) {
    snprintf(text, X51_ADDRESS_TEXT, "%u.%u.%u.%u", address >> 24, address >> 16 & 255, address >> 8 & 255, address & 255);
    return text;
}

int x51ReadAddress(const char *text, uint32_t *address) {
    uint32_t result = 0;
    for (int part = 0; part < 4; part++) {
        unsigned number = 0, digits = 0;
        if (part && *text++ != '.') return 0;
        for (; *text >= '0' && *text <= '9' && digits < 4; text++, digits++) number = number * 10 + (unsigned)(*text - '0');
        if (!digits || digits > 3 || number > 255) return 0;
        result = result << 8 | number;
    }
    if (*text) return 0;
    *address = result;
    return 1;
}

static unsigned readWord(const uint8_t *bytes) { return (unsigned)bytes[0] << 8 | bytes[1]; }

// The name as a question for its addresses. The length, or 0 if it cannot be a name.
static int writeQuestion(uint8_t message[512], unsigned identifier, const char *name) {
    int length = 12;
    memset(message, 0, 12);
    message[0] = (uint8_t)(identifier >> 8);
    message[1] = (uint8_t)identifier;
    message[2] = 1;             // it may ask others
    message[5] = 1;             // one question
    if (strlen(name) > 253) return 0;
    while (*name) {
        size_t part = strcspn(name, ".");
        if (part == 0 || part > 63) return 0;
        message[length++] = (uint8_t)part;
        memcpy(message + length, name, part);
        length += (int)part;
        name += part;
        if (*name == '.') name++;
    }
    if (length == 12) return 0;
    static const uint8_t end[] = { 0, 0, 1, 0, 1 };     // the name ends; an address, Internet
    memcpy(message + length, end, sizeof end);
    return length + (int)sizeof end;
}

// Past a name, which may end in a reference to an earlier one; 0 if it goes beyond the message.
static int skipName(const uint8_t *message, int length, int place) {
    while (place < length) {
        if (message[place] == 0) return place + 1;
        if (message[place] >= 0xC0) return place + 2;
        place += message[place] + 1;
    }
    return 0;
}

// How many addresses are in the answer, or an error.
static int readAnswer(const uint8_t *message, int length, const uint8_t *question, int questionLength, uint32_t *addresses, int capacity) {
    if (length < questionLength || memcmp(message, question, 2) != 0 || !(message[2] & 0x80) || memcmp(message + 12, question + 12, (size_t)questionLength - 12) != 0) return -X51ErrorInvalid;
    int code = message[3] & 15, count = 0, place = questionLength;
    if (code) return code == 3 ? -X51ErrorNotFound : -X51ErrorDevice;
    for (unsigned answer = readWord(message + 6); answer && count < capacity; answer--) {
        place = skipName(message, length, place);
        if (!place || place + 10 > length || place + 10 + (int)readWord(message + place + 8) > length) break;
        if (readWord(message + place) == 1 && readWord(message + place + 2) == 1 && readWord(message + place + 8) == 4) {
            addresses[count++] = (uint32_t)readWord(message + place + 10) << 16 | readWord(message + place + 12);
        }
        place += 10 + (int)readWord(message + place + 8);
    }
    return count ? count : -X51ErrorNotFound;
}

int x51LookUpName(const char *name, uint32_t *addresses, int capacity) {
    struct X51NetworkInformation network;
    struct X51Clock clock;
    uint8_t question[512], answer[X51_LONGEST_DATAGRAM];
    if (capacity < 1) return -X51ErrorInvalid;
    if (x51ReadAddress(name, addresses)) return 1;
    int status = x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network);
    if (status < 0) return status;
    if (!network.address || !network.nameServer) return -X51ErrorNoNetwork;
    x51ReadClock(&clock);
    int length = writeQuestion(question, clock.uptimeMicroseconds ^ (unsigned)getpid() << 8, name);
    if (!length) return -X51ErrorNotFound;
    int connection = x51OpenConnection(X51ConnectionDatagrams, network.nameServer, NAME_PORT, X51_OPEN_NONBLOCKING);
    if (connection < 0) return connection;
    status = -X51ErrorTimedOut;
    for (int tries = 0; tries < TRY_COUNT && status == -X51ErrorTimedOut; tries++) {
        uint32_t end = x51Milliseconds() + ANSWER_MILLISECONDS;
        if (write(connection, question, (size_t)length) < 0) { status = -X51ErrorUnreachable; break; }
        for (int remaining; status == -X51ErrorTimedOut && (remaining = (int)(end - x51Milliseconds())) > 0;) {
            struct X51PollEntry entry = { connection, X51_POLL_READ, 0 };
            int ready = x51Poll(&entry, 1, remaining);
            if (ready < 0) status = ready;
            if (ready <= 0) break;
            int answerLength = (int)read(connection, answer, sizeof answer);
            if (answerLength < 0) { status = -X51ErrorUnreachable; break; }
            int result = readAnswer(answer, answerLength, question, length, addresses, capacity);
            if (result != -X51ErrorInvalid) status = result;    // or it is the answer to something else
        }
    }
    close(connection);
    return status;
}

// MARK: - Streams

int (*x51WhileWaiting)(void);

int waitForConnection(int connection, uint32_t wanted, int patience) {
    struct X51PollEntry entry = { connection, wanted, 0 };
    int ready;
    for (;;) {
        int portion = x51WhileWaiting && patience > WAITING_PORTION ? WAITING_PORTION : patience;
        ready = x51Poll(&entry, 1, portion);
        if (ready || portion == patience) break;
        if (x51WhileWaiting()) return -X51ErrorInterrupted;
        patience -= portion;
    }
    if (ready <= 0) return ready ? ready : -X51ErrorTimedOut;
    if (!(entry.ready & X51_POLL_HANGUP) || wanted == X51_POLL_READ) return 0;
    char byte;      // a broken connection reads as what broke it, after what it has left
    int status = (int)x51Call(X51CallRead, (uintptr_t)connection, (uintptr_t)&byte, 1, 0);
    return status < 0 ? status : -X51ErrorConnectionLost;
}

int sendToConnection(int connection, const void *memory, size_t count, int patience) {
    const char *bytes = memory;
    while (count) {
        int status = waitForConnection(connection, X51_POLL_WRITE, patience);
        if (status < 0) return status;
        int written = (int)x51Call(X51CallWrite, (uintptr_t)connection, (uintptr_t)bytes, count, 0);
        if (written == -X51ErrorWouldBlock) continue;
        if (written < 0) return written;
        bytes += written;
        count -= (size_t)written;
    }
    return 0;
}

int receiveFromConnection(int connection, void *memory, size_t capacity, int patience) {
    for (;;) {
        int status = waitForConnection(connection, X51_POLL_READ, patience);
        if (status < 0) return status;
        int count = (int)x51Call(X51CallRead, (uintptr_t)connection, (uintptr_t)memory, capacity, 0);
        if (count != -X51ErrorWouldBlock) return count;
    }
}
