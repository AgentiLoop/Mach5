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
} JitFrame;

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
#else

_Static_assert(sizeof(JSValue) == 16 && offsetof(JSValue, tag) == 8 && sizeof(JSProperty) == 16 && sizeof(JSShapeProperty) == 8, "as the instructions here expect");
_Static_assert(JS_PROP_TMASK == 3 << 4 && JS_PROP_C_W_E == 7 && JS_TAG_INT == 0 && JS_TAG_BOOL == 1 && JS_TAG_UNDEFINED == 3 && JS_TAG_FLOAT64 == 8 && JS_TAG_OBJECT == -1, "as the instructions here expect");

// MARK: - What is kept of a translated function

enum { WayIntegers = 0, WayNumbers = 1, WayQuickJS = 255 };    // of an instruction; for arrays: the class of the typed array
enum { StoppedHere = 0, StoppedByException = 1, StoppedByGuess = 2 };

typedef struct JitCode {
    struct JitCode *older;      // still being run by somebody
    uint8_t *code;
    size_t codeBytes;
    uint32_t *entries;          // for each place in the bytecode where a jump leads: where its machine code is
    uint16_t *depths;           // and how much is on the stack there
    uint32_t *guesses;          // for each instruction with a property: where in the object it was
    uint8_t *ways, *misses;     // of each instruction
    int activeCount, translations;
    uint8_t isStale, usesArguments;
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
static void *jitTakeCode(JSRuntime *rt, const uint32_t *code, size_t bytes)
{
    char *place = malloc(bytes);
    if (!place) return NULL;
    memcpy(place, code, bytes);
    uint64_t kind;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(kind));
    uintptr_t dataLine = 4u << (kind >> 16 & 15), codeLine = 4u << (kind & 15), end = (uintptr_t)place + bytes;
    for (uintptr_t at = (uintptr_t)place & ~(dataLine - 1); at < end; at += dataLine) __asm__ volatile("dc cvau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t at = (uintptr_t)place & ~(codeLine - 1); at < end; at += codeLine) __asm__ volatile("ic ivau, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb ish; isb" ::: "memory");
    return place;
}
static void jitGiveCode(JSRuntime *rt, void *code, size_t bytes) { free(code); }
#endif

static void jitGiveBack(JSRuntime *rt, JitCode *jit)
{
    if (jit->code) jitGiveCode(rt, jit->code, jit->codeBytes);
    js_free_rt(rt, jit->entries);
    js_free_rt(rt, jit->depths);
    js_free_rt(rt, jit->guesses);
    js_free_rt(rt, jit->ways);
    js_free_rt(rt, jit->misses);
    js_free_rt(rt, jit);
}

static void jitForget(JSRuntime *rt, JSFunctionBytecode *b)
{
    for (JitCode *jit = b->jit, *older; jit; jit = older) { older = jit->older; jitGiveBack(rt, jit); }
    b->jit = NULL;
}

// MARK: - What the machine code calls

static uint8_t jitReturn[] = { OP_return };     // for a call at a function's end: where the interpreter goes on with its result

static int64_t jitRun(JitCode *jit, JitFrame *frame, uint32_t entry)
{
    typedef int64_t Enter(JitFrame *, void *, JSValue *, JSValue *, JSValue *, JSVarRef **);
    jit->activeCount++;
    int64_t reason = ((Enter *)(void *)jit->code)(frame, jit->code + entry, frame->stack, frame->sf->var_buf, frame->sf->arg_buf, frame->function->u.func.var_refs);
    jit->activeCount--;
    return reason;
}

// The machine code expected something else of the instruction it stopped at: from now on it is to expect this.
static void jitLearn(JitCode *jit, JitFrame *frame)
{
    const uint8_t *pc = frame->pc;
    const JSValue *sp = frame->sp;
    uint32_t place = (uint32_t)(pc - frame->b->byte_code_buf);
    uint8_t *way = &jit->ways[place], next = WayQuickJS;
    int first, second = JS_TAG_INT, object = 0;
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
    default: break;
    }
    if (object) {
        if (JS_VALUE_GET_TAG(sp[object]) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(sp[object + 1]) == JS_TAG_INT) {
            const JSObject *p = JS_VALUE_GET_OBJ(sp[object]);
            int class = p->class_id;
            if (class == (*way ? *way : JS_CLASS_ARRAY) && ++jit->misses[place] < 4) return;    // beyond its end: that happens
            if (*way == 0 && class >= JS_CLASS_UINT8C_ARRAY && class <= JS_CLASS_FLOAT64_ARRAY && class < WayQuickJS) next = (uint8_t)class;
        }
    }
    *way = jit->translations > 12 ? WayQuickJS : next;
    jit->isStale = 1;
    frame->b->jit_is_short = 0;     // so that it is translated again
}

