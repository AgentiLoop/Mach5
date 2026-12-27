// WebAssembly for scripts: programs in a format of their own (webassembly.github.io/spec/core, version 2 without vectors). Every
// function is checked when its module is read, and turned into steps that say from which places of its frame they take something
// and where to they put it: the arguments, its other variables, and then what the format has on a stack. What it only gets from
// a variable or a number there needs no step of its own. Page.js has the classes scripts see; here is what they stand for.
// On Arm64 what is run often becomes machine code (WasmCode.h); Tests/wasm.sh compares both.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Script.h"

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__   // its memory is that way, and scripts look at that as numbers

enum { I32 = 0x7F, I64 = 0x7E, F32 = 0x7D, F64 = 0x7C, FunctionReference = 0x70 };
#define PAGE 65536u
#define PAGES_MOST 16384u                       // 1 GB
#define TABLE_MOST 1000000u
#define FRAME_MOST 60000                        // places of one function
#define STACK_PLACES (1u << 20)                 // of all that call each other
#define DEPTH_MOST 6000
#define TICKS 200000                            // turns of loops until it is asked whether it may go on

typedef union { uint64_t u64; int64_t i64; uint32_t u32; int32_t i32; float f32; double f64; struct Function *function; } Place;
typedef struct Type { int argumentCount, resultCount; const uint8_t *arguments, *results; struct Type *next; } Type;     // each kind of function is there once
typedef struct { uint16_t op, to, a, b; union { Place k; struct { int32_t target, small; }; struct { uint32_t offset, extra; }; }; } Step;

enum ThingKind { ThingFunction, ThingTable, ThingMemory, ThingGlobal, ThingModule };
typedef struct Thing { enum ThingKind kind; JSValue object; struct Thing *next; } Thing;      // object: what scripts have of it
typedef struct { Step *steps; int count, placeCount, frame; } Body;     // placeCount: arguments and variables
typedef struct Function { Thing thing; const Type *type; struct Instance *instance; const Body *body; JSContext *context; JSValue host, shown; int heat; struct WasmCode *made; void *direct; } Function;      // body NULL: `host`, a script's; shown: as scripts call it; the rest is WasmCode.h's
typedef struct { Thing thing; uint8_t *bytes; uint64_t size; uint32_t pages, most; JSValue buffer; } Memory;
typedef struct { Thing thing; Function **list; uint32_t count, most; } Table;
typedef struct { Thing thing; Place value; uint8_t type, isVariable; } Global;

typedef struct { const char *module, *name; uint8_t kind, type, isVariable; uint32_t index, least, most; } Import;
typedef struct { const char *name; uint8_t kind; uint32_t index; } Export;
typedef struct { uint8_t op; uint32_t index; Place value; } Constant;           // op: of the instruction; 0: none
typedef struct { uint8_t mode; uint32_t table, count; Constant offset, *list; } Elements;      // mode 0: put into a table, 1: later, 2: only declared
typedef struct { uint8_t mode; uint32_t length; Constant offset; const uint8_t *bytes; } Data;
typedef struct {
    Thing thing;
    const Type **types;
    Import *imports;
    Export *exports;
    const Type **functions;                     // with those from outside, as all of these are
    Body *bodies;                               // without
    struct { uint8_t type, isVariable; Constant value; } *globals;
    struct { uint32_t least, most; } *tables, memory;
    Elements *elements;
    Data *data;
    uint32_t typeCount, importCount, exportCount, functionCount, outerFunctions, globalCount, outerGlobals, tableCount, outerTables, memoryCount, outerMemories, elementCount, dataCount, statedData;
    int64_t start;
} Module;
typedef struct Instance { const Module *module; Function **functions; Table **tables; Memory *memory; Global **globals; uint8_t *isDropped; } Instance;     // isDropped: of the elements, then of the data

typedef struct Wasm {
    Pool pool;
    JSClassID thingClass;
    JSValue makeError;
    const Type *types;
    Thing *things;
    Place *stack, *top;             // top: where the next frame can be, when a script calls
    int depth;
    void **givenAway;               // what a script has taken out of its ArrayBuffer: that stays until the end
    int givenCount;
    struct WasmCode *code;          // all there is
} Wasm;

static Wasm *wasmOf(JSContext *context) { return *wasmPlace(context); }

static JSValue throwKind(JSContext *context, const char *kind, const char *text) {
    JSValue values[2] = { JS_NewString(context, kind), JS_NewString(context, text) }, made = JS_Call(context, wasmOf(context)->makeError, JS_UNDEFINED, 2, (JSValueConst *)values);
    JS_FreeValue(context, values[0]);
    JS_FreeValue(context, values[1]);
    return JS_IsException(made) ? made : JS_Throw(context, made);
}

// MARK: - The steps

// Of two numbers: what it is called in the format, here, what it takes and what it makes, and how.
#define BINARIES(X) \
    X(0x51, Equal64, I64, u64, I32, u32, a == b) X(0x52, Other64, I64, u64, I32, u32, a != b) X(0x53, Less64, I64, i64, I32, u32, a < b) X(0x54, Below64, I64, u64, I32, u32, a < b) \
    X(0x55, More64, I64, i64, I32, u32, a > b) X(0x56, Above64, I64, u64, I32, u32, a > b) X(0x57, NotMore64, I64, i64, I32, u32, a <= b) X(0x58, NotAbove64, I64, u64, I32, u32, a <= b) \
    X(0x59, NotLess64, I64, i64, I32, u32, a >= b) X(0x5A, NotBelow64, I64, u64, I32, u32, a >= b) \
    X(0x5B, EqualF, F32, f32, I32, u32, a == b) X(0x5C, OtherF, F32, f32, I32, u32, a != b) X(0x5D, LessF, F32, f32, I32, u32, a < b) X(0x5E, MoreF, F32, f32, I32, u32, a > b) \
    X(0x5F, NotMoreF, F32, f32, I32, u32, a <= b) X(0x60, NotLessF, F32, f32, I32, u32, a >= b) \
    X(0x61, EqualD, F64, f64, I32, u32, a == b) X(0x62, OtherD, F64, f64, I32, u32, a != b) X(0x63, LessD, F64, f64, I32, u32, a < b) X(0x64, MoreD, F64, f64, I32, u32, a > b) \
    X(0x65, NotMoreD, F64, f64, I32, u32, a <= b) X(0x66, NotLessD, F64, f64, I32, u32, a >= b) \
    X(0x6A, Add, I32, u32, I32, u32, a + b) X(0x6B, Subtract, I32, u32, I32, u32, a - b) X(0x6C, Multiply, I32, u32, I32, u32, a * b) \
    X(0x6D, Divide, I32, i32, I32, i32, (NEEDS(b, TrapZero), NEEDS(a != INT32_MIN || b != -1, TrapOver), a / b)) X(0x6E, DivideU, I32, u32, I32, u32, (NEEDS(b, TrapZero), a / b)) \
    X(0x6F, Rest, I32, i32, I32, i32, (NEEDS(b, TrapZero), b == -1 ? 0 : a % b)) X(0x70, RestU, I32, u32, I32, u32, (NEEDS(b, TrapZero), a % b)) \
    X(0x71, And, I32, u32, I32, u32, a & b) X(0x72, Or, I32, u32, I32, u32, a | b) X(0x73, Xor, I32, u32, I32, u32, a ^ b) X(0x74, Left, I32, u32, I32, u32, a << (b & 31)) \
    X(0x75, Right, I32, i32, I32, i32, a >> (b & 31)) X(0x76, RightU, I32, u32, I32, u32, a >> (b & 31)) X(0x77, TurnLeft, I32, u32, I32, u32, a << (b & 31) | a >> (-b & 31)) X(0x78, TurnRight, I32, u32, I32, u32, a >> (b & 31) | a << (-b & 31)) \
    X(0x7C, Add64, I64, u64, I64, u64, a + b) X(0x7D, Subtract64, I64, u64, I64, u64, a - b) X(0x7E, Multiply64, I64, u64, I64, u64, a * b) \
    X(0x7F, Divide64, I64, i64, I64, i64, (NEEDS(b, TrapZero), NEEDS(a != INT64_MIN || b != -1, TrapOver), a / b)) X(0x80, DivideU64, I64, u64, I64, u64, (NEEDS(b, TrapZero), a / b)) \
    X(0x81, Rest64, I64, i64, I64, i64, (NEEDS(b, TrapZero), b == -1 ? 0 : a % b)) X(0x82, RestU64, I64, u64, I64, u64, (NEEDS(b, TrapZero), a % b)) \
    X(0x83, And64, I64, u64, I64, u64, a & b) X(0x84, Or64, I64, u64, I64, u64, a | b) X(0x85, Xor64, I64, u64, I64, u64, a ^ b) X(0x86, Left64, I64, u64, I64, u64, a << (b & 63)) \
    X(0x87, Right64, I64, i64, I64, i64, a >> (b & 63)) X(0x88, RightU64, I64, u64, I64, u64, a >> (b & 63)) X(0x89, TurnLeft64, I64, u64, I64, u64, a << (b & 63) | a >> (-b & 63)) X(0x8A, TurnRight64, I64, u64, I64, u64, a >> (b & 63) | a << (-b & 63)) \
    X(0x92, AddF, F32, f32, F32, f32, a + b) X(0x93, SubtractF, F32, f32, F32, f32, a - b) X(0x94, MultiplyF, F32, f32, F32, f32, a * b) X(0x95, DivideF, F32, f32, F32, f32, a / b) \
    X(0x96, LeastF, F32, f32, F32, f32, leastF(a, b)) X(0x97, MostF, F32, f32, F32, f32, mostF(a, b)) X(0x98, SignF, F32, u32, F32, u32, (a & 0x7FFFFFFF) | (b & 0x80000000)) \
    X(0xA0, AddD, F64, f64, F64, f64, a + b) X(0xA1, SubtractD, F64, f64, F64, f64, a - b) X(0xA2, MultiplyD, F64, f64, F64, f64, a * b) X(0xA3, DivideD, F64, f64, F64, f64, a / b) \
    X(0xA4, LeastD, F64, f64, F64, f64, leastD(a, b)) X(0xA5, MostD, F64, f64, F64, f64, mostD(a, b)) X(0xA6, SignD, F64, u64, F64, u64, (a & ~(1ull << 63)) | (b & 1ull << 63))
// These two by two are each other's opposite; they go together with a jump.
#define COMPARES(X) \
    X(0x46, Equal, u32, a == b) X(0x47, Other, u32, a != b) X(0x48, Less, i32, a < b) X(0x4E, NotLess, i32, a >= b) X(0x49, Below, u32, a < b) X(0x4F, NotBelow, u32, a >= b) \
    X(0x4A, More, i32, a > b) X(0x4C, NotMore, i32, a <= b) X(0x4B, Above, u32, a > b) X(0x4D, NotAbove, u32, a <= b)
