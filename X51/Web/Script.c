// The scripts of a page, run by QuickJS: what Page.js cannot do itself, which is all that touches
// the document, and when what is to be run. Nothing here knows X51: whoever has the page gives
// a ScriptHost.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "QuickJS/quickjs.h"
#include "Script.h"
#include "Sound.h"
#include "Compiled.h"
#include "PageScript.h"
#ifdef HAS_PAGE_CODE
#include "PageCode.h"
#endif

#define ADDRESS_LIMIT 2300
#define PATIENCE_LIMIT 3            // scripts that never end, before none are run any more
#define STACK_BYTES (3u << 20)      // of the 8 MB a program of X51 has
#define NESTED_WRITES 20
#define REALMS 64

// One of the page's scripts, or one another script has put in.
typedef struct Entry {
    Node *node;
    ScriptFile *file;               // NULL: it is in `text`
    const char *text, *name;
    int isModule, isLate, isAsync, isDone;
    struct Entry *next;
} Entry;

typedef struct WindowMessage { struct WindowMessage *next; size_t length; uint8_t bytes[]; } WindowMessage;

struct Scripts {
    Document *document;
    ScriptHost host;
    char address[ADDRESS_LIMIT];
    JSRuntime *runtime;
    JSContext *context;
    Scripts *parent, *children, *next;    // child documents own their runtimes; the parent owns their lifetime
    uint32_t windowID, lastWindowID;
    WindowMessage *messages, *lastMessage;
    size_t messageBytes;
    JSValue messageTeller;
    JSClassID nodeClass, listClass;
    Node *top;                      // stands for the document itself: what `document` is for scripts
    Node *frame;                    // the iframe in the parent's document, or NULL
    Node **wrapped;                 // that have an object
    int wrappedCount;
    ScriptFile *files;
    Entry *entries;
    Node *running;                  // whose script it is
    Buffer written;                 // by document.write
    int writeDepth;
    enum { StageScripts, StageReady, StageLoaded } stage;
    int depth, timeouts, isStopped, isWatched, wantsLook, isEnding;
    uint32_t start;                 // when the script that runs was started
    unsigned laidOut;               // the document's version when the page was asked for last
    const Page *page;
    JSValue protos, watcher, answer, teller, windowTeller, reporter, clock, listKinds[2];
    JSValue importMap, empty;
    Boards boards;
    struct Wasm *wasm;
    JSContext *realms[REALMS];      // of workers, which run here too, one after the other; NULL: there is none
};

static Scripts *scriptsOf(JSContext *context) { return JS_GetContextOpaque(context); }

// MARK: - Between nodes and objects

static JSValue objectFor(Scripts *scripts, Node *node) {
    JSContext *context = scripts->context;
    if (!node) return JS_NULL;
    if (node->script) return JS_DupValue(context, JS_MKPTR(JS_TAG_OBJECT, node->script));
    const char *kind = node->comment ? "#comment" : node->kind == NodeText ? "#text" : node->isSvg && node->name[0] != '#' ? "#svg" : node->name;
    JSValue proto = JS_GetPropertyStr(context, scripts->protos, kind);
    if (!JS_IsObject(proto)) {
        const Node *around = node;
        while (around && strcmp(around->name, "svg") != 0) around = around->parent;
        JS_FreeValue(context, proto);
        proto = JS_GetPropertyStr(context, scripts->protos, around ? "#svg" : "#other");
    }
    JSValue object = JS_NewObjectProtoClass(context, proto, scripts->nodeClass);
    JS_FreeValue(context, proto);
    if (JS_IsException(object)) return object;
    JS_SetOpaque(object, node);
    node->script = JS_VALUE_GET_PTR(object);
    scripts->wrapped = growList(scripts->wrapped, scripts->wrappedCount, sizeof *scripts->wrapped);
    scripts->wrapped[scripts->wrappedCount++] = node;       // which keeps it as long as the page: something may be written on it
    return JS_DupValue(context, object);
}

static Node *nodeIn(JSContext *context, JSValueConst value) { return JS_GetOpaque(value, scriptsOf(context)->nodeClass); }
Node *nodeOfValue(JSContext *context, JSValueConst value) { return nodeIn(context, value); }
Document *documentOf(JSContext *context) { return scriptsOf(context)->document; }
int isSlowComputer(JSContext *context) { return scriptsOf(context)->host.isSlow; }
Boards *boardsOf(JSContext *context) { return &scriptsOf(context)->boards; }
struct Wasm **wasmPlace(JSContext *context) { return &scriptsOf(context)->wasm; }
static Node *neededNode(JSContext *context, JSValueConst value) {
    Node *node = nodeIn(context, value);
    if (!node) JS_ThrowTypeError(context, "That is not a node");
    return node;
}
// It must be freed with JS_FreeCString. NULL: there was an exception.
static const char *textOf(JSContext *context, JSValueConst value) { return JS_ToCString(context, value); }
static JSValue bufferToText(JSContext *context, Buffer *buffer) {
    JSValue text = JS_NewStringLen(context, buffer->bytes ? buffer->bytes : "", buffer->length);
    freeBuffer(buffer);
    return text;
}
static void smallText(char *small, size_t capacity, const char *text) {
    size_t length = 0;
    for (; text[length] && length + 1 < capacity; length++) small[length] = (char)tolower((unsigned char)text[length]);
    small[length] = 0;
}

// The one after it in what a script looks through: everything under `root`, or all of the page.
static Node *firstUnder(Scripts *scripts, Node *root) { return root == scripts->top ? scripts->document->root : nodeAfter(root, root); }
static Node *nextUnder(Scripts *scripts, Node *root, Node *node) { return nodeAfter(node, root == scripts->top ? scripts->document->root : root); }
static int isElement(const Node *node) { return node->kind == NodeElement && node->name[0] != '#'; }
// What is in a picture or a button that is one tag is only this engine's own, for drawing them.
static int isClosed(const Node *node) { return isAmong(node->name, "img input"); }
static Node *parentOf(Scripts *scripts, Node *node) { return node == scripts->document->root ? scripts->top : node->parent; }

// MARK: - Running

static int isInterrupted(JSContext *context, void *opaque) {
    Scripts *scripts = opaque;
    if (scripts->isStopped) return 1;
    if (scripts->host.milliseconds() - scripts->start > scripts->host.patience) {
        scripts->host.note("error: a script took too long and was ended");
        if (++scripts->timeouts >= PATIENCE_LIMIT) scripts->isStopped = 1;
        return 1;
    }
    if (!scripts->host.isUnwanted()) return 0;
    return scripts->isStopped = 1;
}

int mustStopScripts(JSContext *context) { return isInterrupted(context, scriptsOf(context)); }

static void enter(Scripts *scripts) { if (!scripts->depth++) scripts->start = scripts->host.milliseconds(); }

static void complain(Scripts *scripts) {
    JSValue problem = JS_GetException(scripts->context);
    if (!JS_IsUncatchableError(problem) && !scripts->isStopped) {
        JSValue result = JS_Call(scripts->context, scripts->reporter, JS_UNDEFINED, 1, (JSValueConst *)&problem);
        if (JS_IsException(result)) JS_FreeValue(scripts->context, JS_GetException(scripts->context));
        JS_FreeValue(scripts->context, result);
    }
    JS_FreeValue(scripts->context, problem);
}

static void collectScripts(Scripts *scripts);

// When the outermost script has ended: promises that were waiting, and what was written into the page.
static void leave(Scripts *scripts) {
    if (scripts->depth == 1) {
        JSContext *context;
        int status;
        while (!scripts->isStopped && (status = JS_ExecutePendingJob(scripts->runtime, &context)) != 0) if (status < 0) complain(scripts);
    }
    scripts->depth--;
}

static JSValue call(Scripts *scripts, JSValueConst function, int count, JSValue *values) { // which it frees
    JSValue result = JS_UNDEFINED;
    if (!scripts->isStopped) {
        enter(scripts);
        result = JS_Call(scripts->context, function, JS_UNDEFINED, count, (JSValueConst *)values);
        if (JS_IsException(result)) { complain(scripts); result = JS_UNDEFINED; }
        leave(scripts);
    }
    for (int index = 0; index < count; index++) JS_FreeValue(scripts->context, values[index]);
    return result;
}

static int callForTruth(Scripts *scripts, JSValueConst function, int count, JSValue *values) {
    JSValue result = call(scripts, function, count, values);
    int isTrue = JS_IsUndefined(result) || JS_ToBool(scripts->context, result) != 0;
    JS_FreeValue(scripts->context, result);
    return isTrue;
}

// Tells Page.js what has changed, if anybody watches.
static void tellWatcher(Scripts *scripts, const char *kind, Node *target, Node *node, int isAdded, Node *previous, Node *next, const char *name, const char *old) {
    if (!scripts->isWatched || scripts->isStopped) return;
    JSContext *context = scripts->context;
    JSValue values[] = { JS_NewString(context, kind), objectFor(scripts, target), objectFor(scripts, node), JS_NewBool(context, isAdded), objectFor(scripts, previous), objectFor(scripts, next),
                         name ? JS_NewString(context, name) : JS_NULL, old ? JS_NewString(context, old) : JS_NULL };
    JSValue result = JS_Call(context, scripts->watcher, JS_UNDEFINED, 8, (JSValueConst *)values);
    if (JS_IsException(result)) complain(scripts);
    JS_FreeValue(context, result);
    for (int index = 0; index < 8; index++) JS_FreeValue(context, values[index]);
}

static void nameModule(JSContext *context, JSValueConst module, const char *address) {
    JSValue meta = JS_GetImportMeta(context, JS_VALUE_GET_PTR(module));
    JS_DefinePropertyValueStr(context, meta, "url", JS_NewString(context, address), JS_PROP_C_W_E);
    JS_FreeValue(context, meta);
}

static uint64_t bytecodeMaker(void);
static int readsModules(void);

// As JS_Eval with JS_EVAL_FLAG_COMPILE_ONLY; a file's script may be there from the last visit.
static JSValue compiled(Scripts *scripts, JSContext *context, const char *text, size_t length, const char *name, int isModule, int isFile) {
    ScriptHost host = scripts->host;
    if (!isFile || (isModule && !readsModules())) host.keptKey = NULL;
    return compiledScript(context, &host, host.keptKey ? bytecodeMaker() : 0, text, length, name, isModule);
}

static void runText(Scripts *scripts, Entry *entry, const char *text, size_t length) {
    Node *before = scripts->running;
    JSContext *context = scripts->context;
    if (scripts->isStopped) return;
    enter(scripts);
    scripts->running = entry->isModule ? NULL : entry->node;
    JSValue result = compiled(scripts, context, text, length, entry->name, entry->isModule, entry->file != NULL);
    if (!JS_IsException(result)) { if (entry->isModule) nameModule(context, result, entry->name); result = JS_EvalFunction(context, result); }
    if (JS_IsException(result)) complain(scripts);
    JS_FreeValue(context, result);
    scripts->running = before;
    leave(scripts);
}

static void tellNode(Scripts *scripts, Node *node, const char *kind) { static const ScriptEvent nothing; tellScripts(scripts, node, kind, &nothing); }

// Puts what document.write was given behind the script that wrote it.
static void placeWritten(Scripts *scripts, Entry *entry) {
    if (!scripts->written.length) return;
    Buffer text = scripts->written;
    memset(&scripts->written, 0, sizeof scripts->written);
    Document *document = scripts->document;
    Node *part = readPart(document, text.bytes, text.length, 0), *place = entry->node, *parent = place && place->parent ? place->parent : isInDocument(document, document->body) ? document->body : document->root;
    freeBuffer(&text);
    for (Node *node = part; node; node = nodeAfter(node, part)) node->isSpent = 0;      // scripts in it do run
    if (parent == document->head) { // only what belongs there stays
        Node *seen = part->first;
        while (seen && (isEmptyNode(seen) || isAmong(seen->name, "script style link meta title base noscript"))) seen = seen->next;
        for (Node *next; seen; seen = next) { next = seen->next; insertNode(document, document->body, seen, document->body->first == seen ? seen->next : document->body->first); }
    }
    Node *before = place && place->parent ? place->next : NULL;
    while (part->first) insertNode(document, parent, part->first, before);
    if (++scripts->writeDepth < NESTED_WRITES) collectScripts(scripts);
    scripts->writeDepth--;
}

static void runEntry(Scripts *scripts, Entry *entry) {
    entry->isDone = 1;
    if (entry->file && entry->file->state == FileFailed) { tellNode(scripts, entry->node, "error"); return; }
    runText(scripts, entry, entry->file ? entry->file->text : entry->text, entry->file ? entry->file->length : strlen(entry->text));
    placeWritten(scripts, entry);
    if (entry->file) tellNode(scripts, entry->node, "load");
}

static ScriptFile *fileAt(Scripts *scripts, const char *address) {
    ScriptFile **place = &scripts->files;
    for (; *place; place = &(*place)->next) if (strcmp((*place)->address, address) == 0) return *place;
    *place = takeFromPool(&scripts->document->pool, sizeof **place);
    (*place)->address = copyToPool(&scripts->document->pool, address, strlen(address));
    return *place;
}

// A file whose address has all of it in itself: data:text/javascript,... or ;base64,...
static void fillFromAddress(ScriptFile *file) {
    Buffer text = { 0 };
    decodeInside(file->address, &text);
    file->text = text.bytes;
    file->length = text.length;
    file->state = text.bytes ? FileHere : FileFailed;
}

static int mayRunFrom(const char *pageAddress, const char *address) {
    if (strncmp(address, "https://", 8) == 0) return 1;
    if (strncmp(address, "http://", 7) == 0) return strncmp(pageAddress, "https:", 6) != 0;    // what came safely runs nothing that did not
    return strncmp(address, "file:", 5) == 0 && strncmp(pageAddress, "file:", 5) == 0;
}
static int isWebAddress(const Scripts *scripts, const char *address) { return mayRunFrom(scripts->address, address); }

