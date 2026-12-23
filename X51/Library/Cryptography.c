// Hashes, keys, ChaCha20-Poly1305 and X25519. What handles secrets takes no branch and no
// memory address from them.
#include <string.h>
#include "Cryptography.h"
#include "LongNumbers.h"

// MARK: - Hashes

static const uint64_t roundConstants[80] = { // the first halves of the first 64 are SHA-256's
    0x428A2F98D728AE22, 0x7137449123EF65CD, 0xB5C0FBCFEC4D3B2F, 0xE9B5DBA58189DBBC, 0x3956C25BF348B538, 0x59F111F1B605D019, 0x923F82A4AF194F9B, 0xAB1C5ED5DA6D8118,
    0xD807AA98A3030242, 0x12835B0145706FBE, 0x243185BE4EE4B28C, 0x550C7DC3D5FFB4E2, 0x72BE5D74F27B896F, 0x80DEB1FE3B1696B1, 0x9BDC06A725C71235, 0xC19BF174CF692694,
    0xE49B69C19EF14AD2, 0xEFBE4786384F25E3, 0x0FC19DC68B8CD5B5, 0x240CA1CC77AC9C65, 0x2DE92C6F592B0275, 0x4A7484AA6EA6E483, 0x5CB0A9DCBD41FBD4, 0x76F988DA831153B5,
    0x983E5152EE66DFAB, 0xA831C66D2DB43210, 0xB00327C898FB213F, 0xBF597FC7BEEF0EE4, 0xC6E00BF33DA88FC2, 0xD5A79147930AA725, 0x06CA6351E003826F, 0x142929670A0E6E70,
    0x27B70A8546D22FFC, 0x2E1B21385C26C926, 0x4D2C6DFC5AC42AED, 0x53380D139D95B3DF, 0x650A73548BAF63DE, 0x766A0ABB3C77B2A8, 0x81C2C92E47EDAEE6, 0x92722C851482353B,
    0xA2BFE8A14CF10364, 0xA81A664BBC423001, 0xC24B8B70D0F89791, 0xC76C51A30654BE30, 0xD192E819D6EF5218, 0xD69906245565A910, 0xF40E35855771202A, 0x106AA07032BBD1B8,
    0x19A4C116B8D2D0C8, 0x1E376C085141AB53, 0x2748774CDF8EEB99, 0x34B0BCB5E19B48A8, 0x391C0CB3C5C95A63, 0x4ED8AA4AE3418ACB, 0x5B9CCA4F7763E373, 0x682E6FF3D6B2B8A3,
    0x748F82EE5DEFB2FC, 0x78A5636F43172F60, 0x84C87814A1F0AB72, 0x8CC702081A6439EC, 0x90BEFFFA23631E28, 0xA4506CEBDE82BDE9, 0xBEF9A3F7B2C67915, 0xC67178F2E372532B,
    0xCA273ECEEA26619C, 0xD186B8C721C0C207, 0xEADA7DD6CDE0EB1E, 0xF57D4F7FEE6ED178, 0x06F067AA72176FBA, 0x0A637DC5A2C898A6, 0x113F9804BEF90DAE, 0x1B710B35131C471B,
    0x28DB77F523047D84, 0x32CAAB7B40C72493, 0x3C9EBE0A15C9BEBC, 0x431D67C49C100D4C, 0x4CC5D4BECB3E42B6, 0x597F299CFC657E2A, 0x5FCB6FAB3AD6FAEC, 0x6C44198C4A475817
};

static uint32_t load32(const uint8_t *bytes) { return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3]; }
static uint64_t load64(const uint8_t *bytes) { return (uint64_t)load32(bytes) << 32 | load32(bytes + 4); }
static void store32(uint8_t *bytes, uint32_t value) { for (int index = 0; index < 4; index++) bytes[index] = (uint8_t)(value >> (24 - 8 * index)); }
static uint32_t right32(uint32_t value, int count) { return value >> count | value << (32 - count); }
static uint64_t right64(uint64_t value, int count) { return value >> count | value << (64 - count); }

