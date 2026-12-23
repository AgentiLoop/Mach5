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
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "X51Http.h"
#include "X51Secure.h"
#include "Web.h"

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
    uint32_t size, cookieBytes;         // size: of the contents, 0: not known; cookies come before them, lines of an address and what its server said
    char address[ADDRESS_LIMIT], kind[128], problem[128];
} Answer;
typedef struct { int pipe, process; Answer answer; size_t answerCount; Buffer cookies, bytes; SheetSource *sheet; Image *image; } Load;
// What is wanted. `from` is the page it is for, or whose link or form leads there; "": nobody's.
typedef struct { const char *address, *from; int isGuess; SheetSource *sheet; Image *image; const Submission *form; } Wish;
static Load loads[TOGETHER];        // pipe 0: not in use
static int together = TOGETHER;     // how many of them are used
static struct { int output, isAnswered, isFile, isPicture, takesCookies; Buffer picture, cookies; Answer answer; char movedTo[ADDRESS_LIMIT]; } fetching;    // in the program that fetches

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
    writeAll(&fetching.answer, sizeof fetching.answer);
    writeAll(fetching.cookies.bytes, fetching.cookies.length);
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
    if (isSameWord(name, "content-disposition") && strncmp(value, "attachment", 10) == 0) { fetching.isFile = 1; strcpy(fetching.answer.kind, "application/octet-stream"); }
}

static int isMove(int status) { return status >= 300 && status < 400 && fetching.movedTo[0]; }