// Whether an element is a script this can run: 1, or a module: 2, or a map for modules: 3.
static int kindOfScript(const Node *node) {
    const char *type = attributeOf(node, "type"), *language = attributeOf(node, "language");
    char small[64];
    if (strcmp(node->name, "script") != 0) return 0;
    if (!type || !*type) return attributeOf(node, "nomodule") ? 0 : language && *language && strncmp(language, "avaScript", 9) != 0 && !strstr(language, "avascript") && !strstr(language, "avaScript") ? 0 : 1;
    smallText(small, sizeof small, type);
    small[strcspn(small, "; ")] = 0;
    if (strcmp(small, "module") == 0) return 2;
    if (strcmp(small, "importmap") == 0) return 3;
    return isAmong(small, "text/javascript application/javascript application/x-javascript text/ecmascript application/ecmascript text/jscript text/x-javascript text/livescript") && !attributeOf(node, "nomodule");
}

int earlyScript(const Document *document, const char *pageAddress, const Node *node, char *address, size_t capacity) {
    const char *source = attributeOf(node, "src");
    if (strcmp(node->name, "link") == 0) {
        const char *relation = attributeOf(node, "rel"), *what = attributeOf(node, "as");
        if (!relation || !(isSameWord(relation, "modulepreload") || (isSameWord(relation, "preload") && what && isSameWord(what, "script")))) return 0;
        source = attributeOf(node, "href");
    } else if (kindOfScript(node) != 1 && kindOfScript(node) != 2) return 0;
    for (const Node *around = node->parent; around; around = around->parent) if (isAmong(around->name, "template noscript")) return 0;
    return source && strncmp(source, "data:", 5) != 0 && resolveAddress(document->address ? document->address : pageAddress, source, address, capacity) && mayRunFrom(pageAddress, address);
}

static char *textInside(const Node *node) {
    Buffer text = { 0 };
    addToBuffer(&text, "", 0);
    for (const Node *part = node->first; part; part = part->next) if (part->text) addToBuffer(&text, part->text, strlen(part->text));
    return text.bytes;
}

static void readImportMap(Scripts *scripts, const char *text) {
    JSValue map = JS_ParseJSON(scripts->context, text, strlen(text), "importmap");
    if (JS_IsException(map)) { complain(scripts); return; }
    JS_FreeValue(scripts->context, scripts->importMap);
    scripts->importMap = JS_GetPropertyStr(scripts->context, map, "imports");
    JS_FreeValue(scripts->context, map);
}

// Finds the scripts in the page that nobody has looked at yet. Those that other scripts have put
// in and are all there run at once, as they expect.
static void collectScripts(Scripts *scripts) {
    Document *document = scripts->document;
    int isFirst = !scripts->entries && !scripts->depth, runsNow = scripts->depth > 0 && !scripts->writeDepth;
    document->hasNewScripts = 0;
    Entry **end = &scripts->entries;
    if (scripts->writeDepth) while (*end && (*end)->isDone) end = &(*end)->next; else while (*end) end = &(*end)->next;   // what is written comes before what follows it
    for (Node *node = document->root, *next; node; node = next) {
        next = nodeAfter(node, document->root);
        if (node->isSpent || strcmp(node->name, "script") != 0) continue;
        const Node *around = node->parent;
        while (around && !isAmong(around->name, "template noscript")) around = around->parent;
        int kind = around ? 0 : kindOfScript(node);
        const char *source = attributeOf(node, "src");
        if (!source && !node->first && !isFirst) continue;      // it may still get its text
        node->isSpent = 1;
        char *text = source ? NULL : textInside(node);
        if (kind == 3) { if (text) readImportMap(scripts, text); }
        else if (kind) {
            char address[ADDRESS_LIMIT];
            Entry *entry = takeFromPool(&document->pool, sizeof *entry);
            int isInside = source && strncmp(source, "data:", 5) == 0;
            int isResolved = source && !isInside && resolveAddress(document->address ? document->address : scripts->address, source, address, sizeof address) && isWebAddress(scripts, address);
            entry->node = node;
            entry->name = scripts->address;
            entry->isModule = kind == 2;
            entry->isAsync = attributeOf(node, "async") || (source && !isFirst && !scripts->writeDepth);
            entry->isLate = !entry->isAsync && (entry->isModule || (source && attributeOf(node, "defer")));
            entry->next = *end;
            if (source) {
                if (isInside) { entry->file = fileAt(scripts, source); entry->name = "data:"; if (entry->file->state != FileHere) fillFromAddress(entry->file); }
                else if (isResolved) { entry->file = fileAt(scripts, address); entry->name = entry->file->address; }
                else { entry->isDone = 1; }
            } else entry->text = copyToPool(&document->pool, text, strlen(text));
            *end = entry;
            end = &entry->next;
            if (!source && runsNow && !entry->isModule) runEntry(scripts, entry);
        }
        free(text);
    }
}

// Shows the page after changes, for a script that asks where something is.
static const Page *laidOutPage(Scripts *scripts) {
    scripts->page = scripts->host.layOutIn ? scripts->host.layOutIn(scripts->document) : scripts->host.layOut();
    return scripts->page;
}

static void viewOf(Scripts *scripts, double *width, double *height, double *scroll, int *scale) {
    if (scripts->host.viewIn) scripts->host.viewIn(scripts->document, width, height, scroll, scale);
    else scripts->host.view(width, height, scroll, scale);
}

// MARK: - Lists that change with the page

enum ListKind { ListChildren, ListNodes, ListTags, ListClasses, ListFixed };
typedef struct {
    enum ListKind kind;
    Node *root, **nodes;
    const char *name;               // of the elements, or classes with spaces between them
    int count, isMade;
    unsigned version;
} List;

static void addToList(List *list, Node *node) { list->nodes = growList(list->nodes, list->count, sizeof *list->nodes); list->nodes[list->count++] = node; }

static int hasClasses(const Node *node, const char *names) {
    const char *value = attributeOf(node, "class");
    char name[256];
    for (const char *from = names; value;) {
        while (isBlank(*from)) from++;
        if (!*from) return 1;
        size_t length = strcspn(from, " \t\n\f\r");
        if (length >= sizeof name) return 0;
        memcpy(name, from, length);
        name[length] = 0;
        int found = 0;
        for (int index = 0; index < node->classCount && !found; index++) found = strcmp(node->classes[index], name) == 0;
        if (!found) return 0;
        from += length;
    }
    return 0;
}

static void fillList(Scripts *scripts, List *list) {
    if (list->kind == ListFixed || (list->isMade && list->version == scripts->document->version)) return;
    list->isMade = 1;
    list->version = scripts->document->version;
    list->count = 0;
    Node *root = list->root;
    if (list->kind == ListChildren || list->kind == ListNodes) {
        if (root == scripts->top) { addToList(list, scripts->document->root); return; }
        for (Node *child = isClosed(root) ? NULL : root->first; child; child = child->next) if (list->kind == ListNodes || isElement(child)) addToList(list, child);
        return;
    }
    int isAll = list->kind == ListTags && strcmp(list->name, "*") == 0;
    for (Node *node = firstUnder(scripts, root); node; node = nextUnder(scripts, root, node)) if (isElement(node) && (list->kind == ListTags ? isAll || strcmp(node->name, list->name) == 0 : hasClasses(node, list->name))) addToList(list, node);
}

static JSValue makeList(Scripts *scripts, enum ListKind kind, Node *root, const char *name, List **made) {
    JSValue object = JS_NewObjectProtoClass(scripts->context, scripts->listKinds[kind == ListNodes || kind == ListFixed], scripts->listClass);
    List *list = calloc(1, sizeof *list);
    if (JS_IsException(object) || !list) { free(list); JS_FreeValue(scripts->context, object); return JS_ThrowOutOfMemory(scripts->context); }
    *list = (List){ .kind = kind, .root = root, .name = name ? copyToPool(&scripts->document->pool, name, strlen(name)) : NULL };
    JS_SetOpaque(object, list);
    if (made) *made = list;
    return object;
}

static void endList(JSRuntime *runtime, JSValueConst value) {
    JSClassID kind;
    List *list = JS_GetAnyOpaque(value, &kind);
    if (list) free(list->nodes);
    free(list);
}

// The number a property's name is, or -1.
static long numberOf(JSContext *context, JSAtom name) {
    long number = -1;
    const char *text = JS_AtomToCString(context, name);
    if (!text) { JS_FreeValue(context, JS_GetException(context)); return -1; }
    if (isdigit((unsigned char)*text) && strlen(text) < 9 && (*text != '0' || !text[1])) { char *end; number = strtol(text, &end, 10); if (*end) number = -1; }
    JS_FreeCString(context, text);
    return number;
}

static int listProperty(JSContext *context, JSPropertyDescriptor *found, JSValueConst object, JSAtom name) {
    Scripts *scripts = scriptsOf(context);
    List *list = JS_GetOpaque(object, scripts->listClass);
    if (!list) return 0;
    JSValue key = JS_AtomToValue(context, name);
    int isSymbol = JS_IsSymbol(key);
    JS_FreeValue(context, key);
    long number = isSymbol ? -1 : numberOf(context, name);
    if (number < 0) return 0;
    fillList(scripts, list);
    if (number >= list->count) return 0;
    if (found) *found = (JSPropertyDescriptor){ .flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE, .value = objectFor(scripts, list->nodes[number]), .getter = JS_UNDEFINED, .setter = JS_UNDEFINED };
    return 1;
}

static int listNames(JSContext *context, JSPropertyEnum **names, uint32_t *count, JSValueConst object) {
    Scripts *scripts = scriptsOf(context);
    List *list = JS_GetOpaque(object, scripts->listClass);
    *names = NULL;
    *count = 0;
    if (!list) return 0;
    fillList(scripts, list);
    *names = js_malloc(context, sizeof **names * (size_t)(list->count ? list->count : 1));
    if (!*names) return -1;
    for (int index = 0; index < list->count; index++) (*names)[index] = (JSPropertyEnum){ .atom = JS_NewAtomUInt32(context, (uint32_t)index), .is_enumerable = 1 };
    *count = (uint32_t)list->count;
    return 0;
}

static JSValue listLength(JSContext *context, JSValueConst this) {
    Scripts *scripts = scriptsOf(context);
    List *list = JS_GetOpaque(this, scripts->listClass);
    if (!list) return JS_UNDEFINED;
    fillList(scripts, list);
    return JS_NewInt32(context, list->count);
}

// MARK: - What every node has

enum { WantParent, WantFirst, WantLast, WantNext, WantPrevious, WantParentElement };
static JSValue neighbour(JSContext *context, JSValueConst this, int which) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, this), *found = NULL;
    if (!node) return JS_EXCEPTION;
    if (node == scripts->top) return which == WantFirst || which == WantLast ? objectFor(scripts, scripts->document->root) : JS_NULL;
    switch (which) {
    case WantParent: found = parentOf(scripts, node); break;
    case WantParentElement: found = node->parent && isElement(node->parent) ? node->parent : NULL; break;
    case WantFirst: found = isClosed(node) ? NULL : node->first; break;
    case WantLast: found = isClosed(node) ? NULL : node->last; break;
    case WantNext: found = node->next; break;
    default: found = node->previous; break;
    }
    return objectFor(scripts, found);
}

static JSValue nodeType(JSContext *context, JSValueConst this) {
    Node *node = nodeIn(context, this);
    return node ? JS_NewInt32(context, node->comment ? 8 : node->kind == NodeText ? 3 : node == scriptsOf(context)->top ? 9 : node->name[0] == '#' ? 11 : 1) : JS_UNDEFINED;
}

static JSValue tagName(JSContext *context, const Node *node) {
    char name[64];
    if (node->isSvg) return JS_NewString(context, node->name);
    size_t length = 0;
    for (; node->name[length] && length + 1 < sizeof name; length++) name[length] = (char)toupper((unsigned char)node->name[length]);
    return JS_NewStringLen(context, name, length);
}
static JSValue nodeName(JSContext *context, JSValueConst this) {
    Node *node = nodeIn(context, this);
    if (!node) return JS_UNDEFINED;
    return node->kind == NodeText ? JS_NewString(context, node->comment ? "#comment" : "#text") : node->name[0] == '#' ? JS_NewString(context, node->name) : tagName(context, node);
}

static JSValue nodeValue(JSContext *context, JSValueConst this) {
    Node *node = nodeIn(context, this);
    return node && node->kind == NodeText ? JS_NewString(context, node->comment ? node->comment : node->text) : JS_NULL;
}
static JSValue setNodeValue(JSContext *context, JSValueConst this, JSValueConst value) {
    Scripts *scripts = scriptsOf(context);
    Node *node = nodeIn(context, this);
    if (!node || node->kind != NodeText) return JS_UNDEFINED;
    const char *text = JS_IsNull(value) ? NULL : textOf(context, value), *old = node->comment ? node->comment : node->text;
    if (!text && !JS_IsNull(value)) return JS_EXCEPTION;
    if (strcmp(old, text ? text : "") != 0) {
        changeText(scripts->document, node, text ? text : "", text ? strlen(text) : 0);
        tellWatcher(scripts, "characterData", node, NULL, 0, NULL, NULL, NULL, old);
    }
    if (text) JS_FreeCString(context, text);
    return JS_UNDEFINED;
}

static JSValue textContent(JSContext *context, JSValueConst this) {
    Node *node = nodeIn(context, this);
    if (!node || node == scriptsOf(context)->top) return JS_NULL;
    if (node->kind == NodeText) return JS_NewString(context, node->comment ? node->comment : node->text);
    if (isClosed(node)) return JS_NewString(context, "");
    if (node->first && !node->first->next && node->first->kind == NodeText) return JS_NewString(context, node->first->text);
    Buffer text = { 0 };
    for (const Node *part = node; (part = nodeAfter(part, node));) if (part->text && !isClosed(part->parent)) addToBuffer(&text, part->text, strlen(part->text));
    return bufferToText(context, &text);
}

static void takeOut(Scripts *scripts, Node *node) {
    Node *parent = node->parent, *previous = node->previous, *next = node->next;
    if (!parent) return;
    removeNode(scripts->document, node);
    tellWatcher(scripts, "childList", parent, node, 0, previous, next, NULL, NULL);
}

