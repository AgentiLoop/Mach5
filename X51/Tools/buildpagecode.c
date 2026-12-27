// Runs on the Mac at build time: has X51's own QuickJS read Web/Page.js, and writes what it made of
// it, its bytecode, as a C array for Web/Script.c. Bytecode is only right for the QuickJS that made
// it, so this is built of the same files as the one in X51, and the version is noted.
//
//   buildpagecode Page.js PageCode.h
#include <stdio.h>
#include <stdlib.h>
#include "../Web/QuickJS/quickjs.h"

int main(int count, char **arguments) {
    FILE *file = count == 3 ? fopen(arguments[1], "r") : NULL;
    if (!file) { fprintf(stderr, "usage: buildpagecode Page.js PageCode.h\n"); return 2; }
    fseek(file, 0, SEEK_END);
    size_t length = (size_t)ftell(file), size = 0;
    rewind(file);
    char *text = calloc(1, length + 1);
    if (!text || fread(text, 1, length, file) != length) { perror(arguments[1]); return 1; }
    fclose(file);
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = JS_NewContext(runtime);
    JSValue code = JS_Eval(context, text, length, "Page.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    uint8_t *made = JS_IsException(code) ? NULL : JS_WriteObject(context, &size, code, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE);
    if (!made) {
        JSValue problem = JS_GetException(context), trace = JS_GetPropertyStr(context, problem, "stack");
        const char *said = JS_ToCString(context, problem), *where = JS_ToCString(context, trace);
        fprintf(stderr, "buildpagecode: %s\n%s", said ? said : "", where ? where : "");
        return 1;
    }
    if (!(file = fopen(arguments[2], "w"))) { perror(arguments[2]); return 1; }
    fprintf(file, "// Made of Page.js by Tools/buildpagecode.c, which the Makefile runs.\nstatic const char pageCodeVersion[] = \"%s\";\nstatic const uint8_t pageCode[] = {", JS_GetVersion());
    for (size_t index = 0; index < size; index++) fprintf(file, "%s%u,", index % 32 ? "" : "\n", made[index]);
    fprintf(file, "\n};\n");
    if (fclose(file)) { perror(arguments[2]); return 1; }
    js_free(context, made);
    JS_FreeValue(context, code);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    free(text);
    return 0;
}
