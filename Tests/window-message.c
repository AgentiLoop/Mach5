// Window messaging through the production QuickJS bridge, without network or media.
#include <assert.h>
#include "../X51/Web/Script.c"

static uint32_t milliseconds(void) { return 0; }
static int isUnwanted(void) { return 0; }
static void hostView(double *width, double *height, double *scroll, int *scale) { *width = 640; *height = 480; *scroll = 0; *scale = 1; }
static void emptyStore(Buffer *text) { (void)text; }
static void note(const char *text) { fprintf(stderr, "Unexpected script report: %s\n", text); abort(); }
static void evaluate(Scripts *scripts, const char *source) {
    JSContext *context = scripts->context;
    JSValue result = JS_Eval(context, source, strlen(source), "window-message-test", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) {
        JSValue exception = JS_GetException(context);
        const char *text = JS_ToCString(context, exception);
        fprintf(stderr, "Test failed: %s\n", text ? text : "exception");
        abort();
    }
    JS_FreeValue(context, result);
}
static void settle(Scripts *scripts) {
    for (int turn = 0; turn < 1000; turn++) if (runScripts(scripts) < 0) return;
    fprintf(stderr, "Message tasks failed to settle\n"); abort();
}
static void childStore(Buffer *text) { const char stored[] = "[[\"owner\",\"child\"]]"; addToBuffer(text, stored, sizeof stored - 1); }
static void childCookies(Buffer *text) { addToBuffer(text, "owner=child", 11); }
static void testChildScripts(Scripts *parent, const ScriptHost *host) {
    const char *html = "<html><body><p id='own'>child</p></body></html>";
    Document *first = readDocument(html, strlen(html), "utf-8"), *second = readDocument(html, strlen(html), "utf-8");
    Document *nested = readDocument(html, strlen(html), "utf-8");
    ScriptHost childHost = *host;
    childHost.readStore = childStore;
    childHost.cookies = childCookies;
    Scripts *child = startChildScripts(parent, first, "https://child.test/frame", &childHost);
    Scripts *sibling = startChildScripts(parent, second, "https://sibling.test/frame", host);
    Scripts *grandchild = startChildScripts(child, nested, "https://nested.test/frame", host);
    assert(child && sibling && grandchild);
    assert(child->runtime != parent->runtime && child->runtime != sibling->runtime);
    assert(grandchild->runtime != child->runtime);
    assert(!startChildScripts(child, parent->document, "https://bad.test", host));
    assert(!startChildScripts(parent, first, "https://bad.test", host));
    assert(!startChildScripts(sibling, nested, "https://bad.test", host));
    assert(!startChildScripts(NULL, first, "https://bad.test", host));
    assert(!startChildScripts(parent, NULL, "https://bad.test", host));
    assert(!startChildScripts(parent, first, NULL, host));
    assert(!startChildScripts(parent, first, "https://bad.test", NULL));
    settle(child); settle(sibling); settle(grandchild);
    evaluate(parent, "var parentOnly = 1; Object.prototype.parentOnly = 1;");
    evaluate(child,
        "if (typeof parentOnly !== 'undefined' || ({}).parentOnly !== undefined) throw Error('shared global or prototype');"
        "if (location.origin !== 'https://child.test') throw Error('child origin');"
        "if (document.cookie !== 'owner=child' || localStorage.getItem('owner') !== 'child') throw Error('child host routing');"
        "document.getElementById('own').textContent = 'changed';"
        "var received = []; addEventListener('message', e => received.push(e.data)); postMessage('child task', '*');");
    evaluate(sibling,
        "if (document.getElementById('own').textContent !== 'child') throw Error('shared document');"
        "if (document.cookie !== '' || localStorage.getItem('owner') !== null) throw Error('shared host state');");
    settle(parent);
    evaluate(child, "if (received.length !== 0) throw Error('parent ran child tasks');");
    settle(child);
    evaluate(child, "if (received.length !== 1 || received[0] !== 'child task') throw Error('child task routing');");
    endScripts(child); // Also ends the grandchild, but neither Document belongs to Scripts.
    assert(parent->children == sibling && sibling->next == NULL);
    assert(first->body->script == NULL && nested->body->script == NULL);
    freeDocument(first); freeDocument(nested);
    evaluate(sibling, "document.getElementById('own').textContent = 'still alive';");
    endScripts(parent); // Also ends the remaining sibling.
    assert(second->body->script == NULL);
    freeDocument(second);
}
static char routedAddress[4][ADDRESS_LIMIT];
static unsigned routedCalls[4];
static void recordAddress(int operation, const char *address) {
    snprintf(routedAddress[operation], sizeof routedAddress[operation], "%s", address);
    routedCalls[operation]++;
}
static void cookiesAt(const char *address, Buffer *text) { recordAddress(0, address); addToBuffer(text, address, strlen(address)); }
static void takeCookieAt(const char *address, const char *line) { assert(strcmp(line, "test=1") == 0); recordAddress(1, address); }
static void readStoreAt(const char *address, Buffer *text) { recordAddress(2, address); addToBuffer(text, "[]", 2); }
static void writeStoreAt(const char *address, const char *text, size_t length) { assert(length && text[0] == '['); recordAddress(3, address); }
static void unexpectedRead(Buffer *text) { (void)text; abort(); }
static void unexpectedCookie(const char *text) { (void)text; abort(); }
static void unexpectedWrite(const char *text, size_t length) { (void)text; (void)length; abort(); }
static void testAddressRouting(const ScriptHost *host) {
    const char *html = "<html><head><base href='https://base.test/'></head><body></body></html>";
    Document *parentDocument = readDocument(html, strlen(html), "utf-8"), *childDocument = readDocument(html, strlen(html), "utf-8");
    parentDocument->address = "https://base.test/";
    childDocument->address = "https://base.test/";
    ScriptHost shared = *host;
    shared.cookies = unexpectedRead; shared.takeCookie = unexpectedCookie;
    shared.readStore = unexpectedRead; shared.writeStore = unexpectedWrite;
    shared.cookiesAt = cookiesAt; shared.takeCookieAt = takeCookieAt;
    shared.readStoreAt = readStoreAt; shared.writeStoreAt = writeStoreAt;
    Scripts *parent = startScripts(parentDocument, "https://parent.test/page", &shared);
    Scripts *child = startChildScripts(parent, childDocument, "https://child.test/frame", &shared);
    assert(parent && child);
    settle(parent); settle(child);
    Scripts *owners[] = { parent, child, parent, child };
    const char *addresses[] = { "https://parent.test/page", "https://child.test/frame", "https://parent.test/page", "https://child.test/next#mark" };
    for (int index = 0; index < 4; index++) {
        if (index == 3) moveScripts(child, addresses[index], "hashchange");
        unsigned before[4]; memcpy(before, routedCalls, sizeof before);
        evaluate(owners[index], "if (document.cookie !== location.href) throw Error('cookie address'); document.cookie = 'test=1'; globalThis.routeTurn = (globalThis.routeTurn || 0) + 1; localStorage.setItem('test', location.href + routeTurn);");
        assert(routedCalls[0] > before[0] && routedCalls[1] > before[1] && routedCalls[3] > before[3]);
        for (int operation = 0; operation < 4; operation++) {
            if (operation == 2 && routedCalls[operation] == before[operation]) continue;
            assert(strcmp(routedAddress[operation], addresses[index]) == 0);
        }
    }
    assert(routedCalls[2] == 2);
    endScripts(parent);
    freeDocument(childDocument); freeDocument(parentDocument);
}
static void testCrossWindowMessages(const ScriptHost *host) {
    const char *html = "<html><body></body></html>";
    Document *documents[4];
    for (int index = 0; index < 4; index++) documents[index] = readDocument(html, strlen(html), "utf-8");
    Scripts *parent = startScripts(documents[0], "https://parent.test/page", host);
    Scripts *child = startChildScripts(parent, documents[1], "https://child.test/frame", host);
    Scripts *sibling = startChildScripts(parent, documents[2], "https://sibling.test/frame", host);
    Scripts *nested = startChildScripts(child, documents[3], "https://nested.test/frame", host);
    assert(parent && child && sibling && nested);
    Scripts *windows[] = { parent, child, sibling, nested };
    for (int index = 0; index < 4; index++) {
        settle(windows[index]);
        evaluate(windows[index], "function check(ok, label) { if (!ok) throw Error(label); } var inbox = []; addEventListener('message', e => inbox.push(e));");
    }
    evaluate(parent, "check(parent === window && top === window && frames === window && length === 2, 'root identities');");
    evaluate(child,
        "check(parent !== window && parent === top && parent.parent === parent && parent.top === top, 'child identities');"
        "check(parent.window === parent && parent.self === parent && parent.frames === parent && !parent.closed, 'proxy aliases');"
        "check(length === 1 && parent.length === 2, 'child counts');"
        "for (const name of ['document', 'location', 'localStorage']) { let error; try { parent[name]; } catch (e) { error = e; } check(error?.name === 'SecurityError', 'cross-origin read ' + name); }"
        "let error; try { parent.secret = 1; } catch (e) { error = e; } check(error?.name === 'SecurityError', 'cross-origin write');"
        "var payload = {nested: {value: 7}}; payload.self = payload;"
        "parent.postMessage(payload, 'https://PARENT.test:443/path'); payload.nested.value = 9;"
        "parent.postMessage('wrong host', 'https://wrong.test'); parent.postMessage('default');"
        "parent.postMessage('wrong scheme', 'http://parent.test'); parent.postMessage('wrong port', 'https://parent.test:444');"
        "check(inbox.length === 0, 'must not echo');");
    assert(parent->messages && parent->messageBytes);
    evaluate(parent, "check(inbox.length === 0, 'remote delivery is asynchronous');");
    settle(child); settle(sibling);
    evaluate(parent, "check(inbox.length === 0, 'sender cannot run receiver tasks');");
    settle(parent);
    assert(!parent->messages && !parent->lastMessage && !parent->messageBytes);
    evaluate(parent,
        "check(inbox.length === 1, 'filter remote target origins'); var childWindow = inbox[0].source;"
        "check(inbox[0].origin === 'https://child.test' && childWindow !== window && childWindow.parent === window, 'remote source identity');"
        "check(inbox[0].data.nested.value === 7 && inbox[0].data.self === inbox[0].data, 'remote snapshot and cycle');"
        "childWindow.postMessage('reply', {targetOrigin: inbox[0].origin}); inbox.length = 0;");
    settle(child);
    evaluate(child,
        "check(inbox.length === 1 && inbox[0].data === 'reply' && inbox[0].source === parent && inbox[0].origin === 'https://parent.test', 'reply round trip'); inbox.length = 0;"
        "var bytes = new ArrayBuffer(3); new Uint8Array(bytes)[0] = 42; parent.postMessage(bytes, {targetOrigin: '*', transfer: [bytes]});"
        "check(bytes.byteLength === 0, 'remote transfer detaches'); parent.postMessage('second', '*');"
        "let failure; try { parent.postMessage(() => {}, '*'); } catch (e) { failure = e; } check(failure?.name === 'DataCloneError', 'remote clone error');");
    settle(parent);
    evaluate(parent,
        "check(inbox.length === 2 && new Uint8Array(inbox[0].data)[0] === 42 && inbox[1].data === 'second', 'remote transfer and FIFO');"
        "check(inbox.every(e => e.source === childWindow), 'stable source proxy'); inbox.length = 0;");
    evaluate(nested, "check(parent !== top && parent.parent === top && top.parent === top, 'nested ancestry'); top.postMessage('nested', '*');");
    settle(parent);
    evaluate(parent, "check(inbox.length === 1 && inbox[0].source.parent === childWindow && inbox[0].source.top === window, 'nested source'); inbox.length = 0;");
    evaluate(sibling, "check(inbox.length === 0, 'no sibling delivery');");
    evaluate(child, "parent.postMessage('before navigation', '*'); parent.postMessage('old target', 'https://parent.test');");
    moveScripts(parent, "https://changed.test/page", "");
    moveScripts(child, "https://changed-child.test/frame", "");
    settle(parent);
    evaluate(parent,
        "check(inbox.length === 1 && inbox[0].data === 'before navigation' && inbox[0].origin === 'https://child.test', 'delivery origin check and captured sender'); inbox.length = 0;"
        "childWindow.postMessage('pending teardown', '*');");
    assert(child->messages && child->messageBytes);
    uint32_t oldIdentity = child->windowID;
    endScripts(child);
    evaluate(parent, "check(childWindow.closed && length === 1, 'closed child and count'); childWindow.postMessage('discarded', '*');");
    child = startChildScripts(parent, documents[1], "https://child.test/replacement", host);
    assert(child && child->windowID != oldIdentity && !child->messages);
    settle(child);
    evaluate(parent, "check(childWindow.closed, 'old identity must not reach replacement');");
    evaluate(child, "parent.postMessage('new child', '*');");
    settle(parent);
    evaluate(parent, "check(inbox.length === 1 && inbox[0].source !== childWindow && !inbox[0].source.closed, 'replacement has distinct identity');");
    endScripts(parent);
    for (int index = 0; index < 4; index++) freeDocument(documents[index]);
}
static void testFrameBinding(const ScriptHost *host) {
    const char *html = "<html><body><iframe id='player'></iframe></body></html>";
    Document *document = readDocument(html, strlen(html), "utf-8");
    Document *inside = readDocument(html, strlen(html), "utf-8");
    Scripts *parent = startScripts(document, "https://parent.test/page", host);
    assert(parent);
    settle(parent);
    evaluate(parent,
        "function check(ok, label) { if (!ok) throw Error(label); }"
        "var frame = document.getElementById('player'), inbox = [];"
        "addEventListener('message', e => inbox.push(e));"
        "check(frame.contentWindow === null, 'unbound frame');");
    Node *frame = document->body->first;
    assert(frame && strcmp(frame->name, "iframe") == 0);
    assert(!startFrameScripts(NULL, frame, inside, "https://child.test/frame", host));
    assert(!startFrameScripts(parent, NULL, inside, "https://child.test/frame", host));
    assert(!startFrameScripts(parent, document->body, inside, "https://child.test/frame", host));
    assert(!startFrameScripts(parent, inside->body->first, inside, "https://child.test/frame", host));
    Scripts *child = startFrameScripts(parent, frame, inside, "https://child.test/frame", host);
    assert(child && child->frame == frame);
    assert(!startFrameScripts(parent, frame, inside, "https://child.test/frame", host));
    settle(child);
    evaluate(child, "var inbox = []; addEventListener('message', e => { inbox.push(e); e.source.postMessage('ready', e.origin); });");
    evaluate(parent,
        "var player = frame.contentWindow; check(player !== null && player !== window && player === frame.contentWindow, 'bound frame identity');"
        "check(frame.contentDocument === null && player.parent === window, 'cross-origin document isolation');"
        "player.postMessage('listening', 'https://child.test');");
    settle(child); settle(parent);
    evaluate(child, "if (inbox.length !== 1 || inbox[0].data !== 'listening' || inbox[0].source !== parent) throw Error('frame command');");
    evaluate(parent, "check(inbox.length === 1 && inbox[0].data === 'ready' && inbox[0].source === frame.contentWindow, 'frame response source');");
    endScripts(child);
    evaluate(parent, "check(frame.contentWindow === null && player.closed && length === 0, 'frame teardown'); frame.remove();");
    assert(!startFrameScripts(parent, frame, inside, "https://child.test/frame", host));
    endScripts(parent);
    freeDocument(inside); freeDocument(document);
}
static Document *navigatedDocument;
static char navigatedAddress[ADDRESS_LIMIT];
static void navigateIn(Document *document, const char *address, int isInstead) {
    (void)isInstead;
    navigatedDocument = document;
    snprintf(navigatedAddress, sizeof navigatedAddress, "%s", address);
}
static void testFrameRedirect(const ScriptHost *host) {
    const char *html = "<html><body><iframe id='redirect'></iframe></body></html>";
    Document *document = readDocument(html, strlen(html), "utf-8"), *inside = readDocument(html, strlen(html), "utf-8");
    ScriptHost navigationHost = *host;
    navigationHost.leadToIn = navigateIn;
    Scripts *parent = startScripts(document, "https://search.test/results", &navigationHost);
    Scripts *child = startFrameScripts(parent, document->body->first, inside, "https://search.test/redirect", &navigationHost);
    assert(parent && child);
    settle(parent); settle(child);
    evaluate(child,
        "addEventListener('message', e => {"
        " if (e.source === parent && e.origin === location.origin) parent.window.location.href = e.data;"
        "});");
    evaluate(parent, "document.getElementById('redirect').contentWindow.postMessage('https://result.test/page', location.origin);");
    settle(child);
    assert(navigatedDocument == document && strcmp(navigatedAddress, "https://result.test/page") == 0);
    evaluate(child, "var savedLocation = parent.location; parent.location = '/next';");
    assert(navigatedDocument == document && strcmp(navigatedAddress, "https://search.test/next") == 0);
    moveScripts(parent, "https://other.test/page", "");
    evaluate(child,
        "for (const operation of [() => parent.location, () => { parent.location = '/bad'; }, () => { savedLocation.href = '/bad'; }]) {"
        " let error; try { operation(); } catch (e) { error = e; }"
        " if (error?.name !== 'SecurityError') throw Error('cross-origin navigation was allowed');"
        "}");
    assert(strcmp(navigatedAddress, "https://search.test/next") == 0);
    endScripts(parent);
    freeDocument(inside); freeDocument(document);
}
int main(void) {
    const char *html = "<html><body></body></html>";
    Document *document = readDocument(html, strlen(html), "utf-8");
    ScriptHost host = { .memory = 32u << 20, .patience = 5000, .milliseconds = milliseconds,
        .isUnwanted = isUnwanted, .view = hostView, .readStore = emptyStore, .cookies = emptyStore, .note = note };
    Scripts *scripts = startScripts(document, "https://example.test/page", &host);
    assert(scripts && !scripts->isStopped);
    settle(scripts);
    evaluate(scripts,
        "function check(ok, label) { if (!ok) throw Error(label); }"
        "var messages = []; addEventListener('message', e => messages.push(e));"
        "postMessage('wrong host', 'https://other.test');"
        "postMessage('wrong scheme', 'http://example.test');"
        "postMessage('wrong port', 'https://example.test:444');"
        "postMessage('wrong options', {targetOrigin: 'https://other.test'});");
    settle(scripts);
    evaluate(scripts, "check(messages.length === 0, 'messages for another origin must not echo to the sender');"
        "postMessage('default'); postMessage('slash', '/'); postMessage('wildcard', '*');"
        "postMessage('same', 'https://example.test');"
        "postMessage('normalized', 'https://EXAMPLE.test:443/path?query#fragment');"
        "postMessage('options', {targetOrigin: 'https://example.test'});"
        "postMessage('options default', {}); postMessage('null options', null);"
        "check(messages.length === 0, 'message delivery must be asynchronous');");
    settle(scripts);
    evaluate(scripts,
        "check(messages.length === 8, 'same-origin and wildcard deliveries');"
        "check(messages.map(e => e.data).join('|') === 'default|slash|wildcard|same|normalized|options|options default|null options', 'message order');"
        "for (const e of messages) { check(e.origin === 'https://example.test', 'sender origin'); check(e.source === window, 'sender identity'); }"
        "messages.length = 0;"
        "for (const target of ['', 'not an origin', '/relative', 'https://[']) {"
        " let error; try { postMessage('invalid', target); } catch(e) { error = e; }"
        " check(error && error.name === 'SyntaxError', 'invalid target origin must throw: ' + target); }"
        "var payload = {nested: {value: 7}}; postMessage(payload, '*'); payload.nested.value = 9;");
    settle(scripts);
    evaluate(scripts,
        "check(messages.length === 1 && messages[0].data.nested.value === 7, 'clone at send time');"
        "check(messages[0].data !== payload && messages[0].data.nested !== payload.nested, 'independent clone');"
        "messages.length = 0;"
        "var failure; try { postMessage(() => {}, 'https://other.test'); } catch(e) { failure = e; }"
        "check(failure && failure.name === 'DataCloneError', 'clone errors precede target filtering');"
        "var first = new ArrayBuffer(3), second = new ArrayBuffer(2);"
        "new Uint8Array(first)[0] = 42; new Uint8Array(second)[0] = 19;"
        "postMessage(first, '*', [first]); postMessage(second, {targetOrigin: '/', transfer: [second]});"
        "check(first.byteLength === 0 && second.byteLength === 0, 'both transfer overloads detach');");
    settle(scripts);
    evaluate(scripts,
        "check(messages.length === 2 && new Uint8Array(messages[0].data)[0] === 42 && new Uint8Array(messages[1].data)[0] === 19, 'transferred contents');"
        "messages.length = 0;"
        "postMessage('before navigation', '*'); postMessage('old target', '/');");
    // Simulate a target changing origins before the queued tasks are delivered.
    moveScripts(scripts, "https://other.test/page", "");
    settle(scripts);
    evaluate(scripts,
        "check(messages.length === 1 && messages[0].data === 'before navigation', 'recheck target at delivery');"
        "check(messages[0].origin === 'https://example.test', 'retain sender origin from send time');");
    testAddressRouting(&host);
    testCrossWindowMessages(&host);
    testFrameBinding(&host);
    testFrameRedirect(&host);
    testChildScripts(scripts, &host);
    freeDocument(document);
    puts("window messages and child runtimes: cross-window round trips, identities, ancestry, origin filtering, cloning, transfer, document/global/host isolation, task routing, replacement, and teardown passed");
    return 0;
}
