// TLS 1.3 (RFC 8446), the side that asks. One way of doing everything: keys are agreed on with
// X25519, and records are sealed with ChaCha20-Poly1305 and SHA-256. Servers prove themselves with
// RSA, P-256 or P-384. One that has done so gives tickets, and with such a ticket the next connection
// to it shows by the secret both have that it is still the same; nothing is sent before that is known.
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Certificates.h"
#include "Wire.h"
#include "X51.h"
#include "X51Secure.h"

#define KEY_LENGTH 32               // of the cipher, and of everything SHA-256 makes
#define LONGEST_CONTENT 16384u
#define LONGEST_RECORD (LONGEST_CONTENT + 256)
#define LONGEST_HANDSHAKE (128u * 1024)
#define CERTIFICATE_LIMIT 16
#define LONGEST_TICKET 2048
#define SESSION_LIMIT 16
#define LONGEST_SESSION (7u * 24 * 60 * 60)     // seconds, and after as many a server has to show its certificate again

enum RecordKind { RecordChange = 20, RecordAlert = 21, RecordHandshake = 22, RecordData = 23 };
enum HandshakeKind { ClientHello = 1, ServerHello = 2, NewTicket = 4, EncryptedExtensions = 8, CertificateList = 11, CertificateRequest = 13, CertificateProof = 15, Finished = 20, KeyUpdate = 24 };

typedef struct { int isOn; uint8_t secret[KEY_LENGTH], key[KEY_LENGTH], start[12]; uint64_t number; } Direction;

// What is needed to go on with a server another time. Times are in milliseconds since the machine started.
typedef struct {
    char host[256];
    int port;
    uint32_t added;                 // to the ticket's age, so that nobody on the way can tell that
    uint64_t received, ends, verified;      // the last: when its certificate was checked
    uint8_t secret[KEY_LENGTH], ticket[LONGEST_TICKET];
    size_t ticketLength;            // 0: there is none
} Session;

struct X51Secure {
    int connection, patience, isOpen, hasEnded, failure;
    int wantsCertificate;           // from this side, which has none
    char host[256];
    int port;
    uint64_t verified;              // when the server's certificate was, be it for an earlier connection
    uint8_t resumption[KEY_LENGTH]; // what the secrets of its tickets are made of
    Session offered;
    Direction reading, writing;
    Hash transcript;                // of every message so far
    uint8_t record[5 + LONGEST_RECORD], outgoing[5 + LONGEST_RECORD];
    const uint8_t *content;         // what is left of the record's
    size_t contentLength;
    uint8_t *handshake;             // messages, which may begin and end anywhere in records
    size_t handshakeLength, handshakeUsed;
};

static const char *problem = "";
const char *x51SecureProblem(void) { return problem; }

static int complain(const char *words) { problem = words; return -X51ErrorNotSecure; }

// MARK: - Keys

static void expandLabel(const uint8_t *secret, const char *label, const uint8_t *context, size_t contextLength, uint8_t *result, size_t resultLength) {
    uint8_t information[4 + 6 + 16 + 255];      // a ticket's nonce may be so long
    size_t labelLength = strlen(label);
    information[0] = (uint8_t)(resultLength >> 8);
    information[1] = (uint8_t)resultLength;
    information[2] = (uint8_t)(6 + labelLength);
    memcpy(information + 3, "tls13 ", 6);
    memcpy(information + 9, label, labelLength);
    information[9 + labelLength] = (uint8_t)contextLength;
    if (contextLength) memcpy(information + 10 + labelLength, context, contextLength);
    expandKey(Hash256, secret, information, 10 + labelLength + contextLength, result, resultLength);
}

static void takeSecret(Direction *direction, const uint8_t secret[KEY_LENGTH]) {
    memmove(direction->secret, secret, KEY_LENGTH);
    expandLabel(direction->secret, "key", NULL, 0, direction->key, KEY_LENGTH);
    expandLabel(direction->secret, "iv", NULL, 0, direction->start, sizeof direction->start);
    direction->number = 0;
    direction->isOn = 1;
}