#define UNARIES(X) \
    X(0x50, IsZero64, I64, u64, I32, u32, a == 0) \
    X(0x67, Zeros, I32, u32, I32, u32, a ? (uint32_t)__builtin_clz(a) : 32) X(0x68, LowZeros, I32, u32, I32, u32, a ? (uint32_t)__builtin_ctz(a) : 32) X(0x69, Ones, I32, u32, I32, u32, (uint32_t)__builtin_popcount(a)) \
    X(0x79, Zeros64, I64, u64, I64, u64, a ? (uint64_t)__builtin_clzll(a) : 64) X(0x7A, LowZeros64, I64, u64, I64, u64, a ? (uint64_t)__builtin_ctzll(a) : 64) X(0x7B, Ones64, I64, u64, I64, u64, (uint64_t)__builtin_popcountll(a)) \
    X(0x8B, SizeF, F32, u32, F32, u32, a & 0x7FFFFFFF) X(0x8C, MinusF, F32, u32, F32, u32, a ^ 0x80000000) X(0x8D, UpF, F32, f32, F32, f32, (float)ceil(a)) X(0x8E, DownF, F32, f32, F32, f32, (float)floor(a)) \
    X(0x8F, CutF, F32, f32, F32, f32, (float)trunc(a)) X(0x90, NearF, F32, f32, F32, f32, (float)nearest(a)) X(0x91, RootF, F32, f32, F32, f32, (float)sqrt(a)) \
    X(0x99, SizeD, F64, u64, F64, u64, a & ~(1ull << 63)) X(0x9A, MinusD, F64, u64, F64, u64, a ^ 1ull << 63) X(0x9B, UpD, F64, f64, F64, f64, ceil(a)) X(0x9C, DownD, F64, f64, F64, f64, floor(a)) \
    X(0x9D, CutD, F64, f64, F64, f64, trunc(a)) X(0x9E, NearD, F64, f64, F64, f64, nearest(a)) X(0x9F, RootD, F64, f64, F64, f64, sqrt(a)) \
    X(0xA7, Wrap, I64, u64, I32, u32, (uint32_t)a) \
    X(0xA8, WholeF, F32, f32, I32, i32, (WITHIN(a, a >= -2147483648.0f && a < 2147483648.0f), (int32_t)a)) X(0xA9, WholeUF, F32, f32, I32, u32, (WITHIN(a, a > -1.0f && a < 4294967296.0f), (uint32_t)a)) \
    X(0xAA, WholeD, F64, f64, I32, i32, (WITHIN(a, a > -2147483649.0 && a < 2147483648.0), (int32_t)a)) X(0xAB, WholeUD, F64, f64, I32, u32, (WITHIN(a, a > -1.0 && a < 4294967296.0), (uint32_t)a)) \
    X(0xAC, Widen, I32, i32, I64, i64, a) X(0xAD, WidenU, I32, u32, I64, u64, a) \
    X(0xAE, WholeF64, F32, f32, I64, i64, (WITHIN(a, a >= -9223372036854775808.0f && a < 9223372036854775808.0f), (int64_t)a)) X(0xAF, WholeUF64, F32, f32, I64, u64, (WITHIN(a, a > -1.0f && a < 18446744073709551616.0f), (uint64_t)a)) \
    X(0xB0, WholeD64, F64, f64, I64, i64, (WITHIN(a, a >= -9223372036854775808.0 && a < 9223372036854775808.0), (int64_t)a)) X(0xB1, WholeUD64, F64, f64, I64, u64, (WITHIN(a, a > -1.0 && a < 18446744073709551616.0), (uint64_t)a)) \
    X(0xB2, FloatOf, I32, i32, F32, f32, (float)a) X(0xB3, FloatOfU, I32, u32, F32, f32, (float)a) X(0xB4, FloatOf64, I64, i64, F32, f32, (float)a) X(0xB5, FloatOfU64, I64, u64, F32, f32, (float)a) X(0xB6, FloatOfD, F64, f64, F32, f32, (float)a) \
    X(0xB7, DoubleOf, I32, i32, F64, f64, (double)a) X(0xB8, DoubleOfU, I32, u32, F64, f64, (double)a) X(0xB9, DoubleOf64, I64, i64, F64, f64, (double)a) X(0xBA, DoubleOfU64, I64, u64, F64, f64, (double)a) X(0xBB, DoubleOfF, F32, f32, F64, f64, (double)a) \
    X(0xBC, BitsOfF, F32, u32, I32, u32, a) X(0xBD, BitsOfD, F64, u64, I64, u64, a) X(0xBE, FloatOfBits, I32, u32, F32, u32, a) X(0xBF, DoubleOfBits, I64, u64, F64, u64, a) \
    X(0xC0, Sign8, I32, i32, I32, i32, (int8_t)a) X(0xC1, Sign16, I32, i32, I32, i32, (int16_t)a) X(0xC2, Sign8In64, I64, i64, I64, i64, (int8_t)a) X(0xC3, Sign16In64, I64, i64, I64, i64, (int16_t)a) X(0xC4, Sign32In64, I64, i64, I64, i64, (int32_t)a) \
    X(0x100, LimitF, F32, f32, I32, i32, (int32_t)limited(a, -2147483648.0, 2147483647.0)) X(0x101, LimitUF, F32, f32, I32, u32, (uint32_t)limited(a, 0, 4294967295.0)) \
    X(0x102, LimitD, F64, f64, I32, i32, (int32_t)limited(a, -2147483648.0, 2147483647.0)) X(0x103, LimitUD, F64, f64, I32, u32, (uint32_t)limited(a, 0, 4294967295.0)) \
    X(0x104, LimitF64, F32, f32, I64, i64, limited64(a)) X(0x105, LimitUF64, F32, f32, I64, u64, limitedU64(a)) X(0x106, LimitD64, F64, f64, I64, i64, limited64(a)) X(0x107, LimitUD64, F64, f64, I64, u64, limitedU64(a))
#define LOADS(X) \
    X(0x28, Load, I32, u32, uint32_t) X(0x29, Load64, I64, u64, uint64_t) X(0x2A, LoadF, F32, u32, uint32_t) X(0x2B, LoadD, F64, u64, uint64_t) \
    X(0x2C, Load8, I32, i32, int8_t) X(0x2D, LoadU8, I32, u32, uint8_t) X(0x2E, Load16, I32, i32, int16_t) X(0x2F, LoadU16, I32, u32, uint16_t) \
    X(0x30, Load8In64, I64, i64, int8_t) X(0x31, LoadU8In64, I64, u64, uint8_t) X(0x32, Load16In64, I64, i64, int16_t) X(0x33, LoadU16In64, I64, u64, uint16_t) X(0x34, Load32In64, I64, i64, int32_t) X(0x35, LoadU32In64, I64, u64, uint32_t)
#define STORES(X) \
    X(0x36, Store, I32, u32, uint32_t) X(0x37, Store64, I64, u64, uint64_t) X(0x38, StoreF, F32, u32, uint32_t) X(0x39, StoreD, F64, u64, uint64_t) \
    X(0x3A, Store8, I32, u32, uint8_t) X(0x3B, Store16, I32, u32, uint16_t) X(0x3C, Store8Of64, I64, u64, uint8_t) X(0x3D, Store16Of64, I64, u64, uint16_t) X(0x3E, Store32Of64, I64, u64, uint32_t)
#define OTHERS(X) X(Unreachable) X(Move) X(Number) X(Choose) X(Jump) X(JumpIf) X(JumpIfNot) X(JumpTable) X(Tick) X(Return) X(ReturnOne) X(Call) X(CallIn) X(GetGlobal) X(SetGlobal) \
    X(MemorySize) X(MemoryGrow) X(MemoryCopy) X(MemoryFill) X(MemoryInit) X(DataDrop) X(TableGet) X(TableSet) X(TableSize) X(TableGrow) X(TableFill) X(TableCopy) X(TableInit) X(ElementDrop) X(FunctionOf) X(IsNull)

enum Op {
#define X(code, name, ...) Op##name, Op##name##K,
    BINARIES(X)
#undef X
#define X(code, name, ...) Op##name,
    COMPARES(X)
#undef X
#define X(code, name, ...) Op##name##K,
    COMPARES(X)
#undef X
#define X(code, name, ...) OpJump##name,
    COMPARES(X)
#undef X
#define X(code, name, ...) OpJump##name##K,
    COMPARES(X)
#undef X
#define X(code, name, ...) Op##name,
    UNARIES(X) LOADS(X) STORES(X)
#undef X
#define X(name) Op##name,
    OTHERS(X)
#undef X
};
#define COMPARE_COUNT 10
#define IS_COMPARE(op) ((op) >= OpEqual && (op) < OpEqual + 2 * COMPARE_COUNT)
static int opposite(int op) { int first = op < OpEqualK ? OpEqual : OpEqualK; return first + ((op - first) ^ 1); }

typedef struct { uint8_t form, takes, makes; uint16_t op; } Known;       // form: 0 not one of these, 1 two numbers, 2 the same but it compares, 3 one, 4 load, 5 store
static const Known knownOps[0x108] = {
#define X(code, name, takes, from, makes, ...) [code] = { 1, takes, makes, Op##name },
    BINARIES(X)
#undef X
#define X(code, name, ...) [code] = { 2, I32, I32, Op##name },
    COMPARES(X)
#undef X
#define X(code, name, takes, from, makes, ...) [code] = { 3, takes, makes, Op##name },
    UNARIES(X)
#undef X
#define X(code, name, type, member, stored) [code] = { 4 | sizeof(stored) << 4, I32, type, Op##name },
    LOADS(X)
#undef X
#define X(code, name, type, member, stored) [code] = { 5 | sizeof(stored) << 4, type, 0, Op##name },
    STORES(X)
#undef X
};

// MARK: - Reading

typedef struct { const uint8_t *at, *end; const char *problem; } Reader;

static int failed(Reader *from, const char *problem) { if (!from->problem) from->problem = problem; from->at = from->end; return 0; }
static uint8_t byteOf(Reader *from) { return from->at < from->end ? *from->at++ : (uint8_t)failed(from, "it ends too early"); }
static uint64_t wholeOf(Reader *from, int bits, int isSigned) {
    uint64_t value = 0;
    for (int shift = 0; shift < bits; shift += 7) {
        uint8_t byte = byteOf(from);
        value |= (uint64_t)(byte & 127) << shift;
        if (byte & 128) continue;
        if (shift + 7 > bits) { // no more than it can have
            int spare = 7 - (bits - shift), top = (byte & 127) >> (7 - spare - isSigned), all = (1 << (spare + isSigned)) - 1;
            if (top && !(isSigned && top == all)) break;
        }
        if (isSigned && shift + 7 < 64 && byte & 64) value |= ~0ull << (shift + 7);
        return value;
    }
    return (uint64_t)failed(from, "a number is too long");
}
static uint32_t countOf(Reader *from) { return (uint32_t)wholeOf(from, 32, 0); }
static uint32_t listOf(Reader *from) { uint32_t count = countOf(from); return count > (uint32_t)(from->end - from->at) ? (uint32_t)failed(from, "a list is longer than all there is") : count; }
static const uint8_t *bytesOf(Reader *from, uint32_t count) {
    if (count > (size_t)(from->end - from->at)) { failed(from, "it ends too early"); return NULL; }
    from->at += count;
    return from->at - count;
}
static int isType(int type) { return type == I32 || type == I64 || type == F32 || type == F64 || type == FunctionReference; }
static uint8_t typeOf(Reader *from) { uint8_t type = byteOf(from); if (!isType(type)) failed(from, type == 0x7B ? "vectors are not known here" : "a type is not known here"); return type; }
static void limitsOf(Reader *from, uint32_t *least, uint32_t *most, uint32_t allowed) {
    uint8_t kind = byteOf(from);
    if (kind > 1) failed(from, "shared or 64-bit memory is not known here");
    *least = countOf(from);
    *most = kind == 1 ? countOf(from) : UINT32_MAX;
    if (*least > *most || *least > allowed || (kind == 1 && allowed == 65536 && *most > allowed)) failed(from, "a size is wrong");
}
static const char *nameOfIt(Wasm *wasm, Reader *from) {
    uint32_t length = countOf(from);
    const uint8_t *text = bytesOf(from, length);
    return copyToPool(&wasm->pool, text ? (const char *)text : "", text ? length : 0);
}

static const Type *findType(Wasm *wasm, const uint8_t *arguments, int argumentCount, const uint8_t *results, int resultCount) {
    for (const Type *type = wasm->types; type; type = type->next) if (type->argumentCount == argumentCount && type->resultCount == resultCount && memcmp(type->arguments, arguments, (size_t)argumentCount) == 0 && memcmp(type->results, results, (size_t)resultCount) == 0) return type;
    Type *made = takeFromPool(&wasm->pool, sizeof *made);
    *made = (Type){ argumentCount, resultCount, (const uint8_t *)copyToPool(&wasm->pool, (const char *)arguments, (size_t)argumentCount), (const uint8_t *)copyToPool(&wasm->pool, (const char *)results, (size_t)resultCount), (Type *)wasm->types };
    return wasm->types = made;
}

static int typeOfGlobal(const Module *module, uint32_t index) { return module->globals[index].type; }

static Constant constantOf(Reader *from, const Module *module, uint8_t type) {
    Constant made = { 0 };
    int count = 0;
    uint8_t is = 0;
    for (;;) {
        uint8_t op = byteOf(from);
        if (op == 0x0B) break;
        made.op = op;
        count++;
        switch (op) {
        case 0x41: made.value.u64 = (uint32_t)wholeOf(from, 32, 1); is = I32; break;
        case 0x42: made.value.u64 = wholeOf(from, 64, 1); is = I64; break;
        case 0x43: { const uint8_t *bytes = bytesOf(from, 4); made.value.u64 = 0; if (bytes) memcpy(&made.value, bytes, 4); is = F32; break; }
        case 0x44: { const uint8_t *bytes = bytesOf(from, 8); if (bytes) memcpy(&made.value, bytes, 8); is = F64; break; }
        case 0x23: made.index = countOf(from); if (made.index >= module->globalCount || module->globals[made.index].isVariable) failed(from, "a first value comes from what may change"); else is = (uint8_t)typeOfGlobal(module, made.index); break;
        case 0xD0: if (byteOf(from) != FunctionReference) failed(from, "a type is not known here"); is = FunctionReference; break;
        case 0xD2: made.index = countOf(from); if (made.index >= module->functionCount) failed(from, "there is no such function"); is = FunctionReference; break;
        default: failed(from, "a first value is not known here");
        }
        if (from->problem) return made;
    }
    if (count != 1 || is != type) failed(from, "a first value is of another type");
    return made;
}