// One round. Instead of moving all eight along, the next round has them named one further.
#define PLACE(index) v[(index - round) & 7]
#define MIX(right, a, b, c, d, e, f, constant) \
    PLACE(7) += (right(PLACE(4), a) ^ right(PLACE(4), b) ^ right(PLACE(4), c)) + ((PLACE(4) & PLACE(5)) ^ (~PLACE(4) & PLACE(6))) + constant + w[index + round]; \
    PLACE(3) += PLACE(7); \
    PLACE(7) += (right(PLACE(0), d) ^ right(PLACE(0), e) ^ right(PLACE(0), f)) + ((PLACE(0) & PLACE(1)) ^ (PLACE(0) & PLACE(2)) ^ (PLACE(1) & PLACE(2)))

static void mix256(uint32_t state[8], const uint8_t *block) {
    uint32_t w[64], v[8];
    for (int index = 0; index < 16; index++) w[index] = load32(block + index * 4);
    for (int index = 16; index < 64; index++) {
        uint32_t early = w[index - 15], late = w[index - 2];
        w[index] = w[index - 16] + (right32(early, 7) ^ right32(early, 18) ^ early >> 3) + w[index - 7] + (right32(late, 17) ^ right32(late, 19) ^ late >> 10);
    }
    memcpy(v, state, sizeof v);
    for (int index = 0; index < 64; index += 8) {
        for (int round = 0; round < 8; round++) { MIX(right32, 6, 11, 25, 2, 13, 22, (uint32_t)(roundConstants[index + round] >> 32)); }
    }
    for (int index = 0; index < 8; index++) state[index] += v[index];
}

static void mix512(uint64_t state[8], const uint8_t *block) {
    uint64_t w[80], v[8];
    for (int index = 0; index < 16; index++) w[index] = load64(block + index * 8);
    for (int index = 16; index < 80; index++) {
        uint64_t early = w[index - 15], late = w[index - 2];
        w[index] = w[index - 16] + (right64(early, 1) ^ right64(early, 8) ^ early >> 7) + w[index - 7] + (right64(late, 19) ^ right64(late, 61) ^ late >> 6);
    }
    memcpy(v, state, sizeof v);
    for (int index = 0; index < 80; index += 8) {
        for (int round = 0; round < 8; round++) { MIX(right64, 14, 18, 41, 28, 34, 39, roundConstants[index + round]); }
    }
    for (int index = 0; index < 8; index++) state[index] += v[index];
}

size_t hashLength(enum HashKind kind) { return kind == Hash256 ? 32 : kind == Hash384 ? 48 : 64; }
static size_t blockLength(enum HashKind kind) { return kind == Hash256 ? 64 : 128; }

void beginHash(Hash *hash, enum HashKind kind) {
    static const uint32_t start256[8] = { 0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };
    static const uint64_t start384[8] = { 0xCBBB9D5DC1059ED8, 0x629A292A367CD507, 0x9159015A3070DD17, 0x152FECD8F70E5939, 0x67332667FFC00B31, 0x8EB44A8768581511, 0xDB0C2E0D64F98FA7, 0x47B5481DBEFA4FA4 };
    static const uint64_t start512[8] = { 0x6A09E667F3BCC908, 0xBB67AE8584CAA73B, 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1, 0x510E527FADE682D1, 0x9B05688C2B3E6C1F, 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179 };
    memset(hash, 0, sizeof *hash);
    hash->kind = kind;
    if (kind == Hash256) memcpy(hash->state.words, start256, sizeof start256);
    else memcpy(hash->state.longs, kind == Hash384 ? start384 : start512, sizeof start512);
}

static void mixBlock(Hash *hash, const uint8_t *block) { if (hash->kind == Hash256) mix256(hash->state.words, block); else mix512(hash->state.longs, block); }

