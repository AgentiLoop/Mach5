// JSON (RFC 8259): reading it into a tree, and writing it. Also a text that grows, to write it in.
#ifndef X51_JSON_H
#define X51_JSON_H
#include <stddef.h>

// Always ends with a zero byte that does not count. Starts as { 0 }. When there is no memory
// left hasFailed is set and nothing is added any more.
typedef struct { char *bytes; size_t length, capacity; int hasFailed; } X51Text;
void x51AddBytes(X51Text *text, const void *bytes, size_t count);
void x51AddText(X51Text *text, const char *added);
void x51AddFormat(X51Text *text, const char *format, ...) __attribute__((format(printf, 2, 3)));
void x51AddJsonText(X51Text *text, const char *value);     // with its quotes; what is not UTF-8 becomes U+FFFD
void x51ClearText(X51Text *text);                           // keeps the memory
void x51FreeText(X51Text *text);
const char *x51TextOf(const X51Text *text);                // never NULL

enum X51JsonKind { X51JsonNull, X51JsonFalse, X51JsonTrue, X51JsonNumber, X51JsonText, X51JsonList, X51JsonObject };
typedef struct X51Json {
    enum X51JsonKind kind;
    char *name;                 // in an object
    char *text;                 // of a text; of a number as it was written
    double number;
    struct X51Json *first, *next;   // what is in it; what comes after it
} X51Json;
X51Json *x51ReadJson(const char *text, size_t length);     // NULL: it is not JSON, or there is no memory
void x51FreeJson(X51Json *value);
// These take NULL for a value and give NULL, or the other answer, for what is not there.
const X51Json *x51JsonMember(const X51Json *object, const char *name);
const char *x51JsonTextOf(const X51Json *object, const char *name);
double x51JsonNumberOf(const X51Json *object, const char *name, double otherwise);
int x51JsonIsTrue(const X51Json *object, const char *name);
void x51AddJson(X51Text *text, const X51Json *value);      // without spaces
#endif
