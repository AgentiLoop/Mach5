// Machine code for busy scripts, on top of QuickJS: this is the end of the copy of quickjs.c that Tools/addjit.py makes.
//
// A function that is called or loops often enough is translated, for 64-bit Arm. Its machine code works on the
// interpreter's own frame: the same variables, the same stack, whose depth is known at every instruction. So it can stop
// before any instruction, put on that stack what it still has in registers, and let the interpreter go on there; that is
// what happens with whatever it does not expect. At the next jump the interpreter comes back to it.
//
// What an instruction does is QuickJS's own source, as a function (JitCases.h), unless there is a faster way here. Those
// ways expect something: numbers that are integers, a property where it was the last time, an array. If it is something
// else, the instruction gets another `way` and the function is translated again.
#include <stddef.h>

typedef struct JitFrame {
    JSStackFrame *sf;
    JSContext *ctx, *caller_ctx;
    JSRuntime *rt;
    JSFunctionBytecode *b;
    JSObject *function;
    JSValueConst this_obj, new_target;
    int argc, flags;
    JSValueConst *argv;
    JSValue *stack, *sp;        // where the interpreter's stack begins; and how far it goes when the machine code stops
    uint8_t *pc;                // and where that was
    void *out;                  // how the machine code is left
    uint64_t isCalled;          // by other machine code, not by the interpreter
    uint64_t isFilled;          // called ones fill in most of this, and their JSStackFrame, only before somebody else may look
    uint64_t unset[2];          // variables that are not in memory yet, as nothing was put into them: undefined; and before their `let`
} JitFrame;

// What machine code that is called has on the processor's stack. Behind it: room for the arguments, which are used where the
// caller has them, the variables, the stack, and what closures have of the variables.
typedef struct { JitFrame frame; JSAsyncFunctionState state; } JitCalled;

#include "JitCases.h"

#ifdef JIT_LEARN
// While Tools/learnjit.py tries this out: X51_JIT_WITHOUT names fast ways to leave out (0: calls from machine code to machine
// code), and X51_JIT_REACH a file that is told which ways have been gone, as "opcode way times".
static uint64_t jitReached[256][256];
static uint8_t jitLeftOut[256];
#define JIT_KNOWS(opcode) (jitKnows[opcode] && !jitLeftOut[opcode])
__attribute__((constructor)) static void jitReadWishes(void)
{
    const char *text = getenv("X51_JIT_WITHOUT");
    char *end;
    for (; text && *text; text = *end ? end + 1 : end) { long opcode = strtol(text, &end, 10); if (end == text) return; if (opcode >= 0 && opcode < 256) jitLeftOut[opcode] = 1; }
}
__attribute__((destructor)) static void jitTellReached(void)
{
    const char *path = getenv("X51_JIT_REACH");
    FILE *file = path ? fopen(path, "a") : NULL;
    if (!file) return;
    for (int opcode = 0; opcode < 256; opcode++) for (int way = 0; way < 256; way++) if (jitReached[opcode][way]) fprintf(file, "%d %d %llu\n", opcode, way, (unsigned long long)jitReached[opcode][way]);
    fclose(file);
}
#else
#define JIT_KNOWS(opcode) jitKnows[opcode]
#endif

#if !defined(__aarch64__) || JS_NAN_BOXING || !JIT_KNOWS_QUICKJS || defined(QJS_ENABLE_REF_COUNT_SATURATION) || defined(JIT_OFF)
static no_inline JitPlace jitEnter(JSStackFrame *sf, JSValue *sp, uint8_t *pc, JSContext *caller_ctx, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags)
{
    JSFunctionBytecode *b = JS_VALUE_GET_OBJ(sf->cur_func)->u.func.function_bytecode;
    b->jit_heat = INT32_MIN;
    return (JitPlace){ sp, pc };
}
static void jitForget(JSRuntime *rt, JSFunctionBytecode *b) {}
static void jitObjectChanges(JSRuntime *rt, JSObject *p) {}
static void jitForgetShape(JSRuntime *rt, JSShape *sh) {}
static void jitDropIterator(JSRuntime *rt) {}
#else

_Static_assert(sizeof(JSValue) == 16 && offsetof(JSValue, tag) == 8 && sizeof(JSProperty) == 16 && sizeof(JSShapeProperty) == 8 && offsetof(JitCalled, frame) == 0 && offsetof(JSRuntime, stack_limit) < 30000 && offsetof(JSRuntime, current_stack_frame) < 30000, "as the instructions here expect");
_Static_assert(JS_PROP_TMASK == 3 << 4 && JS_PROP_C_W_E == 7 && JS_TAG_INT == 0 && JS_TAG_BOOL == 1 && JS_TAG_UNDEFINED == 3 && JS_TAG_FLOAT64 == 8 && JS_TAG_OBJECT == -1, "as the instructions here expect");

// MARK: - What is kept of a translated function

enum { WayIntegers = 0, WayNumbers = 1, WayQuickJS = 255 };    // of an instruction; for arrays: the class of the typed array
// Of a property: by the object's shape; by its place in any shape; by the shape, but what comes may be new; and by a shape that
// is another one again and again, so nothing is made for it.
enum { WaySlot = 0, WayGuess = 1, WayHeld = 2, WayLoose = 3 };
// Of a call: a function; Math.imul; others of Math, which give a whole number, or with WAY_REAL any; a DataView's, + the kind of
// number (KIND_OF_VIEW). Far: Uint32 that has been 2^31 or more.
#define WAY_REAL 0x10
enum { WayFloor = 2, WayCeil, WayTrunc, WayAbs, WayMin, WayMax, WaySqrt = 8 | WAY_REAL };
enum { WayCall = 0, WayImul = 1, WayGetView = 0x40, WayGetFar = 0x60, WaySetView = 0x80 };
#define KIND_OF_VIEW(class) ((class) - JS_CLASS_UINT8C_ARRAY)
#define MOST_TRANSLATIONS 200           // of a function: later ones wait longer (jitLearn, jitLookAgain)
enum { StoppedHere = 0, StoppedByException = 1, StoppedByGuess = 2 };

// Where a property is in objects of a shape: at (their properties & mask) + add. So it can also be one of an object they inherit
// from. The shape is not held: whoever changes or frees it, or changes such an object, says so first (Tools/addjit.py).
typedef struct { JSShape *shape; uintptr_t mask, add; } JitSlot;
#define GLOBAL_SLOT 1                       // as mask: at add there is a global variable
enum { InChain = 1, HasGlobals = 2 };       // of an object: what is remembered of it

// A shape that offsets in machine code are made for. When that shape changes or is no more, it is NULL and stays so: then the
// function has to be translated again. isChain: something was found in what the objects inherit from.
typedef struct { JSShape *shape; uint64_t isChain; } JitShape;
#define MOST_FIXED 60           // translations: later ones remember shapes only in slots, which can be filled again

// A function that is inside another: `place` is the call it was; its slots are copies, from slotBase on.
typedef struct { JSFunctionBytecode *function; uint32_t place, slotBase; } JitInside;      // function NULL: it is no more

