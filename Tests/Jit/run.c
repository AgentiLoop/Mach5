// Runs a file of JavaScript on this Mac with X51's QuickJS: as it is, or with the JIT (Tests/jit.sh).
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "quickjs.h"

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

int main(int count, char **arguments) {
    FILE *file = count == 2 ? fopen(arguments[1], "r") : NULL;
    if (!file) return 2;
    fseek(file, 0, SEEK_END);
    size_t length = (size_t)ftell(file);
    rewind(file);
    char *text = malloc(length + 1);
    length = fread(text, 1, length, file);
    text[length] = 0;
    JSRuntime *runtime = JS_NewRuntime();
    if (getenv("MEGABYTES")) JS_SetMemoryLimit(runtime, (size_t)atoi(getenv("MEGABYTES")) << 20);      // as a page has it
    JSContext *context = JS_NewContext(runtime), *next;
    JSValue global = JS_GetGlobalObject(context), console = JS_NewObject(context);
    JS_SetPropertyStr(context, console, "log", JS_NewCFunction(context, show, "log", 1));
    JS_SetPropertyStr(context, global, "console", console);
    JS_SetPropertyStr(context, global, "now", JS_NewCFunction(context, now, "now", 0));
    JS_FreeValue(context, global);
    JSValue result = JS_Eval(context, text, length, "script.js", JS_EVAL_TYPE_GLOBAL);
    int isWrong = JS_IsException(result);
    if (isWrong) { JSValue error = JS_GetException(context); show(context, JS_UNDEFINED, 1, (JSValueConst *)&error); JS_FreeValue(context, error); }
    JS_FreeValue(context, result);
    while (JS_ExecutePendingJob(runtime, &next) > 0) {}
    // What a page's clock does: `clock`, if the script has made one, is called with no function below it, until it says that it is done.
    JSValue all = JS_GetGlobalObject(context), clock = JS_GetPropertyStr(context, all, "clock"), said = JS_UNDEFINED;
    for (int turn = 0; turn < 100000 && !isWrong && JS_IsFunction(context, clock) && !JS_ToBool(context, said); turn++) {
        JS_FreeValue(context, said);
        said = JS_Call(context, clock, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(said)) { JSValue error = JS_GetException(context); show(context, JS_UNDEFINED, 1, (JSValueConst *)&error); JS_FreeValue(context, error); isWrong = 1; }
        while (JS_ExecutePendingJob(runtime, &next) > 0) {}
    }
    JS_FreeValue(context, said); JS_FreeValue(context, clock); JS_FreeValue(context, all);
    // What is not given back by now is said by its number: with and without the JIT it has to be the same.
    JSMemoryUsage usage;
    JS_RunGC(runtime);
    JS_ComputeMemoryUsage(runtime, &usage);
    printf("left: %lld objects, %lld properties, %lld strings\n", (long long)usage.obj_count, (long long)usage.prop_count, (long long)usage.str_count);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    free(text);
    return isWrong;
}
