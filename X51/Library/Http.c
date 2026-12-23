// HTTP/1.1: one request to a connection, which may be a secure one.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "X51Http.h"
#include "X51Secure.h"

#define USUAL_PATIENCE 60000

int x51ReadHttpAddress(const char *text, X51HttpAddress *address) {
    memset(address, 0, sizeof *address);
    if (strncmp(text, "https://", 8) == 0) { address->isSecure = 1; text += 8; }
    else if (strncmp(text, "http://", 7) == 0) text += 7;
    else if (strstr(text, "://")) return -X51ErrorNotSupported;
    size_t length = strcspn(text, ":/?#");
    if (!length || length >= sizeof address->host || memchr(text, '@', strcspn(text, "/?#"))) return -X51ErrorInvalid;
    memcpy(address->host, text, length);
    text += length;
    address->port = address->isSecure ? 443 : 80;
    if (*text == ':') {
        char *end;
        long port = strtol(text + 1, &end, 10);
        if (end == text + 1 || port < 1 || port > 65535 || (*end && !strchr("/?#", *end))) return -X51ErrorInvalid;
        address->port = (int)port;
        text = end;
    }
    length = strcspn(text, "#");
    if (length + 2 > sizeof address->path) return -X51ErrorNameTooLong;
    snprintf(address->path, sizeof address->path, "%s%.*s", *text == '/' ? "" : "/", (int)length, text);
    for (const char *part = address->path; *part; part++) if ((unsigned char)*part <= ' ') return -X51ErrorInvalid;
    for (const char *part = address->host; *part; part++) if ((unsigned char)*part <= ' ') return -X51ErrorInvalid;
    return 0;
}

// MARK: - The connection

typedef struct {
    int connection, patience;
    X51Secure *secure;          // NULL: it is not
    char bytes[8192];
    size_t start, count;        // what has come but not been used
} Exchange;

static int waitFor(const Exchange *exchange, uint32_t wanted) {
    struct X51PollEntry entry = { exchange->connection, wanted, 0 };
    int ready = x51Poll(&entry, 1, exchange->patience);
    if (ready <= 0) return ready ? ready : -X51ErrorTimedOut;
    if (!(entry.ready & X51_POLL_HANGUP) || wanted == X51_POLL_READ) return 0;
    char byte;      // a broken connection reads as what broke it, after what it has left
    int status = (int)x51Call(X51CallRead, (uintptr_t)exchange->connection, (uintptr_t)&byte, 1, 0);
    return status < 0 ? status : -X51ErrorConnectionLost;
}

static int sendAll(Exchange *exchange, const void *memory, size_t count) {
    const char *bytes = memory;
    if (exchange->secure) return x51WriteSecure(exchange->secure, memory, count);
    while (count) {
        int status = waitFor(exchange, X51_POLL_WRITE);
        if (status < 0) return status;
        int written = (int)x51Call(X51CallWrite, (uintptr_t)exchange->connection, (uintptr_t)bytes, count, 0);
        if (written == -X51ErrorWouldBlock) continue;
        if (written < 0) return written;
        bytes += written;
        count -= (size_t)written;
    }
    return 0;
}

// Has something to use, unless the other side is done. How much, or an error.
static int fill(Exchange *exchange) {
    while (exchange->start == exchange->count) {
        int count = exchange->secure ? x51ReadSecure(exchange->secure, exchange->bytes, sizeof exchange->bytes) : waitFor(exchange, X51_POLL_READ);
        if (count < 0) return count;
        if (!exchange->secure) count = (int)x51Call(X51CallRead, (uintptr_t)exchange->connection, (uintptr_t)exchange->bytes, sizeof exchange->bytes, 0);
        if (count == -X51ErrorWouldBlock) continue;
        if (count <= 0) return count;
        exchange->start = 0;
        exchange->count = (size_t)count;
    }
    return (int)(exchange->count - exchange->start);
}

// A line without its end. 0 or an error.
static int readLine(Exchange *exchange, char *line, size_t capacity) {
    size_t length = 0;
    for (;;) {
        int available = fill(exchange);
        if (available <= 0) return available ? available : -X51ErrorConnectionLost;
        char character = exchange->bytes[exchange->start++];
        if (character == '\n') break;
        if (length + 1 == capacity) return -X51ErrorArgumentsTooLong;
        line[length++] = character;
    }
    if (length && line[length - 1] == '\r') length--;
    line[length] = 0;
    return 0;
}

// Hands on `count` bytes of the body, or all there are until the end. 0, 1 if that was enough, or an error.
static int passBody(Exchange *exchange, const X51HttpRequest *request, size_t count, int isUntilEnd) {
    while (count || isUntilEnd) {
        int available = fill(exchange);
        if (available < 0) return available;
        if (!available) return isUntilEnd ? 0 : -X51ErrorConnectionLost;
        size_t portion = isUntilEnd || (size_t)available < count ? (size_t)available : count;
        const char *bytes = exchange->bytes + exchange->start;
        exchange->start += portion;
        if (!isUntilEnd) count -= portion;
        if (request->bodyReceived && request->bodyReceived(request->context, bytes, portion)) return 1;
    }
    return 0;
}

