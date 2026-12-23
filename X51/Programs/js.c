// js: runs JavaScript, with QuickJS (X51/Web/QuickJS).
//
//   js                    reads lines from the keyboard and prints what they come to
//   js FILE [ARGUMENT..]  runs a file; one that ends in .mjs is a module
//   js -e TEXT            runs the text and prints what it comes to
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "X51.h"
#include "../Web/Machine.h"

typedef struct Timer { struct Timer *next; JSValue function; uint32_t moment, pause; int number, isRepeated; } Timer;
static Timer *timers;

static char *contentsOf(const char *path, size_t *length) {
    FILE *file = fopen(path, "r");
    char *text = NULL;
    size_t capacity = 0;
    *length = 0;
    if (!file) return NULL;
    for (size_t count = 1; count; *length += count) {
        if (*length + 4097 > capacity) { char *grown = realloc(text, capacity = capacity * 2 + 8192); if (!grown) break; text = grown; }
        count = fread(text + *length, 1, 4096, file);
    }
    fclose(file);
    if (text) text[*length] = 0;
    return text;
}

static void printValue(JSContext *context, JSValueConst value, FILE *output) {
    JSValue written = JS_UNDEFINED;
    if (JS_IsObject(value) && !JS_IsFunction(context, value) && !JS_IsError(value)) {
        written = JS_JSONStringify(context, value, JS_UNDEFINED, JS_UNDEFINED);
        if (JS_IsException(written)) JS_FreeValue(context, JS_GetException(context));
    }
    const char *text = JS_ToCString(context, JS_IsString(written) ? written : value);
    if (!text) { JS_FreeValue(context, JS_GetException(context)); text = NULL; }
    fputs(text ? text : "?", output);
    if (text) JS_FreeCString(context, text);
    JS_FreeValue(context, written);
}

static JSValue print(JSContext *context, JSValueConst this, int count, JSValueConst *arguments, int isError) {
    FILE *output = isError ? stderr : stdout;
    for (int index = 0; index < count; index++) { if (index) fputc(' ', output); printValue(context, arguments[index], output); }
    fputc('\n', output);
    return JS_UNDEFINED;
}

static JSValue readFile(JSContext *context, JSValueConst this, int count, JSValueConst *arguments) {
    const char *path = JS_ToCString(context, arguments[0]);
    size_t length;
    if (!path) return JS_EXCEPTION;
    char *text = contentsOf(path, &length);
    JSValue result = text ? JS_NewStringLen(context, text, length) : JS_ThrowReferenceError(context, "%s: there is no such file", path);
    JS_FreeCString(context, path);
    free(text);
    return result;
}

static JSValue startTimer(JSContext *context, JSValueConst this, int count, JSValueConst *arguments, int isRepeated) {
    static int number;
    int32_t pause = 0;
    if (!JS_IsFunction(context, arguments[0])) return JS_ThrowTypeError(context, "a timer needs a function");
    if (count > 1 && JS_ToInt32(context, &pause, arguments[1]) < 0) return JS_EXCEPTION;
    Timer *timer = malloc(sizeof *timer), **place = &timers;
    if (!timer) return JS_ThrowOutOfMemory(context);
    if (pause < 1) pause = 1;
    *timer = (Timer){ NULL, JS_DupValue(context, arguments[0]), x51Milliseconds() + (uint32_t)pause, (uint32_t)pause, ++number, isRepeated };
    while (*place) place = &(*place)->next;
    *place = timer;
    return JS_NewInt32(context, number);
}

static void removeTimer(JSContext *context, int number) {
    for (Timer **place = &timers; *place; place = &(*place)->next) if ((*place)->number == number) {
        Timer *timer = *place;
        *place = timer->next;
        JS_FreeValue(context, timer->function);
        free(timer);
        return;
    }
}
static JSValue stopTimer(JSContext *context, JSValueConst this, int count, JSValueConst *arguments) {
    int32_t number = 0;
    if (count && JS_ToInt32(context, &number, arguments[0]) < 0) return JS_EXCEPTION;
    removeTimer(context, number);
    return JS_UNDEFINED;
}

static int complain(JSContext *context) {
    JSValue problem = JS_GetException(context), trace = JS_GetPropertyStr(context, problem, "stack");
    const char *text = JS_ToCString(context, problem), *where = JS_IsString(trace) ? JS_ToCString(context, trace) : NULL;
    fprintf(stderr, "js: %s\n%s", text ? text : "an error", where ? where : "");
    if (text) JS_FreeCString(context, text);
    if (where) JS_FreeCString(context, where);
    JS_FreeValue(context, trace);
    JS_FreeValue(context, problem);
    return 1;
}

static int runJobs(JSRuntime *runtime) {
    JSContext *context;
    int status;
    while ((status = JS_ExecutePendingJob(runtime, &context))) if (status < 0) complain(context);
    return 0;
}

