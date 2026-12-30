// Exercise the private native fetch interface without exposing it to web pages.
#include <assert.h>
#include "../X51/Web/QuickJS/quickjs.h"
static JSValue capturedNative;
static int captureNativeProperty(JSContext *context, JSValueConst object, const char *name, JSValue value);
#define JS_SetPropertyStr captureNativeProperty
#include "../X51/Web/Script.c"
#undef JS_SetPropertyStr

static int captureNativeProperty(JSContext *context, JSValueConst object, const char *name, JSValue value) {
    if (strcmp(name, "streamsFetch") == 0) capturedNative = JS_DupValue(context, object);
    return JS_SetPropertyStr(context, object, name, value);
}

static int requests, streaming, pulled, cancelled, notes;
static uint32_t milliseconds(void) { return 0; }
static int isUnwanted(void) { return 0; }
static void hostView(double *width, double *height, double *scroll, int *scale) { *width = 640; *height = 480; *scroll = 0; *scale = 1; }
static void hostReadStore(Buffer *text) { (void)text; }
static void note(const char *text) { fprintf(stderr, "%s\n", text); notes++; }
static void fetch(const ScriptRequest *request) {
    assert(request->number == 17);
    assert(strcmp(request->method, "GET") == 0);
    assert(strcmp(request->address, "https://example.test/movie") == 0);
    requests++;
    streaming = request->isStreaming;
}
static void pull(int number) { pulled = number; }
static void stop(int number) { cancelled = number; }

static void evaluate(Scripts *scripts, const char *source) {
    JSValue result = JS_Eval(scripts->context, source, strlen(source), "fetch-bridge-test", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) {
        JSValue exception = JS_GetException(scripts->context);
        const char *text = JS_ToCString(scripts->context, exception);
        fprintf(stderr, "Test failed: %s\n", text ? text : "exception");
        abort();
    }
    JS_FreeValue(scripts->context, result);
}