// A property that is not where it was expected: looks where it is, and does what the instruction does.
static int jitProperty(JitFrame *frame, JSValue *sp, uint8_t *pc, int opcode, uint32_t *guess)
{
    JSValue object = sp[opcode == OP_put_field ? -2 : -1];
    JSProperty *property;
    JitCode *jit = frame->b->jit;
    uint32_t place = (uint32_t)(pc - frame->b->byte_code_buf);
    if (JS_VALUE_GET_TAG(object) == JS_TAG_OBJECT && find_own_property(&property, JS_VALUE_GET_OBJ(object), get_u32(pc + 1))) *guess = (uint32_t)(property - JS_VALUE_GET_OBJ(object)->prop);
    if (jit->misses[place] < 100 && ++jit->misses[place] == 100 && jit->translations <= 12) { jit->ways[place] = WayQuickJS; jit->isStale = 1; frame->b->jit_is_short = 0; }
    return jitCases[opcode](frame, sp, pc, opcode);
}

#if JIT_KNOWS_CALLS
// A call of a function that has machine code: what JS_CallInternal does around a function, without the interpreter.
// The arguments become the function's: their places are left with nothing in them.
static JSValue jitCallTranslated(JSContext *caller_ctx, JSValueConst func_obj, JSValueConst this_obj, int argc, JSValue *argv)
{
    JSRuntime *rt = caller_ctx->rt;
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    JSFunctionBytecode *b = p->u.func.function_bytecode;
    JitCode *jit = b->jit;
    JSAsyncFunctionState state;
    JSStackFrame *sf = &state.frame;
    JitFrame frame;
    JSValue *values, result;
    size_t bytes = sizeof(JSValue) * (b->arg_count + b->var_count + b->stack_size) + sizeof(JSVarRef *) * b->var_ref_count;
    int i, given = min_int(argc, b->arg_count);
    if (js_poll_interrupts(caller_ctx)) return JS_EXCEPTION;
    if (js_check_stack_overflow(rt, bytes)) return JS_ThrowStackOverflow(caller_ctx);
    values = alloca(bytes);
    for (i = 0; i < given; i++) { values[i] = argv[i]; argv[i] = JS_UNDEFINED; }
    for (; i < b->arg_count + b->var_count; i++) values[i] = JS_UNDEFINED;
    sf->is_strict_mode = b->is_strict_mode;
    sf->is_constructor = false;
    sf->arg_count = b->arg_count;
    sf->cur_func = unsafe_unconst(func_obj);
    sf->arg_buf = values;
    sf->var_buf = values + b->arg_count;
    frame.stack = sf->var_buf + b->var_count;
    sf->var_refs = (JSVarRef **)(frame.stack + b->stack_size);
    sf->var_ref_count = b->var_ref_count;
    for (i = 0; i < b->var_ref_count; i++) sf->var_refs[i] = NULL;
    sf->cur_gc_obj = NULL;
    sf->cur_pc = NULL;
    sf->cur_sp = NULL;
    sf->prev_frame = rt->current_stack_frame;
    rt->current_stack_frame = sf;
    frame.sf = sf; frame.ctx = b->realm; frame.caller_ctx = caller_ctx; frame.rt = rt; frame.b = b; frame.function = p;
    frame.this_obj = this_obj; frame.new_target = JS_UNDEFINED; frame.argc = argc; frame.flags = 0; frame.argv = vc(argv);
    int64_t reason = jitRun(jit, &frame, jit->entries[0]);
    if (reason == StoppedByGuess) jitLearn(jit, &frame);
    if (reason == StoppedByException || (*frame.pc != OP_return && *frame.pc != OP_return_undef)) {
        // The interpreter goes on, as it does with a function that has waited.
        rt->current_stack_frame = sf->prev_frame;
        state.this_val = JS_UNDEFINED;
        state.argc = argc;
        state.throw_flag = reason == StoppedByException;
        sf->cur_sp = frame.sp;
        sf->cur_pc = frame.pc;
        if (caller_ctx->interrupt_counter < 2) caller_ctx->interrupt_counter = 2;       // it asks first; not twice for one call
        return JS_CallInternal(caller_ctx, JS_MKPTR(JS_TAG_INT, &state), this_obj, JS_UNDEFINED, argc, vc(argv), JS_CALL_FLAG_GENERATOR);
    }
    result = *frame.pc == OP_return ? *--frame.sp : JS_UNDEFINED;
    if (sf->var_ref_count) close_var_refs(rt, sf);
    for (JSValue *value = values; value < frame.sp; value++) JS_FreeValueRT(rt, *value);
    rt->current_stack_frame = sf->prev_frame;
    return result;
}
#endif

