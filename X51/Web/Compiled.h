#ifndef COMPILED_H
#define COMPILED_H
#include "QuickJS/quickjs.h"
#include "Web.h"

// A script as JS_Eval makes it with JS_EVAL_FLAG_COMPILE_ONLY, from what was kept of an earlier visit if there is any. `maker` is
// another number for each QuickJS whose bytecode is another. The text ends in a zero.
JSValue compiledScript(JSContext *context, const ScriptHost *host, uint64_t maker, const char *text, size_t length, const char *address, int isModule);
void sumWithKey(const uint8_t key[KEPT_KEY_BYTES], const void *bytes, size_t length, uint8_t sum[16]);    // SipHash-2-4 with 128 bits
uint8_t *packAgainst(const uint8_t *text, size_t textLength, const uint8_t *bytes, size_t length, size_t before, size_t *packedLength);    // `before` bytes are left free in front of it
uint8_t *unpackAgainst(const uint8_t *text, size_t textLength, const uint8_t *packed, size_t packedLength, size_t *length);      // NULL: it is damaged
#endif