static void renewSecret(Direction *direction) {
    uint8_t next[KEY_LENGTH];
    expandLabel(direction->secret, "traffic upd", NULL, 0, next, sizeof next);
    takeSecret(direction, next);
}

static void hashSoFar(const X51Secure *secure, uint8_t result[KEY_LENGTH]) {
    Hash copy = secure->transcript;
    finishHash(&copy, result);
}

static void proveTranscript(const X51Secure *secure, const Direction *direction, uint8_t result[KEY_LENGTH]) {
    uint8_t key[KEY_LENGTH], hash[KEY_LENGTH];
    expandLabel(direction->secret, "finished", NULL, 0, key, sizeof key);
    hashSoFar(secure, hash);
    authenticate(Hash256, key, sizeof key, hash, sizeof hash, result);
}

static void makeNonce(Direction *direction, uint8_t nonce[12]) {
    memcpy(nonce, direction->start, 12);
    for (int index = 0; index < 8; index++) nonce[11 - index] ^= (uint8_t)(direction->number >> 8 * index);
    direction->number++;
}

// MARK: - Sessions

static Session sessions[SESSION_LIMIT];     // one for each server, the newest

static uint64_t timeNow(void) {
    struct X51Clock clock;
    x51ReadUptime(&clock);
    return (uint64_t)clock.uptimeSeconds * 1000 + clock.uptimeMicroseconds / 1000;
}

static int isWith(const Session *session, const char *host, int port) { return session->ticketLength && session->port == port && strcmp(session->host, host) == 0; }

// It is not there any more then: whoever sees a ticket twice knows that it is the same computer.
static void takeSession(const char *host, int port, Session *taken) {
    memset(taken, 0, sizeof *taken);
    for (int index = 0; index < SESSION_LIMIT; index++) {
        if (!isWith(&sessions[index], host, port)) continue;
        if (timeNow() < sessions[index].ends) *taken = sessions[index];
        memset(&sessions[index], 0, sizeof sessions[index]);
    }
}

static Session *placeForSession(const char *host, int port) { // the same server's, or else the oldest
    Session *place = sessions;
    for (int index = 0; index < SESSION_LIMIT; index++) {
        if (isWith(&sessions[index], host, port)) return &sessions[index];
        if (sessions[index].received < place->received) place = &sessions[index];
    }
    return place;
}

// MARK: - Records

static int sendRecord(X51Secure *secure, enum RecordKind kind, const void *bytes, size_t count) {
    uint8_t *record = secure->outgoing, nonce[12];
    size_t length = count;
    memcpy(record + 5, bytes, count);
    if (secure->writing.isOn) { record[5 + count] = (uint8_t)kind; length = count + 1 + 16; }
    record[0] = secure->writing.isOn ? RecordData : (uint8_t)kind;
    record[1] = 3;
    record[2] = 3;
    record[3] = (uint8_t)(length >> 8);
    record[4] = (uint8_t)length;
    if (secure->writing.isOn) {
        makeNonce(&secure->writing, nonce);
        seal(secure->writing.key, nonce, record, 5, record + 5, count + 1, record + 5 + count + 1);
    }
    return sendToConnection(secure->connection, record, 5 + length, secure->patience);
}

static int sendAlert(X51Secure *secure, uint8_t kind) {
    uint8_t alert[2] = { kind ? 2 : 1, kind };
    return sendRecord(secure, RecordAlert, alert, sizeof alert);
}

static int receiveWhole(X51Secure *secure, uint8_t *bytes, size_t count) {
    while (count) {
        int received = receiveFromConnection(secure->connection, bytes, count, secure->patience);
        if (received <= 0) return received ? received : -X51ErrorConnectionLost;
        bytes += received;
        count -= (size_t)received;
    }
    return 0;
}

static int explainAlert(uint8_t kind) {
    switch (kind) {
    case 40: return complain("the server has no way of doing it in common with X51");
    case 70: return complain("the server only knows older ways of doing it");
    case 112: return complain("the server does not know that name");
    case 116: return complain("the server wants a certificate from X51");
    default: return complain("the server broke it off");
    }
}

