// A processor that a game brings with it, in C: the SH-4 of ct.gokart.games is a class in JavaScript, and nearly all of its time
// goes into the loop of its method `call`, which does one instruction after the other (`step`). Where that class is exactly the
// one this was written for, letter for letter, and nobody has put other methods into it, the loop runs here. What is not usual,
// that is what calls something in JavaScript, fails, or is not known here, is not begun: the interpreter does that one step, with
// the class's own source, and comes back at the loop's next turn. So the page cannot tell, but by the time it takes.
//
// The class is src/sh4.js of github.com/AgentiLoop/CrazyTaxi, which was checked against the SH-4 simulator of crazy-taxi-decomp by
// Francesc Montserrat (github.com/consolesplayingconsoles/crazy-taxi-decomp). This was compared with that simulator, too
// (port/runtime/sh4.c there), but has no code of it; where the two differ, it does what the class does.
// He gave us his permission to use his work, which was made with github.com/consolesplayingconsoles/dc-decomp-kickoff. Thank you.

#pragma STDC FP_CONTRACT OFF

enum { CoreRam, CoreView, CoreR, CoreFbits, CoreFvals, CoreFb, CoreT, CoreS, CoreQ, CoreMq, CoreSz, CoreGbr, CoreMach, CoreMacl, CorePr, CorePc, CoreFpul, CoreSteps, CoreHooks, CORE_FIELDS };
static const char *const coreFields[CORE_FIELDS] = { "ram", "view", "r", "fbits", "fvals", "fb", "t", "s", "q", "mq", "sz", "gbr", "mach", "macl", "pr", "pc", "fpul", "steps", "hooks" };
// The methods, with what their source has to be: its length, and a number made of its letters.
typedef struct { const char *name; uint32_t length; uint64_t sum; } CoreMethod;
static const CoreMethod coreMethods[] = {
#include "Sh4Methods.h"
};
#define CORE_METHODS (int)(sizeof coreMethods / sizeof coreMethods[0])
static const CoreMethod coreMenuGo = CORE_MENU_GO;      // what the game's menu has instead of `go`

// Hangs on the bytecode of `call`, once that is known to be it.
typedef struct {
    int isIt;                               // -1: it is another function
    uint32_t loop;                          // where the loop begins
    int limit, home;                        // which variable, and which of the closure's
    JSObject *prototype;                    // whose methods were right, with this shape
    JSShape *shape;
    int shapeCount;
    struct CoreCode *codes[2];
    JSAtom fields[CORE_FIELDS];
    int places[CORE_FIELDS];
} CoreFacts;

static uint64_t coreSum(const char *text, size_t length)
{
    uint64_t sum = 0xCBF29CE484222325u;
    for (size_t index = 0; index < length; index++) sum = (sum ^ (uint8_t)text[index]) * 0x100000001B3u;
    return sum;
}
static int coreIsMethod(const JSFunctionBytecode *b, const CoreMethod *method) { return b->source && (uint32_t)b->source_len == method->length && coreSum(b->source, method->length) == method->sum; }
static int coreIsNamed(JSRuntime *rt, JSAtom atom, const char *name) { char text[ATOM_GET_STR_BUF_SIZE]; return strcmp(JS_AtomGetStrRT(rt, text, sizeof text, atom), name) == 0; }

static JSObject *coreObject(JSValue value) { return JS_VALUE_GET_TAG(value) == JS_TAG_OBJECT ? JS_VALUE_GET_OBJ(value) : NULL; }
static JSFunctionBytecode *coreFunction(JSValue value) { JSObject *p = coreObject(value); return p && p->class_id == JS_CLASS_BYTECODE_FUNCTION ? p->u.func.function_bytecode : NULL; }

static CoreFacts *coreLearn(JSRuntime *rt, JSFunctionBytecode *b)
{
    CoreFacts *facts = js_mallocz_rt(rt, sizeof *facts);
    if (!facts) return NULL;
    facts->isIt = facts->limit = facts->home = -1;
    b->jit_core = facts;
    const CoreMethod *call = &coreMethods[0];
    if (!coreIsMethod(b, call)) return facts;
    for (int index = 0; index < b->var_count; index++) if (coreIsNamed(rt, b->vardefs[b->arg_count + index].var_name, "i")) facts->limit = index;
    for (int index = 0; index < b->closure_var_count; index++) if (coreIsNamed(rt, b->closure_var[index].var_name, "t")) facts->home = index;
    for (int at = 0; at < b->byte_code_len; at += short_opcode_info(b->byte_code_buf[at]).size) {
        int opcode = b->byte_code_buf[at];
        if (opcode != OP_goto && opcode != OP_goto8 && opcode != OP_goto16) continue;
        uint32_t target = jumpTarget(b->byte_code_buf, (uint32_t)at);
        if (target < (uint32_t)at) facts->loop = target;
    }
    if (facts->limit >= 0 && facts->home >= 0 && facts->loop) facts->isIt = 1;
    return facts;
}