typedef struct JitCode {
    struct JitCode *next, *previous;        // of all there are; or of those that have been replaced, which somebody may still be running
    uint8_t *code;
    size_t codeBytes;
    uint32_t *entries;          // for each place in the bytecode where a jump leads: where its machine code is
    uint16_t *depths;           // and how much is on the stack there
    uint32_t *guesses;          // for each instruction with a property: where in the object it was
    JitSlot *slots;             // likewise; guesses has their numbers, one behind its own
    uint32_t slotCount, ownSlots;       // and behind its own those of functions that are inside
    JitInside *guards;                  // those functions
    JitShape *shapes;
    uint32_t shapeCount, hasDeadShape;
    uint32_t refreshes;
    uint32_t guardCount, readyCount;    // readyCount: of the calls in it that could be inside when it was translated
    uint8_t *ways, *misses;     // of each instruction
    uint8_t *arrayClasses;      // of each variable: the class of the typed array it was the last time
    uint8_t *madeWays;          // the ways its machine code goes; `ways` may have learned more since
    int translations, stops;
    uint32_t entered, looks;
    uint8_t isStale, usesArguments;
    uint64_t watched[4];        // a bit for each shape in slots and shapes, and perhaps for others: most code has nothing of one that goes
} JitCode;

#ifdef __APPLE__
#include <sys/mman.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>
static void *jitTakeCode(JSRuntime *rt, const uint32_t *code, size_t bytes)
{
    void *place = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (place == MAP_FAILED) return NULL;
    pthread_jit_write_protect_np(0);
    memcpy(place, code, bytes);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(place, bytes);
    return place;
}
static void jitGiveCode(JSRuntime *rt, void *code, size_t bytes) { munmap(code, bytes); }
#else
// X51 runs what is in a program's own memory, its heap, but not in shares, where much of a large page's is (Machine.c). The processor has to be told that there is something new.
static void jitSeeCode(void *place, size_t bytes)
{
    uint64_t kind;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(kind));
    uintptr_t dataLine = 4u << (kind >> 16 & 15), codeLine = 4u << (kind & 15), end = (uintptr_t)place + bytes;
    for (uintptr_t at = (uintptr_t)place & ~(dataLine - 1); at < end; at += dataLine) __asm__ volatile("dc cvau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t at = (uintptr_t)place & ~(codeLine - 1); at < end; at += codeLine) __asm__ volatile("ic ivau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish; isb" ::: "memory");
}
static void *jitTakeCode(JSRuntime *rt, const uint32_t *code, size_t bytes)
{
    char *place = malloc(bytes);
    if (!place) return NULL;
    memcpy(place, code, bytes);
    jitSeeCode(place, bytes);
    return place;
}
static void jitGiveCode(JSRuntime *rt, void *code, size_t bytes) { free(code); }
#endif

static void jitWatchNoMore(JSRuntime *rt, JitCode *jit, uint32_t bit);
static void jitEndWatching(JSRuntime *rt);
static void jitGiveBack(JSRuntime *rt, JitCode *jit)
{
    for (uint32_t bit = 0; bit < 256; bit++) if (jit->watched[bit / 64] >> bit % 64 & 1) jitWatchNoMore(rt, jit, bit);
    if (jit->code) jitGiveCode(rt, jit->code, jit->codeBytes);
    js_free_rt(rt, jit->entries);
    js_free_rt(rt, jit->depths);
    js_free_rt(rt, jit->guesses);
    js_free_rt(rt, jit->slots);
    js_free_rt(rt, jit->guards);
    js_free_rt(rt, jit->shapes);
    js_free_rt(rt, jit->ways);
    js_free_rt(rt, jit->madeWays);
    js_free_rt(rt, jit->arrayClasses);
    js_free_rt(rt, jit->misses);
    js_free_rt(rt, jit);
}

static void jitUnlink(JSRuntime *rt, JitCode *jit)
{
    if (jit->previous) jit->previous->next = jit->next; else if (rt->jit_codes == jit) rt->jit_codes = jit->next;
    if (jit->next) jit->next->previous = jit->previous;
    jit->next = jit->previous = NULL;
}
// Those that were replaced. Nobody is in the middle of one when no function runs.
static void jitEndDead(JSRuntime *rt)
{
    while (rt->jit_dead) { JitCode *jit = rt->jit_dead; rt->jit_dead = jit->next; jitGiveBack(rt, jit); }
}

static void coreForget(JSRuntime *rt, JSFunctionBytecode *b);
static void jitForget(JSRuntime *rt, JSFunctionBytecode *b)
{
    coreForget(rt, b);
    if (b->jit) { jitUnlink(rt, b->jit); jitGiveBack(rt, b->jit); }
    b->jit = NULL;
    b->jit_call = NULL;
    for (int isDead = 0; isDead < 2; isDead++) for (JitCode *jit = isDead ? rt->jit_dead : rt->jit_codes; jit; jit = jit->next)
        for (uint32_t index = 0; index < jit->guardCount; index++) if (jit->guards[index].function == b) jit->guards[index].function = NULL;
    if (!rt->current_stack_frame) jitEndDead(rt);
    if (!rt->jit_codes && !rt->jit_dead) jitEndWatching(rt);
}

// It expects something wrong: the next to come here translates it again.
static void jitIsStale(JSFunctionBytecode *b, JitCode *jit)
{
    jit->isStale = 1;
    b->jit_is_short = 0;
    b->jit_call = NULL;
}

// MARK: - What is remembered of shapes

static uint32_t jitWatchBit(const JSShape *shape) { return (uint32_t)((uint64_t)(uintptr_t)shape * 0x9E3779B97F4A7C15u >> 56); }
// The code that has shapes with a bit: some shapes go all the time, and most code has nothing of them. Lost: no memory for that, so all code is looked through.
typedef struct JitWatchers { JitCode **codes; uint32_t count, room; } JitWatchers;
static void jitWatch(JSRuntime *rt, JitCode *jit, const JSShape *shape)
{
    uint32_t bit = shape ? jitWatchBit(shape) : 0;
    if (!shape || jit->watched[bit / 64] >> bit % 64 & 1) return;
    jit->watched[bit / 64] |= (uint64_t)1 << bit % 64;
    if (!rt->jit_watchers && !(rt->jit_watchers = js_mallocz_rt(rt, 256 * sizeof *rt->jit_watchers))) { rt->jit_lost = 1; return; }
    JitWatchers *these = &rt->jit_watchers[bit];
    if (these->count == these->room) {
        JitCode **larger = js_realloc_rt(rt, these->codes, (these->room * 2 + 8) * sizeof *larger);
        if (!larger) { rt->jit_lost = 1; return; }
        these->codes = larger;
        these->room = these->room * 2 + 8;
    }
    these->codes[these->count++] = jit;
}
static void jitWatchAll(JSRuntime *rt, JitCode *jit)
{
    for (uint32_t index = 0; index < jit->slotCount; index++) jitWatch(rt, jit, jit->slots[index].shape);
    for (uint32_t index = 0; index < jit->shapeCount; index++) jitWatch(rt, jit, jit->shapes[index].shape);
}
static void jitWatchNoMore(JSRuntime *rt, JitCode *jit, uint32_t bit)
{
    jit->watched[bit / 64] &= ~((uint64_t)1 << bit % 64);
    JitWatchers *these = rt->jit_watchers ? &rt->jit_watchers[bit] : NULL;
    for (uint32_t index = these ? these->count : 0; index-- > 0;) if (these->codes[index] == jit) { these->codes[index] = these->codes[--these->count]; break; }
}