// The next record's kind, its content being in content and contentLength; 0 at the proper end, or an error.
static int receiveRecord(X51Secure *secure) {
    for (;;) {
        uint8_t *record = secure->record, nonce[12];
        int status = receiveWhole(secure, record, 5);
        if (status < 0) return status;
        size_t length = (size_t)record[3] << 8 | record[4];
        int kind = record[0];
        if (record[1] != 3 || kind < RecordChange || kind > RecordData || !length || length > LONGEST_RECORD) return complain("what the server says is not TLS");
        status = receiveWhole(secure, record + 5, length);
        if (status < 0) return status;
        if (kind == RecordChange) { // means nothing any more, but may still come before it is open
            if (secure->isOpen || length != 1 || record[5] != 1) return complain("the server sent something out of place");
            continue;
        }
        if (secure->reading.isOn) {
            if (kind != RecordData || length < 17) return complain("the server sent something that is not sealed");
            makeNonce(&secure->reading, nonce);
            if (!unseal(secure->reading.key, nonce, record, 5, record + 5, length - 16, record + 5 + length - 16)) { sendAlert(secure, 20); return complain("something was changed on the way"); }
            length -= 16;
            while (length && !record[5 + length - 1]) length--;     // filling
            if (!length || length > LONGEST_CONTENT + 1) return complain("the server sent something out of place");
            kind = record[5 + --length];
            if (kind < RecordAlert || kind > RecordData) return complain("the server sent something out of place");
        } else if (kind == RecordData) return complain("the server sent something out of place");
        secure->content = record + 5;
        secure->contentLength = length;
        if (kind != RecordAlert) return kind;
        secure->contentLength = 0;      // it is not for the program
        if (length != 2) return complain("the server sent something out of place");
        if (secure->reading.isOn && record[6] == 0) return 0;
        return explainAlert(record[6]);
    }
}

// MARK: - Messages of the handshake

// The next message: its kind, or an error. It stays until the next call. It is part of the
// transcript only once addMessage has been called.
static int receiveMessage(X51Secure *secure, const uint8_t **message, size_t *length) {
    if (secure->handshakeUsed) {
        secure->handshakeLength -= secure->handshakeUsed;
        memmove(secure->handshake, secure->handshake + secure->handshakeUsed, secure->handshakeLength);
        secure->handshakeUsed = 0;
    }
    for (;;) {
        if (secure->handshakeLength >= 4) {
            size_t whole = 4 + ((size_t)secure->handshake[1] << 16 | (size_t)secure->handshake[2] << 8 | secure->handshake[3]);
            if (whole > LONGEST_HANDSHAKE) return complain("the server says too much");
            if (secure->handshakeLength >= whole) {
                secure->handshakeUsed = whole;
                *message = secure->handshake;
                *length = whole;
                return secure->handshake[0];
            }
        }
        if (!secure->contentLength) {
            int kind = receiveRecord(secure);
            if (kind <= 0) return kind ? kind : complain("the server broke it off");
            if (kind != RecordHandshake || !secure->contentLength) return complain("the server sent something out of place");
        }
        uint8_t *longer = realloc(secure->handshake, secure->handshakeLength + secure->contentLength);
        if (!longer) return -X51ErrorOutOfMemory;
        secure->handshake = longer;
        memcpy(longer + secure->handshakeLength, secure->content, secure->contentLength);
        secure->handshakeLength += secure->contentLength;
        secure->contentLength = 0;
    }
}

static int expectMessage(X51Secure *secure, enum HandshakeKind wanted, const uint8_t **message, size_t *length) {
    int kind = receiveMessage(secure, message, length);
    return kind < 0 ? kind : kind != (int)wanted ? complain("the server sent something out of place") : 0;
}

// New keys begin with a new record: nothing may be left over from under the old ones.
static int isAtRecordEnd(const X51Secure *secure) { return !secure->contentLength && secure->handshakeUsed == secure->handshakeLength; }

static int sendMessage(X51Secure *secure, const uint8_t *message, size_t length) {
    addToHash(&secure->transcript, message, length);
    return sendRecord(secure, RecordHandshake, message, length);
}