// Whether the methods are those, by their names; then, as long as that object stays as it is, only by what they are.
static int coreHasMethods(JSRuntime *rt, CoreFacts *facts, JSObject *prototype)
{
    JSShape *shape = prototype->shape;
    if (prototype->class_id != JS_CLASS_OBJECT || shape->deleted_prop_count || shape->prop_count > 100) return 0;
    int isSame = facts->prototype == prototype && facts->shape == shape && facts->shapeCount == shape->prop_count;
    uint32_t seen = 0;
    for (int index = 0; index < shape->prop_count; index++) {
        const JSShapeProperty *property = &get_shape_prop(shape)[index];
        if (property->flags & JS_PROP_TMASK) { if (!isSame) { int method = 0; while (method < CORE_METHODS && !coreIsNamed(rt, property->atom, coreMethods[method].name)) method++; if (method < CORE_METHODS) return 0; } continue; }
        JSFunctionBytecode *b = coreFunction(prototype->prop[index].u.value);
        if (b && b->jit_core_method && isSame) { seen |= 1u << (b->jit_core_method - 1); continue; }
        int method = 0;
        while (method < CORE_METHODS && !coreIsNamed(rt, property->atom, coreMethods[method].name)) method++;
        if (method == CORE_METHODS) continue;
        if (!b || !coreIsMethod(b, &coreMethods[method])) return 0;
        b->jit_core_method = (uint8_t)(method + 1);
        seen |= 1u << method;
    }
    if (seen != (1u << CORE_METHODS) - 1) return 0;
    facts->prototype = prototype; facts->shape = shape; facts->shapeCount = shape->prop_count;
    return 1;
}

typedef struct {
    JSContext *ctx;
    JSProperty *fields[CORE_FIELDS];
    uint8_t *ram, *immutable;
    int32_t *r;
    union { uint32_t *bits; float *values; } f;
    JSMapState *hooks;
    int hasMenuGo, isOther;                 // isOther: every jump goes through a `go` that is not known here
    uint32_t menuFrom, menuUntil;
    int32_t fb, t, s, q, mq, sz, gbr, mach, macl, fpul;
    int64_t pr, pc, steps;
    // For Sh4Code.h.
    uint64_t site;
    uint8_t *map;
    void *pages, *epochs, *angles;
    int32_t budget;
    uint32_t epoch;
} Core;

static int coreNumber(const Core *core, int field, int64_t *to)
{
    JSValue value = core->fields[field]->u.value;
    if (JS_VALUE_GET_TAG(value) == JS_TAG_INT) { *to = JS_VALUE_GET_INT(value); return 1; }
    if (JS_VALUE_GET_TAG(value) != JS_TAG_FLOAT64) return 0;
    double number = JS_VALUE_GET_FLOAT64(value);
    if (!(fabs(number) < 9e15) || number != (double)(int64_t)number || (number == 0 && signbit(number))) return 0;
    *to = (int64_t)number;
    return 1;
}
static int coreWord(const Core *core, int field, int32_t *to, int32_t mask)
{
    int64_t number;
    if (!coreNumber(core, field, &number) || number != (int32_t)number || (mask && number & ~mask)) return 0;
    *to = (int32_t)number;
    return 1;
}
static uint8_t *coreArray(JSValue value, int class, uint32_t count, JSArrayBuffer **buffer)
{
    JSObject *p = coreObject(value);
    if (!p || p->class_id != class || p->u.array.count != count) return NULL;
    *buffer = p->u.array.u1.typed_array->buffer->u.array_buffer;
    return (*buffer)->immutable ? NULL : p->u.array.u.ptr;
}

