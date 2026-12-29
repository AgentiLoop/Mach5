// The programs that fetch: one order at a time, and an answer to it. They read pictures too: one
// that is damaged, or too large, takes nothing along but them. See Fetch.h.
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "X51Http.h"
#include "X51Secure.h"
#include "Archive.h"
#include "Fonts.h"
#include "Fetch.h"
#include "Bitmap.h"

#define MOVE_LIMIT 8
#define PATIENCE 15000
#define SHORT_PATIENCE 5000         // when there is something else to try
#define MUCH_MORE 65536             // bytes for which it is worth hanging up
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

// MARK: - The shelf

#define SHELF_MOST (512u << 20)     // bytes; on a small volume at most half of what nothing else on it needs
#define SHELF_NOTES 86400u          // seconds: a file's time says when it was used last, but is not written again for each use
#define SHELF_LOOKS (16u << 20)     // after so much more it is looked at whether that is too much

// Names begin with a dot, as the volume keeps no older versions of such files.
static void shelfPath(char *path, size_t capacity, uint64_t name) {
    const char *home = getenv("HOME");
    int length = snprintf(path, capacity, "%.900s/.desktop/Shelf", home ? home : "/Home");
    if (name) snprintf(path + length, capacity - (size_t)length, "/.%08x%08x", (unsigned)(name >> 32), (unsigned)name);
}

typedef struct { uint64_t size; uint32_t time; char name[48]; } Shelved;
static int isOlder(const void *left, const void *right) {
    const Shelved *one = left, *other = right;
    return (one->time > other->time) - (one->time < other->time);
}

// Those that were not used for the longest time go, until what is left is little enough. The folder is read once: there may be thousands of files in it.
static void tidyShelf(size_t added) {
    static size_t since = SHELF_LOOKS;
    char folder[X51_LONGEST_PATH], path[X51_LONGEST_PATH + 128];
    struct X51VolumeInformation volume;
    since += added;
    if (since < SHELF_LOOKS || x51VolumeInformation(&volume) < 0) return;
    since = 0;
    shelfPath(folder, sizeof folder, 0);
    DIR *directory = opendir(folder);
    if (!directory) return;
    Buffer list = { 0 };
    uint64_t all = 0, free = (uint64_t)volume.freeBlockCount * volume.blockSize;
    for (struct dirent *entry; (entry = readdir(directory));) {
        struct X51FileInformation information;
        Shelved one = { 0 };
        if (strlen(entry->d_name) < 17 || strlcpy(one.name, entry->d_name, sizeof one.name) >= sizeof one.name) continue;       // . and ..
        snprintf(path, sizeof path, "%s/%s", folder, one.name);
        if (x51FileInformation(path, &information, 0) < 0) continue;
        one.size = information.size;
        one.time = information.modifiedTime;
        all += one.size;
        addToBuffer(&list, &one, sizeof one);
    }
    closedir(directory);
    Shelved *files = (Shelved *)list.bytes;
    size_t count = list.length / sizeof *files;
    if (all > SHELF_MOST || all > free) {
        qsort(files, count, sizeof *files, isOlder);
        for (size_t index = 0; index < count && (all > SHELF_MOST || all > free); index++) {
            snprintf(path, sizeof path, "%s/%s", folder, files[index].name);
            if (unlink(path) == 0) free += files[index].size;
            all -= files[index].size;
        }
    }
    freeBuffer(&list);
}

static void noteUse(int file, const char *path) {
    struct X51FileInformation information;
    struct X51Clock clock;
    x51ReadClock(&clock);
    uint32_t now = clock.wallSeconds;       // as the volume's times are, not universal
    if (x51DescriptorInformation(file, &information) == 0 && now > information.modifiedTime && now - information.modifiedTime >= SHELF_NOTES) x51SetModifiedTime(path, now);
}

static int openForShelf(char *fresh, size_t capacity, uint64_t name) {
    shelfPath(fresh, capacity, 0);
    mkdir(fresh, 0700);
    shelfPath(fresh, capacity, name);
    snprintf(fresh + strlen(fresh), capacity - strlen(fresh), ".%d", (int)getpid());
    return open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
}
static void putOnShelf(int file, const char *fresh, uint64_t name, int isRight, size_t length) {
    char path[X51_LONGEST_PATH];
    shelfPath(path, sizeof path, name);
    close(file);
    if (!isRight || rename(fresh, path) < 0) { unlink(fresh); return; }
    tidyShelf(length);
}

