// Whether a server is who it says it is (X.509, RFC 5280 and 6125). Only for the library itself.
#ifndef X51_CERTIFICATES_H
#define X51_CERTIFICATES_H
#include "Cryptography.h"

typedef struct { const uint8_t *bytes; size_t length; } Span;
enum KeyKind { KeyOther, KeyRSA, KeyCurve256, KeyCurve384 };
typedef struct { enum KeyKind kind; Span modulus, exponent, point; } PublicKey;

// What `list`, the server's own certificate first, says about `host` at that time, in seconds
// since 1970. NULL if all is well: then the server's key is in `key`, pointing into the list.
// Otherwise why not, in words. `roots` are certificates one after another.
const char *checkCertificates(const Span *list, int count, const char *host, int64_t now, const Span *roots, int rootsCount, PublicKey *key);
int isSignedWithKey(const PublicKey *key, enum HashKind kind, const uint8_t *hash, Span signature, int isPSS);
#endif
