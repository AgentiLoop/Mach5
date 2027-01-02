// webpage: a web page drawn by X51 itself. StrataSphere starts one for every window and talks
// to it as the Browser does to /dev/web: in struct X51WebMessage, over a port whose name is the argument.
//
//   webpage PORT
//   webpage -t ADDRESS [WIDTH]     prints the text of a page
//   webpage -p FILE TO             makes a picture for Game Changer out of one of any kind
//
// It never waits for StrataSphere or for a server. What comes from the web is fetched by programs
// of its own (Fetch.h), which are simply ended when nobody wants it any more.
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "Fetch.h"
#include "Machine.h"
#include "CardHost.h"
#include "VideoWorker.h"

#define LOAD_LIMIT 24               // sheets of one page
#define TOGETHER 6                  // that are fetched at the same time
#define SCRIPT_LOADS 2              // of them, that pictures leave to scripts
#define TRY_LIMIT 2                 // for each, if a server breaks off
#define PICTURE_LIMIT 4000          // of one page; a game has many hundreds of small ones
#define PICTURE_BYTES (144u << 20)  // all of them together
#define LAYOUT_PAUSE 200            // milliseconds in which pictures gather before the page makes room for them
#define HISTORY_LIMIT 64
#define LINE_POINTS 16              // that one line of the wheel scrolls
#define REQUEST_LIMIT 24            // of scripts, waiting for their turn
#define STORE_LIMIT (5u << 20)      // that one site may keep here
#define EARLY_PAUSE 40              // milliseconds after its first words in which all of a page may come, before what there is of it is shown
#define GROWTH_PAUSE 100            // likewise at least between that and more of it
#define HIDDEN_PAUSE 1000           // and where nobody sees that it has grown
#define LOAD_TURN 8                 // milliseconds in which what is fetched is taken, before the page goes on
#define SCRIPT_PATIENCE 3000        // milliseconds the pictures of a page wait for its scripts
#define LOAD_PATIENCE 5000          // milliseconds a page waits for its pictures before scripts hear that it is complete
#define SELF_MOVE_LIMIT 5           // pages that lead on by themselves, one after another

// MARK: - Telling StrataSphere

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

// MARK: Orders to the programs that fetch, and what comes of them

typedef struct Frame {
    Node *node, *over, *pressedOn;
    Document *parent, *document;
    Scripts *owner, *scripts;
    Page page;
    double width, height, scroll;
    uint32_t started;
    int isComplete, triedScripts;
    Submission navigation;
    int wantsNavigation;
    char *source, *inlineText;
    char address[ADDRESS_LIMIT];
    enum { FrameWanted, FrameLoading, FrameHere, FrameFailed } state;
    struct Frame *next;
} Frame;
static Frame *frames;
#define FRAME_LIMIT 32

typedef struct { int pipe; Answer answer; size_t answerCount; Buffer cookies, headers, bytes; SheetSource *sheet; Image *image; ScriptFile *file; Request *request; Scripts *owner; Document *document; Frame *frame; int isDone, isNewest, hasHeaders; uint32_t portion; int portionCount; } Load;    // portion: how much of the one that is coming is still to come, or as much of its length as is known
static Load loads[TOGETHER + 1];    // pipe 0: not in use. The last is for what a script waits for
static int together = TOGETHER;     // how many of them are used

// Each of them has a program, which stays for the next one. Whom it has asked lately it still has a connection to.
#define ASKED 6
typedef struct { int process, orders, answers; uint32_t asked[ASKED]; uint32_t lastUse; } Fetcher;     // process 0: there is none
static Fetcher fetchers[TOGETHER + 1];

// Every secure connection has the processor calculate for a while. On a slow one many at a time
// would all take so long that servers give up on them.
static void findPace(void) {
    volatile uint32_t number = 1;
    uint32_t start = x51Milliseconds();
    for (int turn = 0; turn < 500000; turn++) number = number * 69069 + 1;
    if (x51Milliseconds() - start > 5) together = 2;
}

static uint32_t originName(const char *address) {
    uint32_t hash = 2166136261u;
    for (int index = 0, length = originLength(address); index < length; index++) hash = (hash ^ (unsigned char)address[index]) * 16777619u;
    return hash | 1;
}

static void endFetcher(Fetcher *fetcher) {
    if (!fetcher->process) return;
    close(fetcher->orders);
    close(fetcher->answers);
    kill(fetcher->process, SIGKILL);    // it may have ended already
    waitpid(fetcher->process, NULL, 0);
    memset(fetcher, 0, sizeof *fetcher);
}

static int startFetcher(Fetcher *fetcher) {
    static char *const arguments[] = { "webpage", "-f", NULL };
    int orders[2], answers[2];
    if (pipe(orders) < 0) return 0;
    if (pipe(answers) < 0) { close(orders[0]); close(orders[1]); return 0; }
    int process = fork();
    if (process == 0) {
        signal(SIGPIPE, SIG_DFL);
        dup2(orders[0], 0);
        dup2(answers[1], 1);
        for (int descriptor = 3; descriptor < X51_OPEN_FILE_LIMIT; descriptor++) close(descriptor);
        execve("/System/Programs/webpage", arguments, environ);     // without this one's memory
        serveWishes();
    }
    close(orders[0]);
    close(answers[1]);
    if (process < 0) { close(orders[1]); close(answers[0]); return 0; }
    *fetcher = (Fetcher){ .process = process, .orders = orders[1], .answers = answers[0] };
    return 1;
}

enum Going { GoingOn, GoingBack, GoingForward, GoingAgain, GoingOver };     // over: in place of the page that led there by itself
static enum Going going;

static Load *startLoadIn(Load *load, const Wish *wish) {
    Fetcher *fetcher = &fetchers[load - loads];
    if (!fetcher->process && !startFetcher(fetcher)) return NULL;
    if (!sendWish(fetcher->orders, wish, going == GoingAgain)) { // it has ended by itself
        endFetcher(fetcher);
        if (!startFetcher(fetcher) || !sendWish(fetcher->orders, wish, going == GoingAgain)) { endFetcher(fetcher); return NULL; }
    }
    uint32_t name = originName(wish->address);
    int place = 0;
    while (place < ASKED - 1 && fetcher->asked[place] != name) place++;
    memmove(&fetcher->asked[1], &fetcher->asked[0], (size_t)place * sizeof name);
    fetcher->asked[0] = name;
    fetcher->lastUse = x51Milliseconds();
    memset(load, 0, sizeof *load);
    load->pipe = fetcher->answers;
    load->sheet = wish->sheet;
    load->image = wish->image;
    load->file = wish->file;
    load->request = wish->image ? NULL : wish->request;
    if (wish->image) wish->image->state = ImageLoading;
    if (wish->file) wish->file->state = FileLoading;
    if (wish->request) wish->request->isStarted = 1;
    return load;
}

// Preferably with one that is connected there, or else that has been without work for the longest time.
static Load *startLoad(const Wish *wish) {
    uint32_t name = originName(wish->address), now = x51Milliseconds();
    int best = -1, bestIsConnected = 0;
    for (int index = 0; index < together; index++) {
        const Fetcher *fetcher = &fetchers[index];
        int isConnected = 0;
        if (loads[index].pipe) continue;
        for (int place = 0; place < ASKED; place++) isConnected |= fetcher->asked[place] == name;
        if (best < 0 || isConnected > bestIsConnected || (isConnected == bestIsConnected && now - fetcher->lastUse > now - fetchers[best].lastUse)) { best = index; bestIsConnected = isConnected; }
    }
    return best < 0 ? NULL : startLoadIn(&loads[best], wish);
}

static void endLoad(Load *load) {
    if (!load->pipe) return;
    if (!load->isDone) endFetcher(&fetchers[load - loads]);     // what is still coming is not wanted
    freeBuffer(&load->bytes);
    freeBuffer(&load->cookies);
    freeBuffer(&load->headers);
    if (load->sheet && load->sheet->isLoading) { load->sheet->isLoading = 0; load->sheet->isLost = 1; }
    if (load->frame && load->frame->state == FrameLoading) load->frame->state = FrameFailed;
    if (load->file && load->file->state == FileLoading) load->file->state = FileWanted;
    if (load->request) load->request->isStarted = 0;
    if (load->image && load->image->state == ImageLoading) load->image->state = ImageWanted;    // perhaps later
    memset(load, 0, sizeof *load);
}

static size_t pictureBytes;         // that the page in sight has

static int isPageLoad(const Load *load) { return load->pipe && !load->sheet && !load->image && !load->file && !load->request && !load->frame; }
static int isStreamingLoad(const Load *load) { return load->request && load->request->isStreaming; }
static int wantsLoad(const Load *load) { return load->pipe && (!isStreamingLoad(load) || !load->hasHeaders || load->request->wantsPart); }
static int hasLoadHeaders(const Load *load) { return load->hasHeaders || (load->answerCount == sizeof load->answer && load->cookies.length == load->answer.cookieBytes && load->headers.length == load->answer.headerBytes); }

// Whether there is memory for so much more, and some left after that.
static int isRoomFor(size_t size) {
    struct X51SystemInformation system;
    return pictureBytes + size <= PICTURE_BYTES && x51SystemInformation(&system) >= 0 && size < system.freeMemoryBytes / 2;
}

static int takePart(Load *load, const char *bytes, size_t count) { // 1: it is too much
    size_t used = 0;
    if (load->answerCount < sizeof load->answer) {
        size_t missing = sizeof load->answer - load->answerCount;
        used = count < missing ? count : missing;
        memcpy((char *)&load->answer + load->answerCount, bytes, used);
        load->answerCount += used;
        if (load->answerCount == sizeof load->answer && load->answer.size && !isStreamingLoad(load)) {
            if (!isRoomFor(load->answer.size)) { load->answer.status = -X51ErrorOutOfMemory; return 1; }
            reserveBuffer(&load->bytes, load->answer.size);
        }
    }
    Buffer *const parts[] = { &load->cookies, &load->headers };
    for (int index = 0; index < 2 && !load->hasHeaders; index++) {
        size_t whole = index ? load->answer.headerBytes : load->answer.cookieBytes;
        if (used == count || parts[index]->length >= whole) continue;
        size_t missing = whole - parts[index]->length, portion = count - used < missing ? count - used : missing;
        addToBuffer(parts[index], bytes + used, portion);
        used += portion;
    }
    addToBuffer(&load->bytes, bytes + used, count - used);
    return load->bytes.length > LARGEST_FILE;
}

// Takes what has come; whether that is all.
static int continueLoad(Load *load) {
    static char bytes[16384];
    size_t wanted = sizeof bytes;
    if (isStreamingLoad(load)) {
        if (!wantsLoad(load)) return 0;
        // Stop at header boundaries; a body read is at most one demanded part.
        if (load->portionCount < 4) wanted = (size_t)(4 - load->portionCount);
        else {
            if (!load->hasHeaders) {
                if (load->answerCount < sizeof load->answer) wanted = sizeof load->answer - load->answerCount;
                else if (load->cookies.length < load->answer.cookieBytes) wanted = load->answer.cookieBytes - load->cookies.length;
                else if (load->headers.length < load->answer.headerBytes) wanted = load->answer.headerBytes - load->headers.length;
            }
            if (wanted > sizeof bytes) wanted = sizeof bytes;
            if (wanted > load->portion) wanted = load->portion;
        }
    }
    int count = (int)read(load->pipe, bytes, wanted);
    if (count <= 0) {
        if (load->answerCount < sizeof load->answer || isStreamingLoad(load)) load->answer.status = -X51ErrorConnectionLost;
        return 1;
    }
    for (int place = 0; place < count;) {
        if (load->portionCount < 4) { // of the length
            ((char *)&load->portion)[load->portionCount++] = bytes[place++];
            if (load->portionCount == 4 && !load->portion) {
                if (isStreamingLoad(load) && !hasLoadHeaders(load)) load->answer.status = -X51ErrorConnectionLost;
                return load->isDone = 1;
            }
            continue;
        }
        uint32_t here = (uint32_t)(count - place) < load->portion ? (uint32_t)(count - place) : load->portion;
        if (takePart(load, bytes + place, here)) return 1;
        place += (int)here;
        load->portion -= here;
        if (!load->portion) load->portionCount = 0;
    }
    return 0;
}

// MARK: - The page

static const char startPage[] =
    "<!DOCTYPE html><title>Start</title><style>body{font-family:system-ui;max-width:560px;margin:60px auto;padding:0 20px;line-height:1.5;color:#1b2433;background:#f6f8fb}"
    "h1{margin-bottom:0}.quiet{color:#67758a}.card{background:#fff;border:1px solid #d5dbe5;border-radius:8px;padding:2px 20px;margin:24px 0}</style>"
    "<h1>StrataSphere</h1><p class=quiet>This page was laid out and drawn by X51 itself.</p>"
    "<div class=card><p>Type an address above, words to search for, or the path of a file on this computer.</div>"
    "<ul><li><a href=\"https://example.com/\">example.com</a><li><a href=\"http://info.cern.ch/hypertext/WWW/TheProject.html\">The first web page there was</a>"
    "<li><a href=\"https://frogfind.com/\">FrogFind</a>, a search engine for small browsers</ul>"
    "<p class=quiet>Pages can have text, links, pictures, lists, tables, style sheets, forms and scripts.</p>";

typedef struct { char address[ADDRESS_LIMIT]; double scroll; Submission form; unsigned page; } Visit;      // form: what was sent to get there; without a kind: nothing. page: scripts can give one several addresses

