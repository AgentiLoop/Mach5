// The production load parser and request lifetime, driven by local framed bytes only.
#include <assert.h>
extern char **environ;
#define main webpageMain
#include "../X51/Web/Main.c"
#undef main

static int phases[5], cancelAt = -1, pullAt = -1, cookiesTaken;
static char ownerTokens[2];
static Scripts *expectedOwner;
static size_t received, largest;
static unsigned nextByte;
static const char responseHeaders[] = "Content-Type: application/octet-stream\r\n";

int x51SystemInformation(struct X51SystemInformation *info) { memset(info, 0, sizeof *info); info->freeMemoryBytes = 1u << 30; return 0; }
void takeCookies(char *text) { assert(strcmp(text, "cookie") == 0); cookiesTaken++; }
void streamAnswerScripts(Scripts *owner, int number, enum ScriptFetchPhase phase, int status, const char *address, const char *headers, const char *bytes, size_t length) {
    assert(owner == expectedOwner);
    assert(number == 17);
    phases[phase]++;
    if (phase == ScriptFetchHeaders) { assert(status == 200); assert(strcmp(headers, responseHeaders) == 0); assert(!length); }
    if (phase == ScriptFetchPart || phase == ScriptFetchWhole) {
        if (phase == ScriptFetchPart) assert(length > 0 && length <= 16384);
        if (length > largest) largest = length;
        for (size_t index = 0; index < length; index++) assert((unsigned char)bytes[index] == (unsigned char)nextByte++);
        received += length;
    }
    if (phase == ScriptFetchEnd || phase == ScriptFetchError) assert(!requests && !loads[0].pipe);
    if (phase == ScriptFetchError) assert(status < 0);
    if ((int)phase == cancelAt) stopRequest(owner, number);
    if ((int)phase == pullAt) pullRequest(owner, number);
    // Callback arguments must survive synchronous cancellation.
    if (phase == ScriptFetchHeaders) assert(strcmp(headers, responseHeaders) == 0);
    if (phase == ScriptFetchPart) assert((unsigned char)bytes[length - 1] == (unsigned char)(nextByte - 1));
    if (phase != ScriptFetchError) assert(strcmp(address, "https://example.test/movie") == 0);
}
void answerScripts(Scripts *owner, int number, int status, const char *address, const char *headers, const char *bytes, size_t length) {
    streamAnswerScripts(owner, number, ScriptFetchWhole, status, address, headers, bytes, length);
}