// MARK: - From the format to steps

typedef struct { uint8_t type, isNumber; uint16_t place; Place number; } Held;       // on the stack: where that is now
typedef struct { uint8_t op, isDead; int height, first, forward, otherwise; const uint8_t *takes, *gives; int takeCount, giveCount; } Block;       // forward: the last jump to its end, which has the one before in `target`; otherwise: that over an `if`
typedef struct {
    Reader from;
    const Module *module;
    const Type *type;               // of the function
    Step *steps;
    Held *held;
    Block *blocks;
    uint8_t *types;                 // of arguments and variables
    int count, room, height, heldRoom, blockCount, blockRoom, placeCount, most, fresh;      // fresh: the step that made what is on top of the stack, if nothing can jump behind it; or -1
} Maker;

#define OWN(maker, index) ((uint16_t)((maker)->placeCount + 1 + (index)))       // the one between is WasmCode.h's

static int add(Maker *maker, int op, uint16_t to, uint16_t a, uint16_t b) {
    if (maker->count == maker->room) {
        int room = maker->room ? maker->room * 2 : 256;
        Step *grown = realloc(maker->steps, (size_t)room * sizeof *grown);
        if (!grown) { failed(&maker->from, "there is no memory for it"); return 0; }
        maker->steps = grown;
        maker->room = room;
    }
    maker->steps[maker->count] = (Step){ .op = (uint16_t)op, .to = to, .a = a, .b = b };
    maker->fresh = -1;
    return maker->count++;
}

static Held *push(Maker *maker, uint8_t type) { // where it will be itself
    if (maker->placeCount + maker->height + 8 >= FRAME_MOST) { failed(&maker->from, "a function is too large"); return maker->held; }
    if (maker->height == maker->heldRoom) {
        int room = maker->heldRoom ? maker->heldRoom * 2 : 64;
        Held *grown = realloc(maker->held, (size_t)room * sizeof *grown);
        if (!grown) { failed(&maker->from, "there is no memory for it"); return maker->held; }
        maker->held = grown;
        maker->heldRoom = room;
    }
    Held *held = &maker->held[maker->height];
    *held = (Held){ .type = type, .place = OWN(maker, maker->height) };
    if (++maker->height > maker->most) maker->most = maker->height;
    return held;
}

// A step whose result is on top of the stack.
static int make(Maker *maker, int op, uint8_t type, uint16_t a, uint16_t b) {
    uint16_t to = push(maker, type)->place;
    int step = add(maker, op, to, a, b);
    maker->fresh = step;
    return step;
}

// The same, for whoever has more to say about it. There may be none, if something has failed.
static Step *stepAt(Maker *maker, int step) { static Step spare; return maker->steps && step < maker->count ? &maker->steps[step] : &spare; }
static Step *added(Maker *maker, int op, uint16_t to, uint16_t a, uint16_t b) { int step = add(maker, op, to, a, b); return stepAt(maker, step); }
static Step *made(Maker *maker, int op, uint8_t type, uint16_t a, uint16_t b) { int step = make(maker, op, type, a, b); return stepAt(maker, step); }

static Held pop(Maker *maker, uint8_t type) { // type 0: any
    static const Held none = { .type = I32 };
    if (maker->from.problem) return none;
    if (maker->height <= maker->blocks[maker->blockCount - 1].height) { failed(&maker->from, "something is taken that is not there"); return none; }
    Held held = maker->held[--maker->height];
    if (type && held.type != type) failed(&maker->from, "something is of another type");
    return held;
}

static void settle(Maker *maker, int index) { // in its own place
    Held *held = &maker->held[index];
    uint16_t own = OWN(maker, index);
    if (held->isNumber) added(maker, OpNumber, own, 0, 0)->k = held->number;
    else if (held->place != own) add(maker, OpMove, own, held->place, 0);
    held->isNumber = 0;
    held->place = own;
}
static void settleAll(Maker *maker) { for (int index = 0; index < maker->height; index++) if (maker->held[index].isNumber || maker->held[index].place != OWN(maker, index)) settle(maker, index); }

// Where something is that was the `above`th on top of what is there now.
static uint16_t placeOf(Maker *maker, Held held, int above) {
    if (!held.isNumber) return held.place;
    uint16_t own = OWN(maker, maker->height + above);
    added(maker, OpNumber, own, 0, 0)->k = held.number;
    if (maker->height + above + 1 > maker->most) maker->most = maker->height + above + 1;
    return own;
}

static void setPlace(Maker *maker, uint32_t index, int isKept) {
    if (index >= (uint32_t)maker->placeCount) { failed(&maker->from, "there is no such variable"); return; }
    Held held = pop(maker, maker->types[index]);
    uint16_t own = OWN(maker, maker->height);
    for (int other = 0; other < maker->height; other++) if (!maker->held[other].isNumber && maker->held[other].place == index) settle(maker, other);      // they have what it was
    if (held.isNumber) added(maker, OpNumber, (uint16_t)index, 0, 0)->k = held.number;
    else if (held.place == own && maker->fresh >= 0 && maker->fresh == maker->count - 1 && maker->steps[maker->fresh].to == own) { maker->steps[maker->fresh].to = (uint16_t)index; maker->fresh = -1; }
    else if (held.place != index) add(maker, OpMove, (uint16_t)index, held.place, 0);
    if (isKept) { Held *again = push(maker, held.type); if (held.isNumber) *again = held; else again->place = (uint16_t)index; }
}

static void blockType(Maker *maker, Block *block) {
    static const uint8_t alone[] = { I32, I64, F32, F64, FunctionReference };
    int64_t kind = (int64_t)wholeOf(&maker->from, 33, 1);
    block->takeCount = block->giveCount = 0;
    if (kind == -64) return;
    if (kind >= 0) {
        if (kind >= maker->module->typeCount) { failed(&maker->from, "there is no such type"); return; }
        const Type *type = maker->module->types[kind];
        block->takes = type->arguments; block->takeCount = type->argumentCount; block->gives = type->results; block->giveCount = type->resultCount;
        return;
    }
    for (int index = 0; index < 5; index++) if ((kind & 127) == alone[index] && kind >= -64) { block->gives = &alone[index]; block->giveCount = 1; return; }
    failed(&maker->from, "a type is not known here");
}

static void beginBlock(Maker *maker, uint8_t op) {
    if (maker->blockCount == maker->blockRoom) {
        int room = maker->blockRoom ? maker->blockRoom * 2 : 32;
        Block *grown = realloc(maker->blocks, (size_t)room * sizeof *grown);
        if (!grown) { failed(&maker->from, "there is no memory for it"); return; }
        maker->blocks = grown;
        maker->blockRoom = room;
    }
    Block block = { .op = op, .forward = -1, .otherwise = -1 };
    if (op) blockType(maker, &block);
    if (maker->from.problem) return;
    for (int index = block.takeCount; index--;) pop(maker, block.takes[index]);
    if (maker->from.problem) return;
    block.height = maker->height;
    maker->height += block.takeCount;       // they are still there
    maker->blocks[maker->blockCount++] = block;
}

static void jumpTo(Maker *maker, Block *block, int step) {
    if (block->op == 0x03) maker->steps[step].target = block->first;
    else { maker->steps[step].target = block->forward; block->forward = step; }
}
static int arity(const Block *block) { return block->op == 0x03 ? block->takeCount : block->giveCount; }
// What goes along with a jump there.
static int checkJump(Maker *maker, const Block *block) { // 1: it has to be moved
    int count = arity(block), isMoved = 0;
    const uint8_t *types = block->op == 0x03 ? block->takes : block->gives;
    if (maker->height - maker->blocks[maker->blockCount - 1].height < count) return failed(&maker->from, "a jump needs more than is there");
    for (int index = 0; index < count; index++) {
        const Held *held = &maker->held[maker->height - count + index];
        if (held->type != types[index]) return failed(&maker->from, "something is of another type");
        isMoved |= held->isNumber || held->place != OWN(maker, block->height + index);
    }
    return isMoved;
}
static void moveAlong(Maker *maker, const Block *block) {
    int count = arity(block);
    for (int index = 0; index < count; index++) {
        const Held *held = &maker->held[maker->height - count + index];
        uint16_t to = OWN(maker, block->height + index);
        if (held->isNumber) added(maker, OpNumber, to, 0, 0)->k = held->number;
        else if (held->place != to) add(maker, OpMove, to, held->place, 0);
    }
}
static Block *blockAt(Maker *maker, uint32_t depth) {
    if (depth >= (uint32_t)maker->blockCount) { failed(&maker->from, "a jump leads nowhere"); return NULL; }
    return &maker->blocks[maker->blockCount - 1 - (int)depth];
}

// A jump if what was on top is so; a comparison just before goes into it.
static int addJump(Maker *maker, Held held, int isSo) {
    if (held.isNumber) held.place = placeOf(maker, held, 0);
    Step *last = maker->fresh >= 0 && maker->fresh == maker->count - 1 ? &maker->steps[maker->fresh] : NULL;
    if (!last || !IS_COMPARE(last->op) || last->to != held.place || held.place != OWN(maker, maker->height)) return add(maker, isSo ? OpJumpIf : OpJumpIfNot, 0, held.place, 0);
    int op = isSo ? last->op : opposite(last->op);
    int32_t small = last->k.i32;
    last->small = small;
    last->op = (uint16_t)(op + 2 * COMPARE_COUNT);
    maker->fresh = -1;
    return maker->count - 1;
}

static void die(Maker *maker) { Block *block = &maker->blocks[maker->blockCount - 1]; block->isDead = 1; maker->height = block->height; }

static void skipRest(Reader *from, uint32_t op) { // what belongs to it, where nobody ever comes
    switch (op) {
    case 0x02: case 0x03: case 0x04: wholeOf(from, 33, 1); break;
    case 0x0C: case 0x0D: case 0x10: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0xD2: countOf(from); break;
    case 0x0E: for (uint32_t count = listOf(from) + 1; count && !from->problem; count--) countOf(from); break;
    case 0x11: countOf(from); countOf(from); break;
    case 0x1C: for (uint32_t count = listOf(from); count && !from->problem; count--) typeOf(from); break;
    case 0x3F: case 0x40: case 0xD0: byteOf(from); break;
    case 0x41: wholeOf(from, 32, 1); break;
    case 0x42: wholeOf(from, 64, 1); break;
    case 0x43: bytesOf(from, 4); break;
    case 0x44: bytesOf(from, 8); break;
    case 0xFC: { uint32_t kind = countOf(from); if (kind > 17) failed(from, "an instruction is not known here"); else if (kind >= 8) { countOf(from); if (kind == 8 || kind == 10 || kind == 12 || kind == 14) countOf(from); } break; }
    default: if (op >= 0x28 && op <= 0x3E) { countOf(from); countOf(from); } else if (op > 0x01 && op != 0x0F && op != 0x1A && op != 0x1B && op != 0xD1 && !(op >= 0x45 && op <= 0xC4)) failed(from, "an instruction is not known here");
    }
}

static void endBlock(Maker *maker) {
    Block *block = &maker->blocks[maker->blockCount - 1];
    if (!block->isDead) {
        if (maker->height != block->height + block->giveCount) { failed(&maker->from, "a block leaves something else than it says"); return; }
        for (int index = 0; index < block->giveCount; index++) if (maker->held[block->height + index].type != block->gives[index]) { failed(&maker->from, "something is of another type"); return; }
        for (int index = block->height; index < maker->height; index++) settle(maker, index);
    }
}
static void landJumps(Maker *maker, Block *block) { for (int step = block->forward, next; step >= 0; step = next) { next = maker->steps[step].target; maker->steps[step].target = maker->count; } block->forward = -1; }

static const Type *callable(Maker *maker, uint32_t index) { return index < maker->module->functionCount ? maker->module->functions[index] : (failed(&maker->from, "there is no such function"), NULL); }

static void addCall(Maker *maker, const Type *type, int op, uint16_t a, uint32_t index, uint32_t table) {
    for (int argument = type->argumentCount; argument--;) pop(maker, type->arguments[argument]);
    if (maker->from.problem) return;
    int base = maker->height;
    maker->height += type->argumentCount;
    for (int argument = base; argument < maker->height; argument++) settle(maker, argument);
    maker->height = base;
    int step = add(maker, op, OWN(maker, base), a, 0);
    maker->steps[step].offset = index;
    maker->steps[step].extra = table;
    for (int result = 0; result < type->resultCount; result++) push(maker, type->results[result]);
}