// What the object has, if it is as the class makes it.
static int coreLoad(Core *core, CoreFacts *facts, JSContext *ctx, JSObject *p)
{
    JSRuntime *rt = ctx->rt;
    JSShape *shape = p->shape;
    const JSShapeProperty *properties = get_shape_prop(shape);
    JSArrayBuffer *ram, *view, *bits, *values;
    memset(core, 0, sizeof *core);
    core->ctx = ctx;
    if (p->class_id != JS_CLASS_OBJECT || shape->deleted_prop_count || shape->prop_count > 60 || !shape->proto || !coreHasMethods(rt, facts, shape->proto)) return 0;
    for (int field = 0; field < CORE_FIELDS; field++) {
        int place = facts->places[field];
        if (!facts->fields[field] || place >= shape->prop_count || properties[place].atom != facts->fields[field]) {
            for (place = 0; place < shape->prop_count; place++) if (coreIsNamed(rt, properties[place].atom, coreFields[field])) break;
            if (place == shape->prop_count) return 0;
            if (facts->fields[field]) JS_FreeAtomRT(rt, facts->fields[field]);
            facts->fields[field] = JS_DupAtom(ctx, properties[place].atom);
            facts->places[field] = place;
        }
        if (properties[place].flags != JS_PROP_C_W_E) return 0;
        core->fields[field] = &p->prop[place];
    }
    if (shape->prop_count > CORE_FIELDS) for (int index = 0; index < shape->prop_count; index++) { // methods of its own
        int field = 0;
        while (field < CORE_FIELDS && facts->places[field] != index) field++;
        if (field < CORE_FIELDS) continue;
        for (int method = 0; method < CORE_METHODS; method++) {
            if (!coreIsNamed(rt, properties[index].atom, coreMethods[method].name)) continue;
            if (strcmp(coreMethods[method].name, "go") != 0) return 0;
            core->isOther = 1;
            JSFunctionBytecode *b = properties[index].flags & JS_PROP_TMASK ? NULL : coreFunction(p->prop[index].u.value);
            if (!b || !coreIsMethod(b, &coreMenuGo)) break;
            // Between two addresses a function that is not there is one that gives 0; the rest is the class's.
            int found = 0;
            for (int closure = 0; closure < b->closure_var_count; closure++) {
                JSValue value = *JS_VALUE_GET_OBJ(p->prop[index].u.value)->u.func.var_refs[closure]->pvalue;
                JSAtom name = b->closure_var[closure].var_name;
                JSObject *object = coreObject(value);
                if (!object) continue;
                if (coreIsNamed(rt, name, "l")) found |= object == p;
                if (coreIsNamed(rt, name, "u") && object->class_id == JS_CLASS_BOUND_FUNCTION) {
                    const JSBoundFunction *bound = object->u.bound_function;
                    JSFunctionBytecode *own = coreFunction(bound->func_obj);
                    if (own && own->jit_core_method == method + 1 && coreObject(bound->this_val) == p && !bound->argc) found |= 2;
                }
                if (coreIsNamed(rt, name, "c") && object->class_id == JS_CLASS_ARRAY && object->fast_array && object->u.array.count >= 2) {
                    const JSValue *two = object->u.array.u.values;
                    if (JS_VALUE_GET_TAG(two[0]) != JS_TAG_INT || JS_VALUE_GET_TAG(two[1]) != JS_TAG_INT || JS_VALUE_GET_INT(two[0]) < 0 || JS_VALUE_GET_INT(two[1]) < 0) continue;
                    core->menuFrom = (uint32_t)JS_VALUE_GET_INT(two[0]); core->menuUntil = (uint32_t)JS_VALUE_GET_INT(two[1]);
                    found |= 4;
                }
            }
            if (found == 7) { core->isOther = 0; core->hasMenuGo = 1; }
        }
    }
    JSObject *data = coreObject(core->fields[CoreView]->u.value), *hooks = coreObject(core->fields[CoreHooks]->u.value);
    core->ram = coreArray(core->fields[CoreRam]->u.value, JS_CLASS_UINT8_ARRAY, 1u << 24, &ram);
    core->r = (int32_t *)(void *)coreArray(core->fields[CoreR]->u.value, JS_CLASS_INT32_ARRAY, 16, &view);
    core->f.bits = (uint32_t *)(void *)coreArray(core->fields[CoreFbits]->u.value, JS_CLASS_UINT32_ARRAY, 32, &bits);
    if (!core->ram || !core->r || !core->f.bits || (void *)coreArray(core->fields[CoreFvals]->u.value, JS_CLASS_FLOAT32_ARRAY, 32, &values) != (void *)core->f.bits) return 0;
    if (!data || data->class_id != JS_CLASS_DATAVIEW || !hooks || hooks->class_id != JS_CLASS_MAP) return 0;
    const JSTypedArray *typed = data->u.typed_array;
    if (typed->buffer->u.array_buffer != ram || typed->offset || typed->length != 1u << 24 || ram->byte_length < 1 << 24 || ram->data != core->ram) return 0;
    core->hooks = hooks->u.map_state;
    return coreWord(core, CoreFb, &core->fb, 16) && coreWord(core, CoreT, &core->t, 1) && coreWord(core, CoreS, &core->s, 1) && coreWord(core, CoreQ, &core->q, 1) && coreWord(core, CoreMq, &core->mq, 1)
        && coreWord(core, CoreSz, &core->sz, 1) && coreWord(core, CoreGbr, &core->gbr, 0) && coreWord(core, CoreMach, &core->mach, 0) && coreWord(core, CoreMacl, &core->macl, 0) && coreWord(core, CoreFpul, &core->fpul, 0)
        && coreNumber(core, CorePr, &core->pr) && coreNumber(core, CorePc, &core->pc) && coreNumber(core, CoreSteps, &core->steps) && core->pr == (int64_t)(core->pr < 0 ? (int32_t)core->pr : (uint32_t)core->pr) && core->pc == (int64_t)(core->pc < 0 ? (int32_t)core->pc : (uint32_t)core->pc);
}

static void coreStore(Core *core) // they are numbers, which nobody has to give back
{
    const int32_t words[] = { core->fb, core->t, core->s, core->q, core->mq, core->sz, core->gbr, core->mach, core->macl };
    for (int index = 0; index < 9; index++) core->fields[CoreFb + index]->u.value = js_int32(words[index]);
    core->fields[CoreFpul]->u.value = js_int32(core->fpul);
    core->fields[CorePr]->u.value = js_int64(core->pr);
    core->fields[CorePc]->u.value = js_int64(core->pc);
    core->fields[CoreSteps]->u.value = js_int64(core->steps);
}

// Where a jump goes: 1 there, 2 back to `pr` with 0 as its result, 0 to something in JavaScript.
static inline int coreGo(const Core *core, uint32_t target)
{
    if (unlikely(core->isOther)) return 0;
    if (map_find_record(core->ctx, core->hooks, js_uint32(target))) return 0;
    return core->hasMenuGo && target >= core->menuFrom && target < core->menuUntil ? 2 : 1;
}