void addToHash(Hash *hash, const void *memory, size_t count) {
    const uint8_t *bytes = memory;
    size_t whole = blockLength(hash->kind), filled = (size_t)(hash->byteCount % whole);
    hash->byteCount += count;
    while (count) {
        if (!filled && count >= whole) { mixBlock(hash, bytes); bytes += whole; count -= whole; continue; }
        size_t portion = whole - filled < count ? whole - filled : count;
        memcpy(hash->block + filled, bytes, portion);
        filled += portion;
        bytes += portion;
        count -= portion;
        if (filled == whole) { mixBlock(hash, hash->block); filled = 0; }
    }
}

void finishHash(Hash *hash, uint8_t *result) {
    uint64_t bitCount = hash->byteCount * 8;
    size_t whole = blockLength(hash->kind), filled = (size_t)(hash->byteCount % whole), lengthSize = whole / 8;
    hash->block[filled++] = 0x80;
    memset(hash->block + filled, 0, whole - filled);
    if (filled + lengthSize > whole) { mixBlock(hash, hash->block); memset(hash->block, 0, whole); }
    store32(hash->block + whole - 8, (uint32_t)(bitCount >> 32));
    store32(hash->block + whole - 4, (uint32_t)bitCount);
    mixBlock(hash, hash->block);
    for (size_t index = 0; index < hashLength(hash->kind); index += 4) {
        store32(result + index, hash->kind == Hash256 ? hash->state.words[index / 4] : (uint32_t)(hash->state.longs[index / 8] >> (index % 8 ? 0 : 32)));
    }
    memset(hash, 0, sizeof *hash);
}

void hashBytes(enum HashKind kind, const void *bytes, size_t count, uint8_t *result) {
    Hash hash;
    beginHash(&hash, kind);
    addToHash(&hash, bytes, count);
    finishHash(&hash, result);
}

// MARK: - Keys

typedef struct { Hash inner, outer; } Authentication;

static void beginAuthentication(Authentication *authentication, enum HashKind kind, const uint8_t *key, size_t keyLength) {
    uint8_t padded[128] = { 0 };
    size_t whole = blockLength(kind);
    if (keyLength > whole) hashBytes(kind, key, keyLength, padded); else memcpy(padded, key, keyLength);
    for (size_t index = 0; index < whole; index++) padded[index] ^= 0x36;
    beginHash(&authentication->inner, kind);
    addToHash(&authentication->inner, padded, whole);
    for (size_t index = 0; index < whole; index++) padded[index] ^= 0x36 ^ 0x5C;
    beginHash(&authentication->outer, kind);
    addToHash(&authentication->outer, padded, whole);
}

static void finishAuthentication(Authentication *authentication, uint8_t *result) {
    uint8_t inner[LONGEST_HASH];
    size_t length = hashLength(authentication->inner.kind);
    finishHash(&authentication->inner, inner);
    addToHash(&authentication->outer, inner, length);
    finishHash(&authentication->outer, result);
}

void authenticate(enum HashKind kind, const uint8_t *key, size_t keyLength, const void *bytes, size_t count, uint8_t *result) {
    Authentication authentication;
    beginAuthentication(&authentication, kind, key, keyLength);
    addToHash(&authentication.inner, bytes, count);
    finishAuthentication(&authentication, result);
}

void expandKey(enum HashKind kind, const uint8_t *key, const void *information, size_t informationLength, uint8_t *result, size_t resultLength) {
    uint8_t part[LONGEST_HASH];
    size_t length = hashLength(kind);
    for (uint8_t number = 1; resultLength; number++) {
        Authentication authentication;
        beginAuthentication(&authentication, kind, key, length);
        if (number > 1) addToHash(&authentication.inner, part, length);
        addToHash(&authentication.inner, information, informationLength);
        addToHash(&authentication.inner, &number, 1);
        finishAuthentication(&authentication, part);
        size_t portion = resultLength < length ? resultLength : length;
        memcpy(result, part, portion);
        result += portion;
        resultLength -= portion;
    }
}

