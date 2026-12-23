// The programs that fetch: one order at a time, and an answer to it. They read pictures too: one
// that is damaged, or too large, takes nothing along but them. See Fetch.h.
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51Http.h"
#include "X51Secure.h"
#include "Fetch.h"

#define MOVE_LIMIT 8
#define PATIENCE 15000
#define SHORT_PATIENCE 5000         // when there is something else to try
#define IDLE_TIME 30000             // after so long without an order the connections are closed

// MARK: - Cookies

Jar jar;

static const char *cookiePath(void) {
    static char path[X51_LONGEST_PATH];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/Cookies", home ? home : "/Home");
    return path;
}

uint32_t universalTime(void) {
    struct X51Clock clock;
    struct X51NetworkInformation network;
    x51ReadClock(&clock);
    return clock.wallSeconds - (x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network) < 0 ? 0 : (uint32_t)network.clockOffset);
}

void readCookies(void) {
    struct X51FileInformation information;
    Buffer text = { 0 };
    int file = open(cookiePath(), O_RDONLY | O_CLOEXEC), count = 0;
    addToBuffer(&text, "", 0);
    if (file >= 0 && x51DescriptorInformation(file, &information) == 0 && information.size < (8u << 20)) {
        reserveBuffer(&text, information.size);
        count = (int)read(file, text.bytes, information.size);
        text.bytes[count > 0 ? count : 0] = 0;
    }
    if (file >= 0) close(file);
    readJar(&jar, text.bytes, universalTime());
    freeBuffer(&text);
}

void takeCookies(char *lines) {
    char path[X51_LONGEST_PATH + 16];
    Buffer text = { 0 };
    uint32_t now = universalTime();
    readCookies();      // another window may have changed them
    for (char *line = lines, *end; (end = strchr(line, '\n')); line = end + 1) {
        char *said = memchr(line, '\t', (size_t)(end - line));
        *end = 0;
        if (!said) continue;
        *said = 0;
        takeCookie(&jar, line, said + 1, now);
    }
    writeJar(&jar, &text);
    snprintf(path, sizeof path, "%s.%d", cookiePath(), (int)getpid());
    int file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file >= 0) {
        int isWritten = write(file, text.bytes, text.length) == (ssize_t)text.length;
        close(file);
        if (!isWritten || rename(path, cookiePath()) < 0) unlink(path);
    }
    freeBuffer(&text);
}

// MARK: - Orders

// What of a wish goes to the program. The texts follow, each with a zero at its end, and the body.
enum { TextAddress, TextFrom, TextMethod, TextHeaders, TextKind, TEXT_COUNT };
typedef struct { int isGuess, isPart, isPicture, isPosted, isScript, hasBody, isOpen, isSimple, sendsCookies; uint32_t lengths[TEXT_COUNT], bodyLength; } OrderHead;

int sendWish(int pipe, const Wish *wish) {
    const Request *request = wish->request;
    const Submission *form = wish->form;
    const Buffer *content = request ? &request->body : form ? &form->body : NULL;
    const char *texts[TEXT_COUNT] = { wish->address, wish->from, request ? request->method : "", request ? request->headers : "", form ? form->kind : "" };
    OrderHead head = { .isGuess = wish->isGuess, .isPart = wish->sheet || wish->image || wish->file, .isPicture = wish->image != NULL, .isPosted = form != NULL, .isScript = request != NULL, .bodyLength = content ? (uint32_t)content->length : 0 };
    Buffer all = { 0 };
    if (request) { head.hasBody = request->hasBody; head.isOpen = request->isOpen; head.isSimple = request->isSimple; head.sendsCookies = request->sendsCookies; }
    for (int index = 0; index < TEXT_COUNT; index++) head.lengths[index] = (uint32_t)strlen(texts[index]) + 1;
    addToBuffer(&all, &head, sizeof head);
    for (int index = 0; index < TEXT_COUNT; index++) addToBuffer(&all, texts[index], head.lengths[index]);
    if (head.bodyLength) addToBuffer(&all, content->bytes, content->length);
    size_t sent = 0;
    while (sent < all.length) {
        int count = (int)write(pipe, all.bytes + sent, all.length - sent);
        if (count <= 0) break;
        sent += (size_t)count;
    }
    int isSent = sent == all.length;
    freeBuffer(&all);
    return isSent;
}