static Document *document, *arriving;   // the one in sight; the one whose style sheets are still on their way
static Page page;
// A page is read while it comes (readAsItComes), and shown before all of it is here.
static PageReader *reader;              // of `arriving`, or of `document` if that is shown already; NULL: all is here
static int isUnseen;                    // nobody has taken a picture of `document` since it was shown or completed
static int isPartial;                   // `document` is not all there yet, or not its sheets, so its scripts have not begun
static uint32_t readTime;               // when the first of it came
static size_t readBytes;
static const char *takenBase;           // the <base> its address goes by
static ScriptFile *early;               // that its scripts will want
static double scroll;
static int width = 640, height = 480, scale = 1;
static int isStale = 1, isAnnounced;    // the picture; whether StrataSphere knows
static int hasMoved;                    // it is only scrolled since it was drawn
static double drawnScroll;              // where it was then
static Patches patches;                 // that look different, and where the page was when they were noted
static double patchScroll;
static double nextMove = -1;            // when things that move are looked at again; negative: nothing does
static uint32_t movePause = 16;         // as long as drawing them takes, and some more
static int hasMovement = 1;             // the user wants things to move
static int isStateOld;                  // what the pointer is over may be another now
static int isPointerIn, pointerX, pointerY;
static Node *elementAt(int x, int y);
static const Node *heldOn;              // where the button went down
static Visit history[HISTORY_LIMIT];
static int visitCount, visit = -1;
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

// What comes into sight next is drawn while there is nothing else to do, as long as somebody scrolls.
#define AHEAD_PAUSE 150                 // milliseconds without a change of the page
#define AHEAD_LONGEST 3000              // after it was scrolled
#define AHEAD_KEPT 20000                // likewise, as others need the memory too
static uint32_t aheadTime, scrolledTime;
static double scrolledFrom;
static int hasAhead = 1;                // there is no more to draw
static void changeAhead(void) { forgetAhead(); aheadTime = x51Milliseconds() + AHEAD_PAUSE; hasAhead = 0; }

static int pauseAhead(void) { // milliseconds until it can be drawn, or -1
    uint32_t now = x51Milliseconds();
    int since = (int)(now - scrolledTime);         // may be -1, as 0 stands for never
    if (scrolledTime && since > AHEAD_KEPT) { forgetAhead(); scrolledTime = 0; }
    if (scrolledTime && hasAhead) return AHEAD_KEPT + 1 - since;
    if (hasAhead || browser < 0 || !document || isAnnounced || !scrolledTime) return -1;
    if (since > AHEAD_LONGEST) { hasAhead = 1; return 0; }
    return (int32_t)(aheadTime - now) > 0 ? (int)(aheadTime - now) : 0;
}

static uint32_t announcedTime;
static void announcePicture(void) {
    if (!isAnnounced) { say(X51WebPictureReady, 0, ""); announcedTime = x51Milliseconds(); }
    isAnnounced = 1;
}

static void showNew(void) { // after a layout, which has found out what is another now
    isStale = 1;
    changeAhead();
    announcePicture();
}
static void showAgain(void) { forgetOver(); showNew(); }

static void showPatches(void) {
    if (patches.count) announcePicture();
}
static void shiftPatches(void) { // to where they are now
    for (int index = 0; index < patches.count; index++) { patches.list[index].top += patchScroll - scroll; patches.list[index].bottom += patchScroll - scroll; }
    patchScroll = scroll;
}

static void scrollTo(double place) {
    double most = page.height - height;
    if (place > most) place = most;
    if (place < 0) place = 0;
    place = floor(place + 0.5);
    if (place == scroll) return;
    scrolledFrom = scroll;
    scrolledTime = x51Milliseconds() | 1;
    hasAhead = 0;
    scroll = place;
    hasScrolled = isStateOld = 1;
    announcePicture();
    hasMoved = 1;
}

// Lays the page out as it is now. Scripts may have changed it, and then it has no styles yet. Whether
// anything is another now; `isWanted`: whether to do it even if no style is.
static int arrange(int isWanted) {
    uint32_t start = x51Milliseconds();
    changeTime = 0;
    int isOther = updateLooks(document, width, height);
    if (document->moving) nextMove = start;
    if (isOther == 1 && !isWanted) {
        shiftPatches();
        showLooks(document, &page, scroll, height, &patches);
        showPatches();
        return 0;
    }
    if (!isOther && !isWanted) return 0;
    layoutTime = 0;
    layOutDocument(document, width, height, &page);
    changeAhead();
    lastLayout = x51Milliseconds() - start;
    lookAgain(scripts);
    isStateOld = 1;
    return 1;
}

static void layOut(void) {
    document->scale = scale;
    styleDocument(document, width, height);
    arrange(1);
}

// After scripts have run.
static void showChanges(int isByUser) { // isByUser: only by where the pointer or the keys are; an open list stays
    if (!document->wantsLayout && !document->wantsStyles && !document->hasMovedSheets && !document->hasMovedControls) { changeTime = 0; return; }
    if (page.focus && !isInDocument(document, page.focus)) page.focus = NULL;
    if (choices.rows && !isByUser) closeChoices(&choices);
    int hasTitle = document->hasMovedSheets, isOther = arrange(0);
    if (isOther) scrollTo(scroll);
    if (hasTitle) { char title[200]; writePlainText(document->title, title, sizeof title); if (title[0]) say(X51WebTitle, 0, title); }
    if (isOther) showNew();
}

// Tells the styles what the pointer is over, what is held and where keys go.
static void noteStates(void) {
    if (!document || !page.items) return;
    const Node *over_ = document->hovered, *held = heldOn, *focus = page.focus;
    int shows = page.hasRing || (focus && focus->control && isTyped(focus->control));
    if (isStateOld) over_ = isPointerIn && !choices.rows ? elementAt(pointerX, pointerY) : NULL;
    isStateOld = 0;
    if (over_ == document->hovered && held == document->pressed && focus == document->focused && shows == document->showsFocus) return;
    const Node *const old[3] = { document->hovered, document->pressed, document->focused };
    document->hovered = over_; document->pressed = held; document->focused = focus;
    if (over_ != old[0]) noteState(document, ":hover", old[0], over_);
    if (held != old[1]) noteState(document, ":active", old[1], held);
    if (focus != old[2] || shows != document->showsFocus) {
        document->showsFocus = shows;
        noteState(document, ":focus", old[2], focus);
        noteState(document, ":focus-visible", old[2], focus);
        noteState(document, ":focus-within", old[2], focus);
    }
    if (document->wantsStyles) showChanges(1);
}

static struct { Node *node; int isAnimation; } arrived[32];
static int arrivedCount;
static void noteArrival(Node *node, int isAnimation) { if (arrivedCount < 32) { arrived[arrivedCount].node = node; arrived[arrivedCount++].isAnimation = isAnimation; } }

// The next picture of what is moving. Milliseconds until there is another one, or -1.
static int showMoves(void) {
    uint32_t now = x51Milliseconds();
    if (nextMove < 0 || !document) return -1;
    int left = (int)((uint32_t)nextMove - now);
    if (left > 0) return left;
    if (isAnnounced) return -1;         // the one before has not been drawn yet
    shiftPatches();
    arrivedCount = 0;
    int pause = moveThings(document, &page, now, scroll, height, &patches, noteArrival);
    uint32_t from = (uint32_t)-left < movePause ? (uint32_t)nextMove : now;     // a picture that is a little late does not make all others later
    nextMove = pause < 0 ? -1 : pause ? now + (uint32_t)pause : from + movePause;
    showPatches();
    for (int index = 0; index < arrivedCount; index++) if (scripts) tell(arrived[index].node->name[0] ? arrived[index].node : arrived[index].node->parent, arrived[index].isAnimation ? "animationend" : "transitionend");
    return pause < 0 ? -1 : (int)((uint32_t)nextMove - now);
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
        if ((item->kind == ItemText || item->kind == ItemImage) && !item->isFixed && !item->stick && item->y >= scroll) { first = item->node; before = item->y; }
    }
    arrange(1);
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
    for (const Image *image = document->images; image && all < PICTURE_LIMIT; image = image->next, all++) done += image->state == ImageHere || image->state == ImageFailed || !image->isNeeded;
    if (isPartial && !isStopped) { say(X51WebProgress, 55, ""); return; }
    say(X51WebProgress, all == done || isStopped ? 100 : (uint32_t)(60 + 39 * done / all), "");
}

static void endPlaying(void);
// Everything it needs is here: it takes the place of the page in sight.
static void beginScripts(void);
static void writeStore(void);
static void endRequests(void);
static void forgetPointer(void);
static Node *pressed;                   // what the button went down on, that does something
static enum { HoldNothing, HoldScroller, HoldField, HoldText } hold;
static void tellTitle(void) {
    char title[200];
    writePlainText(document->title, title, sizeof title);
    if (!title[0]) writePlainText(history[visit].address, title, sizeof title);
    say(X51WebTitle, 0, title);
}

// All of the page in sight is here now.
static void completePage(void) {
    isPartial = 0;
    isUnseen = 1;
    for (Control *control = document->controls; control && !page.focus; control = control->next) if (attributeOf(control->node, "autofocus") && !isDisabled(control->node) && itemOf(control->node)) page.focus = control->node;
    if (document->nextAddress && selfMoves < SELF_MOVE_LIMIT) moveTime = (x51Milliseconds() + (uint32_t)((document->nextDelay > 3600 ? 3600 : document->nextDelay) * 1000)) | 1;
    tellTitle();
    tellProgress();
    beginScripts();
}

static void endFrames(void);
static void showArriving(void) {
    closeChoices(&choices);
    tellWindow(scripts, "pagehide");
    writeStore();
    endFrames();
    endRequests();
    endScripts(scripts);
    endPlaying();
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
    heldOn = NULL;
    patches.count = 0;
    nextMove = -1;
    isStopped = 0;
    page.focus = NULL;
    page.hasRing = page.isSelected = 0;
    addVisit(arrivingAddress, 0);
    layOut();
    scroll = 0;
    if (going == GoingOn) goToMark(arrivingAddress); else scrollTo(history[visit].scroll);
    isSettling = 1;
    tellVisit();
    showAgain();
    if (!reader) { completePage(); return; }
    isPartial = 1;
    tellTitle();
    tellProgress();
}

// Pictures that are only wanted when somebody comes near them: those in sight are, and the ones of the next screen when nothing else is on its way.
static void needPicturesIn(Document *owner, const Page *shown, double place, double high) {
    int isWaiting = 0;
    double reach = high;
    for (const Image *image = owner->images; image && !isWaiting; image = image->next) isWaiting = image->state == ImageWanted && !image->isNeeded;
    if (!isWaiting) return;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe) reach = 0;
    for (int index = 0; index < shown->count; index++) {
        const Item *item = &shown->items[index];
        Image *image = item->kind == ItemImage ? item->node->image : NULL;
        if (image && !image->isNeeded && (item->isFixed || item->stick || (item->y < place + high + reach && item->y + item->height > place - reach))) image->isNeeded = 1;
    }
}

static Load *startPictureIn(Document *owner, Scripts *runtime, const char *from, Image *image) {
    Load *load = startLoad(&(Wish){ .address = image->address, .from = from, .image = image, .request = image->asks ? &(Request){ .method = "GET", .headers = "", .isSimple = 1, .sendsCookies = image->asks == 2 } : NULL });
    if (load) { load->document = owner; load->owner = runtime; }
    return load;
}

static Load *startPicture(Image *image) { return startPictureIn(document, scripts, history[visit].address, image); }

static int fetchFramePictures(int most) {
    int pause = -1;
    for (Frame *frame = frames; frame && most > 0; frame = frame->next) {
        if (!frame->document || frame->wantsNavigation) continue;
        int left = (int)(SCRIPT_PATIENCE - (x51Milliseconds() - frame->started));
        if (frame->scripts && left > 0 && !areOwnScriptsDone(frame->scripts)) {
            if (pause < 0 || left < pause) pause = left;
            continue;
        }
        needPicturesIn(frame->document, &frame->page, frame->scroll, frame->height);
        int count = 0;
        for (Image *image = frame->document->images; image && count < PICTURE_LIMIT && most > 0; image = image->next, count++) {
            if (image->state != ImageWanted || !image->isNeeded) continue;
            if (!startPictureIn(frame->document, frame->scripts, frame->address, image)) return pause;
            most--;
        }
    }
    return pause;
}

// Fetches what the page in sight wants to show, unless another one is on its way. The page's scripts come first: large
// pictures would take most of a slow line from them. Milliseconds until pictures wait for them no longer, or -1.
static int fetchPictures(void) {
    int count = 0;
    if (!document || arriving || isStopped) return -1;
    int left = (int)(SCRIPT_PATIENCE - (x51Milliseconds() - shownTime));
    if (left > 0 && !areOwnScriptsDone(scripts)) return left;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && !loads[index].image && !loads[index].request && (left > 0 || !loads[index].file) && !(reader && isPageLoad(&loads[index]))) return left > 0 ? left : -1;
    needPicturesIn(document, &page, scroll, height);
    // On a slow line large pictures would keep all else waiting. So some fetchers are left to what scripts ask for, and one
    // takes the picture that was wanted last, which is what the page is about now.
    int most = (scripts || reader) && together > SCRIPT_LOADS + 1 ? together - SCRIPT_LOADS : together, hasNewest = most == together;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && loads[index].image) { most--; hasNewest |= loads[index].isNewest; }
    Image *newest = NULL;
    for (Image *image = document->images; image && count < PICTURE_LIMIT; image = image->next, count++) if (image->state == ImageWanted && image->isNeeded) newest = image;
    if (newest && !hasNewest && most > 0) {
        Load *load = startPicture(newest);
        if (!load) return -1;
        load->isNewest = 1;
        most--;
    }
    count = 0;
    for (Image *image = document->images; image && count < PICTURE_LIMIT && most > 0; image = image->next, count++) {
        if (image->state != ImageWanted || !image->isNeeded) continue;
        if (!startPicture(image)) return -1;
        most--;
    }
    return fetchFramePictures(most);
}

