// webpage: a web page drawn by X51 itself. The Browser starts one for every window when the
// computer underneath has no /dev/web, or when it is told to, and talks to it as it does to that
// device: in struct X51WebMessage, over a port whose name is the argument.
//
//   webpage PORT
//   webpage -t ADDRESS [WIDTH]     prints the text of a page
//
// It never waits for the Browser or for a server. What comes from the web is fetched by programs
// of its own, which are simply ended when nobody wants it any more. Those that fetch a picture also
// read it: one that is damaged, or too large, takes nothing along but them.
#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "X51Http.h"
#include "X51Secure.h"
#include "Web.h"
#include "Machine.h"

#define ADDRESS_LIMIT 2300
#define LOAD_LIMIT 24               // sheets of one page
#define TOGETHER 6                  // that are fetched at the same time
#define TRY_LIMIT 2                 // for each, if a server breaks off
#define PICTURE_LIMIT 400           // of one page
#define PICTURE_BYTES (144u << 20)  // all of them together
#define LAYOUT_PAUSE 200            // milliseconds in which pictures gather before the page makes room for them
#define MOVE_LIMIT 8
#define PATIENCE 15000
#define SHORT_PATIENCE 5000         // when there is something else to try
#define LARGEST_FILE (64u << 20)
#define HISTORY_LIMIT 64
#define LINE_POINTS 16              // that one line of the wheel scrolls
#define REQUEST_LIMIT 24            // of scripts, waiting for their turn
#define STORE_LIMIT (5u << 20)      // that one site may keep here
#define LOAD_PATIENCE 5000          // milliseconds a page waits for its pictures before scripts hear that it is complete
#define SELF_MOVE_LIMIT 5           // pages that lead on by themselves, one after another

// MARK: - Telling the Browser

typedef struct Said { struct X51WebMessage message; struct Said *next; } Said;
static Said *firstSaid, **lastSaid = &firstSaid;
static int browser = -1;

static void say(enum X51WebMessageKind kind, uint32_t value, const char *text) {
    Said *said = calloc(1, sizeof *said);
    if (!said) exit(1);
    said->message.kind = kind;
    said->message.value = value;
    said->message.textLength = (uint32_t)strnlen(text, sizeof said->message.text);
    memcpy(said->message.text, text, said->message.textLength);
    *lastSaid = said;
    lastSaid = &said->next;
}

static struct { Buffer bytes; size_t sent; } download;

static int hasMoreToSay(void) { return firstSaid || download.bytes.length; }

// A message goes into the pipe whole or not at all: its size is a fourth of the pipe's.
static void sendOne(void) {
    static struct X51WebMessage part;
    if (firstSaid) {
        Said *said = firstSaid;
        if (write(browser, &said->message, sizeof said->message) < 0) exit(0);
        firstSaid = said->next;
        if (!firstSaid) lastSaid = &firstSaid;
        free(said);
    } else if (download.bytes.length) {
        size_t count = download.bytes.length - download.sent;
        memset(&part, 0, sizeof part);
        part.kind = X51WebDownloadData;
        part.textLength = (uint32_t)(count < sizeof part.text ? count : sizeof part.text);
        memcpy(part.text, download.bytes.bytes + download.sent, part.textLength);
        download.sent += part.textLength;
        part.value = (uint32_t)(download.bytes.length - download.sent);
        if (write(browser, &part, sizeof part) < 0) exit(0);
        if (!part.value) { freeBuffer(&download.bytes); download.sent = 0; }
    }
}

// MARK: - Fetching

// MARK: Cookies: of all windows together, in a file only its owner can read

static Jar jar;

static const char *cookiePath(void) {
    static char path[X51_LONGEST_PATH];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/Cookies", home ? home : "/Home");
    return path;
}

static uint32_t universalTime(void) {
    struct X51Clock clock;
    struct X51NetworkInformation network;
    x51ReadClock(&clock);
    return clock.wallSeconds - (x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network) < 0 ? 0 : (uint32_t)network.clockOffset);
}