// The same in that program.
typedef struct { const char *address, *from; int isGuess, isPart, isPicture; const Request *request; const Submission *form; } Order;

static struct {
    int isAnswered, isFile, isPicture, takesCookies;
    Buffer picture, cookies, headers;
    Answer answer;
    char movedTo[ADDRESS_LIMIT];
    const Request *request;             // of a script; the rest is for these (Fetch standard, "CORS")
    char origin[300], allowed[300], shown[1024];    // whose script it is; for whose the server says its answer is, and which headers
    int isForeign, isWithCookies, allowsCookies;
} fetching;                             // for the order that is served
static X51HttpKeeper *keeper;

static void writeBytes(const void *memory, size_t count) {
    for (const char *bytes = memory; count;) {
        int written = (int)write(1, bytes, count);
        if (written <= 0) _exit(1);
        bytes += written;
        count -= (size_t)written;
    }
}

static void writeAll(const void *memory, size_t count) {
    uint32_t length = (uint32_t)count;
    if (!count) return;     // which would be the end
    writeBytes(&length, sizeof length);
    writeBytes(memory, count);
}

static void answerWith(int status) {
    if (fetching.isAnswered) return;
    fetching.isAnswered = 1;
    fetching.answer.status = status;
    if (status == -X51ErrorNotSecure) strlcpy(fetching.answer.problem, x51SecureProblem(), sizeof fetching.answer.problem);
    fetching.answer.cookieBytes = (uint32_t)fetching.cookies.length;
    fetching.answer.headerBytes = (uint32_t)fetching.headers.length;
    writeAll(&fetching.answer, sizeof fetching.answer);
    writeAll(fetching.cookies.bytes, fetching.cookies.length);
    writeAll(fetching.headers.bytes, fetching.headers.length);
}

// Whether a script may see what another site's server has answered: only if that says so.
static int isForScript(void) {
    if (!fetching.request || !fetching.isForeign) return 1;
    if (strcmp(fetching.allowed, "*") == 0) return !fetching.isWithCookies;
    return strcmp(fetching.allowed, fetching.origin) == 0 && (!fetching.isWithCookies || fetching.allowsCookies);
}

// Leaves the headers of another site's answer that are not the script's business out.
static void sortHeaders(void) {
    Buffer kept = { 0 };
    char name[128];
    if (!fetching.isForeign) return;
    for (const char *line = fetching.headers.bytes, *end; line && (end = strstr(line, "\r\n")); line = end + 2) {
        size_t length = strcspn(line, ":");
        if (length >= sizeof name) continue;
        for (size_t index = 0; index < length; index++) name[index] = (char)tolower((unsigned char)line[index]);
        name[length] = 0;
        if (isAmong(name, "cache-control content-language content-length content-type expires last-modified pragma") || (strcmp(fetching.shown, "*") == 0 && !fetching.isWithCookies) || isAmong(name, fetching.shown)) addToBuffer(&kept, line, (size_t)(end + 2 - line));
    }
    freeBuffer(&fetching.headers);
    fetching.headers = kept;
}

static void takeStatus(void *context, int status) { fetching.answer.status = status; }

static void takeHeader(void *context, const char *name, const char *value) {
    if (isSameWord(name, "location")) strlcpy(fetching.movedTo, value, sizeof fetching.movedTo);
    if (isSameWord(name, "set-cookie") && fetching.takesCookies && fetching.cookies.length < 65536 && !strpbrk(value, "\t\n")) {
        const char *const parts[] = { fetching.answer.address, "\t", value, "\n" };
        for (int index = 0; index < 4; index++) addToBuffer(&fetching.cookies, parts[index], strlen(parts[index]));
        takeCookie(&jar, fetching.answer.address, value, universalTime());     // for where it is sent on to
    }
    if (isSameWord(name, "content-type") && !fetching.isFile) strlcpy(fetching.answer.kind, value, sizeof fetching.answer.kind);
    if (fetching.request) {
        if (isSameWord(name, "access-control-allow-origin")) strlcpy(fetching.allowed, value, sizeof fetching.allowed);
        if (isSameWord(name, "access-control-allow-credentials")) fetching.allowsCookies = strcmp(value, "true") == 0;
        if (isSameWord(name, "access-control-expose-headers")) for (size_t index = 0; index + 1 < sizeof fetching.shown && value[index]; index++) { fetching.shown[index] = value[index] == ',' ? ' ' : (char)tolower((unsigned char)value[index]); fetching.shown[index + 1] = 0; }
        if (!isSameWord(name, "set-cookie") && fetching.headers.length < 65536) { const char *const parts[] = { name, ": ", value, "\r\n" }; for (int index = 0; index < 4; index++) addToBuffer(&fetching.headers, parts[index], strlen(parts[index])); }
        return;
    }
    if (isSameWord(name, "content-disposition") && strncmp(value, "attachment", 10) == 0) { fetching.isFile = 1; strcpy(fetching.answer.kind, "application/octet-stream"); }
}

