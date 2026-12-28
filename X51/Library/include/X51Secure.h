// Secure connections (TLS 1.3, RFC 8446), over a stream that is open already. The other side has
// to prove by its certificate that it is `host`. The certificates trusted for that are in
// /System/Certificates/Roots, and in the file the environment names as X51_CERTIFICATES: each in
// its binary form (DER), one after another. One that has proved it to this program within the last
// seven days, at the same `port`, only shows that it is still the same if it can.
#ifndef X51_SECURE_H
#define X51_SECURE_H
#include <stddef.h>

typedef struct X51Secure X51Secure;
// NULL if it fails, with the error in *status. `patience`: milliseconds to wait whenever nothing comes.
X51Secure *x51OpenSecure(int connection, const char *host, int port, int patience, int *status);
int x51ReadSecure(X51Secure *secure, void *memory, size_t capacity);           // how much, 0 at the end, or an error; a stream that only stops is -X51ErrorConnectionLost
int x51WriteSecure(X51Secure *secure, const void *memory, size_t count);       // all of it: 0, or an error
void x51CloseSecure(X51Secure *secure);         // the connection stays open
const char *x51SecureProblem(void);             // after -X51ErrorNotSecure: what was wrong, in words
#endif
