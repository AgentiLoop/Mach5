// HTTP/1.1: one request to a connection, or several one after another if the program keeps them.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Wire.h"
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
    X51HttpAddress address;     // of whom it is with; the path is that of the last request
    int connection, patience;
    int hasHeard, mayGoOn;      // whether anything has come for this request; whether another can follow it
    X51Secure *secure;          // NULL: it goes as it is
    char bytes[8192];
    size_t start, count;        // what has come but not been used
} Exchange;

static int sendAll(Exchange *exchange, const void *memory, size_t count) {
    return exchange->secure ? x51WriteSecure(exchange->secure, memory, count) : sendToConnection(exchange->connection, memory, count, exchange->patience);
}

// Has something to use, unless the other side is done. How much, or an error.
static int fill(Exchange *exchange) {
    while (exchange->start == exchange->count) {
        int count = exchange->secure ? x51ReadSecure(exchange->secure, exchange->bytes, sizeof exchange->bytes)
            : receiveFromConnection(exchange->connection, exchange->bytes, sizeof exchange->bytes, exchange->patience);
        if (count <= 0) return count;
        exchange->start = 0;
        exchange->count = (size_t)count;
        exchange->hasHeard = 1;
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

static int sendRequest(Exchange *exchange, const X51HttpRequest *request) {
    const X51HttpAddress *address = &exchange->address;
    const char *method = request->method ? request->method : request->body ? "POST" : "GET", *headers = request->headers ? request->headers : "";
    size_t capacity = strlen(address->path) + strlen(address->host) + strlen(headers) + 288;
    char *head = malloc(capacity), port[8] = "", bodyLength[48] = "";
    if (!head) return -X51ErrorOutOfMemory;
    if (address->port != (address->isSecure ? 443 : 80)) snprintf(port, sizeof port, ":%d", address->port);
    if (request->body) snprintf(bodyLength, sizeof bodyLength, "Content-Length: %u\r\n", (unsigned)request->bodyLength);
    int isNamed = 0, unpacks = 0;       // by the program itself, in its headers
    for (const char *line = headers; *line; line += strcspn(line, "\n"), line += *line == '\n') { isNamed |= strncasecmp(line, "User-Agent:", 11) == 0; unpacks |= strncasecmp(line, "Accept-Encoding:", 16) == 0; }
    int length = snprintf(head, capacity, "%s %s HTTP/1.1\r\nHost: %s%s\r\n%s%sConnection: %s\r\n%s%s\r\n",
                          method, address->path, address->host, port, isNamed ? "" : "User-Agent: X51/1.0\r\n", unpacks ? "" : "Accept-Encoding: identity\r\n", request->keeper ? "keep-alive" : "close", bodyLength, headers);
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
        exchange->mayGoOn = 0;
        int status = readLine(exchange, line, sizeof line);
        if (status < 0) return status;
        if (strncmp(line, "HTTP/1.", 7) != 0 || strlen(line) < 12 || line[8] != ' ') return -X51ErrorInvalid;
        code = atoi(line + 9);
        if (code < 100 || code > 999) return -X51ErrorInvalid;
        exchange->mayGoOn = line[7] != '0';     // not with HTTP/1.0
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
            if (isName(line, "connection")) for (const char *word = value; *word; word++) if (tolower((unsigned char)*word) == 'c' && tolower((unsigned char)word[1]) == 'l') exchange->mayGoOn = 0;    // close
            if (isName(line, "transfer-encoding")) isInPieces = strstr(value, "chunked") != NULL;
            if (code >= 200 && request->headerReceived) request->headerReceived(request->context, line, value);
        }
        if (status < 0) return status;
    } while (code < 200);
    if (code == 204 || code == 304 || (request->method && strcmp(request->method, "HEAD") == 0)) return code;
    int status = isInPieces ? passPieces(exchange, request) : passBody(exchange, request, length < 0 ? 0 : (size_t)length, length < 0);
    if (status || (length < 0 && !isInPieces)) exchange->mayGoOn = 0;       // it is not at its end, or that is the connection's
    return status < 0 ? status : code;
}