static void addReturn(Maker *maker) {
    const Block *whole = &maker->blocks[0];
    checkJump(maker, whole);
    if (maker->from.problem) return;
    int first = maker->height - whole->giveCount;
    if (whole->giveCount == 1) add(maker, OpReturnOne, 0, placeOf(maker, maker->held[first], -1), 0);
    else {
        for (int index = first; index < maker->height; index++) settle(maker, index);
        add(maker, OpReturn, 0, OWN(maker, first), (uint16_t)whole->giveCount);
    }
}

static void translateMore(Maker *maker) { // those that begin with 0xFC
    Reader *from = &maker->from;
    const Module *module = maker->module;
    uint32_t kind = countOf(from), one = 0, other = 0;
    if (kind < 8) { const Known *known = &knownOps[0x100 + kind]; Held held = pop(maker, known->takes); uint16_t a = placeOf(maker, held, 0); make(maker, known->op, known->makes, a, 0); return; }
    if (kind > 17) { failed(from, "an instruction is not known here"); return; }
    one = countOf(from);
    if (kind == 8 || kind == 10 || kind == 12 || kind == 14) other = countOf(from);
    int isMemory = kind <= 11;
    if (kind == 9) { if (one >= module->statedData) failed(from, "there is no such data"); added(maker, OpDataDrop, 0, 0, 0)->offset = one; return; }
    if (kind == 13) { if (one >= module->elementCount) failed(from, "there are no such elements"); added(maker, OpElementDrop, 0, 0, 0)->offset = one; return; }
    if (isMemory ? !module->memoryCount : (kind == 12 ? other : one) >= module->tableCount || (kind == 14 && other >= module->tableCount)) { failed(from, "there is no such memory or table"); return; }
    if (kind == 16) { made(maker, OpTableSize, I32, 0, 0)->offset = one; return; }
    if ((kind == 8 && one >= module->statedData) || (kind == 12 && one >= module->elementCount)) { failed(from, "there is no such data"); return; }
    if (kind == 15) { Held count = pop(maker, I32), first = pop(maker, FunctionReference); uint16_t b = placeOf(maker, count, 1), a = placeOf(maker, first, 0); made(maker, OpTableGrow, I32, a, b)->offset = one; return; }
    static const uint16_t ops[] = { OpMemoryInit, 0, OpMemoryCopy, OpMemoryFill, OpTableInit, 0, OpTableCopy, 0, 0, OpTableFill };
    Held third = pop(maker, I32), second = pop(maker, kind == 17 ? FunctionReference : I32), first = pop(maker, I32);
    uint16_t c = placeOf(maker, third, 2), b = placeOf(maker, second, 1), a = placeOf(maker, first, 0);
    int step = add(maker, ops[kind - 8], a, b, c);      // to, a, b: where to, from where or what, how many
    maker->steps[step].offset = one;
    maker->steps[step].extra = other;
}

static void translate(Maker *maker) {
    Reader *from = &maker->from;
    const Module *module = maker->module;
    beginBlock(maker, 0);
    if (from->problem) return;
    maker->blocks[0].gives = maker->type->results;
    maker->blocks[0].giveCount = maker->type->resultCount;
    while (!from->problem && maker->blockCount) {
        uint8_t op = byteOf(from);
        Block *block = &maker->blocks[maker->blockCount - 1];
        if (block->isDead && op != 0x0B && op != 0x05) { // nobody comes here
            int depth = 0;
            for (;; op = byteOf(from)) {
                if (from->problem) return;
                if (!depth && (op == 0x0B || op == 0x05)) break;
                if (op >= 0x02 && op <= 0x04) depth++;
                if (op == 0x0B) depth--; else if (op != 0x05) skipRest(from, op);
            }
        }
        const Known *known = &knownOps[op];
        switch (known->form & 15) {
        case 1: case 2: {
            Held second = pop(maker, known->takes), first = pop(maker, known->takes);
            if (first.isNumber && !second.isNumber && (op == 0x6A || op == 0x6C || (op >= 0x71 && op <= 0x73) || op == 0x7C || op == 0x7E || (op >= 0x83 && op <= 0x85))) { Held swapped = first; first = second; second = swapped; }
            uint16_t a = placeOf(maker, first, 0);
            if (second.isNumber) made(maker, (known->form == 2 ? known->op + COMPARE_COUNT : known->op + 1), known->makes, a, 0)->k = second.number;
            else make(maker, known->op, known->makes, a, second.place);
            continue;
        }
        case 3: { Held held = pop(maker, known->takes); uint16_t a = placeOf(maker, held, 0); make(maker, known->op, known->makes, a, 0); continue; }
        case 4: case 5: {
            uint32_t align = countOf(from), offset = countOf(from);
            if (align > 3 || 1u << align > known->form >> 4) { failed(from, "a place in memory is said wrongly"); continue; }
            if (!module->memoryCount) { failed(from, "there is no memory"); continue; }
            if ((known->form & 15) == 4) { Held held = pop(maker, I32); uint16_t a = placeOf(maker, held, 0); made(maker, known->op, known->makes, a, 0)->offset = offset; continue; }
            Held value = pop(maker, known->takes), held = pop(maker, I32);
            uint16_t b = placeOf(maker, value, 1), a = placeOf(maker, held, 0);
            added(maker, known->op, 0, a, b)->offset = offset;
            continue;
        }
        default: break;
        }
        switch (op) {
        case 0x00: add(maker, OpUnreachable, 0, 0, 0); die(maker); break;
        case 0x01: break;
        case 0x02: beginBlock(maker, op); if (!from->problem) settleAll(maker); break;
        case 0x03: beginBlock(maker, op); if (from->problem) break; settleAll(maker); maker->blocks[maker->blockCount - 1].first = add(maker, OpTick, 0, 0, 0); break;
        case 0x04: {
            Held held = pop(maker, I32);
            settleAll(maker);
            beginBlock(maker, op);
            if (from->problem) break;
            // The comparison before is still the last step if nothing came between.
            int step = addJump(maker, held, 0);
            maker->blocks[maker->blockCount - 1].otherwise = step;
            break;
        }
        case 0x05:
            if (block->op != 0x04) { failed(from, "an else is without its if"); break; }
            endBlock(maker);
            if (from->problem) break;
            if (!block->isDead) jumpTo(maker, block, add(maker, OpJump, 0, 0, 0));
            maker->steps[block->otherwise].target = maker->count;
            block->otherwise = -1;
            block->op = 0x05;
            block->isDead = 0;
            maker->height = block->height;
            for (int index = 0; index < block->takeCount; index++) push(maker, block->takes[index]);
            maker->fresh = -1;
            break;
        case 0x0B: {
            endBlock(maker);
            if (from->problem) break;
            if (block->op == 0x04) {
                if (block->takeCount != block->giveCount || memcmp(block->takes ? block->takes : (const uint8_t *)"", block->gives ? block->gives : (const uint8_t *)"", (size_t)block->takeCount) != 0) { failed(from, "an if without else has to leave what it takes"); break; }
                maker->steps[block->otherwise].target = maker->count;
            }
            landJumps(maker, block);
            Block ended = *block;
            maker->height = ended.height;
            for (int index = 0; index < ended.giveCount; index++) push(maker, ended.gives[index]);
            maker->fresh = -1;
            if (maker->blockCount == 1) addReturn(maker);
            maker->blockCount--;
            break;
        }
        case 0x0C: { Block *aim = blockAt(maker, countOf(from)); if (!aim) break; checkJump(maker, aim); if (from->problem) break; moveAlong(maker, aim); jumpTo(maker, aim, add(maker, OpJump, 0, 0, 0)); die(maker); break; }
        case 0x0D: {
            Block *aim = blockAt(maker, countOf(from));
            Held held = pop(maker, I32);
            if (from->problem) break;
            int isMoved = checkJump(maker, aim);
            if (from->problem) break;
            if (!isMoved) { int step = addJump(maker, held, 1); jumpTo(maker, aim, step); break; }
            int over = addJump(maker, held, 0);
            moveAlong(maker, aim);
            jumpTo(maker, aim, add(maker, OpJump, 0, 0, 0));
            maker->steps[over].target = maker->count;
            maker->fresh = -1;
            break;
        }
        case 0x0E: {
            uint32_t count = listOf(from);
            Held held = pop(maker, I32);
            if (from->problem) break;
            uint16_t a = placeOf(maker, held, 0);
            int first = add(maker, OpJumpTable, 0, a, 0) + 1, most = -1;
            maker->steps[first - 1].offset = count;
            uint32_t *depths = malloc(((size_t)count + 1) * sizeof *depths);
            if (!depths) { failed(from, "there is no memory for it"); break; }
            for (uint32_t index = 0; index <= count && !from->problem; index++) {
                Block *aim = blockAt(maker, depths[index] = countOf(from));
                if (!aim) break;
                if (most < 0) most = arity(aim); else if (most != arity(aim)) { failed(from, "a jump needs more than is there"); break; }
                int step = add(maker, OpJump, 0, 0, 0), isMoved = checkJump(maker, aim);
                if (from->problem) break;
                if (isMoved) maker->steps[step].target = -2; else jumpTo(maker, aim, step);
            }
            for (uint32_t index = 0; index <= count && !from->problem; index++) if (maker->steps[first + (int)index].target == -2) { // by way of what moves it
                Block *aim = blockAt(maker, depths[index]);
                maker->steps[first + (int)index].target = maker->count;
                moveAlong(maker, aim);
                jumpTo(maker, aim, add(maker, OpJump, 0, 0, 0));
            }
            free(depths);
            if (!from->problem) die(maker);
            break;
        }
        case 0x0F: addReturn(maker); if (!from->problem) die(maker); break;
        case 0x10: { uint32_t index = countOf(from); const Type *type = callable(maker, index); if (type) addCall(maker, type, OpCall, 0, index, 0); break; }
        case 0x11: {
            uint32_t kind = countOf(from), table = countOf(from);
            Held held = pop(maker, I32);
            if (from->problem) break;
            if (kind >= module->typeCount || table >= module->tableCount) { failed(from, "there is no such type or table"); break; }
            const Type *type = module->types[kind];
            uint16_t a = placeOf(maker, held, 0);
            addCall(maker, type, OpCallIn, a, kind, table);       // it is above the arguments, or a variable
            break;
        }
        case 0x1A: pop(maker, 0); break;
        case 0x1B: case 0x1C: {
            uint8_t type = 0;
            if (op == 0x1C) { if (countOf(from) != 1) failed(from, "a choice has one result"); type = typeOf(from); }
            Held held = pop(maker, I32), second = pop(maker, type), first = pop(maker, second.type);
            if (from->problem) break;
            if (!type && second.type == FunctionReference) { failed(from, "a choice has to say its type"); break; }
            uint16_t c = placeOf(maker, held, 2), b = placeOf(maker, second, 1), a = placeOf(maker, first, 0);
            made(maker, OpChoose, second.type, a, b)->k.u32 = c;
            break;
        }
        case 0x20: { uint32_t index = countOf(from); if (index >= (uint32_t)maker->placeCount) { failed(from, "there is no such variable"); break; } push(maker, maker->types[index])->place = (uint16_t)index; break; }
        case 0x21: case 0x22: setPlace(maker, countOf(from), op == 0x22); break;
        case 0x23: { uint32_t index = countOf(from); if (index >= module->globalCount) { failed(from, "there is no such global"); break; } made(maker, OpGetGlobal, module->globals[index].type, 0, 0)->offset = index; break; }
        case 0x24: {
            uint32_t index = countOf(from);
            if (index >= module->globalCount || !module->globals[index].isVariable) { failed(from, "there is no such global that may change"); break; }
            Held held = pop(maker, module->globals[index].type);
            uint16_t a = placeOf(maker, held, 0);
            added(maker, OpSetGlobal, 0, a, 0)->offset = index;
            break;
        }
        case 0x25: case 0x26: {
            uint32_t table = countOf(from);
            if (table >= module->tableCount) { failed(from, "there is no such table"); break; }
            if (op == 0x25) { Held held = pop(maker, I32); uint16_t a = placeOf(maker, held, 0); made(maker, OpTableGet, FunctionReference, a, 0)->offset = table; break; }
            Held value = pop(maker, FunctionReference), held = pop(maker, I32);
            uint16_t b = placeOf(maker, value, 1), a = placeOf(maker, held, 0);
            added(maker, OpTableSet, 0, a, b)->offset = table;
            break;
        }
        case 0x3F: case 0x40:
            if (byteOf(from) || !module->memoryCount) { failed(from, "there is no such memory"); break; }
            if (op == 0x3F) make(maker, OpMemorySize, I32, 0, 0); else { Held held = pop(maker, I32); uint16_t a = placeOf(maker, held, 0); make(maker, OpMemoryGrow, I32, a, 0); }
            break;
        case 0x41: { Held *held = push(maker, I32); held->isNumber = 1; held->number.u64 = (uint32_t)wholeOf(from, 32, 1); break; }
        case 0x42: { Held *held = push(maker, I64); held->isNumber = 1; held->number.u64 = wholeOf(from, 64, 1); break; }
        case 0x43: { Held *held = push(maker, F32); const uint8_t *bytes = bytesOf(from, 4); held->isNumber = 1; held->number.u64 = 0; if (bytes) memcpy(&held->number, bytes, 4); break; }
        case 0x44: { Held *held = push(maker, F64); const uint8_t *bytes = bytesOf(from, 8); held->isNumber = 1; if (bytes) memcpy(&held->number, bytes, 8); break; }
        case 0x45: { // is it 0? of a comparison that is the opposite one
            Held held = pop(maker, I32);
            Step *last = maker->fresh >= 0 && maker->fresh == maker->count - 1 ? &maker->steps[maker->fresh] : NULL;
            if (last && !held.isNumber && IS_COMPARE(last->op) && last->to == held.place && held.place == OWN(maker, maker->height)) { last->op = (uint16_t)opposite(last->op); int fresh = maker->fresh; push(maker, I32); maker->fresh = fresh; break; }
            uint16_t a = placeOf(maker, held, 0);
            made(maker, OpEqualK, I32, a, 0)->k.u64 = 0;
            break;
        }
        case 0xD0: if (byteOf(from) != FunctionReference) { failed(from, "a type is not known here"); break; } { Held *held = push(maker, FunctionReference); held->isNumber = 1; held->number.u64 = 0; } break;
        case 0xD1: { Held held = pop(maker, FunctionReference); uint16_t a = placeOf(maker, held, 0); make(maker, OpIsNull, I32, a, 0); break; }
        case 0xD2: { uint32_t index = countOf(from); if (callable(maker, index)) made(maker, OpFunctionOf, FunctionReference, 0, 0)->offset = index; break; }
        case 0xFC: translateMore(maker); break;
        default: failed(from, op == 0xFD ? "vectors are not known here" : "an instruction is not known here");
        }
    }
    if (!from->problem && from->at != from->end) failed(from, "a function goes on after its end");
}

