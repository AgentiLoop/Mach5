// Secure connections: BearSSL's engine between a stream and the program, and whom to trust.
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "X51Secure.h"
#include "bearssl.h"

#define ROOTS_PATH "/System/Certificates/Roots.pem"
#define SEED_BYTES 48
#define DAY_SECONDS 86400
#define DAYS_BEFORE_1970 719528         // from the year 0, where BearSSL begins to count
#define CLOCK_ERROR (14 * 3600)         // X51's clock has the owner's time and does not know the zone

struct X51Secure {
    int connection, patience;
    br_ssl_client_context client;
    br_x509_minimal_context trust;
    uint8_t buffer[BR_SSL_BUFSIZE_BIDI];
};

// MARK: - The certificates everything is traced back to

static br_x509_trust_anchor *roots;     // read once; a program has one thread
static size_t rootCount;

typedef struct { uint8_t *bytes; size_t length; int hasFailed; } Name;

static void addToName(void *context, const void *bytes, size_t count) {
    Name *name = context;
    uint8_t *longer = name->hasFailed ? NULL : realloc(name->bytes, name->length + count);
    if (!longer) { name->hasFailed = 1; return; }
    memcpy(longer + name->length, bytes, count);
    name->bytes = longer;
    name->length += count;
}

static uint8_t *copyOf(const void *bytes, size_t count) {
    uint8_t *copy = malloc(count);
    return copy ? memcpy(copy, bytes, count) : NULL;
}

static void addRoot(const uint8_t *certificate, size_t length) {
    br_x509_decoder_context decoder;
    Name name = { 0 };
    br_x509_decoder_init(&decoder, addToName, &name);
    br_x509_decoder_push(&decoder, certificate, length);
    const br_x509_pkey *key = br_x509_decoder_get_pkey(&decoder);
    br_x509_trust_anchor root = { { name.bytes, name.length }, BR_X509_TA_CA, { 0 } };
    if (!key || name.hasFailed || !br_x509_decoder_isCA(&decoder)) { free(name.bytes); return; }
    root.pkey = *key;       // which points into the decoder
    if (key->key_type == BR_KEYTYPE_RSA) {
        root.pkey.key.rsa.n = copyOf(key->key.rsa.n, key->key.rsa.nlen);
        root.pkey.key.rsa.e = copyOf(key->key.rsa.e, key->key.rsa.elen);
        if (!root.pkey.key.rsa.n || !root.pkey.key.rsa.e) return;
    } else if (!(root.pkey.key.ec.q = copyOf(key->key.ec.q, key->key.ec.qlen))) return;
    br_x509_trust_anchor *longer = realloc(roots, (rootCount + 1) * sizeof *roots);
    if (!longer) return;
    roots = longer;
    roots[rootCount++] = root;
}

static int valueOfDigit(char digit) {
    if (digit >= 'A' && digit <= 'Z') return digit - 'A';
    if (digit >= 'a' && digit <= 'z') return digit - 'a' + 26;
    if (digit >= '0' && digit <= '9') return digit - '0' + 52;
    return digit == '+' ? 62 : digit == '/' ? 63 : -1;
}

// A PEM file: certificates in base 64 between two lines that say so, and notes around them.
static void readRoots(void) {
    static const char begin[] = "-----BEGIN CERTIFICATE-----", end[] = "-----END CERTIFICATE-----";
    struct X51FileInformation information;
    int file = open(ROOTS_PATH, O_RDONLY | O_CLOEXEC);
    if (file < 0) return;
    char *text = x51DescriptorInformation(file, &information) < 0 ? NULL : malloc((size_t)information.size + 1);
    int length = text ? (int)read(file, text, information.size) : 0;
    close(file);
    if (length > 0) {
        text[length] = 0;
        for (char *from = text, *to; (from = strstr(from, begin)) && (to = strstr(from, end)); from = to) {
            uint32_t bits = 0;
            int bitCount = 0;
            uint8_t *certificate = (uint8_t *)from, *byte = certificate;    // shorter than its text, in whose place it goes
            for (from += sizeof begin - 1; from < to; from++) {
                int value = valueOfDigit(*from);
                if (value < 0) continue;
                bits = bits << 6 | (uint32_t)value;
                bitCount += 6;
                if (bitCount >= 8) { bitCount -= 8; *byte++ = (uint8_t)(bits >> bitCount); }
            }
            addRoot(certificate, (size_t)(byte - certificate));
        }
    }
    free(text);
}