// MARK: - Connections

#define KEPT 6

struct X51HttpKeeper { Exchange *list[KEPT]; };     // the one used last comes first

X51HttpKeeper *x51CreateHttpKeeper(void) { return calloc(1, sizeof(X51HttpKeeper)); }

static void endExchange(Exchange *exchange) {
    if (!exchange) return;
    if (exchange->secure) x51CloseSecure(exchange->secure);
    close(exchange->connection);
    free(exchange);
}

void x51CloseHttpConnections(X51HttpKeeper *keeper) {
    for (int index = 0; index < KEPT; index++) { endExchange(keeper->list[index]); keeper->list[index] = NULL; }
}

static Exchange *takeKept(X51HttpKeeper *keeper, const X51HttpAddress *address) {
    for (int index = 0; index < KEPT; index++) {
        Exchange *exchange = keeper->list[index];
        if (!exchange || strcmp(exchange->address.host, address->host) != 0 || exchange->address.port != address->port || exchange->address.isSecure != address->isSecure) continue;
        memmove(&keeper->list[index], &keeper->list[index + 1], (size_t)(KEPT - 1 - index) * sizeof keeper->list[0]);
        keeper->list[KEPT - 1] = NULL;
        return exchange;
    }
    return NULL;
}

static void keepExchange(X51HttpKeeper *keeper, Exchange *exchange) {
    endExchange(keeper->list[KEPT - 1]);
    memmove(&keeper->list[1], &keeper->list[0], (KEPT - 1) * sizeof keeper->list[0]);
    keeper->list[0] = exchange;
}

static Exchange *openExchange(const X51HttpAddress *address, int patience, int *status) {
    uint32_t places[8];
    int placeCount = x51LookUpName(address->host, places, 8);
    *status = placeCount;
    if (placeCount < 0) return NULL;
    Exchange *exchange = calloc(1, sizeof *exchange);
    *status = -X51ErrorOutOfMemory;
    if (!exchange) return NULL;
    exchange->address = *address;
    exchange->patience = patience;
    *status = -X51ErrorUnreachable;
    for (int index = 0; index < placeCount; index++) { // the first that answers
        *status = exchange->connection = x51OpenConnection(X51ConnectionStream, places[index], (uint32_t)address->port, X51_OPEN_NONBLOCKING);
        if (*status < 0) continue;
        *status = waitForConnection(exchange->connection, X51_POLL_WRITE, patience);
        if (*status == 0) break;
        close(exchange->connection);
    }
    if (*status < 0) { free(exchange); return NULL; }
    if (address->isSecure) exchange->secure = x51OpenSecure(exchange->connection, address->host, address->port, patience, status);
    if (*status == 0) return exchange;
    endExchange(exchange);
    return NULL;
}

int x51RequestHttp(const X51HttpRequest *request) {
    X51HttpAddress address;
    X51HttpKeeper *keeper = request->keeper;
    int status = x51ReadHttpAddress(request->address, &address), patience = request->patience > 0 ? request->patience : USUAL_PATIENCE;
    if (status < 0) return status;
    // The server may have closed one it was kept with at any time, and then it is asked again. What
    // must not arrive twice therefore goes over one that is new.
    Exchange *exchange = keeper && !request->body ? takeKept(keeper, &address) : NULL;
    for (int isKept = exchange != NULL;; isKept = 0) {
        if (!exchange) exchange = openExchange(&address, patience, &status);
        if (!exchange) return status;
        exchange->address = address;
        exchange->patience = patience;
        exchange->hasHeard = exchange->mayGoOn = 0;
        status = sendRequest(exchange, request);
        if (status == 0) status = readAnswer(exchange, request);
        if (!isKept || status >= 0 || exchange->hasHeard) break;
        endExchange(exchange);
        exchange = NULL;
    }
    if (keeper && status >= 0 && exchange->mayGoOn && exchange->start == exchange->count) keepExchange(keeper, exchange); else endExchange(exchange);
    return status;
}