static void readBody(Wasm *wasm, Reader *all, const Module *module, const Type *type, Body *body) {
    uint32_t length = countOf(all);
    const uint8_t *bytes = bytesOf(all, length);
    Maker maker = { .from = { bytes, bytes ? bytes + length : NULL, NULL }, .module = module, .type = type, .fresh = -1 };
    if (!bytes) return;
    uint32_t groups = listOf(&maker.from);
    uint64_t count = (uint64_t)type->argumentCount;
    Reader again = maker.from;
    for (uint32_t group = 0; group < groups && !maker.from.problem; group++) { count += countOf(&maker.from); typeOf(&maker.from); if (count > FRAME_MOST / 2) failed(&maker.from, "a function has too many variables"); }
    if (!maker.from.problem) {
        maker.types = malloc((size_t)count + 1);
        maker.placeCount = (int)count;
        if (!maker.types) failed(&maker.from, "there is no memory for it");
    }
    if (!maker.from.problem) {
        memcpy(maker.types, type->arguments, (size_t)type->argumentCount);
        uint8_t *to = maker.types + type->argumentCount;
        for (uint32_t group = 0; group < groups; group++) { uint32_t own = countOf(&again); uint8_t kind = byteOf(&again); memset(to, kind, own); to += own; }
        translate(&maker);
    }
    if (!maker.from.problem) {
        body->steps = takeFromPool(&wasm->pool, (size_t)maker.count * sizeof *body->steps);
        memcpy(body->steps, maker.steps, (size_t)maker.count * sizeof *body->steps);
        body->count = maker.count;
        body->placeCount = maker.placeCount;
        body->frame = maker.placeCount + maker.most + type->resultCount + 3;
    } else failed(all, maker.from.problem);
    free(maker.types); free(maker.steps); free(maker.held); free(maker.blocks);
}

static Module *readModule(Wasm *wasm, const uint8_t *bytes, size_t length, const char **problem) {
    Reader all = { bytes, bytes + length, NULL };
    Module *module = takeFromPool(&wasm->pool, sizeof *module);
    #define TAKE(count, member) (module->member = takeFromPool(&wasm->pool, ((size_t)(count) + 1) * sizeof *module->member))
    module->start = -1;
    module->statedData = 0;
    if (length < 8 || memcmp(bytes, "\0asm\1\0\0\0", 8) != 0) { *problem = "it is not WebAssembly of version 1"; return NULL; }
    all.at += 8;
    uint32_t ownFunctions = 0, bodies = 0;
    int last = 0, hasData = 0;
    while (all.at < all.end) {
        static const uint8_t orders[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 10 };        // the count of data comes before the code
        uint8_t kind = byteOf(&all);
        uint32_t size = countOf(&all);
        const uint8_t *start = bytesOf(&all, size);
        if (!start) break;
        if (!kind) { Reader name = { start, start + size, NULL }; bytesOf(&name, countOf(&name)); if (name.problem) failed(&all, name.problem); continue; }
        if (kind > 12 || orders[kind] <= last) { failed(&all, "its parts are in another order"); break; }
        last = orders[kind];
        Reader part = { start, start + size, NULL };
        uint32_t count = kind == 8 ? 0 : kind == 12 ? 0 : listOf(&part);
        switch (kind) {
        case 1:
            TAKE(count, types);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                if (byteOf(&part) != 0x60) { failed(&part, "a type is not known here"); break; }
                const uint8_t *lists[2];
                uint32_t counts[2];
                for (int list = 0; list < 2; list++) { counts[list] = listOf(&part); lists[list] = part.at; if (counts[list] > 1000) failed(&part, "a function has too many arguments"); for (uint32_t one = 0; one < counts[list] && !part.problem; one++) typeOf(&part); }
                if (!part.problem) module->types[module->typeCount++] = findType(wasm, lists[0], (int)counts[0], lists[1], (int)counts[1]);
            }
            break;
        case 2:
            TAKE(count, imports); TAKE(count, functions); TAKE(count, globals); TAKE(count, tables);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                Import *import = &module->imports[module->importCount++];
                import->module = nameOfIt(wasm, &part);
                import->name = nameOfIt(wasm, &part);
                import->kind = byteOf(&part);
                switch (import->kind) {
                case 0: import->index = countOf(&part); if (import->index >= module->typeCount) failed(&part, "there is no such type"); else module->functions[module->functionCount++] = module->types[import->index]; break;
                case 1: if (byteOf(&part) != FunctionReference) failed(&part, "a table is of another type"); limitsOf(&part, &import->least, &import->most, UINT32_MAX); module->tables[module->tableCount].least = import->least; module->tables[module->tableCount++].most = import->most; break;
                case 2: limitsOf(&part, &import->least, &import->most, 65536); module->memoryCount++; break;
                case 3: import->type = typeOf(&part); import->isVariable = byteOf(&part); if (import->isVariable > 1) failed(&part, "a global is said wrongly"); module->globals[module->globalCount].type = import->type; module->globals[module->globalCount++].isVariable = import->isVariable; break;
                default: failed(&part, "something from outside is not known here");
                }
            }
            module->outerFunctions = module->functionCount; module->outerGlobals = module->globalCount; module->outerTables = module->tableCount; module->outerMemories = module->memoryCount;
            break;
        case 3: {
            const Type **before = module->functions;
            TAKE(module->functionCount + count, functions);
            if (module->functionCount) memcpy(module->functions, before, module->functionCount * sizeof *before);
            for (uint32_t index = 0; index < count && !part.problem; index++) { uint32_t type = countOf(&part); if (type >= module->typeCount) { failed(&part, "there is no such type"); break; } module->functions[module->functionCount++] = module->types[type]; }
            ownFunctions = count;
            TAKE(count, bodies);
            break;
        }
        case 4: {
            void *before = module->tables;
            TAKE(module->tableCount + count, tables);
            if (module->tableCount) memcpy(module->tables, before, module->tableCount * sizeof *module->tables);
            for (uint32_t index = 0; index < count && !part.problem; index++, module->tableCount++) { if (byteOf(&part) != FunctionReference) failed(&part, "a table is of another type"); limitsOf(&part, &module->tables[module->tableCount].least, &module->tables[module->tableCount].most, UINT32_MAX); }
            break;
        }
        case 5: for (uint32_t index = 0; index < count && !part.problem; index++, module->memoryCount++) limitsOf(&part, &module->memory.least, &module->memory.most, 65536); break;
        case 6: {
            void *before = module->globals;
            TAKE(module->globalCount + count, globals);
            if (module->globalCount) memcpy(module->globals, before, module->globalCount * sizeof *module->globals);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                uint8_t type = typeOf(&part), isVariable = byteOf(&part);
                if (isVariable > 1) failed(&part, "a global is said wrongly");
                Constant value = constantOf(&part, module, type);
                module->globals[module->globalCount].type = type; module->globals[module->globalCount].isVariable = isVariable; module->globals[module->globalCount++].value = value;
            }
            break;
        }
        case 7:
            TAKE(count, exports);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                Export *export = &module->exports[module->exportCount++];
                export->name = nameOfIt(wasm, &part);
                export->kind = byteOf(&part);
                export->index = countOf(&part);
                if (export->kind > 3 || export->index >= (export->kind == 0 ? module->functionCount : export->kind == 1 ? module->tableCount : export->kind == 2 ? module->memoryCount : module->globalCount)) failed(&part, "it gives away what is not there");
                for (uint32_t other = 0; other < index && count < 5000; other++) if (strcmp(module->exports[other].name, export->name) == 0) failed(&part, "two things have one name");
            }
            break;
        case 8: { uint32_t index = countOf(&part); if (index >= module->functionCount || module->functions[index]->argumentCount || module->functions[index]->resultCount) failed(&part, "it begins with what cannot begin"); module->start = index; break; }
        case 9:
            TAKE(count, elements);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                Elements *one = &module->elements[module->elementCount++];
                uint32_t flags = countOf(&part);
                if (flags > 7) { failed(&part, "elements are said wrongly"); break; }
                one->mode = flags & 1 ? flags & 2 ? 2 : 1 : 0;
                if (!one->mode) { if (flags & 2) one->table = countOf(&part); if (one->table >= module->tableCount) failed(&part, "there is no such table"); one->offset = constantOf(&part, module, I32); }
                if (flags & 3) { uint8_t is = byteOf(&part); if (flags & 4 ? is != FunctionReference : is != 0) failed(&part, "elements are of another type"); }
                one->count = listOf(&part);
                one->list = takeFromPool(&wasm->pool, ((size_t)one->count + 1) * sizeof *one->list);
                for (uint32_t item = 0; item < one->count && !part.problem; item++) {
                    if (flags & 4) { one->list[item] = constantOf(&part, module, FunctionReference); continue; }
                    one->list[item] = (Constant){ .op = 0xD2, .index = countOf(&part) };
                    if (one->list[item].index >= module->functionCount) failed(&part, "there is no such function");
                }
            }
            break;
        case 12: module->statedData = countOf(&part); hasData = 1; break;
        case 10:
            if (count != ownFunctions) { failed(&part, "there are more functions than programs for them"); break; }
            if (!hasData) module->statedData = 0;
            for (; bodies < count && !part.problem; bodies++) readBody(wasm, &part, module, module->functions[module->outerFunctions + bodies], &module->bodies[bodies]);
            break;
        case 11:
            if (hasData && count != module->statedData) { failed(&part, "there is another count of data"); break; }
            TAKE(count, data);
            for (uint32_t index = 0; index < count && !part.problem; index++) {
                Data *one = &module->data[module->dataCount++];
                uint32_t flags = countOf(&part);
                if (flags > 2) { failed(&part, "data are said wrongly"); break; }
                one->mode = flags == 1;
                if (flags == 2 && countOf(&part)) failed(&part, "there is no such memory");
                if (!one->mode) { if (!module->memoryCount) failed(&part, "there is no memory"); one->offset = constantOf(&part, module, I32); }
                one->length = countOf(&part);
                const uint8_t *from = bytesOf(&part, one->length);
                if (from) one->bytes = (const uint8_t *)copyToPool(&wasm->pool, (const char *)from, one->length);
            }
            break;
        default: break;
        }
        if (!part.problem && part.at != part.end) failed(&part, "a part is longer than it says");
        if (part.problem) failed(&all, part.problem);
    }
    if (!all.problem && (bodies != ownFunctions || module->memoryCount > 1 || (hasData && module->dataCount != module->statedData))) failed(&all, "something of it is missing");
    #undef TAKE
    *problem = all.problem;
    return all.problem ? NULL : module;
}

// MARK: - Running