#define IN_RAM(a) (((a) & 0x1F000000u) == 0x0C000000u)
#define UNUSUAL return 0
// Reading or writing over the memory's end fails in JavaScript, before anything is changed.
#define REACH(a, size) do { if (unlikely(((a) & 0xFFFFFFu) > 0x1000000u - (size) && IN_RAM(a))) UNUSUAL; } while (0)
static inline uint32_t coreRead(const uint8_t *ram, uint32_t a, int size)
{
    uint32_t value = 0;
    if (likely(IN_RAM(a))) memcpy(&value, ram + (a & 0xFFFFFF), (size_t)size);
    return value;
}
static inline void coreWrite(Core *core, uint32_t a, uint32_t value, int size)
{
    if (unlikely(!IN_RAM(a))) return;
    memcpy(core->ram + (a & 0xFFFFFF), &value, (size_t)size);
    if (core->map && core->map[(a & 0xFFFFFF) >> 6]) core->epoch++;         // the program itself
}
#define R8(a) coreRead(ram, a, 1)
#define R16(a) coreRead(ram, a, 2)
#define R32(a) coreRead(ram, a, 4)
#define W8(a, v) coreWrite(core, a, (uint32_t)(v), 1)
#define W16(a, v) coreWrite(core, a, (uint32_t)(v), 2)
#define W32(a, v) coreWrite(core, a, (uint32_t)(v), 4)

static no_inline int coreFloat(Core *core, uint32_t n)
{
    uint8_t *ram = core->ram;
    int32_t *c = core->r;
    uint32_t to = n >> 8 & 15, from = n >> 4 & 15, kind = n & 15, *bits = core->f.bits + core->fb, *others = core->f.bits + 16 - core->fb, one, other, a;
    float *f = core->f.values + core->fb, *xf = core->f.values + 16 - core->fb;
    if (n == 0xF3FD) { core->sz ^= 1; return 1; }
    if (n == 0xFBFD) { core->fb = 16 - core->fb; return 1; }
    double x = f[to], y = f[from];
    switch (kind) {
    case 0: f[to] = (float)(x + y); return 1;
    case 1: f[to] = (float)(x - y); return 1;
    case 2: f[to] = (float)(x * y); return 1;
    case 3: f[to] = (float)(y == 0 ? x == 0 || x != x ? (double)NAN : (x > 0 ? 1 : -1) * (signbit(y) ? -INFINITY : INFINITY) : x / y); return 1;
    case 4: core->t = x == y; return 1;
    case 5: core->t = x > y; return 1;
    case 14: { double product = (double)f[0] * y; f[to] = (float)(product + x); return 1; }
    case 13: break;
    case 15: UNUSUAL;
    default:
        if (!core->sz) switch (kind) {
        case 12: bits[to] = bits[from]; return 1;
        case 8: a = (uint32_t)c[from]; REACH(a, 4); bits[to] = R32(a); return 1;
        case 6: a = (uint32_t)c[from] + (uint32_t)c[0]; REACH(a, 4); bits[to] = R32(a); return 1;
        case 9: a = (uint32_t)c[from]; REACH(a, 4); bits[to] = R32(a); c[from] = (int32_t)(a + 4); return 1;
        case 10: a = (uint32_t)c[to]; REACH(a, 4); W32(a, bits[from]); return 1;
        case 7: a = (uint32_t)c[to] + (uint32_t)c[0]; REACH(a, 4); W32(a, bits[from]); return 1;
        case 11: a = (uint32_t)c[to] - 4; REACH(a, 4); c[to] = (int32_t)a; W32(a, bits[from]); return 1;
        default: UNUSUAL;
        } else {
            uint32_t *pairTo = (to & 1 ? others : bits) + (to & 14), *pairFrom = (from & 1 ? others : bits) + (from & 14);
            switch (kind) {
            case 12: one = pairFrom[0]; other = pairFrom[1]; pairTo[0] = one; pairTo[1] = other; return 1;
            case 8: case 6: case 9:
                a = (uint32_t)c[from] + (kind == 6 ? (uint32_t)c[0] : 0);
                REACH(a, 4); REACH(a + 4, 4);
                one = R32(a); other = R32(a + 4); pairTo[0] = one; pairTo[1] = other;
                if (kind == 9) c[from] = (int32_t)(a + 8);
                return 1;
            case 10: case 7: case 11:
                a = (uint32_t)c[to] + (kind == 7 ? (uint32_t)c[0] : kind == 11 ? (uint32_t)-8 : 0);
                REACH(a, 4); REACH(a + 4, 4);
                one = pairFrom[0]; other = pairFrom[1];
                if (kind == 11) c[to] = (int32_t)a;
                W32(a, one); W32(a + 4, other);
                return 1;
            default: UNUSUAL;
            }
        }
    }
    switch (from) {
    case 0: bits[to] = (uint32_t)core->fpul; return 1;
    case 1: core->fpul = (int32_t)bits[to]; return 1;
    case 2: f[to] = (float)(double)core->fpul; return 1;
    case 3: core->fpul = x == x ? x >= 2147483648.0 ? INT32_MAX : x <= -2147483648.0 ? INT32_MIN : (int32_t)x : INT32_MIN; return 1;
    case 4: bits[to] ^= 0x80000000u; return 1;
    case 5: bits[to] &= 0x7FFFFFFFu; return 1;
    case 6: f[to] = (float)(x >= 0 ? sqrt(x) : (double)NAN); return 1;
    case 7: f[to] = (float)(x > 0 ? 1 / sqrt(x) : (double)INFINITY); return 1;
    case 8: bits[to] = 0; return 1;
    case 9: bits[to] = 0x3F800000u; return 1;
    case 14: { // two rows of four
        uint32_t left = to & 12, right = (to & 3) * 4;
        double sum = 0;
        for (uint32_t index = 0; index < 4; index++) sum += (double)f[right + index] * (double)f[left + index];
        f[left + 3] = (float)sum;
        return 1;
    }
    case 15:
        if (!(to & 1)) { double angle = 2 * 3.141592653589793 * (core->fpul & 65535) / 65536; f[to] = (float)sin(angle); f[to + 1] = (float)cos(angle); return 1; }
        if ((to & 3) == 1) { // a matrix and four numbers
            uint32_t row = to & 12;
            double p = f[row], q = f[row + 1], r = f[row + 2], s = f[row + 3];
            for (uint32_t index = 0; index < 4; index++) f[row + index] = (float)((double)xf[index] * p + (double)xf[index + 4] * q + (double)xf[index + 8] * r + (double)xf[index + 12] * s);
            return 1;
        }
    }
    UNUSUAL;
}

