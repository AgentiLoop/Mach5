// Checking signatures: RSA, and ECDSA on the curves P-256 and P-384. Nothing here is secret, so
// it may take as long as the numbers make it.
#include <string.h>
#include "Cryptography.h"

// MARK: - Large numbers, words of 32 bits, the lowest first

#define MOST_WORDS 128      // 4096 bits
typedef struct { int count; uint32_t words[MOST_WORDS], inverse, square[MOST_WORDS]; } Modulus;    // odd; -1/words[0] modulo 2^32; R^2 modulo it, R being 2^(32 count)

static int readNumber(uint32_t *words, int count, const uint8_t *bytes, size_t length) { // whether it fits
    while (length && !*bytes) { bytes++; length--; }
    if (length > (size_t)count * 4) return 0;
    memset(words, 0, (size_t)count * 4);
    for (size_t index = 0; index < length; index++) words[index / 4] |= (uint32_t)bytes[length - 1 - index] << 8 * (index % 4);
    return 1;
}

static void writeNumber(uint8_t *bytes, size_t length, const uint32_t *words) { for (size_t index = 0; index < length; index++) bytes[length - 1 - index] = (uint8_t)(words[index / 4] >> 8 * (index % 4)); }

static int compareNumbers(const uint32_t *a, const uint32_t *b, int count) {
    while (count--) if (a[count] != b[count]) return a[count] < b[count] ? -1 : 1;
    return 0;
}

static int isZero(const uint32_t *a, int count) { while (count--) if (a[count]) return 0; return 1; }

static uint32_t addNumbers(uint32_t *result, const uint32_t *a, const uint32_t *b, int count) {
    uint64_t sum = 0;
    for (int index = 0; index < count; index++) { sum += (uint64_t)a[index] + b[index]; result[index] = (uint32_t)sum; sum >>= 32; }
    return (uint32_t)sum;
}

static uint32_t subtractNumbers(uint32_t *result, const uint32_t *a, const uint32_t *b, int count) {
    uint64_t borrow = 0;
    for (int index = 0; index < count; index++) { uint64_t difference = (uint64_t)a[index] - b[index] - borrow; result[index] = (uint32_t)difference; borrow = difference >> 63; }
    return (uint32_t)borrow;
}

static void addModulo(uint32_t *result, const uint32_t *a, const uint32_t *b, const Modulus *m) { if (addNumbers(result, a, b, m->count) || compareNumbers(result, m->words, m->count) >= 0) subtractNumbers(result, result, m->words, m->count); }
static void subtractModulo(uint32_t *result, const uint32_t *a, const uint32_t *b, const Modulus *m) { if (subtractNumbers(result, a, b, m->count)) addNumbers(result, result, m->words, m->count); }

// a times b divided by R (Montgomery's way): numbers are kept multiplied by R.
static void multiplyModulo(uint32_t *result, const uint32_t *a, const uint32_t *b, const Modulus *m) {
    uint32_t t[MOST_WORDS + 2] = { 0 };
    int count = m->count;
    for (int i = 0; i < count; i++) {
        uint64_t sum = 0;
        for (int j = 0; j < count; j++) { sum += (uint64_t)a[j] * b[i] + t[j]; t[j] = (uint32_t)sum; sum >>= 32; }
        sum += t[count];
        t[count] = (uint32_t)sum;
        t[count + 1] = (uint32_t)(sum >> 32);
        uint32_t factor = t[0] * m->inverse;
        sum = ((uint64_t)factor * m->words[0] + t[0]) >> 32;
        for (int j = 1; j < count; j++) { sum += (uint64_t)factor * m->words[j] + t[j]; t[j - 1] = (uint32_t)sum; sum >>= 32; }
        sum += t[count];
        t[count - 1] = (uint32_t)sum;
        t[count] = t[count + 1] + (uint32_t)(sum >> 32);
    }
    if (t[count] || compareNumbers(t, m->words, count) >= 0) subtractNumbers(t, t, m->words, count);
    memcpy(result, t, (size_t)count * 4);
}