static void jitEndWatching(JSRuntime *rt)       // when there is no code
{
    if (rt->jit_watchers) for (uint32_t bit = 0; bit < 256; bit++) js_free_rt(rt, rt->jit_watchers[bit].codes);
    js_free_rt(rt, rt->jit_watchers);
    rt->jit_watchers = NULL;
    rt->jit_lost = 0;
}

static void jitForgetIn(JSRuntime *rt, JitCode *jit, uint32_t bit, const JSShape *sh)
{
    int isLeft = 0;         // another with this bit
    for (uint32_t index = 0; index < jit->slotCount; index++) {
        JSShape **one = &jit->slots[index].shape;
        if (*one == sh) *one = NULL; else if (*one && jitWatchBit(*one) == bit) isLeft = 1;
    }
    for (uint32_t index = 0; index < jit->shapeCount; index++) {
        JSShape **one = &jit->shapes[index].shape;
        if (*one == sh) { *one = NULL; jit->hasDeadShape = 1; } else if (*one && jitWatchBit(*one) == bit) isLeft = 1;
    }
    if (!isLeft) jitWatchNoMore(rt, jit, bit);
}

static void jitForgetShape(JSRuntime *rt, JSShape *sh)
{
    uint32_t bit = jitWatchBit(sh);
    sh->jit_watched = 0;
    if (rt->jit_lost) {
        for (int isDead = 0; isDead < 2; isDead++) for (JitCode *jit = isDead ? rt->jit_dead : rt->jit_codes; jit; jit = jit->next)
            if (jit->watched[bit / 64] >> bit % 64 & 1) jitForgetIn(rt, jit, bit, sh);
    } else if (rt->jit_watchers) for (uint32_t index = rt->jit_watchers[bit].count; index-- > 0;) jitForgetIn(rt, rt->jit_watchers[bit].codes[index], bit, sh);
}

// Whether objects of this shape inherit from p.
static int inheritsFrom(const JSShape *shape, const JSObject *p)
{
    for (const JSObject *one = shape->proto; one; one = one->shape ? one->shape->proto : NULL) if (one == p) return 1;      // one without a shape is being freed
    return 0;
}

static void jitObjectChanges(JSRuntime *rt, JSObject *p)
{
    if (rt->jit_only_made) return;
    if (p->jit_in_chain) {
        int isInherited = p->jit_in_chain & InChain, isGlobal = p->jit_in_chain & HasGlobals;
        p->jit_in_chain = 0;
        for (int isDead = 0; isDead < 2; isDead++) for (JitCode *jit = isDead ? rt->jit_dead : rt->jit_codes; jit; jit = jit->next) {
            for (uint32_t index = 0; index < jit->slotCount; index++) {
                JitSlot *slot = &jit->slots[index];
                if (slot->shape && (slot->mask == GLOBAL_SLOT ? isGlobal : !slot->mask && isInherited && inheritsFrom(slot->shape, p))) slot->shape = NULL;
            }
            if (isInherited) for (uint32_t index = 0; index < jit->shapeCount; index++) {
                JitShape *cell = &jit->shapes[index];
                if (cell->isChain && cell->shape && inheritsFrom(cell->shape, p)) { cell->shape = NULL; jit->hasDeadShape = 1; }
            }
        }
    }
    // One that others have, too, stays as it is: the object gets another.
    if (p->shape->jit_watched && (!p->shape->is_hashed || JS_REF_COUNT(p->shape) == 1)) jitForgetShape(rt, p->shape);
}

// Where an object of this shape has a property itself.
static int jitFindInShape(JSShape *shape, JSAtom atom, int isPut, JitSlot *slot)
{
    const JSShapeProperty *properties = get_shape_prop(shape);
    for (int index = 0; index < shape->prop_count; index++) {
        if (properties[index].atom != atom) continue;
        if (properties[index].flags & JS_PROP_TMASK || (isPut && (properties[index].flags & JS_PROP_C_W_E) != JS_PROP_C_W_E)) return 0;
        *slot = (JitSlot){ shape, ~(uintptr_t)0, sizeof(JSProperty) * (size_t)index };
        return 1;
    }
    return 0;
}

// Whether something it was made for is no more. Then it is translated again, but not for each time.
static int jitIsOutdated(JSFunctionBytecode *b, JitCode *jit)
{
    if (!jit->hasDeadShape) return 0;
    if (!jit->isStale && ++jit->stops > jit->translations * jit->translations / 2) jitIsStale(b, jit);
    return 1;
}

static int jitRemember(JSContext *ctx, JSObject *object, JSAtom atom, int isPut, JitSlot *slot)    // whether it could
{
    JSProperty *property;
    JSShapeProperty *found = find_own_property(&property, object, atom);
    JSObject *holder = object;
    if (__JS_AtomIsTaggedInt(atom)) return 0;
    if (found) {
        if (found->flags & JS_PROP_TMASK || (isPut && (found->flags & JS_PROP_C_W_E) != JS_PROP_C_W_E)) return 0;
        *slot = (JitSlot){ object->shape, ~(uintptr_t)0, (uintptr_t)((char *)property - (char *)object->prop) };
    } else {
        // Exotic objects answer for names of their own, but arrays only for numbers.
        if (isPut || JS_AtomIsNumericIndex(ctx, atom) != 0) return 0;
        do {
            if (holder->is_exotic && !holder->fast_array) return 0;
            holder = holder->shape->proto;
            if (!holder) return 0;
            found = find_own_property(&property, holder, atom);
        } while (!found);
        if (found->flags & JS_PROP_TMASK) return 0;
        for (JSObject *one = object; one != holder;) { one = one->shape->proto; one->jit_in_chain |= InChain; }
        *slot = (JitSlot){ object->shape, 0, (uintptr_t)property };
    }
    object->shape->jit_watched = 1;
    return 1;
}

// MARK: - What the machine code calls

// for (const one of list), const [a, b] = list: where list is an Array and nobody has changed how those are gone through, there is
// one object for it that is used again and again, as nobody ever sees it. QuickJS's garbage collection begins without it, for it
// holds what a whole context has. It is one of QuickJS's own, so the interpreter can go on with it.
static void jitDropIterator(JSRuntime *rt)
{
    JSObject *p = rt->jit_iterator;
    rt->jit_iterator = NULL;
    if (p) JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, p));
}