void keepOnShelf(uint64_t name, const void *bytes, size_t length) {
    char fresh[X51_LONGEST_PATH + 16];
    int file = openForShelf(fresh, sizeof fresh, name);
    if (file >= 0) putOnShelf(file, fresh, name, write(file, bytes, length) == (ssize_t)length, length);
}

char *takeFromShelf(uint64_t name, size_t *length) {
    char path[X51_LONGEST_PATH], *bytes = NULL;
    struct X51FileInformation information;
    shelfPath(path, sizeof path, name);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return NULL;
    if (x51DescriptorInformation(file, &information) == 0 && information.size && information.size <= LARGEST_FILE && (bytes = malloc(information.size))) {
        *length = information.size;
        if (read(file, bytes, *length) != (ssize_t)*length) { free(bytes); bytes = NULL; }
        else noteUse(file, path);
    }
    close(file);
    return bytes;
}

// MARK: - Orders

// What of a wish goes to the program. The texts follow, each with a zero at its end, and the body.
enum { TextAddress, TextFrom, TextMethod, TextHeaders, TextKind, TEXT_COUNT };
typedef struct { int isAgain, isGuess, isPart, isPicture, isPosted, isScript, hasBody, isOpen, isSimple, sendsCookies; uint32_t lengths[TEXT_COUNT], bodyLength; } OrderHead;