static void readCookies(void) {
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

static void takeCookies(char *lines) {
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

// What a fetching program writes first; the contents follow.
typedef struct {
    int status, isPost;                 // isPost: a form has led there, and was not sent on from there
    uint32_t size, cookieBytes, headerBytes;    // size: of the contents, 0: not known; cookies come before them, lines of an address and what its server said, and then headers a script may see
    char address[ADDRESS_LIMIT], kind[128], problem[128];
} Answer;
// What a script asks for, for as long as it takes.
typedef struct Request { int number, isStarted; char *method, *address, *headers; Buffer body; int hasBody, isOpen, isSimple, sendsCookies; struct Request *next; } Request;
typedef struct { int pipe, process; Answer answer; size_t answerCount; Buffer cookies, headers, bytes; SheetSource *sheet; Image *image; ScriptFile *file; Request *request; } Load;
// What is wanted. `from` is the page it is for, or whose link or form leads there; "": nobody's.
typedef struct { const char *address, *from; int isGuess; SheetSource *sheet; Image *image; ScriptFile *file; Request *request; const Submission *form; } Wish;
static Load loads[TOGETHER + 1];    // pipe 0: not in use. The last is for what a script waits for
static int together = TOGETHER;     // how many of them are used
static struct {
    int output, isAnswered, isFile, isPicture, takesCookies;
    Buffer picture, cookies, headers;
    Answer answer;
    char movedTo[ADDRESS_LIMIT];
    const Request *request;             // of a script; the rest is for these (Fetch standard, "CORS")
    char origin[300], allowed[300], shown[1024];    // whose script it is; for whose the server says its answer is, and which headers
    int isForeign, isWithCookies, allowsCookies;
} fetching;                             // in the program that fetches

static void writeAll(const void *memory, size_t count) {
    for (const char *bytes = memory; count;) {
        int written = (int)write(fetching.output, bytes, count);
        if (written <= 0) _exit(1);
        bytes += written;
        count -= (size_t)written;
    }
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
    if (isMove(fetching.answer.status)) return 1;
    if (fetching.isPicture) { addToBuffer(&fetching.picture, bytes, count); return fetching.picture.length > LARGEST_FILE; }
    if (fetching.request && !fetching.isAnswered) sortHeaders();
    if (!isForScript()) return 1;
    answerWith(fetching.answer.status);
    writeAll(bytes, count);
    return 0;
}

// A data: address has all of it in itself, as letters of base 64 or as it is, with some written as %41.
static void takeInside(const char *address) {
    const char *comma = strchr(address, ',');
    int isCoded = comma && comma - address >= 7 && strncmp(comma - 7, ";base64", 7) == 0, count = 0;
    uint32_t bits = 0;
    for (const char *from = comma ? comma + 1 : ""; *from; from++) {
        static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        char byte = *from;
        if (byte == '%' && isxdigit((unsigned char)from[1]) && isxdigit((unsigned char)from[2])) { char digits[3] = { from[1], from[2], 0 }; byte = (char)strtoul(digits, NULL, 16); from += 2; }
        if (isCoded) {
            const char *letter = byte ? strchr(letters, byte) : NULL;
            if (!letter) continue;
            bits = bits << 6 | (uint32_t)(letter - letters);
            count += 6;
            if (count < 8) continue;
            count -= 8;
            byte = (char)(bits >> count);
        }
        addToBuffer(&fetching.picture, &byte, 1);
    }
}

// Passes on what a picture looks like: its pixels, and after them what it is.
static void answerWithPicture(int status) {
    Bitmap bitmap;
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
    strcpy(fetching.answer.kind, dot && isAmong(dot, ".html .htm") ? "text/html" : dot && isAmong(dot, ".png .jpg .jpeg .gif .webp") ? "image/png" : "text/plain");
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
static int originLength(const char *address) {
    const char *host = strstr(address, "://");
    return host ? (int)(host + 3 - address + (ptrdiff_t)strcspn(host + 3, "/?#")) : 0;
}

// What is said besides the address: what may come back, who asks, and the cookies.
static void composeHeaders(Buffer *headers, const char *here, const Wish *wish, const Submission *form) {
    static const char pictures[] = "Accept: image/png, image/jpeg, image/gif, image/webp;q=0.9\r\n", others[] = "Accept: text/html, text/css, text/plain, */*;q=0.5\r\nAccept-Language: en\r\n";
    const char *from = wish->from;
    const Request *request = wish->request;
    int isPart = wish->sheet || wish->image || wish->file || request, isWeb = strncmp(from, "http", 4) == 0, isSame = isWeb && isSameSite(here, from), origin = isWeb ? originLength(from) : 0;
    char line[ADDRESS_LIMIT + 32];
    headers->length = 0;
    addToBuffer(headers, wish->image ? pictures : others, wish->image ? sizeof pictures - 1 : sizeof others - 1);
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
    X51HttpRequest question = { .method = "OPTIONS", .address = here, .patience = PATIENCE, .headers = headers.bytes, .context = lists, .headerReceived = takePermission };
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

static void fetchAll(const Wish *wish) {
    char here[ADDRESS_LIMIT];
    int status = 0, isGuess = wish->isGuess;        // nobody said https, so if that does not work it is http
    const Submission *form = wish->form;
    const Request *request = fetching.request = wish->request;
    int hasBody = request && request->hasBody;
    const char *method = request ? request->method : NULL;
    Buffer headers = { 0 };
    if (request) snprintf(fetching.origin, sizeof fetching.origin, "%.*s", strncmp(wish->from, "http", 4) == 0 ? originLength(wish->from) : 4, strncmp(wish->from, "http", 4) == 0 ? wish->from : "null");
    if (strncmp(wish->address, "data:", 5) == 0) { takeInside(wish->address); answerWithPicture(0); return; }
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
        X51HttpRequest asked = { .address = here, .patience = isGuess ? SHORT_PATIENCE : PATIENCE, .headers = headers.bytes, .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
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

// Every secure connection has the processor calculate for a while. On a slow one many at a time
// would all take so long that servers give up on them.
static void findPace(void) {
    volatile uint32_t number = 1;
    uint32_t start = x51Milliseconds();
    for (int turn = 0; turn < 500000; turn++) number = number * 69069 + 1;
    if (x51Milliseconds() - start > 5) together = 2;
}

static Load *startLoadIn(Load *load, const Wish *wish) {
    int ends[2];
    if (pipe(ends) < 0) return NULL;
    int process = fork();
    if (process == 0) {
        if (browser >= 0) close(browser);
        close(ends[0]);
        fetching.output = ends[1];
        fetching.isPicture = wish->image != NULL;
        fetchAll(wish);
        _exit(0);
    }
    close(ends[1]);
    if (process < 0) { close(ends[0]); return NULL; }
    memset(load, 0, sizeof *load);
    load->pipe = ends[0];
    load->process = process;
    load->sheet = wish->sheet;
    load->image = wish->image;
    load->file = wish->file;
    load->request = wish->request;
    if (wish->image) wish->image->state = ImageLoading;
    if (wish->file) wish->file->state = FileLoading;
    if (wish->request) wish->request->isStarted = 1;
    return load;
}

static Load *startLoad(const Wish *wish) {
    int index = 0;
    while (index < together && loads[index].pipe) index++;
    return index == together ? NULL : startLoadIn(&loads[index], wish);
}

static void endLoad(Load *load) {
    if (!load->pipe) return;
    close(load->pipe);
    kill(load->process, SIGKILL);   // it may have ended already
    waitpid(load->process, NULL, 0);
    freeBuffer(&load->bytes);
    freeBuffer(&load->cookies);
    freeBuffer(&load->headers);
    if (load->file && load->file->state == FileLoading) load->file->state = FileWanted;
    if (load->request) load->request->isStarted = 0;
    if (load->image && load->image->state == ImageLoading) load->image->state = ImageWanted;    // perhaps later
    memset(load, 0, sizeof *load);
}

static size_t pictureBytes;         // that the page in sight has

// Whether there is memory for so much more, and some left after that.
static int isRoomFor(size_t size) {
    struct X51SystemInformation system;
    return pictureBytes + size <= PICTURE_BYTES && x51SystemInformation(&system) >= 0 && size < system.freeMemoryBytes / 2;
}

// Takes what has come; whether that is all.
static int continueLoad(Load *load) {
    static char bytes[16384];
    int count = (int)read(load->pipe, bytes, sizeof bytes), used = 0;
    if (count <= 0) {
        if (load->answerCount < sizeof load->answer) load->answer.status = -X51ErrorConnectionLost;
        return 1;
    }
    if (load->answerCount < sizeof load->answer) {
        size_t missing = sizeof load->answer - load->answerCount;
        used = (size_t)count < missing ? count : (int)missing;
        memcpy((char *)&load->answer + load->answerCount, bytes, (size_t)used);
        load->answerCount += (size_t)used;
        if (load->answerCount == sizeof load->answer && load->answer.size) {
            if (!isRoomFor(load->answer.size)) { load->answer.status = -X51ErrorOutOfMemory; return 1; }
            reserveBuffer(&load->bytes, load->answer.size);
        }
    }
    if (used < count && load->cookies.length < load->answer.cookieBytes) {
        size_t missing = load->answer.cookieBytes - load->cookies.length, portion = (size_t)(count - used) < missing ? (size_t)(count - used) : missing;
        addToBuffer(&load->cookies, bytes + used, portion);
        used += (int)portion;
    }
    if (used < count && load->headers.length < load->answer.headerBytes) {
        size_t missing = load->answer.headerBytes - load->headers.length, portion = (size_t)(count - used) < missing ? (size_t)(count - used) : missing;
        addToBuffer(&load->headers, bytes + used, portion);
        used += (int)portion;
    }
    addToBuffer(&load->bytes, bytes + used, (size_t)(count - used));
    return load->bytes.length > LARGEST_FILE;
}

// MARK: - The page

static const char startPage[] =
    "<!DOCTYPE html><title>Start</title><style>body{max-width:560px;margin:60px auto;padding:0 20px;line-height:1.5;color:#1b2433;background:#f6f8fb}"
    "h1{margin-bottom:0}.quiet{color:#67758a}.card{background:#fff;border:1px solid #d5dbe5;border-radius:8px;padding:2px 20px;margin:24px 0}</style>"
    "<h1>X51 Browser</h1><p class=quiet>This page was laid out and drawn by X51 itself.</p>"
    "<div class=card><p>Type an address above, words to search for, or the path of a file on this computer.</div>"
    "<ul><li><a href=\"https://example.com/\">example.com</a><li><a href=\"http://info.cern.ch/hypertext/WWW/TheProject.html\">The first web page there was</a>"
    "<li><a href=\"https://frogfind.com/\">FrogFind</a>, a search engine for small browsers</ul>"
    "<p class=quiet>Pages can have text, links, pictures, lists, tables, style sheets, forms and scripts.</p>";

typedef struct { char address[ADDRESS_LIMIT]; double scroll; Submission form; unsigned page; } Visit;      // form: what was sent to get there; without a kind: nothing. page: scripts can give one several addresses
enum Going { GoingOn, GoingBack, GoingForward, GoingAgain, GoingOver };     // over: in place of the page that led there by itself

static Document *document, *arriving;   // the one in sight; the one whose style sheets are still on their way
static Page page;
static double scroll;
static int width = 640, height = 480, scale = 1;
static int isStale = 1, isAnnounced;    // the picture; whether the Browser knows
static Visit history[HISTORY_LIMIT];
static int visitCount, visit = -1;
static enum Going going;
static char arrivingAddress[ADDRESS_LIMIT], arrivingFrom[ADDRESS_LIMIT];
static Submission arrivingForm;         // what is sent for it, as in a Visit
static uint32_t moveTime;               // when the page leads on by itself; 0: it does not
static int selfMoves;
static ChoiceList choices;              // the open one
static Item *itemOf(const Node *node);
static void setFocus(Node *node, int hasRing);
static void follow(const char *reference, enum Going how);
static int isStopped;                   // no more pictures are wanted
static int isSettling;                  // nobody has scrolled yet: the page stays where it was opened while pictures come
static uint32_t lastLayout;             // how long that took
static uint32_t layoutTime;             // when it is laid out again, for pictures that came; 0: not at all
static Scripts *scripts;                // of the page in sight, or NULL
static unsigned pageNumber;             // of the page in sight
static int runsScripts = 1, isComplete; // whether they are to run; whether they were told that the page is all there
static uint32_t shownTime, changeTime;  // when the page came, and when it is drawn again after what scripts did to it; 0: not at all
static int hasScrolled;                 // which they have not been told
static Request *requests;               // of scripts
static const ScriptEvent plainEvent;

// What scripts want done with the page itself. It is done when none of them is running.
static struct { enum { WantNothing, WantLead, WantMove, WantSend } what; char address[ADDRESS_LIMIT]; int isInstead, steps; } wanted;
static int isInScript;                  // what follows comes from one that clicks on something

static int tell(Node *node, const char *kind) { return tellScripts(scripts, node, kind, &plainEvent); }

static void showAgain(void) {
    isStale = 1;
    if (!isAnnounced) say(X51WebPictureReady, 0, "");
    isAnnounced = 1;
}

static void scrollTo(double place) {
    double most = page.height - height;
    if (place > most) place = most;
    if (place < 0) place = 0;
    place = floor(place + 0.5);
    if (place == scroll) return;
    scroll = place;
    hasScrolled = 1;
    showAgain();
}

// Lays the page out as it is now. Scripts may have changed it, and then it has no styles yet.
static void arrange(void) {
    uint32_t start = x51Milliseconds();
    layoutTime = changeTime = 0;
    updateStyles(document, width, height);
    layOutDocument(document, width, height, &page);
    lastLayout = x51Milliseconds() - start;
    lookAgain(scripts);
}

static void layOut(void) {
    document->scale = scale;
    styleDocument(document, width, height);
    arrange();
}

// After scripts have run.
static void showChanges(void) {
    if (!document->wantsLayout && !document->wantsStyles && !document->hasMovedSheets && !document->hasMovedControls) { changeTime = 0; return; }
    if (page.focus && !isInDocument(document, page.focus)) page.focus = NULL;
    if (choices.rows) closeChoices(&choices);
    int hasTitle = document->hasMovedSheets;
    arrange();
    scrollTo(scroll);
    if (hasTitle) { char title[200]; writePlainText(document->title, title, sizeof title); if (title[0]) say(X51WebTitle, 0, title); }
    showAgain();
}

static void goToMark(const char *address) {
    char name[256];
    const char *mark = strchr(address, '#');
    if (!mark || !mark[1]) return;
    size_t length = 0;
    for (mark++; *mark && length + 1 < sizeof name; mark++) {
        if (*mark == '%' && isxdigit((unsigned char)mark[1]) && isxdigit((unsigned char)mark[2])) { char digits[3] = { mark[1], mark[2], 0 }; name[length++] = (char)strtoul(digits, NULL, 16); mark += 2; }
        else name[length++] = *mark;
    }
    name[length] = 0;
    Node *node = nodeWithIdentity(document, name);
    if (node) scrollTo(node->top); else if (strcmp(name, "top") == 0) scrollTo(0);
}

// Pictures have come, and other things move for them. What was in sight stays there.
static void makeRoom(void) {
    Node *first = NULL;
    double before = 0;
    for (int index = 0; index < page.count && scroll > 0 && !isSettling && !first; index++) {
        const Item *item = &page.items[index];
        if ((item->kind == ItemText || item->kind == ItemImage) && !item->isFixed && item->y >= scroll) { first = item->node; before = item->y; }
    }
    arrange();
    if (first) {
        double place = scroll;
        for (int index = 0; index < page.count; index++) if (page.items[index].node == first) { place += page.items[index].y - before; break; }
        scrollTo(place);
    } else if (isSettling) { if (going == GoingOn) goToMark(history[visit].address); else scrollTo(history[visit].scroll); }
    scrollTo(scroll);
    showAgain();
}

static void tellVisit(void) {
    say(X51WebAddress, 0, history[visit].address);
    say(X51WebHistory, (visit > 0 ? 1 : 0) | (visit + 1 < visitCount ? 2 : 0), "");
}

static void addVisit(const char *address, int isSamePage) {
    if (visit >= 0) history[visit].scroll = scroll;
    if (going == GoingOn && !(visit >= 0 && strcmp(history[visit].address, address) == 0)) {
        for (int index = visit + 1; index < visitCount; index++) freeBuffer(&history[index].form.body);
        if (visit + 1 == HISTORY_LIMIT) { freeBuffer(&history[0].form.body); memmove(history, history + 1, (size_t)visit-- * sizeof history[0]); }
        visitCount = ++visit + 1;
        memset(&history[visit], 0, sizeof history[visit]);
    }
    if (going == GoingBack) visit--;
    if (going == GoingForward) visit++;
    if (visit < 0) { visit = 0; visitCount = 1; }
    strlcpy(history[visit].address, address, sizeof history[visit].address);
    history[visit].page = pageNumber;
    if (isSamePage) return;
    freeBuffer(&history[visit].form.body);
    history[visit].form = arrivingForm;
    memset(&arrivingForm, 0, sizeof arrivingForm);
}

// A page is there with its text, and complete with its pictures.
static void tellProgress(void) {
    int all = 0, done = 0;
    for (const Image *image = document->images; image && all < PICTURE_LIMIT; image = image->next, all++) done += image->state == ImageHere || image->state == ImageFailed;
    say(X51WebProgress, all == done || isStopped ? 100 : (uint32_t)(60 + 39 * done / all), "");
}

// Everything it needs is here: it takes the place of the page in sight.
static void beginScripts(void);
static void writeStore(void);
static void endRequests(void);
static void forgetPointer(void);
static Node *pressed;                   // what the button went down on, that does something
static enum { HoldNothing, HoldScroller, HoldField, HoldText } hold;
static void showArriving(void) {
    char title[200];
    closeChoices(&choices);
    tellWindow(scripts, "pagehide");
    writeStore();
    endRequests();
    endScripts(scripts);
    scripts = NULL;
    wanted.what = WantNothing;
    forgetPointer();
    pageNumber++;
    isComplete = 0;
    changeTime = 0;
    shownTime = x51Milliseconds();
    freeDocument(document);
    pictureBytes = 0;
    document = arriving;
    arriving = NULL;
    isStopped = 0;
    page.focus = NULL;
    page.hasRing = page.isSelected = 0;
    addVisit(arrivingAddress, 0);
    layOut();
    scroll = 0;
    if (going == GoingOn) goToMark(arrivingAddress); else scrollTo(history[visit].scroll);
    isSettling = 1;
    for (Control *control = document->controls; control; control = control->next) if (attributeOf(control->node, "autofocus") && !isDisabled(control->node) && itemOf(control->node)) { page.focus = control->node; break; }
    if (document->nextAddress && selfMoves < SELF_MOVE_LIMIT) moveTime = (x51Milliseconds() + (uint32_t)((document->nextDelay > 3600 ? 3600 : document->nextDelay) * 1000)) | 1;
    writePlainText(document->title, title, sizeof title);
    if (!title[0]) writePlainText(arrivingAddress, title, sizeof title);
    say(X51WebTitle, 0, title);
    tellVisit();
    tellProgress();
    showAgain();
    beginScripts();
}

// Fetches what the page in sight wants to show, unless another one is on its way.
static void fetchPictures(void) {
    int count = 0;
    if (!document || arriving || isStopped) return;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && !loads[index].image && !loads[index].request) return;
    for (Image *image = document->images; image && count < PICTURE_LIMIT; image = image->next, count++) {
        if (image->state == ImageWanted && !startLoad(&(Wish){ .address = image->address, .from = history[visit].address, .image = image })) return;
    }
}

static void finishPicture(Load *load) {
    Image *image = load->image;
    size_t length = load->bytes.length;
    Bitmap bitmap;
    image->state = load->answer.status == -X51ErrorConnectionLost && ++image->tries < TRY_LIMIT ? ImageWanted : ImageFailed;
    if (load->answer.status == 200 && length > sizeof bitmap && length == load->answer.size) {
        memcpy(&bitmap, load->bytes.bytes + length - sizeof bitmap, sizeof bitmap);
        bitmap.pixels = (uint32_t *)load->bytes.bytes;      // which are its beginning, and now the picture's
        memset(&load->bytes, 0, sizeof load->bytes);
        image->bitmap = bitmap;
        image->state = ImageHere;
        pictureBytes += length;
    }
    // Where it had its room already it only has to be drawn.
    uint32_t pause = lastLayout * 4 > LAYOUT_PAUSE ? lastLayout * 4 : LAYOUT_PAUSE;
    if ((image->state == ImageFailed ? image->isContent : image->movesPage) && !layoutTime) layoutTime = (x51Milliseconds() + pause) | 1;
    endLoad(load);
    if (image->state != ImageWanted) tellPicture(scripts, image);
    tellProgress();
    showAgain();
}

// Fetches the sheets a document still needs. 1: they are all here.
static int fetchSheets(Document *wanting, const char *pageAddress) {
    char address[ADDRESS_LIMIT];
    int count = 0;
    for (SheetSource *sheet = wanting->sheets; sheet; sheet = sheet->next) {
        count += sheet->tries > 0;
        if (sheet->text || sheet->isLoading || sheet->tries >= TRY_LIMIT || (sheet->tries && !sheet->isLost) || count >= LOAD_LIMIT || (sheet->media && isSameWord(sheet->media, "print"))) continue;
        if (sheet->address) strcpy(address, sheet->address);
        else if (!resolveAddress(wanting->address, attributeOf(sheet->link, "href"), address, sizeof address)) continue;
        // A page that came safely takes nothing that did not.
        int isWeb = strncmp(address, "https://", 8) == 0 || (strncmp(address, "http://", 7) == 0 && strncmp(pageAddress, "https:", 6) != 0);
        if (!isWeb && !(strncmp(address, "file:", 5) == 0 && strncmp(pageAddress, "file:", 5) == 0)) continue;
        if (!startLoad(&(Wish){ .address = address, .from = pageAddress, .sheet = sheet })) return 0;       // when one of the others is here
        sheet->address = copyToPool(&wanting->pool, address, strlen(address));
        sheet->isLoading = 1;
        if (sheet->link) sheet->reference = attributeOf(sheet->link, "href");
        sheet->tries++;
    }
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && loads[index].sheet) return 0;
    return 1;
}

static void fetchForArriving(void) { if (fetchSheets(arriving, arrivingAddress)) showArriving(); }

static void stopAll(void) {
    for (int index = 0; index < TOGETHER; index++) if (!loads[index].request) endLoad(&loads[index]);     // what scripts asked for goes on until another page is here
    freeDocument(arriving);
    arriving = NULL;
}

static void takeDocument(Document *taken) {
    char base[ADDRESS_LIMIT];
    arriving = taken;
    if (!arriving->base || !resolveAddress(arrivingAddress, arriving->base, base, sizeof base)) strcpy(base, arrivingAddress);
    arriving->address = copyToPool(&arriving->pool, base, strlen(base));
    for (SheetSource *sheet = arriving->sheets; sheet; sheet = sheet->next) if (sheet->text) findImports(arriving, sheet);
    fetchForArriving();
}

static void addEscaped(Buffer *text, const char *added) {
    for (; *added; added++) {
        if (*added == '<') addToBuffer(text, "&lt;", 4);
        else if (*added == '&') addToBuffer(text, "&amp;", 5);
        else if (*added == '"') addToBuffer(text, "&quot;", 6);
        else addToBuffer(text, added, 1);
    }
}

static void showFailure(int status, const char *problem) {
    Buffer text = { 0 };
    const char *reason = problem[0] ? problem : status == -X51ErrorNotFound ? "There is nothing of that name." : status < 0 ? strerror(-status) : "The server sent nothing.";
    static const char head[] = "<!DOCTYPE html><title>Not found</title><body style=\"margin:80px;color:#1b2433;background:#f6f8fb\"><h2>This page did not open</h2><p>";
    addToBuffer(&text, head, strlen(head));
    addEscaped(&text, reason);
    addToBuffer(&text, "<p style=\"color:#67758a\">", 25);
    addEscaped(&text, arrivingAddress);
    takeDocument(readDocument(text.bytes, text.length, "utf-8"));
    freeBuffer(&text);
}

// `from` is the page whose link or form leads there, or "". The form is taken over; NULL: there is none.
static void navigate(const char *address, enum Going how, int isGuess, const char *from, Submission *form) {
    char wanted[ADDRESS_LIMIT];
    strlcpy(wanted, address, sizeof wanted);
    strlcpy(arrivingFrom, from, sizeof arrivingFrom);
    stopAll();
    closeChoices(&choices);
    moveTime = 0;
    freeBuffer(&arrivingForm.body);
    memset(&arrivingForm, 0, sizeof arrivingForm);
    if (form) { arrivingForm = *form; memset(&form->body, 0, sizeof form->body); }
    size_t length = strcspn(wanted, "#");
    // Only another place on the same page.
    if (how != GoingAgain && !form && document && visit >= 0 && strcspn(history[visit].address, "#") == length && strncmp(wanted, history[visit].address, length) == 0 && (how != GoingOn || wanted[length])) {
        going = how;
        addVisit(wanted, 1);
        if (how == GoingOn) goToMark(wanted); else scrollTo(history[visit].scroll);
        tellVisit();
        tellProgress();
        moveScripts(scripts, wanted, "hashchange");
        return;
    }
    going = how;
    strcpy(arrivingAddress, wanted);
    say(X51WebProgress, 10, "");
    readCookies();
    if (strncmp(wanted, "about:", 6) == 0) takeDocument(readDocument(startPage, strlen(startPage), "utf-8"));
    else if (!startLoad(&(Wish){ .address = wanted, .from = arrivingFrom, .isGuess = isGuess, .form = form ? &arrivingForm : NULL })) showFailure(-X51ErrorOutOfMemory, "");
}

// MARK: - Questions, which the Browser asks

static enum { AskNothing, AskUnsafe, AskAgain } asked;
static Submission waitingForm;          // until there is an answer
static enum Going waitingWay;

static void visitAgain(int number, enum Going how) {
    if (how != GoingAgain && document && history[number].page == pageNumber) { // scripts have only called this page something else
        char address[ADDRESS_LIMIT];
        int isMark = strcspn(history[number].address, "#") == strcspn(history[visit].address, "#") && strncmp(history[number].address, history[visit].address, strcspn(history[visit].address, "#")) == 0;
        strcpy(address, history[number].address);
        stopAll();
        going = how;
        addVisit(address, 1);
        tellVisit();
        tellProgress();
        moveScripts(scripts, address, "popstate");
        if (isMark) scrollTo(history[visit].scroll);
        return;
    }
    if (!history[number].form.kind[0]) { navigate(history[number].address, how, 0, "", NULL); return; }
    asked = AskAgain;
    waitingWay = how;
    say(X51WebQuestion, 1, "This page came of a form. Send it again?");
}

static void sendWaiting(void) {
    if (isInScript) { wanted.what = WantSend; return; }
    char from[ADDRESS_LIMIT];
    strcpy(from, history[visit].address);
    navigate(waitingForm.address, GoingOn, 0, from, waitingForm.isPost ? &waitingForm : NULL);
    freeBuffer(&waitingForm.body);
}

static void hearAnswer(int isYes) {
    int what = asked;
    asked = AskNothing;
    if (what == AskUnsafe) { if (isYes) sendWaiting(); else freeBuffer(&waitingForm.body); }
    if (what == AskAgain && isYes) {
        int number = waitingWay == GoingBack ? visit - 1 : waitingWay == GoingForward ? visit + 1 : visit;
        if (number < 0 || number >= visitCount) return;
        Submission again = history[number].form;
        memset(&again.body, 0, sizeof again.body);
        addToBuffer(&again.body, history[number].form.body.bytes, history[number].form.body.length);
        // It is the same site's form as before.
        char address[ADDRESS_LIMIT];
        strcpy(address, history[number].address);
        navigate(address, waitingWay, 0, address, &again);
    }
}

static void saveFile(Load *load) {
    char path[ADDRESS_LIMIT], name[96];
    strlcpy(path, load->answer.address, sizeof path);
    path[strcspn(path, "?#")] = 0;
    writePlainText(strrchr(path, '/') + 1, name, sizeof name);
    for (char *letter = name; *letter; letter++) if (*letter == '/') *letter = '-';
    say(X51WebDownload, 0, name);
    freeBuffer(&download.bytes);
    download.sent = 0;
    download.bytes = load->bytes;
    memset(&load->bytes, 0, sizeof load->bytes);
}

static void finishFile(Load *load) {
    ScriptFile *file = load->file;
    int status = load->answer.status;
    if (status == -X51ErrorConnectionLost && ++file->tries < TRY_LIMIT) { endLoad(load); return; }
    file->state = status >= 200 && status < 300 ? FileHere : FileFailed;
    if (file->state == FileHere) { addToBuffer(&load->bytes, "", 0); file->text = load->bytes.bytes; file->length = load->bytes.length; memset(&load->bytes, 0, sizeof load->bytes); }
    endLoad(load);
}

static void dropRequest(Request *request) {
    Request **place = &requests;
    while (*place && *place != request) place = &(*place)->next;
    if (*place) *place = request->next;
    free(request->method);
    free(request->address);
    free(request->headers);
    freeBuffer(&request->body);
    free(request);
}

static void finishRequest(Load *load) {
    Request *request = load->request;
    Load done = *load;
    int number = request->number;
    memset(&load->bytes, 0, sizeof load->bytes);
    memset(&load->headers, 0, sizeof load->headers);
    addToBuffer(&done.bytes, "", 0);
    addToBuffer(&done.headers, "", 0);
    endLoad(load);
    dropRequest(request);
    answerScripts(scripts, number, done.answer.status, done.answer.address, done.headers.bytes, done.bytes.bytes, done.bytes.length);
    freeBuffer(&done.bytes);
    freeBuffer(&done.headers);
}

static void endRequests(void) {
    for (int index = 0; index < TOGETHER; index++) if (loads[index].request) endLoad(&loads[index]);
    while (requests) dropRequest(requests);
}

// All of it is here, or as much as there will be.
static void finishLoad(Load *load) {
    char kind[128], *charset;
    Document *taken = NULL;
    int status = load->answer.status;
    if (load->cookies.length) takeCookies(load->cookies.bytes);
    if (load->image) { finishPicture(load); return; }
    if (load->file) { finishFile(load); return; }
    if (load->request) { finishRequest(load); return; }
    if (load->sheet) {
        SheetSource *sheet = load->sheet;
        Document *owner = arriving ? arriving : document;
        sheet->isLoading = 0;
        sheet->isLost = status == -X51ErrorConnectionLost;
        if (status == 200) {
            sheet->text = copyToPool(&owner->pool, load->bytes.bytes ? load->bytes.bytes : "", load->bytes.length);
            if (load->answer.address[0]) sheet->address = copyToPool(&owner->pool, load->answer.address, strlen(load->answer.address));
            findImports(owner, sheet);
        }
        endLoad(load);
        if (arriving) { fetchForArriving(); return; }
        if (sheet->text) { document->hasOtherSheets = document->wantsLayout = 1; document->wantsStyles = ChangedAll; }  // one that a script has put in
        if (sheet->link) tell((Node *)sheet->link, sheet->text ? "load" : "error");
        return;
    }
    if (load->answer.address[0]) strcpy(arrivingAddress, load->answer.address);
    if (!load->answer.isPost) { freeBuffer(&arrivingForm.body); memset(&arrivingForm, 0, sizeof arrivingForm); }
    for (size_t index = 0; index < sizeof kind; index++) kind[index] = (char)tolower((unsigned char)load->answer.kind[index]);
    charset = strstr(kind, "charset=");
    if (charset) { charset += 8 + (charset[8] == '"'); charset[strcspn(charset, "\"; ")] = 0; }
    kind[strcspn(kind, "; ")] = 0;
    if (status >= 0 && load->bytes.length) {
        const char *bytes = load->bytes.bytes;
        size_t length = load->bytes.length;
        if (isAmong(kind, "text/html application/xhtml+xml") || (!kind[0] && bytes[strspn(bytes, " \r\n\t")] == '<')) taken = readDocument(bytes, length, charset);
        else if (!kind[0] || strncmp(kind, "text/", 5) == 0 || strstr(kind, "json") || strstr(kind, "xml") || strstr(kind, "javascript")) {
            const char *name = strrchr(arrivingAddress, '/');
            taken = readPlainText(bytes, length, name ? name + 1 : "");
        } else if (isAmong(kind, "image/png image/jpeg image/jpg image/gif image/webp")) { // a page with nothing else on it
            Buffer text = { 0 };
            const char *name = strrchr(arrivingAddress, '/');
            const char *const parts[] = { "<!DOCTYPE html><title>", NULL, "</title><style>body{margin:0;min-height:100vh;display:flex;background:#20262f}img{margin:auto;max-width:100%}</style><img src=\"", NULL, "\">" };
            for (int index = 0; index < 5; index++) if (parts[index]) addToBuffer(&text, parts[index], strlen(parts[index])); else addEscaped(&text, index == 1 ? (name ? name + 1 : "") : arrivingAddress);
            taken = readDocument(text.bytes, text.length, "utf-8");
            freeBuffer(&text);
        } else {
            saveFile(load);
            endLoad(load);
            say(X51WebProgress, 100, "");
            if (!document) { strcpy(arrivingAddress, "about:start"); takeDocument(readDocument(startPage, strlen(startPage), "utf-8")); }
            return;
        }
    }
    char problem[sizeof load->answer.problem];
    strcpy(problem, load->answer.problem);
    endLoad(load);
    if (!taken) { showFailure(status, problem); return; }
    say(X51WebProgress, 50, "");
    takeDocument(taken);
}

// MARK: - What the Browser says

// What was typed as an address: as it is, with https before it, a file, or words to search for.
static void goTo(const char *typed) {
    char address[ADDRESS_LIMIT];
    while (isBlank(*typed)) typed++;
    size_t length = strlen(typed);
    while (length && isBlank(typed[length - 1])) length--;
    int isGuess = 0, count = (int)length, hasSpace = memchr(typed, ' ', length) != NULL;
    const char *point = memchr(typed, '.', length);
    if (length + 64 > sizeof address) return;
    if (!length) strcpy(address, "about:start");
    else if (typed[0] == '/') snprintf(address, sizeof address, "file://%.*s", count, typed);
    else if (strncmp(typed, "http://", 7) == 0 || strncmp(typed, "https://", 8) == 0 || strncmp(typed, "file:///", 8) == 0 || strncmp(typed, "about:", 6) == 0) snprintf(address, sizeof address, "%.*s", count, typed);
    else if (!hasSpace && (point || strncmp(typed, "localhost", 9) == 0)) { snprintf(address, sizeof address, "https://%.*s", count, typed); isGuess = 1; }
    else {
        Buffer search = { 0 };
        addToBuffer(&search, "https://frogfind.com/?q=", 24);
        for (size_t index = 0; index < length && search.length + 8 < sizeof address; index++) {
            char code[4];
            snprintf(code, sizeof code, "%%%02X", (unsigned char)typed[index]);
            if (isalnum((unsigned char)typed[index])) addToBuffer(&search, &typed[index], 1); else addToBuffer(&search, code, 3);
        }
        strcpy(address, search.bytes);
        freeBuffer(&search);
    }
    char written[ADDRESS_LIMIT];
    navigate(resolveAddress(address, address, written, sizeof written) ? written : address, GoingOn, isGuess, "", NULL);
}

// This computer's files are none of the web's business.
static int mayLeadTo(const char *address) {
    int isFile = strncmp(address, "file:", 5) == 0, isAbout = strncmp(address, "about:", 6) == 0;
    return isFile ? strncmp(history[visit].address, "file:", 5) == 0 : isAbout || strncmp(address, "http://", 7) == 0 || strncmp(address, "https://", 8) == 0;
}

static void follow(const char *reference, enum Going how) {
    char address[ADDRESS_LIMIT], from[ADDRESS_LIMIT];
    if (!resolveAddress(reference[0] == '#' ? history[visit].address : document->address, reference, address, sizeof address) || !mayLeadTo(address)) return;
    if (isInScript) { wanted.what = WantLead; wanted.isInstead = 0; strcpy(wanted.address, address); return; }
    strcpy(from, history[visit].address);
    navigate(address, how, 0, from, NULL);
}

static void setSize(const struct X51WebMessage *message) {
    int oldWidth = width;
    double part = page.height > 0 ? scroll / page.height : 0;
    width = message->width < 64 ? 64 : message->width > 5120 ? 5120 : message->width;
    height = message->height < 64 ? 64 : message->height > 5120 ? 5120 : message->height;
    scale = message->value == 2 ? 2 : 1;
    closeChoices(&choices);
    if (!document) return;
    layOut();
    if (width != oldWidth) scrollTo(part * page.height); else scrollTo(scroll);
    showAgain();
    tellWindow(scripts, "resize");
}

static void takePicture(const struct X51WebMessage *message) {
    static uint32_t share;
    static char *memory;
    int isWanted = isStale || message->value;
    isAnnounced = 0;
    if (!memory || share != message->share) { // a window has one until its size changes
        if (memory) x51UnmapShare(memory);
        share = message->share;
        memory = x51MapShare(share);
    }
    say(X51WebPictureTaken, 0, "");
    if (!isWanted || !memory || message->width != width * scale || message->height != height * scale) return;
    Picture picture = { memory + message->byteOffset, message->bytesPerRow, message->width, message->height, scale };
    paintPage(&page, scroll, &picture);     // white, before there is one
    paintScroller(scrollerOf(&page, scroll, height), &picture);
    paintChoices(&choices, &picture);
    isStale = 0;
    Said *said = firstSaid;
    while (said->next) said = said->next;
    said->message.width = message->width;
    said->message.height = message->height;
}

static int pointerX, pointerY;

// Scrolls what is under the pointer in the page, if it can still go that way.
static int scrollInside(double distance) {
    const Node *under = nodeAt(&page, pointerX, pointerY + scroll, scroll);
    Control *control = under ? under->control : NULL;
    if (control && isField(under) && (control->kind == ControlArea || control->rows)) {
        const Item *item = itemOf(under);
        double all = 0, line = fieldLineHeight(item->style), place;
        if (control->rows) for (Control *option = NULL; (option = optionAfter(control, option));) all += line;
        else { FieldLine next; for (fieldLineAt(item, 0, &next), all = line; next.next >= 0; all += line) fieldLineAt(item, next.next, &next); }
        place = control->scrolledDown + distance;
        if (place > all - item->height) place = all - item->height;
        if (place < 0) place = 0;
        if (place != control->scrolledDown) { control->scrolledDown = place; showAgain(); return 1; }
    }
    for (int index = page.count - 1; index >= 0; index--) {
        const Item *item = &page.items[index];
        double y = item->isFixed ? pointerY : pointerY + scroll;
        if (item->kind != ItemClip || item->node->scrollRange <= 0 || item->style->isHidden || pointerX < item->x || pointerX >= item->x + item->width || y < item->y || y >= item->y + item->height) continue;
        if (item->clip && (pointerX < item->clip->left || pointerX >= item->clip->right || y < item->clip->top || y >= item->clip->bottom)) continue;
        Node *node = item->node;
        double place = node->scrolled + distance;
        place = place < 0 ? 0 : place > node->scrollRange ? node->scrollRange : place;
        if (place == node->scrolled) continue;
        node->scrolled = place;
        arrange();
        showAgain();
        tell(node, "scroll");
        return 1;
    }
    return 0;
}

// MARK: - What keys go to

static Item *itemOf(const Node *node) { // of a field, or the first thing that is seen of something else
    int isWhole = isField(node);
    for (int index = 0; index < page.count; index++) {
        Item *item = &page.items[index];
        if (item->style->isHidden || item->kind > ItemText || (isWhole && item->kind != ItemField)) continue;
        const Node *around = item->node;
        while (around && around != node) around = isWhole ? NULL : around->parent;
        if (around) return item;
    }
    return NULL;
}

static Control *focusedControl(void) { return page.focus ? page.focus->control : NULL; }
static Control *typedControl(void) { Control *control = focusedControl(); return control && isTyped(control) ? control : NULL; }

static Buffer valueBefore;              // of the field that is typed in, when that began

static void setFocus(Node *node, int hasRing) {
    Node *before = (Node *)page.focus;
    if (node != page.focus || hasRing != page.hasRing) showAgain();
    page.focus = node;
    page.hasRing = hasRing;
    if (!scripts || node == before) return;
    if (before) {
        Control *control = before->control;
        if (control && isTyped(control) && valueBefore.bytes && strcmp(valueBefore.bytes, control->value.bytes) != 0) tell(before, "change");
        tellScripts(scripts, before, "blur", &(ScriptEvent){ .other = node });
        tellScripts(scripts, before, "focusout", &(ScriptEvent){ .other = node });
    }
    if (page.focus != node || !node) return;    // they have changed it again
    freeBuffer(&valueBefore);
    if (node->control && isTyped(node->control)) addToBuffer(&valueBefore, node->control->value.bytes, node->control->value.length);
    tellScripts(scripts, node, "focus", &(ScriptEvent){ .other = before });
    tellScripts(scripts, node, "focusin", &(ScriptEvent){ .other = before });
}

static void bringIntoSight(const Item *item) {
    if (!item || item->isFixed) return;
    double top = item->kind == ItemText ? item->y - ascentOf(&item->style->font) : item->y, tall = item->kind == ItemText ? item->style->font.size * 1.2 : item->height;
    if (top < scroll + 8 || top + tall > scroll + height - 8) scrollTo(top - (height - tall) / 2);
}

// After something was typed, or the caret moved.
static void showField(void) {
    const Item *item = itemOf(page.focus);
    if (item) { showCaret(item); bringIntoSight(item); }
    showAgain();
}

static int takesFocus(const Node *node) {
    const Control *control = node->control;
    if (control) return control->kind != ControlOption && control->kind != ControlHidden && control->kind != ControlFile && !isDisabled(node);
    return (strcmp(node->name, "a") == 0 && attributeOf(node, "href")) || strcmp(node->name, "summary") == 0;
}

static void moveFocus(int isForward) {
    Node *before = NULL, *found = NULL, *start = (Node *)page.focus;
    if (isForward) {
        for (Node *node = start ? nodeAfter(start, document->root) : document->root; node && !found; node = nodeAfter(node, document->root)) if (takesFocus(node) && itemOf(node)) found = node;
    } else {
        for (Node *node = document->root; node && node != start; node = nodeAfter(node, document->root)) if (takesFocus(node)) before = node;
        while (before && !itemOf(before)) { // back to one that is seen
            Node *earlier = NULL;
            for (Node *node = document->root; node != before; node = nodeAfter(node, document->root)) if (takesFocus(node)) earlier = node;
            before = earlier;
        }
        found = before;
    }
    setFocus(found, 1);     // after the last there is none, and then the first again
    if (!found) return;
    Control *control = typedControl();
    if (control) { control->anchor = 0; control->caret = (int)control->value.length; }
    bringIntoSight(itemOf(found));
}

// MARK: - Clicks

// The nearest thing around that does something.
static Node *thingAt(Node *node) {
    for (; node; node = node->parent) {
        if (node->control && node->control->kind != ControlOption) return node;
        if (isAmong(node->name, "label summary") || (strcmp(node->name, "a") == 0 && attributeOf(node, "href"))) return node;
    }
    return NULL;
}

static void sendForm(Node *form, Control *button, int x, int y) {
    if (!form) return;
    Control *missing = attributeOf(form, "novalidate") || (button && attributeOf(button->node, "formnovalidate")) ? NULL : missingAnswer(document, form);
    if (missing) {
        setFocus(missing->node, 1);
        bringIntoSight(itemOf(missing->node));
        say(X51WebQuestion, 0, missing->kind == ControlCheck || missing->kind == ControlRadio || missing->kind == ControlChoice ? "Something has to be chosen here first." : "Something has to be filled in here first.");
        return;
    }
    if (tellScripts(scripts, form, "submit", &(ScriptEvent){ .other = button ? button->node : NULL })) return;
    freeBuffer(&waitingForm.body);
    if (!submitForm(document, form, button, x, y, history[visit].address, &waitingForm) || !mayLeadTo(waitingForm.address)) { freeBuffer(&waitingForm.body); return; }
    if (strncmp(history[visit].address, "https:", 6) == 0 && strncmp(waitingForm.address, "http:", 5) == 0) {
        asked = AskUnsafe;
        say(X51WebQuestion, 1, "This form is sent unencrypted; others could read it. Send it?");
        return;
    }
    sendWaiting();
}

static void changeLooks(Node *changed, Node *other) { // after a change styles may depend on; other: a second one, or NULL
    noteStyles(document, changed);
    if (other) noteStyles(document, other);
    arrange();
    scrollTo(scroll);
    showAgain();
}

static void openChoice(Control *control) {
    const Item *item = itemOf(control->node);
    if (!item) return;
    double y = item->isFixed ? item->y : item->y - scroll, edge = 4;
    openChoices(&choices, control, item->x - 8, y - edge, item->width + 16, item->height + 2 * edge, width, height);
    showAgain();
}

static void clickNode(Node *target, int x, int y, int clicks, int modifiers);

// What comes of a click on it, or of a key that stands for one.
static void activate(Node *node, int x, int y) {
    Control *control = node->control;
    if (strcmp(node->name, "label") == 0) {
        control = controlOfLabel(document, node);
        if (!control) return;
        node = control->node;
        if (isTyped(control)) { if (!isDisabled(node)) { setFocus(node, 0); showField(); } return; }
        clickNode(node, x, y, 0, 0);
        return;
    }
    if (strcmp(node->name, "summary") == 0) {
        Node *details = node->parent;
        if (!details || strcmp(details->name, "details") != 0) return;
        setAttribute(document, details, "open", attributeOf(details, "open") ? NULL : "");
        changeLooks(details, NULL);
        tell(details, "toggle");
        return;
    }
    if (!control) {
        const char *reference = attributeOf(node, "href");
        if (reference && strncmp(reference, "javascript:", 11) == 0) runLink(scripts, reference + 11);
        else if (reference) follow(reference, GoingOn);
        return;
    }
    if (isDisabled(node)) return;
    const char *named = attributeOf(node, "form");
    Node *form = named ? nodeWithIdentity(document, named) : control->form;
    switch (control->kind) {
    case ControlCheck: case ControlRadio: break;     // clickNode has done it
    case ControlChoice: if (!control->rows) openChoice(control); break;
    case ControlSend: sendForm(form, control, 0, 0); break;
    case ControlPicture: {
        const Item *item = itemOf(node);
        sendForm(form, control, item ? (int)(x - item->x) : 0, item ? (int)(y - (item->isFixed ? item->y : item->y - scroll)) : 0);
        break;
    }
    case ControlReset: if (form && !tell(form, "reset")) { resetForm(document, form); changeLooks(document->root, NULL); } break;
    default: break;
    }
}

// A click as scripts see it, and then what comes of it if they do not mind. A box is checked before
// they hear of it, and is not if they do mind.
static void clickNode(Node *target, int x, int y, int clicks, int modifiers) {
    Node *thing = thingAt(target);
    Control *control = thing ? thing->control : NULL, *before = NULL;
    int isBox = control && (control->kind == ControlCheck || control->kind == ControlRadio) && !isDisabled(thing), wasOn = isBox && control->isOn;
    if (control && isDisabled(thing)) return;
    if (isBox) before = check(document, control);
    int isPrevented = tellScripts(scripts, target, "click", &(ScriptEvent){ .x = x, .y = y, .clicks = clicks, .modifiers = modifiers });
    if (isBox) {
        if (isPrevented) { control->isOn = wasOn; if (before) before->isOn = 1; }
        if (document->hasCheckRules) changeLooks(thing, before ? before->node : NULL); else showAgain();
        if (!isPrevented && control->isOn != wasOn) { tell(thing, "input"); tell(thing, "change"); }
        return;
    }
    if (!isPrevented && thing) activate(thing, x, y);
}

static void tellChoice(Control *choice) { tell(choice->node, "input"); tell(choice->node, "change"); }

static void takeChoice(int row) {
    Control *option = choices.rows[row].option, *choice = choices.choice;
    int wasOn = option && option->isOn;
    if (option) chooseOption(option);
    closeChoices(&choices);
    showAgain();
    if (option && (!wasOn || choice->isMultiple)) tellChoice(choice);
}

static void scrollChoices(int lines) {
    int most = choices.count - choices.visible;
    choices.first += lines > 0 ? (lines + 2) / 3 : (lines - 2) / 3;
    if (choices.first > most) choices.first = most;
    if (choices.first < 0) choices.first = 0;
    showAgain();
}

static double grip;                     // where the scroller is held
static int pressX, pressY;

static Node *over, *pressedOn;          // what the pointer is over, and what the button went down on, for scripts

static void forgetPointer(void) { pressed = over = pressedOn = NULL; hold = HoldNothing; }

static int tellPointer(Node *node, const char *kind, int x, int y, int clicks, Node *other) { return tellScripts(scripts, node, kind, &(ScriptEvent){ .x = x, .y = y, .clicks = clicks, .other = other }); }

// The element there; of what is drawn last. Everything else is the page's body.
static Node *elementAt(int x, int y) {
    Node *node = nodeAt(&page, x, y + scroll, scroll);
    while (node && (node->kind != NodeElement || !node->name[0])) node = node->parent;
    return node ? node : document->body;
}

static void tellMove(int x, int y, int isHeld) {
    Node *node = elementAt(x, y), *old = over;
    if (!scripts) return;
    if (old && !isInDocument(document, old)) old = NULL;
    if (node != old) {
        over = node;
        if (old) {
            tellPointer(old, "mouseout", x, y, 0, node);
            for (Node *left = old; left; left = left->parent) { const Node *around = node; while (around && around != left) around = around->parent; if (around) break; tellPointer(left, "mouseleave", x, y, 0, node); }
        }
        tellPointer(node, "mouseover", x, y, 0, old);
        for (Node *entered = node; entered; entered = entered->parent) { const Node *around = old; while (around && around != entered) around = around->parent; if (around) break; tellPointer(entered, "mouseenter", x, y, 0, old); }
    }
    tellPointer(node, "pointermove", x, y, isHeld, NULL);
    tellPointer(node, "mousemove", x, y, isHeld, NULL);
}

static void pressButton(int x, int y, int clicks) {
    Scroller scroller = scrollerOf(&page, scroll, height);
    pressed = NULL;
    hold = HoldNothing;
    pressX = x; pressY = y;
    if (choices.rows) {
        int row = choiceAt(&choices, x, y);
        if (row >= 0) takeChoice(row);
        else if (x < choices.x || x >= choices.x + choices.width || y < choices.y || y >= choices.y + choices.height) { closeChoices(&choices); showAgain(); }
        return;
    }
    if (scroller.height > 0 && x >= width - SCROLLER_WIDTH) {
        if (y >= scroller.top && y < scroller.top + scroller.height) { grip = y - scroller.top; hold = HoldScroller; }
        else scrollTo(scroll + (y < scroller.top ? -0.9 : 0.9) * height);
        return;
    }
    if (scripts) {
        pressedOn = elementAt(x, y);
        tellPointer(pressedOn, "pointerdown", x, y, clicks, NULL);
        if (tellPointer(pressedOn, "mousedown", x, y, clicks, NULL)) return;
        showChanges();
    }
    Node *node = thingAt(nodeAt(&page, x, y + scroll, scroll));
    Control *control = node ? node->control : NULL;
    if (page.isSelected) { page.isSelected = 0; showAgain(); }
    if (control && isField(node) && !isDisabled(node) && (isTyped(control) || control->rows)) {
        const Item *item = itemOf(node);
        double fromTop = item ? y - (item->isFixed ? item->y : item->y - scroll) : 0;
        setFocus(node, 0);
        if (!item) return;
        if (control->rows) { // the options are in it
            int row = (int)((fromTop - fieldTop(item)) / fieldLineHeight(item->style));
            Control *option = optionAfter(control, NULL);
            while (option && row-- > 0) option = optionAfter(control, option);
            if (option) { chooseOption(option); showAgain(); tellChoice(control); }
            return;
        }
        control->isTyping = 0;
        control->caret = control->anchor = fieldPlaceAt(item, x - item->x, fromTop);
        if (clicks == 2) { control->anchor = placeBeside(control, placeBeside(control, control->caret, 1, 0), 0, 1); control->caret = placeBeside(control, control->anchor, 1, 1); }
        if (clicks > 2) { control->anchor = 0; control->caret = (int)control->value.length; }
        hold = HoldField;
        showAgain();
        return;
    }
    pressed = node;
    setFocus(node && takesFocus(node) && control ? node : NULL, 0);
    if (control) return;
    TextPlace place = textPlaceAt(&page, x, y + scroll, scroll);
    if (place.number < 0) return;
    if (clicks > 1 && !node) { selectAround(&page, place, clicks > 2); showAgain(); return; }
    page.selection[0] = page.selection[1] = place;
    hold = HoldText;
}

static void moveButton(int x, int y) {
    Scroller scroller = scrollerOf(&page, scroll, height);
    if (hold == HoldScroller && height > scroller.height) scrollTo((y - grip) / (height - scroller.height) * (page.height - height));
    if (hold == HoldField && page.focus) {
        const Item *item = itemOf(page.focus);
        Control *control = page.focus->control;
        int place = item ? fieldPlaceAt(item, x - item->x, y - (item->isFixed ? item->y : item->y - scroll)) : control->caret;
        if (place != control->caret) { control->caret = place; showCaret(item); showAgain(); }
    }
    if (hold == HoldText) {
        if (!page.isSelected && abs(x - pressX) < 4 && abs(y - pressY) < 4) return;
        if (y < 0) scrollTo(scroll - 24);
        if (y > height) scrollTo(scroll + 24);
        TextPlace place = textPlaceAt(&page, x, y + scroll, scroll);
        if (page.isSelected && place.number == page.selection[1].number && place.byte == page.selection[1].byte) return;
        page.selection[1] = place;
        page.isSelected = place.number != page.selection[0].number || place.byte != page.selection[0].byte;
        showAgain();
    }
}

static void usePointer(const struct X51WebMessage *message) {
    pointerX = message->x;
    pointerY = message->y;
    if (!document) return;
    if (message->kind == X51WebButtonDown) { pressButton(message->x, message->y, (int)message->value); return; }
    if (message->kind == X51WebPointerMoved) {
        int row = choiceAt(&choices, message->x, message->y);
        if (row >= 0 && row != choices.under) { choices.under = row; showAgain(); }
        if (message->value) moveButton(message->x, message->y);
        tellMove(message->x, message->y, message->value != 0);
        return;
    }
    Node *node = pressed;
    pressed = NULL;
    int isDrag = hold == HoldText && page.isSelected;
    hold = HoldNothing;
    Node *target = nodeAt(&page, message->x, message->y + scroll, scroll), *before = pressedOn;
    int isSame = node && thingAt(target) == node, clicks = message->value ? (int)message->value : 1;
    if (!scripts) { if (isSame && !isDrag) clickNode(node, message->x, message->y, 1, 0); return; }
    pressedOn = NULL;
    if (!before) return;        // it was not the page's
    target = elementAt(message->x, message->y);
    tellPointer(target, "pointerup", message->x, message->y, 1, NULL);
    tellPointer(target, "mouseup", message->x, message->y, 1, NULL);
    if (isDrag) return;
    // What the button went down on and came up on is clicked, or what is around both.
    for (; before; before = before->parent) { const Node *around = target; while (around && around != before) around = around->parent; if (around) break; }
    if (!before) return;
    clickNode(before == target || !before->parent ? target : before, message->x, message->y, clicks, 0);
    if (clicks == 2) tellPointer(target, "dblclick", message->x, message->y, 2, NULL);
}

// MARK: - Keys

enum { KeyReturn = 0x28, KeyEscape, KeyBackspace, KeyTab, KeySpace, KeyHome = 0x4A, KeyPageUp, KeyDelete, KeyEnd, KeyPageDown, KeyRight, KeyLeft, KeyDown, KeyUp, KeyEnter = 0x58 };

static ScriptEvent keyUp;
static char keyUpKey[16], keyUpCode[16];
static int hasKeyUp;

static int useKeyInChoices(uint32_t usage, const char *text) {
    if (!choices.rows) return 0;
    if (usage == KeyUp || usage == KeyDown) moveChoice(&choices, usage == KeyUp ? -1 : 1);
    else if (usage == KeyPageUp || usage == KeyPageDown) moveChoice(&choices, usage == KeyPageUp ? -choices.visible : choices.visible);
    else if (usage == KeyHome || usage == KeyEnd) moveChoice(&choices, usage == KeyHome ? -choices.count : choices.count);
    else if ((usage == KeyReturn || usage == KeyEnter || usage == KeySpace) && choices.under >= 0) { takeChoice(choices.under); return 1; }
    else if (usage == KeyEscape || usage == KeyTab || usage == KeyReturn || usage == KeyEnter) closeChoices(&choices);
    else if (isalnum((unsigned char)text[0])) { // the next that begins with it
        for (int step = 1; step <= choices.count; step++) {
            int row = (choices.under + step + choices.count) % choices.count;
            if (!choices.rows[row].option || tolower((unsigned char)choices.rows[row].text[0]) != tolower((unsigned char)text[0])) continue;
            choices.under = row;
            moveChoice(&choices, 0);
            break;
        }
    }
    showAgain();
    return 1;
}

static int useKeyInField(uint32_t usage, int modifiers, const char *text) {
    Control *control = typedControl();
    if (!control) return 0;
    size_t lengthBefore = control->value.length;
    int selects = modifiers & X51_MODIFIER_SHIFT, isWord = modifiers & X51_MODIFIER_OPTION, isArea = control->kind == ControlArea, isRange = control->caret != control->anchor;
    const Item *item = itemOf(page.focus);
    if (!item) return 0;
    switch (usage) {
    case KeyLeft: case KeyRight:
        if (isRange && !selects && !isWord) control->caret = (control->caret < control->anchor) == (usage == KeyLeft) ? control->caret : control->anchor;
        else control->caret = placeBeside(control, control->caret, usage == KeyRight, isWord);
        if (!selects) control->anchor = control->caret;
        control->isTyping = 0;
        break;
    case KeyUp: case KeyDown: moveCaretDown(item, usage == KeyUp ? (isArea ? -1 : -10000) : isArea ? 1 : 10000, selects); break;
    case KeyHome: case KeyEnd: {
        FieldLine line = { 0, (int)control->value.length, -1 };
        for (fieldLineAt(item, 0, &line); line.next >= 0 && control->caret >= line.next;) fieldLineAt(item, line.next, &line);
        control->caret = usage == KeyHome ? line.start : line.next == line.end && line.end > line.start ? placeBeside(control, line.end, 0, 0) : line.end;
        if (!selects) control->anchor = control->caret;
        control->isTyping = 0;
        break;
    }
    case KeyBackspace: eraseText(control, 0, isWord); break;
    case KeyDelete: eraseText(control, 1, isWord); break;
    case KeyReturn: case KeyEnter:
        if (isArea) { typeText(control, "\n", 1); break; }
        {
            const char *named = attributeOf(control->node, "form");
            Node *form = named ? nodeWithIdentity(document, named) : control->form;
            int isAlone;
            Control *button = form ? usualButton(document, form, &isAlone) : NULL;
            if (button ? !isDisabled(button->node) : form && isAlone) sendForm(form, button, 0, 0);
        }
        return 1;
    case KeyPageUp: case KeyPageDown: return 0;
    default:
        if ((unsigned char)text[0] < ' ' || text[0] == 0x7F) return 1;     // control and a letter types nothing
        typeText(control, text, 1);
        break;
    }
    showField();
    if (scripts && control->value.length != lengthBefore) tellScripts(scripts, control->node, "input", &(ScriptEvent){ .text = usage == KeyBackspace || usage == KeyDelete ? NULL : text });
    return 1;
}

// What a key is called for scripts, and whether they keep it for themselves.
static int tellKey(uint32_t usage, int modifiers, const char *text) {
    static const char *const names[] = { "Enter", "Escape", "Backspace", "Tab", " " }, *const codes[] = { "Enter", "Escape", "Backspace", "Tab", "Space" };
    static const char *const moves[] = { "Home", "PageUp", "Delete", "End", "PageDown", "ArrowRight", "ArrowLeft", "ArrowDown", "ArrowUp" };
    char letter[2] = { text[0], 0 }, code[8] = "";
    if (!scripts) return 0;
    ScriptEvent event = { .key = letter[0] >= ' ' ? letter : "Unidentified", .code = code };
    if (usage >= KeyReturn && usage <= KeySpace) { event.key = names[usage - KeyReturn]; event.code = codes[usage - KeyReturn]; }
    else if (usage >= KeyHome && usage <= KeyUp) event.key = event.code = moves[usage - KeyHome];
    else if (usage == KeyEnter) { event.key = "Enter"; event.code = "NumpadEnter"; }
    else if (usage >= 4 && usage < 4 + 26) snprintf(code, sizeof code, "Key%c", 'A' + (int)usage - 4);
    else if (usage >= 0x1E && usage < 0x28) snprintf(code, sizeof code, "Digit%c", usage == 0x27 ? '0' : '1' + (int)usage - 0x1E);
    event.modifiers = (modifiers & X51_MODIFIER_SHIFT ? 1 : 0) | (modifiers & X51_MODIFIER_CONTROL ? 2 : 0) | (modifiers & X51_MODIFIER_OPTION ? 4 : 0) | (modifiers & X51_MODIFIER_COMMAND ? 8 : 0);
    Node *node = page.focus ? (Node *)page.focus : document->body;
    int isTaken = tellScripts(scripts, node, "keydown", &event);
    if (!isTaken && (letter[0] >= ' ' || usage == KeyReturn || usage == KeyEnter) && usage != KeyDelete) { if (usage == KeyReturn || usage == KeyEnter) event.key = "Enter"; isTaken = tellScripts(scripts, node, "keypress", &event); }
    keyUp = event;          // the Browser only says when one goes down
    snprintf(keyUpKey, sizeof keyUpKey, "%s", event.key);
    snprintf(keyUpCode, sizeof keyUpCode, "%s", event.code);
    keyUp.key = keyUpKey;
    keyUp.code = keyUpCode;
    hasKeyUp = 1;
    showChanges();
    return isTaken;
}

static void useKey(uint32_t usage, int modifiers, const char *text) {
    double most = page.height, leaf = height * 0.9;
    if (!document || useKeyInChoices(usage, text) || tellKey(usage, modifiers, text)) return;
    if (usage == KeyTab) { moveFocus(!(modifiers & X51_MODIFIER_SHIFT)); return; }
    if (usage == KeyEscape) { setFocus(NULL, 0); return; }
    if (useKeyInField(usage, modifiers, text)) return;
    if (page.focus) {
        Node *node = (Node *)page.focus;
        Control *control = node->control;
        int isChoice = control && control->kind == ControlChoice, step = usage == KeyDown || usage == KeyRight ? 1 : usage == KeyUp || usage == KeyLeft ? -1 : 0;
        if ((usage == KeyReturn || usage == KeyEnter || usage == KeySpace) && !(usage == KeySpace && !control && strcmp(node->name, "a") == 0)) { clickNode(node, 0, 0, 0, 0); return; }
        if (isChoice && step && !control->isMultiple) { // the one before or after, without the list
            Control *before = NULL, *option = NULL, *found = NULL;
            int isPast = 0;
            while ((option = optionAfter(control, option)) && !(found && step > 0)) {
                if (option->isOn) { if (step < 0) { found = before; break; } isPast = 1; }
                else if (!isDisabled(option->node)) { if (isPast) found = option; else before = option; }
            }
            if (found) { chooseOption(found); showAgain(); tellChoice(control); }
            return;
        }
        if (control && control->kind == ControlRadio && step) { // the next of its group
            const char *name = attributeOf(node, "name");
            Control *last = NULL, *found = NULL;
            int isPast = 0;
            for (Control *other = document->controls; other && !found; other = other->next) {
                const char *otherName = attributeOf(other->node, "name");
                if (other->kind != ControlRadio || other->form != control->form || !name || !otherName || strcmp(name, otherName) != 0 || isDisabled(other->node)) continue;
                if (other == control) { isPast = 1; if (step < 0) { found = last; break; } } else if (isPast) found = other; else last = other;
            }
            if (found) { setFocus(found->node, 1); clickNode(found->node, 0, 0, 0, 0); }
            return;
        }
    }
    switch (usage) {
    case KeyHome: scrollTo(0); break;
    case KeyEnd: scrollTo(most); break;
    case KeyPageUp: scrollTo(scroll - leaf); break;
    case KeyPageDown: scrollTo(scroll + leaf); break;
    case KeySpace: scrollTo(scroll + (modifiers & X51_MODIFIER_SHIFT ? -leaf : leaf)); break;
    case KeyDown: scrollTo(scroll + 40); break;
    case KeyUp: scrollTo(scroll - 40); break;
    default: break;
    }
}

// MARK: - Copying and pasting

static void sayCopied(const char *text, size_t length) {
    for (size_t sent = 0; sent < length;) {
        struct X51WebMessage *message;
        char part[sizeof message->text + 1];
        size_t count = length - sent < sizeof message->text ? length - sent : sizeof message->text;
        memcpy(part, text + sent, count);
        part[count] = 0;
        sent += count;
        say(X51WebCopiedText, (uint32_t)(length - sent), part);
    }
}

static void edit(uint32_t action) {
    Control *control = typedControl();
    if (action == X51WebSelectAll) {
        if (control) { control->anchor = 0; control->caret = (int)control->value.length; } else selectAll(&page);
        showAgain();
    } else if (action == X51WebUndo) { if (control) { undoTyping(control); showField(); tell(control->node, "input"); } }
    else if (control) {
        int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from;
        if (from == to || control->kind == ControlSecret) return;       // secrets stay where they are
        sayCopied(control->value.bytes + from, (size_t)(to - from));
        if (action == X51WebCut) { eraseText(control, 0, 0); showField(); tell(control->node, "input"); }
    } else if (page.isSelected) {
        Buffer text = { 0 };
        selectedText(&page, &text);
        sayCopied(text.bytes, text.length);
        freeBuffer(&text);
    }
}

static void insertText(const char *text, size_t length) {
    Control *control = typedControl();
    if (!control) return;
    typeText(control, text, length);
    showField();
    tell(control->node, "input");
}

// MARK: - What scripts want of the world outside

// Messages that came while a script was running.
typedef struct Heard { struct X51WebMessage message; struct Heard *next; } Heard;
static Heard *firstHeard, **lastHeard = &firstHeard;

static int isLeaving(uint32_t kind) { return kind == X51WebGo || kind == X51WebGoBack || kind == X51WebGoForward || kind == X51WebReload || kind == X51WebStop; }

// Keeps one for later. NULL: there was none.
static Heard *keepHeard(int pause) {
    struct X51PollEntry entry = { browser, X51_POLL_READ | (hasMoreToSay() && pause ? X51_POLL_WRITE : 0), 0 };
    if (browser < 0 || x51Poll(&entry, 1, pause) <= 0) return NULL;
    if (entry.ready & X51_POLL_WRITE) sendOne();
    if (!(entry.ready & (X51_POLL_READ | X51_POLL_HANGUP))) return NULL;
    Heard *heard = calloc(1, sizeof *heard);
    if (!heard) exit(1);
    if (read(browser, &heard->message, sizeof heard->message) != sizeof heard->message) exit(0);   // the Browser has gone
    *lastHeard = heard;
    lastHeard = &heard->next;
    return heard;
}

static int isUnwanted(void) {
    for (Heard *heard; (heard = keepHeard(0));) if (isLeaving(heard->message.kind)) return 1;
    return 0;
}

static void notePage(const char *text) { if (browser < 0) fprintf(stderr, "%s\n", text); }
static const Page *pageNow(void) { showChanges(); return &page; }
static void giveView(double *wide, double *high, double *place, int *times) { *wide = width; *high = height; *place = scroll; *times = scale; }
static void lead(const char *address, int isInstead) { wanted.what = WantLead; wanted.isInstead = isInstead || !isComplete; strlcpy(wanted.address, address, sizeof wanted.address); }
static void move(int steps) { wanted.what = WantMove; wanted.steps = steps; }
static void visitAs(const char *address, int isInstead) { going = isInstead ? GoingOver : GoingOn; addVisit(address, 1); tellVisit(); }
static int countVisits(void) { return visitCount; }

static void addRequest(const ScriptRequest *asked) {
    Request *request = calloc(1, sizeof *request), **place = &requests;
    if (!request) exit(1);
    *request = (Request){ .number = asked->number, .method = strdup(asked->method), .address = strdup(asked->address), .headers = strdup(asked->headers), .hasBody = asked->body != NULL, .isOpen = asked->isOpen, .isSimple = asked->isSimple, .sendsCookies = asked->sendsCookies };
    addToBuffer(&request->body, asked->body ? asked->body : "", asked->bodyLength);
    while (*place) place = &(*place)->next;
    *place = request;
}
static void stopRequest(int number) {
    Request *request = requests;
    while (request && request->number != number) request = request->next;
    for (int index = 0; index < TOGETHER; index++) if (request && loads[index].request == request) endLoad(&loads[index]);
    if (request) dropRequest(request);
}

// For what a script cannot go on without. The page stands still meanwhile, though not for a user who leaves it.
static char *fetchNow(const char *address, size_t *length, int isOpen) {
    static char none[] = "", get[] = "GET";
    Request request = { .method = get, .headers = none, .isSimple = 1 };
    Load *load = &loads[TOGETHER];
    ScriptFile file = { 0 };
    char *text = NULL;
    if (load->pipe || !startLoadIn(load, &(Wish){ .address = address, .from = history[visit].address, .file = isOpen ? &file : NULL, .request = isOpen ? NULL : &request })) return NULL;
    for (;;) {
        struct X51PollEntry entry = { load->pipe, X51_POLL_READ, 0 };
        int ready = x51Poll(&entry, 1, 100);
        if (isUnwanted()) { load->answer.status = -X51ErrorInterrupted; break; }
        if (ready > 0 && continueLoad(load)) break;
    }
    if (load->answer.status >= 200 && load->answer.status < 300) {
        addToBuffer(&load->bytes, "", 0);
        text = load->bytes.bytes;
        *length = load->bytes.length;
        memset(&load->bytes, 0, sizeof load->bytes);
    }
    endLoad(load);
    return text;
}

static void giveCookies(Buffer *text) { readCookies(); addCookies(&jar, history[visit].address, ReachScript, universalTime(), text); }
static void takeScriptCookie(const char *line) {
    Buffer whole = { 0 };
    if (strpbrk(line, "\t\n\r") || strncmp(history[visit].address, "http", 4) != 0) return;
    for (const char *part = strchr(line, ';'); part; part = strchr(part + 1, ';')) { const char *name = part + 1; while (*name == ' ') name++; if (strcspn(name, "; =") == 8 && tolower((unsigned char)*name) == 'h' && tolower((unsigned char)name[4]) == 'o') return; }     // HttpOnly: only a server says so
    const char *const parts[] = { history[visit].address, "\t", line, "\n" };
    for (int index = 0; index < 4; index++) addToBuffer(&whole, parts[index], strlen(parts[index]));
    takeCookies(whole.bytes);
    freeBuffer(&whole);
}

// What a site keeps here is a file of its own, called after it.
static int findStore(char *path, size_t capacity) {
    const char *home = getenv("HOME"), *address = history[visit].address;
    int length = originLength(address);
    uint32_t hash = 2166136261u;
    char name[96];
    if (strncmp(address, "http", 4) != 0 || !length) return 0;
    for (int index = 0; index < length; index++) hash = (hash ^ (unsigned char)address[index]) * 16777619u;
    snprintf(name, sizeof name, "%.*s", length < 64 ? length : 64, address);
    for (char *letter = name; *letter; letter++) if (!isalnum((unsigned char)*letter) && *letter != '.' && *letter != '-') *letter = '_';
    snprintf(path, capacity, "%.700s/.desktop/Sites", home ? home : "/Home");
    mkdir(path, 0700);
    snprintf(path + strlen(path), capacity - strlen(path), "/%s-%08x", name, (unsigned)hash);
    return 1;
}
static void readStore(Buffer *text) {
    char path[X51_LONGEST_PATH], bytes[4096];
    int file = findStore(path, sizeof path) ? open(path, O_RDONLY | O_CLOEXEC) : -1, count;
    addToBuffer(text, "", 0);
    if (file < 0) return;
    while ((count = (int)read(file, bytes, sizeof bytes)) > 0 && text->length < STORE_LIMIT) addToBuffer(text, bytes, (size_t)count);
    close(file);
}
static Buffer stored;           // that is still to be written
static uint32_t storeTime;
static void keepStore(const char *text, size_t length) {
    if (length > STORE_LIMIT) return;
    stored.length = 0;
    addToBuffer(&stored, text, length);
    if (!storeTime) storeTime = (x51Milliseconds() + 500) | 1;
}
static void writeStore(void) {
    char path[X51_LONGEST_PATH], fresh[X51_LONGEST_PATH + 16];
    if (!storeTime) return;
    storeTime = 0;
    if (!findStore(path, sizeof path)) return;
    snprintf(fresh, sizeof fresh, "%s.%d", path, (int)getpid());
    int file = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file < 0) return;
    int isWritten = write(file, stored.bytes, stored.length) == (ssize_t)stored.length;
    close(file);
    if (!isWritten || rename(fresh, path) < 0) unlink(fresh);
    freeBuffer(&stored);
}

static void sayAloud(const char *text) { if (browser < 0) printf("%s\n", text); else say(X51WebQuestion, 0, text); }
static int askUser(const char *text) {
    if (browser < 0) return 0;
    say(X51WebQuestion, 1, text);
    for (;;) {
        Heard *heard = keepHeard(-1);
        if (heard && heard->message.kind == X51WebAnswer) { heard->message.kind = 0; return heard->message.value != 0; }
        if (heard && isLeaving(heard->message.kind)) return 0;
    }
}
static void focusOn(Node *node) {
    if (node && !takesFocus(node) && !attributeOf(node, "tabindex")) return;
    setFocus(node, 0);
    if (node) bringIntoSight(itemOf(node));
}
static const Node *focusedNode(void) { return page.focus; }
static void sendFor(Node *form, Node *button) {
    freeBuffer(&waitingForm.body);
    if (!submitForm(document, form, button ? button->control : NULL, 0, 0, history[visit].address, &waitingForm) || !mayLeadTo(waitingForm.address)) { freeBuffer(&waitingForm.body); return; }
    wanted.what = WantSend;
}
static void clickFor(Node *node) { int before = isInScript; isInScript = 1; clickNode(node, 0, 0, 1, 0); isInScript = before; }
static int randomFor(void *bytes, size_t count) { return x51Random(bytes, count) < 0 ? -1 : 0; }

static void beginScripts(void) {
    if (!runsScripts || !hasScripts(document)) return;
    struct X51SystemInformation system;
    ScriptHost host = {
        .machine = machineForScripts(), .memory = 48u << 20, .patience = together < TOGETHER ? 30000 : 10000, .milliseconds = x51Milliseconds, .isUnwanted = isUnwanted, .layOut = pageNow, .view = giveView, .scroll = scrollTo, .leadTo = lead, .move = move,
        .visit = visitAs, .visitCount = countVisits, .fetch = addRequest, .stopFetching = stopRequest, .fetchNow = fetchNow, .cookies = giveCookies, .takeCookie = takeScriptCookie, .readStore = readStore, .writeStore = keepStore, .say = sayAloud, .ask = askUser,
        .focus = focusOn, .focused = focusedNode, .send = sendFor, .note = notePage, .click = clickFor, .randomBytes = randomFor, .referrer = arrivingFrom
    };
    if (x51SystemInformation(&system) >= 0 && system.freeMemoryBytes / 3 > host.memory) host.memory = system.freeMemoryBytes / 3;
    if (host.memory > 384u << 20) host.memory = 384u << 20;
    scripts = startScripts(document, history[visit].address, &host);
}

static void doWanted(void) {
    int what = wanted.what;
    char address[ADDRESS_LIMIT];
    wanted.what = WantNothing;
    if (what == WantLead) {
        strcpy(address, wanted.address);
        if (!mayLeadTo(address) || selfMoves++ > SELF_MOVE_LIMIT) return;     // it would go on and on
        char from[ADDRESS_LIMIT];
        strcpy(from, history[visit].address);
        navigate(address, wanted.isInstead ? GoingOver : GoingOn, 0, from, NULL);
    } else if (what == WantSend) { if (selfMoves++ <= SELF_MOVE_LIMIT) sendWaiting(); }
    else if (what == WantMove) {
        if (!wanted.steps) { if (selfMoves++ <= SELF_MOVE_LIMIT) visitAgain(visit, GoingAgain); }
        else if (wanted.steps < 0 && visit > 0) visitAgain(visit - 1, GoingBack);
        else if (wanted.steps > 0 && visit + 1 < visitCount) visitAgain(visit + 1, GoingForward);
    }
}

// Starts what scripts wait for, as far as there is room.
static void fetchForScripts(void) {
    if (!scripts) return;
    if (!arriving) fetchSheets(document, history[visit].address);
    for (ScriptFile *file = scriptFiles(scripts); file; file = file->next) if (file->state == FileWanted && !startLoad(&(Wish){ .address = file->address, .from = history[visit].address, .file = file })) return;
    int count = 0;
    for (Request *request = requests; request && count < REQUEST_LIMIT; request = request->next, count++) if (!request->isStarted && !startLoad(&(Wish){ .address = request->address, .from = history[visit].address, .request = request })) return;
}

static int arePicturesDone(void) {
    int count = 0;
    for (const Image *image = document->images; image && count < PICTURE_LIMIT; image = image->next, count++) if (image->state != ImageHere && image->state != ImageFailed) return 0;
    return 1;
}

// Lets scripts do one thing. Milliseconds until there is more for them, or -1.
static int serveScripts(void) {
    if (!scripts) return -1;
    if (hasKeyUp) { hasKeyUp = 0; tellScripts(scripts, page.focus ? (Node *)page.focus : document->body, "keyup", &keyUp); }
    if (hasScrolled) { hasScrolled = 0; lookAgain(scripts); tellWindow(scripts, "scroll"); }
    int pause = runScripts(scripts);
    uint32_t now = x51Milliseconds();
    if (!isComplete && areScriptsDone(scripts)) {
        uint32_t left = LOAD_PATIENCE - (now - shownTime);
        if (arePicturesDone() || isStopped || (int32_t)left <= 0) {
            isComplete = 1;
            tellWindow(scripts, "complete");
            tellWindow(scripts, "load");
            tellWindow(scripts, "pageshow");
            pause = 0;
        } else if (pause < 0 || (uint32_t)pause > left) pause = (int)left;
    }
    // What they changed is drawn soon, but a page that takes long to lay out is not drawn all the time.
    if (!changeTime && (document->wantsLayout || document->wantsStyles || document->hasMovedSheets || document->hasMovedControls)) changeTime = (now + (lastLayout * 2 > 1000 ? 1000 : lastLayout * 2)) | 1;
    if (changeTime) {
        int left = (int)(changeTime - now);
        if (left <= 0) { showChanges(); return 0; }
        if (pause < 0 || left < pause) pause = left;
    }
    if (storeTime) { int left = (int)(storeTime - now); if (left <= 0) writeStore(); else if (pause < 0 || left < pause) pause = left; }
    return pause;
}

static void hear(struct X51WebMessage *message) {
    char text[sizeof message->text + 1];
    if (message->textLength > sizeof message->text) message->textLength = sizeof message->text;
    memcpy(text, message->text, message->textLength);
    text[message->textLength] = 0;
    if (message->kind == X51WebGo || message->kind == X51WebButtonDown || message->kind == X51WebKey) selfMoves = 0;
    switch (message->kind) {
    case X51WebSetSize: setSize(message); break;
    case X51WebGo: goTo(text); break;
    case X51WebGoBack: if (visit > 0) visitAgain(visit - 1, GoingBack); break;
    case X51WebGoForward: if (visit + 1 < visitCount) visitAgain(visit + 1, GoingForward); break;
    case X51WebReload: if (visit >= 0) visitAgain(visit, GoingAgain); break;
    case X51WebAnswer: hearAnswer(message->value != 0); break;
    case X51WebEdit: if (document) edit(message->value); break;
    case X51WebInsertText: if (document) insertText(message->text, message->textLength); break;
    case X51WebStop: stopAll(); isStopped = 1; moveTime = 0; say(X51WebProgress, 100, ""); break;
    case X51WebPointerMoved: case X51WebButtonDown: case X51WebButtonUp: if (message->kind == X51WebButtonDown) isSettling = 0; usePointer(message); break;
    case X51WebScroll: {
        double distance = (double)(int32_t)message->value * LINE_POINTS;
        isSettling = 0;
        if (choices.rows) { scrollChoices((int)(int32_t)message->value); break; }
        if (!document || !scrollInside(distance)) scrollTo(scroll + distance);
        break;
    }
    case X51WebKey: isSettling = 0; useKey(message->value, message->x, text); break;
    case X51WebTakePicture: takePicture(message); break;
    default: break;
    }
}

// MARK: - A page as text

static int isIdle(void) {
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe) return 0;
    return !arriving && document && !requests && areScriptsDone(scripts);
}

// One thing after another: what comes from the Browser and from the web, and what scripts have to do.
// Without a Browser it ends when the page is there, or after so many milliseconds.
static void run(uint32_t limit) {
    static struct X51WebMessage message;
    uint32_t start = x51Milliseconds(), quiet = 0;
    for (;;) {
        if (wanted.what != WantNothing) { doWanted(); continue; }
        if (firstHeard) {
            Heard *heard = firstHeard;
            firstHeard = heard->next;
            if (!firstHeard) lastHeard = &firstHeard;
            message = heard->message;
            free(heard);
            hear(&message);
            continue;
        }
        if (browser >= 0) fetchPictures();
        fetchForScripts();
        int pause = serveScripts();
        if (wanted.what != WantNothing || firstHeard) continue;
        if (browser < 0) {
            uint32_t now = x51Milliseconds();
            if (!isIdle()) quiet = now;
            if (now - start > limit || (isIdle() && (pause < 0 || now - quiet > 500))) { if (document) showChanges(); return; }
            if (pause < 0 || pause > 100) pause = 100;
        }
        struct X51PollEntry entries[1 + TOGETHER] = { { browser, X51_POLL_READ | (hasMoreToSay() ? X51_POLL_WRITE : 0), 0 } };
        for (int index = 0; index < TOGETHER; index++) entries[index + 1] = (struct X51PollEntry){ loads[index].pipe ? loads[index].pipe : -1, X51_POLL_READ, 0 };
        if (layoutTime) {
            int left = (int)(layoutTime - x51Milliseconds());
            if (left <= 0) { makeRoom(); continue; }
            if (pause < 0 || left < pause) pause = left;
        }
        if (moveTime) {
            int left = (int)(moveTime - x51Milliseconds());
            if (left <= 0) { moveTime = 0; selfMoves++; follow(document->nextAddress, document->nextDelay < 5 ? GoingOver : GoingOn); continue; }
            if (pause < 0 || left < pause) pause = left;
        }
        if (x51Poll(entries, 1 + TOGETHER, pause) < 0) continue;
        if (entries[0].ready & X51_POLL_WRITE) sendOne();
        if (entries[0].ready & (X51_POLL_READ | X51_POLL_HANGUP)) {
            if (read(browser, &message, sizeof message) != sizeof message) { writeStore(); return; }    // the Browser has gone
            hear(&message);
            continue;       // that may have ended what was being fetched
        }
        for (int index = 0; index < TOGETHER; index++) if (entries[index + 1].ready && loads[index].pipe && continueLoad(&loads[index])) { finishLoad(&loads[index]); break; }
    }
}

static int printPage(const char *address, int columns) {
    double line = -1e9;
    width = columns;
    going = GoingOn;
    navigate(address, GoingOn, 0, "", NULL);
    run(20000);
    if (!document) return 1;
    for (int index = 0; index < page.count; index++) {
        const Item *item = &page.items[index];
        if ((item->kind != ItemText && item->kind != ItemField) || item->style->isHidden) continue;
        if (item->kind == ItemField) { // what is written in it
            const Control *control = item->node->control;
            const char *shown = control->kind == ControlChoice ? chosenLabel(control) : control->kind == ControlText || control->kind == ControlArea ? control->value.bytes : control->isOn ? "x" : "";
            printf(" [%s]", shown);
            continue;
        }
        if (fabs(item->y - line) > 6) { if (line > -1e8) putchar('\n'); line = item->y; } else putchar(' ');
        fwrite(item->text, 1, (size_t)item->length, stdout);
    }
    putchar('\n');
    writeStore();
    return 0;
}

// The Browser's menu can turn them off.
static void readSetting(void) {
    char path[X51_LONGEST_PATH], value[16] = "";
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/Browser", home ? home : "/Home");
    runsScripts = !(x51GetAttribute(path, "scripts", value, sizeof value - 1) > 0 && strncmp(value, "off", 3) == 0);
    pagesHaveScripts = runsScripts;
}

int main(int count, char **arguments) {
    findPace();
    readSetting();
    if (count >= 3 && strcmp(arguments[1], "-t") == 0) {
        char address[ADDRESS_LIMIT];
        snprintf(address, sizeof address, "%s%s", arguments[2][0] == '/' ? "file://" : strstr(arguments[2], "://") ? "" : "http://", arguments[2]);
        return printPage(address, count > 3 ? atoi(arguments[3]) : 640);
    }
    if (count != 2) { fprintf(stderr, "usage: webpage -t address [width]\n"); return 2; }
    browser = x51ConnectPort(arguments[1]);
    if (browser < 0) { fprintf(stderr, "webpage: %s: %s\n", arguments[1], strerror(-browser)); return 1; }
    run(0);
    return 0;
}