// What an object has or inherits under this name, if that is a plain value. NULL: it is something else; undefined: nothing.
static const JSValue *jitLookUp(JSObject *p, JSAtom atom)
{
    static const JSValue nothing = { .tag = JS_TAG_UNDEFINED };
    for (JSObject *one = p; one; one = one->shape->proto) {
        JSProperty *property;
        JSShapeProperty *found = find_own_property(&property, one, atom);
        if (found) return found->flags & JS_PROP_TMASK ? NULL : &property->u.value;
        if (one->is_exotic && !one->fast_array) return NULL;
    }
    return &nothing;
}
static int isArrayNext(JSValueConst method)
{
    const JSObject *p = JS_VALUE_GET_TAG(method) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(method) : NULL;
    return p && p->class_id == JS_CLASS_C_FUNCTION && p->u.cfunc.cproto == JS_CFUNC_iterator_next && p->u.cfunc.c_function.iterator_next == js_array_iterator_next;
}
static JSArrayIteratorData *jitIterator(JSValueConst value)
{
    JSObject *p = JS_VALUE_GET_TAG(value) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(value) : NULL;
    return p && p->class_id == JS_CLASS_ARRAY_ITERATOR ? p->u.opaque : NULL;
}
// It is not needed any more: it is kept, or given back.
static void jitIteratorEnds(JSContext *ctx, JSValue value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    JSArrayIteratorData *it = p->u.opaque;
    if (ctx->rt->jit_iterator || JS_REF_COUNT(p) != 1 || p->shape->prop_count || it->kind != JS_ITERATOR_KIND_VALUE) { JS_FreeValue(ctx, value); return; }
    JSValue list = it->obj;
    it->obj = JS_UNDEFINED;
    ctx->rt->jit_iterator = p;
    JS_FreeValue(ctx, list);
}

static no_inline int jitForOfStart(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSContext *ctx = frame->ctx;
    JSObject *list = JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(sp[-1]) : NULL, *p = ctx->rt->jit_iterator, *usual = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY_ITERATOR]);
    if (!p || !list || list->class_id != JS_CLASS_ARRAY || p->shape->proto != usual) goto slowly;
    const JSValue *method = jitLookUp(list, JS_ATOM_Symbol_iterator), *next;
    const JSObject *how = method && JS_VALUE_GET_TAG(*method) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(*method) : NULL;
    if (!how || how->class_id != JS_CLASS_C_FUNCTION || how->u.cfunc.cproto != JS_CFUNC_generic_magic || how->u.cfunc.c_function.generic_magic != js_create_array_iterator || how->u.cfunc.magic != JS_ITERATOR_KIND_VALUE || how->u.cfunc.realm != ctx) goto slowly;
    next = jitLookUp(usual, JS_ATOM_next);
    if (!next || !isArrayNext(*next)) goto slowly;
    JSArrayIteratorData *it = p->u.opaque;
    ctx->rt->jit_iterator = NULL;
    it->obj = sp[-1];
    it->idx = 0;
    sp[-1] = JS_MKPTR(JS_TAG_OBJECT, p);
    sp[0] = js_dup(*next);
    sp[1] = JS_NewCatchOffset(ctx, 0);
    return 0;
slowly:
    return jitCases[opcode](frame, sp, pc, opcode);
}