static void finishPicture(Load *load) {
    Document *owner = load->document;
    Scripts *runtime = load->owner;
    Image *image = load->image;
    size_t length = load->bytes.length;
    Bitmap bitmap;
    image->state = load->answer.status == -X51ErrorConnectionLost && ++image->tries < TRY_LIMIT ? ImageWanted : ImageFailed;
    if (load->answer.status == 200 && load->answer.isDrawing && length && length == load->answer.size) { if (!openDrawing(owner, image, load->bytes.bytes, length)) image->state = ImageFailed; }
    else if (load->answer.status == 200 && length > sizeof bitmap && length == load->answer.size) {
        memcpy(&bitmap, load->bytes.bytes + length - sizeof bitmap, sizeof bitmap);
        bitmap.pixels = (uint32_t *)load->bytes.bytes;      // which are its beginning, and now the picture's
        memset(&load->bytes, 0, sizeof load->bytes);
        image->bitmap = bitmap;
        image->state = ImageHere;
        pictureBytes += length;
        forgetDrawings(owner, 1);
    }
    // Where it had its room already it only has to be drawn.
    int moves = image->state == ImageFailed ? image->isContent : image->movesPage;
    uint32_t pause = lastLayout * 4 > LAYOUT_PAUSE ? lastLayout * 4 : LAYOUT_PAUSE;
    if (owner == document) {
        if (moves && !layoutTime) layoutTime = (x51Milliseconds() + pause) | 1;
    } else if (moves) owner->wantsLayout = 1;
    endLoad(load);
    if (image->state != ImageWanted) tellPicture(runtime, image);
    if (owner == document) { tellProgress(); showAgain(); }
}

// Fetches the sheets a document still needs. 1: they are all here.
static int fetchSheets(Document *wanting, const char *pageAddress, Scripts *owner) {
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
        Load *load = startLoad(&(Wish){ .address = address, .from = pageAddress, .sheet = sheet });
        if (!load) return 0;       // when one of the others is here
        load->document = wanting;
        load->owner = owner;
        sheet->address = copyToPool(&wanting->pool, address, strlen(address));
        sheet->isLoading = 1;
        if (sheet->link) sheet->reference = attributeOf(sheet->link, "href");
        sheet->tries++;
    }
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && loads[index].sheet && loads[index].document == wanting) return 0;
    return 1;
}

static void fetchForArriving(void) { if (fetchSheets(arriving, arrivingAddress, NULL) && !reader) showArriving(); }

// MARK: A page while it comes

static void setBase(Document *taken) {
    char base[ADDRESS_LIMIT];
    if (!taken->base || !resolveAddress(arrivingAddress, taken->base, base, sizeof base)) strcpy(base, arrivingAddress);
    taken->address = copyToPool(&taken->pool, base, strlen(base));
}

static void dropEarly(void) { // scripts will not want them after all
    for (ScriptFile *file = early; file; file = file->next) {
        for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe && loads[index].file == file) endLoad(&loads[index]);
        free(file->text);
    }
    early = NULL;
}

static void noteEarly(const Document *taken, const Node *node) {
    char address[ADDRESS_LIMIT];
    ScriptFile **place = &early;
    if (!runsScripts || !earlyScript(taken, arrivingAddress, node, address, sizeof address)) return;
    for (; *place; place = &(*place)->next) if (strcmp((*place)->address, address) == 0) return;
    *place = takeFromPool(&pageOf(reader)->pool, sizeof **place);
    (*place)->address = copyToPool(&pageOf(reader)->pool, address, strlen(address));
}

// More of the page has been read.
static void noteArrived(void) {
    Document *taken = pageOf(reader);
    if (taken->base != takenBase) { takenBase = taken->base; setBase(taken); }
    for (SheetSource *sheet = taken->sheets; sheet; sheet = sheet->next) if (sheet->text && !sheet->hasImports) findImports(taken, sheet);
    for (const Node *node; (node = nextFound(reader));) noteEarly(taken, node);
    uint32_t pause = lastLayout * 4 > GROWTH_PAUSE ? lastLayout * 4 : GROWTH_PAUSE;
    if (taken == document && page.height > scroll + height * 2 && pause < HIDDEN_PAUSE) pause = HIDDEN_PAUSE;
    if (taken == document && taken->wantsLayout && !layoutTime) layoutTime = (x51Milliseconds() + pause) | 1;
}

// What a page's server says it is, in small letters; what characters it is in, or NULL.
static char *kindOfPage(const Load *load, char kind[128]) {
    for (size_t index = 0; index < 128; index++) kind[index] = (char)tolower((unsigned char)load->answer.kind[index]);
    char *charset = strstr(kind, "charset=");
    if (charset) { charset += 8 + (charset[8] == '"'); charset[strcspn(charset, "\"; ")] = 0; }
    kind[strcspn(kind, "; ")] = 0;
    return charset;
}

static void takeHeadOf(Load *load) {
    if (load->cookies.length) takeCookies(load->cookies.bytes);
    freeBuffer(&load->cookies);
    load->answer.cookieBytes = 0;       // or the page's next bytes would be taken for them
    if (load->answer.address[0]) strcpy(arrivingAddress, load->answer.address);
    if (!load->answer.isPost) { freeBuffer(&arrivingForm.body); memset(&arrivingForm, 0, sizeof arrivingForm); }
}

// Some of a page has come. Whether it is too much.
static int readAsItComes(Load *load) {
    char kind[128];
    if (!reader) {
        if (load->answerCount < sizeof load->answer || !load->bytes.length || load->cookies.length < load->answer.cookieBytes || load->headers.length < load->answer.headerBytes || load->answer.status < 0) return 0;
        const char *charset = kindOfPage(load, kind);
        if (!isAmong(kind, "text/html application/xhtml+xml") || !(reader = startReading(charset))) return 0;
        takeHeadOf(load);
        readTime = x51Milliseconds();
        readBytes = 0;
        takenBase = NULL;
        arriving = pageOf(reader);
        arriving->hasMovement = hasMovement;
        setBase(arriving);
    }
    readBytes += load->bytes.length;
    if (readOn(reader, load->bytes.bytes, load->bytes.length, 0)) noteArrived();
    load->bytes.length = 0;
    return readBytes > LARGEST_FILE;
}

static void endPage(const char *bytes, size_t length) { // the last of it
    readOn(reader, bytes, length, 1);
    noteArrived();
    endReading(reader);
    reader = NULL;
}

static void completeWhenHere(void) {
    if (!isPartial || reader || arriving || !fetchSheets(document, history[visit].address, scripts)) return;
    makeRoom();
    shownTime = x51Milliseconds();
    completePage();
}

// Fetches what a page that is on its way wants, and shows what there is of it. Milliseconds until it is looked at again, or -1.
static int goOnArriving(void) {
    int left = -1, count = 0, most = together > SCRIPT_LOADS + 1 ? together - SCRIPT_LOADS : 1;
    if (arriving) {
        if (fetchSheets(arriving, arrivingAddress, NULL)) {
            if (!reader) { showArriving(); return 0; }
            if (browser >= 0 && hasBegun(reader)) {
                left = (int)(readTime + EARLY_PAUSE - x51Milliseconds());
                if (left <= 0) { showArriving(); return 0; }
            }
        }
    } else if (isPartial) {
        if (reader) fetchSheets(document, history[visit].address, scripts); else completeWhenHere();
    }
    for (int index = 0; index < TOGETHER; index++) count += loads[index].pipe && loads[index].file;
    for (ScriptFile *file = early; file && count < most; file = file->next) if (file->state == FileWanted) {
        if (!startLoad(&(Wish){ .address = file->address, .from = arrivingAddress, .file = file })) break;
        count++;
    }
    return left;
}

static void stopAll(void) {
    for (int index = 0; index < TOGETHER; index++) if (!loads[index].request) endLoad(&loads[index]);     // what scripts asked for goes on until another page is here
    if (isPartial && !arriving) { // it stays as far as it has come
        if (reader) endPage("", 0);
        makeRoom();
        completePage();
    }
    endReading(reader);
    reader = NULL;
    dropEarly();
    freeDocument(arriving);
    arriving = NULL;
}

