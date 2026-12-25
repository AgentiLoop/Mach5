// In front of QuickJS's interpreter (Tools/addjit.py puts it there): how a busy function gets into machine code.
#ifndef JIT_HOT
#define JIT_HOT 300         // so many calls and jumps in a function until it is translated
#endif

#ifndef JIT_SHORT
#define JIT_SHORT 40        // instructions
#endif

typedef struct { JSValue *sp; uint8_t *pc; } JitPlace;      // where the interpreter goes on; sp + 1: with an exception
static no_inline JitPlace jitEnter(JSStackFrame *sf, JSValue *sp, uint8_t *pc, JSContext *caller_ctx, JSValueConst this_obj, JSValueConst new_target, int argc, JSValueConst *argv, int flags);

// A short function without a loop is over before the way in and out has paid off: only machine code calls its machine code.
#define JIT_HOOK() do { \
        if (unlikely(++b->jit_heat > JIT_HOT) && !b->jit_is_short) { \
            JitPlace place = jitEnter(sf, sp, pc, caller_ctx, this_obj, new_target, argc, argv, flags); \
            pc = place.pc; \
            sp = (JSValue *)((uintptr_t)place.sp & ~(uintptr_t)1); \
            if (unlikely((uintptr_t)place.sp & 1)) goto exception; \
        } \
    } while (0)