static int jitCall(JitFrame *frame, JSValue *sp, uint8_t *pc, int argc, int isMethod)
{
    JSContext *ctx = frame->ctx;
    JSValue *arguments = sp - argc, function = arguments[-1], result;
    JSValueConst this_obj = isMethod ? arguments[-2] : JS_UNDEFINED;
    frame->sf->cur_pc = pc;
#if JIT_KNOWS_CALLS
    if (likely(JS_VALUE_GET_TAG(function) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(function);
        if (p->class_id == JS_CLASS_BYTECODE_FUNCTION) {
            JitCode *jit = p->u.func.function_bytecode->jit;
#ifdef JIT_LEARN
            if (jitLeftOut[0]) jit = NULL; else jitReached[0][0]++;
#endif
            if (jit && jit->code && !jit->isStale && !jit->usesArguments) { result = jitCallTranslated(ctx, function, this_obj, argc, arguments); goto called; }
        } else if (p->class_id == JS_CLASS_C_FUNCTION && p->u.cfunc.cproto == JS_CFUNC_f_f && argc == 1) {
            // Math.sqrt and its like.
            JSValue number = arguments[0];
            if (JS_VALUE_GET_TAG(number) == JS_TAG_FLOAT64) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_FLOAT64(number))); goto called; }
            if (JS_VALUE_GET_TAG(number) == JS_TAG_INT) { result = js_number(p->u.cfunc.c_function.f_f(JS_VALUE_GET_INT(number))); goto called; }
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
    if (!jit || jit->isStale) {
        jit = jitTranslate(rt, b, jit);
        if (!jit) { b->jit_heat = INT32_MIN; return (JitPlace){ sp, pc }; }
        if (b->jit_is_short) return (JitPlace){ sp, pc };
    }
    frame.stack = sf->var_buf + b->var_count;
    if (!jit->entries[place] || jit->depths[place] != sp - frame.stack) return (JitPlace){ sp, pc };
    frame.sf = sf; frame.ctx = b->realm; frame.caller_ctx = caller_ctx; frame.rt = rt; frame.b = b; frame.function = p;
    frame.this_obj = this_obj; frame.new_target = new_target; frame.argc = argc; frame.flags = flags; frame.argv = argv;
    int64_t reason = jitRun(jit, &frame, jit->entries[place]);
    if (reason == StoppedByGuess) jitLearn(jit, &frame);
    return (JitPlace){ (JSValue *)((uintptr_t)frame.sp | (reason == StoppedByException)), frame.pc };
}
#endif