static int prepareModulus(Modulus *m, const uint8_t *bytes, size_t length) {
    while (length && !*bytes) { bytes++; length--; }
    m->count = (int)((length + 3) / 4);
    if (!length || m->count > MOST_WORDS || !(bytes[length - 1] & 1) || (length == 1 && *bytes == 1)) return 0;
    readNumber(m->words, m->count, bytes, length);
    uint32_t inverse = 1;
    for (int round = 0; round < 5; round++) inverse *= 2 - m->words[0] * inverse;
    m->inverse = 0 - inverse;
    // 1 doubled 64 * count times, taking the modulus away whenever it fits.
    memset(m->square, 0, sizeof m->square);
    m->square[0] = 1;
    for (int bit = 0; bit < 64 * m->count; bit++) addModulo(m->square, m->square, m->square, m);
    return 1;
}

static void enter(uint32_t *result, const uint32_t *a, const Modulus *m) { multiplyModulo(result, a, m->square, m); }
static void leave(uint32_t *result, const uint32_t *a, const Modulus *m) {
    uint32_t one[MOST_WORDS] = { 1 };
    multiplyModulo(result, a, one, m);
}

// To the power of a number of `bitCount` bits; both numbers in Montgomery's form.
static void raiseModulo(uint32_t *result, const uint32_t *a, const uint32_t *exponent, int bitCount, const Modulus *m) {
    uint32_t base[MOST_WORDS], one[MOST_WORDS] = { 1 }, power[MOST_WORDS];
    memcpy(base, a, (size_t)m->count * 4);
    enter(power, one, m);
    for (int bit = bitCount - 1; bit >= 0; bit--) {
        multiplyModulo(power, power, power, m);
        if (exponent[bit / 32] >> bit % 32 & 1) multiplyModulo(power, power, base, m);
    }
    memcpy(result, power, (size_t)m->count * 4);
}

// MARK: - RSA

static int isPaddedOldWay(const uint8_t *message, size_t length, enum HashKind kind, const uint8_t *hash) {
    static const uint8_t names[3][19] = { // which hash it is, in the encoding certificates have
        { 0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 },
        { 0x30, 0x41, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30 },
        { 0x30, 0x51, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40 }
    };
    size_t size = hashLength(kind), end = length - size - sizeof names[0];
    if (length < size + sizeof names[0] + 11 || message[0] != 0 || message[1] != 1 || message[end - 1] != 0) return 0;
    for (size_t index = 2; index < end - 1; index++) if (message[index] != 0xFF) return 0;
    return memcmp(message + end, names[kind], sizeof names[0]) == 0 && memcmp(message + end + sizeof names[0], hash, size) == 0;
}