static void putIn(Scripts *scripts, Node *parent, Node *node, Node *before) {
    if (before == node) before = node->next;                     // it stays where it is
    if (node->parent) takeOut(scripts, node);
    if (before && before->parent != parent) before = NULL;      // who watched has moved it
    insertNode(scripts->document, parent, node, before);
    tellWatcher(scripts, "childList", parent, node, 1, node->previous, node->next, NULL, NULL);
}

static JSValue setTextContent(JSContext *context, JSValueConst this, JSValueConst value) {
    Scripts *scripts = scriptsOf(context);
    Node *node = nodeIn(context, this);
    if (!node || node == scripts->top) return JS_UNDEFINED;
    if (node->kind == NodeText) return setNodeValue(context, this, value);
    const char *text = JS_IsNull(value) || JS_IsUndefined(value) ? NULL : textOf(context, value);
    if (!text && !JS_IsNull(value) && !JS_IsUndefined(value)) return JS_EXCEPTION;
    while (node->first) takeOut(scripts, node->first);
    if (text && *text) putIn(scripts, node, makeText(scripts->document, text), NULL);
    if (text) JS_FreeCString(context, text);
    if (scripts->document->hasNewScripts) collectScripts(scripts);
    return JS_UNDEFINED;
}

static JSValue childNodes(JSContext *context, JSValueConst this, int kind) {
    Node *node = neededNode(context, this);
    return node ? makeList(scriptsOf(context), (enum ListKind)kind, node, NULL, NULL) : JS_EXCEPTION;
}
static JSValue isConnected(JSContext *context, JSValueConst this) {
    Scripts *scripts = scriptsOf(context);
    Node *node = nodeIn(context, this);
    return JS_NewBool(context, node && (node == scripts->top || isInDocument(scripts->document, node)));
}
static JSValue contains(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Scripts *scripts = scriptsOf(context);
    Node *node = nodeIn(context, this), *other = count ? nodeIn(context, values[0]) : NULL;
    if (node == scripts->top) return JS_NewBool(context, other && (other == scripts->top || isInDocument(scripts->document, other)));
    while (other && other != node) other = other->parent;
    return JS_NewBool(context, node && other);
}
static JSValue hasChildNodes(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Node *node = nodeIn(context, this);
    return JS_NewBool(context, node && ((node->first && !isClosed(node)) || node == scriptsOf(context)->top));
}

static JSValue insertBefore(JSContext *context, JSValueConst this, int count, JSValueConst *values, int hasPlace) {
    Scripts *scripts = scriptsOf(context);
    Node *parent = neededNode(context, this), *node = parent && count ? neededNode(context, values[0]) : NULL, *before = NULL;
    if (!parent) return JS_EXCEPTION;
    if (!node) return JS_HasException(context) ? JS_EXCEPTION : JS_ThrowTypeError(context, "It needs a node");
    if (hasPlace && count > 1 && !JS_IsNull(values[1]) && !JS_IsUndefined(values[1])) {
        before = neededNode(context, values[1]);
        if (!before) return JS_EXCEPTION;
        if (before->parent != parent) return JS_ThrowDOMException(context, "NotFoundError", "The node it should be put before is not in there");
    }
    if (parent == scripts->top || parent->kind != NodeElement) return JS_ThrowDOMException(context, "HierarchyRequestError", "Nothing can be put in there");
    for (Node *around = parent; around; around = around->parent) if (around == node) return JS_ThrowDOMException(context, "HierarchyRequestError", "A node cannot be put into itself");
    if (node == scripts->document->root || node == scripts->top) return JS_ThrowDOMException(context, "HierarchyRequestError", "The document cannot be put anywhere");
    if (parent->contents) { parent = parent->contents; }
    if (strcmp(node->name, "#document-fragment") == 0) { while (node->first) putIn(scripts, parent, node->first, before); }
    else putIn(scripts, parent, node, before);
    if (scripts->document->hasNewScripts) collectScripts(scripts);
    return JS_DupValue(context, values[0]);
}

static void closeVideo(Scripts *scripts, Node *node) {
    // Every wrapped video may be closed, including one whose Open failed. Close is idempotent.
    if (scripts->host.video) {
        ScriptVideoState state = { 0 };
        scripts->host.video(scripts->document, node, ScriptVideoClose, NULL, 0, &state);
    }
}

// Operation zero asks only whether a host exists, not which codecs it can read.
static JSValue videoFor(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Scripts *scripts = scriptsOf(context);
    int operation = 0;
    if (count < 2 || JS_ToInt32(context, &operation, values[1])) return JS_NULL;
    Node *node = nodeIn(context, values[0]);
    if (!node || node->kind != NodeElement || strcmp(node->name, "video") != 0) return JS_NULL;
    if (!operation) return JS_NewBool(context, scripts->host.video != NULL);
    if (!scripts->host.video || operation < ScriptVideoOpen || operation > ScriptVideoFinish) return JS_NULL;
    if (operation == ScriptVideoClose) { closeVideo(scripts, node); return JS_UNDEFINED; }
    size_t length = 0;
    const uint8_t *bytes = NULL;
    if (operation == ScriptVideoOpen || operation == ScriptVideoOpenStream) closeVideo(scripts, node);
    if (operation == ScriptVideoOpen || operation == ScriptVideoAppend) {
        bytes = count > 2 ? bytesOfValue(context, values[2], &length) : NULL;
        if (!bytes || !length || length > (256u << 20)) return JS_NULL;
    }
    ScriptVideoState state = { .duration = NAN, .gain = NAN, .paused = 1 };
    if (count > 3 && !JS_IsUndefined(values[3])) {
        if (JS_ToFloat64(context, &state.gain, values[3])) return JS_EXCEPTION;
        if (!isfinite(state.gain) || state.gain < 0 || state.gain > 1) return JS_NULL;
    }
    if (!scripts->host.video(scripts->document, node, operation, bytes, length, &state) || state.consumed > length) {
        closeVideo(scripts, node);
        return JS_NULL;
    }
    JSValue list[] = { JS_NewNumber(context, state.position), JS_NewNumber(context, state.duration),
        JS_NewUint32(context, state.width), JS_NewUint32(context, state.height), JS_NewInt32(context, state.ready),
        JS_NewBool(context, state.paused), JS_NewBool(context, state.ended), JS_NewInt32(context, state.error),
        JS_NewNumber(context, (double)state.consumed), JS_NewNumber(context, (double)state.inputPending) };
    return JS_NewArrayFrom(context, sizeof list / sizeof *list, list);
}

static JSValue removeChild(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Scripts *scripts = scriptsOf(context);
    Node *parent = neededNode(context, this), *node = parent && count ? nodeIn(context, values[0]) : NULL;
    if (!parent) return JS_EXCEPTION;
    if (!node) return JS_ThrowTypeError(context, "It needs a node");
    if (node->parent != parent) return JS_ThrowDOMException(context, "NotFoundError", "The node is not in there");
    takeOut(scripts, node);
    return JS_DupValue(context, values[0]);
}

static JSValue cloneNode(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, this);
    if (!node) return JS_EXCEPTION;
    Node *copy = copyNode(scripts->document, node, count && JS_ToBool(context, values[0]) > 0);
    if (node->control) { Control *control = controlOf(scripts->document, copy); if (control) { setControlValue(control, node->control->value.bytes); control->isOn = node->control->isOn; } }
    return objectFor(scripts, copy);
}

static const JSCFunctionListEntry nodeMembers[] = {
    JS_CGETSET_MAGIC_DEF("parentNode", neighbour, NULL, WantParent), JS_CGETSET_MAGIC_DEF("parentElement", neighbour, NULL, WantParentElement), JS_CGETSET_MAGIC_DEF("firstChild", neighbour, NULL, WantFirst),
    JS_CGETSET_MAGIC_DEF("lastChild", neighbour, NULL, WantLast), JS_CGETSET_MAGIC_DEF("nextSibling", neighbour, NULL, WantNext), JS_CGETSET_MAGIC_DEF("previousSibling", neighbour, NULL, WantPrevious),
    JS_CGETSET_DEF("nodeType", nodeType, NULL), JS_CGETSET_DEF("nodeName", nodeName, NULL), JS_CGETSET_DEF("nodeValue", nodeValue, setNodeValue), JS_CGETSET_DEF("data", nodeValue, setNodeValue),
    JS_CGETSET_DEF("textContent", textContent, setTextContent), JS_CGETSET_MAGIC_DEF("childNodes", childNodes, NULL, ListNodes), JS_CGETSET_DEF("isConnected", isConnected, NULL),
    JS_CFUNC_DEF("contains", 1, contains), JS_CFUNC_DEF("hasChildNodes", 0, hasChildNodes), JS_CFUNC_MAGIC_DEF("appendChild", 1, insertBefore, 0), JS_CFUNC_MAGIC_DEF("insertBefore", 2, insertBefore, 1),
    JS_CFUNC_DEF("removeChild", 1, removeChild), JS_CFUNC_DEF("cloneNode", 1, cloneNode)
};

// MARK: - What elements have

static JSValue elementName(JSContext *context, JSValueConst this, int isSmall) {
    Node *node = nodeIn(context, this);
    return node ? isSmall ? JS_NewString(context, node->name) : tagName(context, node) : JS_UNDEFINED;
}

static JSValue plainAttribute(JSContext *context, JSValueConst this, int isClass) {
    Node *node = nodeIn(context, this);
    const char *value = node ? attributeOf(node, isClass ? "class" : "id") : NULL;
    return JS_NewString(context, value ? value : "");
}

static JSValue putAttribute(JSContext *context, Node *node, const char *name, JSValueConst value) {
    Scripts *scripts = scriptsOf(context);
    const char *text = JS_IsUninitialized(value) ? NULL : textOf(context, value), *old = attributeOf(node, name);
    if (!text && !JS_IsUninitialized(value)) return JS_EXCEPTION;
    int isScript = strcmp(node->name, "script") == 0;
    if (text || old) {
        changeAttribute(scripts->document, node, name, text);
        // A picture is fetched before it is in the page, too.
        if (text && isAmong(name, "src srcset") && strcmp(node->name, "img") == 0) imageOf(scripts->document, node);
        if (text && strcmp(name, "src") == 0 && isScript && !node->isSpent && isInDocument(scripts->document, node)) collectScripts(scripts);
        tellWatcher(scripts, "attributes", node, NULL, 0, NULL, NULL, name, old);
    }
    if (text) JS_FreeCString(context, text);
    return JS_UNDEFINED;
}
static JSValue setPlainAttribute(JSContext *context, JSValueConst this, JSValueConst value, int isClass) {
    Node *node = neededNode(context, this);
    return node ? putAttribute(context, node, isClass ? "class" : "id", value) : JS_EXCEPTION;
}

enum { AttributeGet, AttributeHas, AttributeSet, AttributeRemove };
static JSValue useAttribute(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Node *node = neededNode(context, this);
    const char *name = node ? textOf(context, values[0]) : NULL, *value;
    char small[128];
    JSValue result = JS_UNDEFINED;
    if (!name) return JS_EXCEPTION;
    if (node->isSvg) { strncpy(small, name, sizeof small - 1); small[sizeof small - 1] = 0; } else smallText(small, sizeof small, name);
    JS_FreeCString(context, name);
    if (what == AttributeGet) { value = attributeOf(node, small); return value ? JS_NewString(context, value) : JS_NULL; }
    if (what == AttributeHas) return JS_NewBool(context, attributeOf(node, small) != NULL);
    if (!small[0] || strpbrk(small, " \t\n\f\r/>=")) return what == AttributeRemove ? JS_UNDEFINED : JS_ThrowDOMException(context, "InvalidCharacterError", "An attribute cannot be called that");
    result = putAttribute(context, node, small, what == AttributeSet ? (count > 1 ? values[1] : JS_UNDEFINED) : JS_UNINITIALIZED);
    return result;
}

static JSValue attributeNames(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Node *node = neededNode(context, this);
    if (!node) return JS_EXCEPTION;
    JSValue list = JS_NewArray(context);
    uint32_t all = 0, index = 0;
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) all++;
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) JS_SetPropertyUint32(context, list, all - ++index, JS_NewString(context, attribute->name));
    return list;
}

enum { WantFirstElement, WantLastElement, WantNextElement, WantPreviousElement, WantElementCount };
static JSValue elementBeside(JSContext *context, JSValueConst this, int which) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, this);
    int count = 0;
    if (!node) return JS_EXCEPTION;
    if (node == scripts->top) return which == WantElementCount ? JS_NewInt32(context, 1) : objectFor(scripts, scripts->document->root);
    if (which == WantElementCount) { for (Node *child = node->first; child; child = child->next) count += isElement(child); return JS_NewInt32(context, count); }
    Node *found = which == WantFirstElement ? node->first : which == WantLastElement ? node->last : which == WantNextElement ? node->next : node->previous;
    while (found && !isElement(found)) found = which == WantFirstElement || which == WantNextElement ? found->next : found->previous;
    return objectFor(scripts, found);
}

enum { QueryFirst, QueryAll, QueryMatches, QueryClosest };
static JSValue useQuery(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Scripts *scripts = scriptsOf(context);
    Node *root = neededNode(context, this), *found = NULL;
    const char *text = root ? textOf(context, values[0]) : NULL;
    if (!text) return JS_EXCEPTION;
    // Most ask for one id.
    if (what == QueryFirst && text[0] == '#' && root == scripts->top && !text[strcspn(text, " .:[>+~,\\\t\n")]) { found = nodeWithIdentity(scripts->document, text + 1); if (found && !found->identity) found = NULL; JS_FreeCString(context, text); return objectFor(scripts, found); }
    Query *query = readQuery(scripts->document, text);
    if (!query) { JSValue problem = JS_ThrowDOMException(context, "SyntaxError", "'%s' is not a selector", text); JS_FreeCString(context, text); return problem; }
    JS_FreeCString(context, text);
    JSValue result = JS_NULL;
    if (what == QueryMatches) result = JS_NewBool(context, answersQuery(root, query, root));
    else if (what == QueryClosest) {
        for (found = root; found && !answersQuery(found, query, root);) found = found->parent;
        result = objectFor(scripts, found);
    } else {
        List *list = NULL;
        const Node *scope = root == scripts->top ? NULL : root;
        if (what == QueryAll) result = makeList(scripts, ListFixed, NULL, NULL, &list);
        for (Node *node = firstUnder(scripts, root); node; node = nextUnder(scripts, root, node)) {
            if (!isElement(node) || !answersQuery(node, query, scope)) continue;
            if (what == QueryFirst) { result = objectFor(scripts, node); break; }
            if (list) addToList(list, node);
        }
    }
    freeQuery(query);
    return result;
}