void x51PrepareSecure(void) { if (!roots) readRoots(); }

// Whether now is before (-1), within (0) or after (1) the time a certificate is good for.
static int checkTime(void *context, uint32_t firstDay, uint32_t firstSecond, uint32_t lastDay, uint32_t lastSecond) {
    struct X51Clock clock;
    x51ReadClock(&clock);
    int64_t now = (int64_t)clock.wallSeconds + (int64_t)DAYS_BEFORE_1970 * DAY_SECONDS;
    if (now + CLOCK_ERROR < (int64_t)firstDay * DAY_SECONDS + firstSecond) return -1;
    return now - CLOCK_ERROR > (int64_t)lastDay * DAY_SECONDS + lastSecond;
}

// MARK: - The connection

static int errorFrom(int problem) {
    if (problem == BR_ERR_X509_EXPIRED) return -X51ErrorNotValidNow;
    if (problem == BR_ERR_X509_BAD_SERVER_NAME) return -X51ErrorOtherServer;
    if (problem >= BR_ERR_X509_OK && problem <= BR_ERR_X509_NOT_TRUSTED) return -X51ErrorNotTrusted;
    return -X51ErrorNotSecure;
}

static int waitFor(const X51Secure *secure, uint32_t wanted) {
    struct X51PollEntry entry = { secure->connection, wanted, 0 };
    int ready = x51Poll(&entry, 1, secure->patience);
    return ready > 0 ? 0 : ready ? ready : -X51ErrorTimedOut;
}

// Passes on what has to be sent, and takes what comes, until the engine is ready for `wanted`.
// 1; 0 once the connection has ended as it should; or an error.
static int runUntil(X51Secure *secure, unsigned wanted) {
    br_ssl_engine_context *engine = &secure->client.eng;
    for (;;) {
        unsigned state = br_ssl_engine_current_state(engine);
        if (state & BR_SSL_CLOSED) {
            int problem = br_ssl_engine_last_error(engine);
            return problem ? errorFrom(problem) : 0;
        }
        int isSending = (state & BR_SSL_SENDREC) != 0;
        if (!isSending && state & wanted) return 1;
        if (!isSending && !(state & BR_SSL_RECVREC)) return -X51ErrorNotSecure;
        size_t count;
        uint8_t *bytes = isSending ? br_ssl_engine_sendrec_buf(engine, &count) : br_ssl_engine_recvrec_buf(engine, &count);
        int status = waitFor(secure, isSending ? X51_POLL_WRITE : X51_POLL_READ);
        if (status < 0) return status;
        status = (int)x51Call(isSending ? X51CallWrite : X51CallRead, (uintptr_t)secure->connection, (uintptr_t)bytes, count, 0);
        if (status == -X51ErrorWouldBlock) continue;
        if (status <= 0) return status ? status : -X51ErrorConnectionLost;
        if (isSending) br_ssl_engine_sendrec_ack(engine, (size_t)status); else br_ssl_engine_recvrec_ack(engine, (size_t)status);
    }
}

