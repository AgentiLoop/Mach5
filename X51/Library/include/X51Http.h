// Asking servers of the World Wide Web (HTTP/1.1, RFC 9112), and web addresses.
#ifndef X51_HTTP_H
#define X51_HTTP_H
#include <stddef.h>

typedef struct {
    char host[256], path[2048];
    int port, isSecure;
} X51HttpAddress;
int x51ReadHttpAddress(const char *text, X51HttpAddress *address);    // 0 or an error

// Keeps connections open for a program that asks the same servers for several things, one after
// another. It keeps the last six, until they are closed here or the server has had enough.
typedef struct X51HttpKeeper X51HttpKeeper;
X51HttpKeeper *x51CreateHttpKeeper(void);       // NULL: there is no memory for it
void x51CloseHttpConnections(X51HttpKeeper *keeper);

typedef struct {
    const char *method;         // NULL: GET, or POST with a body
    const char *address;        // http://... or https://...
    const char *headers;        // more of them, each a line ended by \r\n; NULL: none
    const void *body;
    size_t bodyLength;
    int patience;               // milliseconds to wait whenever nothing comes; 0: a minute
    X51HttpKeeper *keeper;      // NULL: the connection is only for this
    void *context;              // for these three, any of which may be NULL
    void (*answered)(void *context, int status);    // before the headers
    void (*headerReceived)(void *context, const char *name, const char *value);
    int (*bodyReceived)(void *context, const char *bytes, size_t count);    // in parts, as they come; not 0: that is enough
} X51HttpRequest;

// The status the server gave, such as 200, or a negated X51Error. It returns when the answer has
// come to its end; one that breaks off before that is -X51ErrorConnectionLost.
// -X51ErrorNotSecure: x51SecureProblem (X51Secure.h) says why.
int x51RequestHttp(const X51HttpRequest *request);
#endif
