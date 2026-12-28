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
    struct JitFrame *caller;    // whose machine code called it, which may not be filled in either; NULL: C did
    uint64_t isConstructed;     // new: for one that was called, its new.target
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
static void jitDropKept(JSRuntime *rt) {}
static int jitDropSpares(JSRuntime *rt) { return 0; }
static int64_t jitEvery(JSContext *ctx, JSValueConst list, JSValueConst function, JSValueConst this_arg, int64_t at, int64_t length, int special, JSValueConst made, int64_t *madeCount) { return at; }
static int64_t jitReduce(JSContext *ctx, JSValueConst list, JSValueConst function, int64_t at, int64_t length, JSValue *sum) { return at; }
static JSValue jitCharacter(JSContext *ctx, int character) { return js_new_string_char(ctx, (uint16_t)character); }
static no_inline bool jitCallNow(JSContext *caller_ctx, JSObject *p, JSFunctionBytecode *b, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags, JSValue *result) { return false; }
#else

_Static_assert(sizeof(JSValue) == 16 && offsetof(JSValue, tag) == 8 && sizeof(JSProperty) == 16 && sizeof(JSShapeProperty) == 8 && offsetof(JitCalled, frame) == 0 && offsetof(JSRuntime, stack_limit) < 30000 && offsetof(JSRuntime, current_stack_frame) < 30000, "as the instructions here expect");
_Static_assert(JS_PROP_TMASK == 3 << 4 && JS_PROP_C_W_E == 7 && JS_TAG_INT == 0 && JS_TAG_BOOL == 1 && JS_TAG_UNDEFINED == 3 && JS_TAG_FLOAT64 == 8 && JS_TAG_OBJECT == -1, "as the instructions here expect");

// MARK: - What is kept of a translated function

enum { WayIntegers = 0, WayNumbers = 1, WayText = 254, WayQuickJS = 255 };    // of an instruction; for arrays: the class of the typed array
// Of a property: by the object's shape; by its place in any shape; by the shape, but what comes may be new; and by a shape that
// is another one again and again, so nothing is made for it.
// Accessor: a function gets or sets it (JitAccessor).
enum { WaySlot = 0, WayGuess = 1, WayHeld = 2, WayLoose = 3, WayAccessor = 5 };
enum { WayObject = 2 };                     // of a condition: objects, too
// Of a call: a function; Math.imul; others of Math, which give a whole number, or with WAY_REAL any; a DataView's, + the kind of
// number (KIND_OF_VIEW). Far: Uint32 that has been 2^31 or more.
#define WAY_REAL 0x10
enum { WayFloor = 2, WayCeil, WayTrunc, WayAbs, WayMin, WayMax, WaySqrt = 8 | WAY_REAL };
enum { WayCall = 0, WayImul = 1, WayPush = 0x20, WayCharCode = 0x21, WayMapGet = 0x22, WayGetView = 0x40, WayGetFar = 0x60, WaySetView = 0x80 };
#define KIND_OF_VIEW(class) ((class) - JS_CLASS_UINT8C_ARRAY)
#define MOST_TRANSLATIONS 200           // of a function: later ones wait longer (jitLearn, jitLookAgain)
enum { StoppedHere = 0, StoppedByException = 1, StoppedByGuess = 2, StoppedByLoop = 3 };     // ByLoop: above that the type that was expected, 4 bits, the variable, 12, and the loop
#define ASK_AFTER 1000          // so many times a loop goes on before it asks whether it is to stop

// Where a property is in objects of a shape: at (their properties & mask) + add. So it can also be one of an object they inherit
// from. The shape is not held: whoever changes or frees it, or changes such an object, says so first (Tools/addjit.py).
typedef struct { JSShape *shape; uintptr_t mask, add; } JitSlot;
#define GLOBAL_SLOT 1                       // as mask: at add there is a global variable
#define ADD_SLOT 2                          // an object of this shape gets a property: then it has the shape at add
#define NEW_SLOT 4                          // objects that a constructor makes begin with this shape
enum { InChain = 1, HasGlobals = 2 };       // of an object: what is remembered of it

// A shape that offsets in machine code are made for. When that shape changes or is no more, it is NULL and stays so: then the
// function has to be translated again. isChain: something was found in what the objects inherit from.
typedef struct { JSShape *shape; uint64_t isChain; } JitShape;
#define MOST_FIXED 24            // translations: later ones remember shapes only in slots, which can be filled again without another

// A function that is inside another: `place` is the call it was; its slots are copies, from slotBase on.
typedef struct { JSFunctionBytecode *function; uint32_t place, slotBase; } JitInside;      // function NULL: it is no more

// A property that a function of the script's gets or sets: at `place` in the bytecode; where the function is found in objects of a shape;
// and which it was. function NULL: it is no more.
typedef struct { uint32_t place; JitSlot slot; JSFunctionBytecode *function; } JitAccessor;
#define MOST_ACCESSORS 12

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
    JitAccessor accessors[MOST_ACCESSORS];
    uint32_t accessorCount;
    JitShape *shapes;
    uint32_t shapeCount, hasDeadShape;
    uint32_t refreshes, learned, learnedAt;     // learned: steps from shape to shape since the last garbage collection
    uint32_t guardCount, readyCount;    // readyCount: of the calls in it that could be inside when it was translated
    uint8_t *ways, *misses;     // of each instruction
    uint8_t *arrayClasses;      // of each variable: the class of the typed array it was the last time
    uint8_t *loopFacts;         // of each loop, for each variable: what type and what class it has whenever the loop begins again
    uint8_t *banned;            // of each loop, for each variable: a bit for each type that it did not have when that was entered
    uint32_t loopCount;
    uint8_t *madeWays;          // the ways its machine code goes; `ways` may have learned more since
    int translations, stops;
    uint8_t waits, tries;       // waits: for a function it calls to become machine code, so that that can be inside
    uint32_t entered, looks;
    uint8_t isStale, hasNew, usesArguments;     // hasNew: shapes are known that were not when it was translated. Both are looked at together (emitShared)
    uint64_t watched[4];        // a bit for each shape in slots and shapes, and perhaps for others: most code has nothing of one that goes
} JitCode;
_Static_assert(offsetof(JitCode, hasNew) == offsetof(JitCode, isStale) + 1 && offsetof(JitCode, isStale) % 2 == 0, "one load for both");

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
    js_free_rt(rt, jit->loopFacts);
    js_free_rt(rt, jit->banned);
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

// A loop like that of an array's method, but as a script's function: so what it calls can be inside it. Each function that is called
// has loops of its own. They stay while they are used from one garbage collection to the next.
typedef struct JitLoop { JSFunctionBytecode *function; JSValue loop; int translations; uint8_t kind, isUsed; } JitLoop;       // translations: of the function, when the loop took it in
#define MOST_LOOPS 32

