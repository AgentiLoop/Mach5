// Page.js fetch/Response integration through the production QuickJS bridge, with local bytes only.
#include <assert.h>
#include "../X51/Web/Script.c"

static int requestNumber, requestCount, streaming, pulls, stops;
static char method[16];
static uint32_t milliseconds(void) { return 0; }
static int isUnwanted(void) { return 0; }
static void hostView(double *width, double *height, double *scroll, int *scale) { *width = 640; *height = 480; *scroll = 0; *scale = 1; }
static void hostReadStore(Buffer *text) { (void)text; }
static void note(const char *text) { fprintf(stderr, "Unexpected script report: %s\n", text); abort(); }
static void fetch(const ScriptRequest *request) {
    requestNumber = request->number; requestCount++; streaming = request->isStreaming;
    strlcpy(method, request->method, sizeof method);
}
static void pull(int number) { assert(number == requestNumber); pulls++; }
static void stop(int number) { assert(number == requestNumber); stops++; }
static void failed(JSContext *context) {
    JSValue exception = JS_GetException(context);
    const char *text = JS_ToCString(context, exception);
    fprintf(stderr, "Test failed: %s\n", text ? text : "exception"); abort();
}
static void pump(Scripts *scripts) {
    JSContext *context = NULL;
    for (int turn = 0; turn < 10000; turn++) {
        int result = JS_ExecutePendingJob(scripts->runtime, &context);
        if (result < 0) failed(context);
        if (!result) return;
    }
    fprintf(stderr, "Promise jobs failed to settle\n"); abort();
}
static void evaluate(Scripts *scripts, const char *source) {
    JSValue result = JS_Eval(scripts->context, source, strlen(source), "fetch-response-test", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) failed(scripts->context);
    JS_FreeValue(scripts->context, result); pump(scripts);
}
static void answer(Scripts *scripts, enum ScriptFetchPhase phase, int status, const char *bytes) {
    streamAnswerScripts(scripts, requestNumber, phase, status, "https://example.test/movie", "Content-Type: text/plain\r\nX-Test: yes\r\n", bytes, bytes ? strlen(bytes) : 0);
    pump(scripts);
}
static void exercise(int supportsStreaming) {
    requestNumber = requestCount = streaming = pulls = stops = 0;
    const char *html = "<html><body></body></html>";
    Document *document = readDocument(html, strlen(html), "utf-8");
    ScriptHost host = { .memory = 32u << 20, .patience = 5000, .milliseconds = milliseconds,
        .isUnwanted = isUnwanted, .view = hostView, .readStore = hostReadStore, .cookies = hostReadStore,
        .note = note, .fetch = fetch, .stopFetching = stop, .pullFetching = supportsStreaming ? pull : NULL };
    Scripts *scripts = startScripts(document, "https://example.test/page", &host);
    assert(scripts && !scripts->isStopped);
    // Rejections are asserted below; the host reporter runs before a catch can attach.
    JS_SetHostPromiseRejectionTracker(scripts->runtime, NULL, NULL);
    evaluate(scripts,
        "function check(ok, label) { if (!ok) throw Error(label || 'response assertion'); }"
        "var response, reader, values, failure, closed, result, clone, other, aborter;"
        "function begin(options) { response = null; failure = null; values = []; closed = false; result = null;"
        " fetch('/movie', options).then(r => response = r, e => failure = e); }"
        "begin();");
    assert(requestCount == 1 && streaming == supportsStreaming && pulls == 0);
    evaluate(scripts, "check(response === null && failure === null, 'wait for headers');");
    if (!supportsStreaming) {
        answer(scripts, ScriptFetchWhole, 200, "whole");
        evaluate(scripts, "check(response.status === 200); response.text().then(v => result = v); ");
        evaluate(scripts, "check(result === 'whole' && response.bodyUsed); response.text().catch(e => failure = e);");
        evaluate(scripts, "check(failure instanceof TypeError);");
        assert(pulls == 0);
    } else {
        answer(scripts, ScriptFetchHeaders, 206, NULL);
        evaluate(scripts, "check(response.status === 206 && response.headers.get('x-test') === 'yes');"
            "check(response.body instanceof ReadableStream && !response.bodyUsed && !response.body.locked);"
            "reader = response.body.getReader(); check(response.body.locked && !response.bodyUsed);"
            "try { response.body.getReader(); check(false); } catch(e) { check(e instanceof TypeError); }"
            "response.text().catch(e => failure = e); reader.closed.then(() => closed = true);");
        assert(pulls == 0);
        evaluate(scripts, "check(failure instanceof TypeError); reader.read().then(v => values.push(v)); reader.read().then(v => values.push(v)); check(response.bodyUsed);");
        assert(pulls == 1);
        answer(scripts, ScriptFetchPart, 206, "abc");
        assert(pulls == 2);
        evaluate(scripts, "check(values.length === 1 && new TextDecoder().decode(values[0].value) === 'abc' && !closed);");
        answer(scripts, ScriptFetchPart, 206, "def");
        assert(pulls == 2);
        evaluate(scripts, "check(values.length === 2); reader.read().then(v => values.push(v));");
        assert(pulls == 3);
        answer(scripts, ScriptFetchEnd, 206, NULL);
        evaluate(scripts, "check(values.length === 3 && values[2].done && closed); reader.releaseLock(); check(!response.body.locked);"
            "try { response.clone(); check(false); } catch(e) { check(e instanceof TypeError); }");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "response.arrayBuffer().then(v => result = new TextDecoder().decode(v), e => failure = e);");
        answer(scripts, ScriptFetchPart, 200, "first"); answer(scripts, ScriptFetchPart, 200, "second"); answer(scripts, ScriptFetchEnd, 200, NULL);
        evaluate(scripts, "check(result === 'firstsecond' && failure === null && response.bodyUsed && !response.body.locked);");

        int stopped = stops;
        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "reader = response.body.getReader(); reader.read().then(v => result = v); reader.closed.then(() => closed = true); reader.cancel('finished');");
        assert(stops == stopped + 1);
        evaluate(scripts, "check(result.done && closed && response.bodyUsed); reader.releaseLock();");
        answer(scripts, ScriptFetchPart, 200, "stale");

        evaluate(scripts, "aborter = new AbortController(); begin({signal: aborter.signal});");
        stopped = stops;
        evaluate(scripts, "aborter.abort('before');"); assert(stops == stopped + 1);
        evaluate(scripts, "check(failure === 'before' && response === null);");
        answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "check(response === null);");

        evaluate(scripts, "aborter = new AbortController(); begin({signal: aborter.signal});"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "reader = response.body.getReader(); reader.read().catch(e => failure = e); reader.closed.catch(e => result = e); aborter.abort('during');");
        evaluate(scripts, "check(failure === 'during' && result === 'during'); reader.releaseLock();");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchError, -1, NULL);
        evaluate(scripts, "check(failure instanceof TypeError && response === null);");
        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "response.text().catch(e => failure = e);"); answer(scripts, ScriptFetchError, -1, NULL);
        evaluate(scripts, "check(failure instanceof TypeError && !response.body.locked);");

        const int emptyStatuses[] = { 204, 205, 304 };
        for (unsigned index = 0; index < sizeof emptyStatuses / sizeof *emptyStatuses; index++) {
            evaluate(scripts, "begin();"); stopped = stops; answer(scripts, ScriptFetchHeaders, emptyStatuses[index], NULL);
            assert(stops == stopped + 1); evaluate(scripts, "check(response.body === null); response.text().then(v => result = v);"); evaluate(scripts, "check(result === '');");
        }
        evaluate(scripts, "begin({method: 'HEAD'});"); assert(strcmp(method, "HEAD") == 0);
        stopped = stops; answer(scripts, ScriptFetchHeaders, 200, NULL); assert(stops == stopped + 1);
        evaluate(scripts, "check(response.body === null);");
        evaluate(scripts, "begin({mode: 'no-cors'});"); answer(scripts, ScriptFetchHeaders, 0, NULL);
        evaluate(scripts, "check(response.type === 'opaque' && response.body === null);");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "clone = response.clone(); response.text().then(v => result = v); clone.text().then(v => other = v);");
        answer(scripts, ScriptFetchPart, 200, "one"); answer(scripts, ScriptFetchPart, 200, "two"); answer(scripts, ScriptFetchEnd, 200, NULL);
        evaluate(scripts, "check(result === 'onetwo' && other === result, 'clone must not duplicate parts');");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "clone = response.clone(); response.text().then(v => result = v);");
        answer(scripts, ScriptFetchPart, 200, "slow"); answer(scripts, ScriptFetchEnd, 200, NULL);
        evaluate(scripts, "clone.text().then(v => other = v);"); evaluate(scripts, "check(result === 'slow' && other === 'slow');");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        stopped = stops;
        evaluate(scripts, "clone = response.clone(); result = 0; response.body.cancel('a').then(() => result++); clone.body.cancel('b').then(() => result++);");
        assert(stops == stopped + 1); evaluate(scripts, "check(result === 2);");

        evaluate(scripts, "aborter = new AbortController(); begin({signal: aborter.signal});"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        int requested = pulls; stopped = stops;
        evaluate(scripts, "reader = response.body.getReader(); reader.closed.catch(e => failure = e); reader.releaseLock();"
            "check(!response.bodyUsed && !response.body.locked); reader = response.body.getReader();"
            "reader.closed.catch(e => result = e); aborter.abort('paused');");
        assert(pulls == requested && stops == stopped + 1);
        evaluate(scripts, "check(failure instanceof TypeError && result === 'paused'); reader.read().catch(e => failure = e);");
        evaluate(scripts, "check(failure === 'paused'); reader.releaseLock();");

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "clone = response.clone(); other = null; response.text().catch(e => failure = e); clone.text().catch(e => other = e);");
        answer(scripts, ScriptFetchError, -1, NULL);
        evaluate(scripts, "check(failure instanceof TypeError && other === failure && !response.body.locked && !clone.body.locked);");

        evaluate(scripts, "aborter = new AbortController(); begin({signal: aborter.signal});"); answer(scripts, ScriptFetchHeaders, 200, NULL);
        evaluate(scripts, "response.text().then(v => result = v, e => failure = e);");
        answer(scripts, ScriptFetchPart, 200, "finished"); answer(scripts, ScriptFetchEnd, 200, NULL);
        stopped = stops;
        evaluate(scripts, "aborter.abort('late'); check(result === 'finished' && failure === null);");
        assert(stops == stopped);

        evaluate(scripts, "begin();"); answer(scripts, ScriptFetchWhole, 200, "fallback");
        evaluate(scripts, "response.text().then(v => result = v);"); evaluate(scripts, "check(result === 'fallback');");
    }
    evaluate(scripts, "check(response.bodyUsed && !response.body.locked); result = null; reader = response.body.getReader(); reader.read().then(v => result = v);");
    evaluate(scripts, "check(result && result.done && result.value === undefined, 'consumed fallback must stay exhausted'); reader.releaseLock();");
    int before = requestCount;
    evaluate(scripts, "begin({signal: AbortSignal.abort('already')});"); assert(requestCount == before);
    evaluate(scripts, "check(failure === 'already'); var xhr = new XMLHttpRequest(); xhr.open('GET', '/movie'); xhr.send();");
    assert(streaming == 0);
    answer(scripts, ScriptFetchWhole, 200, "xhr"); evaluate(scripts, "check(xhr.readyState === 4 && xhr.responseText === 'xhr');");
    endScripts(scripts); freeDocument(document);
}
int main(void) {
    exercise(0); exercise(1);
    puts("fetch response: headers, demand, queued reads, locks, body use, aggregation, cancellation, abort, errors, empty responses, clone, fallback and XHR passed");
    return 0;
}