int isSame(const uint8_t *left, const uint8_t *right, size_t count) {
    uint8_t differences = 0;
    while (count--) differences |= *left++ ^ *right++;
    return !differences;
}

// MARK: - ChaCha20 and Poly1305: numbers are little-endian here

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define LITTLE(value) __builtin_bswap32(value)
#else
#define LITTLE(value) (value)
#endif
typedef struct { uint32_t value; } __attribute__((packed)) AnyWord;     // at any address
static inline uint32_t loadLittle(const uint8_t *bytes) { return LITTLE(((const AnyWord *)bytes)->value); }
static inline void storeLittle(uint8_t *bytes, uint32_t value) { ((AnyWord *)bytes)->value = LITTLE(value); }

#define TURN(value, count) (value = value << count | value >> (32 - count))
#define QUARTER(a, b, c, d) a += b; d ^= a; TURN(d, 16); c += d; b ^= c; TURN(b, 12); a += b; d ^= a; TURN(d, 8); c += d; b ^= c; TURN(b, 7)

static void prepareCipher(uint32_t state[16], const uint8_t key[32], const uint8_t nonce[12]) {
    state[0] = 0x61707865; state[1] = 0x3320646E; state[2] = 0x79622D32; state[3] = 0x6B206574;
    for (int index = 0; index < 8; index++) state[4 + index] = loadLittle(key + index * 4);
    state[12] = 0;
    for (int index = 0; index < 3; index++) state[13 + index] = loadLittle(nonce + index * 4);
}

// XORs the next 64 bytes of the cipher over `bytes`.
static void applyBlock(uint32_t state[16], uint8_t bytes[64]) {
    uint32_t x[16];
    memcpy(x, state, sizeof x);
    for (int round = 0; round < 10; round++) {
        QUARTER(x[0], x[4], x[8], x[12]); QUARTER(x[1], x[5], x[9], x[13]); QUARTER(x[2], x[6], x[10], x[14]); QUARTER(x[3], x[7], x[11], x[15]);
        QUARTER(x[0], x[5], x[10], x[15]); QUARTER(x[1], x[6], x[11], x[12]); QUARTER(x[2], x[7], x[8], x[13]); QUARTER(x[3], x[4], x[9], x[14]);
    }
    for (int index = 0; index < 16; index++) storeLittle(bytes + index * 4, loadLittle(bytes + index * 4) ^ (x[index] + state[index]));
    state[12]++;
}

static void applyCipher(uint32_t state[16], uint8_t *bytes, size_t count) {
    uint8_t last[64];
    for (; count >= 64; bytes += 64, count -= 64) applyBlock(state, bytes);
    if (!count) return;
    memcpy(last, bytes, count);
    applyBlock(state, last);
    memcpy(bytes, last, count);
}

typedef struct { uint32_t r[5], h[5], pad[4]; } Tag;       // five pieces of 26 bits

static void beginTag(Tag *tag, const uint8_t key[32]) {
    uint32_t t0 = loadLittle(key), t1 = loadLittle(key + 4), t2 = loadLittle(key + 8), t3 = loadLittle(key + 12);
    memset(tag, 0, sizeof *tag);
    tag->r[0] = t0 & 0x3FFFFFF;
    tag->r[1] = (t0 >> 26 | t1 << 6) & 0x3FFFF03;
    tag->r[2] = (t1 >> 20 | t2 << 12) & 0x3FFC0FF;
    tag->r[3] = (t2 >> 14 | t3 << 18) & 0x3F03FFF;
    tag->r[4] = t3 >> 8 & 0x00FFFFF;
    for (int index = 0; index < 4; index++) tag->pad[index] = loadLittle(key + 16 + index * 4);
}