static no_inline int jitForOfNext(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSValue *place = sp - 3 - pc[1];
    JSArrayIteratorData *it = jitIterator(place[0]);
    if (it && it->kind == JS_ITERATOR_KIND_VALUE && isArrayNext(place[1]) && JS_VALUE_GET_TAG(it->obj) == JS_TAG_OBJECT) {
        const JSObject *list = JS_VALUE_GET_OBJ(it->obj);
        if (list->class_id == JS_CLASS_ARRAY && list->fast_array && JS_VALUE_GET_TAG(list->prop[0].u.value) == JS_TAG_INT) {
            uint32_t length = (uint32_t)JS_VALUE_GET_INT(list->prop[0].u.value);
            if (it->idx < length && it->idx < list->u.array.count) {
                sp[0] = js_dup(list->u.array.u.values[it->idx++]);
                sp[1] = JS_FALSE;
                return 0;
            }
            if (it->idx >= length) {
                JSValue ended = place[0];
                place[0] = JS_UNDEFINED;
                sp[0] = JS_UNDEFINED;
                sp[1] = JS_TRUE;
                jitIteratorEnds(frame->ctx, ended);
                return 0;
            }
        }
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}

static no_inline int jitIteratorClose(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    if (jitIterator(sp[-3]) && isArrayNext(sp[-2])) {
        const JSValue *closes = jitLookUp(JS_VALUE_GET_OBJ(sp[-3]), JS_ATOM_return);
        if (closes && JS_VALUE_GET_TAG(*closes) == JS_TAG_UNDEFINED) {
            JS_FreeValue(frame->ctx, sp[-2]);
            jitIteratorEnds(frame->ctx, sp[-3]);
            return 0;
        }
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}

// OP_get_length: a typed array's is what a function of what it inherits from says, which most loops ask for each time.
static no_inline int jitLength(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSObject *object = JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(sp[-1]) : NULL;
    if (object && is_typed_array(object->class_id)) for (JSObject *one = object; one && (one == object || !one->is_exotic); one = one->shape->proto) {
        JSProperty *property;
        JSShapeProperty *found = find_own_property(&property, one, JS_ATOM_length);
        if (!found) continue;
        JSObject *getter = (found->flags & JS_PROP_TMASK) == JS_PROP_GETSET ? property->u.getset.getter : NULL;
        if (!getter || getter->class_id != JS_CLASS_C_FUNCTION || getter->u.cfunc.cproto != JS_CFUNC_getter || getter->u.cfunc.c_function.getter != js_typed_array_get_length) break;
        JSValue length = js_typed_array_get_length(frame->ctx, sp[-1]);
        JS_FreeValue(frame->ctx, sp[-1]);
        sp[-1] = length;
        return 0;
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}

static uint8_t jitReturn[] = { OP_return };     // for a call at a function's end: where the interpreter goes on with its result

// Before the interpreter, or whoever gives them back, looks at the variables.
static void jitSettle(JitFrame *frame)
{
    for (int kind = 0; kind < 2; kind++) for (uint64_t rest = frame->unset[kind]; rest; rest &= rest - 1) frame->sf->var_buf[__builtin_ctzll(rest)] = kind ? JS_UNINITIALIZED : JS_UNDEFINED;
    frame->unset[0] = frame->unset[1] = 0;
}

static int64_t jitRun(JitCode *jit, JitFrame *frame, uint32_t entry)
{
    typedef int64_t Enter(JitFrame *, void *, JSValue *, JSValue *, JSValue *, JSVarRef **);
    return ((Enter *)(void *)jit->code)(frame, jit->code + entry, frame->stack, frame->sf->var_buf, frame->sf->arg_buf, frame->function->u.func.var_refs);
}

// The machine code expected something else of the instruction it stopped at: from now on it is to expect this.
static void jitLearn(JitCode *jit, JitFrame *frame)
{
    const uint8_t *pc = frame->pc;
    const JSValue *sp = frame->sp;
    uint32_t place = (uint32_t)(pc - frame->b->byte_code_buf);
    uint8_t *way = &jit->ways[place], next = WayQuickJS;
    if (jit->isStale) return;
    int first, second = JS_TAG_INT, object = 0;
    if (*way != jit->madeWays[place]) { if (++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit); return; }      // it knows better already
    if (*way == WayQuickJS) return;
    switch (*pc) {
    case OP_get_array_el: case OP_get_array_el2: object = -2; break;
    case OP_put_array_el: object = -3; break;
    case OP_add: case OP_sub: case OP_mul: case OP_div: case OP_shl: case OP_sar: case OP_shr: case OP_and: case OP_or: case OP_xor:
    case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq:
        first = JS_VALUE_GET_TAG(sp[-2]); second = JS_VALUE_GET_TAG(sp[-1]);
        goto numbers;
    case OP_add_loc:
        first = JS_VALUE_GET_TAG(frame->sf->var_buf[pc[1]]); second = JS_VALUE_GET_TAG(sp[-1]);
        goto numbers;
    case OP_inc_loc: case OP_dec_loc:
        first = JS_VALUE_GET_TAG(frame->sf->var_buf[pc[1]]);
        goto numbers;
    case OP_inc: case OP_dec: case OP_post_inc: case OP_post_dec: case OP_neg: case OP_not:
        first = JS_VALUE_GET_TAG(sp[-1]);
    numbers:
        if (*way == WayIntegers && (first == JS_TAG_INT || first == JS_TAG_FLOAT64) && (second == JS_TAG_INT || second == JS_TAG_FLOAT64)) next = WayNumbers;
        break;
    case OP_call_method: case OP_tail_call_method:
        if (*way < WayFloor || *way > WayMax) break;
        if (*way <= WayTrunc && ++jit->misses[place] < 60) return;         // -0, or none: that happens
        next = *way | WAY_REAL;
        break;
    default: break;
    }
    if (object) {
        if (JS_VALUE_GET_TAG(sp[object]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[object + 1]) == JS_TAG_INT) {
            const JSObject *p = JS_VALUE_GET_OBJ(sp[object]);
            int class = p->class_id;
            if (class == (*way ? *way : JS_CLASS_ARRAY) && ++jit->misses[place] < 4) return;    // beyond its end: that happens
            if (*way && class != *way && !jit->misses[place]) { // it was only thought to be that
                jit->misses[place] = 1;
                next = class == JS_CLASS_ARRAY ? 0 : class >= JS_CLASS_UINT8C_ARRAY && class <= JS_CLASS_FLOAT64_ARRAY ? (uint8_t)class : WayQuickJS;
            }
            if (*way == 0 && class >= JS_CLASS_UINT8C_ARRAY && class <= JS_CLASS_FLOAT64_ARRAY && class < WayQuickJS) next = (uint8_t)class;
        }
    }
    if (*pc == OP_call_method && *way == WayGetView + KIND_OF_VIEW(JS_CLASS_UINT32_ARRAY)) next = WayGetFar;
    *way = jit->translations > MOST_TRANSLATIONS ? WayQuickJS : next;
    // A long function has much to learn, and is not translated for each of it.
    if (++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit);
}

// A property that is not where it was expected: looks where it is, and does what the instruction does. `place`: a JitSlot of the
// machine code's, which is `owner`, or with BY_GUESS where it was in the object.
#define BY_GUESS 0x100
#define JIT_NEW 1
static int jitProperty(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, void *place, JitCode *owner)
{
    int isGuess = opcode & BY_GUESS, isKept = 0;
    opcode &= ~BY_GUESS;
    JSValue object = sp[opcode == OP_put_field ? -2 : -1];
    JSProperty *property;
    JitCode *jit = frame->b->jit;
    uint32_t number = (uint32_t)(pc - frame->b->byte_code_buf);
    uint8_t *way = &jit->ways[number], *misses = &jit->misses[number];
    if (JS_VALUE_GET_TAG(object) == JS_TAG_OBJECT) {
        if (!isGuess) {
            JitSlot *slot = place;
            const JSShape *before = slot->shape;
            isKept = jitRemember(frame->ctx, JS_VALUE_GET_OBJ(object), get_u32(pc + 1), opcode == OP_put_field, slot);
            if (isKept) jitWatch(frame->ctx->rt, owner, slot->shape);
            if (isKept && before && before != slot->shape && (*way == WaySlot || *way == WayHeld)) {
                // Another kind of object comes here now: it is made for that one, unless they take turns.
                jit->hasDeadShape = 1;
                if (++*misses >= 4) { *misses = 0; *way = WayLoose; }
            }
        } else if (find_own_property(&property, JS_VALUE_GET_OBJ(object), get_u32(pc + 1))) *(uint32_t *)place = (uint32_t)(property - JS_VALUE_GET_OBJ(object)->prop);
    }
    // Objects of many shapes, or something that cannot be remembered.
    if (!jitIsOutdated(frame->b, jit) && *misses < 100 && ++*misses == 100 && jit->translations <= MOST_TRANSLATIONS && *way < WayQuickJS) {
        *misses = 0;
        if (!isKept || ((JitSlot *)place)->mask) { // not for what it only inherits
            *way = *way == WayGuess ? WayQuickJS : WayGuess;
            jitIsStale(frame->b, jit);
        }
    }
    int status = jitCases[opcode](frame, sp, pc, opcode);
    if (status || isKept || isGuess || opcode == OP_put_field || JS_VALUE_GET_TAG(sp[opcode == OP_get_field2 ? 0 : -1]) >= 0) return status;
    // Something new, which nobody else has: the machine code may have thought that it need not hold it.
    if (jit->ways[number] == WaySlot) { jit->ways[number] = WayHeld; jitIsStale(frame->b, jit); }
    return JIT_NEW;
}

// A function that is made. Those without a prototype of their own have the same two properties, so all but the first get them at
// once; and the name, which the next instruction (OP_set_name) would give it, too. *slot has their shape.
#define HAS_NAME 0x200
static int jitClosure(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner)
{
    JSContext *ctx = frame->ctx;
    int hasName = opcode & HAS_NAME, isShort = (opcode & 0xFF) == OP_fclosure8;
    JSValue function = frame->b->cpool[isShort ? pc[1] : get_u32(pc + 1)], made;
    JSFunctionBytecode *b = JS_VALUE_GET_PTR(function);
    JSVarRef **closures = frame->function->u.func.var_refs;
    JSAtom name = b->func_name;
    if (name == JS_ATOM_NULL) name = hasName ? get_u32(pc + (isShort ? 3 : 6)) : JS_ATOM_empty_string;
    frame->pc = pc + (isShort ? 2 : 5);
    frame->sp = sp;
    if (slot->shape && b->func_kind == JS_FUNC_NORMAL && !b->has_prototype) {
        JSProperty properties[2] = { { .u.value = js_int32(b->defined_arg_count) }, { .u.value = JS_AtomToString(ctx, name) } };
        if (JS_IsException(properties[1].u.value)) return -1;
        made = JS_NewObjectFromShape(ctx, js_dup_shape(slot->shape), JS_CLASS_BYTECODE_FUNCTION, properties);
        if (JS_IsException(made)) return -1;
        js_dup(function);
        made = js_closure2(ctx, made, b, closures, frame->sf);
        if (JS_IsException(made)) return -1;
        sp[0] = made;
        return 0;
    }
    made = js_closure(ctx, js_dup(function), closures, frame->sf);
    if (JS_IsException(made)) return -1;
    if (hasName && JS_DefineObjectName(ctx, made, get_u32(pc + (isShort ? 3 : 6)), JS_PROP_CONFIGURABLE) < 0) { JS_FreeValue(ctx, made); return -1; }
    JSShape *shape = JS_VALUE_GET_OBJ(made)->shape;
    const JSShapeProperty *properties = get_shape_prop(shape);
    if (b->func_kind == JS_FUNC_NORMAL && !b->has_prototype && shape->is_hashed && shape->prop_count == 2 && !shape->deleted_prop_count && properties[0].atom == JS_ATOM_length && properties[1].atom == JS_ATOM_name
        && properties[0].flags == JS_PROP_CONFIGURABLE && properties[1].flags == JS_PROP_CONFIGURABLE && shape->proto == JS_VALUE_GET_OBJ(ctx->function_proto)) {
        *slot = (JitSlot){ shape, ~(uintptr_t)0, 0 };
        shape->jit_watched = 1;
        jitWatch(ctx->rt, owner, shape);
    }
    sp[0] = made;
    return 0;
}

// The same for a global variable, which does not move as long as neither of the objects that have them changes.
static int jitGlobal(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner)
{
    JSContext *ctx = frame->ctx;
    JSObject *declared = JS_VALUE_GET_OBJ(ctx->global_var_obj), *others = JS_VALUE_GET_OBJ(ctx->global_obj);
    JSProperty *property;
    JSShapeProperty *found = find_own_property(&property, declared, get_u32(pc + 1));
    if (!found) found = find_own_property(&property, others, get_u32(pc + 1));
    if (found && !(found->flags & JS_PROP_TMASK) && !JS_IsUninitialized(property->u.value)) {
        *slot = (JitSlot){ others->shape, GLOBAL_SLOT, (uintptr_t)property };
        declared->jit_in_chain |= HasGlobals;
        others->jit_in_chain |= HasGlobals;
        others->shape->jit_watched = 1;
        jitWatch(ctx->rt, owner, others->shape);
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}

#if !JIT_KNOWS_CALLS
static void jitLookAgain(JSFunctionBytecode *b) { (void)b; }
#else
// MARK: - Which functions can be inside others

#define INLINE_DEPTH 3
#define INLINE_LENGTH 100           // bytes

// The method an instruction got the last time, if it is a function with machine code.
static JSFunctionBytecode *jitCalleeAt(const JitSlot *slots, const uint32_t *slotNumbers, uint32_t place)
{
    if (slotNumbers[place + 1] == UINT32_MAX) return NULL;      // nothing leads there
    const JitSlot *slot = &slots[slotNumbers[place + 1]];
    if (!slot->shape || slot->mask) return NULL;
    JSValue value = *(const JSValue *)slot->add;
    if (JS_VALUE_GET_TAG(value) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(value)->class_id != JS_CLASS_BYTECODE_FUNCTION) return NULL;
    JSFunctionBytecode *b = JS_VALUE_GET_OBJ(value)->u.func.function_bytecode;
    return b->jit && !b->jit->isStale ? b : NULL;
}

// Many functions begin with putting `this` into a variable: which, if it stays there. *place: what comes after that.
static int jitThisVariable(const JSFunctionBytecode *b, uint32_t *place)
{
    const uint8_t *code = b->byte_code_buf;
    int variable, size;
    if (b->byte_code_len < 4 || code[0] != OP_push_this) return -1;
    if (code[1] >= OP_put_loc0 && code[1] <= OP_put_loc3) { variable = code[1] - OP_put_loc0; size = 2; }
    else if (code[1] == OP_put_loc8) { variable = code[2]; size = 3; }
    else return -1;
    for (int at = size; at < b->byte_code_len; at += short_opcode_info(code[at]).size) {
        int opcode = code[at];
        if (((opcode >= OP_put_loc0 && opcode <= OP_put_loc3) && opcode - OP_put_loc0 == variable) || ((opcode >= OP_set_loc0 && opcode <= OP_set_loc3) && opcode - OP_set_loc0 == variable)
            || ((opcode == OP_put_loc8 || opcode == OP_set_loc8 || opcode == OP_inc_loc || opcode == OP_dec_loc || opcode == OP_add_loc) && code[at + 1] == variable)
            || ((opcode == OP_put_loc || opcode == OP_set_loc || opcode == OP_put_loc_check || opcode == OP_set_loc_uninitialized) && get_u16(code + at + 1) == variable)) return -1;
    }
    *place = (uint32_t)size;
    return variable;
}

// Whether it is short, without loops, and only does what has a way in machine code, which it has learned already.
static int jitCanInline(const JSFunctionBytecode *b, int count, int depth, const JSContext *realm)
{
    const JitCode *jit = b->jit;
    const uint8_t *code = b->byte_code_buf;
    uint32_t methods[8], methodCount = 0;
    if (!jit || jit->isStale || jit->usesArguments || depth >= INLINE_DEPTH || b->byte_code_len > INLINE_LENGTH || b->arg_count > count || b->var_count > 6 || b->var_ref_count || b->func_kind != JS_FUNC_NORMAL || b->realm != realm) return 0;
    for (int at = 0, next; at < b->byte_code_len; at = next) {
        int opcode = code[at];
        next = at + short_opcode_info(opcode).size;
        switch (opcode) {
        case OP_push_i32: case OP_push_i16: case OP_push_i8: case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2: case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7:
        case OP_undefined: case OP_null: case OP_push_false: case OP_push_true: case OP_push_this: case OP_return: case OP_return_undef: case OP_drop: case OP_dup:
        case OP_get_loc: case OP_get_loc8: case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: case OP_get_loc0_loc1: case OP_put_loc: case OP_put_loc8: case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3:
        case OP_get_arg: case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3: case OP_get_loc_check: case OP_set_loc_uninitialized:
            break;
        case OP_add: case OP_sub: case OP_mul: case OP_div: case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar: case OP_shr: case OP_not: case OP_neg: case OP_lnot: case OP_plus: case OP_get_array_el: case OP_put_array_el:
        case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq:
            if (jit->ways[at] == WayQuickJS) return 0;
            break;
        case OP_get_field: case OP_put_field: case OP_get_field2:
            if ((jit->ways[at] != WaySlot && jit->ways[at] != WayHeld) || jit->guesses[at + 1] == UINT32_MAX || !jit->slots[jit->guesses[at + 1]].shape) return 0;
            if (opcode == OP_get_field2) { if (methodCount == 8) return 0; methods[methodCount++] = (uint32_t)at; }
            break;
        case OP_call_method: case OP_tail_call_method: {
            if (!methodCount--) return 0;
            if (jit->ways[at] == WayQuickJS) return 0;
            if (jit->ways[at] != WayCall) break;
            const JSFunctionBytecode *callee = jitCalleeAt(jit->slots, jit->guesses, methods[methodCount]);
            if (!callee || !jitCanInline(callee, get_u16(code + at + 1), depth + 1, realm)) return 0;
            break;
        }
        case OP_goto8: case OP_if_true8: case OP_if_false8: if ((int8_t)code[at + 1] < 0) return 0; break;
        default: return 0;
        }
    }
    return 1;
}

// How many calls in a function could be inside of it; and how many slots and guards it needs more then.
static uint32_t jitReady(const JSFunctionBytecode *b, const JitCode *jit, uint32_t *slots, uint32_t *guards)
{
    uint32_t ready = 0;
    for (int at = 0; at < b->byte_code_len; at += short_opcode_info(b->byte_code_buf[at]).size) {
        if (b->byte_code_buf[at] != OP_get_field2 || (jit->ways[at] != WaySlot && jit->ways[at] != WayHeld)) continue;
        const JSFunctionBytecode *callee = jitCalleeAt(jit->slots, jit->guesses, (uint32_t)at);
        if (!callee || !jitCanInline(callee, 255, 0, b->realm)) continue;
        ready++;
        *slots += callee->jit->ownSlots;
        ++*guards;
        jitReady(callee, callee->jit, slots, guards);
    }
    return ready;
}

// Now and then: could more be inside by now? Those that run most are asked most.
static void jitLookAgain(JSFunctionBytecode *b)
{
    uint32_t slots = 0, guards = 0;
    JitCode *jit = b->jit;
    if (!jit || (++jit->looks > 32 && jit->looks % 32)) return;
    if (!jit->isStale && jit->looks > (uint32_t)jit->translations * 2 && jit->translations < MOST_TRANSLATIONS && jitReady(b, jit, &slots, &guards) > jit->readyCount) jitIsStale(b, jit);
}

// Machine code calls a function, but there is no time or no stack left, or too few arguments: as the interpreter does it.
static JSValue jitCallPlain(JSObject *function, JSValueConst this_obj, JSValue *argv, int argc, JSContext *caller_ctx)
{
    if (caller_ctx->interrupt_counter <= 0) {
        const JSValue caller = caller_ctx->rt->current_stack_frame->cur_func;
        jitLookAgain(function->u.func.function_bytecode);
        if (JS_VALUE_GET_TAG(caller) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(caller)->class_id == JS_CLASS_BYTECODE_FUNCTION) jitLookAgain(JS_VALUE_GET_OBJ(caller)->u.func.function_bytecode);
    }
    return JS_CallInternal(caller_ctx, JS_MKPTR(JS_TAG_OBJECT, function), this_obj, JS_UNDEFINED, argc, vc(argv), 0);
}

// A function that was called by machine code has stopped somewhere: the interpreter goes on with it, as it does with one that
// has waited. That gives back everything from its arguments on, so they come to where they are in front of the variables.
static JSValue jitFinish(JitFrame *frame, int64_t reason)
{
    JitCalled *called = (JitCalled *)frame;
    JSAsyncFunctionState *state = &called->state;
    JSStackFrame *sf = &state->frame;
    JSFunctionBytecode *b = frame->b;
    JSRuntime *rt = frame->rt;
    jitSettle(frame);
    JSValue result, *old = sf->arg_buf, *arguments = sf->var_buf - b->arg_count;
    if (reason == StoppedByGuess && b->jit) jitLearn(b->jit, frame);
    if (reason == StoppedByException || (*frame->pc != OP_return && *frame->pc != OP_return_undef)) {
        for (int index = 0; index < b->arg_count; index++) { arguments[index] = old[index]; old[index] = JS_UNDEFINED; }
        for (int index = 0; index < b->var_ref_count; index++) {
            JSVarRef *one = sf->var_refs[index];
            if (one && one->pvalue >= old && one->pvalue < old + b->arg_count) one->pvalue += arguments - old;
        }
        sf->arg_buf = arguments;
        rt->current_stack_frame = sf->prev_frame;
        state->this_val = JS_UNDEFINED;
        state->argc = frame->argc;
        state->throw_flag = reason == StoppedByException;
        sf->cur_sp = frame->sp;
        sf->cur_pc = frame->pc;
        if (frame->caller_ctx->interrupt_counter < 2) frame->caller_ctx->interrupt_counter = 2;       // it asks first; not twice for one call
        return JS_CallInternal(frame->caller_ctx, JS_MKPTR(JS_TAG_INT, state), frame->this_obj, JS_UNDEFINED, frame->argc, frame->argv, JS_CALL_FLAG_GENERATOR);
    }
    result = *frame->pc == OP_return ? *--frame->sp : JS_UNDEFINED;
    if (sf->var_ref_count) close_var_refs(rt, sf);
    for (JSValue *value = sf->var_buf; value < frame->sp; value++) JS_FreeValueRT(rt, *value);
    rt->current_stack_frame = sf->prev_frame;
    return result;
}

// Some functions of QuickJS's own have a way in machine code.
static int wayOfCall(const JSObject *p, int argc, const JSValue *arguments)
{
    if (p->u.cfunc.cproto == JS_CFUNC_f_f && argc == 1) {
        JSCFunctionType is = p->u.cfunc.c_function;
        return is.f_f == js_math_floor ? WayFloor : is.f_f == js_math_ceil ? WayCeil : is.f_f == js_math_trunc ? WayTrunc : is.f_f == js_math_sqrt ? WaySqrt : is.f_f != js_math_fabs ? WayQuickJS : JS_VALUE_GET_TAG(arguments[0]) == JS_TAG_INT ? WayAbs : WayAbs | WAY_REAL;
    }
    if (p->u.cfunc.cproto == JS_CFUNC_generic_magic && p->u.cfunc.c_function.generic_magic == js_math_min_max && argc == 2)
        return (p->u.cfunc.magic ? WayMax : WayMin) | (JS_VALUE_GET_TAG(arguments[0]) == JS_TAG_INT && JS_VALUE_GET_TAG(arguments[1]) == JS_TAG_INT ? 0 : WAY_REAL);
    if (p->u.cfunc.cproto == JS_CFUNC_generic && p->u.cfunc.c_function.generic == js_math_imul && argc == 2) return WayImul;
    if (p->u.cfunc.cproto != JS_CFUNC_generic_magic) return WayQuickJS;
    int isGet = p->u.cfunc.c_function.generic_magic == js_dataview_getValue, kind = KIND_OF_VIEW(p->u.cfunc.magic);
    if (!isGet && p->u.cfunc.c_function.generic_magic != js_dataview_setValue) return WayQuickJS;
    if (p->u.cfunc.magic == JS_CLASS_BIG_INT64_ARRAY || p->u.cfunc.magic == JS_CLASS_BIG_UINT64_ARRAY || p->u.cfunc.magic == JS_CLASS_FLOAT16_ARRAY) return WayQuickJS;
    return argc < (isGet ? 1 : 2) || argc > (isGet ? 2 : 3) ? WayQuickJS : (isGet ? WayGetView : WaySetView) + kind;
}
#endif

// What was remembered of shapes and has been forgotten, or is another now, a function finds again when it is called; those
// that are inside others get it from there. Whether there was something.
static int jitRefresh(JSRuntime *rt, JitCode *jit, uint32_t place)
{
    int isNew = 0;
    if (jit->refreshes > 5000) return 0;        // it goes back and forth
    for (uint32_t index = 0; index < jit->guardCount; index++) {
        const JitInside *inside = &jit->guards[index];
        if (!inside->function || inside->place != place || !inside->function->jit) continue;
        const JitCode *from = inside->function->jit;
        for (uint32_t number = 0; number < from->ownSlots && inside->slotBase + number < jit->slotCount; number++) {
            JitSlot *slot = &jit->slots[inside->slotBase + number];
            if (!from->slots[number].shape || memcmp(slot, &from->slots[number], sizeof *slot) == 0) continue;
            *slot = from->slots[number];
            jitWatch(rt, jit, slot->shape);
            isNew = 1;
            jit->hasDeadShape = 1;
        }
    }
    jit->refreshes += (uint32_t)isNew;
    return isNew;
}

#define WAS_INLINE 0x80000000u
static int jitCall(JitFrame *frame, JSValue *sp, uint8_t *pc, int argc, int isMethod, uint32_t place)
{
    JSContext *ctx = frame->ctx;
    JSValue *arguments = sp - argc, function = arguments[-1], result;
    JSValueConst this_obj = isMethod ? arguments[-2] : JS_UNDEFINED;
    frame->sf->cur_pc = pc;
#if JIT_KNOWS_CALLS
    if (place & WAS_INLINE) { // and something was not as the function had learned: it learns more first, but not for ever
        JitCode *jit = frame->b->jit;
        place &= ~WAS_INLINE;
        int isNew = jitRefresh(ctx->rt, jit, place);
        if (!jitIsOutdated(frame->b, jit) && !isNew && jit->misses[place] < 90 && ++jit->misses[place] % 30 == 0) { if (jit->misses[place] == 90) jit->ways[place] = WayQuickJS; jitIsStale(frame->b, jit); }
    }
    if (likely(JS_VALUE_GET_TAG(function) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(function);
        if (p->class_id == JS_CLASS_BYTECODE_FUNCTION && p->u.func.function_bytecode->jit_call) {
            // Its machine code, whose own ways learn, as from other machine code: with some registers as there.
            register JSObject *x0 __asm__("x0") = p;
            register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(this_obj), x2 __asm__("x2") = (uint64_t)this_obj.tag, x4 __asm__("x4") = (uint64_t)argc;
            register JSValue *x3 __asm__("x3") = arguments;
            register JSContext *x20 __asm__("x20") = ctx;
            register JSRuntime *x27 __asm__("x27") = ctx->rt;
            register uint64_t x28 __asm__("x28") = JS_TAG_FLOAT64;
            register void *x16 __asm__("x16") = p->u.func.function_bytecode->jit_call;
#ifdef __APPLE__
#define X18                     // which nobody uses there
#else
#define X18 "x18",
#endif
            __asm__ volatile("blr x16" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x16) : "r"(x20), "r"(x27), "r"(x28) : "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x17", X18 "x30",
                "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory");
            result = (JSValue){ .u.ptr = x0, .tag = (int64_t)x1 };
            goto called;
        }
        if (p->class_id == JS_CLASS_C_FUNCTION) {
            JitCode *jit = frame->b->jit;
            if (isMethod && jit->ways[place] == WayCall && jit->misses[place] < 20 && ++jit->misses[place] == 20) {
                jit->ways[place] = (uint8_t)wayOfCall(p, argc, arguments);
                if (jit->ways[place] != WayQuickJS && ++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit);
            }
            if (p->u.cfunc.cproto == JS_CFUNC_f_f && argc == 1) { // Math.sqrt and its like
                JSValue number = arguments[0];
                if (JS_VALUE_GET_TAG(number) == JS_TAG_FLOAT64) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_FLOAT64(number))); goto called; }
                if (JS_VALUE_GET_TAG(number) == JS_TAG_INT) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_INT(number))); goto called; }
            }
        }
    }