static int isMove(int status) { return status >= 300 && status < 400 && fetching.movedTo[0]; }

static int takeBody(void *context, const char *bytes, size_t count) {
    if (isMove(fetching.answer.status)) return 0;       // what is written there is of no use, but behind it the connection goes on
    if (fetching.isPicture) { addToBuffer(&fetching.picture, bytes, count); return fetching.picture.length > LARGEST_FILE; }
    if (fetching.request && !fetching.isAnswered) sortHeaders();
    if (!isForScript()) return 1;
    answerWith(fetching.answer.status);
    writeAll(bytes, count);
    return 0;
}

// Passes on what a picture looks like: its pixels, and after them what it is.
static void answerWithPicture(int status) {
    Bitmap bitmap;
    if (status >= 0 && looksLikeDrawing(fetching.picture.bytes, fetching.picture.length)) { // the page draws it, in the size it is needed
        fetching.answer.isDrawing = 1;
        fetching.answer.size = (uint32_t)fetching.picture.length;
        answerWith(200);
        writeAll(fetching.picture.bytes, fetching.picture.length);
        return;
    }
    if (status >= 0 && !readBitmap((const uint8_t *)fetching.picture.bytes, fetching.picture.length, &bitmap)) status = -X51ErrorInvalid;
    if (status < 0) { answerWith(status); return; }
    size_t size = (size_t)bitmap.columns * (size_t)bitmap.rows * sizeof *bitmap.pixels;
    fetching.answer.size = (uint32_t)(size + sizeof bitmap);
    answerWith(200);
    writeAll(bitmap.pixels, size);
    writeAll(&bitmap, sizeof bitmap);
}

static void fetchFile(const char *address) {
    char path[X51_LONGEST_PATH], bytes[4096];
    size_t length = 0;
    int count;
    for (const char *from = address + 7; *from && *from != '#' && *from != '?' && length + 1 < sizeof path; from++) {
        if (*from == '%' && isxdigit((unsigned char)from[1]) && isxdigit((unsigned char)from[2])) { char digits[3] = { from[1], from[2], 0 }; path[length++] = (char)strtoul(digits, NULL, 16); from += 2; }
        else path[length++] = *from;
    }
    path[length] = 0;
    const char *dot = strrchr(path, '.');
    int file = (int)x51Call(X51CallOpen, (uintptr_t)path, O_RDONLY, 0, 0);
    strcpy(fetching.answer.kind, dot && isAmong(dot, ".html .htm") ? "text/html" : dot && isAmong(dot, ".png .jpg .jpeg .gif .webp .svg") ? "image/png" : "text/plain");
    if (file < 0) { answerWith(file); return; }
    if (fetching.isPicture) {
        while ((count = (int)x51Call(X51CallRead, (uintptr_t)file, (uintptr_t)bytes, sizeof bytes, 0)) > 0) addToBuffer(&fetching.picture, bytes, (size_t)count);
        answerWithPicture(count);
        return;
    }
    while ((count = (int)x51Call(X51CallRead, (uintptr_t)file, (uintptr_t)bytes, sizeof bytes, 0)) > 0) { answerWith(200); writeAll(bytes, (size_t)count); }
    answerWith(count < 0 ? count : 200);
}