int sendWish(int pipe, const Wish *wish, int isAgain) {
    const Request *request = wish->request;
    const Submission *form = wish->form;
    const Buffer *content = request ? &request->body : form ? &form->body : NULL;
    const char *texts[TEXT_COUNT] = { wish->address, wish->from, request ? request->method : "", request ? request->headers : "", form ? form->kind : "" };
    OrderHead head = { .isAgain = isAgain, .isGuess = wish->isGuess, .isPart = wish->sheet || wish->image || wish->file, .isPicture = wish->image != NULL, .isPosted = form != NULL, .isScript = request != NULL, .bodyLength = content ? (uint32_t)content->length : 0 };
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
typedef struct { const char *address, *from; int isAgain, isGuess, isPart, isPicture; const Request *request; const Submission *form; } Order;

static struct {
    int isAnswered, isFile, isPicture, isPage, takesCookies;
    Buffer picture, cookies, headers;
    Answer answer;
    char movedTo[ADDRESS_LIMIT];
    const Request *request;             // of a script; the rest is for these (Fetch standard, "CORS")
    char origin[300], allowed[300], shown[1024];    // whose script it is; for whose the server says its answer is, and which headers
    int isForeign, isWithCookies, allowsCookies;
} fetching;                             // for the order that is served
static X51HttpKeeper *keeper;

// An answer that is kept: this, its headers as they came, each a line, and its contents.
#define KEPT_MARK 0x4B455032u
typedef struct { uint32_t mark, time, seconds, headerBytes, length; char address[ADDRESS_LIMIT], tag[128]; } KeptAnswer;    // seconds: how long it is right without asking; tag: what the server calls it
static struct {
    KeptAnswer answer;
    uint64_t name;                      // on the shelf; 0: this one is not kept
    int file, isRight, isChecked;       // isChecked: the server is asked whether the one that is kept is still right
    uint32_t age;
    long length;                        // as the server says, or -1: it comes in pieces, or -2: it does not say
    Buffer headers;
    char fresh[X51_LONGEST_PATH + 16];
} keeping;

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

// What the server has packed for the way is unpacked when all of it is here (RFC 9110, "Content-Encoding"), and is as if it had come so.
enum { PackedNot, PackedByBrotli, PackedByGzip, PackedStrangely };
#define LARGEST_UNPACKED ((size_t)512 << 20)
static struct { int kind; Buffer bytes; } packed;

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

static void takeStatus(void *context, int status) { fetching.answer.status = status; if (status != 200) keeping.isRight = 0; }

// What the server says about how long its answer may be kept (RFC 9111).
static void noteForShelf(const char *name, const char *value) {
    char text[512];
    size_t length = 0;
    if (!keeping.name) return;
    for (; value[length] && length + 1 < sizeof text; length++) text[length] = value[length] == ',' ? ' ' : (char)tolower((unsigned char)value[length]);
    text[length] = 0;
    if (isSameWord(name, "cache-control")) {
        const char *age = strstr(text, "max-age=");
        if (strstr(text, "no-store") || strstr(text, "no-cache")) keeping.isRight = 0;
        if (age) { long seconds = strtol(age + 8, NULL, 10); keeping.answer.seconds = seconds < 0 ? 0 : seconds > 31536000 ? 31536000 : (uint32_t)seconds; }
    }
    if (isSameWord(name, "vary")) for (char *word = text, *end; *(word += strspn(word, " ")); word = end) {
        end = word + strcspn(word, " ");
        if (*end) *end++ = 0;
        if (!isAmong(word, "accept-encoding origin")) keeping.isRight = 0;     // Origin: it is part of the name
    }
    if (isSameWord(name, "set-cookie")) keeping.isRight = 0;
    if (isSameWord(name, "age")) keeping.age = (uint32_t)strtoul(value, NULL, 10);
    if (isSameWord(name, "etag")) { if (strlcpy(keeping.answer.tag, value, sizeof keeping.answer.tag) >= sizeof keeping.answer.tag) keeping.answer.tag[0] = 0; }
    if (isSameWord(name, "content-length")) keeping.length = strtol(value, NULL, 10);
    if (isSameWord(name, "transfer-encoding") && strstr(text, "chunked")) keeping.length = -1;
    if (keeping.headers.length < 65536) { const char *const parts[] = { name, ": ", value, "\r\n" }; for (int index = 0; index < 4; index++) addToBuffer(&keeping.headers, parts[index], strlen(parts[index])); }
}

static void takeHeader(void *context, const char *name, const char *value) {
    if (isSameWord(name, "content-encoding")) {
        packed.kind = isSameWord(value, "br") ? PackedByBrotli : isSameWord(value, "gzip") || isSameWord(value, "x-gzip") ? PackedByGzip : isSameWord(value, "identity") || !*value ? PackedNot : PackedStrangely;
        return;     // nobody behind this sees anything of it
    }
    noteForShelf(name, value);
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

static void keepBody(const char *bytes, size_t count) {
    KeptAnswer *answer = &keeping.answer;
    if (!keeping.name || !keeping.isRight) return;
    if (keeping.file < 0) { // the first of it
        if (!answer->seconds && !answer->tag[0]) { keeping.isRight = 0; return; }
        keeping.file = openForShelf(keeping.fresh, sizeof keeping.fresh, keeping.name);
        answer->mark = KEPT_MARK;
        answer->time = universalTime() - keeping.age;
        answer->headerBytes = (uint32_t)keeping.headers.length;
        if (keeping.file < 0 || write(keeping.file, answer, sizeof *answer) != sizeof *answer || write(keeping.file, keeping.headers.bytes, keeping.headers.length) != (ssize_t)keeping.headers.length) keeping.isRight = 0;
    }
    if (keeping.isRight && write(keeping.file, bytes, count) != (ssize_t)count) keeping.isRight = 0;
    answer->length += (uint32_t)count;
}

static void leaveHeaderOut(Buffer *headers, const char *name) { // each is a line
    size_t length = strlen(name);
    for (char *line = headers->bytes, *end; line && headers->length && (end = strstr(line, "\r\n"));) {
        if (strncasecmp(line, name, length) != 0 || line[length] != ':') { line = end + 2; continue; }
        memmove(line, end + 2, (size_t)(headers->bytes + headers->length - (end + 2)) + 1);
        headers->length -= (size_t)(end + 2 - line);
    }
}

static int takePlain(const char *bytes, size_t count) {
    keepBody(bytes, count);
    if (isMove(fetching.answer.status)) return 0;       // what is written there is of no use, but behind it the connection goes on
    if (fetching.isPicture) {
        addToBuffer(&fetching.picture, bytes, count);
        // Of a GIF that moves only the first picture is shown, and it may be a hundredth of the file: nobody waits for the others.
        if (keeping.length - (long)fetching.picture.length > MUCH_MORE && hasFirstOfGif((const uint8_t *)fetching.picture.bytes, fetching.picture.length)) { keeping.isRight = 0; return 1; }
        return fetching.picture.length > LARGEST_FILE;
    }
    if (fetching.request && !fetching.isAnswered) sortHeaders();
    if (!isForScript()) return 1;
    answerWith(fetching.answer.status);
    writeAll(bytes, count);
    return 0;
}

static int unpackOnTheWay(const char *bytes, size_t count);
static int takeBody(void *context, const char *bytes, size_t count) {
    if (!packed.kind) return takePlain(bytes, count);
    if (fetching.isPage && fetching.answer.status == 200 && unpackOnTheWay(bytes, count)) return 0;
    addToBuffer(&packed.bytes, bytes, count);
    return packed.bytes.length > LARGEST_UNPACKED;
}

typedef struct { const uint8_t *at, *end; uint32_t sum; size_t length; } Unpacking;
static long givePacked(void *context, uint8_t *bytes, size_t capacity) {
    Unpacking *unpacking = context;
    size_t count = (size_t)(unpacking->end - unpacking->at);
    if (count > capacity) count = capacity;
    memcpy(bytes, unpacking->at, count);
    unpacking->at += count;
    return (long)count;
}
static int takeUnpacked(void *context, const uint8_t *bytes, size_t count) {
    Unpacking *unpacking = context;
    unpacking->sum = archiveChecksum(unpacking->sum, bytes, count);
    unpacking->length += count;
    return unpacking->length > LARGEST_UNPACKED || takePlain((const char *)bytes, count) ? ArchiveWasStopped : ArchiveIsFine;
}

static uint32_t numberAt(const uint8_t *place) { return (uint32_t)place[0] | (uint32_t)place[1] << 8 | (uint32_t)place[2] << 16 | (uint32_t)place[3] << 24; }
static int unpackGzip(const uint8_t *bytes, size_t length) { // RFC 1952
    const uint8_t *at = bytes + 10, *end = bytes + length;
    if (length < 18 || bytes[0] != 31 || bytes[1] != 139 || bytes[2] != 8 || bytes[3] & 0xE0) return 0;
    if (bytes[3] & 4) { if (end - at < 2) return 0; size_t more = 2 + ((size_t)at[0] | (size_t)at[1] << 8); if ((size_t)(end - at) < more) return 0; at += more; }
    for (int text = 8; text <= 16; text *= 2) if (bytes[3] & text) { at = memchr(at, 0, (size_t)(end - at)); if (!at) return 0; at++; }        // a name, and a remark
    if (bytes[3] & 2) at += 2;
    if (end - at < 8) return 0;
    Unpacking unpacking = { at, end - 8, 0, 0 };
    int problem = inflateBytes(givePacked, &unpacking, takeUnpacked, &unpacking);
    const uint8_t *last = end - 8;
    return problem == ArchiveWasStopped || (problem == ArchiveIsFine && numberAt(last) == unpacking.sum && numberAt(last + 4) == (uint32_t)unpacking.length);
}

static void forgetPackedLength(void) { // which was that of what came
    leaveHeaderOut(&keeping.headers, "content-length");
    leaveHeaderOut(&fetching.headers, "content-length");
    keeping.length = -1;
}

// A page is shown while it comes, so it is unpacked then, too: by a thread that waits for what the connection brings.
static struct {
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t hasMore;
    Buffer bytes;                       // that have come, up to `taken` already gone
    size_t taken;
    int isRunning, hasEnded, isGood;
    uint8_t last[8];                    // a gzip ends in them
    size_t count;                       // of all that were taken
} way = { .mutex = PTHREAD_MUTEX_INITIALIZER, .hasMore = PTHREAD_COND_INITIALIZER };

static long takeFromWay(void *context, uint8_t *bytes, size_t capacity) {
    pthread_mutex_lock(&way.mutex);
    while (way.taken == way.bytes.length && !way.hasEnded) pthread_cond_wait(&way.hasMore, &way.mutex);
    size_t count = way.bytes.length - way.taken;
    if (count > capacity) count = capacity;
    if (count) memcpy(bytes, way.bytes.bytes + way.taken, count);
    way.taken += count;
    if (way.taken == way.bytes.length) way.taken = way.bytes.length = 0;
    pthread_mutex_unlock(&way.mutex);
    if (count >= 8) memcpy(way.last, bytes + count - 8, 8);
    else { memmove(way.last, way.last + count, 8 - count); memcpy(way.last + 8 - count, bytes, count); }
    way.count += count;
    return (long)count;
}
static int byteFromWay(void) { uint8_t byte; return takeFromWay(NULL, &byte, 1) == 1 ? byte : -1; }

static int passGzipOn(void) { // RFC 1952
    int head[10];
    for (int index = 0; index < 10; index++) if ((head[index] = byteFromWay()) < 0) return 0;
    if (head[0] != 31 || head[1] != 139 || head[2] != 8 || head[3] & 0xE0) return 0;
    if (head[3] & 4) { int low = byteFromWay(), high = byteFromWay(); if (high < 0) return 0; for (int more = low | high << 8; more; more--) if (byteFromWay() < 0) return 0; }
    for (int text = 8; text <= 16; text *= 2) if (head[3] & text) for (int byte = 1; byte;) if ((byte = byteFromWay()) < 0) return 0;     // a name, and a remark
    if (head[3] & 2) { byteFromWay(); byteFromWay(); }
    size_t before = way.count;
    Unpacking unpacking = { NULL, NULL, 0, 0 };
    uint8_t rest[256];
    int problem = inflateAsItComes(takeFromWay, NULL, takeUnpacked, &unpacking);
    if (problem == ArchiveWasStopped) return 1;
    while (takeFromWay(NULL, rest, sizeof rest) > 0) {}
    const uint8_t *last = way.last;
    return problem == ArchiveIsFine && way.count - before >= 8 && numberAt(last) == unpacking.sum && numberAt(last + 4) == (uint32_t)unpacking.length;
}

static int givePlain(void *context, const uint8_t *bytes, size_t count) { return takePlain((const char *)bytes, count); }
static void *unpackWay(void *nothing) {
    way.isGood = packed.kind == PackedByGzip ? passGzipOn() : passBrotliOn(takeFromWay, givePlain, NULL, LARGEST_UNPACKED);
    return NULL;
}

static int unpackOnTheWay(const char *bytes, size_t count) { // 0: that is not possible
    if (!way.isRunning) {
        if (packed.bytes.length || (packed.kind != PackedByGzip && packed.kind != PackedByBrotli)) return 0;
        freeBuffer(&way.bytes);
        way.taken = way.count = 0;
        way.hasEnded = way.isGood = 0;
        forgetPackedLength();
        if (pthread_create(&way.thread, NULL, unpackWay, NULL) != 0) return 0;
        way.isRunning = 1;
    }
    pthread_mutex_lock(&way.mutex);
    addToBuffer(&way.bytes, bytes, count);
    pthread_cond_signal(&way.hasMore);
    pthread_mutex_unlock(&way.mutex);
    return 1;
}

static int endWay(void) { // 0: it was damaged
    pthread_mutex_lock(&way.mutex);
    way.hasEnded = 1;
    pthread_cond_signal(&way.hasMore);
    pthread_mutex_unlock(&way.mutex);
    pthread_join(way.thread, NULL);
    way.isRunning = 0;
    packed.kind = PackedNot;
    return way.isGood;
}

// After all has come. 0: it is damaged, or packed in a way nobody has asked for.
static int unpackBody(void) {
    int kind = packed.kind, isGood = 1;
    packed.kind = PackedNot;
    if (packed.bytes.length) { // an answer that has none may say so, too
        const uint8_t *bytes = (const uint8_t *)packed.bytes.bytes;
        forgetPackedLength();
        if (kind == PackedByGzip) isGood = unpackGzip(bytes, packed.bytes.length);
        else if (kind == PackedByBrotli) {
            size_t length;
            uint8_t *unpacked = unpackAllBrotli(bytes, packed.bytes.length, LARGEST_UNPACKED, &length);
            isGood = unpacked != NULL;
            for (size_t done = 0, part; isGood && done < length; done += part) { part = length - done < 65536 ? length - done : 65536; if (takePlain((const char *)unpacked + done, part)) break; }
            free(unpacked);
        } else isGood = 0;
    }
    freeBuffer(&packed.bytes);
    return isGood;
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
    // A part of something would be one of what is packed, and what goes on and on would never be all there.
    int isPlain = 0;
    if (request) for (const char *line = request->headers, *end; (end = strstr(line, "\r\n")); line = end + 2) {
        if (strncasecmp(line, "range:", 6) == 0) isPlain = 1;
        for (const char *word = line; strncasecmp(line, "accept:", 7) == 0 && word < end; word++) if (strncasecmp(word, "text/event-stream", 17) == 0) isPlain = 1;
    }
    if (!isPlain && !wish->isPicture) { // pictures are packed already
        const char *said = strncmp(here, "https:", 6) == 0 && knowsBrotliWords() ? "Accept-Encoding: br, gzip\r\n" : "Accept-Encoding: gzip\r\n";
        addToBuffer(headers, said, strlen(said));
    }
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

// Only what is asked for plainly is kept, and for each site by itself. 0: it is not.
static uint64_t shelfName(const Order *wish) {
    const Request *request = wish->request;
    uint64_t name = 0xCBF29CE484222325u;
    if (wish->form || !(wish->isPart || request) || strncmp(wish->address, "http", 4) != 0) return 0;
    if (request && (request->hasBody || strcmp(request->method, "GET") != 0 || request->isOpen || request->sendsCookies)) return 0;
    if (request) for (const char *line = request->headers, *end; (end = strstr(line, "\r\n")); line = end + 2) if (strncmp(line, "accept", 6) != 0) return 0;      // a part of it, a password, or it is to be new
    const char *const parts[] = { wish->address, request ? "\nscript " : "\npage ", wish->from, request ? request->headers : "" };
    for (int part = 0; part < 4; part++) {
        size_t length = part == 2 ? (size_t)originLength(parts[part]) : strlen(parts[part]);
        for (size_t index = 0; index < length; index++) name = (name ^ (uint8_t)parts[part][index]) * 0x100000001B3u;
    }
    return name | 1;
}

// Answers with what is kept, as if it had just come. 0: there is nothing that is right.
static int answerFromShelf(void) {
    char path[X51_LONGEST_PATH], bytes[16384];
    KeptAnswer *answer = &keeping.answer;
    shelfPath(path, sizeof path, keeping.name);
    int file = open(path, O_RDONLY | O_CLOEXEC), count;
    if (file < 0) return 0;
    uint64_t name = keeping.name;
    char *headers = NULL;
    int isRight = lseek(file, sizeof *answer, SEEK_SET) >= 0 && answer->headerBytes <= 65536 + 32768 && (headers = malloc(answer->headerBytes + 1u)) && read(file, headers, answer->headerBytes) == (ssize_t)answer->headerBytes;
    if (isRight) {
        headers[answer->headerBytes] = 0;
        keeping.name = 0;       // it is there already
        noteUse(file, path);
        freeBuffer(&fetching.headers);
        fetching.answer.kind[0] = 0;
        strcpy(fetching.answer.address, answer->address);
        takeStatus(NULL, 200);
        for (char *line = headers, *end; (end = strstr(line, "\r\n")); line = end + 2) {
            char *value = strstr(line, ": ");
            *end = 0;
            if (!value || value > end) continue;
            *value = 0;
            takeHeader(NULL, line, value + 2);
        }
        while ((count = (int)read(file, bytes, sizeof bytes)) > 0 && !takeBody(NULL, bytes, (size_t)count)) {}
        keeping.name = name;
    }
    free(headers);
    close(file);
    return isRight;
}

static int isKept(const Order *wish) { // and what is known of it
    char path[X51_LONGEST_PATH];
    struct X51FileInformation information;
    KeptAnswer *answer = &keeping.answer;
    shelfPath(path, sizeof path, keeping.name);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return 0;
    int isRight = read(file, answer, sizeof *answer) == sizeof *answer && answer->mark == KEPT_MARK && strcmp(answer->address, wish->address) == 0 && memchr(answer->tag, 0, sizeof answer->tag)
        && x51DescriptorInformation(file, &information) == 0 && information.size == sizeof *answer + (uint64_t)answer->headerBytes + answer->length;
    close(file);
    return isRight;
}
static void stillKept(void) { // the server says that it is right
    char path[X51_LONGEST_PATH];
    keeping.answer.time = universalTime();
    shelfPath(path, sizeof path, keeping.name);
    int file = open(path, O_WRONLY | O_CLOEXEC);
    if (file < 0) return;
    write(file, &keeping.answer, sizeof keeping.answer);
    close(file);
}

static void beginKeeping(const char *address) {
    memset(&keeping.answer, 0, sizeof keeping.answer);
    strlcpy(keeping.answer.address, address, sizeof keeping.answer.address);
    freeBuffer(&keeping.headers);
    keeping.isRight = 1;
    keeping.isChecked = 0;
    keeping.age = 0;
    keeping.length = -2;
    keeping.file = -1;
}
static void endKeeping(int status) {
    if (keeping.file < 0) return;
    int isWhole = status == 200 && keeping.isRight && (keeping.length == -1 || keeping.length == (long)keeping.answer.length);
    if (isWhole) isWhole = lseek(keeping.file, 0, SEEK_SET) == 0 && write(keeping.file, &keeping.answer, sizeof keeping.answer) == sizeof keeping.answer;      // now its length is known
    putOnShelf(keeping.file, keeping.fresh, keeping.name, isWhole, keeping.answer.length);
    keeping.file = -1;
}

static void finishFetching(const Request *request, int status) {
    if (request && !fetching.isAnswered) {
        sortHeaders();
        if (status >= 0 && !isForScript()) { freeBuffer(&fetching.headers); status = request->isOpen ? 0 : -X51ErrorNotPermitted; }    // an open one only wants it sent
    }
    if (fetching.isPicture) answerWithPicture(status < 0 || status >= 200 ? status : -X51ErrorInvalid); else answerWith(status);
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
    beginKeeping(here);
    keeping.name = shelfName(wish);
    if (keeping.name && isKept(wish)) {
        uint32_t age = universalTime() - keeping.answer.time;
        if (request) fetching.isForeign = originLength(here) != (int)strlen(fetching.origin) || strncmp(here, fetching.origin, strlen(fetching.origin)) != 0;
        if (!wish->isAgain && age < keeping.answer.seconds && answerFromShelf()) { finishFetching(request, 200); return; }
        keeping.isChecked = keeping.answer.tag[0] != 0;
    }
    if (!keeping.isChecked) beginKeeping(here);
    KeptAnswer known = keeping.answer;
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
        if (moves) keeping.name = 0;        // what it was sent on to belongs to another address
        if (keeping.name && keeping.isChecked) { const char *const parts[] = { "If-None-Match: ", known.tag, "\r\n" }; for (int index = 0; index < 3; index++) addToBuffer(&headers, parts[index], strlen(parts[index])); beginKeeping(here); keeping.isChecked = 1; }
        X51HttpRequest asked = { .address = here, .patience = isGuess ? SHORT_PATIENCE : PATIENCE, .headers = headers.bytes, .keeper = keeper, .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
        if (form) { asked.body = form->body.bytes; asked.bodyLength = form->body.length; }
        if (request) { asked.method = method; if (hasBody) { asked.body = request->body.bytes; asked.bodyLength = request->body.length; } }
        fetching.movedTo[0] = fetching.answer.kind[0] = 0;
        fetching.answer.isPost = form != NULL;
        strcpy(fetching.answer.address, here);
        packed.kind = PackedNot;
        status = x51RequestHttp(&asked);
        if (way.isRunning) { if (!endWay() && status >= 0) { status = -X51ErrorDamaged; keeping.isRight = 0; } }
        else if (packed.kind && !(status >= 0 && status != 304 ? unpackBody() : (packed.kind = PackedNot, freeBuffer(&packed.bytes), 1))) { status = -X51ErrorDamaged; keeping.isRight = 0; }
        endKeeping(status);
        if (status == 304 && keeping.name && keeping.isChecked) {
            keeping.answer = known;
            stillKept();
            if (answerFromShelf()) status = 200;
            else if (!fetching.isAnswered) { // it has just gone, for something newer: all of it is asked for
                beginKeeping(here);
                moves--;
                continue;
            } else status = -X51ErrorConnectionLost;
            break;
        }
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
    freeBuffer(&headers);
    finishFetching(request, status);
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
    fetching.isPage = !head.isPart && !head.isPicture && !head.isScript;
    if (head.isScript) request = (Request){ .method = texts[TextMethod], .address = texts[TextAddress], .headers = texts[TextHeaders], .body = body, .hasBody = head.hasBody, .isOpen = head.isOpen, .isSimple = head.isSimple, .sendsCookies = head.sendsCookies };
    if (head.isPosted) { strlcpy(form.kind, texts[TextKind], sizeof form.kind); form.body = body; }
    readCookies();
    fetchAll(&(Order){ .address = texts[TextAddress], .from = texts[TextFrom], .isAgain = head.isAgain, .isGuess = head.isGuess, .isPart = head.isPart, .isPicture = head.isPicture, .request = head.isScript ? &request : NULL, .form = head.isPosted ? &form : NULL });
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