static void writeBytes(FILE *file, const void *bytes, size_t length) { assert(fwrite(bytes, 1, length, file) == length); }
static void frame(FILE *file, const void *bytes, uint32_t length) { writeBytes(file, &length, 4); writeBytes(file, bytes, length); }
static FILE *prepare(int streaming, size_t length, int ending, int split) {
    assert(!requests && !loads[0].pipe);
    memset(phases, 0, sizeof phases);
    received = largest = nextByte = cookiesTaken = 0;
    cancelAt = pullAt = -1;
    expectedOwner = (Scripts *)&ownerTokens[0];
    ScriptRequest asked = { .number = 17, .method = "GET", .address = "https://example.test/movie", .headers = "", .isStreaming = streaming };
    addRequest(expectedOwner, "https://child.test/frame", &asked);
    FILE *file = tmpfile();
    assert(file);
    Answer answer = { .status = 200, .size = streaming ? 1u << 30 : (uint32_t)length, .cookieBytes = 6, .headerBytes = sizeof responseHeaders - 1 };
    strcpy(answer.address, asked.address);
    Buffer whole = { 0 };
    addToBuffer(&whole, (const char *)&answer, sizeof answer);
    addToBuffer(&whole, "cookie", 6);
    addToBuffer(&whole, responseHeaders, sizeof responseHeaders - 1);
    for (size_t index = 0; index < length; index++) { char byte = (char)index; addToBuffer(&whole, &byte, 1); }
    if (split) for (size_t index = 0; index < whole.length; index++) frame(file, whole.bytes + index, 1);
    else frame(file, whole.bytes, (uint32_t)whole.length);
    if (ending) frame(file, "", 0);
    freeBuffer(&whole);
    assert(fflush(file) == 0);
    rewind(file);
    loads[0] = (Load){ .pipe = fileno(file), .request = requests };
    requests->isStarted = 1;
    return file;
}
static void step(void) {
    assert(loads[0].pipe && wantsLoad(&loads[0]));
    if (continueLoad(&loads[0])) finishRequest(&loads[0]);
    else if (isStreamingLoad(&loads[0])) streamRequest(&loads[0]);
}
static void headers(void) {
    for (int turn = 0; !phases[ScriptFetchHeaders] && turn < 20000; turn++) step();
    assert(phases[ScriptFetchHeaders] == 1 && received == 0 && cookiesTaken == 1);
}
static void drain(void) {
    for (int turn = 0; requests && turn < 100000; turn++) { pullRequest(expectedOwner, 17); step(); }
    assert(!requests);
}
static void testOwners(void) {
    FILE *file = prepare(1, 3, 1, 0);
    Scripts *other = (Scripts *)&ownerTokens[1];
    ScriptRequest asked = { .number = 17, .method = "GET", .address = "https://example.test/movie", .headers = "", .isStreaming = 1 };
    char from[] = "https://parent.test/page";
    addRequest(other, from, &asked);
    Request *child = requests, *parent = requests->next;
    from[0] = 'X';
    assert(child->owner == expectedOwner && parent->owner == other);
    assert(strcmp(child->from, "https://child.test/frame") == 0 && strcmp(parent->from, "https://parent.test/page") == 0);
    headers();
    pullRequest(other, 17);
    assert(parent->wantsPart && !child->wantsPart && !wantsLoad(&loads[0]));
    stopRequest(other, 17);
    assert(requests == child && !child->next && loads[0].request == child);
    drain();
    assert(received == 3 && phases[ScriptFetchEnd] == 1);
    fclose(file);

    file = prepare(1, 3, 1, 0);
    addRequest(other, "https://parent.test/page", &asked);
    parent = requests->next;
    ScriptFile source = { .state = FileLoading };
    FILE *script = tmpfile();
    assert(script);
    loads[1] = (Load){ .pipe = fileno(script), .file = &source, .owner = expectedOwner };
    endFetchingIn(expectedOwner);
    assert(requests == parent && !parent->next && !loads[0].pipe && !loads[1].pipe && source.state == FileWanted);
    endFetchingIn(other);
    assert(!requests);
    fclose(script); fclose(file);

    file = prepare(0, 3, 1, 0);
    addRequest(other, "https://parent.test/page", &asked);
    parent = requests->next;
    for (int turn = 0; loads[0].pipe && turn < 20; turn++) step();
    assert(requests == parent && !loads[0].pipe && received == 3 && phases[ScriptFetchWhole] == 1);
    endFetchingIn(other);
    fclose(file);
}
static Document *expectedDocument;
static Node sheetLink;
static int sheetEvents, importsFound, wishesSent;
static const char *expectedSheetEvent = "load";
uint32_t x51Milliseconds(void) { return 42; }
int originLength(const char *address) { return (int)strlen(address); }
static const char *expectedFrom = "https://child.test/frame";
static int expectsFrame, frameEvents;
int resolveAddress(const char *base, const char *reference, char *address, size_t capacity) {
    assert(base && reference);
    if (!strstr(reference, "://")) return 0;
    return strlcpy(address, reference, capacity) < capacity;
}
const char *attributeOf(const Node *node, const char *name) {
    if (node == &sheetLink) { assert(strcmp(name, "href") == 0); return "frame.css"; }
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next)
        if (strcmp(attribute->name, name) == 0) return attribute->value;
    return NULL;
}
int sendWish(int pipe, const Wish *wish, int isAgain) {
    assert((expectsFrame ? !wish->sheet : wish->sheet != NULL || wish->image != NULL) && strcmp(wish->from, expectedFrom) == 0);
    wishesSent++;
    return 1;
}
void renewSheets(Document *owner) { abort(); } // Dynamic sheet discovery is exercised by frame-runtime.c.
void serveWishes(void) { abort(); }
void findImports(Document *owner, SheetSource *sheet) {
    assert(owner == expectedDocument && sheet->text);
    importsFound++;
}
int tellScripts(Scripts *owner, Node *node, const char *kind, const ScriptEvent *event) {
    if (expectsFrame) {
        assert(owner == scripts && node == frames->node && strcmp(kind, "load") == 0);
        frameEvents++;
        return 0;
    }
    assert(owner == expectedOwner && node == &sheetLink && strcmp(kind, expectedSheetEvent) == 0);
    assert(!loads[0].pipe);
    sheetEvents++;
    return 0;
}
static void testSheets(void) {
    Document parent = { 0 }, child = { 0 }, next = { 0 };
    SheetSource sheet = { .address = "https://child.test/frame.css", .link = &sheetLink };
    child.sheets = &sheet;
    document = &parent; arriving = &next;
    expectedDocument = &child;
    expectedOwner = (Scripts *)&ownerTokens[1];
    FILE *file = tmpfile();
    assert(file);
    fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(file), .answers = fileno(file) };
    assert(!fetchSheets(&child, "https://child.test/frame", expectedOwner));
    assert(wishesSent == 1 && sheet.isLoading && sheet.tries == 1);
    assert(loads[0].document == &child && loads[0].owner == expectedOwner && loads[0].sheet == &sheet);
    assert(!fetchSheets(&child, "https://child.test/frame", expectedOwner) && wishesSent == 1);
    assert(fetchSheets(&parent, "https://parent.test/page", NULL));
    memset(&fetchers[0], 0, sizeof fetchers[0]);
    loads[0].answer.status = 200;
    strcpy(loads[0].answer.address, "https://child.test/redirect.css");
    addToBuffer(&loads[0].bytes, "body{color:red}", 15);
    loads[0].isDone = 1;
    finishSheet(&loads[0]);
    assert(!sheet.isLoading && !sheet.isLost && importsFound == 1 && sheetEvents == 1);
    assert(strcmp(sheet.text, "body{color:red}") == 0 && strcmp(sheet.address, "https://child.test/redirect.css") == 0);
    assert(child.hasOtherSheets && child.wantsLayout && !parent.wantsLayout && !next.wantsLayout);
    assert(!parent.pool.pieces && !next.pool.pieces && child.pool.pieces);

    SheetSource canceled = { .isLoading = 1 }, untouched = { .isLoading = 1 };
    loads[0] = (Load){ .pipe = fileno(file), .sheet = &canceled, .document = &child, .owner = expectedOwner };
    loads[1] = (Load){ .pipe = fileno(file), .sheet = &untouched, .document = &parent, .owner = (Scripts *)&ownerTokens[0] };
    endFetchingIn(expectedOwner);
    assert(!loads[0].pipe && !canceled.isLoading && canceled.isLost);
    assert(loads[1].pipe && untouched.isLoading);
    endLoad(&loads[1]);

    child.hasOtherSheets = child.wantsLayout = 0;
    SheetSource failed = { .isLoading = 1, .link = &sheetLink };
    loads[0] = (Load){ .pipe = fileno(file), .sheet = &failed, .document = &child, .owner = expectedOwner, .answer.status = -X51ErrorConnectionLost };
    expectedSheetEvent = "error";
    finishSheet(&loads[0]);
    assert(!failed.isLoading && failed.isLost && !failed.text && sheetEvents == 2 && importsFound == 1);
    assert(!child.hasOtherSheets && !child.wantsLayout);
    emptyPool(&child.pool);
    fclose(file);
    document = arriving = NULL;
}
static int documentsRead, documentsFreed, runtimesStarted, runtimesEnded, runtimeTurns, windowEvents;
static char frameToken;
static Document *runtimeDocument;
static int frameDone;
Scripts *startFrameScripts(Scripts *parent, Node *node, Document *child, const char *address, const ScriptHost *host) {
    assert(parent == scripts && node && child && address[0] && !host->files);
    assert(!runtimeDocument);
    runtimeDocument = child;
    runtimesStarted++;
    return (Scripts *)&frameToken;
}
void endScripts(Scripts *runtime) {
    if (!runtime) return;
    assert(runtime == (Scripts *)&frameToken && runtimeDocument);
    endFetchingIn(runtime);
    runtimeDocument = NULL;
    runtimesEnded++;
}
// Rendering is exercised with the real engine in frame-runtime.c, not these transport fixtures.
void closeChoices(ChoiceList *list) { abort(); }
void forgetAhead(void) { }
void forgetOver(void) { }
void forgetKeptAround(const Node *node, int including) { abort(); }
void lookAgain(Scripts *runtime) { assert(runtime == (Scripts *)&frameToken); }
void styleDocument(Document *owner, double wide, double high) { assert(owner == runtimeDocument); }
int updateLooks(Document *owner, double wide, double high) { assert(owner == runtimeDocument); return 0; }
void layOutDocument(Document *owner, double wide, double high, Page *laid) { assert(owner == runtimeDocument); laid->document = owner; }
void showLooks(Document *owner, Page *laid, double place, double high, Patches *changed) { abort(); }
void freePage(Page *page) { free(page->items); free(page->veils); memset(page, 0, sizeof *page); }
int runScripts(Scripts *runtime) { assert(runtime == (Scripts *)&frameToken); runtimeTurns++; return 17; }
int areScriptsDone(const Scripts *runtime) { assert(runtime == (Scripts *)&frameToken); return frameDone; }
int tellWindow(Scripts *runtime, const char *kind) {
    assert(runtime == (Scripts *)&frameToken);
    assert(strcmp(kind, windowEvents % 3 == 0 ? "complete" : windowEvents % 3 == 1 ? "load" : "pageshow") == 0);
    windowEvents++;
    return 0;
}
static const char *expectedHtml = "", *expectedCharset = "utf-8";
Document *readDocument(const char *bytes, size_t length, const char *charset) {
    assert(length == strlen(expectedHtml) && memcmp(bytes, expectedHtml, length) == 0);
    assert(charset && strcmp(charset, expectedCharset) == 0);
    Document *taken = calloc(1, sizeof *taken);
    assert(taken);
    documentsRead++;
    return taken;
}
void freeDocument(Document *taken) {
    if (!taken) return;
    assert(taken != document && taken != arriving && taken != runtimeDocument);
    for (int index = 0; index <= TOGETHER; index++) assert(!loads[index].pipe || loads[index].document != taken);
    emptyPool(&taken->pool);
    free(taken);
    documentsFreed++;
}
int isInDocument(const Document *owner, const Node *node) {
    while (node->parent) node = node->parent;
    return node == owner->root;
}
Node *nodeAfter(const Node *node, const Node *root) {
    if (node->first) return node->first;
    while (node != root && !node->next) node = node->parent;
    return node == root ? NULL : node->next;
}
static void testFrames(void) {
    Node root = { .name = "html" }, embedded = { .name = "iframe", .parent = &root };
    Attribute source = { .name = "src", .value = "https://child.test/frame" };
    embedded.attributes = &source;
    root.first = root.last = &embedded;
    Document parent = { .root = &root, .address = "https://parent.test/page" }, next = { 0 };
    document = &parent;
    scripts = (Scripts *)&ownerTokens[0];
    visit = 0;
    strcpy(history[visit].address, parent.address);
    strcpy(arrivingAddress, "https://next.test/page");
    expectedFrom = parent.address;
    expectsFrame = 1;
    together = 1;
    FILE *file = tmpfile();
    assert(file);
    fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(file), .answers = fileno(file) };
    int sent = wishesSent;
    fetchFrames();
    assert(frames && !frames->next && frames->state == FrameLoading && wishesSent == sent + 1);
    assert(loads[0].frame == frames && loads[0].owner == scripts && !isPageLoad(&loads[0]));
    fetchFrames();
    assert(wishesSent == sent + 1);
    memset(fetchers, 0, sizeof fetchers);
    arriving = &next;
    loads[0].isDone = 1;
    loads[0].answer.status = 200;
    strcpy(loads[0].answer.kind, "Text/HTML; charset=utf-8");
    strcpy(loads[0].answer.address, "https://child.test/redirect");
    expectedHtml = "<p>child</p>";
    addToBuffer(&loads[0].bytes, expectedHtml, strlen(expectedHtml));
    finishFrame(&loads[0]);
    assert(!loads[0].pipe && frames->state == FrameHere && documentsRead == 1);
    assert(strcmp(frames->document->address, "https://child.test/redirect") == 0);
    assert(frames->document->hasMovement == hasMovement);
    assert(document == &parent && arriving == &next && !parent.pool.pieces && !next.pool.pieces);
    assert(strcmp(arrivingAddress, "https://next.test/page") == 0);
    assert(strcmp(history[visit].address, parent.address) == 0);

    // A departing parent does not start another runtime; the next normal turn does.
    fetchFrames();
    assert(!frames->scripts && !runtimesStarted);
    arriving = NULL;
    fetchFrames();
    assert(frames->scripts == (Scripts *)&frameToken && runtimesStarted == 1);
    fetchFrames();
    assert(runtimesStarted == 1);
    assert(serveFrameScripts() == 17 && runtimeTurns == 1 && !windowEvents);
    frameDone = 1;
    assert(serveFrameScripts() == 0 && windowEvents == 3 && frameEvents == 1);
    assert(serveFrameScripts() == 17 && windowEvents == 3 && frameEvents == 1);
    arriving = &next;

    // The document's pending sheet is canceled before the child document is freed.
    SheetSource pending = { .isLoading = 1 }, unrelated = { .isLoading = 1 };
    loads[TOGETHER] = (Load){ .pipe = fileno(file), .sheet = &pending, .document = frames->document };
    loads[1] = (Load){ .pipe = fileno(file), .sheet = &unrelated, .document = &parent };
    root.first = root.last = NULL;
    embedded.parent = NULL;
    fetchFrames();
    assert(!frames && !loads[TOGETHER].pipe && !pending.isLoading && pending.isLost && documentsFreed == 1);
    assert(loads[1].pipe && unrelated.isLoading);
    endLoad(&loads[1]);
    arriving = NULL;
    root.first = root.last = &embedded;
    embedded.parent = &root;

    // srcdoc wins over src, including an explicitly empty srcdoc.
    Attribute inlineText = { .name = "srcdoc", .value = "<p>inline</p>" };
    source.next = &inlineText;
    expectedHtml = inlineText.value;
    fetchFrames();
    assert(frames->state == FrameHere && documentsRead == 2 && wishesSent == sent + 1);
    assert(strcmp(frames->document->address, parent.address) == 0);
    inlineText.value = expectedHtml = "";
    fetchFrames();
    assert(frames->state == FrameHere && documentsRead == 3 && documentsFreed == 2);
    source.next = NULL;
    source.value = "about:blank";
    fetchFrames();
    assert(frames->state == FrameHere && documentsRead == 4 && documentsFreed == 3);

    // Unsafe sources never get a fetch slot.
    const char *blocked[] = { "http://child.test/frame", "file:///private", "javascript:alert(1)" };
    for (size_t index = 0; index < sizeof blocked / sizeof *blocked; index++) {
        source.value = blocked[index];
        fetchFrames();
        assert(frames->state == FrameFailed && !frames->document && !loads[0].pipe);
    }
    assert(wishesSent == sent + 1 && documentsFreed == 4);

    // A full fetch queue leaves the frame pending; changing src cancels the old load.
    source.value = "https://child.test/one";
    loads[0] = (Load){ .pipe = fileno(file), .isDone = 1 };
    fetchFrames();
    assert(frames->state == FrameWanted && !loads[0].frame);
    endLoad(&loads[0]);
    fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(file), .answers = fileno(file) };
    fetchFrames();
    assert(frames->state == FrameLoading && wishesSent == sent + 2);
    memset(fetchers, 0, sizeof fetchers);
    source.value = "about:blank";
    fetchFrames();
    assert(!loads[0].pipe && frames->state == FrameHere && documentsRead == 5);
    endFrames();
    assert(!frames && documentsFreed == 5);
    assert(runtimesStarted == 5 && runtimesEnded == 5 && !runtimeDocument);

    // Errors, incomplete bodies and non-HTML responses cannot become child documents.
    for (int test = 0; test < 3; test++) {
        Frame child = { .state = FrameLoading };
        loads[0] = (Load){ .pipe = fileno(file), .frame = &child, .isDone = test != 1 };
        loads[0].answer.status = test == 0 ? 404 : 200;
        strcpy(loads[0].answer.kind, test == 2 ? "video/mp4" : "text/html; charset=utf-8");
        finishFrame(&loads[0]);
        assert(child.state == FrameFailed && !child.document && !loads[0].pipe);
    }
    assert(documentsRead == 5);
    Frame canceled = { .state = FrameLoading };
    loads[0] = (Load){ .pipe = fileno(file), .frame = &canceled };
    endLoad(&loads[0]);
    assert(canceled.state == FrameFailed);
    fclose(file);
    document = arriving = NULL;
    scripts = NULL;
    visit = -1;
    together = TOGETHER;
    expectsFrame = 0;
    puts("iframe load: parent isolation, redirects, srcdoc, blank, source policy, queueing, retargeting, teardown and failures passed");
}
static int ownScriptsDone;
int areOwnScriptsDone(const Scripts *runtime) { return ownScriptsDone; }
static void testFramePictures(void) {
    Image first = { .address = "https://child.test/first.png", .state = ImageWanted };
    Image second = { .address = "https://child.test/second.png", .state = ImageWanted, .isNeeded = 1 };
    first.next = &second;
    Node node = { .name = "img", .image = &first };
    Item item = { .kind = ItemImage, .node = &node, .y = 20, .height = 10 };
    Document parent = { 0 }, child = { .images = &first };
    Frame embedded = { .document = &child, .scripts = (Scripts *)&ownerTokens[1], .height = 150, .started = 42,
        .page = { .items = &item, .count = 1 }, .address = "https://child.test/frame" };
    document = &parent;
    frames = &embedded;
    expectedFrom = embedded.address;
    int sent = wishesSent;
    FILE *file = tmpfile();
    assert(file);
    together = 1;
    fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(file), .answers = fileno(file) };
    assert(fetchFramePictures(1) == SCRIPT_PATIENCE && wishesSent == sent);
    ownScriptsDone = 1;
    assert(fetchFramePictures(0) == -1 && !first.isNeeded && wishesSent == sent);
    embedded.wantsNavigation = 1;
    assert(fetchFramePictures(1) == -1 && wishesSent == sent);
    embedded.wantsNavigation = 0;
    assert(fetchFramePictures(1) == -1 && wishesSent == sent + 1);
    assert(first.isNeeded && first.state == ImageLoading && second.state == ImageWanted);
    assert(loads[0].image == &first && loads[0].document == &child && loads[0].owner == embedded.scripts);
    assert(fetchFramePictures(1) == -1 && wishesSent == sent + 1);
    memset(fetchers, 0, sizeof fetchers);
    endFetchingIn(embedded.scripts);
    assert(!loads[0].pipe && first.state == ImageWanted && !parent.images);
    first.isNeeded = second.isNeeded = 0;
    first.state = second.state = ImageHere;
    first.state = ImageWanted;
    item.y = 1000;
    needPicturesIn(&child, &embedded.page, 0, 150);
    assert(!first.isNeeded);
    needPicturesIn(&child, &embedded.page, 900, 150);
    assert(first.isNeeded);
    fclose(file);
    frames = NULL; document = NULL; together = TOGETHER;
    puts("iframe pictures: child demand, script priority, slot budget, navigation, referrer, ownership and cancellation passed");
}
int main(void) {
    testSheets();
    testFrames();
    testFramePictures();
    testOwners();
    FILE *file = prepare(1, 50000, 1, 0);
    headers();
    assert(!wantsLoad(&loads[0]) && loads[0].bytes.length == 0);
    off_t before = lseek(fileno(file), 0, SEEK_CUR);
    assert(!continueLoad(&loads[0]) && lseek(fileno(file), 0, SEEK_CUR) == before);
    pullRequest(expectedOwner, 999); assert(!wantsLoad(&loads[0]));
    pullRequest(expectedOwner, 17); pullRequest(expectedOwner, 17); step();
    assert(received == 16384 && !wantsLoad(&loads[0]));
    pullAt = ScriptFetchPart;
    pullRequest(expectedOwner, 17);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && received == 50000 && largest == 16384 && phases[ScriptFetchEnd] == 1);
    fclose(file);

    file = prepare(1, 17, 1, 1); headers(); drain(); assert(received == 17 && phases[ScriptFetchEnd] == 1); fclose(file);
    file = prepare(1, 0, 1, 0); headers(); drain(); assert(received == 0 && phases[ScriptFetchEnd] == 1); fclose(file);
    file = prepare(1, 3, 0, 0); headers(); drain(); assert(received == 3 && phases[ScriptFetchError] == 1); fclose(file);
    file = prepare(1, 3, 1, 0); cancelAt = ScriptFetchHeaders; headers(); assert(!requests && !loads[0].pipe); fclose(file);
    file = prepare(1, 3, 1, 0); headers(); cancelAt = ScriptFetchPart; drain(); assert(received == 3 && !phases[ScriptFetchEnd]); fclose(file);
    file = prepare(1, 3, 1, 0); pullAt = ScriptFetchHeaders; headers(); assert(wantsLoad(&loads[0])); endRequests(); assert(!requests && !loads[0].pipe); fclose(file);
    file = prepare(0, 50000, 1, 0); drain(); assert(received == 50000 && phases[ScriptFetchWhole] == 1 && !phases[ScriptFetchHeaders]); fclose(file);
    file = prepare(1, 0, 1, 0);
    int failedStatus = -X51ErrorConnectionLost;
    assert(fseek(file, 4 + offsetof(Answer, status), SEEK_SET) == 0);
    writeBytes(file, &failedStatus, sizeof failedStatus);
    assert(fflush(file) == 0); rewind(file);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && phases[ScriptFetchError] == 1 && !phases[ScriptFetchHeaders] && !phases[ScriptFetchEnd] && !received);
    fclose(file);
    file = prepare(1, 0, 1, 0);
    assert(ftruncate(fileno(file), 5) == 0);
    for (int turn = 0; requests && turn < 20; turn++) step();
    assert(!requests && phases[ScriptFetchError] == 1 && !phases[ScriptFetchHeaders]);
    fclose(file);
    puts("fetch load: document-owned stylesheet scheduling/completion/cancellation, header-first, 16KiB demand, no eager allocation, split framing, EOF/error, immediate transport failure, truncated headers, cancellation/reentry, teardown and whole-response fallback passed");
    return 0;
}