// Where an address belongs, like https://example.org:8000. Its length.
int originLength(const char *address) {
    const char *host = strstr(address, "://");
    return host ? (int)(host + 3 - address + (ptrdiff_t)strcspn(host + 3, "/?#")) : 0;
}

// What is said besides the address: what may come back, who asks, and the cookies.
static void composeHeaders(Buffer *headers, const char *here, const Order *wish, const Submission *form) {
    static const char pictures[] = "Accept: image/png, image/jpeg, image/svg+xml, image/gif, image/webp;q=0.9\r\n", others[] = "Accept: text/html, text/css, text/plain, */*;q=0.5\r\nAccept-Language: en\r\n";
    const char *from = wish->from;
    const Request *request = wish->request;
    int isPart = wish->isPart || request, isWeb = strncmp(from, "http", 4) == 0, isSame = isWeb && isSameSite(here, from), origin = isWeb ? originLength(from) : 0;
    char line[ADDRESS_LIMIT + 32];
    headers->length = 0;
    addToBuffer(headers, wish->isPicture ? pictures : others, wish->isPicture ? sizeof pictures - 1 : sizeof others - 1);
    fetching.takesCookies = !isPart || isSame;
    if (request) fetching.takesCookies = !fetching.isForeign || request->sendsCookies;
    if (fetching.takesCookies) { // things in a page that are of another site get none
        Buffer cookies = { 0 };
        addCookies(&jar, here, isSame || !isWeb ? ReachSame : form || request ? ReachSent : ReachFollowed, universalTime(), &cookies);
        if (cookies.length) { addToBuffer(headers, "Cookie: ", 8); addToBuffer(headers, cookies.bytes, cookies.length); addToBuffer(headers, "\r\n", 2); }
        freeBuffer(&cookies);
    }
    // Another server only learns from which one, and what was asked for safely is not told where anyone listens.
    if (isWeb && !(strncmp(from, "https:", 6) == 0 && strncmp(here, "https:", 6) != 0)) {
        int isOwn = originLength(here) == origin && strncmp(here, from, (size_t)origin) == 0;
        snprintf(line, sizeof line, "Referer: %.*s%s\r\n", isOwn ? (int)strcspn(from, "#") : origin, from, isOwn ? "" : "/");
        addToBuffer(headers, line, strlen(line));
    }
    if (form) {
        if (origin) snprintf(line, sizeof line, "Origin: %.*s\r\nContent-Type: %s\r\n", origin, from, form->kind); else snprintf(line, sizeof line, "Content-Type: %s\r\n", form->kind);
        addToBuffer(headers, line, strlen(line));
    }
    if (request) {
        if (fetching.isForeign || !isAmong(request->method, "GET HEAD")) { snprintf(line, sizeof line, "Origin: %s\r\n", fetching.origin); addToBuffer(headers, line, strlen(line)); }
        addToBuffer(headers, request->headers, strlen(request->headers));
    }
}

static void takePermission(void *context, const char *name, const char *value) {
    char *lists = context;      // of methods, and of headers
    if (isSameWord(name, "access-control-allow-origin")) strlcpy(fetching.allowed, value, sizeof fetching.allowed);
    if (isSameWord(name, "access-control-allow-credentials")) fetching.allowsCookies = strcmp(value, "true") == 0;
    int isMethods = isSameWord(name, "access-control-allow-methods");
    if (!isMethods && !isSameWord(name, "access-control-allow-headers")) return;
    char *list = lists + (isMethods ? 0 : 1024);
    size_t length = strlen(list);
    if (length && length < 1022) list[length++] = ' ';
    for (; *value && length < 1023; value++) list[length++] = *value == ',' ? ' ' : isMethods ? *value : (char)tolower((unsigned char)*value);
    list[length] = 0;
}