static JSValue elementsNamed(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) {
    Node *root = neededNode(context, this);
    const char *text = root ? textOf(context, values[0]) : NULL;
    char small[128];
    if (!text) return JS_EXCEPTION;
    if (kind == ListTags && root->isSvg) { strncpy(small, text, sizeof small - 1); small[sizeof small - 1] = 0; } else if (kind == ListTags) smallText(small, sizeof small, text);
    JSValue list = makeList(scriptsOf(context), (enum ListKind)kind, root, kind == ListTags ? small : text, NULL);
    JS_FreeCString(context, text);
    return list;
}

static JSValue innerHtml(JSContext *context, JSValueConst this) {
    Node *node = neededNode(context, this);
    Buffer text = { 0 };
    if (!node) return JS_EXCEPTION;
    if (node == scriptsOf(context)->top) return JS_UNDEFINED;
    writeHtml(node, 1, &text);
    return bufferToText(context, &text);
}
static JSValue setInnerHtml(JSContext *context, JSValueConst this, JSValueConst value) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, this);
    size_t length;
    const char *text = !node ? NULL : JS_IsNull(value) ? (length = 0, JS_ToCStringLen(context, &length, scripts->empty)) : JS_ToCStringLen(context, &length, value);
    if (!text) return JS_EXCEPTION;
    while (node->first) takeOut(scripts, node->first);
    if (isAmong(node->name, "script style textarea title")) { if (length) putIn(scripts, node, makeText(scripts->document, text), NULL); }
    else { Node *part = readPart(scripts->document, text, length, node->isSvg && strcmp(node->name, "foreignObject") != 0); while (part->first) putIn(scripts, node, part->first, NULL); }
    JS_FreeCString(context, text);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry elementMembers[] = {
    JS_CGETSET_MAGIC_DEF("tagName", elementName, NULL, 0), JS_CGETSET_MAGIC_DEF("localName", elementName, NULL, 1), JS_CGETSET_MAGIC_DEF("id", plainAttribute, setPlainAttribute, 0), JS_CGETSET_MAGIC_DEF("className", plainAttribute, setPlainAttribute, 1),
    JS_CFUNC_MAGIC_DEF("getAttribute", 1, useAttribute, AttributeGet), JS_CFUNC_MAGIC_DEF("hasAttribute", 1, useAttribute, AttributeHas), JS_CFUNC_MAGIC_DEF("setAttribute", 2, useAttribute, AttributeSet), JS_CFUNC_MAGIC_DEF("removeAttribute", 1, useAttribute, AttributeRemove),
    JS_CFUNC_DEF("getAttributeNames", 0, attributeNames), JS_CGETSET_MAGIC_DEF("children", childNodes, NULL, ListChildren), JS_CGETSET_MAGIC_DEF("firstElementChild", elementBeside, NULL, WantFirstElement), JS_CGETSET_MAGIC_DEF("lastElementChild", elementBeside, NULL, WantLastElement),
    JS_CGETSET_MAGIC_DEF("nextElementSibling", elementBeside, NULL, WantNextElement), JS_CGETSET_MAGIC_DEF("previousElementSibling", elementBeside, NULL, WantPreviousElement), JS_CGETSET_MAGIC_DEF("childElementCount", elementBeside, NULL, WantElementCount),
    JS_CFUNC_MAGIC_DEF("querySelector", 1, useQuery, QueryFirst), JS_CFUNC_MAGIC_DEF("querySelectorAll", 1, useQuery, QueryAll), JS_CFUNC_MAGIC_DEF("matches", 1, useQuery, QueryMatches), JS_CFUNC_MAGIC_DEF("closest", 1, useQuery, QueryClosest),
    JS_CFUNC_MAGIC_DEF("getElementsByTagName", 1, elementsNamed, ListTags), JS_CFUNC_MAGIC_DEF("getElementsByClassName", 1, elementsNamed, ListClasses), JS_CGETSET_DEF("innerHTML", innerHtml, setInnerHtml)
};
static const JSCFunctionListEntry listMembers[] = { JS_CGETSET_DEF("length", listLength, NULL) };
#define ASK(name) static JSValue name(JSContext *context, JSValueConst this, int count, JSValueConst *values)

static Scripts *rootScripts(Scripts *scripts) { while (scripts->parent) scripts = scripts->parent; return scripts; }
static Scripts *windowScripts(Scripts *scripts, uint32_t identity) {
    if (!identity) return scripts;
    Scripts *root = rootScripts(scripts);
    for (Scripts *one = root; one;) {
        if (one->windowID == identity) return one;
        if (one->children) { one = one->children; continue; }
        while (one != root && !one->next) one = one->parent;
        one = one == root ? NULL : one->next;
    }
    return NULL;
}
ASK(windowInfo) {
    uint32_t identity;
    if (JS_ToUint32(context, &identity, values[0]) < 0) return JS_EXCEPTION;
    Scripts *one = windowScripts(scriptsOf(context), identity);
    if (!one || one->isEnding) return JS_NULL;
    int children = 0;
    for (Scripts *child = one->children; child; child = child->next) children++;
    JSValue parts[] = { JS_NewUint32(context, one->windowID), JS_NewUint32(context, one->parent ? one->parent->windowID : one->windowID), JS_NewUint32(context, rootScripts(one)->windowID), JS_NewInt32(context, children), JS_NewString(context, one->address) };
    return JS_NewArrayFrom(context, 5, parts);
}
ASK(leadWindow) {
    uint32_t identity;
    if (JS_ToUint32(context, &identity, values[0]) < 0) return JS_EXCEPTION;
    Scripts *target = windowScripts(scriptsOf(context), identity);
    if (!target || target->isStopped || target->isEnding) return JS_UNDEFINED;
    const char *address = textOf(context, values[1]);
    if (!address) return JS_EXCEPTION;
    int isInstead = JS_ToBool(context, values[2]) > 0;
    if (strlen(address) < ADDRESS_LIMIT && strncmp(address, "javascript:", 11) != 0) {
        if (target->host.leadToIn) target->host.leadToIn(target->document, address, isInstead);
        else if (target->host.leadTo) target->host.leadTo(address, isInstead);
    }
    JS_FreeCString(context, address);
    return JS_UNDEFINED;
}
ASK(postWindow) {
    uint32_t identity;
    if (JS_ToUint32(context, &identity, values[0]) < 0) return JS_EXCEPTION;
    size_t length = 0;
    uint8_t *bytes = JS_WriteObject(context, &length, values[1], JS_WRITE_OBJ_REFERENCE);
    if (!bytes) {
        JS_FreeValue(context, JS_GetException(context));
        return JS_ThrowDOMException(context, "DataCloneError", "The message cannot be copied to another window");
    }
    Scripts *target = windowScripts(scriptsOf(context), identity);
    if (!target || target->isStopped || target->isEnding) { js_free(context, bytes); return JS_UNDEFINED; }
    if ((target->host.memory && (length > target->host.memory || target->messageBytes > target->host.memory - length)) || length > SIZE_MAX - sizeof(WindowMessage)) {
        js_free(context, bytes);
        return JS_ThrowRangeError(context, "There are too many window messages");
    }
    WindowMessage *message = malloc(sizeof *message + length);
    if (!message) { js_free(context, bytes); return JS_ThrowOutOfMemory(context); }
    message->next = NULL;
    message->length = length;
    memcpy(message->bytes, bytes, length);
    js_free(context, bytes);
    if (target->lastMessage) target->lastMessage->next = message; else target->messages = message;
    target->lastMessage = message;
    target->messageBytes += length;
    return JS_UNDEFINED;
}
ASK(frameWindow) {
    Scripts *scripts = scriptsOf(context);
    Node *frame = count ? nodeIn(context, values[0]) : NULL;
    if (!frame || strcmp(frame->name, "iframe") || !isInDocument(scripts->document, frame)) return JS_NULL;
    for (Scripts *child = scripts->children; child; child = child->next)
        if (child->frame == frame && !child->isEnding) return JS_NewUint32(context, child->windowID);
    return JS_NULL;
}
ASK(setMessageTeller) {
    Scripts *scripts = scriptsOf(context);
    JS_FreeValue(context, scripts->messageTeller);
    scripts->messageTeller = JS_DupValue(context, values[0]);
    return JS_UNDEFINED;
}

// MARK: - What Page.js asks for

#define HOST (&scriptsOf(context)->host)

enum { MakeElement, MakeText, MakeComment, MakePart };
static JSValue make(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Scripts *scripts = scriptsOf(context);
    if (what == MakePart) return objectFor(scripts, makeElement(scripts->document, "#document-fragment"));
    const char *text = textOf(context, values[0]);
    if (!text) return JS_EXCEPTION;
    if (what == MakeElement && (!*text || strpbrk(text, " \t\n\f\r/><&"))) { JS_FreeCString(context, text); return JS_ThrowDOMException(context, "InvalidCharacterError", "An element cannot be called that"); }
    Node *node = what == MakeElement ? makeElement(scripts->document, text) : what == MakeText ? makeText(scripts->document, text) : makeComment(scripts->document, text);
    JS_FreeCString(context, text);
    return objectFor(scripts, node);
}

ASK(readHtml) { // for somewhere in the page; the second value: scripts in it are to run
    Scripts *scripts = scriptsOf(context);
    size_t length;
    const char *text = JS_ToCStringLen(context, &length, values[0]);
    if (!text) return JS_EXCEPTION;
    Node *part = readPart(scripts->document, text, length, 0);
    if (count > 1 && JS_ToBool(context, values[1]) > 0) for (Node *node = part; node; node = nodeAfter(node, part)) node->isSpent = 0;
    JS_FreeCString(context, text);
    return objectFor(scripts, part);
}
ASK(readXmlText) { // null: it is not well formed
    Scripts *scripts = scriptsOf(context);
    size_t length;
    const char *text = JS_ToCStringLen(context, &length, values[0]);
    if (!text) return JS_EXCEPTION;
    Node *part = readXml(scripts->document, text, length);
    JS_FreeCString(context, text);
    return objectFor(scripts, part);
}
ASK(writeNode) {
    Node *node = neededNode(context, values[0]);
    Buffer text = { 0 };
    if (!node) return JS_EXCEPTION;
    writeHtml(node, JS_ToBool(context, values[1]) > 0, &text);
    return bufferToText(context, &text);
}
ASK(contentsOf) { // of a template; they are not in the page
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    if (!node->contents) {
        Node *part = makeElement(scripts->document, "#document-fragment");
        while (node->first) insertNode(scripts->document, part, node->first, NULL);
        node->contents = part;
        for (Node *inside = part; inside; inside = nodeAfter(inside, part)) if (strcmp(inside->name, "script") == 0) inside->isSpent = 0;
    }
    return objectFor(scripts, node->contents);
}
ASK(isNode) { return JS_NewBool(context, nodeIn(context, values[0]) != NULL); }
ASK(isSvg) { const Node *node = nodeIn(context, values[0]); while (node && strcmp(node->name, "svg") != 0) node = node->parent; return JS_NewBool(context, node != NULL); }
ASK(makeSvg) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    node->isSvg = 1;
    JSValue proto = JS_GetPropertyStr(context, scripts->protos, "#svg");
    JS_SetPrototype(context, values[0], proto);
    JS_FreeValue(context, proto);
    return JS_UNDEFINED;
}
static JSValue partOf(Scripts *scripts, Node *part) { return objectFor(scripts, isInDocument(scripts->document, part) ? part : NULL); }
ASK(headOf) { return partOf(scriptsOf(context), scriptsOf(context)->document->head); }
ASK(bodyOf) { return partOf(scriptsOf(context), scriptsOf(context)->document->body); }
ASK(byIdentity) {
    Scripts *scripts = scriptsOf(context);
    const char *text = textOf(context, values[0]);
    if (!text) return JS_EXCEPTION;
    Node *found = *text ? nodeWithIdentity(scripts->document, text) : NULL;
    JS_FreeCString(context, text);
    return objectFor(scripts, found && found->identity ? found : NULL);
}
ASK(currentScript) { return objectFor(scriptsOf(context), scriptsOf(context)->running); }