static void coreDivide(Core *core, uint32_t to, uint32_t from) // one step of a division
{
    uint32_t *c = (uint32_t *)core->r, was = (uint32_t)core->q, q = c[to] >> 31, by = c[from], before;
    int isOver;
    c[to] = c[to] << 1 | (uint32_t)core->t;
    before = c[to];
    if (was == (uint32_t)core->mq) { c[to] = before - by; isOver = c[to] > before; } else { c[to] = before + by; isOver = c[to] < before; }
    core->q = isOver ^ (int32_t)q ^ core->mq;
    core->t = core->q == core->mq;
}

static int coreInstruction(Core *core, uint32_t n, uint32_t t) // but jumps; t: where it is
{
    uint8_t *ram = core->ram;
    int32_t *c = core->r;
    uint32_t r = n >> 8 & 15, i = n >> 4 & 15, k = n & 15, o = n & 255, a, v;
    switch (n >> 12) {
    case 0:
        if (n == 9 || (k == 3 && i >= 8 && i <= 11)) return 1;
        switch (n) {
        case 8: core->t = 0; return 1;
        case 24: core->t = 1; return 1;
        case 40: core->mach = core->macl = 0; return 1;
        case 72: core->s = 0; return 1;
        case 88: core->s = 1; return 1;
        case 25: core->mq = core->q = core->t = 0; return 1;
        }
        switch (o) {
        case 2: c[r] = 1073741824 | core->mq << 9 | core->q << 8 | core->s << 1 | core->t; return 1;
        case 18: c[r] = core->gbr; return 1;
        case 10: c[r] = core->mach; return 1;
        case 26: c[r] = core->macl; return 1;
        case 42: c[r] = (int32_t)core->pr; return 1;
        case 90: c[r] = core->fpul; return 1;
        case 106: c[r] = 262145 | core->sz << 20 | (core->fb != 0) << 21; return 1;
        case 41: c[r] = core->t; return 1;
        case 195: a = (uint32_t)c[r]; REACH(a, 4); W32(a, c[0]); return 1;
        }
        switch (k) {
        case 4: a = (uint32_t)c[r] + (uint32_t)c[0]; W8(a, c[i]); return 1;
        case 5: a = (uint32_t)c[r] + (uint32_t)c[0]; REACH(a, 2); W16(a, c[i]); return 1;
        case 6: a = (uint32_t)c[r] + (uint32_t)c[0]; REACH(a, 4); W32(a, c[i]); return 1;
        case 7: core->macl = (int32_t)((uint32_t)c[r] * (uint32_t)c[i]); return 1;
        case 12: a = (uint32_t)c[i] + (uint32_t)c[0]; c[r] = (int8_t)R8(a); return 1;
        case 13: a = (uint32_t)c[i] + (uint32_t)c[0]; REACH(a, 2); c[r] = (int16_t)R16(a); return 1;
        case 14: a = (uint32_t)c[i] + (uint32_t)c[0]; REACH(a, 4); c[r] = (int32_t)R32(a); return 1;
        }
        UNUSUAL;
    case 1: a = (uint32_t)c[r] + k * 4; REACH(a, 4); W32(a, c[i]); return 1;
    case 2:
        switch (k) {
        case 0: W8((uint32_t)c[r], c[i]); return 1;
        case 1: a = (uint32_t)c[r]; REACH(a, 2); W16(a, c[i]); return 1;
        case 2: a = (uint32_t)c[r]; REACH(a, 4); W32(a, c[i]); return 1;
        case 4: v = (uint32_t)c[i]; a = (uint32_t)c[r] - 1; c[r] = (int32_t)a; W8(a, v); return 1;
        case 5: v = (uint32_t)c[i]; a = (uint32_t)c[r] - 2; REACH(a, 2); c[r] = (int32_t)a; W16(a, v); return 1;
        case 6: v = (uint32_t)c[i]; a = (uint32_t)c[r] - 4; REACH(a, 4); c[r] = (int32_t)a; W32(a, v); return 1;
        case 7: core->q = (int32_t)((uint32_t)c[r] >> 31); core->mq = (int32_t)((uint32_t)c[i] >> 31); core->t = core->q ^ core->mq; return 1;
        case 8: core->t = (c[r] & c[i]) == 0; return 1;
        case 9: c[r] &= c[i]; return 1;
        case 10: c[r] ^= c[i]; return 1;
        case 11: c[r] |= c[i]; return 1;
        case 12: v = (uint32_t)(c[r] ^ c[i]); core->t = !(v & 255) || !(v & 65280) || !(v & 16711680) || !(v & 4278190080u); return 1;
        case 13: c[r] = (int32_t)((uint32_t)c[i] << 16 | (uint32_t)c[r] >> 16); return 1;
        case 14: core->macl = (int32_t)((uint32_t)(c[r] & 65535) * (uint32_t)(c[i] & 65535)); return 1;
        case 15: core->macl = (int32_t)(int16_t)c[r] * (int16_t)c[i]; return 1;
        }
        UNUSUAL;
    case 3: {
        int32_t x = c[r], y = c[i];
        int64_t sum;
        switch (k) {
        case 0: core->t = x == y; return 1;
        case 2: core->t = (uint32_t)x >= (uint32_t)y; return 1;
        case 3: core->t = x >= y; return 1;
        case 4: coreDivide(core, r, i); return 1;
        case 5: { uint64_t product = (uint64_t)(uint32_t)x * (uint32_t)y; core->mach = (int32_t)(product >> 32); core->macl = (int32_t)product; return 1; }
        case 6: core->t = (uint32_t)x > (uint32_t)y; return 1;
        case 7: core->t = x > y; return 1;
        case 8: c[r] = (int32_t)((uint32_t)x - (uint32_t)y); return 1;
        case 10: sum = (int64_t)(uint32_t)x - (uint32_t)y - core->t; c[r] = (int32_t)sum; core->t = sum < 0; return 1;
        case 11: sum = (int64_t)x - y; c[r] = (int32_t)sum; core->t = sum != (int32_t)sum; return 1;
        case 12: c[r] = (int32_t)((uint32_t)x + (uint32_t)y); return 1;
        case 13: { int64_t product = (int64_t)x * y; core->mach = (int32_t)(product >> 32); core->macl = (int32_t)product; return 1; }
        case 14: sum = (int64_t)(uint32_t)x + (uint32_t)y + core->t; c[r] = (int32_t)sum; core->t = sum > 4294967295; return 1;
        case 15: sum = (int64_t)x + y; c[r] = (int32_t)sum; core->t = sum != (int32_t)sum; return 1;
        }
        UNUSUAL;
    }
    case 4: {
        uint32_t e = (uint32_t)c[r];
        int32_t by = c[i];
        if (k == 12) { c[r] = by >= 0 ? (int32_t)(e << (by & 31)) : by & 31 ? (int32_t)e >> (-(uint32_t)by & 31) : (int32_t)e < 0 ? -1 : 0; return 1; }
        if (k == 13) { c[r] = by >= 0 ? (int32_t)(e << (by & 31)) : by & 31 ? (int32_t)(e >> (-(uint32_t)by & 31)) : 0; return 1; }
        switch (o) {
        case 0: case 32: core->t = (int32_t)(e >> 31); c[r] = (int32_t)(e << 1); return 1;
        case 1: core->t = e & 1; c[r] = (int32_t)(e >> 1); return 1;
        case 33: core->t = e & 1; c[r] = (int32_t)e >> 1; return 1;
        case 4: core->t = (int32_t)(e >> 31); c[r] = (int32_t)(e << 1 | e >> 31); return 1;
        case 5: core->t = e & 1; c[r] = (int32_t)(e >> 1 | e << 31); return 1;
        case 36: v = e >> 31; c[r] = (int32_t)(e << 1 | (uint32_t)core->t); core->t = (int32_t)v; return 1;
        case 37: v = e & 1; c[r] = (int32_t)(e >> 1 | (uint32_t)core->t << 31); core->t = (int32_t)v; return 1;
        case 8: c[r] = (int32_t)(e << 2); return 1;
        case 9: c[r] = (int32_t)(e >> 2); return 1;
        case 24: c[r] = (int32_t)(e << 8); return 1;
        case 25: c[r] = (int32_t)(e >> 8); return 1;
        case 40: c[r] = (int32_t)(e << 16); return 1;
        case 41: c[r] = (int32_t)(e >> 16); return 1;
        case 16: c[r] = (int32_t)(e - 1); core->t = e == 1; return 1;
        case 17: core->t = (int32_t)e >= 0; return 1;
        case 21: core->t = (int32_t)e > 0; return 1;
        case 27: v = R8(e); core->t = v == 0; W8(e, v | 128); return 1;
        case 10: core->mach = (int32_t)e; return 1;
        case 26: core->macl = (int32_t)e; return 1;
        case 42: core->pr = (int32_t)e; return 1;
        case 90: core->fpul = (int32_t)e; return 1;
        case 30: core->gbr = (int32_t)e; return 1;
        case 14: core->t = e & 1; core->s = e >> 1 & 1; core->q = e >> 8 & 1; core->mq = e >> 9 & 1; return 1;
        case 106: status: if (e >> 19 & 1) UNUSUAL; core->fb = e >> 21 & 1 ? 16 : 0; core->sz = e >> 20 & 1; if (o == 102) c[r] += 4; return 1;
        case 2: v = (uint32_t)core->mach; goto put;
        case 18: v = (uint32_t)core->macl; goto put;
        case 34: v = (uint32_t)core->pr; goto put;
        case 82: v = (uint32_t)core->fpul; goto put;
        case 98: v = (uint32_t)(262145 | core->sz << 20 | (core->fb != 0) << 21); goto put;
        case 19: v = (uint32_t)core->gbr;
        put: a = e - 4; REACH(a, 4); c[r] = (int32_t)a; W32(a, v); return 1;
        case 6: case 22: case 38: case 86: case 102: case 23:
            REACH(e, 4);
            v = R32(e);
            if (o == 102) { e = v; goto status; }
            c[r] = (int32_t)(e + 4);
            if (o == 6) core->mach = (int32_t)v; else if (o == 22) core->macl = (int32_t)v; else if (o == 38) core->pr = (int32_t)v; else if (o == 86) core->fpul = (int32_t)v; else core->gbr = (int32_t)v;
            return 1;
        }
        UNUSUAL;
    }
    case 5: a = (uint32_t)c[i] + k * 4; REACH(a, 4); c[r] = (int32_t)R32(a); return 1;
    case 6: {
        uint32_t e = (uint32_t)c[i];
        switch (k) {
        case 0: c[r] = (int8_t)R8(e); return 1;
        case 1: REACH(e, 2); c[r] = (int16_t)R16(e); return 1;
        case 2: REACH(e, 4); c[r] = (int32_t)R32(e); return 1;
        case 3: c[r] = (int32_t)e; return 1;
        case 4: v = R8(e); if (r != i) c[i] = (int32_t)(e + 1); c[r] = (int8_t)v; return 1;
        case 5: REACH(e, 2); v = R16(e); if (r != i) c[i] = (int32_t)(e + 2); c[r] = (int16_t)v; return 1;
        case 6: REACH(e, 4); v = R32(e); if (r != i) c[i] = (int32_t)(e + 4); c[r] = (int32_t)v; return 1;
        case 7: c[r] = (int32_t)~e; return 1;
        case 8: c[r] = (int32_t)((e & 0xFFFF0000u) | (e & 255) << 8 | (e >> 8 & 255)); return 1;
        case 9: c[r] = (int32_t)(e << 16 | e >> 16); return 1;
        case 10: v = e != 0 || core->t != 0; c[r] = (int32_t)(0u - e - (uint32_t)core->t); core->t = (int32_t)v; return 1;
        case 11: c[r] = (int32_t)(0u - e); return 1;
        case 12: c[r] = e & 255; return 1;
        case 13: c[r] = e & 65535; return 1;
        case 14: c[r] = (int8_t)e; return 1;
        default: c[r] = (int16_t)e; return 1;
        }
    }
    case 7: c[r] = (int32_t)((uint32_t)c[r] + (uint32_t)(int8_t)o); return 1;
    case 8:
        switch (r) {
        case 0: W8((uint32_t)c[i] + k, c[0]); return 1;
        case 1: a = (uint32_t)c[i] + k * 2; REACH(a, 2); W16(a, c[0]); return 1;
        case 4: c[0] = (int8_t)R8((uint32_t)c[i] + k); return 1;
        case 5: a = (uint32_t)c[i] + k * 2; REACH(a, 2); c[0] = (int16_t)R16(a); return 1;
        case 8: core->t = c[0] == (int8_t)o; return 1;
        }
        UNUSUAL;
    case 9: a = t + 4 + o * 2; REACH(a, 2); c[r] = (int16_t)R16(a); return 1;
    case 12: {
        uint32_t e = (uint32_t)core->gbr;
        switch (r) {
        case 0: W8(e + o, c[0]); return 1;
        case 1: a = e + o * 2; REACH(a, 2); W16(a, c[0]); return 1;
        case 2: a = e + o * 4; REACH(a, 4); W32(a, c[0]); return 1;
        case 3: UNUSUAL;
        case 4: c[0] = (int8_t)R8(e + o); return 1;
        case 5: a = e + o * 2; REACH(a, 2); c[0] = (int16_t)R16(a); return 1;
        case 6: a = e + o * 4; REACH(a, 4); c[0] = (int32_t)R32(a); return 1;
        case 7: c[0] = (int32_t)((t & ~3u) + 4 + o * 4); return 1;
        case 8: core->t = (c[0] & (int32_t)o) == 0; return 1;
        case 9: c[0] &= (int32_t)o; return 1;
        case 10: c[0] ^= (int32_t)o; return 1;
        case 11: c[0] |= (int32_t)o; return 1;
        }
        a = e + (uint32_t)c[0];
        v = R8(a);
        if (r == 12) core->t = (v & o) == 0; else W8(a, r == 13 ? v & o : r == 14 ? v ^ o : v | o);
        return 1;
    }
    case 13: a = (t & ~3u) + 4 + o * 4; REACH(a, 4); c[r] = (int32_t)R32(a); return 1;
    case 14: c[r] = (int8_t)o; return 1;
    case 15: return coreFloat(core, n);
    }
    UNUSUAL;        // 10 and 11 are jumps
}