// Asks another site's server whether it would let the script ask this. 1: it would.
static int hasPermission(const char *here, const Request *request) {
    static char lists[2048];
    Buffer headers = { 0 }, names = { 0 };
    char name[128];
    addToBuffer(&names, "", 0);
    for (const char *line = request->headers, *end; (end = strstr(line, "\r\n")); line = end + 2) {
        size_t length = strcspn(line, ":");
        if (length >= sizeof name) return 0;
        memcpy(name, line, length);
        name[length] = 0;
        if (isAmong(name, "accept accept-language content-language")) continue;
        if (names.length) addToBuffer(&names, ",", 1);
        addToBuffer(&names, name, length);
    }
    const char *const parts[] = { "Origin: ", fetching.origin, "\r\nAccess-Control-Request-Method: ", request->method, names.length ? "\r\nAccess-Control-Request-Headers: " : "", names.bytes, "\r\n" };
    for (int index = 0; index < 7; index++) addToBuffer(&headers, parts[index], strlen(parts[index]));
    lists[0] = lists[1024] = 0;
    fetching.allowed[0] = 0;
    fetching.allowsCookies = 0;
    X51HttpRequest question = { .method = "OPTIONS", .address = here, .patience = PATIENCE, .headers = headers.bytes, .keeper = keeper, .context = lists, .headerReceived = takePermission };
    int status = x51RequestHttp(&question);
    if (status < 200 || status >= 300 || !isForScript()) return 0;
    if (!isAmong(request->method, "GET HEAD POST") && !isAmong(request->method, lists) && (fetching.isWithCookies || !isAmong("*", lists))) return 0;
    for (char *wanted = names.bytes, *next; wanted && *wanted; wanted = next) {
        next = strchr(wanted, ',');
        if (next) *next++ = 0;
        if (!isAmong(wanted, lists + 1024) && (fetching.isWithCookies || strcmp(wanted, "authorization") == 0 || !isAmong("*", lists + 1024)) && strcmp(wanted, "content-type") != 0) return 0;
        if (strcmp(wanted, "content-type") == 0 && !isAmong(wanted, lists + 1024) && (fetching.isWithCookies || !isAmong("*", lists + 1024))) return 0;
    }
    return 1;
}