// Where an element is, with its borders: x, y, width, height; the width and height inside the
// borders; how far it can be scrolled; whether it is seen; the width and height of its contents; x, y, width
// and height as it is seen; its zoom, which only the places and what is seen have in them.
ASK(boxOf) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    double numbers[15] = { [14] = 1 }, width, height, scroll;
    int scale;
    if (!node) return JS_EXCEPTION;
    if (node != scripts->top && isInDocument(scripts->document, node)) {
        laidOutPage(scripts);
        const Spot *place = &node->place;
        const Style *style = node->style;
        if (place->isKnown && style) {
            double edges[4], pads[4];
            viewOf(scripts, &width, &height, &scroll, &scale);
            for (int side = 0; side < 4; side++) { edges[side] = style->borders[side].isShown ? style->borders[side].width : 0; pads[side] = pixelsOf(style->padding[side], place->width); }
            double left = place->x, top = place->y, right = left + place->width, bottom = top + place->height;
            const Node *turned = node;
            while (turned && !turned->turned) turned = turned->parent;
            for (const Turned *one = turned ? turned->turned : NULL; one; one = one->outer) boundsOnFlat(&one->forth, &left, &top, &right, &bottom);
            numbers[10] = left; numbers[11] = place->isKnown == 2 ? top + scroll : top; numbers[12] = right - left; numbers[13] = bottom - top;     // as it is seen
            numbers[0] = place->x;
            numbers[1] = place->isKnown == 2 ? place->y + scroll : place->y;
            numbers[2] = place->width;
            numbers[3] = place->height;
            numbers[4] = place->isBlock ? place->width - edges[SideLeft] - edges[SideRight] : 0;
            numbers[5] = place->isBlock ? place->height - edges[SideTop] - edges[SideBottom] : 0;
            numbers[6] = node->scrollRange;
            numbers[7] = 1;
            numbers[8] = place->width - edges[SideLeft] - edges[SideRight] - pads[SideLeft] - pads[SideRight];
            numbers[9] = place->height - edges[SideTop] - edges[SideBottom] - pads[SideTop] - pads[SideBottom];
            for (int index = 2; index < 10; index++) if (index != 7) numbers[index] /= style->zoom;
            numbers[14] = style->zoom;
        }
    }
    JSValue list[15];
    for (int index = 0; index < 15; index++) list[index] = JS_NewNumber(context, numbers[index]);
    return JS_NewArrayFrom(context, 15, list);
}
ASK(pageHeight) { const Page *page = laidOutPage(scriptsOf(context)); return JS_NewFloat64(context, page ? ceil(page->height) : 0); }
ASK(view) {
    double width, height, scroll;
    int scale;
    viewOf(scriptsOf(context), &width, &height, &scroll, &scale);
    JSValue list[] = { JS_NewNumber(context, width), JS_NewNumber(context, height), JS_NewNumber(context, scroll), JS_NewInt32(context, scale) };
    return JS_NewArrayFrom(context, 4, list);
}
ASK(scrollTo) { double place = 0; if (JS_ToFloat64(context, &place, values[0]) < 0) return JS_EXCEPTION; Scripts *scripts = scriptsOf(context); laidOutPage(scripts); if (HOST->scrollIn) HOST->scrollIn(scripts->document, place); else HOST->scroll(place); return JS_UNDEFINED; }
ASK(scrolled) {
    Node *node = neededNode(context, values[0]);
    double place;
    if (!node) return JS_EXCEPTION;
    double zoom = node->style ? node->style->zoom : 1;
    if (count < 2) return JS_NewFloat64(context, node->scrolled / zoom);
    if (JS_ToFloat64(context, &place, values[1]) < 0) return JS_EXCEPTION;
    laidOutPage(scriptsOf(context));
    place = place > 0 ? place * zoom : 0;
    if (place > node->scrollRange) place = node->scrollRange;
    if (place != node->scrolled) { node->scrolled = place; scriptsOf(context)->document->wantsLayout = 1; }
    return JS_UNDEFINED;
}
ASK(elementAt) {
    Scripts *scripts = scriptsOf(context);
    double x, y, width, height, scroll;
    int scale;
    if (JS_ToFloat64(context, &x, values[0]) < 0 || JS_ToFloat64(context, &y, values[1]) < 0) return JS_EXCEPTION;
    const Page *page = laidOutPage(scripts);
    viewOf(scripts, &width, &height, &scroll, &scale);
    if (x < 0 || y < 0 || x >= width || y >= height) return JS_NULL;
    Node *node = nodeAt(page, x, y + scroll, scroll);
    while (node && (!isElement(node) || !node->name[0])) node = node->parent;
    return objectFor(scripts, node ? node : scripts->document->root);
}
ASK(styleOf) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    const char *name = node ? textOf(context, values[1]) : NULL;
    Buffer text = { 0 };
    if (!name) return JS_EXCEPTION;
    if (isInDocument(scripts->document, node)) {
        laidOutPage(scripts);
        if (node->style) describeStyle(node, name, &text);
    }
    JS_FreeCString(context, name);
    return bufferToText(context, &text);
}
ASK(knowsStyle) { const char *name = textOf(context, values[0]); if (!name) return JS_EXCEPTION; int isKnown = knowsProperty(name); JS_FreeCString(context, name); return JS_NewBool(context, isKnown); }
ASK(mediaHolds) { const char *text = textOf(context, values[0]); if (!text) return JS_EXCEPTION; laidOutPage(scriptsOf(context)); int holds = mediaQueryHolds(text); JS_FreeCString(context, text); return JS_NewBool(context, holds); }

// The text of an element as it is seen, a line for every block.
ASK(shownText) {
    Scripts *scripts = scriptsOf(context);
    Node *root = neededNode(context, values[0]);
    Buffer text = { 0 };
    if (!root) return JS_EXCEPTION;
    if (!isInDocument(scripts->document, root)) return textContent(context, values[0]);
    laidOutPage(scripts);
    addToBuffer(&text, "", 0);
    int wantsLine = 0, wantsSpace = 0;
    for (Node *node = root, *next; node; node = next) {
        next = nodeAfter(node, root);
        if (node->kind == NodeElement) {
            if (!node->style) continue;
            if (node->style->display == DisplayNone) { while (node != root && !node->next) node = node->parent; next = node == root ? NULL : node->next; wantsLine = 1; continue; }
            if (strcmp(node->name, "br") == 0) { addToBuffer(&text, "\n", 1); wantsSpace = wantsLine = 0; }
            else if (node->style->display != DisplayInline && node->style->display != DisplayInlineBlock && node->style->display != DisplayContents) { if (node->style->display == DisplayCell && node->previous) { addToBuffer(&text, "\t", 1); wantsSpace = 0; } else wantsLine = 1; }
            continue;
        }
        if (isClosed(node->parent)) continue;
        int isKept = node->style && node->style->whiteSpace >= SpacePre;
        for (const char *from = node->text; *from; from++) {
            if (isBlank(*from) && !isKept) { wantsSpace = 1; continue; }
            if (wantsLine && text.length && text.bytes[text.length - 1] != '\n') { addToBuffer(&text, "\n", 1); wantsSpace = 0; }
            if (wantsSpace && text.length && !isBlank(text.bytes[text.length - 1])) addToBuffer(&text, " ", 1);
            wantsSpace = wantsLine = 0;
            addToBuffer(&text, from, 1);
        }
        for (const Node *around = node; around != root && !around->next; around = around->parent) if (around->parent->style && around->parent->style->display != DisplayInline && around->parent != root) wantsLine = 1;
    }
    return bufferToText(context, &text);
}
ASK(selectedPart) { Scripts *scripts = scriptsOf(context); const Page *page = laidOutPage(scripts); Buffer text = { 0 }; if (page && page->isSelected) selectedText(page, &text); return bufferToText(context, &text); }

ASK(pictureOf) { // 0 nothing, 1 on its way, 2 here, 3 not to be had; its size, and its address
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    const Image *image = imageOf(scripts->document, node);
    JSValue list[] = { JS_NewInt32(context, !image ? 0 : image->state == ImageHere ? 2 : image->state == ImageFailed ? 3 : 1), JS_NewInt32(context, image && image->state == ImageHere ? image->bitmap.width : 0),
                       JS_NewInt32(context, image && image->state == ImageHere ? image->bitmap.height : 0), JS_NewString(context, image ? image->address : "") };
    return JS_NewArrayFrom(context, 4, list);
}

// Fields.
ASK(controlValue) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    if (scripts->document->hasMovedControls && isInDocument(scripts->document, node)) renewControls(scripts->document);
    Control *control = controlOf(scripts->document, node);
    if (!control) return JS_UNDEFINED;
    if (count < 2) return JS_NewStringLen(context, control->value.bytes, control->value.length);
    const char *text = textOf(context, values[1]);
    if (!text) return JS_EXCEPTION;
    if (control->kind >= ControlSend && strcmp(node->name, "input") == 0) changeAttribute(scripts->document, node, "value", text);
    setControlValue(control, text);
    scripts->document->wantsLayout = 1;
    JS_FreeCString(context, text);
    return JS_UNDEFINED;
}
ASK(controlChecked) {
    Scripts *scripts = scriptsOf(context);
    Document *document = scripts->document;
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    if (document->hasMovedControls && isInDocument(document, node)) renewControls(document);
    Control *control = controlOf(document, node);
    if (!control) return JS_FALSE;
    if (count < 2) return JS_NewBool(context, control->isOn);
    int isOn = JS_ToBool(context, values[1]) > 0;
    if (control->isOn == isOn) return JS_UNDEFINED;
    if (control->kind == ControlOption && control->owner && !control->owner->isMultiple && isOn) { for (Control *other = NULL; (other = optionAfter(control->owner, other));) other->isOn = other == control; }
    else if (control->kind == ControlRadio && isOn) { Control *before = check(document, control); if (before && document->hasCheckRules) noteStyles(document, before->node); }
    else control->isOn = isOn;
    if (document->hasCheckRules && isInDocument(document, node)) noteStyles(document, node);
    document->wantsLayout = 1;
    return JS_UNDEFINED;
}
// Places in a script's text count characters of 16 bits, those in a field bytes.
static int unitsBefore(const char *text, int place) { int units = 0; for (int index = 0; index < place; index++) units += (text[index] & 0xC0) != 0x80 ? (unsigned char)text[index] >= 0xF0 ? 2 : 1 : 0; return units; }
static int byteOfUnit(const char *text, int units) { int place = 0; while (text[place] && units > 0) { units -= (unsigned char)text[place] >= 0xF0 ? 2 : 1; place++; while ((text[place] & 0xC0) == 0x80) place++; } return place; }
ASK(selectionOf) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    Control *control = node ? controlOf(scripts->document, node) : NULL;
    int32_t start = 0, end = 0;
    if (!node) return JS_EXCEPTION;
    if (!control) return JS_UNDEFINED;
    if (count < 3) {
        int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from;
        JSValue list[] = { JS_NewInt32(context, unitsBefore(control->value.bytes, from)), JS_NewInt32(context, unitsBefore(control->value.bytes, to)) };
        return JS_NewArrayFrom(context, 2, list);
    }
    if (JS_ToInt32(context, &start, values[1]) < 0 || JS_ToInt32(context, &end, values[2]) < 0) return JS_EXCEPTION;
    control->anchor = byteOfUnit(control->value.bytes, start);
    control->caret = byteOfUnit(control->value.bytes, end);
    scripts->document->wantsLayout = 1;
    return JS_UNDEFINED;
}
ASK(formOf) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    const char *named = attributeOf(node, "form");
    if (named) { Node *form = nodeWithIdentity(scripts->document, named); return objectFor(scripts, form && strcmp(form->name, "form") == 0 ? form : NULL); }
    Node *form = node->parent;
    while (form && strcmp(form->name, "form") != 0) form = form->parent;
    return objectFor(scripts, form ? form : node->control ? node->control->form : NULL);
}
ASK(sendForm) { Scripts *scripts = scriptsOf(context); Node *form = neededNode(context, values[0]); if (!form) return JS_EXCEPTION; if (scripts->document->hasMovedControls) renewControls(scripts->document); Node *button = count > 1 ? nodeIn(context, values[1]) : NULL; if (HOST->sendIn) HOST->sendIn(scripts->document, form, button); else HOST->send(form, button); return JS_UNDEFINED; }
ASK(resetFields) { Scripts *scripts = scriptsOf(context); Node *form = neededNode(context, values[0]); if (!form) return JS_EXCEPTION; if (scripts->document->hasMovedControls) renewControls(scripts->document); resetForm(scripts->document, form); scripts->document->wantsLayout = 1; if (scripts->document->hasCheckRules) noteStyles(scripts->document, form); return JS_UNDEFINED; }
ASK(focusOn) { Scripts *scripts = scriptsOf(context); Node *node = nodeIn(context, values[0]); if (node && !isInDocument(scripts->document, node)) return JS_UNDEFINED; laidOutPage(scripts); if (HOST->focusIn) HOST->focusIn(scripts->document, node); else HOST->focus(node); return JS_UNDEFINED; }
ASK(focusedNode) { Scripts *scripts = scriptsOf(context); return objectFor(scripts, (Node *)(HOST->focusedIn ? HOST->focusedIn(scripts->document) : HOST->focused())); }
ASK(clickOn) { Scripts *scripts = scriptsOf(context); Node *node = neededNode(context, values[0]); if (!node) return JS_EXCEPTION; if (scripts->document->hasMovedControls) renewControls(scripts->document); if (scripts->depth < 30) { if (HOST->clickIn) HOST->clickIn(scripts->document, node); else HOST->click(node); } return JS_UNDEFINED; }
ASK(changeSheet) {
    Scripts *scripts = scriptsOf(context);
    Node *node = neededNode(context, values[0]);
    if (!node) return JS_EXCEPTION;
    if (JS_IsString(values[1])) { const char *text = textOf(context, values[1]); if (!text) return JS_EXCEPTION; node->addedRules = copyToPool(&scripts->document->pool, text, strlen(text)); JS_FreeCString(context, text); }
    node->isOff = JS_ToBool(context, values[2]) > 0;
    scripts->document->hasMovedSheets = 1;
    scripts->document->version++;
    return JS_UNDEFINED;
}
ASK(writeText) {
    Scripts *scripts = scriptsOf(context);
    size_t length;
    const char *text = JS_ToCStringLen(context, &length, values[0]);
    if (!text) return JS_EXCEPTION;
    if (scripts->running) addToBuffer(&scripts->written, text, length);
    else if (scripts->stage == StageScripts) { Node *part = readPart(scripts->document, text, length, 0); while (part->first) putIn(scripts, scripts->document->body, part->first, NULL); }
    else scripts->host.note("warning: document.write after the page was there is left out");    // it would take all of the page away
    JS_FreeCString(context, text);
    return JS_UNDEFINED;
}
ASK(retitle) { scriptsOf(context)->document->hasMovedSheets = 1; return JS_UNDEFINED; }
ASK(watch) { scriptsOf(context)->isWatched = JS_ToBool(context, values[0]) > 0; return JS_UNDEFINED; }
ASK(look) { scriptsOf(context)->wantsLook = 1; return JS_UNDEFINED; }