// Whether it is one that jumps, and so is none for the place behind another.
static inline int coreJumps(uint32_t n)
{
    uint32_t kind = n >> 12, o = n & 255;
    return kind == 10 || kind == 11 || (kind == 8 && (n >> 8 & 9) == 9) || (kind == 0 && (n == 11 || o == 3 || o == 35)) || (kind == 4 && (o == 11 || o == 43));
}

// Does the next one; with a jump also the one behind it. 0: it is not usual, and has not begun.
static int coreStep(Core *core)
{
    const uint8_t *ram = core->ram;
    const int32_t *c = core->r;
    uint32_t t = (uint32_t)core->pc, n, target, next, link = 0;
    if (unlikely((t & 0xFFFFFF) > 0xFFFFFC || !IN_RAM(t))) return 0;
    n = R16(t);
    if (likely(!coreJumps(n))) {
        if (!coreInstruction(core, n, t)) return 0;
        core->pc = (uint32_t)(t + 2);
        core->steps++;
        return 1;
    }
    uint32_t r = n >> 8 & 15, o = n & 255;
    int isTaken = 1, isPlain = 0;
    switch (n >> 12) {
    case 0: target = n == 11 ? (uint32_t)core->pr : t + 4 + (uint32_t)c[r]; link = n != 11 && o == 3; break;
    case 4: target = (uint32_t)c[r]; link = o == 11; break;
    case 8:
        isTaken = core->t == (r == 9 || r == 13);
        isPlain = 1;
        target = t + 4 + (uint32_t)(int8_t)o * 2;
        if (r == 9 || r == 11) { core->pc = isTaken ? target : (uint32_t)(t + 2); core->steps++; return 1; }
        break;
    default: target = t + 4 + (uint32_t)((int32_t)(n << 20) >> 20) * 2; link = n >> 12 == 11; break;
    }
    int way = isPlain ? 1 : coreGo(core, target);
    next = R16(t + 2);
    if (!way || coreJumps(next)) return 0;
    int64_t before = core->pr;
    if (link) core->pr = (uint32_t)(t + 4);
    if (!coreInstruction(core, next, t + 2)) { core->pr = before; return 0; }
    core->steps += 2;
    if (way == 2) { core->r[0] = 0; core->f.bits[core->fb] = 0; core->pc = core->pr; }
    else core->pc = isTaken ? target : (uint32_t)(t + 4);
    return 1;
}