static void coreForget(JSRuntime *rt, JSFunctionBytecode *b);
static void jitForget(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (rt->jit_loops) for (int index = 0; index < MOST_LOOPS; index++) if (rt->jit_loops[index].function == b) rt->jit_loops[index].function = NULL;
    coreForget(rt, b);
    if (b->jit) { jitUnlink(rt, b->jit); jitGiveBack(rt, b->jit); }
    b->jit = NULL;
    b->jit_call = NULL;
    for (int isDead = 0; isDead < 2; isDead++) for (JitCode *jit = isDead ? rt->jit_dead : rt->jit_codes; jit; jit = jit->next)
    {
        for (uint32_t index = 0; index < jit->guardCount; index++) if (jit->guards[index].function == b) jit->guards[index].function = NULL;
        if (b->jit_is_accessor) for (uint32_t index = 0; index < jit->accessorCount; index++) if (jit->accessors[index].function == b) jit->accessors[index].function = NULL;
    }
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
    for (uint32_t index = 0; index < jit->slotCount; index++) {
        const JitSlot *slot = &jit->slots[index];
        jitWatch(rt, jit, slot->shape);
        if (slot->shape && slot->mask == ADD_SLOT) jitWatch(rt, jit, (JSShape *)slot->add);
    }
    for (uint32_t index = 0; index < jit->shapeCount; index++) jitWatch(rt, jit, jit->shapes[index].shape);
    for (uint32_t index = 0; index < jit->accessorCount; index++) jitWatch(rt, jit, jit->accessors[index].slot.shape);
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
        const JSShape *next = *one && jit->slots[index].mask == ADD_SLOT ? (JSShape *)jit->slots[index].add : NULL;
        if (*one == sh || next == sh) *one = NULL; else if (*one && (jitWatchBit(*one) == bit || (next && jitWatchBit(next) == bit))) isLeft = 1;
    }
    for (uint32_t index = 0; index < jit->shapeCount; index++) {
        JSShape **one = &jit->shapes[index].shape;
        if (*one == sh) { *one = NULL; jit->hasDeadShape = 1; } else if (*one && jitWatchBit(*one) == bit) isLeft = 1;
    }
    for (uint32_t index = 0; index < jit->accessorCount; index++) {
        JSShape **one = &jit->accessors[index].slot.shape;
        if (*one == sh) *one = NULL; else if (*one && jitWatchBit(*one) == bit) isLeft = 1;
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
                if (slot->shape && (slot->mask == GLOBAL_SLOT ? isGlobal : (!slot->mask || slot->mask == ADD_SLOT) && isInherited && inheritsFrom(slot->shape, p))) slot->shape = NULL;
            }
            if (isInherited) for (uint32_t index = 0; index < jit->accessorCount; index++) {
                JitSlot *slot = &jit->accessors[index].slot;
                if (slot->shape && !slot->mask && inheritsFrom(slot->shape, p)) slot->shape = NULL;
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

// Where the function is that gets or sets this property, if one of the script's does.
static JSFunctionBytecode *jitFindAccessor(JSContext *ctx, JSObject *object, JSAtom atom, int isPut, JitSlot *slot)
{
    JSProperty *property;
    JSObject *holder = object;
    JSShapeProperty *found;
    if (__JS_AtomIsTaggedInt(atom)) return NULL;
    while (!(found = find_own_property(&property, holder, atom))) {
        if (holder->is_exotic && !holder->fast_array) return NULL;
        holder = holder->shape->proto;
        if (!holder) return NULL;
    }
    if ((found->flags & JS_PROP_TMASK) != JS_PROP_GETSET || JS_AtomIsNumericIndex(ctx, atom) != 0) return NULL;
    const JSObject *function = isPut ? property->u.getset.setter : property->u.getset.getter;
    if (!function || function->class_id != JS_CLASS_BYTECODE_FUNCTION) return NULL;
    if (holder == object) *slot = (JitSlot){ object->shape, ~(uintptr_t)0, (uintptr_t)((char *)property - (char *)object->prop) };
    else {
        for (JSObject *one = object; one != holder;) { one = one->shape->proto; one->jit_in_chain |= InChain; }
        *slot = (JitSlot){ object->shape, 0, (uintptr_t)property };
    }
    object->shape->jit_watched = 1;
    return function->u.func.function_bytecode;
}
static JitAccessor *jitAccessorAt(JitCode *jit, uint32_t place)
{
    for (uint32_t index = 0; index < jit->accessorCount; index++) if (jit->accessors[index].place == place) return &jit->accessors[index];
    return NULL;
}
// It is one, or has another shape than the last time: the function is translated again, to have it inside. Whether it is one.
static int jitLearnAccessor(JitFrame *frame, JSObject *object, const uint8_t *pc, int isPut)
{
    JitCode *jit = frame->b->jit;
    uint32_t place = (uint32_t)(pc - frame->b->byte_code_buf);
    JitSlot slot;
    if (!jit || jit->translations > MOST_FIXED) return 0;
    JitAccessor *one = jitAccessorAt(jit, place);
    if (one && one->slot.shape) return 1;               // that is for others; these are too many
    JSFunctionBytecode *function = jitFindAccessor(frame->ctx, object, get_u32(pc + 1), isPut, &slot);
    if (!function || (!one && jit->accessorCount == MOST_ACCESSORS)) return 0;
    if (jit->ways[place] != WayAccessor && ++jit->misses[place] < 10) return 1;
    if (!one) one = &jit->accessors[jit->accessorCount++];
    *one = (JitAccessor){ place, slot, function };
    function->jit_is_accessor = 1;
    jitWatch(frame->ctx->rt, jit, slot.shape);
    if (jit->ways[place] != WayAccessor) { jit->ways[place] = WayAccessor; jit->misses[place] = 0; }
    if (!jit->isStale && ++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit); else jit->hasNew = 1;
    return 1;
}

// MARK: - What the machine code calls

// for (const one of list), const [a, b] = list: where list is an Array and nobody has changed how those are gone through, there is
// one object for it that is used again and again, as nobody ever sees it. QuickJS's garbage collection begins without it, for it
// holds what a whole context has. It is one of QuickJS's own, so the interpreter can go on with it.
//
// Shapes on the way to a finished object are only needed for a moment, and QuickJS makes and ends them for each object. So
// those that are gone through are kept for a while, up to the next garbage collection.
#define MOST_HELD 4096           // a game has thousands, and code for one that has gone is made again
#ifndef MOST_SPARE
#if __has_feature(address_sanitizer)
#define MOST_SPARE 0            // it is to see who uses what is no more
#else
#define MOST_SPARE (256 << 12)   // a multiple of 4096: the memory of those beyond it would not go back to X51 either
#endif
#endif
#define SPARE_SIZES 9
#define MOST_AT_ONCE 64         // new plain objects: 2, 4, 8 and so on, the more are wanted
// Plain objects that are no more, with room for so many properties: the next ones begin in their place. And strings of one character.
typedef struct JitSpare { JSObject *objects[SPARE_SIZES], *arrays[SPARE_SIZES]; uint32_t counts[SPARE_SIZES], arrayCounts[SPARE_SIZES], made[SPARE_SIZES]; } JitSpare;      // arrays: with room for so many elements, one after the other by first_weak_ref
static JitSpare *jitSpare(JSRuntime *rt) { if (!rt->jit_spare) rt->jit_spare = js_mallocz_rt(rt, sizeof *rt->jit_spare); return rt->jit_spare; }
static void jitDropLoops(JSRuntime *rt)
{
    JitLoop *loops = rt->jit_loops;
    int isEmpty = 1;
    if (!loops) return;
    for (int index = 0; index < MOST_LOOPS; index++) {
        JitLoop *one = &loops[index];
        if (JS_VALUE_GET_TAG(one->loop) != JS_TAG_OBJECT) continue;
        if (rt->jit_goes_on && one->function && one->isUsed) { one->isUsed = 0; isEmpty = 0; continue; }
        JSValue loop = one->loop;
        *one = (JitLoop){ .loop = JS_UNDEFINED };
        JS_FreeValueRT(rt, loop);
    }
    if (isEmpty) { rt->jit_loops = NULL; js_free_rt(rt, loops); }
}
// Whether there were any.
static int jitDropSpares(JSRuntime *rt)
{
    JitSpare *spare = rt->jit_spare;
    int any = 0;
    for (int size = 0; spare && size < SPARE_SIZES; size++) {
        JSObject *one;
        while ((one = spare->objects[size])) { spare->objects[size] = one->u.opaque; js_free_rt(rt, one->prop); js_free_rt(rt, one); any = 1; }
        while ((one = spare->arrays[size])) { spare->arrays[size] = (JSObject *)one->first_weak_ref; js_free_rt(rt, one->u.array.u.values); js_free_rt(rt, one->prop); js_free_rt(rt, one); any = 1; }
        spare->counts[size] = spare->arrayCounts[size] = 0;
    }
    return any;
}
static void jitDropKept(JSRuntime *rt)
{
    JSObject *p = rt->jit_iterator;
    JSShape **held = rt->jit_held;
    rt->jit_iterator = NULL;
    // When memory has only grown, the shapes of plain objects stay: with them all code that knows them would go, and be made again. What
    // they hold is there as long as the page is.
    if (held && rt->jit_goes_on && !list_empty(&rt->context_list)) {
        const JSContext *ctx = list_entry(rt->context_list.next, JSContext, link);
        const JSObject *plain = JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) : NULL;
        for (int index = 0; index < MOST_HELD; index++) if (held[index] && (!plain || held[index]->proto != plain)) { JSShape *one = held[index]; held[index] = NULL; js_free_shape(rt, one); }
        held = NULL;
    } else rt->jit_held = NULL;
    rt->jit_drops++;
    jitDropSpares(rt);
    js_free_rt(rt, rt->jit_spare);
    rt->jit_spare = NULL;
    jitDropLoops(rt);
    JSString **characters = rt->jit_goes_on ? NULL : rt->jit_characters;        // they hold nothing, so they go only when somebody counts
    if (characters) {
        rt->jit_characters = NULL;
        for (int index = 0; index < 256; index++) if (characters[index]) js_free_string(rt, characters[index]);
        js_free_rt(rt, characters);
    }
    if (p) JS_FreeValueRT(rt, JS_MKPTR(JS_TAG_OBJECT, p));
    if (held) for (int index = 0; index < MOST_HELD; index++) if (held[index]) js_free_shape(rt, held[index]);
    js_free_rt(rt, held);
}
static void jitHoldShape(JSRuntime *rt, JSShape *shape)
{
    if (!rt->jit_held && !(rt->jit_held = js_mallocz_rt(rt, MOST_HELD * sizeof *rt->jit_held))) return;
    // Eight places it may have: were it one, two shapes of the same objects could drive each other out for every object.
    uint32_t first = (uint32_t)((uint64_t)(uintptr_t)shape * 0x9E3779B97F4A7C15u >> 52);
    JSShape **place = NULL, *before;
    for (uint32_t index = 0; index < 8; index++) {
        JSShape **one = &rt->jit_held[(first + index) % MOST_HELD];
        if (*one == shape) return;
        if (!*one && !place) place = one;
    }
    if (!place) place = &rt->jit_held[(first + rt->jit_turn++ % 8) % MOST_HELD];
    before = *place;
    *place = js_dup_shape(shape);
    if (before) js_free_shape(rt, before);
}
// A plain object without properties yet, though it may have a shape that says otherwise. The shape is its own then.
// Several at once, so that most new objects are made by machine code. If there is no memory, the usual way says so.
static no_inline void jitMakeSpares(JSRuntime *rt, int size)
{
    if (!MOST_SPARE || !jitSpare(rt)) return;
    uint32_t count = rt->jit_spare->made[size] * 2;
    count = count < 2 ? 2 : count > MOST_AT_ONCE ? MOST_AT_ONCE : count;
    js_trigger_gc(rt, (sizeof(JSObject) + sizeof(JSProperty) * (size_t)size) * count);      // may end those there are
    JitSpare *spare = jitSpare(rt);
    if (!spare) return;
    spare->made[size] = count;
    JSObject *first = NULL, **link = &first;
    uint32_t made = 0;
    for (; made < count; made++) {
        JSObject *p = js_malloc_rt(rt, sizeof *p);
        JSProperty *properties = p ? js_malloc_rt(rt, sizeof *properties * (size_t)size) : NULL;
        if (!properties) { js_free_rt(rt, p); break; }
        memset(p, 0, sizeof *p);
        p->extensible = 1;
        JS_GC_MARK(&p->header) = 0;     // machine code leaves both as they are
        JS_GC_TYPE(&p->header) = JS_GC_OBJ_TYPE_JS_OBJECT;
        p->free_mark = 1;
        p->prop = properties;
        *link = p;                      // in the order of their addresses
        link = (JSObject **)&p->u.opaque;
    }
    spare->counts[size] += made;        // those there were may have gone for these
    *link = spare->objects[size];
    spare->objects[size] = first;
}
static JSValue jitNewPlain(JSContext *ctx, JSShape *shape)
{
    JSRuntime *rt = ctx->rt;
    if (shape->prop_size < SPARE_SIZES && (!rt->jit_spare || !rt->jit_spare->objects[shape->prop_size])) jitMakeSpares(rt, shape->prop_size);
    JitSpare *spare = rt->jit_spare;
    if (!spare || shape->prop_size >= SPARE_SIZES || !spare->objects[shape->prop_size]) return JS_NewObjectFromShape(ctx, shape, JS_CLASS_OBJECT, NULL);
    JSObject *p = spare->objects[shape->prop_size];
    spare->objects[shape->prop_size] = p->u.opaque;
    spare->counts[shape->prop_size]--;
    p->class_id = JS_CLASS_OBJECT;
    p->free_mark = 0;
    p->jit_in_chain = 0;
    p->u.opaque = NULL;
    p->shape = shape;
    JS_REF_COUNT(p) = 1;
    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    return JS_MKPTR(JS_TAG_OBJECT, p);
}
static JSString **jitCharacters(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (likely(rt->jit_characters)) return rt->jit_characters;
    JSString **all = js_mallocz_rt(rt, 256 * sizeof *all);
    for (int index = 0; all && index < 256; index++) {
        if (index < '0' || index > '9') { // a name, so that others know it by its address; numbers have no names
            JSValue made = js_new_string_char(ctx, (uint16_t)index);
            JSAtom atom = JS_IsException(made) ? JS_ATOM_NULL : JS_NewAtomStr(ctx, JS_VALUE_GET_STRING(made));
            if (atom != JS_ATOM_NULL) { all[index] = JS_VALUE_GET_STRING(JS_AtomToString(ctx, atom)); JS_FreeAtom(ctx, atom); continue; }
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        all[index] = js_alloc_string_rt(rt, 1, 0);
        if (!all[index]) { while (index) js_free_string(rt, all[--index]); js_free_rt(rt, all); return NULL; }
        str8(all[index])[0] = (uint8_t)index;
        str8(all[index])[1] = 0;
    }
    return rt->jit_characters = all;
}
static JSValue jitCharacter(JSContext *ctx, int character)
{
    JSString **all = character < 256 ? jitCharacters(ctx) : NULL;
    return all ? js_dup(JS_MKPTR(JS_TAG_STRING, all[character])) : js_new_string_char(ctx, (uint16_t)character);
}

static int jitMayLearn(JSRuntime *rt, JitCode *jit)
{
    if (jit->learnedAt != rt->jit_drops) { jit->learnedAt = rt->jit_drops; jit->learned = 0; }
    return ++jit->learned < 1000;
}

// The object gets a property as another one did before it. Whether it has: with the value.
static inline int jitAddKnown(JSRuntime *rt, JSObject *p, JSValue value, const JitSlot *slot)
{
    JSShape *before = p->shape, *after = (JSShape *)slot->add;
    if (slot->shape != before || slot->mask != ADD_SLOT || !p->extensible || p->is_exotic || p->jit_in_chain) return 0;
    if (after->prop_size != before->prop_size) {
        JSProperty *larger = js_realloc_rt(rt, p->prop, sizeof *larger * (size_t)after->prop_size);
        if (!larger) return 0;
        p->prop = larger;
    }
    p->prop[after->prop_count - 1].u.value = value;
    p->shape = js_dup_shape(after);
    js_free_shape(rt, before);
    return 1;
}
// It just got one, by QuickJS: `before` was its shape. isPut: what it inherits had a say in that.
static void jitLearnAdd(JSContext *ctx, JSObject *p, JSShape *before, JSAtom atom, int isPut, JitSlot *slot, JitCode *owner)
{
    JSShape *after = p->shape, *own = NULL;
    if (p->is_exotic || !before->is_hashed || !after->is_hashed || after == before || after->proto != before->proto || after->prop_count != before->prop_count + 1 || __JS_AtomIsTaggedInt(atom)) return;
    const JSShapeProperty *last = &get_shape_prop(after)[after->prop_count - 1];
    if (last->atom != atom || last->flags != JS_PROP_C_W_E) return;
    if (isPut) {
        if (JS_AtomIsNumericIndex(ctx, atom) != 0) return;
        for (const JSObject *one = after->proto; one; one = one->shape->proto) if (one->is_exotic && !one->fast_array) return;
        for (JSObject *one = after->proto; one; one = one->shape->proto) one->jit_in_chain |= InChain;
    }
    if (after->prop_size != before->prop_size && before->prop_count < before->prop_size) { // there is one with more room: then the objects stay where they are
        own = js_clone_shape(ctx, before);
        if (!own) { JS_FreeValue(ctx, JS_GetException(ctx)); return; }
        own->jit_watched = 0;
        own->is_hashed = true;
        js_shape_hash_link(ctx->rt, own);
        if (add_shape_property(ctx, &own, NULL, atom, JS_PROP_C_W_E)) { js_free_shape(ctx->rt, own); JS_FreeValue(ctx, JS_GetException(ctx)); return; }
        after = own;
    }
    jitHoldShape(ctx->rt, before);
    jitHoldShape(ctx->rt, after);
    if (own) js_free_shape(ctx->rt, own);
    *slot = (JitSlot){ before, ADD_SLOT, (uintptr_t)after };
    before->jit_watched = after->jit_watched = 1;
    jitWatch(ctx->rt, owner, before);
    jitWatch(ctx->rt, owner, after);
}

// { a: 1, b: 2 } begins with the shape it had in the end the last time, and its values are only put in. Nobody sees it before that:
// should the interpreter go on in the middle, it defines what is there already once more, which comes to the same.
static int jitObject(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner, int hasFields)
{
    JSRuntime *rt = frame->rt;
    JSShape *shape = slot->shape ? slot->shape : find_hashed_shape_proto(rt, JS_VALUE_GET_OBJ(frame->ctx->class_proto[JS_CLASS_OBJECT]));
    if (!shape) return jitCases[opcode](frame, sp, pc, opcode);
    if (!slot->shape) {
        jitHoldShape(rt, shape);
        if (!hasFields && jitMayLearn(rt, owner)) { *slot = (JitSlot){ shape, NEW_SLOT, 0 }; shape->jit_watched = 1; jitWatch(rt, owner, shape); }
    }
    JSValue made = jitNewPlain(frame->ctx, js_dup_shape(shape));
    if (JS_IsException(made)) { frame->sp = sp; frame->pc = pc + 1; return -1; }
    JSProperty *properties = JS_VALUE_GET_OBJ(made)->prop;
    for (int index = 0; index < shape->prop_count; index++) properties[index].u.value = JS_UNDEFINED;
    sp[0] = made;
    return 0;
}
static void jitLearnLiteral(JSContext *ctx, JSObject *p, uint32_t count, JitSlot *slot, JitCode *owner)
{
    JSShape *shape = p->shape;
    if (p->is_exotic || p->class_id != JS_CLASS_OBJECT || !shape->is_hashed || shape->prop_count != count || shape->deleted_prop_count || shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) || !jitMayLearn(ctx->rt, owner)) return;
    for (uint32_t index = 0; index < count; index++) if (get_shape_prop(shape)[index].flags != JS_PROP_C_W_E) return;
    jitHoldShape(ctx->rt, shape);
    *slot = (JitSlot){ shape, NEW_SLOT, 0 };
    shape->jit_watched = 1;
    jitWatch(ctx->rt, owner, shape);
}