static int takeBody(void *context, const char *bytes, size_t count) {
    if (isMove(fetching.answer.status)) return 1;
    if (fetching.isPicture) { addToBuffer(&fetching.picture, bytes, count); return fetching.picture.length > LARGEST_FILE; }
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
    int isPart = wish->sheet || wish->image, isWeb = strncmp(from, "http", 4) == 0, isSame = isWeb && isSameSite(here, from), origin = isWeb ? originLength(from) : 0;
    char line[ADDRESS_LIMIT + 32];
    headers->length = 0;
    addToBuffer(headers, wish->image ? pictures : others, wish->image ? sizeof pictures - 1 : sizeof others - 1);
    fetching.takesCookies = !isPart || isSame;
    if (fetching.takesCookies) { // things in a page that are of another site get none
        Buffer cookies = { 0 };
        addCookies(&jar, here, isSame || !isWeb ? ReachSame : form ? ReachSent : ReachFollowed, universalTime(), &cookies);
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
}

static void fetchAll(const Wish *wish) {
    char here[ADDRESS_LIMIT];
    int status = 0, isGuess = wish->isGuess;        // nobody said https, so if that does not work it is http
    const Submission *form = wish->form;
    Buffer headers = { 0 };
    if (strncmp(wish->address, "data:", 5) == 0) { takeInside(wish->address); answerWithPicture(0); return; }
    strlcpy(here, wish->address, sizeof here);
    if (strncmp(here, "file://", 7) == 0) { strcpy(fetching.answer.address, here); fetchFile(here); return; }
    x51ControlNetwork(X51NetworkWait, PATIENCE);
    for (int moves = 0; moves <= MOVE_LIMIT; moves++) {
        composeHeaders(&headers, here, wish, form);
        X51HttpRequest request = { .address = here, .patience = isGuess ? SHORT_PATIENCE : PATIENCE, .headers = headers.bytes, .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
        if (form) { request.body = form->body.bytes; request.bodyLength = form->body.length; }
        fetching.movedTo[0] = fetching.answer.kind[0] = 0;
        fetching.answer.isPost = form != NULL;
        strcpy(fetching.answer.address, here);
        status = x51RequestHttp(&request);
        if (isGuess && status < 0 && !fetching.isAnswered && status != -X51ErrorNotFound && status != -X51ErrorNoNetwork) {
            memmove(here + 4, here + 5, strlen(here + 5) + 1);
            isGuess = 0;
            continue;
        }
        isGuess = 0;
        if (status < 0 || !isMove(status)) break;
        const char *mark = strchr(here, '#');
        char kept[ADDRESS_LIMIT] = "";
        if (mark && !strchr(fetching.movedTo, '#')) strcpy(kept, mark);
        int wasSafe = strncmp(here, "https:", 6) == 0;
        // A page of the web leads only to others of it.
        if (!resolveAddress(here, fetching.movedTo, here, sizeof here - strlen(kept)) || strncmp(here, "http", 4) != 0) { status = -X51ErrorInvalid; break; }
        strcat(here, kept);
        if (status != 307 && status != 308) form = NULL;            // what was sent has arrived; the next is a page to look at
        else if (form && wasSafe && strncmp(here, "https:", 6) != 0) { status = -X51ErrorNotPermitted; break; }
        status = -X51ErrorTooManySymbolicLinks;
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

static Load *startLoad(const Wish *wish) {
    int ends[2], index = 0;
    while (index < together && loads[index].pipe) index++;
    if (index == together || pipe(ends) < 0) return NULL;
    Load *load = &loads[index];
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
    if (wish->image) wish->image->state = ImageLoading;
    return load;
}

static void endLoad(Load *load) {
    if (!load->pipe) return;
    close(load->pipe);
    kill(load->process, SIGKILL);   // it may have ended already
    waitpid(load->process, NULL, 0);
    freeBuffer(&load->bytes);
    freeBuffer(&load->cookies);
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
    "<p class=quiet>Pages can have text, links, pictures, lists, tables and style sheets. Forms can be filled in and sent. Scripts are still to come.</p>";

typedef struct { char address[ADDRESS_LIMIT]; double scroll; Submission form; } Visit;     // form: what was sent to get there; without a kind: nothing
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
    showAgain();
}

static void layOut(void) {
    document->scale = scale;
    layoutTime = 0;
    styleDocument(document, width, height);
    layOutDocument(document, width, height, &page);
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
    uint32_t start = x51Milliseconds();
    for (int index = 0; index < page.count && scroll > 0 && !isSettling && !first; index++) {
        const Item *item = &page.items[index];
        if ((item->kind == ItemText || item->kind == ItemImage) && !item->isFixed && item->y >= scroll) { first = item->node; before = item->y; }
    }
    layoutTime = 0;
    layOutDocument(document, width, height, &page);
    if (first) {
        double place = scroll;
        for (int index = 0; index < page.count; index++) if (page.items[index].node == first) { place += page.items[index].y - before; break; }
        scrollTo(place);
    } else if (isSettling) { if (going == GoingOn) goToMark(history[visit].address); else scrollTo(history[visit].scroll); }
    scrollTo(scroll);
    lastLayout = x51Milliseconds() - start;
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
static void showArriving(void) {
    char title[200];
    closeChoices(&choices);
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
}

// Fetches what the page in sight wants to show, unless another one is on its way.
static void fetchPictures(void) {
    int count = 0;
    if (!document || arriving || isStopped) return;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && !loads[index].image) return;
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
    tellProgress();
    showAgain();
}

static void fetchSheets(void) {
    char address[ADDRESS_LIMIT];
    int count = 0;
    for (SheetSource *sheet = arriving->sheets; sheet; sheet = sheet->next) {
        count += sheet->tries > 0;
        if (sheet->text || sheet->isLoading || sheet->tries >= TRY_LIMIT || (sheet->tries && !sheet->isLost) || count >= LOAD_LIMIT || (sheet->media && isSameWord(sheet->media, "print"))) continue;
        if (sheet->address) strcpy(address, sheet->address);
        else if (!resolveAddress(arriving->address, attributeOf(sheet->link, "href"), address, sizeof address)) continue;
        // A page that came safely takes nothing that did not.
        int isWeb = strncmp(address, "https://", 8) == 0 || (strncmp(address, "http://", 7) == 0 && strncmp(arrivingAddress, "https:", 6) != 0);
        if (!isWeb && !(strncmp(address, "file:", 5) == 0 && strncmp(arrivingAddress, "file:", 5) == 0)) continue;
        if (!startLoad(&(Wish){ .address = address, .from = arrivingAddress, .sheet = sheet })) return;        // when one of the others is here
        sheet->address = copyToPool(&arriving->pool, address, strlen(address));
        sheet->isLoading = 1;
        sheet->tries++;
    }
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe) return;
    showArriving();
}

static void stopAll(void) {
    for (int index = 0; index < TOGETHER; index++) endLoad(&loads[index]);
    freeDocument(arriving);
    arriving = NULL;
}

static void takeDocument(Document *taken) {
    char base[ADDRESS_LIMIT];
    arriving = taken;
    if (!arriving->base || !resolveAddress(arrivingAddress, arriving->base, base, sizeof base)) strcpy(base, arrivingAddress);
    arriving->address = copyToPool(&arriving->pool, base, strlen(base));
    for (SheetSource *sheet = arriving->sheets; sheet; sheet = sheet->next) if (sheet->text) findImports(arriving, sheet);
    fetchSheets();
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
    if (!history[number].form.kind[0]) { navigate(history[number].address, how, 0, "", NULL); return; }
    asked = AskAgain;
    waitingWay = how;
    say(X51WebQuestion, 1, "This page came of a form. Send it again?");
}

static void sendWaiting(void) {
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

// All of it is here, or as much as there will be.
static void finishLoad(Load *load) {
    char kind[128], *charset;
    Document *taken = NULL;
    int status = load->answer.status;
    if (load->cookies.length) takeCookies(load->cookies.bytes);
    if (load->image) { finishPicture(load); return; }
    if (load->sheet) {
        load->sheet->isLoading = 0;
        load->sheet->isLost = status == -X51ErrorConnectionLost;
        if (status == 200) {
            load->sheet->text = copyToPool(&arriving->pool, load->bytes.bytes ? load->bytes.bytes : "", load->bytes.length);
            if (load->answer.address[0]) load->sheet->address = copyToPool(&arriving->pool, load->answer.address, strlen(load->answer.address));
            findImports(arriving, load->sheet);
        }
        endLoad(load);
        fetchSheets();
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
        layOutDocument(document, width, height, &page);
        showAgain();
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

static void setFocus(Node *node, int hasRing) {
    if (node != page.focus || hasRing != page.hasRing) showAgain();
    page.focus = node;
    page.hasRing = hasRing;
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
    restyleFrom(document, changed, width, height);
    if (other) restyleFrom(document, other, width, height);
    layoutTime = 0;
    layOutDocument(document, width, height, &page);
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

// A click on it, or a key that stands for one.
static void activate(Node *node, int x, int y) {
    Control *control = node->control;
    if (strcmp(node->name, "label") == 0) {
        control = controlOfLabel(document, node);
        if (!control) return;
        node = control->node;
        if (isTyped(control)) { if (!isDisabled(node)) { setFocus(node, 0); showField(); } return; }
    }
    if (strcmp(node->name, "summary") == 0) {
        Node *details = node->parent;
        if (!details || strcmp(details->name, "details") != 0) return;
        setAttribute(document, details, "open", attributeOf(details, "open") ? NULL : "");
        changeLooks(details, NULL);
        return;
    }
    if (!control) { const char *reference = attributeOf(node, "href"); if (reference) follow(reference, GoingOn); return; }
    if (isDisabled(node)) return;
    const char *named = attributeOf(node, "form");
    Node *form = named ? nodeWithIdentity(document, named) : control->form;
    switch (control->kind) {
    case ControlCheck: case ControlRadio:
        {
            Control *before = check(document, control);
            if (document->hasCheckRules) changeLooks(node, before ? before->node : NULL); else showAgain();
        }
        break;
    case ControlChoice: if (!control->rows) openChoice(control); break;
    case ControlSend: sendForm(form, control, 0, 0); break;
    case ControlPicture: {
        const Item *item = itemOf(node);
        sendForm(form, control, item ? (int)(x - item->x) : 0, item ? (int)(y - (item->isFixed ? item->y : item->y - scroll)) : 0);
        break;
    }
    case ControlReset: if (form) { resetForm(document, form); changeLooks(document->root, NULL); } break;
    default: break;
    }
}

static void takeChoice(int row) {
    Control *option = choices.rows[row].option;
    if (option) chooseOption(option);
    closeChoices(&choices);
    showAgain();
}

static void scrollChoices(int lines) {
    int most = choices.count - choices.visible;
    choices.first += lines > 0 ? (lines + 2) / 3 : (lines - 2) / 3;
    if (choices.first > most) choices.first = most;
    if (choices.first < 0) choices.first = 0;
    showAgain();
}

static Node *pressed;                   // what the button went down on
static enum { HoldNothing, HoldScroller, HoldField, HoldText } hold;
static double grip;                     // where the scroller is held
static int pressX, pressY;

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
            if (option) { chooseOption(option); showAgain(); }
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
        return;
    }
    Node *node = pressed;
    pressed = NULL;
    int isDrag = hold == HoldText && page.isSelected;
    hold = HoldNothing;
    if (node && !isDrag && thingAt(nodeAt(&page, message->x, message->y + scroll, scroll)) == node) activate(node, message->x, message->y);
}

// MARK: - Keys

enum { KeyReturn = 0x28, KeyEscape, KeyBackspace, KeyTab, KeySpace, KeyHome = 0x4A, KeyPageUp, KeyDelete, KeyEnd, KeyPageDown, KeyRight, KeyLeft, KeyDown, KeyUp, KeyEnter = 0x58 };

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
    return 1;
}

static void useKey(uint32_t usage, int modifiers, const char *text) {
    double most = page.height, leaf = height * 0.9;
    if (!document || useKeyInChoices(usage, text)) return;
    if (usage == KeyTab) { moveFocus(!(modifiers & X51_MODIFIER_SHIFT)); return; }
    if (usage == KeyEscape) { setFocus(NULL, 0); return; }
    if (useKeyInField(usage, modifiers, text)) return;
    if (page.focus) {
        Node *node = (Node *)page.focus;
        Control *control = node->control;
        int isChoice = control && control->kind == ControlChoice, step = usage == KeyDown || usage == KeyRight ? 1 : usage == KeyUp || usage == KeyLeft ? -1 : 0;
        if ((usage == KeyReturn || usage == KeyEnter || usage == KeySpace) && !(usage == KeySpace && !control && strcmp(node->name, "a") == 0)) { activate(node, 0, 0); return; }
        if (isChoice && step && !control->isMultiple) { // the one before or after, without the list
            Control *before = NULL, *option = NULL, *found = NULL;
            int isPast = 0;
            while ((option = optionAfter(control, option)) && !(found && step > 0)) {
                if (option->isOn) { if (step < 0) { found = before; break; } isPast = 1; }
                else if (!isDisabled(option->node)) { if (isPast) found = option; else before = option; }
            }
            if (found) { chooseOption(found); showAgain(); }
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
            if (found) { setFocus(found->node, 1); activate(found->node, 0, 0); }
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
    } else if (action == X51WebUndo) { if (control) { undoTyping(control); showField(); } }
    else if (control) {
        int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from;
        if (from == to || control->kind == ControlSecret) return;       // secrets stay where they are
        sayCopied(control->value.bytes + from, (size_t)(to - from));
        if (action == X51WebCut) { eraseText(control, 0, 0); showField(); }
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

static int printPage(const char *address, int columns) {
    Load *load = startLoad(&(Wish){ .address = address, .from = "" });
    double line = -1e9;
    if (!load) return 1;
    while (!continueLoad(load)) {}
    if (load->answer.status < 0) { fprintf(stderr, "webpage: %s: %s\n", address, strerror(-load->answer.status)); return 1; }
    const char *bytes = load->bytes.bytes ? load->bytes.bytes : "";
    document = strstr(load->answer.kind, "html") ? readDocument(bytes, load->bytes.length, NULL) : readPlainText(bytes, load->bytes.length, "");
    width = columns;
    layOut();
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
    return 0;
}

int main(int count, char **arguments) {
    static struct X51WebMessage message;
    if (count >= 3 && strcmp(arguments[1], "-t") == 0) {
        char address[ADDRESS_LIMIT];
        snprintf(address, sizeof address, "%s%s", arguments[2][0] == '/' ? "file://" : strstr(arguments[2], "://") ? "" : "http://", arguments[2]);
        return printPage(address, count > 3 ? atoi(arguments[3]) : 640);
    }
    if (count != 2) { fprintf(stderr, "usage: webpage -t address [width]\n"); return 2; }
    browser = x51ConnectPort(arguments[1]);
    if (browser < 0) { fprintf(stderr, "webpage: %s: %s\n", arguments[1], strerror(-browser)); return 1; }
    findPace();
    for (;;) {
        fetchPictures();
        struct X51PollEntry entries[1 + TOGETHER] = { { browser, X51_POLL_READ | (hasMoreToSay() ? X51_POLL_WRITE : 0), 0 } };
        for (int index = 0; index < TOGETHER; index++) entries[index + 1] = (struct X51PollEntry){ loads[index].pipe ? loads[index].pipe : -1, X51_POLL_READ, 0 };
        int pause = layoutTime ? (int)(layoutTime - x51Milliseconds()) : -1;
        if (layoutTime && pause <= 0) { makeRoom(); continue; }
        if (moveTime) {
            int left = (int)(moveTime - x51Milliseconds());
            if (left <= 0) { moveTime = 0; selfMoves++; follow(document->nextAddress, document->nextDelay < 5 ? GoingOver : GoingOn); continue; }
            if (pause < 0 || left < pause) pause = left;
        }
        if (x51Poll(entries, 1 + TOGETHER, pause) < 0) continue;
        if (entries[0].ready & X51_POLL_WRITE) sendOne();
        if (entries[0].ready & (X51_POLL_READ | X51_POLL_HANGUP)) {
            if (read(browser, &message, sizeof message) != sizeof message) return 0;    // the Browser has gone
            hear(&message);
            continue;       // that may have ended what was being fetched
        }
        for (int index = 0; index < TOGETHER; index++) if (entries[index + 1].ready && loads[index].pipe && continueLoad(&loads[index])) { finishLoad(&loads[index]); break; }
    }
}