// What is no whole number of 16 bytes is filled up with zeros, as RFC 8439 wants it here.
static void addToTag(Tag *tag, const uint8_t *bytes, size_t count) {
    uint32_t *h = tag->h;
    const uint32_t *r = tag->r;
    while (count) {
        uint8_t last[16] = { 0 };
        const uint8_t *block = bytes;
        size_t portion = count < 16 ? count : 16;
        if (portion < 16) { memcpy(last, bytes, portion); block = last; }
        uint32_t t0 = loadLittle(block), t1 = loadLittle(block + 4), t2 = loadLittle(block + 8), t3 = loadLittle(block + 12);
        h[0] += t0 & 0x3FFFFFF;
        h[1] += (t0 >> 26 | t1 << 6) & 0x3FFFFFF;
        h[2] += (t1 >> 20 | t2 << 12) & 0x3FFFFFF;
        h[3] += (t2 >> 14 | t3 << 18) & 0x3FFFFFF;
        h[4] += t3 >> 8 | 1u << 24;
        uint64_t d[5], carry = 0;
        uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4], s1 = 5 * r[1], s2 = 5 * r[2], s3 = 5 * r[3], s4 = 5 * r[4];
        d[0] = (uint64_t)h0 * r[0] + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        d[1] = (uint64_t)h0 * r[1] + (uint64_t)h1 * r[0] + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        d[2] = (uint64_t)h0 * r[2] + (uint64_t)h1 * r[1] + (uint64_t)h2 * r[0] + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        d[3] = (uint64_t)h0 * r[3] + (uint64_t)h1 * r[2] + (uint64_t)h2 * r[1] + (uint64_t)h3 * r[0] + (uint64_t)h4 * s4;
        d[4] = (uint64_t)h0 * r[4] + (uint64_t)h1 * r[3] + (uint64_t)h2 * r[2] + (uint64_t)h3 * r[1] + (uint64_t)h4 * r[0];
        for (int index = 0; index < 5; index++) {
            d[index] += carry;
            h[index] = (uint32_t)d[index] & 0x3FFFFFF;
            carry = d[index] >> 26;
        }
        h[0] += (uint32_t)carry * 5;
        h[1] += h[0] >> 26;
        h[0] &= 0x3FFFFFF;
        bytes += portion;
        count -= portion;
    }
}

static void finishTag(Tag *tag, uint8_t result[16]) {
    uint32_t *h = tag->h, g[5], carry = 0;
    for (int round = 0; round < 2; round++) for (int index = 0; index < 5; index++) {
        h[index] += carry;
        carry = h[index] >> 26;
        h[index] &= 0x3FFFFFF;
        if (index == 4) { h[0] += carry * 5; carry = 0; }
    }
    // h, or h - (2^130 - 5) if that is not negative.
    carry = 5;
    for (int index = 0; index < 5; index++) {
        g[index] = h[index] + carry;
        carry = g[index] >> 26;
        g[index] &= 0x3FFFFFF;
    }
    uint32_t takesG = 0 - carry;
    for (int index = 0; index < 5; index++) h[index] = (h[index] & ~takesG) | (g[index] & takesG);
    const uint32_t words[4] = { h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8 };
    uint64_t sum = 0;
    for (int index = 0; index < 4; index++) {
        sum += (uint64_t)words[index] + tag->pad[index];
        storeLittle(result + index * 4, (uint32_t)sum);
        sum >>= 32;
    }
}

static void computeTag(uint32_t state[16], const uint8_t *extra, size_t extraLength, const uint8_t *bytes, size_t count, uint8_t result[16]) {
    uint8_t block[64] = { 0 }, lengths[16] = { 0 };
    Tag tag;
    applyBlock(state, block);      // the first block is the tag's key; the text begins with the second
    beginTag(&tag, block);
    addToTag(&tag, extra, extraLength);
    addToTag(&tag, bytes, count);
    storeLittle(lengths, (uint32_t)extraLength);
    storeLittle(lengths + 8, (uint32_t)count);
    addToTag(&tag, lengths, 16);
    finishTag(&tag, result);
}

void seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *extra, size_t extraLength, uint8_t *bytes, size_t count, uint8_t tag[16]) {
    uint32_t state[16];
    prepareCipher(state, key, nonce);
    state[12] = 1;
    applyCipher(state, bytes, count);
    state[12] = 0;
    computeTag(state, extra, extraLength, bytes, count, tag);
}

int unseal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *extra, size_t extraLength, uint8_t *bytes, size_t count, const uint8_t tag[16]) {
    uint32_t state[16];
    uint8_t wanted[16];
    prepareCipher(state, key, nonce);
    computeTag(state, extra, extraLength, bytes, count, wanted);
    if (!isSame(wanted, tag, 16)) return 0;
    applyCipher(state, bytes, count);
    return 1;
}

// MARK: - X25519: numbers modulo 2^255 - 19. They may be anything below 2^256, of which twice the prime is 38 less.

typedef struct { uint32_t v[8]; } Element;
const uint8_t basePoint[32] = { 9 };

// Adds what went over the top, which counts 38. That can go over again, but only once and by little.
static void addOver(Element *result, uint32_t over) {
    for (int round = 0; round < 2; round++) {
        uint64_t sum = (uint64_t)over * 38;
        for (int index = 0; index < 8; index++) { sum += result->v[index]; result->v[index] = (uint32_t)sum; sum >>= 32; }
        over = (uint32_t)sum;
    }
}

static void addElements(Element *result, const Element *a, const Element *b) {
    uint64_t sum = 0;
    for (int index = 0; index < 8; index++) { sum += (uint64_t)a->v[index] + b->v[index]; result->v[index] = (uint32_t)sum; sum >>= 32; }
    addOver(result, (uint32_t)sum);
}

static void subtractElements(Element *result, const Element *a, const Element *b) {
    int64_t sum = 0;
    for (int index = 0; index < 8; index++) { sum += (int64_t)a->v[index] - b->v[index]; result->v[index] = (uint32_t)sum; sum >>= 32; }
    for (int round = 0; round < 2; round++) {
        sum *= 38;
        for (int index = 0; index < 8; index++) { sum += result->v[index]; result->v[index] = (uint32_t)sum; sum >>= 32; }
    }
}

static void foldProduct(Element *result, const uint32_t product[16]) {
    uint64_t sum = 0;
    #pragma clang loop unroll(full)
    for (int index = 0; index < 8; index++) { sum += (uint64_t)product[index + 8] * 38 + product[index]; result->v[index] = (uint32_t)sum; sum >>= 32; }
    addOver(result, (uint32_t)sum);
}

static void multiplyElements(Element *result, const Element *a, const Element *b) {
    uint32_t product[16];
    multiplyWords8(product, a->v, b->v);
    foldProduct(result, product);
}

static void squareElement(Element *result, const Element *a, int times) {
    uint32_t product[16];
    *result = *a;
    while (times--) { squareWords8(product, result->v); foldProduct(result, product); }
}

static void multiplySmall(Element *result, const Element *a, uint32_t factor) {
    uint64_t sum = 0;
    for (int index = 0; index < 8; index++) { sum += (uint64_t)a->v[index] * factor; result->v[index] = (uint32_t)sum; sum >>= 32; }
    addOver(result, (uint32_t)sum);
}

static void swapElements(Element *a, Element *b, uint32_t isSwapped) {
    for (int index = 0; index < 8; index++) {
        uint32_t difference = (a->v[index] ^ b->v[index]) & (0 - isSwapped);
        a->v[index] ^= difference;
        b->v[index] ^= difference;
    }
}