typedef struct { const uint8_t *bytes; size_t length; int isDamaged; } Reader;
static uint32_t readNumber(Reader *reader, int size) {
    uint32_t value = 0;
    if (reader->length < (size_t)size) { reader->isDamaged = 1; reader->length = 0; return 0; }
    for (int index = 0; index < size; index++) value = value << 8 | *reader->bytes++;
    reader->length -= (size_t)size;
    return value;
}
static Reader readPart(Reader *reader, int size) { // with its length, a number of `size` bytes, before it
    Reader part = { NULL, readNumber(reader, size), 0 };
    if (part.length > reader->length) { reader->isDamaged = 1; part.length = 0; }
    part.bytes = reader->bytes;
    reader->bytes += part.length;
    reader->length -= part.length;
    return part;
}

typedef struct { uint8_t bytes[1024 + LONGEST_TICKET]; size_t length; } Writer;
static void put(Writer *writer, uint32_t value, int size) { while (size--) writer->bytes[writer->length++] = (uint8_t)(value >> 8 * size); }
static void putBytes(Writer *writer, const void *bytes, size_t count) { memcpy(writer->bytes + writer->length, bytes, count); writer->length += count; }

// `early` is made of the offered session's secret.
static int sendHello(X51Secure *secure, const char *host, const uint8_t secret[32], const uint8_t early[KEY_LENGTH], uint8_t session[32]) {
    static const uint16_t signatures[] = { 0x0403, 0x0503, 0x0804, 0x0805, 0x0806, 0x0401, 0x0501, 0x0601 };
    Writer hello = { .length = 0 };
    uint8_t random[32], share[32];
    const Session *offered = &secure->offered;
    uint32_t address, ticketLength = (uint32_t)offered->ticketLength;
    size_t hostLength = strlen(host);
    if (hostLength && host[hostLength - 1] == '.') hostLength--;
    if (hostLength > 253) return -X51ErrorNameTooLong;
    int status = x51Random(random, sizeof random);
    if (status == 0) status = x51Random(session, 32);
    if (status < 0) return status;
    multiplyPoint(share, secret, basePoint);
    put(&hello, ClientHello, 1); put(&hello, 0, 3);
    put(&hello, 0x0303, 2);
    putBytes(&hello, random, 32);
    put(&hello, 32, 1); putBytes(&hello, session, 32);      // looks like taking up an older session, which some boxes on the way want to see
    put(&hello, 2, 2); put(&hello, 0x1303, 2);
    put(&hello, 1, 1); put(&hello, 0, 1);
    size_t extensions = hello.length;
    put(&hello, 0, 2);
    if (!x51ReadAddress(host, &address)) {
        put(&hello, 0, 2); put(&hello, (uint32_t)hostLength + 5, 2);
        put(&hello, (uint32_t)hostLength + 3, 2); put(&hello, 0, 1); put(&hello, (uint32_t)hostLength, 2); putBytes(&hello, host, hostLength);
    }
    put(&hello, 10, 2); put(&hello, 4, 2); put(&hello, 2, 2); put(&hello, 0x001D, 2);                       // X25519
    put(&hello, 13, 2); put(&hello, 2 + sizeof signatures, 2); put(&hello, sizeof signatures, 2);
    for (size_t index = 0; index < sizeof signatures / 2; index++) put(&hello, signatures[index], 2);
    put(&hello, 16, 2); put(&hello, 11, 2); put(&hello, 9, 2); put(&hello, 8, 1); putBytes(&hello, "http/1.1", 8);
    put(&hello, 43, 2); put(&hello, 3, 2); put(&hello, 2, 1); put(&hello, 0x0304, 2);                       // TLS 1.3
    put(&hello, 51, 2); put(&hello, 38, 2); put(&hello, 36, 2); put(&hello, 0x001D, 2); put(&hello, 32, 2); putBytes(&hello, share, 32);
    put(&hello, 45, 2); put(&hello, 2, 2); put(&hello, 1, 1); put(&hello, 1, 1);                            // tickets only together with new keys
    if (ticketLength) { // the last of them, with the proof at its end
        put(&hello, 41, 2); put(&hello, ticketLength + 43, 2);
        put(&hello, ticketLength + 6, 2); put(&hello, ticketLength, 2); putBytes(&hello, offered->ticket, ticketLength); put(&hello, (uint32_t)(timeNow() - offered->received) + offered->added, 4);
        put(&hello, 33, 2); put(&hello, 32, 1); hello.length += 32;
    }
    size_t end = hello.length;
    hello.length = extensions; put(&hello, (uint32_t)(end - extensions - 2), 2);
    hello.length = 1; put(&hello, (uint32_t)(end - 4), 3);
    if (!ticketLength) return sendMessage(secure, hello.bytes, end);
    // That this side has the secret too it proves over all that is before the proofs.
    Direction binding;
    uint8_t none[KEY_LENGTH];
    hashBytes(Hash256, NULL, 0, none);
    expandLabel(early, "res binder", none, sizeof none, binding.secret, sizeof binding.secret);
    addToHash(&secure->transcript, hello.bytes, end - 35);
    proveTranscript(secure, &binding, hello.bytes + end - 32);
    addToHash(&secure->transcript, hello.bytes + end - 35, 35);
    return sendRecord(secure, RecordHandshake, hello.bytes, end);
}