// { name: value }; count: if it is the last of so many, literal: the slot of the whole object.
static int jitDefineField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner, JitSlot *literal, uint32_t count);
static int jitDefineLast(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner, JitSlot *literal, uint32_t count)
{
    int status = jitDefineField(frame, sp, pc, opcode, slot, owner, NULL, 0);
    if (!status && !literal->shape && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT) jitLearnLiteral(frame->ctx, JS_VALUE_GET_OBJ(sp[-2]), count, literal, owner);
    return status;
}
static int jitDefineField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner, JitSlot *literal, uint32_t count)
{
    if (literal) return jitDefineLast(frame, sp, pc, opcode, slot, owner, literal, count);
    JSContext *ctx = frame->ctx;
    JSObject *p = JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(sp[-2]) : NULL;
    if (!p) return jitCases[opcode](frame, sp, pc, opcode);
    if (likely(jitAddKnown(ctx->rt, p, sp[-1], slot))) return 0;
    if (p->is_exotic || !p->shape->is_hashed || !jitMayLearn(ctx->rt, owner)) return jitCases[opcode](frame, sp, pc, opcode);
    JSShape *before = js_dup_shape(p->shape);          // so it stays as it is, and the object gets another. One that is not hashed is changed all the same
    int status = jitCases[opcode](frame, sp, pc, opcode);
    if (!status) jitLearnAdd(ctx, p, before, get_u32(pc + 1), 0, slot, owner);
    js_free_shape(ctx->rt, before);
    return status;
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
    case OP_mod:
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
        if (*way != WayText && first == JS_TAG_STRING && second == JS_TAG_STRING && (*pc == OP_strict_eq || *pc == OP_strict_neq || *pc == OP_eq || *pc == OP_neq)) next = WayText;
        if (*way == WayIntegers && (first == JS_TAG_INT || first == JS_TAG_FLOAT64) && (second == JS_TAG_INT || second == JS_TAG_FLOAT64)) next = WayNumbers;
        break;
    case OP_call_method: case OP_tail_call_method:
        if ((*way == WayPush || *way == WayCharCode || *way == WayMapGet) && ++jit->misses[place] < 60) return;       // there was no room, or no such character
        if (*way < WayFloor || *way > WayMax) break;
        if (*way <= WayTrunc && ++jit->misses[place] < 60) return;         // -0, or none: that happens
        next = *way | WAY_REAL;
        break;
    case OP_get_field: case OP_put_field:
        if (*way == WayAccessor && ++jit->misses[place] < 20) return;       // another kind of object
        break;
    case OP_if_true: case OP_if_false: case OP_if_true8: case OP_if_false8:
        if (*way == 0 && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT) next = WayObject;
        break;
    default: break;
    }
    if (*pc == OP_get_length && *way == WayIntegers && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_STRING) next = WayText;
    if (object == -2 && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_STRING && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_INT && *pc == OP_get_array_el) {
        if (*way != WayText) next = WayText; else if (++jit->misses[place] < 60) return;       // beyond its end, or no character of the usual ones
        object = 0;
    }
    if (object) {
        if (JS_VALUE_GET_TAG(sp[object]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[object + 1]) == JS_TAG_INT) {
            const JSObject *p = JS_VALUE_GET_OBJ(sp[object]);
            int class = p->class_id;
            if (*pc == OP_put_array_el && !*way && class == JS_CLASS_ARRAY && (uint32_t)JS_VALUE_GET_INT(sp[object + 1]) == p->u.array.count && ++jit->misses[place] < 100) return;      // it only had to grow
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

static void jitLearnLoop(JSFunctionBytecode *b, int64_t reason)
{
    JitCode *jit = b->jit;
    if (!jit || jit->isStale) return;
    uint32_t variable = (uint32_t)(reason >> 12 & 4095), loop = (uint32_t)(reason >> 24);
    if (jit->banned && loop < jit->loopCount) jit->banned[loop * (uint32_t)(b->arg_count + b->var_count) + variable] |= (uint8_t)(1 << (reason >> 8 & 15));
    jitIsStale(b, jit);
}

#if JIT_KNOWS_CALLS
static no_inline int jitGetField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode);
static no_inline int jitPutField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode);
#endif
// A property that is not where it was expected: looks where it is, and does what the instruction does. `place`: a JitSlot of the
// machine code's, which is `owner`, or with BY_GUESS where it was in the object.
#define BY_GUESS 0x100
#define JIT_NEW 1
static int jitProperty(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, void *place, JitCode *owner)
{
    int isGuess = opcode & BY_GUESS, isKept = 0;
    opcode &= ~BY_GUESS;
    if (opcode == OP_put_field && !isGuess && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT) { // this.name = value, in a constructor: it has not been there
        JSObject *p = JS_VALUE_GET_OBJ(sp[-2]);
        JSContext *ctx = frame->ctx;
        JitSlot *adding = (JitSlot *)place + 1;
        JSProperty *found;
        if (jitAddKnown(ctx->rt, p, sp[-1], adding)) {
            JitCode *own = frame->b->jit;
            uint8_t *often = &own->misses[pc - frame->b->byte_code_buf];
            JS_FreeValue(ctx, sp[-2]);
            if (*often < 100 && ++*often == 20 && own->translations <= MOST_TRANSLATIONS) jitIsStale(frame->b, own);       // its machine code can do that itself now
            return 0;
        }
        if (!p->is_exotic && p->shape->is_hashed && !find_own_property(&found, p, get_u32(pc + 1)) && jitMayLearn(ctx->rt, owner)) {
            JSShape *before = js_dup_shape(p->shape);
            js_dup(sp[-2]);
            int status = jitCases[opcode](frame, sp, pc, opcode);
            if (!status) jitLearnAdd(ctx, p, before, get_u32(pc + 1), 1, adding, owner);
            JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p));
            js_free_shape(ctx->rt, before);
            return status;
        }
    }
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
            if (isKept && !before && !jit->isStale && jit->translations < MOST_FIXED) { jit->hasNew = 1; if (++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit); }
            if (isKept && before && before != slot->shape && (*way == WaySlot || *way == WayHeld)) {
                // Another kind of object comes here now: it is made for that one, unless they take turns.
                jit->hasDeadShape = 1;
                if (++*misses >= 12) { *misses = 0; *way = WayLoose; }
            }
        } else if (find_own_property(&property, JS_VALUE_GET_OBJ(object), get_u32(pc + 1))) *(uint32_t *)place = (uint32_t)(property - JS_VALUE_GET_OBJ(object)->prop);
    }
    else if (JS_VALUE_GET_TAG(object) == JS_TAG_STRING && opcode == OP_get_field2 && !isGuess) { // a method of a text
        JSObject *usual = JS_VALUE_GET_OBJ(frame->ctx->class_proto[JS_CLASS_STRING]);
        JitSlot *slot = place;
        const JSShapeProperty *found = find_own_property(&property, usual, get_u32(pc + 1));
        if (found && !(found->flags & JS_PROP_TMASK)) {
            usual->shape->jit_watched = 1;
            usual->jit_in_chain |= HasGlobals;
            *slot = (JitSlot){ usual->shape, GLOBAL_SLOT, (uintptr_t)property };
            jitWatch(frame->ctx->rt, owner, usual->shape);
            if (*way != WayText && *misses < 100 && ++*misses == 10) { *misses = 0; *way = WayText; jitIsStale(frame->b, jit); }
            return jitCases[opcode](frame, sp, pc, opcode);
        }
    }