// Addresses.
ASK(address) { return JS_NewString(context, scriptsOf(context)->address); }
ASK(resolve) {
    Scripts *scripts = scriptsOf(context);
    const char *text = textOf(context, values[0]), *base = count > 1 ? textOf(context, values[1]) : NULL;
    char result[ADDRESS_LIMIT];
    if (!text || (count > 1 && !base)) { if (text) JS_FreeCString(context, text); return JS_EXCEPTION; }
    size_t length = strlen(text) + (base ? strlen(base) : 0);
    char *larger = length + 64 > sizeof result ? malloc(length + ADDRESS_LIMIT) : NULL;        // addresses that are all there is
    int isGood = resolveAddress(base ? base : scripts->document->address ? scripts->document->address : scripts->address, text, larger ? larger : result, larger ? length + ADDRESS_LIMIT : sizeof result);
    JSValue value = isGood ? JS_NewString(context, larger ? larger : result) : JS_NULL;
    free(larger);
    JS_FreeCString(context, text);
    if (base) JS_FreeCString(context, base);
    return value;
}
enum { GoTo, VisitAs };
static JSValue goSomewhere(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Scripts *scripts = scriptsOf(context);
    const char *text = textOf(context, values[0]);
    if (!text) return JS_EXCEPTION;
    if (strlen(text) >= ADDRESS_LIMIT) { JS_FreeCString(context, text); return JS_ThrowDOMException(context, "SyntaxError", "The address is too long"); }
    int isInstead = JS_ToBool(context, values[1]) > 0;
    if (what == VisitAs) { strcpy(scripts->address, text); if (HOST->visitIn) HOST->visitIn(scripts->document, text, isInstead); else HOST->visit(text, isInstead); }
    else if (strncmp(text, "javascript:", 11) != 0) { if (HOST->leadToIn) HOST->leadToIn(scripts->document, text, isInstead); else HOST->leadTo(text, isInstead); }
    JS_FreeCString(context, text);
    return JS_UNDEFINED;
}
ASK(moveInHistory) { int32_t steps = 0; if (JS_ToInt32(context, &steps, values[0]) < 0) return JS_EXCEPTION; if (HOST->moveIn) HOST->moveIn(scriptsOf(context)->document, steps); else HOST->move(steps); return JS_UNDEFINED; }
ASK(visitCountOf) { return JS_NewInt32(context, HOST->visitCountIn ? HOST->visitCountIn(scriptsOf(context)->document) : HOST->visitCount()); }

// The world outside.
ASK(fetchFor) { // whether it is asked at all: only what is in the web, and safely where the page came so
    Scripts *scripts = scriptsOf(context);
    int32_t number = 0;
    size_t length = 0;
    const char *method = textOf(context, values[1]), *where = textOf(context, values[2]), *headers = textOf(context, values[3]), *body = NULL, *text = NULL;
    if (JS_ToInt32(context, &number, values[0]) < 0 || !method || !where || !headers) return JS_EXCEPTION;
    if (JS_IsString(values[4])) body = text = JS_ToCStringLen(context, &length, values[4]);
    else if (JS_IsObject(values[4])) body = (const char *)JS_GetUint8Array(context, &length, values[4]);
    if (JS_HasException(context)) JS_FreeValue(context, JS_GetException(context));
    if (!body && !JS_IsNull(values[4])) body = "";
    int isAsked = (HOST->fetchIn || HOST->fetch) && strncmp(where, "http", 4) == 0 && isWebAddress(scripts, where);
    if (isAsked) {
        ScriptRequest request = { .number = number, .method = method, .address = where, .headers = headers, .body = body, .bodyLength = length, .isOpen = JS_ToBool(context, values[5]) > 0, .isSimple = JS_ToBool(context, values[6]) > 0, .sendsCookies = JS_ToBool(context, values[7]) > 0, .isStreaming = (HOST->pullFetchingIn || HOST->pullFetching) && count > 8 && JS_ToBool(context, values[8]) > 0 };
        if (HOST->fetchIn) HOST->fetchIn(scripts, scripts->address, &request); else HOST->fetch(&request);
    }
    if (text) JS_FreeCString(context, text);
    JS_FreeCString(context, method);
    JS_FreeCString(context, where);
    JS_FreeCString(context, headers);
    return JS_NewBool(context, isAsked);
}
ASK(pullFetching) { int32_t number = 0; if (JS_ToInt32(context, &number, values[0]) < 0) return JS_EXCEPTION; if (HOST->pullFetchingIn) HOST->pullFetchingIn(scriptsOf(context), number); else if (HOST->pullFetching) HOST->pullFetching(number); return JS_UNDEFINED; }
ASK(stopFetching) { int32_t number = 0; if (JS_ToInt32(context, &number, values[0]) < 0) return JS_EXCEPTION; if (HOST->stopFetchingIn) HOST->stopFetchingIn(scriptsOf(context), number); else if (HOST->stopFetching) HOST->stopFetching(number); return JS_UNDEFINED; }
ASK(fetchNow) {
    Scripts *scripts = scriptsOf(context);
    const char *where = textOf(context, values[0]);
    size_t length = 0;
    if (!where) return JS_EXCEPTION;
    char *text = NULL;
    if (strncmp(where, "http", 4) == 0 && isWebAddress(scripts, where)) {
        if (HOST->fetchNowFrom) text = HOST->fetchNowFrom(scripts->address, where, &length, 0);
        else if (HOST->fetchNow) text = HOST->fetchNow(where, &length, 0);
    }
    JS_FreeCString(context, where);
    scripts->start = scripts->host.milliseconds();      // waiting is not calculating
    JSValue result = text ? JS_NewStringLen(context, text, length) : JS_NULL;
    free(text);
    return result;
}
// A name for something: a number made of a text and of bytes.
static uint64_t sumFor(JSContext *context, JSValueConst text, JSValueConst bytes) {
    uint64_t name = 0xCBF29CE484222325u;
    size_t length = 0;
    const char *letters = JS_ToCStringLen(context, &length, text);
    for (size_t index = 0; letters && index < length; index++) name = (name ^ (uint8_t)letters[index]) * 0x100000001B3u;
    if (letters) JS_FreeCString(context, letters);
    const uint8_t *from = JS_IsObject(bytes) ? JS_GetUint8Array(context, &length, bytes) : NULL;
    for (size_t index = 0; from && index < length; index++) name = (name ^ from[index]) * 0x100000001B3u;
    return name | 1;
}
ASK(sumOf) { char text[24]; uint64_t name = sumFor(context, values[0], values[1]); snprintf(text, sizeof text, "%08x%08x", (unsigned)(name >> 32), (unsigned)name); return JS_NewString(context, text); }
ASK(keepFor) { // under the name of a text
    size_t length = 0;
    const uint8_t *bytes = JS_GetUint8Array(context, &length, values[1]);
    if (!bytes) return JS_EXCEPTION;
    if (HOST->keep && length) HOST->keep(sumFor(context, values[0], JS_UNDEFINED), bytes, length);
    return JS_UNDEFINED;
}
ASK(recallFor) {
    size_t length = 0;
    char *bytes = HOST->recall ? HOST->recall(sumFor(context, values[0], JS_UNDEFINED), &length) : NULL;
    JSValue result = bytes ? JS_NewUint8ArrayCopy(context, (const uint8_t *)bytes, length) : JS_NULL;
    free(bytes);
    return result;
}
ASK(cookies) { Buffer text = { 0 }; Scripts *scripts = scriptsOf(context); if (HOST->cookiesAt) HOST->cookiesAt(scripts->address, &text); else if (HOST->cookies) HOST->cookies(&text); return bufferToText(context, &text); }
enum { TakeCookie, SayText, AskText, NoteText };
static JSValue passText(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Scripts *scripts = scriptsOf(context);
    const char *text = textOf(context, values[0]);
    int answer = 0;
    if (!text) return JS_EXCEPTION;
    if (what == TakeCookie) { if (HOST->takeCookieAt) HOST->takeCookieAt(scripts->address, text); else if (HOST->takeCookie) HOST->takeCookie(text); }
    if (what == SayText) scripts->host.say(text);
    if (what == AskText) { answer = scripts->host.ask(text); scripts->start = scripts->host.milliseconds(); }
    if (what == NoteText) scripts->host.note(text);
    JS_FreeCString(context, text);
    return what == AskText ? JS_NewBool(context, answer) : JS_UNDEFINED;
}
ASK(readStore) { Buffer text = { 0 }; Scripts *scripts = scriptsOf(context); if (HOST->readStoreAt) HOST->readStoreAt(scripts->address, &text); else if (HOST->readStore) HOST->readStore(&text); return bufferToText(context, &text); }
ASK(writeStore) { size_t length; const char *text = JS_ToCStringLen(context, &length, values[0]); if (!text) return JS_EXCEPTION; Scripts *scripts = scriptsOf(context); if (HOST->writeStoreAt) HOST->writeStoreAt(scripts->address, text, length); else if (HOST->writeStore) HOST->writeStore(text, length); JS_FreeCString(context, text); return JS_UNDEFINED; }
ASK(encode) { size_t length; const char *text = JS_ToCStringLen(context, &length, values[0]); if (!text) return JS_EXCEPTION; JSValue bytes = JS_NewUint8ArrayCopy(context, (const uint8_t *)text, length); JS_FreeCString(context, text); return bytes; }
ASK(decode) {
    size_t length;
    const uint8_t *bytes = JS_GetUint8Array(context, &length, values[0]);
    if (!bytes) { if (JS_HasException(context)) JS_FreeValue(context, JS_GetException(context)); return JS_NewString(context, ""); }
    if (length >= 3 && memcmp(bytes, "\xEF\xBB\xBF", 3) == 0) { bytes += 3; length -= 3; }
    return JS_NewStringLen(context, (const char *)bytes, length);
}
ASK(randomFor) {
    size_t length;
    uint8_t *bytes = JS_GetUint8Array(context, &length, values[0]);
    if (!bytes) return JS_HasException(context) ? JS_EXCEPTION : JS_UNDEFINED;
    // Bytes nobody can guess, or none: pages make keys of them.
    if (HOST->randomBytes(bytes, length) != 0) return JS_ThrowDOMException(context, "OperationError", "This computer has no random numbers");
    return JS_UNDEFINED;
}

enum { KeepWatcher, KeepAnswer, KeepTeller, KeepWindowTeller, KeepReporter, KeepClock };
static JSValue keep(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    Scripts *scripts = scriptsOf(context);
    JSValue *const places[] = { &scripts->watcher, &scripts->answer, &scripts->teller, &scripts->windowTeller, &scripts->reporter, &scripts->clock };
    JS_FreeValue(context, *places[what]);
    *places[what] = JS_DupValue(context, values[0]);
    return JS_UNDEFINED;
}
ASK(setListKinds) { Scripts *scripts = scriptsOf(context); for (int index = 0; index < 2; index++) scripts->listKinds[index] = JS_DupValue(context, values[index]); return JS_UNDEFINED; }

static JSValue playSound(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    const ScriptHost *host = &scriptsOf(context)->host;
    size_t length = 0;
    const uint8_t *bytes = count && host->playSound ? bytesOfValue(context, values[0], &length) : NULL;
    if (bytes) host->playSound(bytes, length);
    return JS_UNDEFINED;
}

// A file with sound: its number while it is read, or -1.
ASK(readSoundFile) { size_t length; const uint8_t *bytes = bytesOfValue(context, values[0], &length); return JS_NewInt32(context, bytes ? beginSound(bytes, length) : -1); }
static void freeSamples(JSRuntime *runtime, void *opaque, void *samples) { free(samples); }
static void *resizeSamples(JSRuntime *runtime, void *opaque, void *samples, size_t size) { if (!size) freeSamples(runtime, opaque, samples); return NULL; }
// What is in it: samples a second, and the bytes of each channel's. Nothing: not yet; null: it could not be read.
ASK(soundOfFile) {
    int number = -1;
    Sound sound = { 0 };
    JS_ToInt32(context, &number, values[0]);
    int state = takeSound(number, &sound);
    if (state <= 0) return state ? JS_NULL : JS_UNDEFINED;
    JSValue list[1 + SOUND_CHANNELS] = { JS_NewInt32(context, SOUND_FILE_RATE) };
    for (int channel = 0; channel < sound.channels; channel++) list[channel + 1] = JS_NewArrayBuffer(context, (uint8_t *)sound.samples[channel], sound.length * sizeof(float), 0, resizeSamples, NULL, 0);
    return JS_NewArrayFrom(context, 1 + sound.channels, list);
}

