// In front of QuickJS's interpreter (Tools/addjit.py puts it there): how a busy function gets into machine code.
#ifndef JIT_HOT
#define JIT_HOT 300         // so many calls and jumps in a function until it is translated
#endif

#ifndef JIT_SHORT
#define JIT_SHORT 40        // instructions
#endif

typedef struct { JSValue *sp; uint8_t *pc; } JitPlace;      // where the interpreter goes on; sp + 1: with an exception
static no_inline JitPlace jitEnter(JSStackFrame *sf, JSValue *sp, uint8_t *pc, JSContext *caller_ctx, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags);

// A function that QuickJS's own calls, as sort does the one it was given: straight to its machine code. args may not be changed if they are to be copied.
static no_inline bool jitCallNow(JSContext *caller_ctx, JSObject *p, JSFunctionBytecode *b, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags, JSValue *result);
#define JIT_CALL_HOOK() do { \
        JSValue result; \
        if (b->jit_call && argc >= b->arg_count && jitCallNow(caller_ctx, p, b, this_obj, new_target, argc, argv, flags, &result)) return result; \
    } while (0)

// map, filter, forEach, some and every of an Array with a function that is machine code: goes as far as nothing is in the way, and says
// how far. Less than 0: an exception; with JIT_DECIDED: some or every know their answer.
#define JIT_DECIDED ((int64_t)1 << 60)
static int64_t jitEvery(JSContext *ctx, JSValueConst list, JSValueConst function, JSValueConst this_arg, int64_t at, int64_t length, int special, JSValueConst made, int64_t *madeCount);
static int64_t jitReduce(JSContext *ctx, JSValueConst list, JSValueConst function, int64_t at, int64_t length, JSValue *sum);

#define JIT_CALL_HERE() do { \
        if (likely(JS_VALUE_GET_TAG(func_obj) == JS_TAG_OBJECT) && JS_VALUE_GET_OBJ(func_obj)->class_id == JS_CLASS_BYTECODE_FUNCTION) { \
            JSObject *p = JS_VALUE_GET_OBJ(func_obj); \
            JSFunctionBytecode *b = p->u.func.function_bytecode; \
            JSValue result; \
            if (b->jit_call && argc >= b->arg_count && jitCallNow(ctx, p, b, this_obj, JS_UNDEFINED, argc, argv, JS_CALL_FLAG_COPY_ARGV, &result)) return result; \
        } \
    } while (0)

// (a, b) => a - b or b - a, with numbers: most of what sort is given.
static inline bool jitDifference(JSValueConst method, const JSValueConst *values, JSValue *result)
{
    int64_t first = JS_VALUE_GET_TAG(values[0]), second = JS_VALUE_GET_TAG(values[1]);
    if (((first != JS_TAG_INT) & (first != JS_TAG_FLOAT64)) | ((second != JS_TAG_INT) & (second != JS_TAG_FLOAT64)) || JS_VALUE_GET_OBJ(method)->class_id != JS_CLASS_BYTECODE_FUNCTION) return false;
    const JSFunctionBytecode *b = JS_VALUE_GET_OBJ(method)->u.func.function_bytecode;
    const uint8_t *code = b->byte_code_buf;
    if (b->byte_code_len != 4 || b->func_kind != JS_FUNC_NORMAL || b->arg_count < 2 || code[2] != OP_sub || code[3] != OP_return) return false;
    double a = first == JS_TAG_INT ? JS_VALUE_GET_INT(values[0]) : JS_VALUE_GET_FLOAT64(values[0]), c = second == JS_TAG_INT ? JS_VALUE_GET_INT(values[1]) : JS_VALUE_GET_FLOAT64(values[1]);
    if (code[0] == OP_get_arg0 && code[1] == OP_get_arg1) *result = js_float64(a - c);
    else if (code[0] == OP_get_arg1 && code[1] == OP_get_arg0) *result = js_float64(c - a);
    else return false;
    return true;
}

// A short function without a loop is over before the way in and out has paid off: only machine code calls its machine code.
#define JIT_HOOK() do { \
        if (unlikely(++b->jit_heat > JIT_HOT) && !b->jit_is_short) { \
            JitPlace place = jitEnter(sf, sp, pc, caller_ctx, this_obj, new_target, argc, argv, flags); \
            pc = place.pc; \
            sp = (JSValue *)((uintptr_t)place.sp & ~(uintptr_t)1); \
            if (unlikely((uintptr_t)place.sp & 1)) goto exception; \
        } \
    } while (0)