static int readHello(const uint8_t *message, size_t length, const uint8_t session[32], int isOffered, int *isResumed, uint8_t share[32]) {
    static const uint8_t askAgain[32] = { // SHA-256 of "HelloRetryRequest"
        0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91, 0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C
    };
    Reader reader = { message + 4, length - 4, 0 };
    int version = 0, hasShare = 0;
    readNumber(&reader, 2);
    if (reader.length < 32) return complain("what the server says is not TLS");
    int asksAgain = memcmp(reader.bytes, askAgain, 32) == 0;
    reader.bytes += 32;
    reader.length -= 32;
    Reader echo = readPart(&reader, 1);
    uint32_t cipher = readNumber(&reader, 2), compression = readNumber(&reader, 1);
    Reader extensions = readPart(&reader, 2);
    while (extensions.length && !extensions.isDamaged) {
        uint32_t kind = readNumber(&extensions, 2);
        Reader value = readPart(&extensions, 2);
        if (kind == 43) version = (int)readNumber(&value, 2);
        if (kind == 51 && !asksAgain && readNumber(&value, 2) == 0x001D && readNumber(&value, 2) == 32 && value.length == 32) { memcpy(share, value.bytes, 32); hasShare = 1; }
        if (kind == 41) { // the first ticket, as there was only one
            if (!isOffered || value.length != 2 || readNumber(&value, 2) != 0) return complain("the server sent something out of place");
            *isResumed = 1;
        }
    }
    if (reader.isDamaged || extensions.isDamaged) return complain("what the server says is not TLS");
    if (version != 0x0304) return complain("the server only knows older ways of doing it");
    if (asksAgain) return complain("the server has no way of doing it in common with X51");
    if (echo.length != 32 || memcmp(echo.bytes, session, 32) != 0 || cipher != 0x1303 || compression || !hasShare) return complain("the server sent something out of place");
    return 0;
}

static uint8_t *loadRoots(const char *path, Span *roots) {
    struct X51FileInformation information;
    int file = path ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (file < 0) return NULL;
    uint8_t *bytes = x51DescriptorInformation(file, &information) == 0 && information.kind == X51KindFile && information.size < (4u << 20) ? malloc(information.size + 1) : NULL;
    size_t length = 0;
    for (ssize_t count; bytes && length < information.size && (count = read(file, bytes + length, information.size - length)) > 0;) length += (size_t)count;
    close(file);
    if (bytes) *roots = (Span){ bytes, length };
    return bytes;
}