// A world of its own for a worker: its number, and what is global there.
static JSValue makeRealm(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Scripts *scripts = scriptsOf(context);
    int number = 0;
    while (number < REALMS && scripts->realms[number]) number++;
    JSContext *own = number < REALMS ? JS_NewContext(scripts->runtime) : NULL;
    if (!own) return JS_ThrowRangeError(context, "There are too many workers");
    JS_SetContextOpaque(own, scripts);
    scripts->realms[number] = own;
    JSValue made = JS_NewArray(context);
    JS_SetPropertyUint32(context, made, 0, JS_NewInt32(context, number));
    JS_SetPropertyUint32(context, made, 1, JS_GetGlobalObject(own));
    return made;
}
static JSContext *realmAt(JSContext *context, int count, JSValueConst *values) { int number = numberAt(context, count, values, 0); return number >= 0 && number < REALMS ? scriptsOf(context)->realms[number] : NULL; }
static JSValue runIn(JSContext *context, JSValueConst this, int count, JSValueConst *values) { // the realm, a text, its address, whether it is a module
    JSContext *own = realmAt(context, count, values);
    if (!own) return JS_UNDEFINED;
    size_t length;
    const char *text = count > 1 ? JS_ToCStringLen(context, &length, values[1]) : NULL, *name = count > 2 ? JS_ToCString(context, values[2]) : NULL;
    int isModule = count > 3 && JS_ToBool(context, values[3]) > 0;
    JSValue result = text && name ? compiled(scriptsOf(context), own, text, length, name, isModule, 1) : JS_EXCEPTION;
    if (!JS_IsException(result)) result = JS_EvalFunction(own, result);
    JS_FreeCString(context, text);
    JS_FreeCString(context, name);
    return result;
}
static JSValue endRealm(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    JSContext *own = realmAt(context, count, values);
    if (!own) return JS_UNDEFINED;
    scriptsOf(context)->realms[numberAt(context, count, values, 0)] = NULL;
    JS_FreeContext(own);        // it is there as long as something of it is used
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry natives[] = {
    JS_CFUNC_DEF("frameWindow", 1, frameWindow),
    JS_CFUNC_DEF("windowInfo", 1, windowInfo), JS_CFUNC_DEF("leadWindow", 3, leadWindow), JS_CFUNC_DEF("postWindow", 2, postWindow), JS_CFUNC_DEF("setMessageTeller", 1, setMessageTeller),
    JS_CFUNC_DEF("video", 3, videoFor),
    JS_CFUNC_DEF("playSound", 1, playSound), JS_CFUNC_DEF("readSoundFile", 1, readSoundFile), JS_CFUNC_DEF("soundOfFile", 1, soundOfFile), JS_CFUNC_DEF("makeRealm", 0, makeRealm), JS_CFUNC_DEF("runIn", 4, runIn), JS_CFUNC_DEF("endRealm", 1, endRealm),
    JS_CFUNC_MAGIC_DEF("createElement", 1, make, MakeElement), JS_CFUNC_MAGIC_DEF("createText", 1, make, MakeText), JS_CFUNC_MAGIC_DEF("createComment", 1, make, MakeComment), JS_CFUNC_MAGIC_DEF("createFragment", 0, make, MakePart),
    JS_CFUNC_DEF("readHtml", 1, readHtml), JS_CFUNC_DEF("readXml", 1, readXmlText), JS_CFUNC_DEF("writeHtml", 2, writeNode), JS_CFUNC_DEF("contents", 1, contentsOf), JS_CFUNC_DEF("isNode", 1, isNode), JS_CFUNC_DEF("isSvg", 1, isSvg), JS_CFUNC_DEF("makeSvg", 1, makeSvg),
    JS_CFUNC_DEF("head", 0, headOf), JS_CFUNC_DEF("body", 0, bodyOf), JS_CFUNC_DEF("byIdentity", 1, byIdentity), JS_CFUNC_DEF("currentScript", 0, currentScript), JS_CFUNC_DEF("box", 1, boxOf), JS_CFUNC_DEF("pageHeight", 0, pageHeight), JS_CFUNC_DEF("view", 0, view),
    JS_CFUNC_DEF("scrollTo", 1, scrollTo), JS_CFUNC_DEF("scrolled", 1, scrolled), JS_CFUNC_DEF("at", 2, elementAt), JS_CFUNC_DEF("style", 2, styleOf), JS_CFUNC_DEF("knowsProperty", 1, knowsStyle), JS_CFUNC_DEF("media", 1, mediaHolds), JS_CFUNC_DEF("shownText", 1, shownText),
    JS_CFUNC_DEF("selectedText", 0, selectedPart), JS_CFUNC_DEF("picture", 1, pictureOf), JS_CFUNC_DEF("value", 1, controlValue), JS_CFUNC_DEF("checked", 1, controlChecked), JS_CFUNC_DEF("selection", 1, selectionOf), JS_CFUNC_DEF("formOf", 1, formOf),
    JS_CFUNC_DEF("send", 2, sendForm), JS_CFUNC_DEF("reset", 1, resetFields), JS_CFUNC_DEF("focus", 1, focusOn), JS_CFUNC_DEF("focused", 0, focusedNode), JS_CFUNC_DEF("click", 1, clickOn), JS_CFUNC_DEF("changeSheet", 3, changeSheet), JS_CFUNC_DEF("write", 1, writeText),
    JS_CFUNC_DEF("retitle", 0, retitle), JS_CFUNC_DEF("watch", 1, watch), JS_CFUNC_DEF("look", 0, look), JS_CFUNC_DEF("address", 0, address), JS_CFUNC_DEF("resolve", 1, resolve), JS_CFUNC_MAGIC_DEF("lead", 2, goSomewhere, GoTo), JS_CFUNC_MAGIC_DEF("visit", 2, goSomewhere, VisitAs),
    JS_CFUNC_DEF("move", 1, moveInHistory), JS_CFUNC_DEF("visitCount", 0, visitCountOf), JS_CFUNC_DEF("fetch", 9, fetchFor), JS_CFUNC_DEF("pullFetching", 1, pullFetching), JS_CFUNC_DEF("stopFetching", 1, stopFetching), JS_CFUNC_DEF("fetchNow", 1, fetchNow), JS_CFUNC_DEF("sum", 2, sumOf), JS_CFUNC_DEF("keep", 2, keepFor), JS_CFUNC_DEF("recall", 1, recallFor), JS_CFUNC_DEF("cookies", 0, cookies),
    JS_CFUNC_MAGIC_DEF("takeCookie", 1, passText, TakeCookie), JS_CFUNC_MAGIC_DEF("say", 1, passText, SayText), JS_CFUNC_MAGIC_DEF("ask", 1, passText, AskText), JS_CFUNC_MAGIC_DEF("note", 1, passText, NoteText), JS_CFUNC_DEF("readStore", 0, readStore), JS_CFUNC_DEF("writeStore", 1, writeStore),
    JS_CFUNC_DEF("encode", 1, encode), JS_CFUNC_DEF("decode", 1, decode), JS_CFUNC_DEF("random", 1, randomFor), JS_CFUNC_DEF("setListKinds", 2, setListKinds), JS_CFUNC_MAGIC_DEF("setWatcher", 1, keep, KeepWatcher), JS_CFUNC_MAGIC_DEF("setAnswer", 1, keep, KeepAnswer),
    JS_CFUNC_MAGIC_DEF("setTeller", 1, keep, KeepTeller), JS_CFUNC_MAGIC_DEF("setWindowTeller", 1, keep, KeepWindowTeller), JS_CFUNC_MAGIC_DEF("setReporter", 1, keep, KeepReporter), JS_CFUNC_MAGIC_DEF("setClock", 1, keep, KeepClock)
};

// MARK: - Modules

static char *nameOfModule(JSContext *context, const char *base, const char *name, void *opaque) {
    Scripts *scripts = opaque;
    char result[ADDRESS_LIMIT];
    const char *wanted = name, *mapped = NULL;
    JSValue found = JS_UNDEFINED;
    if (JS_IsObject(scripts->importMap)) { // the name itself, or the longest beginning of it that ends in a slash
        char start[256];
        size_t length = strlen(name);
        for (int isPart = 0; length && length < sizeof start; isPart = 1) {
            memcpy(start, name, length);
            start[length] = 0;
            if (!isPart || start[length - 1] == '/') found = JS_GetPropertyStr(context, scripts->importMap, start);
            if (JS_IsString(found)) break;
            JS_FreeValue(context, found);
            found = JS_UNDEFINED;
            length--;
        }
        if (JS_IsString(found)) mapped = JS_ToCString(context, found);
        if (mapped) { snprintf(result, sizeof result, "%s%s", mapped, name + length); JS_FreeCString(context, mapped); base = scripts->address; }
        JS_FreeValue(context, found);
    }
    if (!mapped && strncmp(name, "data:", 5) == 0) return js_strdup(context, name);
    if (!mapped && name[0] != '/' && strncmp(name, "./", 2) != 0 && strncmp(name, "../", 3) != 0 && !strstr(name, "://")) { JS_ThrowTypeError(context, "The module '%s' is not known", name); return NULL; }
    char whole[ADDRESS_LIMIT];
    if (mapped) { memcpy(whole, result, sizeof whole); wanted = whole; }
    if (!resolveAddress(strstr(base, "://") ? base : scripts->address, wanted, result, sizeof result)) { JS_ThrowTypeError(context, "The module '%s' has no address", name); return NULL; }
    return js_strdup(context, result);
}

static JSModuleDef *loadModule(JSContext *context, const char *name, void *opaque) {
    Scripts *scripts = opaque;
    int isInside = strncmp(name, "data:", 5) == 0;
    ScriptFile *file = isInside || isWebAddress(scripts, name) ? fileAt(scripts, name) : NULL;
    if (isInside && file->state != FileHere) fillFromAddress(file);
    if (file && file->state != FileHere) { // it is needed now; the rest of the page waits
        size_t length = 0;
        char *text = scripts->host.fetchNowFrom ? scripts->host.fetchNowFrom(scripts->address, name, &length, 1) : scripts->host.fetchNow ? scripts->host.fetchNow(name, &length, 1) : NULL;
        scripts->start = scripts->host.milliseconds();
        if (file->state != FileHere) { file->state = text ? FileHere : FileFailed; file->text = text; file->length = length; } else free(text);
    }
    if (!file || file->state != FileHere) { JS_ThrowTypeError(context, "The module '%s' did not come", name); return NULL; }
    JSValue module = compiled(scripts, context, file->text, file->length, file->address, 1, 1);
    if (JS_IsException(module)) return NULL;
    JSModuleDef *definition = JS_VALUE_GET_PTR(module);
    nameModule(context, module, file->address);
    JS_FreeValue(context, module);
    return definition;
}

// Promises nobody waits for that went wrong.
static void noteRejection(JSContext *context, JSValueConst promise, JSValueConst reason, bool isHandled, void *opaque) {
    Scripts *scripts = opaque;
    if (isHandled || scripts->isStopped || scripts->isEnding) return;
    if (JS_IsUncatchableError(reason)) return;
    const char *text = JS_ToCString(context, reason), *trace = NULL;
    JSValue stack = JS_IsError(reason) ? JS_GetPropertyStr(context, reason, "stack") : JS_UNDEFINED;
    if (JS_IsString(stack)) trace = JS_ToCString(context, stack);
    char note[1024];
    snprintf(note, sizeof note, "error: in a promise: %s\n%s", text ? text : "", trace ? trace : "");
    scripts->host.note(note);
    if (text) JS_FreeCString(context, text); else JS_FreeValue(context, JS_GetException(context));
    if (trace) JS_FreeCString(context, trace);
    JS_FreeValue(context, stack);
}

// MARK: - From outside

int hasScripts(Document *document) {
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        int kind = kindOfScript(node);
        if (kind == 1 || kind == 2) return 1;
        for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) if ((attribute->name[0] == 'o' && attribute->name[1] == 'n' && attribute->name[2]) || (strcmp(attribute->name, "href") == 0 && strncmp(attribute->value, "javascript:", 11) == 0)) return 1;
    }
    return 0;
}

// Another number for each QuickJS that makes other bytecode: its version, and what it makes of Page.js, which is much of the language.
static uint64_t bytecodeMaker(void) {
    static uint64_t maker;
    if (maker) return maker;
    maker = 0xCBF29CE484222325u ^ sizeof(void *);
    for (const char *at = JS_GetVersion(); *at; at++) maker = (maker ^ (uint8_t)*at) * 0x100000001B3u;
#ifdef HAS_PAGE_CODE
    for (size_t index = 0; index < sizeof pageCode; index++) maker = (maker ^ pageCode[index]) * 0x100000001B3u;
#endif
    return maker |= 1;
}

// QuickJS itself, when a module it reads cannot get another, frees it while others may still point to it. Tools/addjit.py mends that in its copy, and says so.
#ifdef HAS_PAGE_CODE
extern const int quickjsReadsModules __attribute__((weak));
static int readsModules(void) { return &quickjsReadsModules != NULL; }
#else
static int readsModules(void) { return 0; }
#endif