static int isPaddedWithSalt(uint8_t *message, size_t length, size_t bitCount, enum HashKind kind, const uint8_t *hash) {
    size_t size = hashLength(kind);
    if (bitCount % 8 == 1) { if (*message) return 0; message++; length--; }     // there is one bit less than the modulus has
    if (length < 2 * size + 2 || message[length - 1] != 0xBC) return 0;
    size_t maskLength = length - size - 1;
    const uint8_t *inner = message + maskLength;
    uint8_t unusedBits = (uint8_t)(0xFF00 >> (8 * length - (bitCount - 1)));      // at the top
    if (message[0] & unusedBits) return 0;
    for (uint32_t number = 0, place = 0; place < maskLength; number++) {
        uint8_t mask[LONGEST_HASH], numberBytes[4] = { (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number };
        Hash generator;
        beginHash(&generator, kind);
        addToHash(&generator, inner, size);
        addToHash(&generator, numberBytes, 4);
        finishHash(&generator, mask);
        for (size_t index = 0; index < size && place < maskLength; index++) message[place++] ^= mask[index];
    }
    message[0] &= (uint8_t)~unusedBits;
    size_t saltStart = maskLength - size;
    for (size_t index = 0; index < saltStart - 1; index++) if (message[index]) return 0;
    if (message[saltStart - 1] != 1) return 0;
    static const uint8_t zeros[8];
    uint8_t wanted[LONGEST_HASH];
    Hash whole;
    beginHash(&whole, kind);
    addToHash(&whole, zeros, sizeof zeros);
    addToHash(&whole, hash, size);
    addToHash(&whole, message + saltStart, size);
    finishHash(&whole, wanted);
    return memcmp(wanted, inner, size) == 0;
}

int isSignedWithRSA(const uint8_t *modulus, size_t modulusLength, const uint8_t *exponent, size_t exponentLength, enum HashKind kind, const uint8_t *hash,
                    const uint8_t *signature, size_t signatureLength, int isPSS) {
    static Modulus m;
    uint32_t number[MOST_WORDS], power[2];
    uint8_t message[MOST_WORDS * 4];
    while (modulusLength && !*modulus) { modulus++; modulusLength--; }
    if (modulusLength < 256 || signatureLength != modulusLength || !prepareModulus(&m, modulus, modulusLength)) return 0;      // under 2048 bits it proves nothing
    if (!readNumber(power, 2, exponent, exponentLength) || !(power[0] & 1) || (power[0] == 1 && !power[1])) return 0;
    if (!readNumber(number, m.count, signature, signatureLength) || compareNumbers(number, m.words, m.count) >= 0) return 0;
    enter(number, number, &m);
    raiseModulo(number, number, power, 64, &m);
    leave(number, number, &m);
    writeNumber(message, modulusLength, number);
    size_t bitCount = modulusLength * 8;
    for (uint8_t top = modulus[0]; !(top & 0x80); top = (uint8_t)(top << 1)) bitCount--;
    return isPSS ? isPaddedWithSalt(message, modulusLength, bitCount, kind, hash) : isPaddedOldWay(message, modulusLength, kind, hash);
}

// MARK: - Curves: y^2 = x^3 - 3x + b

#define CURVE_WORDS 12
typedef struct { uint8_t p[48], n[48], b[48], x[48], y[48]; } CurveNumbers;     // as many bytes as the curve's size
typedef struct { uint32_t x[CURVE_WORDS], y[CURVE_WORDS], z[CURVE_WORDS]; } Point;      // x/z^2, y/z^3; z = 0: the point at infinity

static const CurveNumbers curve256 = {
    { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
    { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xBC, 0xE6, 0xFA, 0xAD, 0xA7, 0x17, 0x9E, 0x84, 0xF3, 0xB9, 0xCA, 0xC2, 0xFC, 0x63, 0x25, 0x51 },
    { 0x5A, 0xC6, 0x35, 0xD8, 0xAA, 0x3A, 0x93, 0xE7, 0xB3, 0xEB, 0xBD, 0x55, 0x76, 0x98, 0x86, 0xBC, 0x65, 0x1D, 0x06, 0xB0, 0xCC, 0x53, 0xB0, 0xF6, 0x3B, 0xCE, 0x3C, 0x3E, 0x27, 0xD2, 0x60, 0x4B },
    { 0x6B, 0x17, 0xD1, 0xF2, 0xE1, 0x2C, 0x42, 0x47, 0xF8, 0xBC, 0xE6, 0xE5, 0x63, 0xA4, 0x40, 0xF2, 0x77, 0x03, 0x7D, 0x81, 0x2D, 0xEB, 0x33, 0xA0, 0xF4, 0xA1, 0x39, 0x45, 0xD8, 0x98, 0xC2, 0x96 },
    { 0x4F, 0xE3, 0x42, 0xE2, 0xFE, 0x1A, 0x7F, 0x9B, 0x8E, 0xE7, 0xEB, 0x4A, 0x7C, 0x0F, 0x9E, 0x16, 0x2B, 0xCE, 0x33, 0x57, 0x6B, 0x31, 0x5E, 0xCE, 0xCB, 0xB6, 0x40, 0x68, 0x37, 0xBF, 0x51, 0xF5 }
};
static const CurveNumbers curve384 = {
    { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
      0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF },
    { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
      0xC7, 0x63, 0x4D, 0x81, 0xF4, 0x37, 0x2D, 0xDF, 0x58, 0x1A, 0x0D, 0xB2, 0x48, 0xB0, 0xA7, 0x7A, 0xEC, 0xEC, 0x19, 0x6A, 0xCC, 0xC5, 0x29, 0x73 },
    { 0xB3, 0x31, 0x2F, 0xA7, 0xE2, 0x3E, 0xE7, 0xE4, 0x98, 0x8E, 0x05, 0x6B, 0xE3, 0xF8, 0x2D, 0x19, 0x18, 0x1D, 0x9C, 0x6E, 0xFE, 0x81, 0x41, 0x12,
      0x03, 0x14, 0x08, 0x8F, 0x50, 0x13, 0x87, 0x5A, 0xC6, 0x56, 0x39, 0x8D, 0x8A, 0x2E, 0xD1, 0x9D, 0x2A, 0x85, 0xC8, 0xED, 0xD3, 0xEC, 0x2A, 0xEF },
    { 0xAA, 0x87, 0xCA, 0x22, 0xBE, 0x8B, 0x05, 0x37, 0x8E, 0xB1, 0xC7, 0x1E, 0xF3, 0x20, 0xAD, 0x74, 0x6E, 0x1D, 0x3B, 0x62, 0x8B, 0xA7, 0x9B, 0x98,
      0x59, 0xF7, 0x41, 0xE0, 0x82, 0x54, 0x2A, 0x38, 0x55, 0x02, 0xF2, 0x5D, 0xBF, 0x55, 0x29, 0x6C, 0x3A, 0x54, 0x5E, 0x38, 0x72, 0x76, 0x0A, 0xB7 },
    { 0x36, 0x17, 0xDE, 0x4A, 0x96, 0x26, 0x2C, 0x6F, 0x5D, 0x9E, 0x98, 0xBF, 0x92, 0x92, 0xDC, 0x29, 0xF8, 0xF4, 0x1D, 0xBD, 0x28, 0x9A, 0x14, 0x7C,
      0xE9, 0xDA, 0x31, 0x13, 0xB5, 0xF0, 0xB8, 0xC0, 0x0A, 0x60, 0xB1, 0xCE, 0x1D, 0x7E, 0x81, 0x9D, 0x7A, 0x43, 0x1D, 0x7C, 0x90, 0xEA, 0x0E, 0x5F }
};

static void doublePoint(Point *result, const Point *a, const Modulus *m) {
    uint32_t delta[CURVE_WORDS], gamma[CURVE_WORDS], beta[CURVE_WORDS], alpha[CURVE_WORDS], t[CURVE_WORDS], u[CURVE_WORDS];
    if (isZero(a->z, m->count)) { *result = *a; return; }
    multiplyModulo(delta, a->z, a->z, m);
    multiplyModulo(gamma, a->y, a->y, m);
    multiplyModulo(beta, a->x, gamma, m);
    subtractModulo(t, a->x, delta, m);
    addModulo(u, a->x, delta, m);
    multiplyModulo(t, t, u, m);
    addModulo(alpha, t, t, m);
    addModulo(alpha, alpha, t, m);              // 3 (x - z^2) (x + z^2)
    addModulo(t, a->y, a->z, m);
    multiplyModulo(t, t, t, m);
    subtractModulo(t, t, gamma, m);
    subtractModulo(result->z, t, delta, m);     // 2 y z
    addModulo(beta, beta, beta, m);
    addModulo(beta, beta, beta, m);             // 4 x y^2
    multiplyModulo(t, alpha, alpha, m);
    subtractModulo(t, t, beta, m);
    subtractModulo(result->x, t, beta, m);
    subtractModulo(t, beta, result->x, m);
    multiplyModulo(t, alpha, t, m);
    multiplyModulo(u, gamma, gamma, m);
    for (int round = 0; round < 3; round++) addModulo(u, u, u, m);
    subtractModulo(result->y, t, u, m);
}

static void addPoints(Point *result, const Point *a, const Point *b, const Modulus *m) {
    uint32_t za[CURVE_WORDS], zb[CURVE_WORDS], u1[CURVE_WORDS], u2[CURVE_WORDS], s1[CURVE_WORDS], s2[CURVE_WORDS], h[CURVE_WORDS], r[CURVE_WORDS], hh[CURVE_WORDS], hhh[CURVE_WORDS], t[CURVE_WORDS];
    if (isZero(a->z, m->count)) { *result = *b; return; }
    if (isZero(b->z, m->count)) { *result = *a; return; }
    multiplyModulo(za, a->z, a->z, m);
    multiplyModulo(zb, b->z, b->z, m);
    multiplyModulo(u1, a->x, zb, m);
    multiplyModulo(u2, b->x, za, m);
    multiplyModulo(s1, a->y, zb, m);
    multiplyModulo(s1, s1, b->z, m);
    multiplyModulo(s2, b->y, za, m);
    multiplyModulo(s2, s2, a->z, m);
    subtractModulo(h, u2, u1, m);
    subtractModulo(r, s2, s1, m);
    if (isZero(h, m->count)) {
        if (isZero(r, m->count)) doublePoint(result, a, m); else memset(result, 0, sizeof *result);
        return;
    }
    multiplyModulo(hh, h, h, m);
    multiplyModulo(hhh, hh, h, m);
    multiplyModulo(u1, u1, hh, m);
    multiplyModulo(s1, s1, hhh, m);
    multiplyModulo(t, a->z, b->z, m);
    multiplyModulo(result->z, t, h, m);
    multiplyModulo(t, r, r, m);
    subtractModulo(t, t, hhh, m);
    subtractModulo(t, t, u1, m);
    subtractModulo(result->x, t, u1, m);
    subtractModulo(t, u1, result->x, m);
    multiplyModulo(t, r, t, m);
    subtractModulo(result->y, t, s1, m);
}

// One divided by it, as its power of the prime less two.
static void invertModulo(uint32_t *result, const uint32_t *a, const Modulus *m) {
    uint32_t exponent[CURVE_WORDS], two[CURVE_WORDS] = { 2 };
    subtractNumbers(exponent, m->words, two, m->count);
    raiseModulo(result, a, exponent, 32 * m->count, m);
}

int isSignedWithCurve(size_t size, const uint8_t *point, const uint8_t *hash, size_t hashLength, const uint8_t *rBytes, size_t rLength, const uint8_t *sBytes, size_t sLength) {
    static Modulus p, n;
    const CurveNumbers *curve = size == 32 ? &curve256 : &curve384;
    int count = (int)size / 4;
    uint32_t r[CURVE_WORDS], s[CURVE_WORDS], number[CURVE_WORDS], first[CURVE_WORDS], second[CURVE_WORDS], one[CURVE_WORDS] = { 1 };
    uint32_t left[CURVE_WORDS], right[CURVE_WORDS], b[CURVE_WORDS];
    Point base, key, both, sum;
    if ((size != 32 && size != 48) || point[0] != 4) return 0;
    prepareModulus(&p, curve->p, size);
    prepareModulus(&n, curve->n, size);
    if (!readNumber(r, count, rBytes, rLength) || !readNumber(s, count, sBytes, sLength)) return 0;
    if (isZero(r, count) || isZero(s, count) || compareNumbers(r, n.words, count) >= 0 || compareNumbers(s, n.words, count) >= 0) return 0;
    memset(&base, 0, sizeof base);
    memset(&key, 0, sizeof key);
    readNumber(key.x, count, point + 1, size);
    readNumber(key.y, count, point + 1 + size, size);
    if (compareNumbers(key.x, p.words, count) >= 0 || compareNumbers(key.y, p.words, count) >= 0) return 0;
    readNumber(base.x, count, curve->x, size);
    readNumber(base.y, count, curve->y, size);
    readNumber(b, count, curve->b, size);
    uint32_t *all[] = { key.x, key.y, base.x, base.y, b };
    for (int index = 0; index < 5; index++) enter(all[index], all[index], &p);
    enter(key.z, one, &p);
    memcpy(base.z, key.z, sizeof base.z);
    // Only a point of the curve is a key.
    multiplyModulo(left, key.y, key.y, &p);
    multiplyModulo(right, key.x, key.x, &p);
    for (int round = 0; round < 3; round++) subtractModulo(right, right, key.z, &p);
    multiplyModulo(right, right, key.x, &p);
    addModulo(right, right, b, &p);
    if (compareNumbers(left, right, count) != 0) return 0;

    readNumber(number, count, hash, hashLength < size ? hashLength : size);
    if (compareNumbers(number, n.words, count) >= 0) subtractNumbers(number, number, n.words, count);
    enter(s, s, &n);
    invertModulo(s, s, &n);
    multiplyModulo(first, number, s, &n);       // one factor is in Montgomery's form and the other is not: the result is not
    multiplyModulo(second, r, s, &n);
    addPoints(&both, &base, &key, &p);
    memset(&sum, 0, sizeof sum);
    for (int bit = 32 * count - 1; bit >= 0; bit--) {
        int takes = (int)(first[bit / 32] >> bit % 32 & 1) | (int)(second[bit / 32] >> bit % 32 & 1) << 1;
        doublePoint(&sum, &sum, &p);
        if (takes) addPoints(&sum, &sum, takes == 1 ? &base : takes == 2 ? &key : &both, &p);
    }
    if (isZero(sum.z, count)) return 0;
    multiplyModulo(number, sum.z, sum.z, &p);
    invertModulo(number, number, &p);
    multiplyModulo(number, sum.x, number, &p);
    leave(number, number, &p);
    if (compareNumbers(number, n.words, count) >= 0) subtractNumbers(number, number, n.words, count);
    return compareNumbers(number, r, count) == 0;
}