// What BearSSL has for this processor. Only keys that are of no use to anybody who learns the
// server's own key later, and only ciphers that notice every change.
static void chooseMethods(X51Secure *secure) {
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
    };
    br_ssl_engine_context *engine = &secure->client.eng;
    br_x509_minimal_context *trust = &secure->trust;
    br_ssl_client_zero(&secure->client);
    br_ssl_engine_set_versions(engine, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(engine, suites, sizeof suites / sizeof suites[0]);
    br_ssl_engine_set_default_rsavrfy(engine);
    br_ssl_engine_set_default_ecdsa(engine);
    br_ssl_engine_set_default_chapol(engine);
    br_ssl_engine_set_default_aes_gcm(engine);
    br_ssl_engine_set_prf_sha256(engine, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(engine, &br_tls12_sha384_prf);
    br_x509_minimal_init(trust, &br_sha256_vtable, roots, rootCount);
    br_x509_minimal_set_rsa(trust, br_ssl_engine_get_rsavrfy(engine));
    br_x509_minimal_set_ecdsa(trust, br_ssl_engine_get_ec(engine), br_ssl_engine_get_ecdsa(engine));
    br_x509_minimal_set_time_callback(trust, NULL, checkTime);
    static const br_hash_class *const hashes[] = { &br_sha256_vtable, &br_sha384_vtable, &br_sha512_vtable };
    for (int index = 0; index < 3; index++) {
        br_ssl_engine_set_hash(engine, br_sha256_ID + index, hashes[index]);
        br_x509_minimal_set_hash(trust, br_sha256_ID + index, hashes[index]);
    }
    br_ssl_engine_set_x509(engine, &trust->vtable);
}

int x51StartSecure(int connection, const char *host, int patience, X51Secure **result) {
    uint8_t seed[SEED_BYTES];
    int random = (int)x51Call(X51CallOpen, (uintptr_t)"/dev/random", O_RDONLY | O_CLOEXEC, 0, 0);
    if (random < 0) return random;
    int status = (int)x51Call(X51CallRead, (uintptr_t)random, (uintptr_t)seed, sizeof seed, 0);
    close(random);
    if (status != sizeof seed) return -X51ErrorNotSecure;       // nothing would be secret
    x51PrepareSecure();
    X51Secure *secure = malloc(sizeof *secure);
    if (!secure) return -X51ErrorOutOfMemory;
    secure->connection = connection;
    secure->patience = patience;
    chooseMethods(secure);
    br_ssl_engine_set_buffer(&secure->client.eng, secure->buffer, sizeof secure->buffer, 1);
    br_ssl_engine_inject_entropy(&secure->client.eng, seed, sizeof seed);
    memset(seed, 0, sizeof seed);
    status = br_ssl_client_reset(&secure->client, host, 0) ? runUntil(secure, BR_SSL_SENDAPP) : errorFrom(br_ssl_engine_last_error(&secure->client.eng));
    if (status == 1) { *result = secure; return 0; }
    free(secure);
    return status ? status : -X51ErrorConnectionLost;
}

int x51ReadSecure(X51Secure *secure, void *memory, size_t capacity) {
    size_t count;
    int status = runUntil(secure, BR_SSL_RECVAPP);
    if (status <= 0) return status;
    const uint8_t *bytes = br_ssl_engine_recvapp_buf(&secure->client.eng, &count);
    if (count > capacity) count = capacity;
    memcpy(memory, bytes, count);
    br_ssl_engine_recvapp_ack(&secure->client.eng, count);
    return (int)count;
}

int x51WriteSecure(X51Secure *secure, const void *memory, size_t byteCount) {
    for (const uint8_t *from = memory; byteCount;) {
        size_t count;
        int status = runUntil(secure, BR_SSL_SENDAPP);
        if (status <= 0) return status ? status : -X51ErrorConnectionLost;
        uint8_t *bytes = br_ssl_engine_sendapp_buf(&secure->client.eng, &count);
        if (count > byteCount) count = byteCount;
        memcpy(bytes, from, count);
        br_ssl_engine_sendapp_ack(&secure->client.eng, count);
        br_ssl_engine_flush(&secure->client.eng, 0);
        from += count;
        byteCount -= count;
    }
    int status = runUntil(secure, BR_SSL_SENDAPP | BR_SSL_RECVAPP);     // on its way, all of it
    return status > 0 ? 0 : status ? status : -X51ErrorConnectionLost;
}

void x51EndSecure(X51Secure *secure) {
    if (!secure) return;
    memset(secure, 0, sizeof *secure);      // keys and all
    free(secure);
}
