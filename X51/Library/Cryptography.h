// What secure connections are made of. Only for the library itself.
#ifndef X51_CRYPTOGRAPHY_H
#define X51_CRYPTOGRAPHY_H
#include <stddef.h>
#include <stdint.h>

// SHA-256, and SHA-384 and SHA-512, which are one procedure (FIPS 180-4).
enum HashKind { Hash256, Hash384, Hash512 };
#define LONGEST_HASH 64
typedef struct {
    enum HashKind kind;
    union { uint32_t words[8]; uint64_t longs[8]; } state;
    uint8_t block[128];
    uint64_t byteCount;
} Hash;
size_t hashLength(enum HashKind kind);
void beginHash(Hash *hash, enum HashKind kind);
void addToHash(Hash *hash, const void *bytes, size_t count);
void finishHash(Hash *hash, uint8_t *result);       // the hash is used up; a copy of it goes on
void hashBytes(enum HashKind kind, const void *bytes, size_t count, uint8_t *result);

void authenticate(enum HashKind kind, const uint8_t *key, size_t keyLength, const void *bytes, size_t count, uint8_t *result);     // HMAC (RFC 2104)
// HKDF-Expand (RFC 5869); at most 255 times the hash's length.
void expandKey(enum HashKind kind, const uint8_t *key, const void *information, size_t informationLength, uint8_t *result, size_t resultLength);

int isSame(const uint8_t *left, const uint8_t *right, size_t count);    // takes as long whatever is in them

// ChaCha20 and Poly1305 (RFC 8439). The bytes are changed where they are; the tag is 16 bytes.
void seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *extra, size_t extraLength, uint8_t *bytes, size_t count, uint8_t tag[16]);
int unseal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *extra, size_t extraLength, uint8_t *bytes, size_t count, const uint8_t tag[16]);    // whether the tag is right; if not nothing is changed

void multiplyPoint(uint8_t result[32], const uint8_t secret[32], const uint8_t point[32]);     // X25519 (RFC 7748)
extern const uint8_t basePoint[32];

// Signatures, only to be checked: everything here is public. `hash` is that of what was signed.
int isSignedWithRSA(const uint8_t *modulus, size_t modulusLength, const uint8_t *exponent, size_t exponentLength, enum HashKind kind, const uint8_t *hash,
                    const uint8_t *signature, size_t signatureLength, int isPSS);   // PKCS #1 v1.5, or PSS with as much salt as the hash is long (RFC 8017)
// The point is 0x04, x, y; `size` 32 for P-256, 48 for P-384 (FIPS 186-4). r and s are big-endian numbers of any length.
int isSignedWithCurve(size_t size, const uint8_t *point, const uint8_t *hash, size_t hashLength, const uint8_t *r, size_t rLength, const uint8_t *s, size_t sLength);

#endif