static int checkServer(X51Secure *secure, const char *host) {
    const uint8_t *message;
    size_t length;
    Span list[CERTIFICATE_LIMIT], roots[2];
    int count = 0, rootsCount = 0;
    struct X51NetworkInformation network;
    PublicKey key;
    int status = receiveMessage(secure, &message, &length);
    if (status == CertificateRequest) {
        if (length < 5 || message[4]) return complain("the server sent something out of place");
        secure->wantsCertificate = 1;
        addToHash(&secure->transcript, message, length);
        status = receiveMessage(secure, &message, &length);
    }
    if (status < 0) return status;
    if (status != CertificateList) return complain("the server sent something out of place");
    uint8_t *kept = malloc(length);     // the message goes with the next one, and the key is in it
    if (!kept) return -X51ErrorOutOfMemory;
    memcpy(kept, message, length);
    Reader reader = { kept + 4, length - 4, 0 };
    Reader context = readPart(&reader, 1), entries = readPart(&reader, 3);
    while (entries.length && !entries.isDamaged && count < CERTIFICATE_LIMIT) {
        Reader certificate = readPart(&entries, 3);
        readPart(&entries, 2);
        list[count++] = (Span){ certificate.bytes, certificate.length };
    }
    if (reader.isDamaged || entries.isDamaged || context.length) { free(kept); return complain("what the server says is not TLS"); }
    uint8_t *system = loadRoots("/System/Certificates/Roots", &roots[rootsCount]);
    if (system) rootsCount++;
    uint8_t *own = loadRoots(getenv("X51_CERTIFICATES"), &roots[rootsCount]);
    if (own) rootsCount++;
    struct X51Clock clock;
    x51ReadClock(&clock);
    x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network);
    const char *trouble = checkCertificates(list, count, host, (int64_t)clock.wallSeconds - network.clockOffset, roots, rootsCount, &key);
    free(system);
    free(own);
    if (trouble) {
        static char words[128];
        strlcpy(words, "the server's certificate is no proof: ", sizeof words);
        strlcat(words, trouble, sizeof words);
        sendAlert(secure, 46);
        free(kept);
        return complain(words);
    }
    addToHash(&secure->transcript, kept, length);

    // The certificate is for anyone to have. That the server has its key too it shows by signing all that was said.
    static const char title[] = "TLS 1.3, server CertificateVerify";     // with the zero at its end
    uint8_t toSign[64 + sizeof title + KEY_LENGTH], hash[LONGEST_HASH];
    memset(toSign, ' ', 64);
    memcpy(toSign + 64, title, sizeof title);
    hashSoFar(secure, toSign + 64 + sizeof title);
    status = expectMessage(secure, CertificateProof, &message, &length);
    if (status == 0) {
        Reader proof = { message + 4, length - 4, 0 };
        uint32_t scheme = readNumber(&proof, 2);
        Reader signature = readPart(&proof, 2);
        enum HashKind kind = scheme == 0x0503 || scheme == 0x0805 ? Hash384 : scheme == 0x0806 ? Hash512 : Hash256;
        enum KeyKind wanted = scheme == 0x0403 ? KeyCurve256 : scheme == 0x0503 ? KeyCurve384 : scheme >= 0x0804 && scheme <= 0x0806 ? KeyRSA : KeyOther;
        hashBytes(kind, toSign, sizeof toSign, hash);
        if (proof.isDamaged || proof.length || wanted == KeyOther || wanted != key.kind || !isSignedWithKey(&key, kind, hash, (Span){ signature.bytes, signature.length }, wanted == KeyRSA)) {
            sendAlert(secure, 51);
            status = complain("the server does not have the key to its certificate");
        } else addToHash(&secure->transcript, message, length);
    }
    free(kept);
    return status;
}