// What Page.js is for QuickJS. Reading its text takes ten times as long as reading what QuickJS has
// made of it: that is in this program (Tools/buildpagecode.c), or is kept for the next page. It
// never comes from anywhere else, as QuickJS believes whatever is in it.
static JSValue readPageScript(JSContext *context, const ScriptHost *host) {
    static const uint8_t *made;
    static size_t length;
#ifdef HAS_PAGE_CODE
    static int hasLooked;
    if (!hasLooked) {
        hasLooked = 1;
        if (strcmp(pageCodeVersion, JS_GetVersion()) == 0) { made = pageCode; length = sizeof pageCode; }
        else host->note("error: Page.js: its bytecode is for another QuickJS");
    }
#endif
    if (made) {
        JSValue code = JS_ReadObject(context, made, length, JS_READ_OBJ_BYTECODE);
        if (!JS_IsException(code)) return JS_EvalFunction(context, code);
        JS_FreeValue(context, JS_GetException(context));
        host->note("error: Page.js: QuickJS does not take its bytecode");
        made = NULL;
    }
    JSValue code = JS_Eval(context, pageScript, sizeof pageScript - 1, "Page.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(code)) return code;
    size_t size = 0;
    uint8_t *written = JS_WriteObject(context, &size, code, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE), *kept = written ? malloc(size) : NULL;
    if (kept) { memcpy(kept, written, size); made = kept; length = size; }
    js_free(context, written);
    return JS_EvalFunction(context, code);
}

static Scripts *startScriptsIn(Scripts *parent, Document *document, const char *address, const ScriptHost *host) {
    static JSClassExoticMethods listMethods = { .get_own_property = listProperty, .get_own_property_names = listNames };
    Scripts *scripts = calloc(1, sizeof *scripts);
    if (!scripts) return NULL;
    scripts->runtime = JS_NewRuntime3(host->machine);
    if (!scripts->runtime) { free(scripts); return NULL; }
    JS_SetMemoryLimit(scripts->runtime, host->memory);
    JS_SetGCThreshold(scripts->runtime, host->tidiesFrom ? host->tidiesFrom : host->memory / 4);      // a page that makes much looks through it again and again otherwise, and finds next to nothing while it comes
    JS_SetMaxStackSize(scripts->runtime, STACK_BYTES);
    JSContext *context = scripts->context = JS_NewContext(scripts->runtime);
    if (!context) { JS_FreeRuntime(scripts->runtime); free(scripts); return NULL; }
    scripts->document = document;
    scripts->host = *host;
    scripts->files = host->files;
    snprintf(scripts->address, sizeof scripts->address, "%s", address);
    scripts->messageTeller = JS_UNDEFINED;
    scripts->windowID = scripts->lastWindowID = 1;
    if (parent) {
        scripts->windowID = ++rootScripts(parent)->lastWindowID;
        scripts->parent = parent;
        scripts->next = parent->children;
        parent->children = scripts;
    }
    scripts->protos = JS_NewObject(context);
    scripts->empty = JS_NewString(context, "");
    scripts->watcher = scripts->answer = scripts->teller = scripts->windowTeller = scripts->reporter = scripts->clock = scripts->importMap = scripts->listKinds[0] = scripts->listKinds[1] = JS_UNDEFINED;
    JS_SetContextOpaque(context, scripts);
    JS_NewClassID(scripts->runtime, &scripts->nodeClass);
    JS_NewClassID(scripts->runtime, &scripts->listClass);
    JS_NewClass(scripts->runtime, scripts->nodeClass, &(JSClassDef){ .class_name = "Node" });
    JS_NewClass(scripts->runtime, scripts->listClass, &(JSClassDef){ .class_name = "NodeList", .finalizer = endList, .exotic = &listMethods });
    JS_SetInterruptHandler(scripts->runtime, isInterrupted, scripts);
    JS_SetModuleLoaderFunc(scripts->runtime, nameOfModule, loadModule, scripts);
    JS_SetHostPromiseRejectionTracker(scripts->runtime, noteRejection, scripts);
    JS_AddPerformance(context);
    scripts->top = makeElement(document, "#document");

    JSValue global = JS_GetGlobalObject(context), native = JS_NewObject(context), members[3];
    static const struct { const char *name; const JSCFunctionListEntry *list; int count; } parts[] = { { "node", nodeMembers, sizeof nodeMembers / sizeof *nodeMembers }, { "element", elementMembers, sizeof elementMembers / sizeof *elementMembers }, { "list", listMembers, 1 } };
    JS_SetPropertyFunctionList(context, native, natives, sizeof natives / sizeof *natives);
    addBoards(context, native);
    addWasm(context, native);
    for (int index = 0; index < 3; index++) { members[index] = JS_NewObject(context); JS_SetPropertyFunctionList(context, members[index], parts[index].list, parts[index].count); JS_SetPropertyStr(context, native, parts[index].name, members[index]); }
    JS_SetPropertyStr(context, native, "protos", JS_DupValue(context, scripts->protos));
    JS_SetPropertyStr(context, native, "streamsFetch", JS_NewBool(context, host->pullFetchingIn || host->pullFetching));
    JS_SetPropertyStr(context, native, "referrer", JS_NewString(context, host->referrer ? host->referrer : ""));
    JS_SetPropertyStr(context, native, "document", objectFor(scripts, scripts->top));
    enter(scripts);
    JSValue function = readPageScript(context, host), values[] = { native, global };
    JSValue result = JS_IsException(function) ? JS_EXCEPTION : JS_Call(context, function, JS_UNDEFINED, 2, (JSValueConst *)values);
    if (JS_IsException(result)) { // it does not belong to the page, so it is not its business either
        JSValue problem = JS_GetException(context), stack = JS_GetPropertyStr(context, problem, "stack");
        const char *text = JS_ToCString(context, problem), *trace = JS_ToCString(context, stack);
        char note[1024];
        snprintf(note, sizeof note, "error: Page.js: %s\n%s", text ? text : "", trace ? trace : "");
        host->note(note);
        if (text) JS_FreeCString(context, text);
        if (trace) JS_FreeCString(context, trace);
        JS_FreeValue(context, stack);
        JS_FreeValue(context, problem);
        scripts->isStopped = 1;
    }
    JS_FreeValue(context, result);
    JS_FreeValue(context, function);
    JS_FreeValue(context, native);
    JS_FreeValue(context, global);
    leave(scripts);
    collectScripts(scripts);
    return scripts;
}
Scripts *startScripts(Document *document, const char *address, const ScriptHost *host) { return startScriptsIn(NULL, document, address, host); }



// Child hosts must be supplied explicitly: storage, cookies and requests belong to their document,
// not to the embedding page. No JavaScript value is shared between these runtimes.
Scripts *startChildScripts(Scripts *parent, Document *document, const char *address, const ScriptHost *host) {
    if (!parent || parent->isStopped || parent->isEnding || !document || !address || !host || host->files) return NULL;
    Scripts *root = parent;
    while (root->parent) root = root->parent;
    for (Scripts *one = root; one;) {
        if (one->document == document) return NULL;
        if (one->children) { one = one->children; continue; }
        while (one != root && !one->next) one = one->parent;
        one = one == root ? NULL : one->next;
    }
    if (root->lastWindowID == UINT32_MAX) return NULL;
    return startScriptsIn(parent, document, address, host);
}

Scripts *startFrameScripts(Scripts *parent, Node *frame, Document *document, const char *address, const ScriptHost *host) {
    if (!parent || !frame || strcmp(frame->name, "iframe") || !isInDocument(parent->document, frame)) return NULL;
    for (Scripts *child = parent->children; child; child = child->next) if (child->frame == frame) return NULL;
    Scripts *child = startChildScripts(parent, document, address, host);
    if (child) child->frame = frame;
    return child;
}

void endScripts(Scripts *scripts) {
    if (!scripts) return;
    JSContext *context = scripts->context;
    JSValue *const kept[] = { &scripts->protos, &scripts->watcher, &scripts->answer, &scripts->teller, &scripts->windowTeller, &scripts->reporter, &scripts->clock, &scripts->importMap, &scripts->empty, &scripts->listKinds[0], &scripts->listKinds[1] };
    scripts->isEnding = scripts->isStopped = 1;
    if (scripts->host.endFetchingIn) scripts->host.endFetchingIn(scripts);
    JS_FreeValue(context, scripts->messageTeller);
    while (scripts->messages) { WindowMessage *message = scripts->messages; scripts->messages = message->next; free(message); }
    while (scripts->children) endScripts(scripts->children);
    if (scripts->parent) {
        Scripts **place = &scripts->parent->children;
        while (*place && *place != scripts) place = &(*place)->next;
        if (*place) *place = scripts->next;
    }
    for (int index = 0; index < scripts->wrappedCount; index++) {
        Node *node = scripts->wrapped[index];
        if (node->kind == NodeElement && strcmp(node->name, "video") == 0) closeVideo(scripts, node);
        JSValue object = JS_MKPTR(JS_TAG_OBJECT, node->script);
        node->script = NULL;
        JS_SetOpaque(object, NULL);
        JS_FreeValue(context, object);
    }
    for (size_t index = 0; index < sizeof kept / sizeof *kept; index++) JS_FreeValue(context, *kept[index]);
    if (!scripts->parent) endSounds();
    endBoards(context);
    endWasm(context);
    free(scripts->wrapped);
    for (int number = 0; number < REALMS; number++) if (scripts->realms[number]) JS_FreeContext(scripts->realms[number]);
    JS_FreeContext(context);
    JS_FreeRuntime(scripts->runtime);
    freeWasm(scripts->wasm);
    for (ScriptFile *file = scripts->files; file; file = file->next) free(file->text);      // the rest of them is the document's
    freeBuffer(&scripts->written);
    free(scripts);
}

int tellScripts(Scripts *scripts, Node *node, const char *kind, const ScriptEvent *event) {
    if (!scripts || scripts->isStopped) return 0;
    JSContext *context = scripts->context;
    while (node && (!isElement(node) || !node->name[0])) node = node->parent;      // of what style sheets have put in
    JSValue values[] = { objectFor(scripts, node), JS_NewString(context, kind), JS_NewNumber(context, event->x), JS_NewNumber(context, event->y), JS_NewInt32(context, event->button), JS_NewInt32(context, event->clicks), JS_NewInt32(context, event->modifiers),
                         event->key ? JS_NewString(context, event->key) : JS_UNDEFINED, event->code ? JS_NewString(context, event->code) : JS_UNDEFINED, event->text ? JS_NewString(context, event->text) : JS_UNDEFINED, JS_NewNumber(context, event->down), objectFor(scripts, event->other) };
    int goesOn = callForTruth(scripts, scripts->teller, 12, values);
    if (scripts->document->hasNewScripts) collectScripts(scripts);
    return !goesOn;
}

int tellWindow(Scripts *scripts, const char *kind) {
    if (!scripts || scripts->isStopped) return 0;
    JSValue values[] = { JS_NewString(scripts->context, kind), JS_UNDEFINED, JS_UNDEFINED };
    int goesOn = callForTruth(scripts, scripts->windowTeller, 3, values);
    if (scripts->document->hasNewScripts) collectScripts(scripts);
    return !goesOn;
}

int runScripts(Scripts *scripts) {
    if (!scripts || scripts->isStopped) return -1;
    if (scripts->document->hasNewScripts) collectScripts(scripts);
    // Those that others have put in, and those that do not mind when, as soon as they are here,
    // though not before what is written in the page in front of them.
    int hasWaiting = 0;
    for (Entry *entry = scripts->entries; entry; entry = entry->next) {
        if (!entry->isDone && !entry->isAsync && !entry->isLate && scripts->stage == StageScripts) break;
        if (entry->isDone || (entry->file && entry->file->state < FileHere)) continue;
        if (entry->isAsync) { runEntry(scripts, entry); return 0; }
    }
    if (scripts->stage == StageScripts) for (int isLate = 0; isLate < 2 && !hasWaiting; isLate++) for (Entry *entry = scripts->entries; entry; entry = entry->next) {
        if (entry->isDone || entry->isAsync || entry->isLate != isLate) continue;
        if (entry->file && entry->file->state < FileHere) { hasWaiting = 1; break; }
        runEntry(scripts, entry);
        return 0;
    }
    if (scripts->stage == StageScripts && !hasWaiting) {
        scripts->stage = StageReady;
        tellWindow(scripts, "interactive");
        tellWindow(scripts, "DOMContentLoaded");
        return 0;
    }
    if (scripts->stage != StageScripts) for (Entry *entry = scripts->entries; entry; entry = entry->next) {
        if (entry->isDone || (entry->file && entry->file->state < FileHere)) continue;
        runEntry(scripts, entry);       // modules that were put in later
        return 0;
    }
    if (scripts->messages) {
        WindowMessage *message = scripts->messages;
        scripts->messages = message->next;
        if (!scripts->messages) scripts->lastMessage = NULL;
        scripts->messageBytes -= message->length;
        JSValue value = JS_ReadObject(scripts->context, message->bytes, message->length, JS_READ_OBJ_REFERENCE);
        free(message);
        if (JS_IsException(value)) complain(scripts);
        else if (JS_IsFunction(scripts->context, scripts->messageTeller)) JS_FreeValue(scripts->context, call(scripts, scripts->messageTeller, 1, &value));
        else JS_FreeValue(scripts->context, value);
        return 0;
    }
    if (scripts->wantsLook) { scripts->wantsLook = 0; tellWindow(scripts, "look"); return 0; }
    JSValue isHeld = JS_NewBool(scripts->context, scripts->document->holdsFrames), pause = call(scripts, scripts->clock, 1, &isHeld);
    double milliseconds = -1;
    if (JS_IsNumber(pause)) JS_ToFloat64(scripts->context, &milliseconds, pause);
    JS_FreeValue(scripts->context, pause);
    if (scripts->document->hasNewScripts || scripts->wantsLook) return 0;
    return !(milliseconds >= 0) || milliseconds > 1e9 ? -1 : (int)milliseconds;
}

int areScriptsDone(const Scripts *scripts) {
    if (!scripts || scripts->isStopped) return 1;
    if (scripts->stage == StageScripts) return 0;
    for (const Entry *entry = scripts->entries; entry; entry = entry->next) if (!entry->isDone) return 0;
    return 1;
}

int areOwnScriptsDone(const Scripts *scripts) { return !scripts || scripts->isStopped || scripts->stage != StageScripts; }

ScriptFile *scriptFiles(Scripts *scripts) { return scripts && !scripts->isStopped ? scripts->files : NULL; }

void tellPicture(Scripts *scripts, const Image *image) {
    const char *kind = image->state == ImageHere ? "load" : "error";
    if (!scripts || scripts->isStopped) return;
    int count = scripts->wrappedCount;
    for (int index = 0; index < count; index++) if (scripts->wrapped[index]->image == image && scripts->wrapped[index]->script) tellNode(scripts, scripts->wrapped[index], kind);
    for (Node *node = scripts->document->root; node; node = nodeAfter(node, scripts->document->root)) if (node->image == image && !node->script && attributeOf(node, image->state == ImageHere ? "onload" : "onerror")) tellNode(scripts, node, kind);
}

void streamAnswerScripts(Scripts *scripts, int number, enum ScriptFetchPhase phase, int status, const char *where, const char *headers, const char *body, size_t length) {
    if (!scripts || scripts->isStopped) return;
    JSContext *context = scripts->context;
    JSValue values[] = { JS_NewInt32(context, number), JS_NewInt32(context, status), JS_NewString(context, where), JS_NewString(context, headers), body ? JS_NewUint8ArrayCopy(context, (const uint8_t *)body, length) : JS_NULL, JS_NewInt32(context, phase) };
    JS_FreeValue(context, call(scripts, scripts->answer, 6, values));
}

void answerScripts(Scripts *scripts, int number, int status, const char *where, const char *headers, const char *body, size_t length) {
    streamAnswerScripts(scripts, number, ScriptFetchWhole, status, where, headers, body, length);
}

void moveScripts(Scripts *scripts, const char *where, const char *kind) {
    if (!scripts || scripts->isStopped) return;
    JSContext *context = scripts->context;
    JSValue values[] = { JS_NewString(context, kind), JS_UNDEFINED, JS_NewString(context, scripts->address) };
    snprintf(scripts->address, sizeof scripts->address, "%s", where);
    callForTruth(scripts, scripts->windowTeller, 3, values);
}

void lookAgain(Scripts *scripts) { if (scripts) scripts->wantsLook = 1; }

// `javascript:` in a link.
void runLink(Scripts *scripts, const char *text) {
    if (!scripts || scripts->isStopped) return;
    Buffer code = { 0 };
    addToBuffer(&code, "", 0);
    for (; *text; text++) {
        char digits[3] = { text[0] == '%' ? text[1] : 0, 0, 0 };
        if (digits[0] && isxdigit((unsigned char)text[1]) && isxdigit((unsigned char)text[2])) { digits[1] = text[2]; char byte = (char)strtoul(digits, NULL, 16); addToBuffer(&code, &byte, 1); text += 2; }
        else addToBuffer(&code, text, 1);
    }
    runText(scripts, &(Entry){ .name = "link" }, code.bytes, code.length);
    freeBuffer(&code);
}