static void fetchAll(const Order *wish) {
    char here[ADDRESS_LIMIT];
    int status = 0, isGuess = wish->isGuess;        // nobody said https, so if that does not work it is http
    const Submission *form = wish->form;
    const Request *request = fetching.request = wish->request;
    int hasBody = request && request->hasBody;
    const char *method = request ? request->method : NULL;
    Buffer headers = { 0 };
    if (request) snprintf(fetching.origin, sizeof fetching.origin, "%.*s", strncmp(wish->from, "http", 4) == 0 ? originLength(wish->from) : 4, strncmp(wish->from, "http", 4) == 0 ? wish->from : "null");
    if (strncmp(wish->address, "data:", 5) == 0) { decodeInside(wish->address, &fetching.picture); answerWithPicture(0); return; }
    strlcpy(here, wish->address, sizeof here);
    if (strncmp(here, "file://", 7) == 0) { strcpy(fetching.answer.address, here); fetchFile(here); return; }
    x51ControlNetwork(X51NetworkWait, PATIENCE);
    for (int moves = 0; moves <= MOVE_LIMIT; moves++) {
        if (request) {
            int length = originLength(here);
            if ((size_t)length != strlen(fetching.origin) || strncmp(here, fetching.origin, (size_t)length) != 0) fetching.isForeign = 1;     // and stays so, wherever it is sent on to
            fetching.isWithCookies = fetching.isForeign && request->sendsCookies;
            if (fetching.isForeign && !request->isSimple && !hasPermission(here, request)) { status = -X51ErrorNotPermitted; break; }
            fetching.allowed[0] = fetching.shown[0] = 0;
            fetching.allowsCookies = 0;
            freeBuffer(&fetching.headers);
        }
        composeHeaders(&headers, here, wish, form);
        X51HttpRequest asked = { .address = here, .patience = isGuess ? SHORT_PATIENCE : PATIENCE, .headers = headers.bytes, .keeper = keeper, .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
        if (form) { asked.body = form->body.bytes; asked.bodyLength = form->body.length; }
        if (request) { asked.method = method; if (hasBody) { asked.body = request->body.bytes; asked.bodyLength = request->body.length; } }
        fetching.movedTo[0] = fetching.answer.kind[0] = 0;
        fetching.answer.isPost = form != NULL;
        strcpy(fetching.answer.address, here);
        status = x51RequestHttp(&asked);
        if (isGuess && status < 0 && !fetching.isAnswered && status != -X51ErrorNotFound && status != -X51ErrorNoNetwork) {
            memmove(here + 4, here + 5, strlen(here + 5) + 1);
            isGuess = 0;
            continue;
        }
        isGuess = 0;
        if (status < 0 || !isMove(status)) break;
        if (!isForScript() && !request->isOpen) { status = -X51ErrorNotPermitted; break; }
        const char *mark = strchr(here, '#');
        char kept[ADDRESS_LIMIT] = "";
        if (mark && !strchr(fetching.movedTo, '#')) strcpy(kept, mark);
        int wasSafe = strncmp(here, "https:", 6) == 0;
        // A page of the web leads only to others of it.
        if (!resolveAddress(here, fetching.movedTo, here, sizeof here - strlen(kept)) || strncmp(here, "http", 4) != 0) { status = -X51ErrorInvalid; break; }
        strcat(here, kept);
        if (request && status != 307 && status != 308 && (status == 303 ? !isAmong(method, "GET HEAD") : strcmp(method, "POST") == 0)) { method = "GET"; hasBody = 0; }
        if (status != 307 && status != 308) form = NULL;            // what was sent has arrived; the next is a page to look at
        else if (form && wasSafe && strncmp(here, "https:", 6) != 0) { status = -X51ErrorNotPermitted; break; }
        status = -X51ErrorTooManySymbolicLinks;
    }
    if (request && !fetching.isAnswered) {
        sortHeaders();
        if (status >= 0 && !isForScript()) { freeBuffer(&fetching.headers); status = request->isOpen ? 0 : -X51ErrorNotPermitted; }    // an open one only wants it sent
    }
    if (fetching.isPicture) answerWithPicture(status < 0 || status >= 200 ? status : -X51ErrorInvalid); else answerWith(status);
}

// MARK: - One after another

static void readWhole(void *memory, size_t count) {
    for (char *bytes = memory; count;) {
        int got = (int)read(0, bytes, count);
        if (got <= 0) _exit(0);         // nobody needs it any more
        bytes += got;
        count -= (size_t)got;
    }
}

static void serveWish(void) {
    static OrderHead head;
    char *texts[TEXT_COUNT];
    Buffer body = { 0 };
    Request request;
    Submission form;
    readWhole(&head, sizeof head);
    for (int index = 0; index < TEXT_COUNT; index++) {
        texts[index] = malloc(head.lengths[index]);
        if (!texts[index]) _exit(1);
        readWhole(texts[index], head.lengths[index]);
    }
    reserveBuffer(&body, head.bodyLength);
    readWhole(body.bytes, head.bodyLength);
    body.length = head.bodyLength;
    memset(&fetching, 0, sizeof fetching);
    memset(&request, 0, sizeof request);
    memset(&form, 0, sizeof form);
    fetching.isPicture = head.isPicture;
    if (head.isScript) request = (Request){ .method = texts[TextMethod], .address = texts[TextAddress], .headers = texts[TextHeaders], .body = body, .hasBody = head.hasBody, .isOpen = head.isOpen, .isSimple = head.isSimple, .sendsCookies = head.sendsCookies };
    if (head.isPosted) { strlcpy(form.kind, texts[TextKind], sizeof form.kind); form.body = body; }
    readCookies();
    fetchAll(&(Order){ .address = texts[TextAddress], .from = texts[TextFrom], .isGuess = head.isGuess, .isPart = head.isPart, .isPicture = head.isPicture, .request = head.isScript ? &request : NULL, .form = head.isPosted ? &form : NULL });
    static const uint32_t end = 0;
    writeBytes(&end, sizeof end);
    freeBuffer(&fetching.picture);
    freeBuffer(&fetching.cookies);
    freeBuffer(&fetching.headers);
    freeBuffer(&body);
    for (int index = 0; index < TEXT_COUNT; index++) free(texts[index]);
}

void serveWishes(void) {
    keeper = x51CreateHttpKeeper();
    for (;;) {
        struct X51PollEntry entry = { 0, X51_POLL_READ, 0 };
        if (x51Poll(&entry, 1, IDLE_TIME) == 0) {
            if (keeper) x51CloseHttpConnections(keeper);
            x51Poll(&entry, 1, -1);
        }
        serveWish();
    }
}