enum Trap { TrapThrown = -1, TrapNone, TrapUnreachable, TrapMemory, TrapZero, TrapOver, TrapWhole, TrapTable, TrapNull, TrapOther, TrapDeep, TrapTime };
static const char *const trapTexts[] = { "", "unreachable", "memory access out of bounds", "integer divide by zero", "integer overflow", "float unrepresentable in integer range", "table index is out of bounds", "null function", "function signature mismatch", "Maximum call stack size exceeded", "it took too long" };

static float leastF(float a, float b) { return isnan(a) || isnan(b) ? NAN : a == b ? (signbit(a) ? a : b) : a < b ? a : b; }
static float mostF(float a, float b) { return isnan(a) || isnan(b) ? NAN : a == b ? (signbit(a) ? b : a) : a > b ? a : b; }
static double leastD(double a, double b) { return isnan(a) || isnan(b) ? NAN : a == b ? (signbit(a) ? a : b) : a < b ? a : b; }
static double mostD(double a, double b) { return isnan(a) || isnan(b) ? NAN : a == b ? (signbit(a) ? b : a) : a > b ? a : b; }
static double nearest(double a) { // of two as near the even one
    if (!(fabs(a) < 4503599627370496.0)) return a;
    double down = floor(a), rest = a - down, result = rest < 0.5 ? down : rest > 0.5 ? down + 1 : fmod(down, 2) == 0 ? down : down + 1;
    return copysign(result, a);
}
static double limited(double a, double least, double most) { return isnan(a) ? 0 : a < least ? least : a > most ? most : a; }
static int64_t limited64(double a) { return isnan(a) ? 0 : a <= -9223372036854775808.0 ? INT64_MIN : a >= 9223372036854775808.0 ? INT64_MAX : (int64_t)a; }
static uint64_t limitedU64(double a) { return !(a > 0) ? 0 : a >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)a; }

static JSValue showFunction(JSContext *context, Function *function);
static int placeFrom(JSContext *context, JSValueConst value, uint8_t type, Place *to);
static JSValue valueOf(JSContext *context, Place place, uint8_t type) {
    switch (type) {
    case I32: return JS_NewInt32(context, place.i32);
    case I64: return JS_NewBigInt64(context, place.i64);
    case F32: return JS_NewFloat64(context, place.f32);
    case F64: return JS_NewFloat64(context, place.f64);
    default: return place.function ? showFunction(context, place.function) : JS_NULL;
    }
}

static int callHost(const Function *function, Place *places) {
    JSContext *context = function->context;
    const Type *type = function->type;
    JSValue few[12], *values = type->argumentCount > 12 ? malloc((size_t)type->argumentCount * sizeof *values) : few;
    Wasm *wasm = wasmOf(context);
    Place *before = wasm->top;
    int trap = TrapNone;
    if (!values) return TrapDeep;
    wasm->top = places + (type->argumentCount > type->resultCount ? type->argumentCount : type->resultCount) + 1;     // it may call again
    for (int index = 0; index < type->argumentCount; index++) values[index] = valueOf(context, places[index], type->arguments[index]);
    JSValue result = JS_Call(context, function->host, JS_UNDEFINED, type->argumentCount, (JSValueConst *)values);
    for (int index = 0; index < type->argumentCount; index++) JS_FreeValue(context, values[index]);
    if (values != few) free(values);
    if (JS_IsException(result)) { wasm->top = before; return TrapThrown; }
    if (type->resultCount == 1) { if (placeFrom(context, result, type->results[0], places) < 0) trap = TrapThrown; }
    else for (int index = 0; index < type->resultCount && !trap; index++) {
        JSValue one = JS_GetPropertyUint32(context, result, (uint32_t)index);
        if (JS_IsException(one) || placeFrom(context, one, type->results[index], &places[index]) < 0) trap = TrapThrown;
        JS_FreeValue(context, one);
    }
    JS_FreeValue(context, result);
    wasm->top = before;
    return trap;
}

// Scripts' ArrayBuffer of it ends, as it is another one after it has grown.
static void endBuffer(JSContext *context, Memory *memory) {
    Wasm *wasm = wasmOf(context);
    size_t length = 0;
    if (JS_IsUndefined(memory->buffer)) { free(memory->bytes); return; }
    if (memory->size && !JS_GetArrayBuffer(context, &length, memory->buffer)) { // it was transferred to another one, which still looks there
        JS_FreeValue(context, JS_GetException(context));
        wasm->givenAway = realloc(wasm->givenAway, (size_t)(wasm->givenCount + 1) * sizeof *wasm->givenAway);
        if (wasm->givenAway) wasm->givenAway[wasm->givenCount++] = memory->bytes;
        return;
    }
    JS_DetachArrayBuffer(context, memory->buffer);
    free(memory->bytes);
}

static int64_t growMemory(JSContext *context, Memory *memory, uint32_t more) { // how many pages there were; -1: it cannot be larger
    uint32_t before = memory->pages, most = memory->most < PAGES_MOST ? memory->most : PAGES_MOST;
    if (more > most || before > most - more) return -1;
    if (more) {
        size_t size = (size_t)(before + more) * PAGE;
        uint8_t *grown = calloc(1, size);       // of which nothing is there until it is used
        if (!grown) return -1;
        if (memory->size) memcpy(grown, memory->bytes, memory->size);
        endBuffer(context, memory);
        memory->bytes = grown;
        memory->size = size;
        memory->pages = before + more;
    } else if (!JS_IsUndefined(memory->buffer)) JS_DetachArrayBuffer(context, memory->buffer);
    JS_FreeValue(context, memory->buffer);
    memory->buffer = JS_UNDEFINED;
    return before;
}

static int64_t growTable(Table *table, uint32_t more, Function *with) {
    uint32_t most = table->most < TABLE_MOST ? table->most : TABLE_MOST, before = table->count;
    if (more > most || before > most - more) return -1;
    Function **grown = realloc(table->list, ((size_t)before + more + 1) * sizeof *grown);
    if (!grown) return -1;
    for (uint32_t index = before; index < before + more; index++) grown[index] = with;
    table->list = grown;
    table->count = before + more;
    return before;
}

static Function *functionFor(const Instance *instance, const Constant *constant) { return constant->op == 0xD2 ? instance->functions[constant->index] : constant->op == 0x23 ? instance->globals[constant->index]->value.function : NULL; }

static int initTable(const Instance *instance, uint32_t table, uint32_t elements, uint32_t to, uint32_t from, uint32_t count) {
    const Elements *one = &instance->module->elements[elements];
    Table *into = instance->tables[table];
    uint32_t have = instance->isDropped[elements] ? 0 : one->count;
    if ((uint64_t)from + count > have || (uint64_t)to + count > into->count) return TrapTable;
    for (uint32_t index = 0; index < count; index++) into->list[to + index] = functionFor(instance, &one->list[from + index]);
    return TrapNone;
}
static int initMemory(const Instance *instance, uint32_t data, uint32_t to, uint32_t from, uint32_t count) {
    const Data *one = &instance->module->data[data];
    uint32_t have = instance->isDropped[instance->module->elementCount + data] ? 0 : one->length;
    if ((uint64_t)from + count > have || (uint64_t)to + count > instance->memory->size) return TrapMemory;
    if (count) memcpy(instance->memory->bytes + to, one->bytes + from, count);
    return TrapNone;
}

// Steps that are not run often, for the interpreter and for machine code.
static int seldom(const Function *function, const Step *s, Place *p) {
    const Instance *instance = function->instance;
    Memory *memory = instance->memory;
    Table *table = s->op >= OpTableGet && s->op <= OpTableCopy ? instance->tables[s->offset] : NULL;
    uint32_t to = p[s->to].u32, a = p[s->a].u32, count = p[s->b].u32;
    switch (s->op) {
    case OpMemorySize: p[s->to].u32 = memory->pages; break;
    case OpMemoryGrow: p[s->to].i32 = (int32_t)growMemory(function->context, memory, a); break;
    case OpMemoryCopy: if ((uint64_t)to + count > memory->size || (uint64_t)a + count > memory->size) return TrapMemory; if (count) memmove(memory->bytes + to, memory->bytes + a, count); break;
    case OpMemoryFill: if ((uint64_t)to + count > memory->size) return TrapMemory; if (count) memset(memory->bytes + to, (int)a, count); break;
    case OpMemoryInit: return initMemory(instance, s->offset, to, a, count);
    case OpDataDrop: instance->isDropped[instance->module->elementCount + s->offset] = 1; break;
    case OpElementDrop: instance->isDropped[s->offset] = 1; break;
    case OpTableGet: if (a >= table->count) return TrapTable; p[s->to].function = table->list[a]; break;
    case OpTableSet: if (a >= table->count) return TrapTable; table->list[a] = p[s->b].function; break;
    case OpTableSize: p[s->to].u32 = table->count; break;
    case OpTableGrow: p[s->to].i32 = (int32_t)growTable(table, count, p[s->a].function); break;
    case OpTableFill: if ((uint64_t)to + count > table->count) return TrapTable; for (uint32_t index = 0; index < count; index++) table->list[to + index] = p[s->a].function; break;
    case OpTableCopy: { const Table *from = instance->tables[s->extra]; if ((uint64_t)to + count > table->count || (uint64_t)a + count > from->count) return TrapTable; if (count) memmove(table->list + to, from->list + a, count * sizeof *table->list); break; }
    case OpTableInit: return initTable(instance, s->extra, s->offset, to, a, count);
    case OpFunctionOf: p[s->to].function = instance->functions[s->offset]; break;
    default: break;
    }
    return TrapNone;
}

#ifdef __aarch64__
#include "WasmCode.h"
#endif

static int run(JSContext *context, Wasm *wasm, Function *function, Place *p);
static int callFunction(JSContext *context, Wasm *wasm, Function *function, Place *places) {
    if (wasm->depth >= DEPTH_MOST) return TrapDeep;
    wasm->depth++;
#ifdef __aarch64__
    if (function->body && !function->made && ++function->heat >= WASM_HOT) makeCode(wasm, function);
    int trap = !function->body ? callHost(function, places) : function->made ? enterCode(function->made->bytes, places, wasm->stack + STACK_PLACES) : run(context, wasm, function, places);
#else
    int trap = function->body ? run(context, wasm, function, places) : callHost(function, places);
#endif
    wasm->depth--;
    return trap;
}