#if JIT_KNOWS_CALLS
    if (!isKept && !isGuess && opcode != OP_get_field2 && JS_VALUE_GET_TAG(object) == JS_TAG_OBJECT && jitLearnAccessor(frame, JS_VALUE_GET_OBJ(object), pc, opcode == OP_put_field))
        return opcode == OP_put_field ? jitPutField(frame, sp, pc, opcode) : jitGetField(frame, sp, pc, opcode) ?: JIT_NEW;
#endif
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
        return jitCases[opcode](frame, sp, pc, opcode);
    }
    // What a getter made nobody else has; the machine code thinks that it stays.
    int status = jitCases[opcode](frame, sp, pc, opcode);
    return status ? status : JS_VALUE_GET_TAG(sp[0]) < 0 ? JIT_NEW : 0;
}


static JSObject *jitTakeArray(JSContext *ctx, uint32_t count)
{
    JitSpare *spare = ctx->rt->jit_spare;
    if (!spare || count >= SPARE_SIZES || !spare->arrays[count]) return NULL;
    JSObject *p = spare->arrays[count];
    spare->arrays[count] = (JSObject *)p->first_weak_ref;
    spare->arrayCounts[count]--;
    p->first_weak_ref = NULL;
    p->class_id = JS_CLASS_ARRAY;
    p->free_mark = 0;
    p->jit_in_chain = 0;
    p->shape = js_dup_shape(ctx->array_shape);
    p->u.array.count = count;
    p->prop[0].u.value = js_int32((int32_t)count);
    JS_REF_COUNT(p) = 1;
    add_gc_object(ctx->rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    return p;
}
// [a, b]
static int jitArrayFrom(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    uint32_t count = get_u16(pc + 1);
    JSObject *p = jitTakeArray(frame->ctx, count);
    if (!p) return jitCases[opcode](frame, sp, pc, opcode);
    for (uint32_t index = 0; index < count; index++) p->u.array.u.values[index] = sp[(int)index - (int)count];
    sp[-(int)count] = JS_MKPTR(JS_TAG_OBJECT, p);
    return 0;
}
// (...rest)
static int jitRest(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    int first = get_u16(pc + 1), count = frame->argc > first ? frame->argc - first : 0;
    JSObject *p = jitTakeArray(frame->ctx, (uint32_t)count);
    if (!p) return jitCases[opcode](frame, sp, pc, opcode);
    for (int index = 0; index < count; index++) p->u.array.u.values[index] = js_dup(frame->argv[first + index]);
    sp[0] = JS_MKPTR(JS_TAG_OBJECT, p);
    return 0;
}

// An array gets one more, as js_array_push does it where nothing is in the way. Whether it has.
static inline int jitPush(JSContext *ctx, JSValueConst list, JSValue value)
{
    JSObject *p = JS_VALUE_GET_TAG(list) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(list) : NULL;
    if (!p || p->class_id != JS_CLASS_ARRAY || !p->fast_array || !p->extensible || p->shape->proto != JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) || !ctx->std_array_prototype) return 0;
    uint32_t count = p->u.array.count;
    if (JS_VALUE_GET_TAG(p->prop[0].u.value) != JS_TAG_INT || (uint32_t)JS_VALUE_GET_INT(p->prop[0].u.value) != count || !(get_shape_prop(p->shape)->flags & JS_PROP_WRITABLE) || count >= p->u.array.u1.size) return 0;
    p->u.array.u.values[count] = value;
    p->u.array.count = count + 1;
    p->prop[0].u.value = js_uint32(count + 1);
    return 1;
}

// MARK: - Text

// How many characters a string has room for that is nobody else's. In hash_next, which only atoms use, if it was made here.
static uint32_t jitRoom(JSRuntime *rt, const JSString *p)
{
    if (p->hash_next) return p->hash_next;
    const JSMallocBlockHeader *block = container_of(p, JSMallocBlockHeader, user_data);
    if (block->u.block_idx == JS_ARENA_FREE_NIL) return p->len;
    return (uint32_t)(arena_block_sizes[block->block_size_idx] - sizeof *block - sizeof *p - 1) >> p->is_wide_char;
}
static inline void jitCopyText(JSString *to, uint32_t at, const void *text, uint32_t length, int isWide)
{
    if (!to->is_wide_char) {
        uint8_t *place = str8(to) + at;
        if (length < 8) for (uint32_t index = 0; index < length; index++) place[index] = ((const uint8_t *)text)[index]; else memcpy(place, text, length);
    } else if (isWide) memcpy(str16(to) + at, text, (size_t)length * 2);
    else for (uint32_t index = 0; index < length; index++) str16(to)[at + index] = ((const uint8_t *)text)[index];
}
// first + text. isOwn: nobody else has `first`, so that may become it. isGrowing: more will come. NULL: another way is needed.
static JSString *jitJoin(JSContext *ctx, JSString *first, const void *text, uint32_t length, int isWide, int isOwn, int isGrowing)
{
    uint32_t before = first->len, all = before + length;
    if (all > (isGrowing ? 1u << 26 : JS_STRING_ROPE_SHORT2_LEN)) return NULL;
    if (isOwn && !first->atom_type && first->kind == JS_STRING_KIND_NORMAL && first->is_wide_char >= isWide && jitRoom(ctx->rt, first) >= all) {
        jitCopyText(first, before, text, length, isWide);
        first->len = all;
        first->hash = 0;
        if (!first->is_wide_char) str8(first)[all] = 0;
        return first;
    }
    uint32_t room = isGrowing ? all + all / 2 + 16 : all;
    JSString *made = js_alloc_string_rt(ctx->rt, (int)room, first->is_wide_char | isWide);
    if (!made) return NULL;
    made->len = all;
    if (isGrowing) made->hash_next = room;
    jitCopyText(made, 0, first->is_wide_char ? (const void *)str16(first) : (const void *)str8(first), before, first->is_wide_char);
    jitCopyText(made, before, text, length, isWide);
    if (!made->is_wide_char) str8(made)[all] = 0;
    return made;
}
typedef struct { const void *text; uint32_t length; int isWide; char digits[16]; } JitText;
static inline int jitTextOf(JSValueConst value, JitText *it)
{
    if (JS_VALUE_GET_TAG(value) == JS_TAG_STRING) {
        JSString *p = JS_VALUE_GET_STRING(value);
        it->length = p->len;
        it->isWide = p->is_wide_char;
        it->text = p->is_wide_char ? (const void *)str16(p) : (const void *)str8(p);
        return 1;
    }
    if (JS_VALUE_GET_TAG(value) != JS_TAG_INT) return 0;
    it->length = (uint32_t)i32toa(it->digits, JS_VALUE_GET_INT(value));
    it->isWide = 0;
    it->text = it->digits;
    return 1;
}