static int shakeHands(X51Secure *secure, const char *host) {
    static const uint8_t zeros[KEY_LENGTH];
    uint8_t secret[32], session[32], share[32], shared[32], none[KEY_LENGTH], hash[KEY_LENGTH], early[KEY_LENGTH], derived[KEY_LENGTH], agreed[KEY_LENGTH], main[KEY_LENGTH], traffic[KEY_LENGTH], proof[KEY_LENGTH];
    const uint8_t *message;
    size_t length;
    int isResumed = 0, status = x51Random(secret, sizeof secret);
    if (status < 0) return status;
    takeSession(host, secure->port, &secure->offered);
    authenticate(Hash256, zeros, sizeof zeros, secure->offered.secret, KEY_LENGTH, early);      // without a session that is zeros, as it has to be
    status = sendHello(secure, host, secret, early, session);
    if (status == 0) status = expectMessage(secure, ServerHello, &message, &length);
    if (status == 0) status = readHello(message, length, session, secure->offered.ticketLength != 0, &isResumed, share);
    if (status < 0) return status;
    addToHash(&secure->transcript, message, length);
    if (!isAtRecordEnd(secure)) return complain("the server sent something out of place");
    multiplyPoint(shared, secret, share);
    memset(secret, 0, sizeof secret);
    if (isSame(shared, zeros, sizeof shared)) return complain("the server sent something out of place");     // everyone would know it

    hashBytes(Hash256, NULL, 0, none);
    if (isResumed) secure->verified = secure->offered.verified; else authenticate(Hash256, zeros, sizeof zeros, zeros, sizeof zeros, early);
    memset(&secure->offered, 0, sizeof secure->offered);
    expandLabel(early, "derived", none, sizeof none, derived, sizeof derived);
    authenticate(Hash256, derived, sizeof derived, shared, sizeof shared, agreed);
    expandLabel(agreed, "derived", none, sizeof none, derived, sizeof derived);
    authenticate(Hash256, derived, sizeof derived, zeros, sizeof zeros, main);
    hashSoFar(secure, hash);
    expandLabel(agreed, "s hs traffic", hash, sizeof hash, traffic, sizeof traffic);
    takeSecret(&secure->reading, traffic);
    expandLabel(agreed, "c hs traffic", hash, sizeof hash, traffic, sizeof traffic);

    status = expectMessage(secure, EncryptedExtensions, &message, &length);
    if (status < 0) return status;
    addToHash(&secure->transcript, message, length);
    if (!isResumed) { // or else only who has the session's secret can say what comes next
        status = checkServer(secure, host);
        if (status < 0) return status;
        secure->verified = timeNow();
    }
    proveTranscript(secure, &secure->reading, proof);
    status = expectMessage(secure, Finished, &message, &length);
    if (status < 0) return status;
    if (length != 4 + sizeof proof || !isSame(message + 4, proof, sizeof proof)) { sendAlert(secure, 51); return complain("something was changed on the way"); }
    addToHash(&secure->transcript, message, length);
    if (!isAtRecordEnd(secure)) return complain("the server sent something out of place");
    hashSoFar(secure, hash);

    static const uint8_t change = 1;
    status = sendRecord(secure, RecordChange, &change, 1);
    if (status < 0) return status;
    takeSecret(&secure->writing, traffic);
    if (secure->wantsCertificate) { // it may do without one
        static const uint8_t noCertificate[] = { CertificateList, 0, 0, 4, 0, 0, 0, 0 };
        status = sendMessage(secure, noCertificate, sizeof noCertificate);
        if (status < 0) return status;
    }
    uint8_t finished[4 + KEY_LENGTH] = { Finished, 0, 0, KEY_LENGTH };
    proveTranscript(secure, &secure->writing, finished + 4);
    status = sendMessage(secure, finished, sizeof finished);
    if (status < 0) return status;
    expandLabel(main, "s ap traffic", hash, sizeof hash, traffic, sizeof traffic);
    takeSecret(&secure->reading, traffic);
    expandLabel(main, "c ap traffic", hash, sizeof hash, traffic, sizeof traffic);
    takeSecret(&secure->writing, traffic);
    hashSoFar(secure, hash);
    expandLabel(main, "res master", hash, sizeof hash, secure->resumption, KEY_LENGTH);
    secure->isOpen = 1;
    return 0;
}

// MARK: - For everyone

X51Secure *x51OpenSecure(int connection, const char *host, int port, int patience, int *status) {
    X51Secure *secure = calloc(1, sizeof *secure);
    problem = "";
    if (!secure) { *status = -X51ErrorOutOfMemory; return NULL; }
    secure->connection = connection;
    secure->port = port;
    strlcpy(secure->host, host, sizeof secure->host);
    secure->patience = patience;
    beginHash(&secure->transcript, Hash256);
    *status = shakeHands(secure, host);
    if (*status == 0) return secure;
    x51CloseSecure(secure);
    return NULL;
}