static void takeDocument(Document *taken) {
    arriving = taken;
    arriving->hasMovement = hasMovement;
    setBase(arriving);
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
    static const char head[] = "<!DOCTYPE html><title>Not found</title><body style=\"font-family:system-ui;margin:80px;color:#1b2433;background:#f6f8fb\"><h2>This page did not open</h2><p>";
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

// MARK: - Questions, which StrataSphere asks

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

// A page's own fonts, as soon as something on it is written in them.
static void fetchFonts(void) {
    if (!document || isStopped) return;
    if (takeFonts(document) && !layoutTime) layoutTime = x51Milliseconds() | 1;
    beginFonts(document);
    for (WebFont *font = document->fonts; font; font = font->next) if (font->state == FontLoading && font->source.state == FileWanted && !startLoad(&(Wish){ .address = font->source.address, .from = history[visit].address, .file = &font->source })) return;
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
    free(request->from);
    freeBuffer(&request->body);
    free(request);
}

static void finishRequest(Load *load) {
    Request *request = load->request;
    Scripts *owner = request->owner;
    Load done = *load;
    int number = request->number, isStreaming = request->isStreaming;
    memset(&load->bytes, 0, sizeof load->bytes);
    memset(&load->headers, 0, sizeof load->headers);
    addToBuffer(&done.bytes, "", 0);
    addToBuffer(&done.headers, "", 0);
    endLoad(load);
    dropRequest(request);
    if (isStreaming) streamAnswerScripts(owner, number, done.answer.status < 0 || !done.isDone ? ScriptFetchError : ScriptFetchEnd, done.answer.status, done.answer.address, done.headers.bytes, NULL, 0);
    else answerScripts(owner, number, done.answer.status, done.answer.address, done.headers.bytes, done.bytes.bytes, done.bytes.length);
    freeBuffer(&done.bytes);
    freeBuffer(&done.headers);
}

// Detach callback data first: draining promises can cancel this request or all of them.
static void streamRequest(Load *load) {
    Scripts *owner = load->request->owner;
    int number = load->request->number, status = load->answer.status;
    char address[ADDRESS_LIMIT];
    strlcpy(address, load->answer.address, sizeof address);
    if (!load->hasHeaders && hasLoadHeaders(load)) {
        if (status < 0) { finishRequest(load); return; }
        if (load->cookies.length) takeCookies(load->cookies.bytes);
        freeBuffer(&load->cookies);
        Buffer headers = load->headers;
        memset(&load->headers, 0, sizeof load->headers);
        addToBuffer(&headers, "", 0);
        load->hasHeaders = 1;
        streamAnswerScripts(owner, number, ScriptFetchHeaders, status, address, headers.bytes, NULL, 0);
        freeBuffer(&headers);
    } else if (load->hasHeaders && load->bytes.length && load->request->wantsPart) {
        Buffer bytes = load->bytes;
        memset(&load->bytes, 0, sizeof load->bytes);
        load->request->wantsPart = 0;
        streamAnswerScripts(owner, number, ScriptFetchPart, status, address, "", bytes.bytes, bytes.length);
        freeBuffer(&bytes);
    }
}

static void endRequests(void) {
    for (int index = 0; index < TOGETHER; index++) if (loads[index].request) endLoad(&loads[index]);
    while (requests) dropRequest(requests);
}

static void finishSheet(Load *load) {
    SheetSource *sheet = load->sheet;
    Document *owner = load->document;
    Scripts *runtime = load->owner;
    sheet->isLoading = 0;
    sheet->isLost = load->answer.status == -X51ErrorConnectionLost;
    if (load->answer.status == 200) {
        sheet->text = copyToPool(&owner->pool, load->bytes.bytes ? load->bytes.bytes : "", load->bytes.length);
        if (load->answer.address[0]) sheet->address = copyToPool(&owner->pool, load->answer.address, strlen(load->answer.address));
        findImports(owner, sheet);
        owner->hasOtherSheets = 1;
        owner->wantsLayout = 1;
    }
    endLoad(load);
    if (owner == arriving) return;
    if (owner == document && isPartial) { if (!layoutTime) layoutTime = x51Milliseconds() | 1; return; }
    if (sheet->link) tellScripts(runtime, (Node *)sheet->link, sheet->text ? "load" : "error", &plainEvent);
}

static void takeFrameDocument(Frame *frame, Document *taken) {
    frame->document = taken;
    frame->state = taken ? FrameHere : FrameFailed;
    if (!taken) return;
    char base[ADDRESS_LIMIT];
    if (!taken->base || !resolveAddress(frame->address, taken->base, base, sizeof base)) strcpy(base, frame->address);
    taken->address = copyToPool(&taken->pool, base, strlen(base));
    taken->hasMovement = hasMovement;
    for (SheetSource *sheet = taken->sheets; sheet; sheet = sheet->next) if (sheet->text) findImports(taken, sheet);
}

static void finishFrame(Load *load) {
    Frame *frame = load->frame;
    char kind[128];
    const char *charset = kindOfPage(load, kind);
    Document *taken = NULL;
    if (load->answer.status >= 200 && load->answer.status < 300 && load->isDone &&
        isAmong(kind, "text/html application/xhtml+xml")) {
        if (load->answer.address[0]) strlcpy(frame->address, load->answer.address, sizeof frame->address);
        taken = readDocument(load->bytes.bytes ? load->bytes.bytes : "", load->bytes.length, charset);
    }
    endLoad(load);
    takeFrameDocument(frame, taken);
}

static ScriptHost frameHost;

static Frame *frameOf(Document *owner) {
    for (Frame *frame = frames; frame; frame = frame->next) if (frame->document == owner) return frame;
    return NULL;
}

static void clearFrameDocument(Frame *frame) {
    for (int index = 0; index <= TOGETHER; index++)
        if (loads[index].frame == frame || (frame->document && loads[index].document == frame->document)) endLoad(&loads[index]);
    endScripts(frame->scripts);
    frame->scripts = NULL;
    freePage(&frame->page);
    freeDocument(frame->document);
    frame->document = NULL;
    frame->over = frame->pressedOn = NULL;
    frame->page.focus = NULL;
    frame->isComplete = frame->triedScripts = 0;
    frame->width = frame->height = frame->scroll = 0;
    Image *image = frame->node->image;
    if (image) {
        free(image->bitmap.pixels); image->bitmap.pixels = NULL;
        free(image->shown); image->shown = NULL;
        forgetKeptAround(frame->node, 1);
        showAgain();
    }
}

static void dropFrame(Frame *frame) {
    clearFrameDocument(frame);
    freeBuffer(&frame->navigation.body);
    free(frame->source);
    free(frame->inlineText);
    free(frame);
}

static void endFrames(void) {
    while (frames) {
        Frame *frame = frames;
        frames = frame->next;
        dropFrame(frame);
    }
}

static int sameFrameText(const char *one, const char *other) { return one && other ? strcmp(one, other) == 0 : one == other; }

static void fetchFrames(void) {
    Frame **place = &frames;
    int count = 0;
    while (*place) {
        Frame *frame = *place;
        if (frame->parent != document || !isInDocument(document, frame->node) ||
            !sameFrameText(frame->source, attributeOf(frame->node, "src")) ||
            !sameFrameText(frame->inlineText, attributeOf(frame->node, "srcdoc"))) {
            *place = frame->next;
            dropFrame(frame);
        } else { count++; place = &frame->next; }
    }
    if (!document || arriving || isStopped) return;
    for (Node *node = document->root; node && count < FRAME_LIMIT; node = nodeAfter(node, document->root)) {
        if (strcmp(node->name, "iframe") != 0) continue;
        Frame *frame = frames;
        while (frame && frame->node != node) frame = frame->next;
        if (frame) continue;
        frame = calloc(1, sizeof *frame);
        if (!frame) return;
        frame->node = node;
        frame->parent = document;
        frame->owner = scripts;
        const char *source = attributeOf(node, "src"), *inlineText = attributeOf(node, "srcdoc");
        frame->source = source ? strdup(source) : NULL;
        frame->inlineText = inlineText ? strdup(inlineText) : NULL;
        if ((source && !frame->source) || (inlineText && !frame->inlineText)) { dropFrame(frame); return; }
        frame->next = frames;
        frames = frame;
        count++;
        if (inlineText || !source || !source[0] || strcmp(source, "about:blank") == 0) {
            strlcpy(frame->address, history[visit].address, sizeof frame->address);
            takeFrameDocument(frame, readDocument(inlineText ? inlineText : "", inlineText ? strlen(inlineText) : 0, "utf-8"));
        } else if (!resolveAddress(document->address, source, frame->address, sizeof frame->address) ||
                   !(strncmp(frame->address, "https://", 8) == 0 ||
                     (strncmp(frame->address, "http://", 7) == 0 && strncmp(history[visit].address, "https:", 6) != 0) ||
                     (strncmp(frame->address, "file://", 7) == 0 && strncmp(history[visit].address, "file:", 5) == 0))) frame->state = FrameFailed;
    }
    for (Frame *frame = frames; frame; frame = frame->next) {
        if (frame->wantsNavigation) {
            clearFrameDocument(frame);
            strlcpy(frame->address, frame->navigation.address, sizeof frame->address);
            frame->wantsNavigation = 0;
            frame->state = FrameWanted;
        }
        if (frame->state == FrameWanted) {
            Load *load = startLoad(&(Wish){ .address = frame->address, .from = history[visit].address, .form = frame->navigation.isPost ? &frame->navigation : NULL });
            if (!load) return;
            load->frame = frame;
            load->owner = frame->owner;
            frame->state = FrameLoading;
            freeBuffer(&frame->navigation.body);
            memset(&frame->navigation, 0, sizeof frame->navigation);
        }
        if (frame->state == FrameHere && !frame->triedScripts && scripts && runsScripts) {
            frame->owner = scripts;
            frame->triedScripts = 1;
            ScriptHost host = frameHost;
            host.referrer = history[visit].address;
            frame->scripts = startFrameScripts(frame->owner, frame->node, frame->document, frame->address, &host);
            frame->started = x51Milliseconds();
        }
    }
}

// All of it is here, or as much as there will be.
static void finishLoad(Load *load) {
    char kind[128], *charset;
    Document *taken = NULL;
    int status = load->answer.status;
    if (reader && isPageLoad(load)) {
        endPage(load->bytes.bytes ? load->bytes.bytes : "", load->bytes.length);
        endLoad(load);
        if (arriving) { say(X51WebProgress, 50, ""); fetchForArriving(); } else completeWhenHere();
        return;
    }
    if (isPageLoad(load)) takeHeadOf(load); else if (load->cookies.length) takeCookies(load->cookies.bytes);
    if (load->frame) { finishFrame(load); return; }
    if (load->image) { finishPicture(load); return; }
    if (load->file) { finishFile(load); return; }
    if (load->request) { finishRequest(load); return; }
    if (load->sheet) {
        Document *owner = load->document;
        finishSheet(load);
        if (owner == arriving) fetchForArriving();
        return;
    }
    charset = kindOfPage(load, kind);
    if (status >= 0 && load->bytes.length) {
        const char *bytes = load->bytes.bytes;
        size_t length = load->bytes.length;
        if (isAmong(kind, "text/html application/xhtml+xml") || (!kind[0] && bytes[strspn(bytes, " \r\n\t")] == '<')) taken = readDocument(bytes, length, charset);
        else if (!kind[0] || strncmp(kind, "text/", 5) == 0 || strstr(kind, "json") || (strstr(kind, "xml") && !strstr(kind, "svg")) || strstr(kind, "javascript")) {
            const char *name = strrchr(arrivingAddress, '/');
            taken = readPlainText(bytes, length, name ? name + 1 : "");
        } else if (isAmong(kind, "image/png image/jpeg image/jpg image/gif image/webp image/svg+xml")) { // a page with nothing else on it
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

// MARK: - What StrataSphere says

// What was typed as an address: as it is, with https before it, a file, or words to search for.
static void goTo(const char *typed) {
    char address[ADDRESS_LIMIT];
    while (isBlank(*typed)) typed++;
    size_t length = strlen(typed);
    while (length && isBlank(typed[length - 1])) length--;
    int isGuess = 0, count = (int)length, hasSpace = memchr(typed, ' ', length) != NULL;
    const char *point = memchr(typed, '.', length);
    if (length + 64 > sizeof address) return;
    if (!length) strcpy(address, "https://duckduckgo.com/");
    else if (typed[0] == '/') snprintf(address, sizeof address, "file://%.*s", count, typed);
    else if (strncmp(typed, "http://", 7) == 0 || strncmp(typed, "https://", 8) == 0 || strncmp(typed, "file:///", 8) == 0 || strncmp(typed, "about:", 6) == 0) snprintf(address, sizeof address, "%.*s", count, typed);
    else if (!hasSpace && (point || strncmp(typed, "localhost", 9) == 0)) { snprintf(address, sizeof address, "https://%.*s", count, typed); isGuess = 1; }
    else {
        Buffer search = { 0 };
        addToBuffer(&search, "https://duckduckgo.com/?q=", sizeof "https://duckduckgo.com/?q=" - 1);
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


static double preciseTime(void) { struct X51Clock clock; x51ReadUptime(&clock); return clock.uptimeSeconds * 1e3 + clock.uptimeMicroseconds / 1e3; }

static const Picture *latePicture;      // the window a canvas is still on its way to, while scripts already draw the next one

static void paintFrames(void);

static void takePicture(const struct X51WebMessage *message) {
    static uint32_t share;
    static char *memory;
    paintFrames();
    int isWhole = isStale || message->value, isWanted = isWhole || hasMoved || patches.count;
    isAnnounced = 0;
    static struct { uint32_t share; char *memory; } known[4];       // a window has one until its size changes, or four that take turns
    static int oldest;
    if (!memory || share != message->share) {
        int which = 0;
        while (which < 4 && (!known[which].memory || known[which].share != message->share)) which++;
        if (which == 4) {
            which = oldest;
            oldest = (oldest + 1) % 4;
            if (known[which].memory) x51UnmapShare(known[which].memory);
            known[which].share = message->share;
            known[which].memory = x51MapShare(message->share);
        }
        share = message->share;
        memory = known[which].memory;
        facet.aim = (uint8_t *)memory;
        facetAim = share;
        isWhole = 1;
    }
    say(X51WebPictureTaken, 0, "");
    Said *answer = firstSaid;
    while (answer->next) answer = answer->next;
    answer->message.share = message->share;
    canvasFills = 0;
    if (!isWanted || !memory || message->width != width * scale || message->height != height * scale) return;
    Picture picture = { memory + message->byteOffset, message->bytesPerRow, message->width, message->height, scale };
    facet.aimBytes = message->byteOffset + (size_t)message->bytesPerRow * (size_t)message->height;
    Patch drawn = { 0, 0, message->width, message->height };
    letCanvasBeLate(!choices.rows);
    int isPart = !isWhole && !hasMoved && !choices.rows;        // the scroller stays as it is
    if (isPart) shiftPatches();
    for (int index = 0; index < patches.count; index++) if (patches.list[index].right >= width - 2 * SCROLLER_WIDTH) isPart = 0;
    if (isWhole || choices.rows) { if (choices.rows || !document || !paintAroundCanvas(&page, scroll, &picture)) paintPage(&page, scroll, &picture); }     // white, before there is one
    else {
        uint32_t start = x51Milliseconds();
        if (!isPart) paintScrolled(&page, drawnScroll, scroll, &picture);
        if (patches.count) {
            shiftPatches();
            Patch part = paintPatches(&page, scroll, &picture, &patches);
            if (isPart) drawn = part;
            uint32_t took = x51Milliseconds() - start;
            if (!hasTransitions(document)) took *= 2;       // what goes on and on leaves time for others
            movePause = took < 16 ? 16 : took > 1000 ? 1000 : took;
        }
    }
    letCanvasBeLate(0);
    patches.count = 0;
    hasMoved = 0;
    drawnScroll = scroll;
    isStale = 0;
    int isAll = !isPart || drawn.right > (width - SCROLLER_WIDTH) * scale;       // what is blurred reaches farther
    if (isAll) {
        if (isPart) { finishLateCanvas(&page, scroll, &picture); paintScrolled(&page, scroll, scroll, &picture); }
        drawn = (Patch){ 0, 0, message->width, message->height };
    }
    if (drawn.left < drawn.right && drawn.top < drawn.bottom) {
        answer->message.x = (int32_t)drawn.left; answer->message.y = (int32_t)drawn.top;
        answer->message.width = (int32_t)(drawn.right - drawn.left);
        answer->message.height = (int32_t)(drawn.bottom - drawn.top);
        answer->message.value = canvasFills && !choices.rows;
    }
    if (isCanvasLate()) {
        latePicture = &picture;
        document->holdsFrames = 0;
        // The next picture may be due before the GPU is done with this one. Then scripts begin it on time, and all pictures come
        // equally far apart; else one would come early and the one after it late.
        static double usual;                // milliseconds the GPU takes
        double begun = preciseTime();
        for (int turn = 0; scripts && isComplete && !document->hasNewPixels && turn < 20; turn++) {
            int pause = runScripts(scripts);
            if (document->hasNewPixels || wanted.what != WantNothing || pause < 0 || preciseTime() + pause - begun > usual) break;
            x51Sleep((uint32_t)(pause ? pause : 1));
        }
        latePicture = NULL;
        if (document->hasNewPixels) beginCanvases(document);
        double waited = preciseTime();
        awaitLateCanvas();
        double now = preciseTime();
        usual = now - waited > 0.3 && now - begun < 100 ? now - begun : usual * 0.998;
        finishLateCanvas(&page, scroll, &picture);
    }
    if (isAll) paintScroller(scrollerOf(&page, scroll, height), &picture);
    paintChoices(&choices, &picture);
}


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
        double y = pointerY + scrollFor(item, scroll);
        if (item->kind != ItemClip || item->node->scrollRange <= 0 || item->style->isHidden || pointerX < item->x || pointerX >= item->x + item->width || y < item->y || y >= item->y + item->height) continue;
        if (item->clip && (pointerX < item->clip->left || pointerX >= item->clip->right || y < item->clip->top || y >= item->clip->bottom)) continue;
        Node *node = item->node;
        double place = node->scrolled + distance;
        place = place < 0 ? 0 : place > node->scrollRange ? node->scrollRange : place;
        if (place == node->scrolled) continue;
        node->scrolled = place;
        arrange(1);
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
    if (!item || item->isFixed || item->stick) return;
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
    arrange(1);
    scrollTo(scroll);
    showAgain();
}

static void openChoice(Control *control) {
    const Item *item = itemOf(control->node);
    if (!item) return;
    double y = item->y - scrollFor(item, scroll), edge = 4;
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
        sendForm(form, control, item ? (int)(x - item->x) : 0, item ? (int)(y - (item->y - scrollFor(item, scroll))) : 0);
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
        showChanges(0);
    }
    Node *node = thingAt(nodeAt(&page, x, y + scroll, scroll));
    Control *control = node ? node->control : NULL;
    if (page.isSelected) { page.isSelected = 0; showAgain(); }
    if (control && isField(node) && !isDisabled(node) && (isTyped(control) || control->rows)) {
        const Item *item = itemOf(node);
        double fromTop = item ? y - (item->y - scrollFor(item, scroll)) : 0;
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
    if (scripts && strcmp(pressedOn->name, "canvas") == 0) return;       // what is drawn there is moved, not text beside it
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
        int place = item ? fieldPlaceAt(item, x - item->x, y - (item->y - scrollFor(item, scroll))) : control->caret;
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

static int useFramePointer(const struct X51WebMessage *message);

static void usePointer(const struct X51WebMessage *message) {
    pointerX = message->x;
    pointerY = message->y;
    isPointerIn = pointerX >= 0 && pointerY >= 0;
    isStateOld = 1;
    if (message->kind == X51WebButtonUp) heldOn = NULL;
    if (!document) return;
    if (useFramePointer(message)) return;
    if (message->kind == X51WebPointerMoved && !isPointerIn) return;
    if (message->kind == X51WebButtonDown) { heldOn = elementAt(message->x, message->y); pressButton(message->x, message->y, (int)message->value); return; }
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

static uint8_t heldKeys[256];           // by their usage, those that scripts have been told of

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

static int modifiersFor(int modifiers) { return (modifiers & X51_MODIFIER_SHIFT ? 1 : 0) | (modifiers & X51_MODIFIER_CONTROL ? 2 : 0) | (modifiers & X51_MODIFIER_OPTION ? 4 : 0) | (modifiers & X51_MODIFIER_COMMAND ? 8 : 0); }

// What a key is called for scripts. `letter`: what it types, or 0.
static ScriptEvent nameKey(uint32_t usage, char letter) {
    static const char *const names[] = { "Enter", "Escape", "Backspace", "Tab", " " }, *const codes[] = { "Enter", "Escape", "Backspace", "Tab", "Space" };
    static const char *const signs[] = { "Minus", "Equal", "BracketLeft", "BracketRight", "Backslash", "Backslash", "Semicolon", "Quote", "Backquote", "Comma", "Period", "Slash", "CapsLock" };
    static const char *const moves[] = { "Home", "PageUp", "Delete", "End", "PageDown", "ArrowRight", "ArrowLeft", "ArrowDown", "ArrowUp" };
    static const char *const holds[] = { "Control", "Shift", "Alt", "Meta" }, *const holdCodes[] = { "ControlLeft", "ShiftLeft", "AltLeft", "MetaLeft", "ControlRight", "ShiftRight", "AltRight", "MetaRight" };
    static char key[4], code[8];
    key[0] = letter; key[1] = code[0] = 0;
    ScriptEvent event = { .key = letter >= ' ' ? key : "Unidentified", .code = code };
    if (usage >= KeyReturn && usage <= KeySpace) { event.key = names[usage - KeyReturn]; event.code = codes[usage - KeyReturn]; }
    else if (usage > KeySpace && usage <= 0x39) event.code = signs[usage - KeySpace - 1];
    else if (usage >= 0x3A && usage < 0x3A + 12) { snprintf(code, sizeof code, "F%d", (int)usage - 0x39); snprintf(key, sizeof key, "F%d", (int)usage - 0x39); event.key = key; }
    else if (usage >= KeyHome && usage <= KeyUp) event.key = event.code = moves[usage - KeyHome];
    else if (usage == KeyEnter) { event.key = "Enter"; event.code = "NumpadEnter"; }
    else if (usage >= 4 && usage < 4 + 26) snprintf(code, sizeof code, "Key%c", 'A' + (int)usage - 4);
    else if (usage >= 0x1E && usage < 0x28) snprintf(code, sizeof code, "Digit%c", usage == 0x27 ? '0' : '1' + (int)usage - 0x1E);
    else if (usage >= 0xE0 && usage < 0xE8) { event.key = holds[usage % 4]; event.code = holdCodes[usage - 0xE0]; }
    return event;
}

// Whether scripts keep it for themselves.
static int tellKey(uint32_t usage, int modifiers, const char *text) {
    if (!scripts) return 0;
    ScriptEvent event = nameKey(usage, text[0]);
    event.modifiers = modifiersFor(modifiers);
    if (usage < sizeof heldKeys) { event.clicks = heldKeys[usage] != 0; heldKeys[usage] = text[0] >= ' ' ? (uint8_t)text[0] : 1; }      // it goes down again and again while it is held
    Node *node = page.focus ? (Node *)page.focus : document->body;
    int isTaken = tellScripts(scripts, node, "keydown", &event);
    if (!isTaken && (text[0] >= ' ' || usage == KeyReturn || usage == KeyEnter) && usage != KeyDelete) { if (usage == KeyReturn || usage == KeyEnter) event.key = "Enter"; isTaken = tellScripts(scripts, node, "keypress", &event); }
    return isTaken;
}

static void releaseKey(uint32_t usage) { // 0: all of them
    for (uint32_t one = usage ? usage : 1; one < sizeof heldKeys && (!usage || one == usage); one++) {
        if (!heldKeys[one]) continue;
        ScriptEvent event = nameKey(one, heldKeys[one] >= ' ' ? (char)heldKeys[one] : 0);
        heldKeys[one] = 0;
        if (scripts && document) tellScripts(scripts, page.focus ? (Node *)page.focus : document->body, "keyup", &event);
    }
    if (!usage && scripts) tellWindow(scripts, "blur");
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
    if (read(browser, &heard->message, sizeof heard->message) != sizeof heard->message) exit(0);   // StrataSphere has gone
    *lastHeard = heard;
    lastHeard = &heard->next;
    return heard;
}

static int isUnwanted(void) {
    for (Heard *heard; (heard = keepHeard(0));) if (isLeaving(heard->message.kind)) return 1;
    return 0;
}

static void notePage(const char *text) { if (browser < 0) fprintf(stderr, "%s\n", text); }
static const Page *pageNow(void) { showChanges(0); return &page; }
static void giveView(double *wide, double *high, double *place, int *times) { *wide = width; *high = height; *place = scroll; *times = scale; }
static void lead(const char *address, int isInstead) { wanted.what = WantLead; wanted.isInstead = isInstead || !isComplete; strlcpy(wanted.address, address, sizeof wanted.address); }
static void move(int steps) { wanted.what = WantMove; wanted.steps = steps; }
static void visitAs(const char *address, int isInstead) { going = isInstead ? GoingOver : GoingOn; addVisit(address, 1); tellVisit(); }
static int countVisits(void) { return visitCount; }

static void addRequest(Scripts *owner, const char *from, const ScriptRequest *asked) {
    Request *request = calloc(1, sizeof *request), **place = &requests;
    if (!request) exit(1);
    *request = (Request){ .number = asked->number, .method = strdup(asked->method), .address = strdup(asked->address), .headers = strdup(asked->headers), .hasBody = asked->body != NULL, .isOpen = asked->isOpen, .isSimple = asked->isSimple, .sendsCookies = asked->sendsCookies, .isStreaming = asked->isStreaming, .owner = owner, .from = strdup(from) };
    addToBuffer(&request->body, asked->body ? asked->body : "", asked->bodyLength);
    while (*place) place = &(*place)->next;
    *place = request;
}
static void stopRequest(Scripts *owner, int number) {
    Request *request = requests;
    while (request && (request->owner != owner || request->number != number)) request = request->next;
    for (int index = 0; index < TOGETHER; index++) if (request && loads[index].request == request) endLoad(&loads[index]);
    if (request) dropRequest(request);
}

static void pullRequest(Scripts *owner, int number) {
    for (Request *request = requests; request; request = request->next) if (request->owner == owner && request->number == number && request->isStreaming) { request->wantsPart = 1; return; }
}

static void endFetchingIn(Scripts *owner) {
    for (int index = 0; index <= TOGETHER; index++) if (loads[index].owner == owner || (loads[index].request && loads[index].request->owner == owner)) endLoad(&loads[index]);
    for (Request *request = requests, *next; request; request = next) {
        next = request->next;
        if (request->owner == owner) dropRequest(request);
    }
}

// For what a script cannot go on without. The page stands still meanwhile, though not for a user who leaves it.
static char *fetchNow(const char *from, const char *address, size_t *length, int isOpen) {
    static char none[] = "", get[] = "GET";
    Request request = { .method = get, .headers = none, .isSimple = 1 };
    Load *load = &loads[TOGETHER];
    ScriptFile file = { 0 };
    char *text = NULL;
    if (load->pipe || !startLoadIn(load, &(Wish){ .address = address, .from = from, .file = isOpen ? &file : NULL, .request = isOpen ? NULL : &request })) return NULL;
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

static void giveCookiesAt(const char *address, Buffer *text) { readCookies(); addCookies(&jar, address, ReachScript, universalTime(), text); }
static void takeScriptCookieAt(const char *address, const char *line) {
    Buffer whole = { 0 };
    if (strpbrk(line, "\t\n\r") || strncmp(address, "http", 4) != 0) return;
    for (const char *part = strchr(line, ';'); part; part = strchr(part + 1, ';')) { const char *name = part + 1; while (*name == ' ') name++; if (strcspn(name, "; =") == 8 && tolower((unsigned char)*name) == 'h' && tolower((unsigned char)name[4]) == 'o') return; }     // HttpOnly: only a server says so
    const char *const parts[] = { address, "\t", line, "\n" };
    for (int index = 0; index < 4; index++) addToBuffer(&whole, parts[index], strlen(parts[index]));
    takeCookies(whole.bytes);
    freeBuffer(&whole);
}

// What a site keeps here is a file of its own, called after it.
static int findStore(const char *address, char *path, size_t capacity) {
    const char *home = getenv("HOME");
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
static Buffer stored;           // that is still to be written, for the address at the time of the call
static char storedAddress[ADDRESS_LIMIT];
static uint32_t storeTime;
static void writeStore(void) {
    char path[X51_LONGEST_PATH], fresh[X51_LONGEST_PATH + 16];
    if (!storeTime) return;
    storeTime = 0;
    if (!findStore(storedAddress, path, sizeof path)) { freeBuffer(&stored); return; }
    snprintf(fresh, sizeof fresh, "%s.%d", path, (int)getpid());
    int file = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file < 0) return;
    int isWritten = write(file, stored.bytes, stored.length) == (ssize_t)stored.length;
    close(file);
    if (!isWritten || rename(fresh, path) < 0) unlink(fresh);
    freeBuffer(&stored);
}
static void readStoreAt(const char *address, Buffer *text) {
    char path[X51_LONGEST_PATH], bytes[4096];
    writeStore();
    int file = findStore(address, path, sizeof path) ? open(path, O_RDONLY | O_CLOEXEC) : -1, count;
    addToBuffer(text, "", 0);
    if (file < 0) return;
    while ((count = (int)read(file, bytes, sizeof bytes)) > 0 && text->length < STORE_LIMIT) addToBuffer(text, bytes, (size_t)count);
    close(file);
}
static void keepStoreAt(const char *address, const char *text, size_t length) {
    if (length > STORE_LIMIT || strlen(address) >= sizeof storedAddress) return;
    if (storeTime && strcmp(address, storedAddress) != 0) writeStore();
    strcpy(storedAddress, address);
    stored.length = 0;
    addToBuffer(&stored, text, length);
    if (!storeTime) storeTime = (x51Milliseconds() + 500) | 1;
}

static void sayAloud(const char *text) { if (browser < 0) printf("%s\n", text); else say(X51WebQuestion, 0, text); }
static int askUser(const char *text) {
    if (browser < 0) return 0;
    if (latePicture) finishLateCanvas(&page, scroll, latePicture);      // it is said to be taken before the answer comes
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

static const Item *frameItem(const Frame *frame) {
    for (int index = 0; index < page.count; index++) {
        const Item *item = &page.items[index];
        if (item->node == frame->node && item->kind == ItemImage && !item->style->isHidden) return item;
    }
    return NULL;
}

static const Page *pageIn(Document *owner) {
    if (owner == document) return pageNow();
    Frame *frame = frameOf(owner);
    if (!frame) return NULL;
    pageNow();
    const Item *item = frameItem(frame);
    double wide = item ? item->width : 300, high = item ? item->height : 150;
    int resized = frame->width != wide || frame->height != high || owner->scale != scale;
    frame->width = wide; frame->height = high; owner->scale = scale;
    if (!frame->page.document || resized) styleDocument(owner, wide, high);
    if (updateLooks(owner, wide, high) || resized || !frame->page.document) {
        layOutDocument(owner, wide, high, &frame->page);
        lookAgain(frame->scripts);
        showAgain();
    }
    return &frame->page;
}

static void paintFrames(void) {
    size_t kept = 0;
    for (Frame *frame = frames; frame; frame = frame->next) {
        if (!frame->document || frame->wantsNavigation) continue;
        pageIn(frame->document);
        const Item *item = frameItem(frame);
        Image *image = frame->node->image;
        if (!image) continue;
        double across = ceil(frame->width * scale), down = ceil(frame->height * scale), edges[4];
        int visible = item && seenPlace(item, scroll, edges) && edges[2] > 0 && edges[0] < width && edges[3] > 0 && edges[1] < height;
        if (!visible || !isfinite(across) || !isfinite(down) || across < 1 || down < 1 || across * down > 4000000 || kept + (size_t)(across * down) > 16000000) {
            free(image->bitmap.pixels); image->bitmap.pixels = NULL;
            free(image->shown); image->shown = NULL;
            continue;
        }
        int columns = (int)across, rows = (int)down;
        size_t count = (size_t)columns * rows;
        kept += count;
        if (image->bitmap.columns != columns || image->bitmap.rows != rows) {
            free(image->bitmap.pixels); image->bitmap.pixels = NULL;
        }
        image->bitmap.columns = columns; image->bitmap.rows = rows;
        if (!image->bitmap.pixels) image->bitmap.pixels = malloc(count * sizeof *image->bitmap.pixels);
        free(image->shown); image->shown = NULL;
        if (!image->bitmap.pixels) continue;
        if (frame->document->hasNewPixels) {
            Patches changed = { 0 };
            showGls(frame->document);
            beginCanvases(frame->document);
            showCanvases(frame->document, &frame->page, frame->scroll, frame->height, &changed);
        }
        size_t videoPixels = 0;
        for (Image *video = frame->document->drawings; video; video = video->next) {
            if (!video->video) continue;
            const Item *shown = NULL;
            double place[4];
            for (int index = 0; index < frame->page.count; index++) {
                const Item *one = &frame->page.items[index];
                if (one->node == video->video && one->kind == ItemImage && !one->style->isHidden &&
                    seenPlace(one, frame->scroll, place) && place[2] > 0 && place[0] < frame->width && place[3] > 0 && place[1] < frame->height) { shown = one; break; }
            }
            double wide = shown ? ceil(shown->width * scale) : 0, high = shown ? ceil(shown->height * scale) : 0;
            free(video->shown); video->shown = NULL;
            if (!video->videoTexture || !isfinite(wide) || !isfinite(high) || wide < 1 || high < 1 || wide * high > 4000000 || videoPixels + (size_t)(wide * high) > 4000000) {
                free(video->bitmap.pixels); video->bitmap.pixels = NULL;
                continue;
            }
            int w = (int)wide, h = (int)high;
            size_t pixels = (size_t)w * h;
            videoPixels += pixels;
            if (video->bitmap.columns != w || video->bitmap.rows != h) { free(video->bitmap.pixels); video->bitmap.pixels = NULL; }
            video->bitmap.columns = w; video->bitmap.rows = h;
            if (!video->bitmap.pixels) video->bitmap.pixels = malloc(pixels * sizeof *video->bitmap.pixels);
            if (video->bitmap.pixels && !takeCardPicture(video->videoTexture, video->bitmap.pixels, w, h)) {
                free(video->bitmap.pixels); video->bitmap.pixels = NULL;
            }
            forgetKeptAround(video->video, 1);
        }
        Picture picture = { image->bitmap.pixels, columns * 4, columns, rows, scale };
        paintPage(&frame->page, frame->scroll, &picture);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        for (size_t index = 0; index < count; index++) image->bitmap.pixels[index] = __builtin_bswap32(image->bitmap.pixels[index]);
#endif
        forgetKeptAround(frame->node, 1);
    }
}
static void viewIn(Document *owner, double *wide, double *high, double *place, int *times) {
    if (owner == document) { giveView(wide, high, place, times); return; }
    Frame *frame = frameOf(owner);
    pageIn(owner);
    *wide = frame ? frame->width : 0; *high = frame ? frame->height : 0;
    *place = frame ? frame->scroll : 0; *times = scale;
}
static void scrollIn(Document *owner, double place) {
    if (owner == document) { scrollTo(place); return; }
    Frame *frame = frameOf(owner);
    if (!frame) return;
    double most = frame->page.height - frame->height;
    place = fmax(0, fmin(place, most));
    if (frame->scroll == place) return;
    frame->scroll = place;
    showAgain();
    lookAgain(frame->scripts);
    tellWindow(frame->scripts, "scroll");
}
static int mayFrameLead(Frame *frame, const char *address) {
    return strncmp(address, "https://", 8) == 0 ||
        (strncmp(address, "http://", 7) == 0 && strncmp(frame->address, "https:", 6) != 0 && strncmp(history[visit].address, "https:", 6) != 0) ||
        (strncmp(address, "file://", 7) == 0 && strncmp(frame->address, "file:", 5) == 0);
}
static void leadIn(Document *owner, const char *address, int isInstead) {
    if (owner == document) { lead(address, isInstead); return; }
    Frame *frame = frameOf(owner);
    if (!frame || !mayFrameLead(frame, address)) return;
    freeBuffer(&frame->navigation.body);
    memset(&frame->navigation, 0, sizeof frame->navigation);
    strlcpy(frame->navigation.address, address, sizeof frame->navigation.address);
    frame->wantsNavigation = 1;
}
static void moveIn(Document *owner, int steps) {
    if (owner == document) { move(steps); return; }
    Frame *frame = frameOf(owner);
    if (frame && !steps) leadIn(owner, frame->address, 1);
}
static void visitIn(Document *owner, const char *address, int isInstead) {
    if (owner == document) { visitAs(address, isInstead); return; }
    Frame *frame = frameOf(owner);
    if (frame) strlcpy(frame->address, address, sizeof frame->address);
}
static int visitsIn(Document *owner) { return owner == document ? countVisits() : 1; }
static void focusIn(Document *owner, Node *node) {
    if (owner == document) { focusOn(node); return; }
    Frame *frame = frameOf(owner);
    if (!frame || (node && !takesFocus(node) && !attributeOf(node, "tabindex"))) return;
    Node *old = (Node *)frame->page.focus;
    if (old == node) return;
    frame->page.focus = node;
    owner->focused = node;
    noteState(owner, ":focus", old, node);
    noteState(owner, ":focus-within", old, node);
    if (old) {
        tellScripts(frame->scripts, old, "blur", &(ScriptEvent){ .other = node });
        tellScripts(frame->scripts, old, "focusout", &(ScriptEvent){ .other = node });
    }
    if (node) {
        tellScripts(frame->scripts, node, "focus", &(ScriptEvent){ .other = old });
        tellScripts(frame->scripts, node, "focusin", &(ScriptEvent){ .other = old });
    }
}
static const Node *focusedIn(Document *owner) {
    if (owner == document) return focusedNode();
    Frame *frame = frameOf(owner);
    return frame ? frame->page.focus : NULL;
}
static void sendIn(Document *owner, Node *form, Node *button) {
    if (owner == document) { sendFor(form, button); return; }
    Frame *frame = frameOf(owner);
    if (!frame) return;
    Submission sent = { 0 };
    if (!submitForm(owner, form, button ? button->control : NULL, 0, 0, frame->address, &sent) || !mayFrameLead(frame, sent.address)) { freeBuffer(&sent.body); return; }
    freeBuffer(&frame->navigation.body);
    frame->navigation = sent;
    frame->wantsNavigation = 1;
}
static void clickFrame(Frame *frame, Node *node, const ScriptEvent *event) {
    Document *owner = frame->document;
    Node *thing = thingAt(node);
    Control *control = thing ? thing->control : NULL, *before = NULL;
    if (control && isDisabled(thing)) return;
    int isBox = control && (control->kind == ControlCheck || control->kind == ControlRadio), wasOn = isBox && control->isOn;
    if (isBox) before = check(owner, control);
    int prevented = tellScripts(frame->scripts, node, "click", event);
    if (isBox) {
        if (prevented) { control->isOn = wasOn; if (before) before->isOn = 1; }
        if (owner->hasCheckRules) { noteStyles(owner, thing); if (before) noteStyles(owner, before->node); }
        if (!prevented && control->isOn != wasOn) {
            tellScripts(frame->scripts, thing, "input", &plainEvent);
            tellScripts(frame->scripts, thing, "change", &plainEvent);
        }
        return;
    }
    if (prevented || !thing) return;
    if (control) {
        const char *named = attributeOf(thing, "form");
        Node *form = named ? nodeWithIdentity(owner, named) : control->form;
        if ((control->kind == ControlSend || control->kind == ControlPicture) && form) {
            Control *missing = attributeOf(form, "novalidate") || attributeOf(thing, "formnovalidate") ? NULL : missingAnswer(owner, form);
            if (missing) focusIn(owner, missing->node);
            else if (!tellScripts(frame->scripts, form, "submit", &(ScriptEvent){ .other = thing })) sendIn(owner, form, thing);
        } else if (control->kind == ControlReset && form && !tellScripts(frame->scripts, form, "reset", &plainEvent)) {
            resetForm(owner, form); noteStyles(owner, owner->root); owner->wantsLayout = 1;
        }
    } else {
        const char *reference = attributeOf(thing, "href");
        char address[ADDRESS_LIMIT];
        if (reference && strncmp(reference, "javascript:", 11) == 0) runLink(frame->scripts, reference + 11);
        else if (reference && resolveAddress(owner->address, reference, address, sizeof address)) leadIn(owner, address, 0);
    }
}
static void clickIn(Document *owner, Node *node) {
    if (owner == document) { clickFor(node); return; }
    Frame *frame = frameOf(owner);
    if (frame) clickFrame(frame, node, &(ScriptEvent){ .clicks = 1 });
}

// Use the same inverse transform and clips as nodeAt, but enter only the iframe's content box.
static int placeInFrame(const Frame *frame, double *x, double *y) {
    const Item *item = frameItem(frame);
    if (!item) return 0;
    *y += scrollFor(item, scroll);
    if (item->turned && !placeInTurned(item->turned, x, y)) return 0;
    if (item->clip && (*x < item->clip->left || *x >= item->clip->right || *y < item->clip->top || *y >= item->clip->bottom)) return 0;
    *x -= item->x; *y -= item->y;
    return *x >= 0 && *x < item->width && *y >= 0 && *y < item->height;
}

static void moveInFrame(Frame *frame, Node *node, const ScriptEvent *event) {
    Document *owner = frame->document;
    Node *old = frame->over;
    if (old && !isInDocument(owner, old)) old = NULL;
    frame->over = node;
    if (old == node) return;
    owner->hovered = node;
    noteState(owner, ":hover", old, node);
    ScriptEvent leave = *event, enter = *event;
    leave.other = node; enter.other = old;
    if (old) {
        tellScripts(frame->scripts, old, "mouseout", &leave);
        for (Node *left = old; left; left = left->parent) { const Node *around = node; while (around && around != left) around = around->parent; if (around) break; tellScripts(frame->scripts, left, "mouseleave", &leave); }
    }
    if (node) {
        tellScripts(frame->scripts, node, "mouseover", &enter);
        for (Node *entered = node; entered; entered = entered->parent) { const Node *around = old; while (around && around != entered) around = around->parent; if (around) break; tellScripts(frame->scripts, entered, "mouseenter", &enter); }
    }
}

static int useFramePointer(const struct X51WebMessage *message) {
    pageNow();
    Scroller scroller = scrollerOf(&page, scroll, height);
    Node *under = !choices.rows && hold == HoldNothing && isPointerIn && pointerX < width && pointerY < height &&
        !(scroller.height > 0 && pointerX >= width - SCROLLER_WIDTH) ? elementAt(pointerX, pointerY) : NULL;
    int used = 0;
    for (Frame *frame = frames; frame; frame = frame->next) {
        if (!frame->document || frame->wantsNavigation || !isInDocument(document, frame->node)) continue;
        pageIn(frame->document);
        double x = pointerX, y = pointerY;
        int inside = placeInFrame(frame, &x, &y) && under == frame->node;
        Node *target = inside ? nodeAt(&frame->page, x, y + frame->scroll, frame->scroll) : NULL;
        while (target && (target->kind != NodeElement || !target->name[0])) target = target->parent;
        if (inside && !target) target = frame->document->body;
        ScriptEvent event = { .x = x, .y = y, .clicks = message->value ? (int)message->value : 1 };
        moveInFrame(frame, target, &event);
        Node *before = frame->pressedOn;
        if (before && !isInDocument(frame->document, before)) before = NULL;
        if (message->kind == X51WebButtonDown || message->kind == X51WebButtonUp) {
            frame->pressedOn = message->kind == X51WebButtonDown ? target : NULL;
            const Node *old = frame->document->pressed;
            frame->document->pressed = frame->pressedOn;
            noteState(frame->document, ":active", old, frame->pressedOn);
        }
        if (message->kind == X51WebButtonUp && before) used = 1;
        if (!target) continue;
        used = 1;
        if (message->kind == X51WebButtonDown) {
            forgetPointer();
            heldOn = frame->node;
            setFocus(frame->node, 0);
            tellScripts(frame->scripts, target, "pointerdown", &event);
            if (!tellScripts(frame->scripts, target, "mousedown", &event)) {
                Node *focus = target;
                while (focus && !takesFocus(focus) && !attributeOf(focus, "tabindex")) focus = focus->parent;
                focusIn(frame->document, focus);
            }
        } else if (message->kind == X51WebPointerMoved) {
            event.clicks = message->value != 0;
            tellScripts(frame->scripts, target, "pointermove", &event);
            tellScripts(frame->scripts, target, "mousemove", &event);
        } else {
            tellScripts(frame->scripts, target, "pointerup", &event);
            tellScripts(frame->scripts, target, "mouseup", &event);
            for (; before; before = before->parent) { const Node *around = target; while (around && around != before) around = around->parent; if (around) break; }
            if (before) {
                clickFrame(frame, before, &event);
                if (event.clicks == 2) tellScripts(frame->scripts, target, "dblclick", &event);
            }
        }
        showAgain();
    }
    return used;
}
// A secret of this user, made at first use, by which compiled scripts are known to be this program's own. It is not on the shelf:
// what is kept there comes from pages, too. NULL: this computer has none.
static const uint8_t *keyForScripts(void) {
    static uint8_t key[KEPT_KEY_BYTES];
    static int isKnown;
    char path[X51_LONGEST_PATH];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/ScriptKey", home ? home : "/Home");
    for (int turn = 0; turn < 3 && !isKnown; turn++) {
        int file = open(path, O_RDONLY | O_CLOEXEC);
        if (file >= 0) {
            isKnown = read(file, key, sizeof key) == sizeof key;
            close(file);
            if (!isKnown && turn) unlink(path);     // not one that another window is just writing
            continue;
        }
        if (x51Random(key, sizeof key) < 0) break;
        file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (file < 0) continue;
        isKnown = write(file, key, sizeof key) == sizeof key;
        close(file);
        if (!isKnown) { unlink(path); break; }
    }
    return isKnown ? key : NULL;
}

static int randomFor(void *bytes, size_t count) { return x51Random(bytes, count) < 0 ? -1 : 0; }

// What is to be heard next. /dev/sound takes only a little ahead, and scripts may be busy for longer than that lasts: so
// a thread gives it what it needs when it needs it.
#define STORE_BYTES (22050 * 2 * 2)     // two seconds
#define PART_BYTES 1024                 // a 43rd of one
static pthread_mutex_t storeMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t hasSound = PTHREAD_COND_INITIALIZER;
static uint8_t soundStore[STORE_BYTES];
static size_t soundStart, soundBytes;
static int soundDevice = -1;

static void *feedSound(void *nothing) {
    (void)nothing;
    double until = 0;           // what was written lasts, in milliseconds
    for (;;) {
        uint8_t part[PART_BYTES];
        size_t count = 0;
        pthread_mutex_lock(&storeMutex);
        while (!soundBytes) pthread_cond_wait(&hasSound, &storeMutex);
        for (; count < sizeof part && soundBytes; count++, soundBytes--) { part[count] = soundStore[soundStart]; soundStart = (soundStart + 1) % STORE_BYTES; }
        pthread_mutex_unlock(&storeMutex);
        write(soundDevice, part, count);
        double now = x51Milliseconds();
        if (until < now || until > now + 1000) until = now;
        until += count / 44.1;
        if (until > now + 100) x51Sleep((uint32_t)(until - now - 100));
    }
    return NULL;
}
static void endPlaying(void) { pthread_mutex_lock(&storeMutex); soundBytes = 0; pthread_mutex_unlock(&storeMutex); }

static void keepSound(const uint8_t *bytes, size_t count) {
    static int hasFeeder;
    pthread_t thread;
    if (!hasFeeder) { hasFeeder = pthread_create(&thread, NULL, feedSound, NULL) == 0 ? 1 : -1; if (hasFeeder > 0) pthread_detach(thread); }
    if (hasFeeder < 0) { write(soundDevice, bytes, count); return; }
    pthread_mutex_lock(&storeMutex);
    for (size_t index = 0; index < count && soundBytes < STORE_BYTES; index++) soundStore[(soundStart + soundBytes++) % STORE_BYTES] = bytes[index];
    pthread_cond_signal(&hasSound);
    pthread_mutex_unlock(&storeMutex);
}

// Numbers of 16 bits with the higher byte first, made as loud as Settings says.
static void playSound(const void *samples, size_t byteCount) {
    static int hasFailed, volume;
    static uint32_t lookTime;
    static uint8_t bytes[8192];
    uint32_t now = x51Milliseconds();
    if (soundDevice < 0 && !hasFailed) { soundDevice = open("/dev/sound", O_WRONLY | O_APPEND | O_CLOEXEC); hasFailed = soundDevice < 0; }
    if (soundDevice < 0) return;
    if (!lookTime || now - lookTime > 1000) {
        char path[X51_LONGEST_PATH], value[16] = "";
        const char *home = getenv("HOME");
        snprintf(path, sizeof path, "%.900s/.desktop/System", home ? home : "/Home");
        volume = x51GetAttribute(path, "volume", value, sizeof value - 1) > 0 ? atoi(value) : 100;
        if (volume < 0 || volume > 100) volume = 100;
        lookTime = now | 1;
    }
    if (!volume) return;
    for (const uint8_t *from = samples; byteCount >= 2;) {
        size_t part = byteCount < sizeof bytes ? byteCount & ~(size_t)1 : sizeof bytes;
        for (size_t index = 0; index < part; index += 2) {
            int sample = (int16_t)(from[index] << 8 | from[index + 1]) * (volume * volume) / 10000;
            bytes[index] = (uint8_t)(sample >> 8);
            bytes[index + 1] = (uint8_t)sample;
        }
        keepSound(bytes, part);
        from += part;
        byteCount -= part;
    }
}

// Browser-owned slots; workers never keep the node or image. Retired textures are forgotten
// outside script callbacks, after any delayed presentation has finished.
#define VIDEO_JOBS 16
typedef struct { Document *owner; Node *node; Image *image; VideoWorker *worker; uint32_t retired[2]; } VideoJob;
static VideoJob videoJobs[VIDEO_JOBS];

static void retireVideoTextures(void) {
    if (isCanvasLate()) return;
    for (int index = 0; index < VIDEO_JOBS; index++) for (int old = 0; old < 2; old++) {
        uint32_t *texture = &videoJobs[index].retired[old];
        if (!*texture) continue;
        CardPicture picture = { .name = *texture };
        forgetCardPicture(&picture);
        *texture = 0;
    }
}

static int videoForPage(Document *owner, Node *node, enum ScriptVideoOperation operation, const uint8_t *bytes, size_t length, ScriptVideoState *state) {
    VideoJob *job = NULL;
    for (int index = 0; index < VIDEO_JOBS; index++) if (videoJobs[index].owner == owner && videoJobs[index].node == node) { job = &videoJobs[index]; break; }
    if (operation == ScriptVideoClose) {
        if (!job) return 1;
        job->retired[1] = job->image->videoTexture;
        job->image->videoTexture = 0;
        if (owner != document) {
            free(job->image->bitmap.pixels); job->image->bitmap.pixels = NULL;
            free(job->image->shown); job->image->shown = NULL;
        }
        touchCanvas(owner, job->image);
        closeVideoWorker(job->worker);
        job->owner = NULL;
        job->node = NULL;
        job->image = NULL;
        job->worker = NULL;
        return 1;
    }
    Frame *frame = owner == document ? NULL : frameOf(owner);
    if (!owner || (!frame && owner != document)) return 0;
    if (operation == ScriptVideoOpen || operation == ScriptVideoOpenStream) {
        if (job || !node || (frame && !isInDocument(owner, node))) return 0;     // a page may open one before it puts it in
        for (int index = 0; index < VIDEO_JOBS; index++) if (!videoJobs[index].worker && !videoJobs[index].retired[0] && !videoJobs[index].retired[1]) { job = &videoJobs[index]; break; }
        int presentation = presentationFacet();
        uint32_t texture = job && presentation >= 0 ? reserveCardNames(1) : 0;
        Image *image = texture ? imageOf(owner, node) : NULL;
        if (!image || image->video != node) return 0;
        VideoWorker *worker = operation == ScriptVideoOpenStream ? openStreamingVideoWorker(presentation, texture) :
            openPresentedVideoWorker(bytes, length, presentation, texture);
        if (!worker) return 0;
        *job = (VideoJob){ .owner = owner, .node = node, .image = image, .worker = worker };
    }
    if (!job) return 0;
    if (isfinite(state->gain)) volumeVideoWorker(job->worker, state->gain);
    size_t consumed = 0;
    if (operation == ScriptVideoAppend && appendVideoWorker(job->worker, bytes, length, &consumed) < 0) return 0;
    if (operation == ScriptVideoFinish && !finishVideoWorkerInput(job->worker)) return 0;
    if (operation == ScriptVideoPlay || operation == ScriptVideoPause) pauseVideoWorker(job->worker, operation == ScriptVideoPause);
    VideoWorkerState current = pollVideoWorker(job->worker);
    Image *image = job->image;
    if (current.texture && !current.error && !owner->holdsFrames && !latePicture && !job->retired[0]) {
        uint32_t next = reserveCardNames(1);
        if (!next) return 0;
        current = takeVideoWorkerFrame(job->worker, next);
        if (current.texture) {
            job->retired[0] = image->videoTexture;
            image->videoTexture = current.texture;
            touchCanvas(owner, image);
        }
    }
    if (current.ready && current.width && current.height && (image->bitmap.width != (int)current.width || image->bitmap.height != (int)current.height)) {
        image->bitmap.width = (int)current.width;
        image->bitmap.height = (int)current.height;
        if (!frame) { image->bitmap.columns = (int)current.width; image->bitmap.rows = (int)current.height; }
        owner->wantsLayout = 1;
    }
    *state = (ScriptVideoState){ .position = current.position, .duration = current.ready ? current.duration : NAN,
        .width = current.width, .height = current.height, .ready = !image->videoTexture && current.ready > 1 ? 1 : current.ready,
        .paused = current.paused, .ended = current.ended, .error = current.error, .consumed = consumed, .inputPending = current.inputPending };
    return 1;
}

static void beginScripts(void) {
    memset(heldKeys, 0, sizeof heldKeys);
    int hasFrames = 0;
    for (Node *node = document->root; node && !hasFrames; node = nodeAfter(node, document->root)) hasFrames = strcmp(node->name, "iframe") == 0;
    if (!runsScripts || (!hasScripts(document) && !hasFrames)) { dropEarly(); return; }
    struct X51SystemInformation system;
    ScriptHost host = {
        .machine = machineForScripts(), .tidiesFrom = 12u << 20, .patience = 60000, .milliseconds = x51Milliseconds, .isUnwanted = isUnwanted, .layOut = pageNow, .view = giveView, .scroll = scrollTo, .leadTo = lead, .move = move,
        .visit = visitAs, .visitCount = countVisits, .fetchIn = addRequest, .stopFetchingIn = stopRequest, .pullFetchingIn = pullRequest, .fetchNowFrom = fetchNow, .endFetchingIn = endFetchingIn, .cookiesAt = giveCookiesAt, .takeCookieAt = takeScriptCookieAt, .readStoreAt = readStoreAt, .writeStoreAt = keepStoreAt, .say = sayAloud, .ask = askUser,
        .focus = focusOn, .focused = focusedNode, .send = sendFor, .note = notePage, .click = clickFor, .randomBytes = randomFor, .referrer = arrivingFrom, .playSound = playSound, .keep = keepOnShelf, .recall = takeFromShelf, .keptKey = keyForScripts(), .isSlow = together < TOGETHER, .files = early
    };
    if (hasCard() && presentationFacet() >= 0) host.video = videoForPage;
    uint64_t most = x51SystemInformation(&system) >= 0 ? system.freeMemoryBytes / 16 * 3 : 0;      // games need hundreds of megabytes
    if (most > host.tidiesFrom) host.tidiesFrom = most > 256u << 20 ? 256u << 20 : (size_t)most;
    frameHost = host;
    frameHost.layOutIn = pageIn; frameHost.viewIn = viewIn; frameHost.scrollIn = scrollIn;
    frameHost.leadToIn = leadIn; frameHost.moveIn = moveIn; frameHost.visitIn = visitIn; frameHost.visitCountIn = visitsIn;
    frameHost.focusIn = focusIn; frameHost.focusedIn = focusedIn; frameHost.sendIn = sendIn; frameHost.clickIn = clickIn;
    frameHost.files = NULL;
    frameHost.tidiesFrom = 12u << 20;
    scripts = startScripts(document, history[visit].address, &host);
    if (!scripts) dropEarly();
    early = NULL;       // they have them now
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
    if (!arriving) fetchSheets(document, history[visit].address, scripts);
    for (ScriptFile *file = scriptFiles(scripts); file; file = file->next) if (file->state == FileWanted) {
        Load *load = startLoad(&(Wish){ .address = file->address, .from = history[visit].address, .file = file });
        if (!load) return;
        load->owner = scripts;
    }
    for (Frame *frame = frames; frame; frame = frame->next) if (frame->document && frame->scripts && !frame->wantsNavigation) {
        if (!arriving) fetchSheets(frame->document, frame->address, frame->scripts);
        for (ScriptFile *file = scriptFiles(frame->scripts); file; file = file->next) if (file->state == FileWanted) {
            Load *load = startLoad(&(Wish){ .address = file->address, .from = frame->address, .file = file });
            if (!load) return;
            load->owner = frame->scripts;
            load->document = frame->document;
        }
    }
    int count = 0;
    for (Request *request = requests; request && count < REQUEST_LIMIT; request = request->next, count++) if (!request->isStarted && !startLoad(&(Wish){ .address = request->address, .from = request->from, .request = request })) return;
}

static int arePicturesDone(void) {
    int count = 0;
    for (const Image *image = document->images; image && count < PICTURE_LIMIT; image = image->next, count++) if (image->isNeeded && image->state != ImageHere && image->state != ImageFailed) return 0;
    return 1;
}

// Lets scripts do one thing. Milliseconds until there is more for them, or -1.
#define FRAME_PATIENCE 100              // milliseconds
#define SHORT_LAYOUT 5                  // likewise
#define FIRST_PATIENCE 150
#define KEEP_PATIENCE 3000
static int serveFrameScripts(void) {
    int pause = -1;
    for (Frame *frame = frames; frame; frame = frame->next) {
        if (!frame->scripts || frame->wantsNavigation) continue;
        frame->document->holdsFrames = document->holdsFrames;
        int next = runScripts(frame->scripts);
        if (next >= 0 && (pause < 0 || next < pause)) pause = next;
        if (frame->wantsNavigation) { pause = 0; continue; }
        if (frame->document->hasMovedSheets) renewSheets(frame->document);
        pageIn(frame->document);
        if (frame->document->hasNewPixels) showAgain();
        if (!frame->isComplete && areScriptsDone(frame->scripts)) {
            int pending = !arriving && !fetchSheets(frame->document, frame->address, frame->scripts);
            for (int index = 0; index < TOGETHER; index++)
                pending |= loads[index].pipe && loads[index].document == frame->document && (loads[index].sheet || loads[index].image || loads[index].file);
            for (Image *image = frame->document->images; image; image = image->next)
                pending |= image->isNeeded && image->state != ImageHere && image->state != ImageFailed;
            int left = (int)(LOAD_PATIENCE - (x51Milliseconds() - frame->started));
            if (!pending || isStopped || left <= 0) {
                frame->isComplete = 1;
                tellWindow(frame->scripts, "complete");
                tellWindow(frame->scripts, "load");
                tellWindow(frame->scripts, "pageshow");
                tellScripts(frame->owner, frame->node, "load", &plainEvent);
                pause = 0;
            } else if (pause < 0 || left < pause) pause = left;
        }
    }
    return pause;
}

static int serveScripts(void) {
    retireVideoTextures();
    if (!scripts) return -1;
    if (isUnseen && browser >= 0) { // they may be here already, and take long: first the page is seen as it came
        int left = (int)(shownTime + FIRST_PATIENCE - x51Milliseconds());
        if (isAnnounced && left > 0) return left;
        isUnseen = 0;
    }
    if (hasScrolled) { hasScrolled = 0; lookAgain(scripts); tellWindow(scripts, "scroll"); }
    // Scripts draw the next picture when the last one has been taken: what comes before that nobody would see. A window
    // out of sight takes none, and there they go on slowly.
    int patience = isAnnounced ? (int)(announcedTime + FRAME_PATIENCE - x51Milliseconds()) : 0;
    document->holdsFrames = patience > 0 || document->hasNewPixels;
    // Presentation must not wait for the JavaScript media-status timer. Take worker mailboxes
    // on native event-loop turns, with the same backpressure and texture retirement as scripts.
    int videoPause = -1;
    for (int index = 0; index < VIDEO_JOBS; index++) if (videoJobs[index].worker) {
        Document *owner = videoJobs[index].owner;
        if (owner != document) owner->holdsFrames = document->holdsFrames || owner->hasNewPixels;
        ScriptVideoState state = { .gain = NAN };
        if (videoForPage(owner, videoJobs[index].node, ScriptVideoPoll, NULL, 0, &state) &&
            !state.paused && !state.ended && !state.error && !owner->holdsFrames && !latePicture)
            videoPause = 4;
    }
    int pause = runScripts(scripts);
    int framePause = serveFrameScripts();
    if (framePause >= 0 && (pause < 0 || framePause < pause)) pause = framePause;
    if (videoPause >= 0 && (pause < 0 || videoPause < pause)) pause = videoPause;
    if (patience > 0 && (pause < 0 || patience < pause)) pause = patience;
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
    if (isComplete || now - shownTime > KEEP_PATIENCE) keepCompiled(0);     // before that the page needs the time; some are never complete
    // What they changed is drawn soon, but a page that takes long to lay out is not drawn all the time.
    if (!changeTime && (document->wantsLayout || document->wantsStyles || document->hasMovedSheets || document->hasMovedControls)) changeTime = (now + (lastLayout * 2 > 1000 ? 1000 : lastLayout * 2)) | 1;
    if (changeTime) {
        // With a new picture of a canvas it is done at once, if that takes no time, so that both are seen in one.
        int isWithPixels = document->hasNewPixels && lastLayout < SHORT_LAYOUT, left = isWithPixels ? 0 : (int)(changeTime - now);
        if (left <= 0) { showChanges(0); if (!isWithPixels) return 0; left = -1; }
        if (left >= 0 && (pause < 0 || left < pause)) pause = left;
    }
    if (document->hasNewPixels) {
        showGls(document);
        beginCanvases(document);
        shiftPatches();
        showCanvases(document, &page, scroll, height, &patches);
        showPatches();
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
        double distance = message->x ? message->x : (double)(int32_t)message->value * LINE_POINTS;
        isSettling = 0;
        if (choices.rows) { scrollChoices((int)(int32_t)message->value); break; }
        if (!document || !scrollInside(distance)) scrollTo(scroll + distance);
        break;
    }
    case X51WebKey: isSettling = 0; useKey(message->value, message->x, text); break;
    case X51WebKeyUp: releaseKey(message->value); break;
    case X51WebTakePicture: takePicture(message); break;
    default: break;
    }
}

// MARK: - A page as text

static int isIdle(void) {
    for (Frame *frame = frames; frame; frame = frame->next)
        if (frame->state == FrameWanted || frame->state == FrameLoading || frame->wantsNavigation || (frame->scripts && !frame->isComplete)) return 0;
    for (int index = 0; index < TOGETHER; index++) if (loads[index].pipe) return 0;
    return !arriving && document && !requests && areScriptsDone(scripts);
}

// One thing after another: what comes from StrataSphere and from the web, and what scripts have to do.
// Without StrataSphere it ends when the page is there, or after so many milliseconds.
static void run(uint32_t limit) {
    static struct X51WebMessage message;
    uint32_t start = x51Milliseconds(), quiet = 0, forgotten = start;
    int isBusy = 0;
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
        if (isBusy) { // scripts take long, so what the user does comes first
            struct X51PollEntry entry = { browser, X51_POLL_READ, 0 };
            if (browser >= 0 && x51Poll(&entry, 1, 0) > 0 && entry.ready) {
                if (read(browser, &message, sizeof message) != sizeof message) { writeStore(); return; }
                hear(&message);
                continue;
            }
        }
        if (browser >= 0 || (document && document->asksForFonts)) fetchFonts();
        fetchForScripts();
        fetchFrames();
        int arrives = goOnArriving();
        int later = browser >= 0 ? fetchPictures() : -1;
        noteStates();
        uint32_t begin = x51Milliseconds();
        if (begin - forgotten > 3000) { x51ForgetFreeMemory(); forgotten = begin; }      // a page needs much more while it comes than afterwards
        int pause = serveScripts();
        isBusy = x51Milliseconds() - begin > 8;
        if (wanted.what != WantNothing || firstHeard) continue;
        if (browser < 0) {
            uint32_t now = x51Milliseconds();
            if (!isIdle()) quiet = now;
            if (now - start > limit || (isIdle() && (pause < 0 || now - quiet > 500))) { if (document) showChanges(0); return; }
            if (pause < 0 || pause > 100) pause = 100;
        }
        struct X51PollEntry entries[1 + TOGETHER] = { { browser, X51_POLL_READ | (hasMoreToSay() ? X51_POLL_WRITE : 0), 0 } };
        for (int index = 0; index < TOGETHER; index++) entries[index + 1] = (struct X51PollEntry){ wantsLoad(&loads[index]) ? loads[index].pipe : -1, X51_POLL_READ, 0 };
        if (layoutTime) {
            int left = (int)(layoutTime - x51Milliseconds());
            if (left <= 0) { makeRoom(); continue; }
            if (pause < 0 || left < pause) pause = left;
        }
        if (browser >= 0) { int left = showMoves(); if (left >= 0 && (pause < 0 || left < pause)) pause = left; }
        if (moveTime) {
            int left = (int)(moveTime - x51Milliseconds());
            if (left <= 0) { moveTime = 0; selfMoves++; follow(document->nextAddress, document->nextDelay < 5 ? GoingOver : GoingOn); continue; }
            if (pause < 0 || left < pause) pause = left;
        }
        if (later >= 0 && (pause < 0 || later < pause)) pause = later;
        if (arrives >= 0 && (pause < 0 || arrives < pause)) pause = arrives;
        int ahead = pauseAhead();
        if (ahead >= 0 && (pause < 0 || ahead < pause)) pause = ahead;
        int ready = x51Poll(entries, 1 + TOGETHER, pause);
        if (!ready && !ahead && !hasAhead) hasAhead = !paintAhead(&page, scrolledFrom, scroll, &(Picture){ NULL, (uint32_t)(width * scale) * 4, width * scale, height * scale, scale });
        if (ready < 0) continue;
        if (entries[0].ready & X51_POLL_WRITE) sendOne();
        if (entries[0].ready & (X51_POLL_READ | X51_POLL_HANGUP)) {
            if (read(browser, &message, sizeof message) != sizeof message) { writeStore(); return; }    // StrataSphere has gone
            hear(&message);
            continue;       // that may have ended what was being fetched
        }
        // A pipe holds little, and a large picture is many megabytes: as long as more comes at once it is taken before the page has its next turn.
        for (uint32_t since = x51Milliseconds(); ready > 0;) {
            int isOver = 0, hasRead = 0;
            for (int index = 0; index < TOGETHER && !isOver; index++) if (entries[index + 1].ready && wantsLoad(&loads[index])) {
                Load *load = &loads[index];
                hasRead = 1;
                if (continueLoad(load) || (isPageLoad(load) && readAsItComes(load))) { finishLoad(load); isOver = 1; }
                else if (isStreamingLoad(load)) { streamRequest(load); isOver = 1; } // callbacks may replace every load; rebuild the poll list
            }
            if (isOver || !hasRead || x51Milliseconds() - since >= LOAD_TURN) break;
            ready = x51Poll(entries, 1 + TOGETHER, 1);
            if (ready > 0 && entries[0].ready & (X51_POLL_READ | X51_POLL_HANGUP)) break;
        }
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
    keepCompiled(1);
    writeStore();
    return 0;
}

// StrataSphere's menu can turn them off.
static void readSetting(void) {
    char path[X51_LONGEST_PATH], value[16] = "";
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%.900s/.desktop/StrataSphere", home ? home : "/Home");
    runsScripts = !(x51GetAttribute(path, "scripts", value, sizeof value - 1) > 0 && strncmp(value, "off", 3) == 0);
    pagesHaveScripts = runsScripts;
    snprintf(path, sizeof path, "%.900s/.desktop/System", home ? home : "/Home");
    value[0] = 0;
    hasMovement = !(x51GetAttribute(path, "hasMovement", value, sizeof value - 1) > 0 && value[0] == '0');
}

// A square with the whole picture in its middle: two words that say so, its width and height, and its pixels.
#define SQUARE 512
#define SQUARE_FILE_LIMIT (32 << 20)
static int makeSquare(const char *path, const char *to) {
    static uint32_t square[4 + SQUARE * SQUARE];
    char new[ADDRESS_LIMIT];
    Buffer bytes = { 0 };
    Image image = { .address = "" };
    char part[16384];
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "%s: %s\n", path, strerror(errno)); return 1; }
    for (size_t length; bytes.length <= SQUARE_FILE_LIMIT && (length = fread(part, 1, sizeof part, file));) addToBuffer(&bytes, part, length);
    int isRead = !ferror(file) && bytes.length && bytes.length <= SQUARE_FILE_LIMIT;
    fclose(file);
    double width = 0, height = 0;
    if (isRead && !readBitmap((const uint8_t *)bytes.bytes, bytes.length, &image.bitmap)) {
        Document *host = looksLikeDrawing(bytes.bytes, bytes.length) ? readDocument("", 0, NULL) : NULL;
        isRead = host && openDrawing(host, &image, bytes.bytes, bytes.length);
    }
    if (isRead) sizeOfImage(&image, 1, &width, &height);
    if (width <= 0 || height <= 0) { fprintf(stderr, "%s is no SVG, PNG or WebP picture that can be read.\n", path); return 1; }
    double scale = SQUARE / (width > height ? width : height);
    int columns = (int)fmax(1, width * scale + 0.5), rows = (int)fmax(1, height * scale + 0.5), left = (SQUARE - columns) / 2, top = (SQUARE - rows) / 2;
    uint32_t *pixels = image.drawing ? drawnPixels(image.drawing, columns, rows, columns, rows) : resizedPixels(&image.bitmap, columns, rows);
    if (!pixels) { fprintf(stderr, "There is no memory for this picture.\n"); return 1; }
    square[0] = bigEndian(0x47435351); square[1] = bigEndian(1); square[2] = square[3] = bigEndian(SQUARE);
    for (int y = 0; y < rows; y++) for (int x = 0; x < columns; x++) square[4 + (top + y) * SQUARE + left + x] = bigEndian(pixels[y * columns + x]);
    snprintf(new, sizeof new, "%s.new", to);
    file = fopen(new, "wb");
    int isWritten = file && fwrite(square, sizeof square, 1, file) == 1;
    if (file && fclose(file)) isWritten = 0;
    if (!isWritten || rename(new, to) < 0) { fprintf(stderr, "%s: %s\n", to, strerror(errno)); unlink(new); return 1; }
    return 0;
}

int main(int count, char **arguments) {
    useFacet();
    if (count == 2 && strcmp(arguments[1], "-f") == 0) serveWishes();
    signal(SIGPIPE, SIG_IGN);       // of a program that has ended writing says so
    findPace();
    readSetting();
    if (count == 4 && strcmp(arguments[1], "-p") == 0) return makeSquare(arguments[2], arguments[3]);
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