// text += more, for a variable: the text grows where it is, if only the variable has it.
static no_inline int jitAddToVariable(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSContext *ctx = frame->ctx;
    JSValue *variable = &frame->sf->var_buf[pc[1]];
    JitText more;
    if (JS_VALUE_GET_TAG(*variable) != JS_TAG_STRING || !jitTextOf(sp[-1], &more)) return jitCases[opcode](frame, sp, pc, opcode);
    JSString *before = JS_VALUE_GET_STRING(*variable), *after = jitJoin(ctx, before, more.text, more.length, more.isWide, JS_REF_COUNT(before) == 1, 1);
    if (!after) return jitCases[opcode](frame, sp, pc, opcode);
    if (after != before) { *variable = JS_MKPTR(JS_TAG_STRING, after); js_free_string(ctx->rt, before); }
    JS_FreeValue(ctx, sp[-1]);
    return 0;
}
// text = text + more: who else has the text the addition at pc begins with, if the instruction after it puts the sum there at once. So
// that one may grow, too, as nobody sees it in between.
static const JSValue *jitNextHolder(const JitFrame *frame, const JSValue *sp, const uint8_t *pc)
{
    const JSStackFrame *sf = frame->sf;
    JSVarRef **shared = frame->function->u.func.var_refs;
    if (pc[1] == OP_dup) pc++;
    int opcode = pc[1];
    switch (opcode) {
    case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3: return &sf->var_buf[opcode - OP_put_loc0];
    case OP_put_loc8: return &sf->var_buf[pc[2]];
    case OP_put_loc: case OP_put_loc_check: return &sf->var_buf[get_u16(pc + 2)];
    case OP_put_var_ref0: case OP_put_var_ref1: case OP_put_var_ref2: case OP_put_var_ref3: return shared[opcode - OP_put_var_ref0]->pvalue;
    case OP_put_var_ref: case OP_put_var_ref_check: return shared[get_u16(pc + 2)]->pvalue;
    case OP_put_field: {
        JSProperty *property;
        if (pc[0] == OP_dup || sp - 3 < frame->stack || JS_VALUE_GET_TAG(sp[-3]) != JS_TAG_OBJECT) return NULL;
        const JSShapeProperty *found = find_own_property(&property, JS_VALUE_GET_OBJ(sp[-3]), get_u32(pc + 2));
        return found && (found->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE ? &property->u.value : NULL;
    }
    default: return NULL;
    }
}
static no_inline int jitAdd(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSContext *ctx = frame->ctx;
    JitText more, first;
    if (JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_STRING && jitTextOf(sp[-1], &more)) {
        JSString *before = JS_VALUE_GET_STRING(sp[-2]), *after;
        const JSValue *holder = JS_REF_COUNT(before) <= 2 ? jitNextHolder(frame, sp, pc) : NULL;
        int isIts = holder && JS_VALUE_GET_TAG(*holder) == JS_TAG_STRING && JS_VALUE_GET_STRING(*holder) == before;
        after = jitJoin(ctx, before, more.text, more.length, more.isWide, JS_REF_COUNT(before) == 1 + isIts, isIts);
        if (!after) return jitCases[opcode](frame, sp, pc, opcode);
        if (after != before) js_free_string(ctx->rt, before);
        JS_FreeValue(ctx, sp[-1]);
        sp[-2] = JS_MKPTR(JS_TAG_STRING, after);
        return 0;
    }
    if (JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_INT && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_STRING && jitTextOf(sp[-2], &first) && jitTextOf(sp[-1], &more) && more.length <= JS_STRING_ROPE_SHORT_LEN) {
        JSString *made = js_alloc_string_rt(ctx->rt, (int)(first.length + more.length), more.isWide);
        if (!made) return jitCases[opcode](frame, sp, pc, opcode);
        jitCopyText(made, 0, first.text, first.length, 0);
        jitCopyText(made, first.length, more.text, more.length, more.isWide);
        if (!more.isWide) str8(made)[made->len] = 0;
        JS_FreeValue(ctx, sp[-1]);
        sp[-2] = JS_MKPTR(JS_TAG_STRING, made);
        return 0;
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}
static int jitTextsAreSame(JSString *a, JSString *b) { return js_string_eq(a, b); }
// ===, ==, !== and != of two texts
static no_inline int jitSameText(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    if (JS_VALUE_GET_TAG(sp[-2]) != JS_TAG_STRING || JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_STRING) return jitCases[opcode](frame, sp, pc, opcode);
    JSString *a = JS_VALUE_GET_STRING(sp[-2]), *b = JS_VALUE_GET_STRING(sp[-1]);
    int isSame = a == b || (!(a->atom_type == JS_ATOM_TYPE_STRING && b->atom_type == JS_ATOM_TYPE_STRING) && js_string_eq(a, b));
    js_free_string(frame->rt, a);
    js_free_string(frame->rt, b);
    sp[-2] = js_bool(isSame == (opcode == OP_strict_eq || opcode == OP_eq));
    return 0;
}

// object[name], where the name is one that is known: what it has or inherits, if that is a plain value.
static JSProperty *jitNamed(JSObject *p, JSString *name, JSRuntime *rt, int isPut, JSShapeProperty **found)
{
    if (name->atom_type != JS_ATOM_TYPE_STRING) return NULL;
    JSAtom atom = js_get_atom_index(rt, name);
    JSProperty *property;
    for (JSObject *one = p; one; one = one->shape->proto) {
        if (one->is_exotic && one->class_id != JS_CLASS_ARRAY) return NULL;
        *found = find_own_property(&property, one, atom);
        if (*found) return (*found)->flags & JS_PROP_TMASK ? NULL : property;
        if (isPut) return NULL;
    }
    return NULL;
}
static no_inline int jitPutElement(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    if (JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_STRING) {
        JSShapeProperty *found;
        JSProperty *property = jitNamed(JS_VALUE_GET_OBJ(sp[-3]), JS_VALUE_GET_STRING(sp[-2]), frame->rt, 1, &found);
        if (property && (found->flags & (JS_PROP_WRITABLE | JS_PROP_LENGTH)) == JS_PROP_WRITABLE) {
            JSValue before = property->u.value;
            property->u.value = sp[-1];
            JS_FreeValue(frame->ctx, before);
            JS_FreeValue(frame->ctx, sp[-2]);
            JS_FreeValue(frame->ctx, sp[-3]);
            return 0;
        }
    }
    if (JS_VALUE_GET_TAG(sp[-3]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_INT) {
        JSObject *p = JS_VALUE_GET_OBJ(sp[-3]);
        if (p->class_id == JS_CLASS_ARRAY && (uint32_t)JS_VALUE_GET_INT(sp[-2]) == p->u.array.count && jitPush(frame->ctx, sp[-3], sp[-1])) { JS_FreeValue(frame->ctx, sp[-3]); return 0; }
    }
    return jitCases[opcode](frame, sp, pc, opcode);
}

// Is it a plain object, or an Array as they are made, whose end is only to give back what it holds?
static inline int jitEndsPlainly(const JSRuntime *rt, const JSObject *p)
{
    if (rt->gc_phase != JS_GC_PHASE_NONE || p->first_weak_ref) return 0;
    const JSShape *shape = p->shape;
    if (p->class_id == JS_CLASS_ARRAY) return p->fast_array && shape->prop_count == 1 && !JS_VALUE_HAS_REF_COUNT(p->prop[0].u.value);
    if (p->class_id != JS_CLASS_OBJECT || shape->prop_count > 16 || rt->class_array[JS_CLASS_OBJECT].finalizer) return 0;
    const JSShapeProperty *properties = get_shape_prop(shape);
    int flags = 0;
    for (int index = 0; index < shape->prop_count; index++) flags |= properties[index].flags;
    return !(flags & JS_PROP_TMASK);
}
// The last reference to it is gone. Such an object waits for its turn, one after the other by the list it was in: so a long
// chain needs no stack.
static inline void jitEnd(JSRuntime *rt, JSValue value, JSObject **waiting)
{
    JSObject *p = JS_VALUE_GET_OBJ(value);
    if (JS_VALUE_GET_TAG(value) != JS_TAG_OBJECT || !jitEndsPlainly(rt, p)) { js_free_value_rt(rt, value); return; }
    remove_gc_object(&p->header);
    p->header.link.next = (struct list_head *)*waiting;
    *waiting = p;
}
static inline void jitRelease(JSRuntime *rt, JSValue value, JSObject **waiting)
{
    if (JS_VALUE_HAS_REF_COUNT(value) && JS_REF_COUNT_DEC(JS_VALUE_GET_PTR(value)) <= 0) jitEnd(rt, value, waiting);
}
static void jitFree(JSRuntime *rt, JSValue value)
{
    JSObject *waiting = NULL;
    jitEnd(rt, value, &waiting);
    while (waiting) {
        JSObject *p = waiting;
        JSProperty *properties = p->prop;
        int isArray = p->class_id == JS_CLASS_ARRAY, size = isArray ? (int)p->u.array.u1.size : p->shape->prop_size;
        waiting = (JSObject *)p->header.link.next;
        if (isArray) {
            const JSValue *values = p->u.array.u.values;
            uint32_t count = p->u.array.count;
            for (uint32_t index = 0; index < count; index++) {
                if (index + 8 < count && JS_VALUE_HAS_REF_COUNT(values[index + 8])) __builtin_prefetch((char *)JS_VALUE_GET_PTR(values[index + 8]) + offsetof(JSObject, shape), 1);
                jitRelease(rt, values[index], &waiting);
            }
        } else for (int index = 0; index < p->shape->prop_count; index++) jitRelease(rt, properties[index].u.value, &waiting);
        js_free_shape(rt, p->shape);
        JitSpare *spare = !MOST_SPARE || size < 0 || size >= SPARE_SIZES || p->is_prototype || (!isArray && p->is_exotic) || !p->extensible || p->tmp_mark || p->is_HTMLDDA || p->is_constructor || p->is_uncatchable_error ? NULL : jitSpare(rt);
        if (!spare || (isArray ? spare->arrayCounts : spare->counts)[size] >= MOST_SPARE) {
            if (isArray) js_free_rt(rt, p->u.array.u.values);
            js_free_rt(rt, properties);
            js_free_rt(rt, p);
            continue;
        }
        p->free_mark = 1;
        p->class_id = 0;
        p->shape = NULL;
        if (isArray) {
            p->u.array.count = 0;
            p->first_weak_ref = (JSWeakRefRecord *)spare->arrays[size];
            spare->arrays[size] = p;
            spare->arrayCounts[size]++;
        } else {
            p->u.opaque = spare->objects[size];
            spare->objects[size] = p;
            spare->counts[size]++;
        }
    }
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
#define IS_PLAIN 0x100          // with the count: a function that is called as one, not as a method
static int jitCanInline(const JSFunctionBytecode *b, int count, int depth, const JSContext *realm)
{
    int isPlain = count & IS_PLAIN;
    count &= 0xFF;
    const JitCode *jit = b->jit;
    const uint8_t *code = b->byte_code_buf;
    uint32_t methods[8], methodCount = 0;
    if (!jit || jit->isStale || jit->usesArguments || depth >= INLINE_DEPTH || b->byte_code_len > INLINE_LENGTH || b->arg_count > count || b->var_count > 6 || b->var_ref_count || b->func_kind != JS_FUNC_NORMAL || b->realm != realm) return 0;
    for (int at = 0, next; at < b->byte_code_len; at = next) {
        int opcode = code[at];
        next = at + short_opcode_info(opcode).size;
        switch (opcode) {
        case OP_push_i32: case OP_push_i16: case OP_push_i8: case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2: case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7: break;
        case OP_get_var_ref: case OP_get_var_ref0: case OP_get_var_ref1: case OP_get_var_ref2: case OP_get_var_ref3: case OP_get_var_ref_check:
        case OP_put_var_ref: case OP_put_var_ref0: case OP_put_var_ref1: case OP_put_var_ref2: case OP_put_var_ref3: case OP_put_var_ref_check:
            if (!isPlain) return 0;
            break;
        case OP_push_this:
            if (isPlain) return 0;
            break;
        case OP_get_var: case OP_get_var_undef:
            if (get_u32(code + at + 1) != JS_ATOM_undefined) return 0;
            break;
        case OP_inc: case OP_dec: case OP_post_inc: case OP_post_dec:
            if (jit->ways[at] == WayQuickJS) return 0;
            break;
        case OP_undefined: case OP_null: case OP_push_false: case OP_push_true: case OP_return: case OP_return_undef: case OP_drop: case OP_dup:
        case OP_get_loc: case OP_get_loc8: case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3: case OP_get_loc0_loc1: case OP_put_loc: case OP_put_loc8: case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3:
        case OP_get_arg: case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3: case OP_get_loc_check: case OP_set_loc_uninitialized:
            break;
        case OP_add: case OP_sub: case OP_mul: case OP_div: case OP_and: case OP_or: case OP_xor: case OP_shl: case OP_sar: case OP_shr: case OP_not: case OP_neg: case OP_lnot: case OP_plus: case OP_get_array_el: case OP_put_array_el:
        case OP_lt: case OP_lte: case OP_gt: case OP_gte: case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq:
            if (jit->ways[at] >= WayText) return 0;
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
    if (!jit) return;
    if (jit->waits && jit->tries < 4 && !jit->isStale) { jitIsStale(b, jit); return; }
    if (++jit->looks > 32 && jit->looks % 32) return;
    if (!jit->isStale && jit->looks > (uint32_t)jit->translations * 2 && jit->translations < MOST_TRANSLATIONS && jitReady(b, jit, &slots, &guards) > jit->readyCount) jitIsStale(b, jit);
}

// Machine code calls a function, but there is no time or no stack left, or too few arguments: as the interpreter does it.
static void jitFillFrame(JitFrame *frame, JSRuntime *rt);
static JSValue jitCallPlain(JSObject *function, JSValueConst this_obj, JSValue *argv, int argc, JSContext *caller_ctx, JitFrame *caller, JSObject *newTarget)
{
    if (caller) jitFillFrame(caller, caller_ctx->rt);
    if (caller_ctx->interrupt_counter <= 0) {
        const JSValue caller = caller_ctx->rt->current_stack_frame->cur_func;
        jitLookAgain(function->u.func.function_bytecode);
        if (JS_VALUE_GET_TAG(caller) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(caller)->class_id == JS_CLASS_BYTECODE_FUNCTION) jitLookAgain(JS_VALUE_GET_OBJ(caller)->u.func.function_bytecode);
    }
    return JS_CallInternal(caller_ctx, JS_MKPTR(JS_TAG_OBJECT, function), this_obj, newTarget ? JS_MKPTR(JS_TAG_OBJECT, newTarget) : JS_UNDEFINED, argc, vc(argv), newTarget ? JS_CALL_FLAG_CONSTRUCTOR : 0);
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
    if ((reason & 255) == StoppedByLoop) jitLearnLoop(b, reason);
    if (reason == StoppedByException || (*frame->pc != OP_return && *frame->pc != OP_return_undef)) {
        for (int index = 0; index < b->arg_count; index++) { arguments[index] = old[index]; if (frame->caller) old[index] = JS_UNDEFINED; else js_dup(old[index]); }      // C may still have them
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
        return JS_CallInternal(frame->caller_ctx, JS_MKPTR(JS_TAG_INT, state), frame->this_obj, frame->new_target, frame->argc, frame->argv, JS_CALL_FLAG_GENERATOR);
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
    if (p->u.cfunc.cproto == JS_CFUNC_generic && p->u.cfunc.c_function.generic == js_string_charCodeAt && argc == 1) return WayCharCode;
    if (p->u.cfunc.cproto == JS_CFUNC_generic_magic && p->u.cfunc.c_function.generic_magic == js_map_get && !p->u.cfunc.magic && argc == 1) return WayMapGet;
    if (p->u.cfunc.cproto == JS_CFUNC_generic_magic && p->u.cfunc.c_function.generic_magic == js_array_push && !p->u.cfunc.magic && argc == 1) return WayPush;
    if (p->u.cfunc.cproto != JS_CFUNC_generic_magic) return WayQuickJS;
    int isGet = p->u.cfunc.c_function.generic_magic == js_dataview_getValue, kind = KIND_OF_VIEW(p->u.cfunc.magic);
    if (!isGet && p->u.cfunc.c_function.generic_magic != js_dataview_setValue) return WayQuickJS;
    if (p->u.cfunc.magic == JS_CLASS_BIG_INT64_ARRAY || p->u.cfunc.magic == JS_CLASS_BIG_UINT64_ARRAY || p->u.cfunc.magic == JS_CLASS_FLOAT16_ARRAY) return WayQuickJS;
    return argc < (isGet ? 1 : 2) || argc > (isGet ? 2 : 3) ? WayQuickJS : (isGet ? WayGetView : WaySetView) + kind;
}
#endif

#if JIT_KNOWS_CALLS
// Whether machine code can be called from here: with time and a stack left.
static inline int jitMayInvoke(JSContext *ctx, const JSFunctionBytecode *b, int argc)
{
    return b->jit_call && argc >= b->arg_count && ctx->interrupt_counter >= 2 && ctx->rt->current_stack_frame && b->arg_count <= 8
        && !js_check_stack_overflow(ctx->rt, sizeof(JSValue) * (size_t)(b->var_count + b->stack_size + b->arg_count + 1) + sizeof(JSVarRef *) * b->var_ref_count + sizeof(JitCalled) + 4096);
}
static inline JSValue jitInvoke(JSContext *ctx, JSObject *p, JSValueConst this_obj, JSObject *newTarget, JSValue *arguments, int argc);

// object.name and object.name = value, where that is found by a function, or nowhere in particular.
static JSObject *jitAccessor(JSContext *ctx, JSObject *function, int argc)
{
    return function && function->class_id == JS_CLASS_BYTECODE_FUNCTION && jitMayInvoke(ctx, function->u.func.function_bytecode, argc) ? function : NULL;
}
static JSProperty *jitFindNamed(JSObject *p, JSAtom atom, JSShapeProperty **found)
{
    JSProperty *property;
    for (JSObject *one = p; one; one = one->shape->proto) {
        if (one->is_exotic && one->class_id != JS_CLASS_ARRAY) return NULL;
        *found = find_own_property(&property, one, atom);
        if (*found) return property;
    }
    return NULL;
}
static no_inline int jitGetField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSContext *ctx = frame->ctx;
    JSAtom atom = get_u32(pc + 1);
    JSShapeProperty *found;
    JSProperty *property = JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_OBJECT && !__JS_AtomIsTaggedInt(atom) ? jitFindNamed(JS_VALUE_GET_OBJ(sp[-1]), atom, &found) : NULL;
    JSValue value;
    if (!property) return jitCases[opcode](frame, sp, pc, opcode);
    if (!(found->flags & JS_PROP_TMASK)) value = js_dup(property->u.value);
    else {
        JSObject *getter = (found->flags & JS_PROP_TMASK) == JS_PROP_GETSET ? jitAccessor(ctx, property->u.getset.getter, 0) : NULL;
        if (!getter) return jitCases[opcode](frame, sp, pc, opcode);
        if (frame->b->jit && frame->b->jit->ways[pc - frame->b->byte_code_buf] == WayAccessor) jitLearnAccessor(frame, JS_VALUE_GET_OBJ(sp[-1]), pc, 0);
        js_dup(JS_MKPTR(JS_TAG_OBJECT, getter));
        frame->sf->cur_pc = pc + 5;
        value = jitInvoke(ctx, getter, sp[-1], NULL, sp, 0);
        JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, getter));
        if (JS_IsException(value)) { frame->sp = sp; frame->pc = pc + 5; return -1; }
    }
    if (opcode == OP_get_field2) sp[0] = value;
    else { JS_FreeValue(ctx, sp[-1]); sp[-1] = value; }
    return 0;
}
static no_inline int jitPutField(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    JSContext *ctx = frame->ctx;
    JSAtom atom = get_u32(pc + 1);
    JSShapeProperty *found;
    JSProperty *property = JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT && !__JS_AtomIsTaggedInt(atom) ? jitFindNamed(JS_VALUE_GET_OBJ(sp[-2]), atom, &found) : NULL;
    JSObject *setter = property && (found->flags & JS_PROP_TMASK) == JS_PROP_GETSET ? jitAccessor(ctx, property->u.getset.setter, 1) : NULL;
    if (!setter || !setter->u.func.function_bytecode->jit_keeps_arguments) return jitCases[opcode](frame, sp, pc, opcode);
    if (frame->b->jit && frame->b->jit->ways[pc - frame->b->byte_code_buf] == WayAccessor) jitLearnAccessor(frame, JS_VALUE_GET_OBJ(sp[-2]), pc, 1);
    js_dup(JS_MKPTR(JS_TAG_OBJECT, setter));
    frame->sf->cur_pc = pc + 5;
    JSValue result = jitInvoke(ctx, setter, sp[-2], NULL, sp - 1, 1);
    JS_FreeValue(ctx, JS_MKPTR(JS_TAG_OBJECT, setter));
    JS_FreeValue(ctx, sp[-1]);
    if (JS_IsException(result)) { sp[-1] = JS_UNDEFINED; frame->sp = sp; frame->pc = pc + 5; return -1; }
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, sp[-2]);
    return 0;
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

// Into a function's machine code as other machine code does it: with some registers as there. newTarget: NULL if it is only called.
static inline JSValue jitInvoke(JSContext *ctx, JSObject *p, JSValueConst this_obj, JSObject *newTarget, JSValue *arguments, int argc)
{
    register JSObject *x0 __asm__("x0") = p;
    register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(this_obj), x2 __asm__("x2") = (uint64_t)this_obj.tag, x4 __asm__("x4") = (uint64_t)argc;
    register JSValue *x3 __asm__("x3") = arguments;
    register JSObject *x9 __asm__("x9") = newTarget;
    register JitFrame *x19 __asm__("x19") = NULL;
    register JSContext *x20 __asm__("x20") = ctx;
    register JSRuntime *x27 __asm__("x27") = ctx->rt;
    register uint64_t x28 __asm__("x28") = JS_TAG_FLOAT64;
    register char *x16 __asm__("x16") = (char *)p->u.func.function_bytecode->jit_call + (newTarget ? 4 : 0);        // the first instruction says that there is none
#ifdef __APPLE__
#define X18                     // which nobody uses there
#else
#define X18 "x18",
#endif
    __asm__ volatile("blr x16" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x9), "+r"(x16) : "r"(x19), "r"(x20), "r"(x27), "r"(x28) : "x5", "x6", "x7", "x8", "x10", "x11", "x12", "x13", "x14", "x15", "x17", X18 "x30",
        "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory");
    return (JSValue){ .u.ptr = x0, .tag = (int64_t)x1 };
}


// An array is full: it gets more room. 0: there is none.
static int jitGrowArray(JSContext *ctx, JSObject *p)
{
    uint32_t wanted = p->u.array.count + 1;
    if (!expand_fast_array(ctx, p, wanted < 4 ? 4 : wanted)) return 1;
    JS_FreeValue(ctx, JS_GetException(ctx));
    return 0;
}

// map.get(key) of a Map: without a reference.
static __attribute__((flatten)) JSValue jitMapGet(JSContext *ctx, const JSMapState *map, JSValue key)
{
    if (JS_VALUE_GET_TAG(key) == JS_TAG_INT) { // as map_hash_key does
        JSFloat64Union number = { .d = JS_VALUE_GET_INT(key) };
        const JSMapRecord *one = map->hash_table[wyhash_u64(ctx->rt->hash_key, JS_TAG_FLOAT64, number.u64) & (map->hash_size - 1)];
        for (; one; one = one->hash_next) {
            if (JS_VALUE_GET_TAG(one->key) == JS_TAG_INT ? JS_VALUE_GET_INT(one->key) == JS_VALUE_GET_INT(key) : JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(one->key)) && JS_VALUE_GET_FLOAT64(one->key) == number.d) return one->value;
        }
        return JS_UNDEFINED;
    }
    if (JS_VALUE_GET_TAG(key) == JS_TAG_STRING) {
        const JSString *text = JS_VALUE_GET_STRING(key);
        uint32_t hash = js_string_hash(ctx->rt, (JSString *)text);
        const JSMapRecord *one = map->hash_table[hash & (map->hash_size - 1)];
        for (; one; one = one->hash_next) {
            if (JS_VALUE_GET_TAG(one->key) == JS_TAG_STRING && JS_VALUE_GET_STRING(one->key) == text) return one->value;
            if (one->hash == hash && js_same_value_zero(ctx, one->key, key)) return one->value;
        }
        return JS_UNDEFINED;
    }
    const JSMapRecord *found = map_find_record(ctx, (JSMapState *)map, map_normalize_key(ctx, key));
    return found ? found->value : JS_UNDEFINED;
}

// A function of QuickJS's own, as js_call_c_function calls the most frequent kinds. Whether this has.
static inline int jitCallC(JSContext *caller_ctx, JSObject *p, JSValue function, JSValueConst this_obj, int argc, JSValue *arguments, JSValue *result)
{
    int kind = p->u.cfunc.cproto, length = p->u.cfunc.length;
    JSRuntime *rt = caller_ctx->rt;
    if ((kind != JS_CFUNC_generic && kind != JS_CFUNC_generic_magic) || length > 8 || caller_ctx->interrupt_counter < 2 || js_check_stack_overflow(rt, 1024)) return 0;
    JSStackFrame frame;
    JSContext *ctx = p->u.cfunc.realm;
    JSValue padded[8];
    caller_ctx->interrupt_counter--;
    frame.prev_frame = rt->current_stack_frame;
    frame.is_strict_mode = false;
    frame.is_constructor = false;
    frame.cur_func = function;
    frame.arg_count = argc;
    if (unlikely(argc < length)) {
        for (int index = 0; index < length; index++) padded[index] = index < argc ? arguments[index] : JS_UNDEFINED;
        arguments = padded;
        frame.arg_count = length;
    }
    frame.arg_buf = arguments;
    rt->current_stack_frame = &frame;
    *result = kind == JS_CFUNC_generic ? p->u.cfunc.c_function.generic(ctx, this_obj, argc, vc(arguments)) : p->u.cfunc.c_function.generic_magic(ctx, this_obj, argc, vc(arguments), p->u.cfunc.magic);
    rt->current_stack_frame = frame.prev_frame;
    return 1;
}

// text[index], object[name]
static no_inline __attribute__((flatten)) int jitElement(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode)
{
    if (JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_STRING) {
        JSShapeProperty *found;
        const JSProperty *property = jitNamed(JS_VALUE_GET_OBJ(sp[-2]), JS_VALUE_GET_STRING(sp[-1]), frame->rt, 0, &found);
        if (property) {
            JSValue value = js_dup(property->u.value);
            JS_FreeValue(frame->ctx, sp[-1]);
            JS_FreeValue(frame->ctx, sp[-2]);
            sp[-2] = value;
            return 0;
        }
    }
    if (JS_VALUE_GET_TAG(sp[-2]) == JS_TAG_STRING && JS_VALUE_GET_TAG(sp[-1]) == JS_TAG_INT) {
        JSString *text = JS_VALUE_GET_STRING(sp[-2]);
        int index = JS_VALUE_GET_INT(sp[-1]);
        if (index >= 0 && index < text->len) {
            JSValue one = jitCharacter(frame->ctx, string_get(text, index));
            if (JS_IsException(one)) return jitCases[opcode](frame, sp, pc, opcode);
            JS_FreeValue(frame->ctx, sp[-2]);
            sp[-2] = one;
            return 0;
        }
    }
    return jitCases[opcode](frame, sp, pc, opcode);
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
        if (!jit->isStale && !jitIsOutdated(frame->b, jit) && !isNew && jit->misses[place] < 90 && ++jit->misses[place] % 30 == 0) { if (jit->misses[place] == 90) jit->ways[place] = WayQuickJS; jitIsStale(frame->b, jit); }
    }
    if (likely(JS_VALUE_GET_TAG(function) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(function);
        if (p->class_id == JS_CLASS_BYTECODE_FUNCTION && p->u.func.function_bytecode->jit_call) {
            result = jitInvoke(ctx, p, this_obj, NULL, arguments, argc);
            goto called;
        }
        if (p->class_id == JS_CLASS_C_FUNCTION) {
            JitCode *jit = frame->b->jit;
            if (isMethod && jit->ways[place] == WayCall && jit->misses[place] < 20 && ++jit->misses[place] == 20) {
                jit->ways[place] = (uint8_t)wayOfCall(p, argc, arguments);
                if (jit->ways[place] != WayQuickJS && ++jit->stops > jit->translations * jit->translations / 2) jitIsStale(frame->b, jit);
            }
            if (isMethod && argc == 1 && p->u.cfunc.cproto == JS_CFUNC_generic_magic && p->u.cfunc.c_function.generic_magic == js_array_push && !p->u.cfunc.magic && p->u.cfunc.realm == ctx && jitPush(ctx, this_obj, arguments[0])) {
                sp[-1] = JS_UNDEFINED;      // it is in the array now
                result = js_uint32(JS_VALUE_GET_OBJ(this_obj)->u.array.count);
                goto called;
            }
            if (isMethod && argc == 1 && p->u.cfunc.cproto == JS_CFUNC_generic && JS_VALUE_GET_TAG(this_obj) == JS_TAG_STRING && JS_VALUE_GET_TAG(arguments[0]) == JS_TAG_INT) {
                JSString *text = JS_VALUE_GET_STRING(this_obj);
                int index = JS_VALUE_GET_INT(arguments[0]);
                if (index >= 0 && index < text->len) {
                    if (p->u.cfunc.c_function.generic == js_string_charCodeAt) { result = js_int32(string_get(text, index)); goto called; }
                    if (p->u.cfunc.c_function.generic == js_string_charAt && !JS_IsException(result = jitCharacter(ctx, string_get(text, index)))) goto called;
                }
            }
            if (p->u.cfunc.cproto == JS_CFUNC_f_f && argc == 1) { // Math.sqrt and its like
                JSValue number = arguments[0];
                if (JS_VALUE_GET_TAG(number) == JS_TAG_FLOAT64) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_FLOAT64(number))); goto called; }
                if (JS_VALUE_GET_TAG(number) == JS_TAG_INT) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_INT(number))); goto called; }
            }
            if (jitCallC(ctx, p, function, this_obj, argc, arguments, &result)) goto called;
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