// Until nothing is left to wait for.
static void runTimers(JSRuntime *runtime, JSContext *context) {
    for (runJobs(runtime); timers; runJobs(runtime)) {
        Timer *next = timers;
        for (Timer *timer = timers; timer; timer = timer->next) if ((int32_t)(timer->moment - next->moment) < 0) next = timer;
        int32_t left = (int32_t)(next->moment - x51Milliseconds());
        fflush(stdout);
        if (left > 0) x51Poll(NULL, 0, left);
        JSValue function = JS_DupValue(context, next->function);
        if (next->isRepeated) next->moment = x51Milliseconds() + next->pause; else removeTimer(context, next->number);
        JSValue result = JS_Call(context, function, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(result)) complain(context);
        JS_FreeValue(context, result);
        JS_FreeValue(context, function);
    }
}

static JSModuleDef *loadModule(JSContext *context, const char *name, void *unused) {
    size_t length;
    char *text = contentsOf(name, &length);
    if (!text) { JS_ThrowReferenceError(context, "%s: there is no such file", name); return NULL; }
    JSValue module = JS_Eval(context, text, length, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(text);
    if (JS_IsException(module)) return NULL;
    JSModuleDef *definition = JS_VALUE_GET_PTR(module);
    JS_FreeValue(context, module);
    return definition;
}

static int run(JSContext *context, const char *text, size_t length, const char *name, int isModule, int isShown) {
    JSValue result = JS_Eval(context, text, length, name, isModule ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    int status = 0;
    if (JS_IsException(result)) status = complain(context);
    else if (isShown && !JS_IsUndefined(result)) { printValue(context, result, stdout); putchar('\n'); }
    if (isModule && JS_IsPromise(result)) {
        runJobs(JS_GetRuntime(context));
        if (JS_PromiseState(context, result) == JS_PROMISE_REJECTED) { JS_Throw(context, JS_PromiseResult(context, result)); status = complain(context); }
    }
    JS_FreeValue(context, result);
    return status;
}

int main(int count, char **arguments) {
    static const JSCFunctionListEntry functions[] = {
        JS_CFUNC_MAGIC_DEF("print", 1, print, 0), JS_CFUNC_DEF("readFile", 1, readFile), JS_CFUNC_MAGIC_DEF("setTimeout", 2, startTimer, 0),
        JS_CFUNC_MAGIC_DEF("setInterval", 2, startTimer, 1), JS_CFUNC_DEF("clearTimeout", 1, stopTimer), JS_CFUNC_DEF("clearInterval", 1, stopTimer)
    }, console[] = { JS_CFUNC_MAGIC_DEF("log", 1, print, 0), JS_CFUNC_MAGIC_DEF("info", 1, print, 0), JS_CFUNC_MAGIC_DEF("warn", 1, print, 1), JS_CFUNC_MAGIC_DEF("error", 1, print, 1) };
    JSRuntime *runtime = JS_NewRuntime3(machineForScripts());
    JSContext *context = runtime ? JS_NewContext(runtime) : NULL;
    int status = 0, isText = count > 1 && strcmp(arguments[1], "-e") == 0;
    if (!context) { fprintf(stderr, "js: there is no memory left\n"); return 1; }
    if (count > 1 && arguments[1][0] == '-' && !(isText && count > 2)) { fprintf(stderr, "usage: js [file [argument..]]\n       js -e text\n"); return 2; }
    JS_SetMaxStackSize(runtime, 4u << 20);
    JS_SetModuleLoaderFunc(runtime, NULL, loadModule, NULL);
    JSValue global = JS_GetGlobalObject(context), list = JS_NewArray(context), object = JS_NewObject(context);
    JS_SetPropertyFunctionList(context, global, functions, sizeof functions / sizeof functions[0]);
    JS_SetPropertyFunctionList(context, object, console, sizeof console / sizeof console[0]);
    for (int index = 1; index < count; index++) JS_SetPropertyUint32(context, list, (uint32_t)index - 1, JS_NewString(context, arguments[index]));
    JS_SetPropertyStr(context, global, "console", object);
    JS_SetPropertyStr(context, global, "scriptArgs", list);
    JS_FreeValue(context, global);
    if (isText) status = run(context, arguments[2], strlen(arguments[2]), "text", 0, 1);
    else if (count > 1) {
        size_t length, name = strlen(arguments[1]);
        char *text = contentsOf(arguments[1], &length);
        if (!text) { fprintf(stderr, "js: %s: there is no such file\n", arguments[1]); return 1; }
        status = run(context, text, length, arguments[1], name > 4 && strcmp(arguments[1] + name - 4, ".mjs") == 0, 0);
        free(text);
    } else {
        char *line = NULL;
        size_t capacity = 0;
        for (;;) {
            if (isatty(0)) { printf("> "); fflush(stdout); }
            long length = getline(&line, &capacity, stdin);
            if (length < 0) break;
            run(context, line, (size_t)length, "line", 0, 1);
            runTimers(runtime, context);
        }
        if (isatty(0)) putchar('\n');
        free(line);
    }
    runTimers(runtime, context);
    return status;      // what it had in memory goes with it
}
