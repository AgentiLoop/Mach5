// Secure connections (TLS 1.2), over streams opened with x51OpenConnection. The encryption is
// BearSSL's (X51/Library/BearSSL).
#ifndef X51_SECURE_H
#define X51_SECURE_H
#include <stddef.h>

typedef struct X51Secure X51Secure;

// Agrees on keys with the server and makes sure that it is `host`: a certificate has to say so
// that comes from one of /System/Certificates/Roots.pem. `connection` stays the caller's, who
// closes it after x51EndSecure. Whenever nothing comes for `patience` milliseconds that is an
// error. 0 or an error; then there is nothing to end.
int x51StartSecure(int connection, const char *host, int patience, X51Secure **secure);
// Reads the certificates that are trusted, which the first connection does otherwise: for a program
// whose children make the connections.
void x51PrepareSecure(void);
// At least one byte; 0 once the server has said that there are no more. A connection that only
// breaks off is -X51ErrorConnectionLost: somebody may have cut it.
int x51ReadSecure(X51Secure *secure, void *memory, size_t capacity);
int x51WriteSecure(X51Secure *secure, const void *memory, size_t byteCount);    // all of it; 0 or an error
void x51EndSecure(X51Secure *secure);
#endif