static no_inline bool jitCallNow(JSContext *caller_ctx, JSObject *p, JSFunctionBytecode *b, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags, JSValue *result)
{
#if JIT_KNOWS_CALLS
    int count = b->arg_count, isCopied = flags & JS_CALL_FLAG_COPY_ARGV && !b->jit_keeps_arguments;
    JSObject *newTarget = NULL;
    // With no function below it (a page's clock), its code might be given back while it is in it: jitEnter takes that for a sign that nobody is.
    if (!caller_ctx->rt->current_stack_frame) return false;
    if (flags & ~(JS_CALL_FLAG_COPY_ARGV | JS_CALL_FLAG_CONSTRUCTOR) || count > 8 || caller_ctx->interrupt_counter < 2) return false;
    if (flags & JS_CALL_FLAG_CONSTRUCTOR) {
        if (JS_VALUE_GET_TAG(new_target) != JS_TAG_OBJECT) return false;
        newTarget = JS_VALUE_GET_OBJ(new_target);
    }
    // Its machine code has another way for those without a stack or time, which leads here again.
    if (js_check_stack_overflow(caller_ctx->rt, sizeof(JSValue) * (size_t)(b->var_count + b->stack_size + count + 1) + sizeof(JSVarRef *) * b->var_ref_count + sizeof(JitCalled) + 4096)) return false;
    JSValue copies[8], *arguments = (JSValue *)argv;
    if (isCopied) { arguments = copies; for (int index = 0; index < count; index++) copies[index] = js_dup(argv[index]); }
    if (isCopied && b->jit_has_rest) { for (int index = 0; index < count; index++) JS_FreeValue(caller_ctx, copies[index]); return false; }
    *result = jitInvoke(caller_ctx, p, this_obj, newTarget, arguments, argc);
    if (isCopied) for (int index = 0; index < count; index++) JS_FreeValue(caller_ctx, copies[index]);
    return true;
#else
    return false;
#endif
}