static void storeElement(uint8_t bytes[32], const Element *element) {
    Element h = *element;
    // The topmost bit counts 19. After that it is the prime at the most a little over, which adding 19 shows.
    for (int round = 0; round < 2; round++) {
        uint64_t sum = (uint64_t)(h.v[7] >> 31) * 19;
        h.v[7] &= 0x7FFFFFFF;
        for (int index = 0; index < 8; index++) { sum += h.v[index]; h.v[index] = (uint32_t)sum; sum >>= 32; }
    }
    Element less;
    uint64_t sum = 19;
    for (int index = 0; index < 8; index++) { sum += h.v[index]; less.v[index] = (uint32_t)sum; sum >>= 32; }
    uint32_t takesLess = 0 - (less.v[7] >> 31);
    less.v[7] &= 0x7FFFFFFF;
    for (int index = 0; index < 8; index++) storeLittle(bytes + index * 4, (h.v[index] & ~takesLess) | (less.v[index] & takesLess));
}

// To the power of 2^255 - 21, which is one divided by it: 2^250 - 1 is made of ever longer rows of ones.
static void invertElement(Element *result, const Element *a) {
    Element a2, a9, a11, ones5, ones10, ones20, ones40, ones50, ones100, t;
    squareElement(&a2, a, 1);
    squareElement(&t, &a2, 2);
    multiplyElements(&a9, &t, a);
    multiplyElements(&a11, &a9, &a2);
    squareElement(&t, &a11, 1);
    multiplyElements(&ones5, &t, &a9);
    squareElement(&t, &ones5, 5); multiplyElements(&ones10, &t, &ones5);
    squareElement(&t, &ones10, 10); multiplyElements(&ones20, &t, &ones10);
    squareElement(&t, &ones20, 20); multiplyElements(&ones40, &t, &ones20);
    squareElement(&t, &ones40, 10); multiplyElements(&ones50, &t, &ones10);
    squareElement(&t, &ones50, 50); multiplyElements(&ones100, &t, &ones50);
    squareElement(&t, &ones100, 100); multiplyElements(&t, &t, &ones100);
    squareElement(&t, &t, 50); multiplyElements(&t, &t, &ones50);
    squareElement(&t, &t, 5);
    multiplyElements(result, &t, &a11);
}

void multiplyPoint(uint8_t result[32], const uint8_t secret[32], const uint8_t point[32]) {
    static const Element zero = { { 0 } }, one = { { 1 } };
    uint8_t scalar[32];
    Element x1, x2 = one, z2 = zero, x3, z3 = one, a, b, aa, bb, e, c, d;
    uint32_t isSwapped = 0;
    memcpy(scalar, secret, 32);
    scalar[0] &= 248;
    scalar[31] = (scalar[31] & 127) | 64;
    for (int index = 0; index < 8; index++) x1.v[index] = loadLittle(point + index * 4);
    x1.v[7] &= 0x7FFFFFFF;          // the topmost bit is left out
    x3 = x1;
    for (int bit = 254; bit >= 0; bit--) {
        uint32_t isSet = scalar[bit / 8] >> bit % 8 & 1;
        swapElements(&x2, &x3, isSwapped ^ isSet);
        swapElements(&z2, &z3, isSwapped ^ isSet);
        isSwapped = isSet;
        addElements(&a, &x2, &z2);
        subtractElements(&b, &x2, &z2);
        addElements(&c, &x3, &z3);
        subtractElements(&d, &x3, &z3);
        multiplyElements(&d, &d, &a);
        multiplyElements(&c, &c, &b);
        squareElement(&aa, &a, 1);
        squareElement(&bb, &b, 1);
        addElements(&x3, &d, &c);
        subtractElements(&z3, &d, &c);
        squareElement(&x3, &x3, 1);
        squareElement(&z3, &z3, 1);
        multiplyElements(&z3, &z3, &x1);
        multiplyElements(&x2, &aa, &bb);
        subtractElements(&e, &aa, &bb);
        multiplySmall(&z2, &e, 121665);
        addElements(&z2, &z2, &aa);
        multiplyElements(&z2, &z2, &e);
    }
    swapElements(&x2, &x3, isSwapped);
    swapElements(&z2, &z3, isSwapped);
    invertElement(&z2, &z2);
    multiplyElements(&x2, &x2, &z2);
    storeElement(result, &x2);
    memset(scalar, 0, sizeof scalar);
}
