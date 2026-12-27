// Runs scripts with WebAssembly on this Mac, by X51/Web/Wasm.c and X51's QuickJS (Tests/wasm.sh).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "Script.h"

static struct Wasm *place;
struct Wasm **wasmPlace(JSContext *context) { return &place; }
int mustStopScripts(JSContext *context) { return 0; }
int isSameWord(const char *left, const char *right) { return strcasecmp(left, right) == 0; }
struct PoolPiece { struct PoolPiece *next; };
void *takeFromPool(Pool *pool, size_t byteCount) { struct PoolPiece *piece = calloc(1, 16 + byteCount); piece->next = pool->pieces; pool->pieces = piece; return (char *)piece + 16; }
char *copyToPool(Pool *pool, const char *text, size_t length) { char *copy = takeFromPool(pool, length + 1); memcpy(copy, text, length); return copy; }
void emptyPool(Pool *pool) { for (struct PoolPiece *piece = pool->pieces, *next; piece; piece = next) { next = piece->next; free(piece); } pool->pieces = NULL; }
uint8_t *bytesOfValue(JSContext *context, JSValueConst value, size_t *length) {
    uint8_t *bytes = JS_GetArrayBuffer(context, length, value);
    if (bytes) return bytes;
    JS_FreeValue(context, JS_GetException(context));
    return JS_GetUint8Array(context, length, value);
}

static JSValue show(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    for (int index = 0; index < count; index++) {
        const char *text = JS_ToCString(context, values[index]);
        if (!text) return JS_EXCEPTION;
        printf(index ? " %s" : "%s", text);
        JS_FreeCString(context, text);
    }
    putchar('\n');
    return JS_UNDEFINED;
}
static JSValue now(JSContext *context, JSValueConst this, int count, JSValueConst *values) { return JS_NewFloat64(context, (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6); }
static char *contents(const char *path, size_t *length) {
    FILE *file = fopen(path, "r");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    *length = (size_t)ftell(file);
    rewind(file);
    char *bytes = malloc(*length + 1);
    *length = fread(bytes, 1, *length, file);
    bytes[*length] = 0;
    fclose(file);
    return bytes;
}
static JSValue readFile(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    size_t length = 0;
    const char *path = JS_ToCString(context, values[0]);
    char *bytes = path ? contents(path, &length) : NULL;
    JSValue result = bytes ? JS_NewArrayBufferCopy(context, (uint8_t *)bytes, length) : JS_ThrowTypeError(context, "no file %s", path);
    free(bytes);
    JS_FreeCString(context, path);
    return result;
}
static JSValue readText(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    size_t length = 0;
    const char *path = JS_ToCString(context, values[0]);
    char *bytes = path ? contents(path, &length) : NULL;
    JSValue result = bytes ? JS_NewStringLen(context, bytes, length) : JS_ThrowTypeError(context, "no file %s", path);
    free(bytes);
    JS_FreeCString(context, path);
    return result;
}

static int complain(JSContext *context) {
    JSValue error = JS_GetException(context), trace = JS_GetPropertyStr(context, error, "stack");
    show(context, JS_UNDEFINED, 1, (JSValueConst *)&error);
    show(context, JS_UNDEFINED, 1, (JSValueConst *)&trace);
    JS_FreeValue(context, trace);
    JS_FreeValue(context, error);
    return 1;
}

// The page's part (from Page.js), a script, and what the script finds in `given`.
int main(int count, char **arguments) {
    if (count < 3) return 2;
    JSRuntime *runtime = JS_NewRuntime();
    JS_SetMaxStackSize(runtime, 4 << 20);
    JSContext *context = JS_NewContext(runtime), *next;
    JSValue global = JS_GetGlobalObject(context), native = JS_NewObject(context), console = JS_NewObject(context), given = JS_NewArray(context);
    addWasm(context, native);
    for (int index = 3; index < count; index++) JS_SetPropertyUint32(context, given, (uint32_t)(index - 3), JS_NewString(context, arguments[index]));
    for (int index = 0; index < 4; index++) JS_SetPropertyStr(context, console, (const char *[]){ "log", "warn", "error", "info" }[index], JS_NewCFunction(context, show, "log", 1));
    JS_SetPropertyStr(context, global, "native", native);
    JS_SetPropertyStr(context, global, "console", console);
    JS_SetPropertyStr(context, global, "given", given);
    JS_SetPropertyStr(context, global, "now", JS_NewCFunction(context, now, "now", 0));
    JS_SetPropertyStr(context, global, "readFile", JS_NewCFunction(context, readFile, "readFile", 1));
    JS_SetPropertyStr(context, global, "readText", JS_NewCFunction(context, readText, "readText", 1));
    JS_FreeValue(context, global);
    int isWrong = 0;
    for (int index = 1; index < 3 && !isWrong; index++) {
        size_t length;
        char *text = contents(arguments[index], &length);
        if (!text) return 2;
        JSValue result = JS_Eval(context, text, length, arguments[index], JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(result)) isWrong = complain(context);
        JS_FreeValue(context, result);
        free(text);
        for (int status; (status = JS_ExecutePendingJob(runtime, &next));) if (status < 0) isWrong = complain(next);
    }
    endWasm(context);
    JS_FreeContext(context);
    freeWasm(place);
    JS_FreeRuntime(runtime);
    return isWrong;
}