// A body that comes in pieces, each with its length before it.
static int passPieces(Exchange *exchange, const X51HttpRequest *request) {
    char line[1024], *end;
    for (;;) {
        int status = readLine(exchange, line, sizeof line);
        if (status < 0) return status;
        unsigned long length = strtoul(line, &end, 16);
        if (end == line || length > 0x7FFFFFFF) return -X51ErrorInvalid;
        if (!length) break;
        status = passBody(exchange, request, length, 0);
        if (status) return status;
        status = readLine(exchange, line, sizeof line);
        if (status < 0) return status;
        if (line[0]) return -X51ErrorInvalid;
    }
    for (;;) { // headers may follow
        int status = readLine(exchange, line, sizeof line);
        if (status < 0) return status;
        if (!line[0]) return 0;
    }
}

// MARK: - The request

static int sendRequest(Exchange *exchange, const X51HttpRequest *request, const X51HttpAddress *address) {
    const char *method = request->method ? request->method : request->body ? "POST" : "GET", *headers = request->headers ? request->headers : "";
    size_t capacity = strlen(address->path) + strlen(address->host) + strlen(headers) + 256;
    char *head = malloc(capacity), port[8] = "", bodyLength[48] = "";
    if (!head) return -X51ErrorOutOfMemory;
    if (address->port != (address->isSecure ? 443 : 80)) snprintf(port, sizeof port, ":%d", address->port);
    if (request->body) snprintf(bodyLength, sizeof bodyLength, "Content-Length: %u\r\n", (unsigned)request->bodyLength);
    int length = snprintf(head, capacity, "%s %s HTTP/1.1\r\nHost: %s%s\r\nUser-Agent: X51/1.0\r\nAccept-Encoding: identity\r\nConnection: close\r\n%s%s\r\n",
                          method, address->path, address->host, port, bodyLength, headers);
    int status = sendAll(exchange, head, (size_t)length);
    free(head);
    return status < 0 || !request->body ? status : sendAll(exchange, request->body, request->bodyLength);
}

static int isName(const char *name, const char *wanted) {
    while (*name && tolower((unsigned char)*name) == *wanted) { name++; wanted++; }
    return !*name && !*wanted;
}

static int readAnswer(Exchange *exchange, const X51HttpRequest *request) {
    static char line[16384];        // a program has one thread
    long length;
    int code, isInPieces;
    do { // answers of the kind 100 only say that another will follow
        length = -1;
        isInPieces = 0;
        int status = readLine(exchange, line, sizeof line);
        if (status < 0) return status;
        if (strncmp(line, "HTTP/1.", 7) != 0 || strlen(line) < 12 || line[8] != ' ') return -X51ErrorInvalid;
        code = atoi(line + 9);
        if (code < 100 || code > 999) return -X51ErrorInvalid;
        if (code >= 200 && request->answered) request->answered(request->context, code);
        while ((status = readLine(exchange, line, sizeof line)) == 0 && line[0]) {
            char *value = strchr(line, ':');
            if (!value) continue;
            *value++ = 0;
            value += strspn(value, " \t");
            if (isName(line, "content-length")) {
                char *end;
                length = strtol(value, &end, 10);
                if (end == value || length < 0) return -X51ErrorInvalid;
            }
            if (isName(line, "transfer-encoding")) isInPieces = strstr(value, "chunked") != NULL;
            if (code >= 200 && request->headerReceived) request->headerReceived(request->context, line, value);
        }
        if (status < 0) return status;
    } while (code < 200);
    if (code == 204 || code == 304 || (request->method && strcmp(request->method, "HEAD") == 0)) return code;
    int status = isInPieces ? passPieces(exchange, request) : passBody(exchange, request, length < 0 ? 0 : (size_t)length, length < 0);
    return status < 0 ? status : code;
}

int x51RequestHttp(const X51HttpRequest *request) {
    X51HttpAddress address;
    uint32_t places[8];
    int status = x51ReadHttpAddress(request->address, &address);
    if (status < 0) return status;
    int placeCount = x51LookUpName(address.host, places, 8);
    if (placeCount < 0) return placeCount;
    Exchange *exchange = malloc(sizeof *exchange);
    if (!exchange) return -X51ErrorOutOfMemory;
    exchange->start = exchange->count = 0;
    exchange->secure = NULL;
    exchange->patience = request->patience > 0 ? request->patience : USUAL_PATIENCE;
    status = -X51ErrorUnreachable;
    for (int index = 0; index < placeCount; index++) { // the first that answers
        status = exchange->connection = x51OpenConnection(X51ConnectionStream, places[index], (uint32_t)address.port, X51_OPEN_NONBLOCKING);
        if (status < 0) continue;
        status = waitFor(exchange, X51_POLL_WRITE);
        if (status == 0) break;
        close(exchange->connection);
    }
    if (status == 0) {
        if (address.isSecure) status = x51StartSecure(exchange->connection, address.host, exchange->patience, &exchange->secure);
        if (status == 0) status = sendRequest(exchange, request, &address);
        if (status == 0) status = readAnswer(exchange, request);
        x51EndSecure(exchange->secure);
        close(exchange->connection);
    }
    free(exchange);
    return status;
}