// The arguments are at p, and there the results will be. Labels are clang's and gcc's: each step goes straight to the next.
static int run(JSContext *context, Wasm *wasm, Function *function, Place *p) {
    static const void *const labels[] = {
#define X(code, name, ...) &&Do##name, &&Do##name##K,
        BINARIES(X)
#undef X
#define X(code, name, ...) &&Do##name,
        COMPARES(X)
#undef X
#define X(code, name, ...) &&Do##name##K,
        COMPARES(X)
#undef X
#define X(code, name, ...) &&DoJump##name,
        COMPARES(X)
#undef X
#define X(code, name, ...) &&DoJump##name##K,
        COMPARES(X)
#undef X
#define X(code, name, ...) &&Do##name,
        UNARIES(X) LOADS(X) STORES(X)
#undef X
#define X(name) &&Do##name,
        OTHERS(X)
#undef X
    };
    const Body *body = function->body;
    const Instance *instance = function->instance;
    const Step *steps = body->steps, *s = steps;
    int ticks = TICKS, trap = TrapNone;
    if (p + body->frame > wasm->stack + STACK_PLACES) return TrapDeep;
    memset(p + function->type->argumentCount, 0, (size_t)(body->placeCount - function->type->argumentCount) * sizeof *p);
    uint8_t *memory = instance->memory ? instance->memory->bytes : NULL;
    uint64_t size = instance->memory ? instance->memory->size : 0;
    #define GO goto *labels[s->op]
    #define NEXT do { s++; GO; } while (0)
    #define FAIL(which) do { trap = (which); goto end; } while (0)
    #define NEEDS(what, which) ({ if (!(what)) FAIL(which); (void)0; })
    #define WITHIN(a, range) ({ if (!(range)) FAIL(TrapWhole); (void)0; })
    #define SEE_MEMORY do { if (instance->memory) { memory = instance->memory->bytes; size = instance->memory->size; } } while (0)
    GO;
#define X(code, name, takes, from, makes, to_, how) \
    Do##name: { __typeof__(p->from) a = p[s->a].from, b = p[s->b].from; p[s->to].to_ = how; NEXT; } \
    Do##name##K: { __typeof__(p->from) a = p[s->a].from, b = s->k.from; p[s->to].to_ = how; NEXT; }
    BINARIES(X)
#undef X
#define X(code, name, from, how) \
    Do##name: { __typeof__(p->from) a = p[s->a].from, b = p[s->b].from; p[s->to].u32 = how; NEXT; } \
    Do##name##K: { __typeof__(p->from) a = p[s->a].from, b = s->k.from; p[s->to].u32 = how; NEXT; } \
    DoJump##name: { __typeof__(p->from) a = p[s->a].from, b = p[s->b].from; if (how) { s = steps + s->target; GO; } NEXT; } \
    DoJump##name##K: { __typeof__(p->from) a = p[s->a].from, b = (__typeof__(p->from))s->small; if (how) { s = steps + s->target; GO; } NEXT; }
    COMPARES(X)
#undef X
#define X(code, name, takes, from, makes, to_, how) Do##name: { __typeof__(p->from) a = p[s->a].from; p[s->to].to_ = how; NEXT; }
    UNARIES(X)
#undef X
#define X(code, name, type, member, stored) Do##name: { uint64_t place = (uint64_t)p[s->a].u32 + s->offset; stored value; if (place + sizeof value > size) FAIL(TrapMemory); memcpy(&value, memory + place, sizeof value); p[s->to].member = value; NEXT; }
    LOADS(X)
#undef X
#define X(code, name, type, member, stored) Do##name: { uint64_t place = (uint64_t)p[s->a].u32 + s->offset; stored value = (stored)p[s->b].member; if (place + sizeof value > size) FAIL(TrapMemory); memcpy(memory + place, &value, sizeof value); NEXT; }
    STORES(X)
#undef X
    DoUnreachable: FAIL(TrapUnreachable);
    DoMove: p[s->to] = p[s->a]; NEXT;
    DoNumber: p[s->to] = s->k; NEXT;
    DoChoose: p[s->to] = p[s->k.u32].u32 ? p[s->a] : p[s->b]; NEXT;
    DoJump: s = steps + s->target; GO;
    DoJumpIf: if (p[s->a].u32) { s = steps + s->target; GO; } NEXT;
    DoJumpIfNot: if (!p[s->a].u32) { s = steps + s->target; GO; } NEXT;
    DoJumpTable: { uint32_t which = p[s->a].u32; s += 1 + (which < s->offset ? which : s->offset); GO; }
    DoTick:
#ifdef __aarch64__
        if (!function->made && ++function->heat >= WASM_HOT) makeCode(wasm, function);
        if (function->made) { trap = enterLoop(function, (int)(s - steps), p, wasm->stack + STACK_PLACES); goto end; }
#endif
        if (--ticks < 0) { ticks = TICKS; if (mustStopScripts(context)) FAIL(TrapTime); }
        NEXT;
    DoReturn: for (int index = 0; index < s->b; index++) p[index] = p[s->a + index]; goto end;
    DoReturnOne: p[0] = p[s->a]; goto end;
    DoCall: if ((trap = callFunction(context, wasm, instance->functions[s->offset], p + s->to))) goto end; SEE_MEMORY; NEXT;
    DoCallIn: {
        const Table *table = instance->tables[s->extra];
        uint32_t index = p[s->a].u32;
        if (index >= table->count) FAIL(TrapTable);
        Function *aim = table->list[index];
        if (!aim) FAIL(TrapNull);
        if (aim->type != instance->module->types[s->offset]) FAIL(TrapOther);
        if ((trap = callFunction(context, wasm, aim, p + s->to))) goto end;
        SEE_MEMORY;
        NEXT;
    }
    DoGetGlobal: p[s->to] = instance->globals[s->offset]->value; NEXT;
    DoSetGlobal: instance->globals[s->offset]->value = p[s->a]; NEXT;
    DoMemorySize: DoMemoryGrow: DoMemoryCopy: DoMemoryFill: DoMemoryInit: DoDataDrop: DoElementDrop: DoTableGet: DoTableSet: DoTableSize: DoTableGrow: DoTableFill: DoTableCopy: DoTableInit: DoFunctionOf:
        if ((trap = seldom(function, s, p))) goto end;
        SEE_MEMORY;
        NEXT;
    DoIsNull: p[s->to].u32 = p[s->a].function == NULL; NEXT;
end:
    return trap;
}

// MARK: - What scripts have of it

static Thing *addThing(Wasm *wasm, Thing *thing, enum ThingKind kind) {
    thing->kind = kind;
    thing->object = JS_UNDEFINED;
    thing->next = wasm->things;
    return wasm->things = thing;
}
static JSValue objectOf(JSContext *context, Thing *thing) {
    if (JS_IsUndefined(thing->object)) {
        thing->object = JS_NewObjectProtoClass(context, JS_NULL, wasmOf(context)->thingClass);
        if (JS_IsException(thing->object)) { thing->object = JS_UNDEFINED; return JS_EXCEPTION; }
        JS_SetOpaque(thing->object, thing);
    }
    return JS_DupValue(context, thing->object);
}
static void *thingOf(JSContext *context, JSValueConst value, enum ThingKind kind) { // NULL: an exception
    Thing *thing = JS_GetOpaque(value, wasmOf(context)->thingClass);
    if (thing && thing->kind == kind) return thing;
    JS_ThrowTypeError(context, "That is not what WebAssembly wants here");
    return NULL;
}

static JSValue trapped(JSContext *context, int trap) { return trap == TrapThrown ? JS_EXCEPTION : throwKind(context, trap == TrapDeep ? "RangeError" : "RuntimeError", trapTexts[trap]); }

static JSValue callShown(JSContext *context, JSValueConst this, int count, JSValueConst *values, int magic, JSValueConst *data) {
    Wasm *wasm = wasmOf(context);
    Function *function = thingOf(context, data[0], ThingFunction);
    if (!function) return JS_EXCEPTION;
    if (!wasm->stack && !(wasm->stack = calloc(STACK_PLACES, sizeof *wasm->stack))) return JS_ThrowOutOfMemory(context);
    if (!wasm->depth) wasm->top = wasm->stack;
    const Type *type = function->type;
    int need = (type->argumentCount > type->resultCount ? type->argumentCount : type->resultCount) + 1;
    Place *places = wasm->top;
    if (places + need > wasm->stack + STACK_PLACES) return trapped(context, TrapDeep);
    wasm->top = places + need;      // finding out what a value is as a number may call others
    for (int index = 0; index < type->argumentCount; index++) if (placeFrom(context, index < count ? values[index] : JS_UNDEFINED, type->arguments[index], &places[index]) < 0) { wasm->top = places; return JS_EXCEPTION; }
    int trap = callFunction(context, wasm, function, places);
    wasm->top = places;
    if (trap) return trapped(context, trap);
    if (!type->resultCount) return JS_UNDEFINED;
    if (type->resultCount == 1) return valueOf(context, places[0], type->results[0]);
    JSValue list = JS_NewArray(context);
    for (int index = 0; index < type->resultCount; index++) JS_SetPropertyUint32(context, list, (uint32_t)index, valueOf(context, places[index], type->results[index]));
    return list;
}

static JSValue showFunction(JSContext *context, Function *function) {
    if (JS_IsUndefined(function->shown)) {
        JSValue own = objectOf(context, &function->thing), shown = JS_NewCFunctionData(context, callShown, function->type->argumentCount, 0, 1, (JSValueConst *)&own);
        JS_FreeValue(context, own);
        if (JS_IsException(shown)) return shown;
        function->shown = shown;
    }
    return JS_DupValue(context, function->shown);
}
static Function *shownFunction(JSContext *context, JSValueConst value) { // NULL: it is not one of those
    if (!JS_IsObject(value)) return NULL;
    for (Thing *thing = wasmOf(context)->things; thing; thing = thing->next) if (thing->kind == ThingFunction && JS_IsObject(((Function *)thing)->shown) && JS_VALUE_GET_PTR(((Function *)thing)->shown) == JS_VALUE_GET_PTR(value)) return (Function *)thing;
    return NULL;
}

static int placeFrom(JSContext *context, JSValueConst value, uint8_t type, Place *to) {
    double number;
    to->u64 = 0;
    switch (type) {
    case I32: return JS_ToInt32(context, &to->i32, value);
    case I64: return JS_ToBigInt64(context, &to->i64, value);
    case F32: if (JS_ToFloat64(context, &number, value)) return -1; to->f32 = (float)number; return 0;
    case F64: return JS_ToFloat64(context, &to->f64, value);
    default:
        if (JS_IsNull(value) || JS_IsUndefined(value)) return 0;
        to->function = shownFunction(context, value);
        if (!to->function) JS_ThrowTypeError(context, "That is not a function of WebAssembly");
        return to->function ? 0 : -1;
    }
}

static const char *const kindNames[] = { "function", "table", "memory", "global" };
static uint8_t typeNamed(const char *name) { return isSameWord(name, "i32") ? I32 : isSameWord(name, "i64") ? I64 : isSameWord(name, "f32") ? F32 : isSameWord(name, "f64") ? F64 : isSameWord(name, "anyfunc") || isSameWord(name, "funcref") ? FunctionReference : 0; }

// What it is, and lists of what it wants and gives: names, and what kind of thing.
static JSValue compile(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    size_t length;
    const uint8_t *bytes = count ? bytesOfValue(context, values[0], &length) : NULL;
    const char *problem = NULL;
    if (!bytes) return JS_ThrowTypeError(context, "WebAssembly wants bytes");
    Wasm *wasm = wasmOf(context);
    Module *module = readModule(wasm, bytes, length, &problem);
    if (!module) return throwKind(context, "CompileError", problem);
    addThing(wasm, &module->thing, ThingModule);
    JSValue all = JS_NewArray(context), imports = JS_NewArray(context), exports = JS_NewArray(context);
    for (uint32_t index = 0; index < module->importCount; index++) {
        JSValue one = JS_NewArray(context);
        const Import *import = &module->imports[index];
        JS_SetPropertyUint32(context, one, 0, JS_NewString(context, import->module)); JS_SetPropertyUint32(context, one, 1, JS_NewString(context, import->name)); JS_SetPropertyUint32(context, one, 2, JS_NewString(context, kindNames[import->kind]));
        JS_SetPropertyUint32(context, imports, index, one);
    }
    for (uint32_t index = 0; index < module->exportCount; index++) {
        JSValue one = JS_NewArray(context);
        JS_SetPropertyUint32(context, one, 0, JS_NewString(context, module->exports[index].name)); JS_SetPropertyUint32(context, one, 1, JS_NewString(context, kindNames[module->exports[index].kind]));
        JS_SetPropertyUint32(context, exports, index, one);
    }
    JS_SetPropertyUint32(context, all, 0, objectOf(context, &module->thing)); JS_SetPropertyUint32(context, all, 1, imports); JS_SetPropertyUint32(context, all, 2, exports);
    return all;
}

static Memory *makeMemory(JSContext *context, uint32_t least, uint32_t most) {
    Wasm *wasm = wasmOf(context);
    Memory *memory = takeFromPool(&wasm->pool, sizeof *memory);
    addThing(wasm, &memory->thing, ThingMemory);
    memory->buffer = JS_UNDEFINED;
    memory->most = most;
    if (growMemory(context, memory, least) >= 0) return memory;
    throwKind(context, "RangeError", "There is no room for a memory of that size");
    return NULL;
}
static Table *makeTable(JSContext *context, uint32_t least, uint32_t most, Function *with) {
    Wasm *wasm = wasmOf(context);
    Table *table = takeFromPool(&wasm->pool, sizeof *table);
    addThing(wasm, &table->thing, ThingTable);
    table->most = most;
    if (growTable(table, least, with) >= 0) return table;
    throwKind(context, "RangeError", "There is no room for a table of that size");
    return NULL;
}
static Function *makeFunction(Wasm *wasm, const Type *type) {
    Function *function = takeFromPool(&wasm->pool, sizeof *function);
    addThing(wasm, &function->thing, ThingFunction);
    function->type = type;
    function->host = function->shown = JS_UNDEFINED;
#ifdef __aarch64__
    function->direct = machine()->slowly;
#endif
    return function;
}

static Place firstValue(const Instance *instance, const Constant *constant) {
    if (constant->op == 0x23) return instance->globals[constant->index]->value;
    if (constant->op == 0xD2) return (Place){ .function = instance->functions[constant->index] };
    return constant->value;
}

