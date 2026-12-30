// Native frame loading and resource scheduling with real QuickJS runtimes, without network or media.
#include <assert.h>
extern char **environ;
#define main webpageMain
#include "../X51/Web/Main.c"
#undef main

static uint32_t now = 42;
static int sent;
int originLength(const char *address) { const char *host = strstr(address, "://"), *end = host ? strchr(host + 3, '/') : NULL; return (int)(end ? end - address : (ptrdiff_t)strlen(address)); }
uint32_t x51Milliseconds(void) { return now; }
int x51SystemInformation(struct X51SystemInformation *info) { memset(info, 0, sizeof *info); info->freeMemoryBytes = 1u << 30; return 0; }
int sendWish(int pipe, const Wish *wish, int isAgain) {
    assert(wish->address && wish->from);
    if (wish->file || wish->sheet || wish->image || wish->request) assert(strcmp(wish->from, "https://child.test/frame") == 0);
    else assert(strcmp(wish->from, "https://parent.test/page") == 0);
    sent++;
    return 1;
}
void serveWishes(void) { abort(); }
Jar jar;
void readCookies(void) { abort(); }
uint32_t universalTime(void) { abort(); }
void keepOnShelf(uint64_t name, const void *bytes, size_t length) { abort(); }
char *takeFromShelf(uint64_t name, size_t *length) { abort(); }
const JSRuntimeOptions *machineForScripts(void) { abort(); }
int x51Poll(struct X51PollEntry *entries, uint32_t count, int timeoutMilliseconds) { abort(); }
int x51Random(void *memory, size_t byteCount) { abort(); }
int presentationFacet(void) { return -1; }
void *x51CreateShare(uint32_t count, enum X51ShareKind kind, uint32_t *share) { abort(); }
int x51GetAttribute(const char *path, const char *name, void *value, size_t capacity) { abort(); }
int x51Sleep(uint32_t milliseconds) { abort(); }
int x51UnmapShare(void *memory) { abort(); }
void takeCookies(char *text) { assert(!text || !text[0]); }
static int wantedByHost(void) { return 0; }
static void viewForHost(double *wide, double *high, double *place, int *times) { *wide = 640; *high = 360; *place = 0; *times = 1; }
static void emptyStore(Buffer *text) { (void)text; }
static void report(const char *text) { fprintf(stderr, "Unexpected script report: %s\n", text); abort(); }
static void settle(void) {
    for (int turn = 0; turn < 20; turn++) { runScripts(scripts); serveFrameScripts(); }
}
static Load *pending(void) {
    for (int index = 0; index < together; index++) if (loads[index].pipe) return &loads[index];
    return NULL;
}
static void deliver(Load *load, const char *kind, const char *text) {
    assert(load);
    load->isDone = 1;
    load->answer.status = 200;
    strcpy(load->answer.kind, kind);
    addToBuffer(&load->bytes, text, strlen(text));
    if (load->frame) finishFrame(load);
    else if (load->sheet) finishSheet(load);
    else if (load->file) finishFile(load);
    else assert(0);
}
static uint32_t picturePixel(const Picture *picture, int x, int y) {
    const unsigned char *pixel = (const unsigned char *)picture->pixels + y * picture->bytesPerRow + x * 4;
    return (uint32_t)pixel[0] << 24 | (uint32_t)pixel[1] << 16 | (uint32_t)pixel[2] << 8 | pixel[3];
}
static void checkPresentation(Scripts *runtime) {
    Node *player = frames->node;
    Image *image = player->image;
    runLink(scripts, "document.body.style.cssText='margin:0;background:#ffffff';document.getElementById('player').style.cssText='display:block;width:120px;height:80px;border:4px solid #ff0000;padding:6px;margin:20px';");
    runLink(runtime, "document.body.style.cssText='margin:0;background:#123456;height:400px';");
    settle();
    paintFrames();
    assert(frames->width == 120 && frames->height == 80);
    assert(image->bitmap.width == 300 && image->bitmap.height == 150);
    assert(image->bitmap.columns == 120 && image->bitmap.rows == 80);
    assert(image->bitmap.pixels && image->bitmap.pixels[20 * 120 + 20] == 0xff123456);
    const Item *item = frameItem(frames);
    assert(item && item->x == 30 && item->y == 30);
    Picture picture = { calloc((size_t)width * height, 4), width * 4, width, height, 1 };
    assert(picture.pixels);
    paintPage(&page, scroll, &picture);
    assert(picturePixel(&picture, 50, 50) == 0xff123456);
    assert(picturePixel(&picture, 21, 21) == 0xffff0000);
    assert(picturePixel(&picture, 27, 27) == 0xffffffff);
    assert(picturePixel(&picture, 160, 50) == 0xffffffff);
    runLink(runtime, "document.body.style.background='#654321';");
    isStale = isAnnounced = 0;
    settle();
    assert(isStale);
    paintFrames();
    paintPage(&page, scroll, &picture);
    assert(picturePixel(&picture, 50, 50) == 0xff654321);
    runLink(runtime, "let tile=document.createElement('div');tile.style.cssText='position:absolute;left:0;top:100px;width:120px;height:40px;background:#abcdef';document.body.appendChild(tile);");
    settle();
    isStale = isAnnounced = 0;
    scrollIn(frames->document, 100);
    assert(frames->scroll == 100 && isStale);
    paintFrames();
    assert(image->bitmap.pixels[20 * 120 + 20] == 0xffabcdef);
    runLink(scripts, "document.getElementById('player').style.width='160px';");
    scale = 2;
    settle();
    paintFrames();
    assert(frames->width == 160 && frames->height == 80);
    assert(image->bitmap.columns == 320 && image->bitmap.rows == 160);
    assert(image->bitmap.width == 300 && image->bitmap.height == 150);
    assert(image->bitmap.pixels[40 * 320 + 40] == 0xffabcdef);
    scale = 1;
    runLink(scripts, "document.getElementById('player').style.cssText='display:block;width:120px;height:80px;margin-left:-60px';");
    settle();
    paintFrames();
    paintPage(&page, scroll, &picture);
    int clippedY = (int)frameItem(frames)->y + 20;
    assert(picturePixel(&picture, 20, clippedY) == 0xffabcdef);
    assert(picturePixel(&picture, 80, clippedY) == 0xffffffff);
    runLink(scripts, "document.getElementById('player').style.cssText='display:block;width:5000px;height:5000px';");
    settle();
    paintFrames();
    assert(!image->bitmap.pixels && !image->shown);
    runLink(scripts, "document.getElementById('player').style.cssText='display:block;width:120px;height:80px';");
    settle();
    paintFrames();
    assert(image->bitmap.pixels);
    free(picture.pixels);
}
static void pointerAt(enum X51WebMessageKind kind, int x, int y) {
    usePointer(&(struct X51WebMessage){ .kind = kind, .x = x, .y = y, .value = 1 });
}
static void checkPointer(Scripts *runtime) {
    pagesHaveScripts = 1;
    runLink(scripts, "document.body.style.cssText='margin:0;height:1000px';document.body.onclick=()=>document.body.setAttribute('data-parent-click','yes');document.body.removeAttribute('data-parent-click');document.getElementById('player').style.cssText='display:block;width:120px;height:80px;border:4px solid red;padding:6px;margin:20px';");
    runLink(runtime, "let hit=document.createElement('button');hit.id='hit';hit.style.cssText='position:absolute;left:0;top:100px;width:100px;height:40px';document.body.appendChild(hit);let events=[];for(let type of ['pointerdown','mousedown','pointerup','mouseup','click'])hit.addEventListener(type,e=>{events.push(type);hit.setAttribute('data-events',events.join(','));if(type==='click'){hit.setAttribute('data-point',e.clientX+','+e.clientY);hit.setAttribute('data-clicks',String(+(hit.getAttribute('data-clicks')||0)+1))}});hit.addEventListener('mouseleave',()=>hit.setAttribute('data-left','yes'));");
    settle();
    frames->scroll = 100;
    scroll = 10;
    pointerAt(X51WebPointerMoved, 50, 40);
    pointerAt(X51WebButtonDown, 50, 40);
    Node *hit = nodeWithIdentity(frames->document, "hit");
    assert(frames->pressedOn == hit && frames->document->pressed == hit);
    assert(frames->page.focus == hit);
    pointerAt(X51WebButtonUp, 50, 40);
    assert(!frames->pressedOn && !frames->document->pressed);
    assert(strcmp(attributeOf(hit, "data-events"), "pointerdown,mousedown,pointerup,mouseup,click") == 0);
    assert(strcmp(attributeOf(hit, "data-point"), "20,20") == 0);
    assert(strcmp(attributeOf(hit, "data-clicks"), "1") == 0);
    assert(!attributeOf(document->body, "data-parent-click"));
    pointerAt(X51WebPointerMoved, 21, 21);
    assert(strcmp(attributeOf(hit, "data-left"), "yes") == 0);
    assert(!frames->over && !frames->document->hovered);
    pointerAt(X51WebButtonDown, 27, 17); // padding, not the child viewport
    pointerAt(X51WebButtonUp, 27, 17);
    assert(strcmp(attributeOf(hit, "data-clicks"), "1") == 0);
    runLink(scripts, "{let cover=document.createElement('div');cover.id='cover';cover.style.cssText='position:absolute;left:30px;top:30px;width:120px;height:80px;background:black;z-index:10';document.body.appendChild(cover);}");
    settle();
    pointerAt(X51WebButtonDown, 50, 40);
    pointerAt(X51WebButtonUp, 50, 40);
    assert(strcmp(attributeOf(hit, "data-clicks"), "1") == 0);
    runLink(scripts, "document.getElementById('cover').remove();document.getElementById('player').style.cssText+=';transform:scale(2);transform-origin:0 0';");
    settle();
    const Item *item = frameItem(frames);
    assert(item && item->turned);
    double x = item->x + 20, y = item->y + 20;
    for (const Turned *turn = item->turned; turn; turn = turn->outer) assert(placeOnFlat(&turn->forth, &x, &y));
    y -= scrollFor(item, scroll);
    pointerAt(X51WebButtonDown, (int)x, (int)y);
    pointerAt(X51WebButtonUp, (int)x, (int)y);
    assert(strcmp(attributeOf(hit, "data-clicks"), "2") == 0);
    assert(strcmp(attributeOf(hit, "data-point"), "20,20") == 0);
    pointerAt(X51WebButtonDown, (int)x, (int)y);
    pointerAt(X51WebButtonUp, 500, 300); // releasing outside must not click the child
    assert(strcmp(attributeOf(hit, "data-clicks"), "2") == 0);
    assert(!frames->pressedOn);
    runLink(scripts, "document.body.onclick=null;document.getElementById('player').style.cssText='display:block;width:120px;height:80px';");
    runLink(runtime, "document.getElementById('hit').remove();");
    scroll = frames->scroll = 0;
    forgetPointer();
    settle();
}
static uint8_t cardMemory[(1u << 20) + 4096];
static int readbacks, forgotten, failReadback;
static uint32_t videoColor = 0xff2468ac;
static int openTestCard(void) { return 1; }
static int runTestCard(uint32_t byteCount, uint32_t commandBytes) {
    for (uint32_t offset = 0; offset < commandBytes;) {
        const uint32_t *words = (const uint32_t *)(cardMemory + offset);
        assert(words[1] && offset + words[1] * 4 <= commandBytes);
        if (words[0] == FacetTakePicture) {
            const FacetPictureCommand *command = (const FacetPictureCommand *)words;
            assert(!command->hasAlpha && command->isWeakened && command->name);
            assert(command->firstRow + command->rowCount <= command->height);
            assert(command->place + command->width * command->rowCount * 4 <= byteCount);
            readbacks++;
            if (failReadback) return 0;
            uint32_t *pixels = (uint32_t *)(cardMemory + command->place);
            for (uint32_t y = 0; y < command->rowCount; y++) for (uint32_t x = 0; x < command->width; x++)
                pixels[y * command->width + x] = command->firstRow + y < command->height / 2 ? videoColor : 0xff13579b;
        } else { assert(words[0] == FacetForgetTexture); forgotten++; }
        offset += words[1] * 4;
    }
    return 1;
}
static CardHost testCard = { .memory = cardMemory, .size = sizeof cardMemory, .open = openTestCard, .run = runTestCard };
static VideoWorker testWorker;
static void checkVideo(Scripts *runtime) {
    cardHost = &testCard;
    assert(hasCard());
    pagesHaveScripts = 1;
    runLink(runtime, "document.body.style.cssText='margin:0;background:#ffffff';let movie=document.createElement('video');movie.id='movie';movie.style.cssText='display:block;width:80px;height:40px';document.body.appendChild(movie);");
    frames->scroll = 0;
    settle();
    Document *owner = frames->document;
    Node *node = nodeWithIdentity(owner, "movie");
    Image *image = imageOf(owner, node);
    assert(image && image->video == node);
    memset(&testWorker, 0, sizeof testWorker);
    assert(!pthread_mutex_init(&testWorker.mutex, NULL));
    assert(!pthread_cond_init(&testWorker.changed, NULL));
    testWorker.presentation = 1;
    testWorker.leased = 1;
    testWorker.state = (VideoWorkerState){ .position = 1, .duration = 10, .width = 160, .height = 80, .texture = reserveCardNames(1), .ready = 2 };
    videoJobs[0] = (VideoJob){ .owner = owner, .node = node, .image = image, .worker = &testWorker };
    ScriptVideoState state = { .gain = NAN };
    assert(!videoForPage(document, node, ScriptVideoPoll, NULL, 0, &state));
    assert(videoForPage(document, node, ScriptVideoClose, NULL, 0, &state));
    assert(videoJobs[0].worker == &testWorker && !testWorker.stopped);
    owner->holdsFrames = 1;
    assert(videoForPage(owner, node, ScriptVideoPoll, NULL, 0, &state));
    assert(!image->videoTexture && testWorker.leased);
    owner->holdsFrames = 0;
    assert(videoForPage(owner, node, ScriptVideoPoll, NULL, 0, &state));
    assert(image->videoTexture && !testWorker.leased && state.position == 1);
    settle();
    int before = readbacks;
    paintFrames();
    assert(readbacks > before + 1); // the deliberately small command share forces row chunks
    assert(image->bitmap.width == 160 && image->bitmap.height == 80);
    assert(image->bitmap.columns == 80 && image->bitmap.rows == 40);
    assert(image->bitmap.pixels[10 * 80 + 20] == videoColor);
    assert(image->bitmap.pixels[30 * 80 + 20] == 0xff13579b);
    const Item *shown = NULL;
    for (int i = 0; i < frames->page.count; i++) if (frames->page.items[i].node == node && frames->page.items[i].kind == ItemImage) shown = &frames->page.items[i];
    assert(shown);
    Image *surface = frames->node->image;
    assert(surface->bitmap.pixels[((int)shown->y + 10) * surface->bitmap.columns + (int)shown->x + 20] == videoColor);
    uint32_t previous = image->videoTexture;
    testWorker.state.texture = reserveCardNames(1);
    testWorker.state.position = 2;
    testWorker.leased = 1;
    owner->holdsFrames = 0;
    assert(videoForPage(owner, node, ScriptVideoPoll, NULL, 0, &state));
    assert(state.position == 2 && image->videoTexture != previous && videoJobs[0].retired[0] == previous);
    videoColor = 0xffbc8642;
    paintFrames();
    assert(image->bitmap.pixels[10 * 80 + 20] == videoColor);
    failReadback = 1;
    paintFrames();
    assert(!image->bitmap.pixels);
    failReadback = 0;
    scale = 2;
    settle();
    paintFrames();
    assert(image->bitmap.columns == 160 && image->bitmap.rows == 80);
    assert(image->bitmap.pixels[20 * 160 + 40] == videoColor);
    scale = 1;
    retireVideoTextures();
    // The real child runtime must close the seeded job on navigation/removal.
}
int main(void) {
    const char *html = "<html><body><p id='status'></p><iframe id='player' src='https://child.test/frame'></iframe>"
        "<script>addEventListener('message',e=>{if(e.origin==='https://child.test' && e.source===document.getElementById('player').contentWindow){"
        "document.getElementById('status').setAttribute('data-message',e.data);e.source.postMessage('ack',e.origin)}});</script></body></html>";
    document = readDocument(html, strlen(html), "utf-8");
    assert(document);
    document->address = copyToPool(&document->pool, "https://parent.test/page", 24);
    visit = 0;
    strcpy(history[visit].address, document->address);
    frameHost = (ScriptHost){ .memory = 48u << 20, .patience = 5000, .milliseconds = x51Milliseconds,
        .isUnwanted = wantedByHost, .view = viewForHost, .readStore = emptyStore, .cookies = emptyStore,
        .note = report, .fetchIn = addRequest, .stopFetchingIn = stopRequest, .pullFetchingIn = pullRequest, .endFetchingIn = endFetchingIn, .video = videoForPage };
    scripts = startScripts(document, history[visit].address, &frameHost);
    assert(scripts);
    runScripts(scripts);
    styleDocument(document, width, height);
    layOutDocument(document, width, height, &page);
    Node *player = nodeWithIdentity(document, "player");
    assert(player && player->image && player->image->state == ImageHere);
    assert(player->image->bitmap.width == 300 && player->image->bitmap.height == 150);
    int pictured = 0;
    for (int index = 0; index < page.count; index++) if (page.items[index].node == player && page.items[index].kind == ItemImage) {
        assert(page.items[index].width == 300 && page.items[index].height == 150);
        pictured++;
    }
    assert(pictured == 1);
    FILE *transport = tmpfile();
    assert(transport);
    together = 1;
    fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(transport), .answers = fileno(transport) };
    for (int cycle = 0; cycle < 3; cycle++) {
        fetchFrames();
        assert(frames && frames->state == FrameLoading && !frames->scripts);
        deliver(pending(), "text/html", "<html><head><link rel='stylesheet' href='https://child.test/style.css'></head><body>"
            "<p id='child'></p><script src='https://child.test/player.js'></script></body></html>");
        fetchFrames();
        Scripts *runtime = frames->scripts;
        assert(runtime && runtime != scripts);
        settle();
        assert(!frames->isComplete);
        fetchForScripts();
        assert(pending() && pending()->sheet && pending()->document == frames->document && pending()->owner == runtime);
        deliver(pending(), "text/css", "body{color:red}");
        fetchForScripts();
        assert(pending() && pending()->file && pending()->document == frames->document && pending()->owner == runtime);
        deliver(pending(), "application/javascript",
            "addEventListener('message',e=>{if(e.source===parent && e.origin==='https://parent.test')document.getElementById('child').setAttribute('data-ack',e.data)});"
            "addEventListener('load',()=>parent.postMessage('ready','https://parent.test'));"
            "document.getElementById('child').setAttribute('data-ran','yes');"
            "let sheet=document.createElement('link');sheet.rel='stylesheet';sheet.href='https://child.test/late.css';document.head.appendChild(sheet);");
        settle();
        assert(!frames->isComplete);
        fetchForScripts();
        assert(pending() && pending()->sheet && pending()->document == frames->document);
        deliver(pending(), "text/css", "body{background:blue}");
        settle();
        assert(frames->scripts == runtime && frames->isComplete);
        Node *child = nodeWithIdentity(frames->document, "child");
        assert(child && strcmp(attributeOf(child, "data-ran"), "yes") == 0);
        assert(strcmp(attributeOf(child, "data-ack"), "ack") == 0);
        assert(strcmp(attributeOf(nodeWithIdentity(document, "status"), "data-message"), "ready") == 0);
        checkPresentation(runtime);
        checkPointer(runtime);
        checkVideo(runtime);
        runLink(runtime, "fetch('https://child.test/pending').catch(()=>{});");
        assert(requests && requests->owner == runtime);
        fetchForScripts();
        assert(pending() && pending()->request && requests->isStarted);
        // The fixture has no worker process to kill. Production teardown still cancels the real request and load.
        memset(fetchers, 0, sizeof fetchers);
        if (cycle < 2) {
            strcpy(frames->navigation.address, "https://child.test/frame");
            frames->wantsNavigation = 1;
            // Keep the only slot occupied until teardown, then let the replacement wait for a later turn.
            together = 0;
            fetchFrames();
            assert(!requests && !pending() && !frames->document && !frames->scripts);
            together = 1;
            fetchers[0] = (Fetcher){ .process = 1, .orders = fileno(transport), .answers = fileno(transport) };
        } else {
            runLink(scripts, "document.getElementById('player').remove();");
            fetchFrames();
            assert(!frames && !requests && !pending());
        }
        assert(!player->image->bitmap.pixels && !player->image->shown);
        assert(testWorker.stopped && !videoJobs[0].worker && !videoJobs[0].owner);
        retireVideoTextures();
        uint32_t pixel;
        assert(takeCardPicture(reserveCardNames(1), &pixel, 1, 1));
        assert(forgotten == (cycle + 1) * 2);
        pthread_cond_destroy(&testWorker.changed);
        pthread_mutex_destroy(&testWorker.mutex);
        cardHost = NULL;
    }
    endScripts(scripts); scripts = NULL;
    freePage(&page);
    freeDocument(document); document = NULL;
    fclose(transport);
    assert(sent == 15);
    puts("native frame runtime: real child scripts, resource scheduling, layout, pixel updates, clipping, scroll, resize, bounded surfaces and teardown passed");
    return 0;
}