#if JIT_KNOWS_CALLS
enum { LoopReduce = 100 };
#define LOOP_ELEMENT "'use strict';for(;at<n;at++){const x=list[at];if(x===undefined&&!(at in list))"
// The loop for this function, if that can be inside. A copy: whoever has it frees it.
static no_inline JSValue jitLoopFor(JSContext *ctx, JSFunctionBytecode *b, int kind, int argc)
{
    JSRuntime *rt = ctx->rt;
    if (!b->jit || b->jit->isStale || !jitCanInline(b, argc | IS_PLAIN, 0, ctx)) return JS_UNDEFINED;
    if (!rt->jit_loops) {
        if (!(rt->jit_loops = js_malloc_rt(rt, sizeof(JitLoop) * MOST_LOOPS))) return JS_UNDEFINED;
        for (int index = 0; index < MOST_LOOPS; index++) rt->jit_loops[index] = (JitLoop){ .loop = JS_UNDEFINED };
    }
    JitLoop *own = NULL;
    for (int index = 0; index < MOST_LOOPS; index++) {
        JitLoop *one = &rt->jit_loops[index];
        if (one->function == b && one->kind == kind) {
            JSFunctionBytecode *made = JS_VALUE_GET_OBJ(one->loop)->u.func.function_bytecode;
            if (made->jit && !made->jit->isStale && ((made->jit->waits && made->jit->tries < 4) || (one->translations != b->jit->translations && made->jit->translations < MOST_TRANSLATIONS))) jitIsStale(made, made->jit);
            one->translations = b->jit->translations;
            one->isUsed = 1;
            return js_dup(one->loop);
        }
        if (!own && JS_VALUE_GET_TAG(one->loop) != JS_TAG_OBJECT) own = one;
    }
    if (!own) return JS_UNDEFINED;
    const char *source = kind == LoopReduce ? "(function(list,f,at,n,sum){" LOOP_ELEMENT "continue;sum=f(sum,x,at,list)}return sum})"
        : kind == special_map ? "(function(list,f,at,n,made){" LOOP_ELEMENT "return at;made[at]=f(x,at,list)}return n})"
        : kind == special_filter ? "(function(list,f,at,n,made,k){" LOOP_ELEMENT "continue;if(f(x,at,list))made[k++]=x}return k})"
        : kind == special_every ? "(function(list,f,at,n){" LOOP_ELEMENT "continue;if(!f(x,at,list))return 1}return 0})"
        : kind == special_some ? "(function(list,f,at,n){" LOOP_ELEMENT "continue;if(f(x,at,list))return 1}return 0})"
        : "(function(list,f,at,n){" LOOP_ELEMENT "continue;f(x,at,list)}})";
    char *text = js_strdup(ctx, source);
    JSValue loop = text ? JS_EvalInternal(ctx, ctx->global_obj, text, strlen(text), "", 1, JS_EVAL_TYPE_GLOBAL, -1) : JS_EXCEPTION;
    js_free(ctx, text);
    if (JS_VALUE_GET_TAG(loop) != JS_TAG_OBJECT) { if (JS_IsException(loop)) JS_FreeValue(ctx, JS_GetException(ctx)); else JS_FreeValue(ctx, loop); return JS_UNDEFINED; }
    // Making it may have collected garbage.
    if (!rt->jit_loops || JS_VALUE_GET_TAG(own->loop) == JS_TAG_OBJECT) { JS_FreeValue(ctx, loop); return JS_UNDEFINED; }
    JSFunctionBytecode *made = JS_VALUE_GET_OBJ(loop)->u.func.function_bytecode;
    made->jit_is_loop = 1;
    made->jit_heat = JIT_HOT;           // at once
    *own = (JitLoop){ b, js_dup(loop), b->jit ? b->jit->translations : 0, (uint8_t)kind, 1 };
    return loop;
}
#endif
static int64_t jitEvery(JSContext *ctx, JSValueConst list, JSValueConst function, JSValueConst this_arg, int64_t at, int64_t length, int special, JSValueConst made, int64_t *madeCount)
{
#if JIT_KNOWS_CALLS
    JSObject *p = JS_VALUE_GET_OBJ(list), *f = JS_VALUE_GET_OBJ(function), *into = JS_VALUE_GET_TAG(made) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(made) : NULL;
    if (special & special_TA || p->class_id != JS_CLASS_ARRAY || f->class_id != JS_CLASS_BYTECODE_FUNCTION) return at;
    JSFunctionBytecode *b = f->u.func.function_bytecode;
    int isMap = special == special_map, isFilter = special == special_filter;
    if ((isMap || isFilter) && (!into || into->class_id != JS_CLASS_ARRAY || into == p)) return at;
    if (isMap && into->fast_array && into->u.array.count == at && into->u.array.u1.size < length && length < 1 << 24 && expand_fast_array(ctx, into, (uint32_t)length)) return -1;
    for (int tries = 0; at < length; at++) { // it may change anything
        if (!(at & 63) && tries < 3 && length - at >= 32 && length < 1 << 24 && JS_VALUE_GET_TAG(this_arg) == JS_TAG_UNDEFINED && p->fast_array && p->u.array.count == length && ctx->rt->current_stack_frame) {
            JSValue loop = jitLoopFor(ctx, b, special, 3);
            if (JS_VALUE_GET_TAG(loop) == JS_TAG_OBJECT) {
                uint32_t count = (uint32_t)length, before = isMap || isFilter ? into->u.array.count : 0;
                // Nobody else can see the array that is made, so it may have something wrong in it for now.
                int isOwn = !(isMap || isFilter) || (JS_REF_COUNT(into) == 1 && into->fast_array && into->extensible && into->shape == ctx->array_shape && JS_VALUE_GET_TAG(into->prop[0].u.value) == JS_TAG_INT && before == (isMap ? (uint32_t)at : (uint32_t)*madeCount));
                if (isOwn && isFilter) count = before + (uint32_t)(length - at);
                if (isOwn && (isMap || isFilter)) {
                    if (into->u.array.u1.size < count && expand_fast_array(ctx, into, count)) { JS_FreeValue(ctx, loop); return -1; }
                    for (uint32_t index = before; index < count; index++) into->u.array.u.values[index] = JS_UNDEFINED;
                    into->u.array.count = count;
                    into->prop[0].u.value = js_int32((int32_t)count);
                }
                if (isOwn) {
                    JSValueConst arguments[6] = { list, function, js_int32((int32_t)at), js_int32((int32_t)length), made, js_int32((int32_t)before) };
                    JSValue result = JS_Call(ctx, loop, JS_UNDEFINED, isFilter ? 6 : isMap ? 5 : 4, arguments);
                    JS_FreeValue(ctx, loop);
                    if (JS_IsException(result)) return -1;
                    int number = JS_VALUE_GET_TAG(result) == JS_TAG_INT ? JS_VALUE_GET_INT(result) : 0;
                    if (isMap || isFilter) {
                        for (uint32_t index = (uint32_t)number; index < count; index++) { JSValue one = into->u.array.u.values[index]; into->u.array.u.values[index] = JS_UNDEFINED; JS_FreeValue(ctx, one); }
                        into->u.array.count = (uint32_t)number;
                        into->prop[0].u.value = js_int32(isMap ? (int32_t)length : number);
                        if (isFilter) { *madeCount = number; return length; }
                        if (number == length) return length;
                        at = number;            // there is nothing
                        break;
                    }
                    return number ? JIT_DECIDED : length;
                }
            }
            JS_FreeValue(ctx, loop);
            tries++;
        }
        if (!p->fast_array || at >= p->u.array.count || b->arg_count > 3 || !b->jit_keeps_arguments || !jitMayInvoke(ctx, b, 3)) break;
        JSValue values[3] = { js_dup(p->u.array.u.values[at]), js_int32((int32_t)at), unsafe_unconst(list) };
        JSValue result = jitInvoke(ctx, f, this_arg, NULL, values, 3);
        if (JS_IsException(result)) { JS_FreeValue(ctx, values[0]); return -1; }
        if (isMap) {
            if (jitIsNext(made, at, JS_PROP_C_W_E | JS_PROP_THROW) && at < into->u.array.u1.size && (uint32_t)at < (uint32_t)JS_VALUE_GET_INT(into->prop[0].u.value) && JS_VALUE_GET_TAG(into->prop[0].u.value) == JS_TAG_INT) into->u.array.u.values[into->u.array.count++] = result;
            else if (JS_DefinePropertyValueInt64(ctx, made, at, result, JS_PROP_C_W_E | JS_PROP_THROW) < 0) { JS_FreeValue(ctx, values[0]); return -1; }
        } else {
            int isYes = JS_VALUE_GET_TAG(result) <= JS_TAG_UNDEFINED && JS_VALUE_GET_TAG(result) >= 0 ? JS_VALUE_GET_INT(result) != 0 : JS_ToBoolFree(ctx, result);
            if (isFilter && isYes) {
                if (jitPush(ctx, made, values[0])) { ++*madeCount; continue; }
                if (JS_DefinePropertyValueInt64Const(ctx, made, (*madeCount)++, values[0], JS_PROP_C_W_E | JS_PROP_THROW) < 0) { JS_FreeValue(ctx, values[0]); return -1; }
            } else if ((special == special_every && !isYes) || (special == special_some && isYes)) { JS_FreeValue(ctx, values[0]); return JIT_DECIDED; }
        }
        JS_FreeValue(ctx, values[0]);
    }
#endif
    return at;
}