#include "Sh4Code.h"

// Goes on until it comes to `home`, or to something that is not usual, or for a while.
static void coreRun(Core *core, CoreFacts *facts, int64_t home, int64_t limit)
{
    int64_t rest = core->steps + 1000000;       // then the interpreter asks whether it may go on
    CoreCode *code = home >= 0 && home >> 24 == 0x0C ? NULL : codeFor(facts->codes, core);
    if (rest < limit) limit = rest;
    while (core->pc != home && core->steps <= limit) {
        int isStep = 1;
        if (code) core->steps += codeRun(code, core, limit + 1 - core->steps, &isStep);
        if (isStep && core->steps <= limit && !coreStep(core)) break;
    }
    if (code) code->epoch = core->epoch;
}

// Whether it is `call`: that never becomes machine code, whose loop would do every step in JavaScript and not ask here.
static int coreIsCall(JSRuntime *rt, JSFunctionBytecode *b)
{
    CoreFacts *facts = b->jit_core ? b->jit_core : coreLearn(rt, b);
    return facts && facts->isIt > 0;
}

// At a jump in `call`, or in a function that may be it: 1 if this has done some of it, and the interpreter goes on there.
static int coreEnter(JSContext *ctx, JSStackFrame *sf, JSObject *function, uint32_t place, JSValueConst this_obj)
{
    JSFunctionBytecode *b = function->u.func.function_bytecode;
    CoreFacts *facts = b->jit_core ? b->jit_core : coreLearn(ctx->rt, b);
    JSValue home, limit;
    Core core;
    int64_t from;
    if (!facts || facts->isIt < 0) return 0;
    if (place != facts->loop) return 1;
    home = *function->u.func.var_refs[facts->home]->pvalue;
    limit = sf->var_buf[facts->limit];
    if (JS_VALUE_GET_TAG(this_obj) != JS_TAG_OBJECT || JS_VALUE_GET_TAG(home) != JS_TAG_INT || (JS_VALUE_GET_TAG(limit) != JS_TAG_INT && JS_VALUE_GET_TAG(limit) != JS_TAG_FLOAT64)) return 0;
    if (!coreLoad(&core, facts, ctx, JS_VALUE_GET_OBJ(this_obj))) return 0;
    double most = JS_VALUE_GET_TAG(limit) == JS_TAG_INT ? JS_VALUE_GET_INT(limit) : JS_VALUE_GET_FLOAT64(limit);
    if (!(most > -9e15 && most < 9e15)) return 0;
    from = core.steps;
    coreRun(&core, facts, JS_VALUE_GET_INT(home), (int64_t)floor(most));
    if (core.steps != from) coreStore(&core);
    return 1;
}

static void coreForget(JSRuntime *rt, JSFunctionBytecode *b)
{
    CoreFacts *facts = b->jit_core;
    if (!facts) return;
    for (int field = 0; field < CORE_FIELDS; field++) if (facts->fields[field]) JS_FreeAtomRT(rt, facts->fields[field]);
    for (int which = 0; which < 2; which++) codeFree(facts->codes[which]);
    js_free_rt(rt, facts);
    b->jit_core = NULL;
}
