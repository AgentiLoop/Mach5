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

// What a fetching program writes first; the contents follow.
typedef struct { int status; uint32_t size; char address[ADDRESS_LIMIT], kind[128], problem[128]; } Answer;     // size: of the contents, 0: not known
typedef struct { int pipe, process; Answer answer; size_t answerCount; Buffer bytes; SheetSource *sheet; Image *image; } Load;
static Load loads[TOGETHER];        // pipe 0: not in use
static int together = TOGETHER;     // how many of them are used
static struct { int output, isAnswered, isFile, isPicture; Buffer picture; Answer answer; char movedTo[ADDRESS_LIMIT]; } fetching;    // in the program that fetches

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
    writeAll(&fetching.answer, sizeof fetching.answer);
}

static void takeStatus(void *context, int status) { fetching.answer.status = status; }

static void takeHeader(void *context, const char *name, const char *value) {
    if (isSameWord(name, "location")) strlcpy(fetching.movedTo, value, sizeof fetching.movedTo);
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

// `isGuess`: nobody said https, so if that does not work it is http.
static void fetchAll(const char *address, int isGuess) {
    char here[ADDRESS_LIMIT];
    int status = 0;
    if (strncmp(address, "data:", 5) == 0) { takeInside(address); answerWithPicture(0); return; }
    strlcpy(here, address, sizeof here);
    if (strncmp(here, "file://", 7) == 0) { strcpy(fetching.answer.address, here); fetchFile(here); return; }
    x51ControlNetwork(X51NetworkWait, PATIENCE);
    for (int moves = 0; moves <= MOVE_LIMIT; moves++) {
        X51HttpRequest request = { .address = here, .patience = isGuess ? SHORT_PATIENCE : PATIENCE, .headers = fetching.isPicture ? "Accept: image/png, image/jpeg, image/gif, image/webp;q=0.9\r\n" : "Accept: text/html, text/css, text/plain, */*;q=0.5\r\nAccept-Language: en\r\n", .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
        fetching.movedTo[0] = fetching.answer.kind[0] = 0;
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
        // A page of the web leads only to others of it.
        if (!resolveAddress(here, fetching.movedTo, here, sizeof here - strlen(kept)) || strncmp(here, "http", 4) != 0) { status = -X51ErrorInvalid; break; }
        strcat(here, kept);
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

static Load *startLoad(const char *address, SheetSource *sheet, Image *image, int isGuess) {
    int ends[2], index = 0;
    while (index < together && loads[index].pipe) index++;
    if (index == together || pipe(ends) < 0) return NULL;
    Load *load = &loads[index];
    int process = fork();
    if (process == 0) {
        if (browser >= 0) close(browser);
        close(ends[0]);
        fetching.output = ends[1];
        fetching.isPicture = image != NULL;
        fetchAll(address, isGuess);
        _exit(0);
    }
    close(ends[1]);
    if (process < 0) { close(ends[0]); return NULL; }
    memset(load, 0, sizeof *load);
    load->pipe = ends[0];
    load->process = process;
    load->sheet = sheet;
    load->image = image;
    if (image) image->state = ImageLoading;
    return load;
}

static void endLoad(Load *load) {
    if (!load->pipe) return;
    close(load->pipe);
    kill(load->process, SIGKILL);   // it may have ended already
    waitpid(load->process, NULL, 0);
    freeBuffer(&load->bytes);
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
    "<p class=quiet>Pages can have text, links, pictures, lists, tables and style sheets. Forms and scripts are still to come.</p>";

typedef struct { char address[ADDRESS_LIMIT]; double scroll; } Visit;
enum Going { GoingOn, GoingBack, GoingForward, GoingAgain };

static Document *document, *arriving;   // the one in sight; the one whose style sheets are still on their way
static Page page;
static double scroll;
static int width = 640, height = 480, scale = 1;
static int isStale = 1, isAnnounced;    // the picture; whether the Browser knows
static Visit history[HISTORY_LIMIT];
static int visitCount, visit = -1;
static enum Going going;
static char arrivingAddress[ADDRESS_LIMIT];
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

static void addVisit(const char *address) {
    if (visit >= 0) history[visit].scroll = scroll;
    if (going == GoingOn && !(visit >= 0 && strcmp(history[visit].address, address) == 0)) {
        if (visit + 1 == HISTORY_LIMIT) memmove(history, history + 1, (size_t)visit-- * sizeof history[0]);
        visitCount = ++visit + 1;
        history[visit].scroll = 0;
    }
    if (going == GoingBack) visit--;
    if (going == GoingForward) visit++;
    strlcpy(history[visit].address, address, sizeof history[visit].address);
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
    freeDocument(document);
    pictureBytes = 0;
    document = arriving;
    arriving = NULL;
    isStopped = 0;
    addVisit(arrivingAddress);
    layOut();
    scroll = 0;
    if (going == GoingOn) goToMark(arrivingAddress); else scrollTo(history[visit].scroll);
    isSettling = 1;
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
        if (image->state == ImageWanted && !startLoad(image->address, NULL, image, 0)) return;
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
        if (!startLoad(address, sheet, NULL, 0)) return;        // when one of the others is here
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

static void navigate(const char *address, enum Going how, int isGuess) {
    char wanted[ADDRESS_LIMIT];
    strlcpy(wanted, address, sizeof wanted);
    stopAll();
    size_t length = strcspn(wanted, "#");
    // Only another place on the same page.
    if (how != GoingAgain && document && visit >= 0 && strcspn(history[visit].address, "#") == length && strncmp(wanted, history[visit].address, length) == 0 && (how != GoingOn || wanted[length])) {
        going = how;
        addVisit(wanted);
        if (how == GoingOn) goToMark(wanted); else scrollTo(history[visit].scroll);
        tellVisit();
        tellProgress();
        return;
    }
    going = how;
    strcpy(arrivingAddress, wanted);
    say(X51WebProgress, 10, "");
    if (strncmp(wanted, "about:", 6) == 0) takeDocument(readDocument(startPage, strlen(startPage), "utf-8"));
    else if (!startLoad(wanted, NULL, NULL, isGuess)) showFailure(-X51ErrorOutOfMemory, "");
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
    navigate(resolveAddress(address, address, written, sizeof written) ? written : address, GoingOn, isGuess);
}

static void follow(const Node *link) {
    char base[ADDRESS_LIMIT], address[ADDRESS_LIMIT];
    if (!document->base || !resolveAddress(history[visit].address, document->base, base, sizeof base)) strcpy(base, history[visit].address);
    const char *reference = attributeOf(link, "href");
    if (reference[0] == '#') strcpy(base, history[visit].address);
    if (!resolveAddress(base, reference, address, sizeof address)) return;
    int isFile = strncmp(address, "file:", 5) == 0, isAbout = strncmp(address, "about:", 6) == 0;
    // This computer's files are none of the web's business.
    if ((isFile && strncmp(history[visit].address, "file:", 5) != 0) || (!isFile && !isAbout && strncmp(address, "http", 4) != 0)) return;
    navigate(address, GoingOn, 0);
}

static void setSize(const struct X51WebMessage *message) {
    int oldWidth = width;
    double part = page.height > 0 ? scroll / page.height : 0;
    width = message->width < 64 ? 64 : message->width > 5120 ? 5120 : message->width;
    height = message->height < 64 ? 64 : message->height > 5120 ? 5120 : message->height;
    scale = message->value == 2 ? 2 : 1;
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
    isStale = 0;
    Said *said = firstSaid;
    while (said->next) said = said->next;
    said->message.width = message->width;
    said->message.height = message->height;
}

static int pointerX, pointerY;

// Scrolls what is under the pointer in the page, if it can still go that way.
static int scrollInside(double distance) {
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

static void usePointer(const struct X51WebMessage *message) {
    static Node *pressed;
    static double grip;                 // where the scroller is held; negative: it is not
    Scroller scroller = scrollerOf(&page, scroll, height);
    pointerX = message->x;
    pointerY = message->y;
    if (!document) return;
    if (message->kind == X51WebButtonDown) {
        grip = -1;
        pressed = NULL;
        if (scroller.height > 0 && message->x >= width - SCROLLER_WIDTH) {
            if (message->y >= scroller.top && message->y < scroller.top + scroller.height) grip = message->y - scroller.top;
            else scrollTo(scroll + (message->y < scroller.top ? -0.9 : 0.9) * height);
        } else pressed = linkAround(nodeAt(&page, message->x, message->y + scroll, scroll));
    } else if (message->kind == X51WebPointerMoved) {
        if (message->value && grip >= 0 && height > scroller.height) scrollTo((message->y - grip) / (height - scroller.height) * (page.height - height));
    } else {
        grip = -1;
        if (pressed && linkAround(nodeAt(&page, message->x, message->y + scroll, scroll)) == pressed) { Node *link = pressed; pressed = NULL; follow(link); }
        pressed = NULL;
    }
}

static void useKey(uint32_t usage, int modifiers) {
    double most = page.height, leaf = height * 0.9;
    switch (usage) {
    case 0x4A: scrollTo(0); break;
    case 0x4D: scrollTo(most); break;
    case 0x4B: scrollTo(scroll - leaf); break;
    case 0x4E: scrollTo(scroll + leaf); break;
    case 0x2C: scrollTo(scroll + (modifiers & X51_MODIFIER_SHIFT ? -leaf : leaf)); break;
    case 0x51: scrollTo(scroll + 40); break;
    case 0x52: scrollTo(scroll - 40); break;
    default: break;
    }
}

static void hear(struct X51WebMessage *message) {
    char text[sizeof message->text + 1];
    if (message->textLength > sizeof message->text) message->textLength = sizeof message->text;
    memcpy(text, message->text, message->textLength);
    text[message->textLength] = 0;
    switch (message->kind) {
    case X51WebSetSize: setSize(message); break;
    case X51WebGo: goTo(text); break;
    case X51WebGoBack: if (visit > 0) navigate(history[visit - 1].address, GoingBack, 0); break;
    case X51WebGoForward: if (visit + 1 < visitCount) navigate(history[visit + 1].address, GoingForward, 0); break;
    case X51WebReload: if (visit >= 0) navigate(history[visit].address, GoingAgain, 0); break;
    case X51WebStop: stopAll(); isStopped = 1; say(X51WebProgress, 100, ""); break;
    case X51WebPointerMoved: case X51WebButtonDown: case X51WebButtonUp: if (message->kind == X51WebButtonDown) isSettling = 0; usePointer(message); break;
    case X51WebScroll: {
        double distance = (double)(int32_t)message->value * LINE_POINTS;
        isSettling = 0;
        if (!document || !scrollInside(distance)) scrollTo(scroll + distance);
        break;
    }
    case X51WebKey: isSettling = 0; useKey(message->value, message->x); break;
    case X51WebTakePicture: takePicture(message); break;
    default: break;
    }
}

// MARK: - A page as text

static int printPage(const char *address, int columns) {
    Load *load = startLoad(address, NULL, NULL, 0);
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
        if (item->kind != ItemText || item->style->isHidden) continue;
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