static void exercise(int supportsStreaming) {
    requests = streaming = pulled = cancelled = notes = 0;
    const char *html = "<html><body></body></html>";
    Document *document = readDocument(html, strlen(html), "utf-8");
    assert(document);
    ScriptHost host = { .memory = 32u << 20, .patience = 5000, .milliseconds = milliseconds,
        .isUnwanted = isUnwanted, .view = hostView, .readStore = hostReadStore, .cookies = hostReadStore,
        .note = note, .fetch = fetch, .stopFetching = stop, .pullFetching = supportsStreaming ? pull : NULL };
    capturedNative = JS_UNDEFINED;
    Scripts *scripts = startScripts(document, "https://example.test/page", &host);
    assert(scripts && !scripts->isStopped && JS_IsObject(capturedNative));
    JSValue global = JS_GetGlobalObject(scripts->context);
    JS_SetPropertyStr(scripts->context, global, "bridge", capturedNative);
    JS_FreeValue(scripts->context, global);
    evaluate(scripts, "function check(ok) { if (!ok) throw Error('bridge assertion'); }");
    evaluate(scripts, supportsStreaming ? "check(bridge.streamsFetch === true)" : "check(bridge.streamsFetch === false)");
    evaluate(scripts, "check(bridge.fetch(17, 'GET', 'https://example.test/movie', '', null, false, false, false));");
    assert(requests == 1 && streaming == 0 && pulled == 0);
    evaluate(scripts, "bridge.fetch(17, 'GET', 'https://example.test/movie', '', null, false, false, false, false)");
    assert(requests == 2 && streaming == 0);
    evaluate(scripts, "bridge.fetch(17, 'GET', 'https://example.test/movie', '', null, false, false, false, true)");
    assert(requests == 3 && streaming == supportsStreaming && pulled == 0);
    evaluate(scripts, "check(!bridge.fetch(17, 'GET', 'http://example.test/movie', '', null, false, false, false, true))");
    assert(requests == 3);
    evaluate(scripts, "bridge.pullFetching(17); bridge.stopFetching(17)");
    assert(pulled == (supportsStreaming ? 17 : 0) && cancelled == 17);
    evaluate(scripts, "let rejected = false; try { bridge.pullFetching(Symbol()) } catch(e) { rejected = true } check(rejected)");

    evaluate(scripts, "var answers = []; bridge.setAnswer((...args) => { answers.push(args); if (args[5] === 1) Promise.resolve().then(() => bridge.pullFetching(18)); });");
    streamAnswerScripts(scripts, 17, ScriptFetchHeaders, 206, "https://example.test/movie", "Content-Type: video/mp4\r\n", NULL, 0);
    assert(pulled == (supportsStreaming ? 18 : 0));
    char bytes[] = { 0, 127, (char)255 };
    streamAnswerScripts(scripts, 17, ScriptFetchPart, 206, "https://example.test/movie", "", bytes, sizeof bytes);
    memset(bytes, 42, sizeof bytes);
    streamAnswerScripts(scripts, 17, ScriptFetchEnd, 206, "https://example.test/movie", "", NULL, 0);
    streamAnswerScripts(scripts, 19, ScriptFetchError, -1, "https://example.test/movie", "", NULL, 0);
    answerScripts(scripts, 20, 200, "https://example.test/whole", "X-Test: yes\r\n", "done", 4);
    evaluate(scripts,
        "check(answers.length === 5); check(answers.map(a => a[5]).join() === '1,2,3,4,0');"
        "check(answers.every(a => a.length === 6));"
        "check(answers[0][0] === 17 && answers[0][1] === 206 && answers[0][2] === 'https://example.test/movie');"
        "check(answers[0][3] === 'Content-Type: video/mp4\\r\\n' && answers[0][4] === null);"
        "check(answers[1][4] instanceof Uint8Array && answers[1][4].join() === '0,127,255');"
        "check(answers[2][4] === null && answers[3][0] === 19 && answers[3][1] === -1);"
        "check(answers[4][0] === 20 && answers[4][1] === 200 && answers[4][2] === 'https://example.test/whole');"
        "check(answers[4][3] === 'X-Test: yes\\r\\n' && answers[4][4].join() === '100,111,110,101');");
    scripts->isStopped = 1;
    streamAnswerScripts(scripts, 17, ScriptFetchPart, 200, "", "", "ignored", 7);
    scripts->isStopped = 0;
    evaluate(scripts, "check(answers.length === 5)");
    assert(notes == 0);
    endScripts(scripts);
    freeDocument(document);
}
static Scripts *expectedOwner;
static const char *expectedFrom;
static int ownedFetches, ownedPulls, ownedStops, ownedSyncs, ownedEnds;
static void fetchIn(Scripts *owner, const char *from, const ScriptRequest *request) {
    assert(owner == expectedOwner && strcmp(from, expectedFrom) == 0);
    assert(request->number == 17 && request->isStreaming);
    assert(strcmp(request->address, "https://example.test/movie") == 0);
    ownedFetches++;
}
static void pullIn(Scripts *owner, int number) { assert(owner == expectedOwner && number == 17); ownedPulls++; }
static void stopIn(Scripts *owner, int number) { assert(owner == expectedOwner && number == 17); ownedStops++; }
static char *fetchFrom(const char *from, const char *address, size_t *length, int isOpen) {
    assert(strcmp(from, expectedFrom) == 0 && strcmp(address, "https://example.test/movie") == 0 && !isOpen);
    ownedSyncs++;
    *length = 5;
    return strdup("owned");
}
static void endIn(Scripts *owner) {
    assert(owner == expectedOwner && owner->isStopped && owner->isEnding);
    ownedEnds++;
}
static void exposeBridge(Scripts *scripts) {
    assert(scripts && JS_IsObject(capturedNative));
    JSValue global = JS_GetGlobalObject(scripts->context);
    JS_SetPropertyStr(scripts->context, global, "bridge", capturedNative);
    JS_FreeValue(scripts->context, global);
    capturedNative = JS_UNDEFINED;
}
static void exerciseOwners(void) {
    const char *html = "<html><head><base href='https://base.test/'></head><body></body></html>";
    Document *documents[2] = { readDocument(html, strlen(html), "utf-8"), readDocument(html, strlen(html), "utf-8") };
    ScriptHost host = { .memory = 32u << 20, .patience = 5000, .milliseconds = milliseconds,
        .isUnwanted = isUnwanted, .view = hostView, .readStore = hostReadStore, .cookies = hostReadStore,
        .note = note, .fetch = fetch, .stopFetching = stop, .pullFetching = pull,
        .fetchIn = fetchIn, .stopFetchingIn = stopIn, .pullFetchingIn = pullIn,
        .fetchNowFrom = fetchFrom, .endFetchingIn = endIn };
    requests = pulled = cancelled = notes = 0;
    Scripts *parent = startScripts(documents[0], "https://parent.test/page", &host);
    exposeBridge(parent);
    Scripts *child = startChildScripts(parent, documents[1], "https://child.test/frame", &host);
    exposeBridge(child);
    Scripts *owners[] = { parent, child, parent, child };
    const char *addresses[] = { "https://parent.test/page", "https://child.test/frame", "https://parent.test/page", "https://child.test/next#mark" };
    for (int index = 0; index < 4; index++) {
        expectedOwner = owners[index]; expectedFrom = addresses[index];
        if (index == 3) moveScripts(child, expectedFrom, "hashchange");
        evaluate(expectedOwner,
            "if (!bridge.streamsFetch || !bridge.fetch(17, 'GET', 'https://example.test/movie', '', null, false, false, false, true)) throw Error('owned fetch');"
            "bridge.pullFetching(17); bridge.stopFetching(17);"
            "if (bridge.fetchNow('https://example.test/movie') !== 'owned') throw Error('owned synchronous fetch');");
        assert(ownedFetches == index + 1 && ownedPulls == index + 1 && ownedStops == index + 1 && ownedSyncs == index + 1);
        assert(!requests && !pulled && !cancelled && !notes);
    }
    expectedOwner = child;
    endScripts(child);
    assert(ownedEnds == 1 && !parent->children);
    expectedOwner = parent;
    endScripts(parent);
    assert(ownedEnds == 2);
    freeDocument(documents[1]); freeDocument(documents[0]);
}

int main(void) {
    exerciseOwners();
    exercise(0);
    exercise(1);
    streamAnswerScripts(NULL, 0, ScriptFetchEnd, 0, "", "", NULL, 0);
    puts("fetch bridge: capability, opt-in, fallback, mixed-content rejection, pull/cancel, phases, byte ownership and stopped scripts passed");
    return 0;
}