static int takeTicket(X51Secure *secure, const uint8_t *message, size_t length) {
    Reader reader = { message + 4, length - 4, 0 };
    uint32_t lifetime = readNumber(&reader, 4), added = readNumber(&reader, 4);
    Reader nonce = readPart(&reader, 1), ticket = readPart(&reader, 2), extensions = readPart(&reader, 2);
    while (extensions.length && !extensions.isDamaged) { readNumber(&extensions, 2); readPart(&extensions, 2); }      // none that matters here
    if (reader.isDamaged || reader.length || extensions.isDamaged || !ticket.length) return complain("the server sent a ticket that is damaged");
    if (!lifetime || ticket.length > LONGEST_TICKET) return 0;      // allowed, but not kept
    Session *session = placeForSession(secure->host, secure->port);
    memset(session, 0, sizeof *session);
    strcpy(session->host, secure->host);
    session->port = secure->port;
    session->added = added;
    session->received = timeNow();
    session->verified = secure->verified;
    session->ends = session->received + (uint64_t)(lifetime < LONGEST_SESSION ? lifetime : LONGEST_SESSION) * 1000;
    if (session->ends > session->verified + LONGEST_SESSION * 1000ull) session->ends = session->verified + LONGEST_SESSION * 1000ull;
    expandLabel(secure->resumption, "resumption", nonce.bytes, nonce.length, session->secret, KEY_LENGTH);
    memcpy(session->ticket, ticket.bytes, ticket.length);
    session->ticketLength = ticket.length;
    return 0;
}

// After it is open the server may still send tickets, and change its keys.
static int takeLateMessages(X51Secure *secure) {
    do {
        const uint8_t *message;
        size_t length;
        int kind = receiveMessage(secure, &message, &length);
        if (kind < 0) return kind;
        if (kind == NewTicket) {
            int status = takeTicket(secure, message, length);
            if (status < 0) return status;
            continue;
        }
        if (kind != KeyUpdate || length != 5 || message[4] > 1 || !isAtRecordEnd(secure)) return complain("the server sent something out of place");
        int wantsAnswer = message[4];
        renewSecret(&secure->reading);
        if (wantsAnswer) {
            static const uint8_t answer[5] = { KeyUpdate, 0, 0, 1, 0 };
            int status = sendRecord(secure, RecordHandshake, answer, sizeof answer);
            if (status < 0) return status;
            renewSecret(&secure->writing);
        }
    } while (!isAtRecordEnd(secure));
    return 0;
}

int x51ReadSecure(X51Secure *secure, void *memory, size_t capacity) {
    while (!secure->contentLength) {
        if (secure->failure) return secure->failure;
        if (secure->hasEnded) return 0;
        int kind = receiveRecord(secure);
        if (kind == 0) { secure->hasEnded = 1; continue; }
        if (kind == RecordHandshake) { // the same record, read once more from the beginning
            kind = secure->contentLength ? takeLateMessages(secure) : complain("the server sent something out of place");
            if (kind == 0) continue;
        }
        if (kind == -X51ErrorNotSecure) takeSession(secure->host, secure->port, &secure->offered);       // nothing more to do with that
        if (kind < 0) return secure->failure = kind;     // half a record may be lost: it cannot go on
    }
    size_t count = secure->contentLength < capacity ? secure->contentLength : capacity;
    memcpy(memory, secure->content, count);
    secure->content += count;
    secure->contentLength -= count;
    return (int)count;
}

int x51WriteSecure(X51Secure *secure, const void *memory, size_t count) {
    const uint8_t *bytes = memory;
    while (count) {
        size_t portion = count < LONGEST_CONTENT ? count : LONGEST_CONTENT;
        int status = sendRecord(secure, RecordData, bytes, portion);
        if (status < 0) return status;
        bytes += portion;
        count -= portion;
    }
    return 0;
}

void x51CloseSecure(X51Secure *secure) {
    if (secure->isOpen && !secure->failure) { secure->patience = 1000; sendAlert(secure, 0); }
    free(secure->handshake);
    memset(secure, 0, sizeof *secure);      // the keys
    free(secure);
}
