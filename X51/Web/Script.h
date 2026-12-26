// What the parts of Script.c have of each other: it runs the scripts, CanvasScript.c is what they
// draw with, and GlScript.c what they draw with in space.
#ifndef SCRIPT_H
#define SCRIPT_H

#include "QuickJS/quickjs.h"
#include "Web.h"

struct Gl;
typedef struct Board { uint8_t **clips; int clipCount; struct Gl *gl; } Board;     // clips: one for each time the page kept how it draws, NULL: all is seen
typedef struct Boards { JSClassID contextClass, thingClass; JSValue kinds; } Boards;

Node *nodeOfValue(JSContext *context, JSValueConst value);      // NULL: it is none
Document *documentOf(JSContext *context);
int isSlowComputer(JSContext *context);
Boards *boardsOf(JSContext *context);

void addBoards(JSContext *context, JSValue native);     // what they call, to what Page.js has
void addGl(JSContext *context, JSValue native);
void endBoards(JSContext *context);
struct Wasm;
struct Wasm **wasmPlace(JSContext *context);            // where Wasm.c has what it needs
void addWasm(JSContext *context, JSValue native);
void endWasm(JSContext *context);
void freeWasm(struct Wasm *wasm);
int mustStopScripts(JSContext *context);                // for what may take long
// The bytes of an ArrayBuffer or of what looks into one. NULL: it is neither.
uint8_t *bytesOfValue(JSContext *context, JSValueConst value, size_t *length);
// The pixels of an <img> or a <canvas>, 0xAARRGGBB and weakened by alpha. 0: there are none. `owned` is to be freed.
int pixelsOfNode(JSContext *context, Node *node, const uint32_t **pixels, int *width, int *height, uint32_t **owned, int *isForeign);
int numberAt(JSContext *context, int count, JSValueConst *values, int index);       // 0: there is none
double realAt(JSContext *context, int count, JSValueConst *values, int index);

#endif