// module, and what it wants in that order; gives what it gives in that order: functions as scripts call them, or what stands for the other things
static JSValue instantiate(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Wasm *wasm = wasmOf(context);
    const Module *module = thingOf(context, count ? values[0] : JS_UNDEFINED, ThingModule);
    if (!module) return JS_EXCEPTION;
    Instance *instance = takeFromPool(&wasm->pool, sizeof *instance);
    instance->module = module;
    instance->functions = takeFromPool(&wasm->pool, ((size_t)module->functionCount + 1) * sizeof *instance->functions);
    instance->tables = takeFromPool(&wasm->pool, ((size_t)module->tableCount + 1) * sizeof *instance->tables);
    instance->globals = takeFromPool(&wasm->pool, ((size_t)module->globalCount + 1) * sizeof *instance->globals);
    instance->isDropped = takeFromPool(&wasm->pool, (size_t)module->elementCount + module->dataCount + 1);
    uint32_t functions = 0, tables = 0, globals = 0;
    for (uint32_t index = 0; index < module->importCount; index++) {
        const Import *import = &module->imports[index];
        JSValue value = JS_GetPropertyUint32(context, values[1], index);
        const char *problem = NULL;
        switch (import->kind) {
        case 0: {
            const Type *type = module->types[import->index];
            Function *function = shownFunction(context, value);
            if (!JS_IsFunction(context, value)) { problem = "a function is missing"; break; }
            if (function && function->type != type) { problem = "a function is of another type"; break; }
            if (!function) { function = makeFunction(wasm, type); function->context = context; function->host = JS_DupValue(context, value); }
            instance->functions[functions++] = function;
            break;
        }
        case 1: { Table *table = thingOf(context, value, ThingTable); if (!table) problem = "a table is missing"; else if (table->count < import->least || (import->most != UINT32_MAX && table->most > import->most)) problem = "a table has another size"; instance->tables[tables++] = table; break; }
        case 2: { Memory *memory = thingOf(context, value, ThingMemory); if (!memory) problem = "a memory is missing"; else if (memory->pages < import->least || (import->most != UINT32_MAX && memory->most > import->most)) problem = "a memory has another size"; instance->memory = memory; break; }
        default: {
            Global *global = JS_IsObject(value) ? thingOf(context, value, ThingGlobal) : NULL;
            if (JS_IsObject(value) ? !global || global->type != import->type || global->isVariable != import->isVariable : import->isVariable || (import->type == I64 ? !JS_IsBigInt(value) : !JS_IsNumber(value))) { problem = "a global is missing or of another type"; break; }
            if (!global) {
                global = takeFromPool(&wasm->pool, sizeof *global);
                addThing(wasm, &global->thing, ThingGlobal);
                global->type = import->type;
                if (placeFrom(context, value, import->type, &global->value) < 0) problem = "a global is of another type";
            }
            instance->globals[globals++] = global;
        }
        }
        JS_FreeValue(context, value);
        if (!problem) continue;
        if (JS_HasException(context)) JS_FreeValue(context, JS_GetException(context));
        char text[400];
        snprintf(text, sizeof text, "%.150s.%.150s: %s", import->module, import->name, problem);
        return throwKind(context, "LinkError", text);
    }
    for (; functions < module->functionCount; functions++) {
        Function *function = instance->functions[functions] = makeFunction(wasm, module->functions[functions]);
        function->instance = instance;
        function->body = &module->bodies[functions - module->outerFunctions];
        function->context = context;
    }
    for (; tables < module->tableCount; tables++) if (!(instance->tables[tables] = makeTable(context, module->tables[tables].least, module->tables[tables].most, NULL))) return JS_EXCEPTION;
    if (!instance->memory && module->memoryCount && !(instance->memory = makeMemory(context, module->memory.least, module->memory.most))) return JS_EXCEPTION;
    for (; globals < module->globalCount; globals++) {
        Global *global = instance->globals[globals] = takeFromPool(&wasm->pool, sizeof *global);
        addThing(wasm, &global->thing, ThingGlobal);
        global->type = module->globals[globals].type;
        global->isVariable = module->globals[globals].isVariable;
        global->value = firstValue(instance, &module->globals[globals].value);
    }
    int trap = TrapNone;
    for (uint32_t index = 0; index < module->elementCount && !trap; index++) {
        const Elements *one = &module->elements[index];
        if (one->mode == 0) trap = initTable(instance, one->table, index, firstValue(instance, &one->offset).u32, 0, one->count);
        if (one->mode != 1) instance->isDropped[index] = 1;
    }
    for (uint32_t index = 0; index < module->dataCount && !trap; index++) if (!module->data[index].mode) { trap = initMemory(instance, index, firstValue(instance, &module->data[index].offset).u32, 0, module->data[index].length); instance->isDropped[module->elementCount + index] = 1; }
    if (trap) return trapped(context, trap);
    if (module->start >= 0) {
        JSValue start = showFunction(context, instance->functions[module->start]), result = JS_Call(context, start, JS_UNDEFINED, 0, NULL);
        JS_FreeValue(context, start);
        if (JS_IsException(result)) return result;
        JS_FreeValue(context, result);
    }
    JSValue all = JS_NewArray(context);
    for (uint32_t index = 0; index < module->exportCount; index++) {
        const Export *export = &module->exports[index];
        JS_SetPropertyUint32(context, all, index, export->kind == 0 ? showFunction(context, instance->functions[export->index]) : objectOf(context, export->kind == 1 ? &instance->tables[export->index]->thing : export->kind == 2 ? &instance->memory->thing : &instance->globals[export->index]->thing));
    }
    return all;
}

static uint32_t sizeAt(JSContext *context, int count, JSValueConst *values, int index, uint32_t usual) { double value; return index >= count || JS_IsUndefined(values[index]) || JS_ToFloat64(context, &value, values[index]) || !(value >= 0) ? usual : value >= 4294967295.0 ? UINT32_MAX : (uint32_t)value; }

static JSValue newMemory(JSContext *context, JSValueConst this, int count, JSValueConst *values) { Memory *memory = makeMemory(context, sizeAt(context, count, values, 0, 0), sizeAt(context, count, values, 1, UINT32_MAX)); return memory ? objectOf(context, &memory->thing) : JS_EXCEPTION; }
static JSValue bufferOf(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    static uint8_t nothing[1];
    Memory *memory = thingOf(context, count ? values[0] : JS_UNDEFINED, ThingMemory);
    if (!memory) return JS_EXCEPTION;
    if (JS_IsUndefined(memory->buffer)) memory->buffer = JS_NewArrayBuffer(context, memory->bytes ? memory->bytes : nothing, memory->size, 0, NULL, NULL, 0);
    return JS_DupValue(context, memory->buffer);
}
static JSValue grow(JSContext *context, JSValueConst this, int count, JSValueConst *values) { // of a memory or a table
    Thing *thing = count ? JS_GetOpaque(values[0], wasmOf(context)->thingClass) : NULL;
    uint32_t more = sizeAt(context, count, values, 1, 0);
    Place with = { 0 };
    int64_t before = -1;
    if (thing && thing->kind == ThingMemory) before = growMemory(context, (Memory *)thing, more);
    else if (thing && thing->kind == ThingTable) { if (count > 2 && placeFrom(context, values[2], FunctionReference, &with) < 0) return JS_EXCEPTION; before = growTable((Table *)thing, more, with.function); }
    return before < 0 ? throwKind(context, "RangeError", "It cannot be as large as that") : JS_NewInt64(context, before);
}
static JSValue newTable(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Place with = { 0 };
    if (count > 2 && placeFrom(context, values[2], FunctionReference, &with) < 0) return JS_EXCEPTION;
    Table *table = makeTable(context, sizeAt(context, count, values, 0, 0), sizeAt(context, count, values, 1, UINT32_MAX), with.function);
    return table ? objectOf(context, &table->thing) : JS_EXCEPTION;
}
static JSValue tableLength(JSContext *context, JSValueConst this, int count, JSValueConst *values) { Table *table = thingOf(context, count ? values[0] : JS_UNDEFINED, ThingTable); return table ? JS_NewUint32(context, table->count) : JS_EXCEPTION; }
static JSValue tableItem(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isSet) {
    Table *table = thingOf(context, count ? values[0] : JS_UNDEFINED, ThingTable);
    uint32_t index = sizeAt(context, count, values, 1, UINT32_MAX);
    Place item = { 0 };
    if (!table) return JS_EXCEPTION;
    if (index >= table->count) return throwKind(context, "RangeError", "The table is not as long as that");
    if (!isSet) return valueOf(context, (Place){ .function = table->list[index] }, FunctionReference);
    if (count > 2 && placeFrom(context, values[2], FunctionReference, &item) < 0) return JS_EXCEPTION;
    table->list[index] = item.function;
    return JS_UNDEFINED;
}
static JSValue newGlobal(JSContext *context, JSValueConst this, int count, JSValueConst *values) { // its type, whether it may change, its value
    Wasm *wasm = wasmOf(context);
    const char *name = count ? JS_ToCString(context, values[0]) : NULL;
    uint8_t type = name ? typeNamed(name) : 0;
    JS_FreeCString(context, name);
    if (!type) return JS_ThrowTypeError(context, "A global of that type is not known here");
    Global *global = takeFromPool(&wasm->pool, sizeof *global);
    addThing(wasm, &global->thing, ThingGlobal);
    global->type = type;
    global->isVariable = count > 1 && JS_ToBool(context, values[1]) > 0;
    if (count > 2 && !JS_IsUndefined(values[2]) && placeFrom(context, values[2], type, &global->value) < 0) return JS_EXCEPTION;
    return objectOf(context, &global->thing);
}
static JSValue globalValue(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isSet) {
    Global *global = thingOf(context, count ? values[0] : JS_UNDEFINED, ThingGlobal);
    if (!global) return JS_EXCEPTION;
    if (!isSet) return valueOf(context, global->value, global->type);
    if (!global->isVariable) return JS_ThrowTypeError(context, "This global may not change");
    Place value;
    if (placeFrom(context, count > 1 ? values[1] : JS_UNDEFINED, global->type, &value) < 0) return JS_EXCEPTION;
    global->value = value;
    return JS_UNDEFINED;
}
static JSValue setErrors(JSContext *context, JSValueConst this, int count, JSValueConst *values) { Wasm *wasm = wasmOf(context); JS_FreeValue(context, wasm->makeError); wasm->makeError = count ? JS_DupValue(context, values[0]) : JS_UNDEFINED; return JS_UNDEFINED; }

static const JSCFunctionListEntry wasmMembers[] = {
    JS_CFUNC_DEF("compile", 1, compile), JS_CFUNC_DEF("instantiate", 2, instantiate), JS_CFUNC_DEF("memory", 2, newMemory), JS_CFUNC_DEF("buffer", 1, bufferOf), JS_CFUNC_DEF("grow", 3, grow), JS_CFUNC_DEF("table", 3, newTable), JS_CFUNC_DEF("tableLength", 1, tableLength),
    JS_CFUNC_MAGIC_DEF("tableGet", 2, tableItem, 0), JS_CFUNC_MAGIC_DEF("tableSet", 3, tableItem, 1), JS_CFUNC_DEF("global", 3, newGlobal), JS_CFUNC_MAGIC_DEF("globalGet", 1, globalValue, 0), JS_CFUNC_MAGIC_DEF("globalSet", 2, globalValue, 1), JS_CFUNC_DEF("setErrors", 1, setErrors)
};

void addWasm(JSContext *context, JSValue native) {
    Wasm *wasm = *wasmPlace(context) = calloc(1, sizeof *wasm);
    if (!wasm) return;
    wasm->makeError = JS_UNDEFINED;
    JS_NewClassID(JS_GetRuntime(context), &wasm->thingClass);
    JS_NewClass(JS_GetRuntime(context), wasm->thingClass, &(JSClassDef){ .class_name = "WebAssembly" });
    JSValue members = JS_NewObject(context);
    JS_SetPropertyFunctionList(context, members, wasmMembers, sizeof wasmMembers / sizeof *wasmMembers);
    JS_SetPropertyStr(context, native, "wasm", members);
}

void endWasm(JSContext *context) { // before the context; what it has in memory is given up by freeWasm, after it
    Wasm *wasm = wasmOf(context);
    if (!wasm) return;
    for (Thing *thing = wasm->things; thing; thing = thing->next) {
        JS_FreeValue(context, thing->object);
        if (thing->kind == ThingFunction) { JS_FreeValue(context, ((Function *)thing)->host); JS_FreeValue(context, ((Function *)thing)->shown); }
        if (thing->kind == ThingMemory) JS_FreeValue(context, ((Memory *)thing)->buffer);
    }
    JS_FreeValue(context, wasm->makeError);
}
void freeWasm(Wasm *wasm) {
    if (!wasm) return;
    for (Thing *thing = wasm->things; thing; thing = thing->next) if (thing->kind == ThingMemory) free(((Memory *)thing)->bytes); else if (thing->kind == ThingTable) free(((Table *)thing)->list);
    for (int index = 0; index < wasm->givenCount; index++) free(wasm->givenAway[index]);
    free(wasm->givenAway);
    free(wasm->stack);
#ifdef __aarch64__
    for (WasmCode *code = wasm->code, *next; code; code = next) { next = code->next; freeCode(code); }
#endif
    emptyPool(&wasm->pool);
    free(wasm);
}

#else

void addWasm(JSContext *context, JSValue native) { (void)context; (void)native; }
void endWasm(JSContext *context) { (void)context; }
void freeWasm(struct Wasm *wasm) { (void)wasm; }

#endif