static int64_t jitReduce(JSContext *ctx, JSValueConst list, JSValueConst function, int64_t at, int64_t length, JSValue *sum)
{
#if JIT_KNOWS_CALLS
    JSObject *p = JS_VALUE_GET_OBJ(list), *f = JS_VALUE_GET_OBJ(function);
    if (p->class_id != JS_CLASS_ARRAY || f->class_id != JS_CLASS_BYTECODE_FUNCTION) return at;
    JSFunctionBytecode *b = f->u.func.function_bytecode;
    for (int tries = 0; at < length; at++) {
        if (!(at & 63) && tries < 3 && length - at >= 32 && length < 1 << 24 && p->fast_array && p->u.array.count == length && ctx->rt->current_stack_frame) {
            JSValue loop = jitLoopFor(ctx, b, LoopReduce, 4);
            if (JS_VALUE_GET_TAG(loop) == JS_TAG_OBJECT) {
                JSValueConst arguments[5] = { list, function, js_int32((int32_t)at), js_int32((int32_t)length), *sum };
                JSValue result = JS_Call(ctx, loop, JS_UNDEFINED, 5, arguments);
                JS_FreeValue(ctx, loop);
                if (JS_IsException(result)) return -1;
                JS_FreeValue(ctx, *sum);
                *sum = result;
                return length;
            }
            tries++;
        }
        if (!p->fast_array || at >= p->u.array.count || b->arg_count > 4 || !b->jit_keeps_arguments || !jitMayInvoke(ctx, b, 4)) break;
        JSValue values[4] = { *sum, js_dup(p->u.array.u.values[at]), js_int32((int32_t)at), unsafe_unconst(list) };
        JSValue result = jitInvoke(ctx, f, JS_UNDEFINED, NULL, values, 4);
        JS_FreeValue(ctx, values[1]);
        if (JS_IsException(result)) return -1;
        JS_FreeValue(ctx, *sum);
        *sum = result;
    }
#endif
    return at;
}

// new: as JS_CallConstructorInternal does it, but it remembers with which shape the objects of a constructor begin.
static int jitConstruct(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, JitSlot *slot, JitCode *owner)
{
    JSContext *ctx = frame->ctx;
    int argc = get_u16(pc + 1);
    JSValue *arguments = sp - argc, function = arguments[-2], made, result;
    JSObject *p = JS_VALUE_GET_TAG(function) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(function) : NULL;
    JSProperty *property;
    JSShapeProperty *found;
    if (!p || p->class_id != JS_CLASS_BYTECODE_FUNCTION || !p->is_constructor || JS_VALUE_GET_TAG(arguments[-1]) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(arguments[-1]) != p || p->u.func.function_bytecode->is_derived_class_constructor) goto slowly;
    found = find_own_property(&property, p, JS_ATOM_prototype);
    if (!found || found->flags & JS_PROP_TMASK || JS_VALUE_GET_TAG(property->u.value) != JS_TAG_OBJECT) goto slowly;
    if (!slot->shape || slot->shape->proto != JS_VALUE_GET_OBJ(property->u.value)) {
        // With room for all that the constructor gives it, as far as that can be seen.
        const JSFunctionBytecode *constructor = p->u.func.function_bytecode;
        int room = 0;
        for (int at = 0; at < constructor->byte_code_len; at += short_opcode_info(constructor->byte_code_buf[at]).size) room += constructor->byte_code_buf[at] == OP_put_field;
        JSShape *roomy = room > JS_PROP_INITIAL_SIZE && room <= 32 ? js_new_shape2(ctx, JS_VALUE_GET_OBJ(property->u.value), room <= 4 ? 4 : room <= 8 ? 8 : room <= 16 ? 16 : 32, room) : NULL;
        if (room > JS_PROP_INITIAL_SIZE && room <= 32 && !roomy) goto failed;
        if (roomy) roomy->jit_watched = 0;
        made = roomy ? JS_NewObjectFromShape(ctx, roomy, JS_CLASS_OBJECT, NULL) : JS_NewObjectProtoClass(ctx, property->u.value, JS_CLASS_OBJECT);
        if (JS_IsException(made)) goto failed;
        JSShape *shape = JS_VALUE_GET_OBJ(made)->shape;
        if (jitMayLearn(ctx->rt, owner) && shape->is_hashed) {
            jitHoldShape(ctx->rt, shape);
            *slot = (JitSlot){ shape, NEW_SLOT, 0 };
            shape->jit_watched = 1;
            jitWatch(ctx->rt, owner, shape);
            if (jitRemember(ctx, p, JS_ATOM_prototype, 0, &slot[1])) jitWatch(ctx->rt, owner, slot[1].shape);       // where the constructor has its prototype
        }
    } else {
        made = jitNewPlain(ctx, js_dup_shape(slot->shape));
        if (JS_IsException(made)) goto failed;
    }
    frame->sf->cur_pc = pc + 3;
    JSFunctionBytecode *b = p->u.func.function_bytecode;
#if JIT_KNOWS_CALLS
    if (likely(jitMayInvoke(ctx, b, argc))) result = jitInvoke(ctx, p, made, p, arguments, argc);
    else
#endif
        result = JS_CallInternal(ctx, function, made, function, argc, vc(arguments), JS_CALL_FLAG_CONSTRUCTOR);
    if (JS_VALUE_GET_TAG(result) == JS_TAG_OBJECT || JS_IsException(result)) JS_FreeValue(ctx, made);
    else { JS_FreeValue(ctx, result); result = made; }
    if (JS_IsException(result)) goto failed;
    for (int index = -2; index < argc; index++) JS_FreeValue(ctx, arguments[index]);
    arguments[-2] = result;
    return 0;
failed:
    frame->sp = sp;
    frame->pc = pc + 3;
    return -1;
slowly:
    return jitCases[opcode](frame, sp, pc, opcode);
}

// A function of whole numbers that calls itself (Arm64.h, translateWhole) met something else: it was all done for nothing.
static void jitNotWhole(JSFunctionBytecode *b) { if (++b->jit_not_whole == 3 && b->jit) jitIsStale(b, b->jit); }
// It has called itself for long. Whether it is to stop.
static int jitAskWhole(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    if (!rt->interrupt_handler || !rt->interrupt_handler(rt, rt->interrupt_opaque)) return 0;
    ctx->interrupt_counter = 1;         // whoever does it the usual way asks at once
    return 1;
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
    if (jit && jit->hasNew && place && !jit->isStale) jitIsStale(b, jit);         // a loop that goes on for long: it is worth it
    if (jit && jit->waits && place && jit->tries < 4 && !jit->isStale) jitIsStale(b, jit);         // in a loop its variables are there, and what it calls may be machine code by now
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
    frame.caller = NULL;
    frame.isConstructed = JS_VALUE_GET_TAG(new_target) != JS_TAG_UNDEFINED;
    frame.isFilled = 1;
    frame.unset[0] = frame.unset[1] = 0;
    int64_t reason = jitRun(jit, &frame, jit->entries[place]);
    jitSettle(&frame);
    if (reason == StoppedByGuess) jitLearn(jit, &frame);
    if ((reason & 255) == StoppedByLoop) jitLearnLoop(b, reason);
    return (JitPlace){ (JSValue *)((uintptr_t)frame.sp | (reason == StoppedByException)), frame.pc };
}
#endif