#endif
    result = JS_CallInternal(ctx, function, this_obj, JS_UNDEFINED, argc, vc(arguments), 0);
#if JIT_KNOWS_CALLS
 called:
#endif
    if (unlikely(JS_IsException(result))) { frame->sp = sp; frame->pc = pc; return -1; }
    for (int index = -1 - isMethod; index < argc; index++) JS_FreeValue(ctx, arguments[index]);
    arguments[-1 - isMethod] = result;
    return 0;
}

#include "Arm64.h"
#include "Sh4.h"

// MARK: - In and out

static no_inline JitPlace jitEnter(JSStackFrame *sf, JSValue *sp, uint8_t *pc, JSContext *caller_ctx, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags)
{
    JSObject *p = JS_VALUE_GET_OBJ(sf->cur_func);
    JSFunctionBytecode *b = p->u.func.function_bytecode;
    JSRuntime *rt = caller_ctx->rt;
    JitCode *jit = b->jit;
    uint32_t place = (uint32_t)(pc - b->byte_code_buf);
    JitFrame frame;
    b->jit_heat = JIT_HOT;
    if (rt->jit_dead && !sf->prev_frame) jitEndDead(rt);
    if (b->byte_code_len > 200 && b->byte_code_len < 400 && (place ? coreEnter(caller_ctx, sf, p, place, this_obj) : coreIsCall(rt, b))) return (JitPlace){ sp, pc };
    if (jit && !(++jit->entered & 255)) jitLookAgain(b);
    if (!jit || jit->isStale) {
        jit = jitTranslate(rt, b, jit);
        if (!jit) { b->jit_heat = INT32_MIN; return (JitPlace){ sp, pc }; }
        if (b->jit_is_short) return (JitPlace){ sp, pc };
    }
    frame.stack = sf->var_buf + b->var_count;
    if (!jit->entries[place] || jit->depths[place] != sp - frame.stack) return (JitPlace){ sp, pc };
    frame.sf = sf; frame.ctx = b->realm; frame.caller_ctx = caller_ctx; frame.rt = rt; frame.b = b; frame.function = p;
    frame.this_obj = this_obj; frame.new_target = new_target; frame.argc = argc; frame.flags = flags; frame.argv = argv;
    frame.isCalled = 0;
    frame.isFilled = 1;
    frame.unset[0] = frame.unset[1] = 0;
    int64_t reason = jitRun(jit, &frame, jit->entries[place]);
    jitSettle(&frame);
    if (reason == StoppedByGuess) jitLearn(jit, &frame);
    return (JitPlace){ (JSValue *)((uintptr_t)frame.sp | (reason == StoppedByException)), frame.pc };
}
#endif
