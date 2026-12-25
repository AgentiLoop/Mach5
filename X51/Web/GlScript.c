// What scripts call of WebGL: it looks at what they give and changes the context by it. Numbers
// are those of the specification; what a function needs is in Gl.c and GlDraw.c.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Script.h"

#define GL(name) static JSValue name(JSContext *context, JSValueConst this, int count, JSValueConst *values)
#define SELF Gl *gl = glOf(context, this); if (!gl) return JS_UNDEFINED
#define N(index) numberAt(context, count, values, index)
#define F(index) ((float)realAt(context, count, values, index))
#define TEXT(index) JS_ToCString(context, index < count ? values[index] : JS_UNDEFINED)
#define FAIL(problem) do { glFail(gl, problem); return JS_UNDEFINED; } while (0)

static Gl *glOf(JSContext *context, JSValueConst this) { return JS_GetOpaque(this, boardsOf(context)->contextClass); }
static void *thingIn(JSContext *context, JSValueConst value, enum ThingKind kind) { // NULL: it is none of these
    Thing *thing = JS_GetOpaque(value, boardsOf(context)->thingClass);
    return thing && thing->kind == kind && !thing->isGone ? thing : NULL;
}
static void *thingAt(JSContext *context, int count, JSValueConst *values, int index, enum ThingKind kind) { return index < count ? thingIn(context, values[index], kind) : NULL; }
#define THING(index, kind) thingAt(context, count, values, index, kind)

static void endThing(JSRuntime *runtime, JSValueConst value) {
    JSClassID kind;
    Thing *thing = JS_GetAnyOpaque(value, &kind);
    if (thing) thing->script = NULL;
}

static JSValue objectOf(JSContext *context, Thing *thing) {
    if (!thing || thing->isGone) return JS_NULL;
    if (thing->script) return JS_DupValue(context, JS_MKPTR(JS_TAG_OBJECT, thing->script));
    JSValue proto = JS_GetPropertyUint32(context, boardsOf(context)->kinds, (uint32_t)thing->kind), object = JS_NewObjectProtoClass(context, proto, boardsOf(context)->thingClass);
    JS_FreeValue(context, proto);
    if (JS_IsException(object)) return object;
    JS_SetOpaque(object, thing);
    thing->script = JS_VALUE_GET_PTR(object);
    return object;
}

// MARK: - Making and giving up

static JSValue makeThing(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) {
    static const size_t sizes[] = { 0, sizeof(GlBuffer), sizeof(GlTexture), sizeof(GlRenderbuffer), sizeof(GlFramebuffer), sizeof(GlShader), sizeof(GlProgram), sizeof(GlArrays), sizeof(GlSampler), sizeof(GlQuery), sizeof(Thing), 0, sizeof(GlTransform) };
    static const Looking usual = { .minimum = 0x2702, .magnified = GL_LINEAR, .wrap = { GL_REPEAT, GL_REPEAT, GL_REPEAT }, .compareFunction = GL_LEQUAL, .most = 1000, .leastLevel = -1000, .mostLevel = 1000 };
    SELF;
    int type = N(0);
    if (kind == ThingShader && type != 0x8B30 && type != 0x8B31) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    Thing *thing = addThing(gl, (enum ThingKind)kind, sizes[kind]);
    if (!thing) return JS_NULL;
    if (kind == ThingShader) ((GlShader *)thing)->type = type;
    if (kind == ThingBuffer) ((GlBuffer *)thing)->usage = 0x88E4;
    if (kind == ThingRenderbuffer) ((GlRenderbuffer *)thing)->format = 0x8056;
    if (kind == ThingTexture) ((GlTexture *)thing)->looking = usual;
    if (kind == ThingSampler) ((GlSampler *)thing)->looking = usual;
    if (kind == ThingFramebuffer) for (int index = 1; index < COLORS; index++) ((GlFramebuffer *)thing)->draws[index] = -1;
    if (kind == ThingArrays) for (int index = 0; index < ATTRIBUTES; index++) { ((GlArrays *)thing)->arrays[index].size = 4; ((GlArrays *)thing)->arrays[index].type = GL_FLOAT; }
    return objectOf(context, thing);
}

static JSValue endThingOf(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) {
    SELF;
    Thing *thing = THING(0, (enum ThingKind)kind);
    if (!thing || (void *)thing == (void *)gl->ownArrays) return JS_UNDEFINED;
    if (kind == ThingProgram && gl->program == (GlProgram *)thing) return JS_UNDEFINED;     // it is still in use
    if (kind == ThingTransform && ((GlTransform *)thing)->isActive) FAIL(GL_INVALID_OPERATION);
    thing->isGone = 1;
    void **const bound[] = { (void **)&gl->arrayBuffer, (void **)&gl->packBuffer, (void **)&gl->unpackBuffer, (void **)&gl->uniformBuffer, (void **)&gl->copyRead, (void **)&gl->copyWrite, (void **)&gl->transformBuffer, (void **)&gl->renderbuffer, (void **)&gl->drawn, (void **)&gl->read, (void **)&gl->query, (void **)&gl->countsWritten };
    for (size_t index = 0; index < sizeof bound / sizeof bound[0]; index++) if (*bound[index] == thing) *bound[index] = NULL;
    switch (kind) {
    case ThingBuffer: { GlBuffer *buffer = (GlBuffer *)thing; forgetOnCard(buffer->card, 1); buffer->card = 0; buffer->isSent = 0; free(buffer->bytes); buffer->bytes = NULL; buffer->length = 0; if (gl->arrays->elements == buffer) gl->arrays->elements = NULL; for (int index = 0; index < ATTRIBUTES; index++) if (gl->arrays->arrays[index].buffer == buffer) gl->arrays->arrays[index].buffer = NULL; for (int index = 0; index < UNIFORM_BINDINGS; index++) if (gl->uniformBindings[index].buffer == buffer) gl->uniformBindings[index].buffer = NULL; for (int index = 0; index < CAPTURES; index++) if (gl->transform->parts[index].buffer == buffer) gl->transform->parts[index].buffer = NULL; break; }
    case ThingTexture: forgetOnCard(((GlTexture *)thing)->card, 0); ((GlTexture *)thing)->card = 0; for (int face = 0; face < 6; face++) for (int level = 0; level < LEVELS; level++) freePlane(&((GlTexture *)thing)->levels[face][level]); for (int unit = 0; unit < UNITS; unit++) { if ((Thing *)gl->units[unit].flat == thing) gl->units[unit].flat = NULL; if ((Thing *)gl->units[unit].cube == thing) gl->units[unit].cube = NULL; if ((Thing *)gl->units[unit].deep == thing) gl->units[unit].deep = NULL; if ((Thing *)gl->units[unit].layers == thing) gl->units[unit].layers = NULL; } break;
    case ThingRenderbuffer: freePlane(&((GlRenderbuffer *)thing)->plane); break;
    case ThingProgram: forgetProgram((GlProgram *)thing); break;
    case ThingArrays: if ((Thing *)gl->arrays == thing) gl->arrays = gl->ownArrays; break;
    case ThingTransform: if ((Thing *)gl->transform == thing) gl->transform = gl->ownTransform; break;
    case ThingSampler: for (int unit = 0; unit < UNITS; unit++) if ((Thing *)gl->units[unit].sampler == thing) gl->units[unit].sampler = NULL; break;
    default: break;
    }
    return JS_UNDEFINED;
}
static JSValue isThing(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) { return JS_NewBool(context, THING(0, (enum ThingKind)kind) != NULL); }

// MARK: - How it is drawn

static int *switchFor(Gl *gl, int what) {
    switch (what) {
    case GL_CULL_FACE: return &gl->culls;
    case GL_DEPTH_TEST: return &gl->tests;
    case GL_STENCIL_TEST: return &gl->stencils;
    case GL_BLEND: return &gl->blends;
    case GL_SCISSOR_TEST: return &gl->cuts;
    case GL_POLYGON_OFFSET_FILL: return &gl->offsets;
    case GL_RASTERIZER_DISCARD: return &gl->isDropped;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: return &gl->fadesByAlpha;
    default: return NULL;
    }
}
static JSValue turn(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isOn) {
    SELF;
    int *place = switchFor(gl, N(0));
    if (place) *place = isOn; else if (N(0) != GL_SAMPLE_COVERAGE && N(0) != 0xBD0) FAIL(GL_INVALID_ENUM);
    return JS_UNDEFINED;
}
GL(isEnabled) { SELF; const int *place = switchFor(gl, N(0)); return JS_NewBool(context, place && *place); }

enum { SetCull, SetFront, SetDepthFunction, SetDepthMask, SetColorMask, SetClearColor, SetClearDepth, SetClearStencil, SetBlendColor, SetDepthRange, SetOffset, SetLine, SetViewport, SetScissor, SetBlendEquation, SetBlendEquations, SetBlendFunction, SetBlendFunctions, SetStencilFunction, SetStencilFunctionOf, SetStencilMask, SetStencilMaskOf, SetStencilChange, SetStencilChangeOf };
static JSValue setState(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    SELF;
    int a = N(0), b = N(1), c = N(2), d = N(3);
    switch (what) {
    case SetCull: gl->culled = a; break;
    case SetFront: gl->front = a; break;
    case SetDepthFunction: gl->depthFunction = a; break;
    case SetDepthMask: gl->writesDepth = a != 0; break;
    case SetColorMask: gl->colorMask = (a != 0) | (b != 0) << 1 | (c != 0) << 2 | (d != 0) << 3; break;
    case SetClearColor: for (int index = 0; index < 4; index++) gl->clearColor[index] = F(index); break;
    case SetClearDepth: gl->clearDepth = mostOf(0, leastOf(1, F(0))); break;
    case SetClearStencil: gl->clearStencil = a; break;
    case SetBlendColor: for (int index = 0; index < 4; index++) gl->blendColor[index] = F(index); break;
    case SetDepthRange: for (int index = 0; index < 2; index++) gl->depthRange[index] = mostOf(0, leastOf(1, F(index))); break;
    case SetOffset: gl->offsetFactor = F(0); gl->offsetUnits = F(1); break;
    case SetLine: gl->lineWidth = F(0); break;
    case SetViewport: case SetScissor: {
        int *to = what == SetViewport ? gl->viewport : gl->scissor;
        if (c < 0 || d < 0) FAIL(GL_INVALID_VALUE);
        to[0] = a; to[1] = b; to[2] = c > 16384 ? 16384 : c; to[3] = d > 16384 ? 16384 : d;
        break;
    }
    case SetBlendEquation: gl->blendEquation[0] = gl->blendEquation[1] = a; break;
    case SetBlendEquations: gl->blendEquation[0] = a; gl->blendEquation[1] = b; break;
    case SetBlendFunction: gl->blendFrom[0] = gl->blendFrom[1] = a; gl->blendTo[0] = gl->blendTo[1] = b; break;
    case SetBlendFunctions: gl->blendFrom[0] = a; gl->blendTo[0] = b; gl->blendFrom[1] = c; gl->blendTo[1] = d; break;
    default: {
        int isOf = what == SetStencilFunctionOf || what == SetStencilMaskOf || what == SetStencilChangeOf, side = isOf ? a : GL_FRONT_AND_BACK, x = isOf ? b : a, y = isOf ? c : b, z = isOf ? d : c;
        for (int back = 0; back < 2; back++) {
            Stencil *stencil = &gl->stencil[back];
            if (side != GL_FRONT_AND_BACK && (side == GL_BACK) != back) continue;
            if (what == SetStencilMask || what == SetStencilMaskOf) stencil->writes = x;
            else if (what == SetStencilFunction || what == SetStencilFunctionOf) { stencil->function = x; stencil->reference = y; stencil->reads = z; }
            else { stencil->fails = x; stencil->depthFails = y; stencil->passes = z; }
        }
    }
    }
    return JS_UNDEFINED;
}

GL(pixelStorei) {
    SELF;
    int value = N(1);
    int *const places[] = { &gl->unpackRow, &gl->unpackSkip[1], &gl->unpackSkip[0], &gl->unpackAlignment };
    if (value < 0) FAIL(GL_INVALID_VALUE);
    switch (N(0)) {
    case 0xCF2: case 0xCF3: case 0xCF4: *places[N(0) - 0xCF2] = value; break;
    case 0xCF5: case 0xD05: if (value != 1 && value != 2 && value != 4 && value != 8) FAIL(GL_INVALID_VALUE); if (N(0) == 0xCF5) gl->unpackAlignment = value; else gl->packAlignment = value; break;
    case 0x806E: gl->unpackHeight = value; break;
    case 0x806D: gl->unpackSkip[2] = value; break;
    case 0xD02: gl->packRow = value; break;
    case 0xD03: gl->packSkip[1] = value; break;
    case 0xD04: gl->packSkip[0] = value; break;
    case 0x9240: gl->flips = value != 0; break;
    case 0x9241: gl->weakens = value != 0; break;
    case 0x9243: break;
    default: FAIL(GL_INVALID_ENUM);
    }
    return JS_UNDEFINED;
}

// MARK: - Buffers

static GlBuffer **bufferFor(Gl *gl, int target) {
    switch (target) {
    case GL_ARRAY_BUFFER: return &gl->arrayBuffer;
    case GL_ELEMENT_ARRAY_BUFFER: return &gl->arrays->elements;
    case GL_PIXEL_PACK_BUFFER: return &gl->packBuffer;
    case GL_PIXEL_UNPACK_BUFFER: return &gl->unpackBuffer;
    case GL_UNIFORM_BUFFER: return &gl->uniformBuffer;
    case GL_COPY_READ_BUFFER: return &gl->copyRead;
    case GL_COPY_WRITE_BUFFER: return &gl->copyWrite;
    case GL_TRANSFORM_BUFFER: return &gl->transformBuffer;
    default: return NULL;
    }
}
GL(bindBuffer) { SELF; GlBuffer **place = bufferFor(gl, N(0)); if (!place) FAIL(GL_INVALID_ENUM); *place = THING(1, ThingBuffer); return JS_UNDEFINED; }
static JSValue bindBufferPart(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isPart) {
    SELF;
    int index = N(1);
    double offset = isPart ? realAt(context, count, values, 3) : 0, size = isPart ? realAt(context, count, values, 4) : 0;
    int isTransform = N(0) == GL_TRANSFORM_BUFFER;
    if (!isTransform && N(0) != GL_UNIFORM_BUFFER) FAIL(GL_INVALID_ENUM);
    if (index < 0 || index >= (isTransform ? CAPTURES : UNIFORM_BINDINGS) || !(offset >= 0) || !(size >= 0) || offset > 2e9 || size > 2e9) FAIL(GL_INVALID_VALUE);
    if (isTransform && isPart && (size < 4 || N(3) % 4 || N(4) % 4)) FAIL(GL_INVALID_VALUE);
    if (isTransform && gl->transform->isActive) FAIL(GL_INVALID_OPERATION);
    GlBuffer *buffer = THING(2, ThingBuffer);
    if (isTransform) gl->transformBuffer = buffer; else gl->uniformBuffer = buffer;
    *(isTransform ? &gl->transform->parts[index] : &gl->uniformBindings[index]) = (GlPart){ buffer, (size_t)(uint32_t)offset, (size_t)(uint32_t)size };
    return JS_UNDEFINED;
}

// What is given of a view, from one of its numbers on: `from` and `from + 1` say which and how many.
static const uint8_t *partOfView(JSContext *context, int count, JSValueConst *values, int view, int from, size_t *length) {
    uint8_t *bytes = view < count ? bytesOfValue(context, values[view], length) : NULL;
    if (!bytes || from >= count) return bytes;
    static const uint8_t sizes[] = { 1, 1, 1, 2, 2, 4, 4, 8, 8, 2, 4, 8 };
    int type = JS_GetTypedArrayType(values[view]);
    size_t unit = type >= 0 && type < 12 ? sizes[type] : 1, start = N(from) > 0 ? (size_t)N(from) * unit : 0, size = N(from + 1) > 0 ? (size_t)N(from + 1) * unit : 0;
    if (start > *length) { *length = 0; return bytes; }
    *length -= start;
    if (size && size < *length) *length = size;
    return bytes + start;
}

GL(bufferData) {
    SELF;
    GlBuffer **place = bufferFor(gl, N(0));
    size_t length = 0;
    if (!place || count < 2) FAIL(GL_INVALID_ENUM);
    if (!*place) FAIL(GL_INVALID_OPERATION);
    const uint8_t *bytes = JS_IsObject(values[1]) ? partOfView(context, count, values, 1, 3, &length) : NULL;
    if (!bytes) { double size = realAt(context, count, values, 1); if (!(size >= 0) || size > 1e9) FAIL(GL_INVALID_VALUE); length = (size_t)(uint32_t)size; }
    uint8_t *own = calloc(1, length + 1);
    if (!own) FAIL(GL_OUT_OF_MEMORY);
    if (bytes) memcpy(own, bytes, length);
    free((*place)->bytes);
    (*place)->bytes = own;
    (*place)->isSent = 0;
    (*place)->length = length;
    (*place)->usage = N(2);
    return JS_UNDEFINED;
}
GL(bufferSubData) {
    SELF;
    GlBuffer **place = bufferFor(gl, N(0));
    size_t length = 0;
    double offset = realAt(context, count, values, 1);
    const uint8_t *bytes = partOfView(context, count, values, 2, 3, &length);
    if (!place) FAIL(GL_INVALID_ENUM);
    if (!*place) FAIL(GL_INVALID_OPERATION);
    if (!bytes || !(offset >= 0) || offset + (double)length > (double)(*place)->length) FAIL(GL_INVALID_VALUE);
    (*place)->isSent = 0;
    memcpy((*place)->bytes + (size_t)(uint32_t)offset, bytes, length);
    return JS_UNDEFINED;
}
GL(getBufferSubData) {
    SELF;
    GlBuffer **place = bufferFor(gl, N(0));
    size_t length = 0;
    double offset = realAt(context, count, values, 1);
    uint8_t *bytes = (uint8_t *)partOfView(context, count, values, 2, 3, &length);
    if (!place || !*place) FAIL(GL_INVALID_OPERATION);
    if (!bytes || !(offset >= 0) || offset + (double)length > (double)(*place)->length) FAIL(GL_INVALID_VALUE);
    memcpy(bytes, (*place)->bytes + (size_t)(uint32_t)offset, length);
    return JS_UNDEFINED;
}
GL(copyBufferSubData) {
    SELF;
    GlBuffer **from = bufferFor(gl, N(0)), **to = bufferFor(gl, N(1));
    double start = realAt(context, count, values, 2), end = realAt(context, count, values, 3), size = realAt(context, count, values, 4);
    if (!from || !to || !*from || !*to) FAIL(GL_INVALID_OPERATION);
    if (!(start >= 0) || !(end >= 0) || !(size >= 0) || start + size > (double)(*from)->length || end + size > (double)(*to)->length) FAIL(GL_INVALID_VALUE);
    (*to)->isSent = 0;
    memmove((*to)->bytes + (size_t)(uint32_t)end, (*from)->bytes + (size_t)(uint32_t)start, (size_t)(uint32_t)size);
    return JS_UNDEFINED;
}

GL(getBufferParameter) {
    SELF;
    GlBuffer **place = bufferFor(gl, N(0));
    if (!place || (N(1) != 0x8764 && N(1) != 0x8765)) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    if (!*place) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
    return N(1) == 0x8765 ? JS_NewInt32(context, (*place)->usage) : JS_NewInt64(context, (int64_t)(*place)->length);
}

// MARK: - What corners give to buffers

GL(bindTransformFeedback) {
    SELF;
    GlTransform *transform = THING(1, ThingTransform);
    if (N(0) != 0x8E22) FAIL(GL_INVALID_ENUM);
    if (gl->transform->isActive && !gl->transform->isPaused) FAIL(GL_INVALID_OPERATION);
    gl->transform = transform ? transform : gl->ownTransform;
    return JS_UNDEFINED;
}
GL(beginTransformFeedback) {
    SELF;
    GlTransform *transform = gl->transform;
    if (N(0) != GL_POINTS && N(0) != GL_LINES && N(0) != GL_TRIANGLES) FAIL(GL_INVALID_ENUM);
    if (transform->isActive || !gl->program || !gl->program->captureCount) FAIL(GL_INVALID_OPERATION);
    for (int part = 0; part < (gl->program->isApart ? gl->program->captureCount : 1); part++) if (!transform->parts[part].buffer) FAIL(GL_INVALID_OPERATION);
    transform->isActive = 1; transform->isPaused = 0; transform->mode = N(0); transform->cornerCount = 0; transform->program = gl->program;
    return JS_UNDEFINED;
}
GL(endTransformFeedback) { SELF; if (!gl->transform->isActive) FAIL(GL_INVALID_OPERATION); gl->transform->isActive = gl->transform->isPaused = 0; return JS_UNDEFINED; }
static JSValue pauseTransform(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isPaused) {
    SELF;
    GlTransform *transform = gl->transform;
    if (!transform->isActive || transform->isPaused == isPaused || (!isPaused && transform->program != gl->program)) FAIL(GL_INVALID_OPERATION);
    transform->isPaused = isPaused;
    return JS_UNDEFINED;
}
GL(transformFeedbackVaryings) {
    SELF;
    GlProgram *program = THING(0, ThingProgram);
    if (!program || count < 2 || !JS_IsObject(values[1])) FAIL(GL_INVALID_VALUE);
    if (N(2) != 0x8C8C && N(2) != 0x8C8D) FAIL(GL_INVALID_ENUM);
    JSValue size = JS_GetPropertyStr(context, values[1], "length");
    int length = numberAt(context, 1, (JSValueConst *)&size, 0);
    JS_FreeValue(context, size);
    if (length < 0 || length > (N(2) == 0x8C8D ? CAPTURES : CAPTURED_WORDS)) FAIL(GL_INVALID_VALUE);
    const char **names = takeFromPool(&program->pool, ((size_t)length + 1) * sizeof *names);
    for (int index = 0; index < length; index++) {
        JSValue one = JS_GetPropertyUint32(context, values[1], (uint32_t)index);
        const char *name = JS_ToCString(context, one);
        JS_FreeValue(context, one);
        if (!name) return JS_EXCEPTION;
        names[index] = copyToPool(&program->pool, name, strlen(name));
        JS_FreeCString(context, name);
    }
    program->wanted = names;
    program->wantedCount = length;
    program->wantsApart = N(2) == 0x8C8D;
    return JS_UNDEFINED;
}

// MARK: - Attributes

GL(bindVertexArray) { SELF; GlArrays *arrays = THING(0, ThingArrays); gl->arrays = arrays ? arrays : gl->ownArrays; return JS_UNDEFINED; }
static JSValue useAttribute(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isOn) { SELF; int index = N(0); if (index < 0 || index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE); gl->arrays->arrays[index].isOn = isOn; return JS_UNDEFINED; }
static JSValue pointAttribute(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isWhole) {
    SELF;
    int index = N(0), size = N(1), type = N(2), stride = N(isWhole ? 3 : 4);
    double offset = realAt(context, count, values, isWhole ? 4 : 5);
    if (index < 0 || index >= ATTRIBUTES || size < 1 || size > 4 || stride < 0 || stride > 255 || !(offset >= 0) || offset > 2e9) FAIL(GL_INVALID_VALUE);
    if (!(type >= GL_BYTE && type <= GL_FLOAT) && type != GL_HALF_FLOAT && type != GL_UNSIGNED_INT_2101010 && type != GL_INT_2101010) FAIL(GL_INVALID_ENUM);
    GlArray *array = &gl->arrays->arrays[index];
    array->size = size; array->type = type; array->stride = stride; array->isWhole = isWhole; array->isNormal = !isWhole && N(3) != 0;
    array->offset = (size_t)(uint32_t)offset;
    array->buffer = gl->arrayBuffer;
    return JS_UNDEFINED;
}
GL(vertexAttribDivisor) { SELF; int index = N(0); if (index < 0 || index >= ATTRIBUTES || N(1) < 0) FAIL(GL_INVALID_VALUE); gl->arrays->arrays[index].divisor = N(1); return JS_UNDEFINED; }

static int readNumbers(JSContext *context, JSValueConst value, Word *to, int most, enum BasicKind kind) { // from a view or a list, as that kind
    size_t length = 0;
    int type = JS_GetTypedArrayType(value);
    const uint8_t *bytes = type >= 0 ? bytesOfValue(context, value, &length) : NULL;
    if (bytes && ((kind == KindFloat && type == JS_TYPED_ARRAY_FLOAT32) || (kind == KindWhole && type == JS_TYPED_ARRAY_INT32) || (kind == KindUnsigned && type == JS_TYPED_ARRAY_UINT32))) {
        int have = length / 4 > (size_t)most ? most : (int)(length / 4);
        memcpy(to, bytes, (size_t)have * 4);
        return have;
    }
    if (!JS_IsObject(value)) return 0;
    JSValue size = JS_GetPropertyStr(context, value, "length");
    int have = numberAt(context, 1, (JSValueConst *)&size, 0);
    JS_FreeValue(context, size);
    if (have > most) have = most;
    for (int index = 0; index < have; index++) {
        JSValue one = JS_GetPropertyUint32(context, value, (uint32_t)index);
        double number = realAt(context, 1, (JSValueConst *)&one, 0);
        JS_FreeValue(context, one);
        if (kind == KindFloat) to[index].f = (float)number; else to[index].u = number < 0 ? (uint32_t)(int32_t)(number > -2147483648.0 ? number : 0) : number < 4294967296.0 ? (uint32_t)number : 0;
    }
    return have < 0 ? 0 : have;
}

// How many numbers, whether they are in a list, and of which kind they are, in one.
#define GIVEN(size, isList, kind) ((size) | (isList) << 4 | (kind) << 5)
static JSValue fixAttribute(JSContext *context, JSValueConst this, int count, JSValueConst *values, int given) {
    SELF;
    int index = N(0), size = given & 15, kind = given >> 5;
    Word four[4] = { { 0 } };
    if (index < 0 || index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE);
    if (kind == KindFloat) four[3].f = 1; else four[3].i = 1;
    if (given & 16) { if (count < 2 || readNumbers(context, values[1], four, size, (enum BasicKind)kind) < size) FAIL(GL_INVALID_VALUE); }
    else for (int part = 0; part < size; part++) if (kind == KindFloat) four[part].f = F(part + 1); else four[part].i = N(part + 1);
    memcpy(gl->fixed[index], four, sizeof four);
    gl->fixedKinds[index] = (enum BasicKind)kind;
    return JS_UNDEFINED;
}

// MARK: - Programs

GL(shaderSource) {
    SELF;
    GlShader *shader = THING(0, ThingShader);
    const char *text = TEXT(1);
    if (!text) return JS_EXCEPTION;
    if (!shader) { JS_FreeCString(context, text); FAIL(GL_INVALID_VALUE); }
    free(shader->source);
    shader->source = strdup(text);
    JS_FreeCString(context, text);
    return JS_UNDEFINED;
}
GL(compileShader) {
    SELF;
    GlShader *shader = THING(0, ThingShader);
    if (!shader) FAIL(GL_INVALID_VALUE);
    freeShader(shader->shader);
    shader->isKept = 0;
    shader->shader = readShader(shader->source ? shader->source : "", shader->type == 0x8B30, gl->isSecond);
    if (!shader->shader) FAIL(GL_OUT_OF_MEMORY);
    return JS_UNDEFINED;
}
GL(getShaderParameter) {
    SELF;
    const GlShader *shader = THING(0, ThingShader);
    if (!shader) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    return N(1) == 0x8B4F ? JS_NewInt32(context, shader->type) : JS_NewBool(context, N(1) == 0x8B81 && shader->shader && !shader->shader->problem);
}
GL(getShaderInfoLog) { const GlShader *shader = THING(0, ThingShader); return JS_NewString(context, shader && shader->shader && shader->shader->problem ? shader->shader->problem : ""); }
GL(getShaderSource) { const GlShader *shader = THING(0, ThingShader); return shader && shader->source ? JS_NewString(context, shader->source) : JS_NULL; }
GL(attachShader) { SELF; GlProgram *program = THING(0, ThingProgram); GlShader *shader = THING(1, ThingShader); if (!program || !shader) FAIL(GL_INVALID_VALUE); program->attached[shader->type == 0x8B30] = shader; return JS_UNDEFINED; }
GL(detachShader) { GlProgram *program = THING(0, ThingProgram); const GlShader *shader = THING(1, ThingShader); for (int side = 0; program && shader && side < 2; side++) if (program->attached[side] == shader) program->attached[side] = NULL; return JS_UNDEFINED; }
GL(getAttachedShaders) { GlProgram *program = THING(0, ThingProgram); JSValue list = JS_NewArray(context); uint32_t length = 0; for (int side = 0; program && side < 2; side++) if (program->attached[side]) JS_SetPropertyUint32(context, list, length++, objectOf(context, &program->attached[side]->thing)); return list; }
static int isCaptured(const Gl *gl, const GlProgram *program) { // some transform feedback still goes on with it
    for (const Thing *thing = gl->things; thing; thing = thing->next) if (thing->kind == ThingTransform && ((const GlTransform *)thing)->isActive && ((const GlTransform *)thing)->program == program) return 1;
    return 0;
}
GL(linkProgram) { SELF; GlProgram *program = THING(0, ThingProgram); if (!program) FAIL(GL_INVALID_VALUE); if (isCaptured(gl, program)) FAIL(GL_INVALID_OPERATION); linkGl(gl, program); return JS_UNDEFINED; }
GL(useProgram) { SELF; GlProgram *program = THING(0, ThingProgram); if ((program && !program->isLinked) || (gl->transform->isActive && !gl->transform->isPaused)) FAIL(GL_INVALID_OPERATION); gl->program = program; return JS_UNDEFINED; }
GL(getProgramInfoLog) { const GlProgram *program = THING(0, ThingProgram); return JS_NewString(context, program && program->problem ? program->problem : ""); }
GL(getProgramParameter) {
    SELF;
    const GlProgram *program = THING(0, ThingProgram);
    if (!program) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    switch (N(1)) {
    case 0x8B82: case 0x8B83: return JS_NewBool(context, program->isLinked);
    case 0x8B80: return JS_FALSE;
    case 0x8B85: return JS_NewInt32(context, (program->attached[0] != NULL) + (program->attached[1] != NULL));
    case 0x8B86: return JS_NewInt32(context, program->uniformCount);
    case 0x8B89: return JS_NewInt32(context, program->inputCount);
    case 0x8A36: return JS_NewInt32(context, program->blockCount);
    case 0x8C83: return JS_NewInt32(context, program->captureCount);
    case 0x8C7F: return JS_NewInt32(context, program->isApart ? 0x8C8D : 0x8C8C);
    default: glFail(gl, GL_INVALID_ENUM); return JS_NULL;
    }
}
GL(bindAttribLocation) {
    SELF;
    GlProgram *program = THING(0, ThingProgram);
    const char *name = TEXT(2);
    if (!name) return JS_EXCEPTION;
    if (program && N(1) >= 0 && N(1) < ATTRIBUTES) {
        Binding *binding = takeFromPool(&program->pool, sizeof *binding);
        *binding = (Binding){ copyToPool(&program->pool, name, strlen(name)), N(1), program->bindings };
        program->bindings = binding;
    } else glFail(gl, GL_INVALID_VALUE);
    JS_FreeCString(context, name);
    return JS_UNDEFINED;
}
GL(getAttribLocation) {
    const GlProgram *program = THING(0, ThingProgram);
    const char *name = TEXT(1);
    int found = -1;
    if (!name) return JS_EXCEPTION;
    for (int index = 0; program && index < program->inputCount; index++) if (strcmp(program->inputs[index].name, name) == 0) found = program->inputs[index].location;
    JS_FreeCString(context, name);
    return JS_NewInt32(context, found);
}

static JSValue information(JSContext *context, const char *name, int type, int size, int isArray) {
    JSValue made = JS_NewObject(context);
    char whole[420];
    snprintf(whole, sizeof whole, "%.400s%s", name, isArray ? "[0]" : "");
    JS_SetPropertyStr(context, made, "name", JS_NewString(context, whole));
    JS_SetPropertyStr(context, made, "type", JS_NewInt32(context, type));
    JS_SetPropertyStr(context, made, "size", JS_NewInt32(context, size));
    return made;
}
static const ShaderField *fieldOf(const GlUniform *uniform) { return uniform->fields[0] ? uniform->fields[0] : uniform->fields[1]; }
GL(getActiveAttrib) { SELF; const GlProgram *program = THING(0, ThingProgram); int index = N(1); if (!program || index < 0 || index >= program->inputCount) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; } return information(context, program->inputs[index].name, program->inputs[index].type, 1, 0); }
GL(getActiveUniform) { SELF; const GlProgram *program = THING(0, ThingProgram); int index = N(1); if (!program || index < 0 || index >= program->uniformCount) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; } const GlUniform *uniform = &program->uniformList[index]; return information(context, uniform->name, uniform->type, uniform->count, fieldOf(uniform)->isArray); }
GL(getTransformFeedbackVarying) { SELF; const GlProgram *program = THING(0, ThingProgram); int index = N(1); if (!program || index < 0 || index >= program->captureCount) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; } return information(context, program->captures[index].name, program->captures[index].type, program->captures[index].count, 0); }
GL(getFragDataLocation) {
    const GlProgram *program = THING(0, ThingProgram);
    const char *name = TEXT(1);
    int found = -1;
    if (!name) return JS_EXCEPTION;
    size_t length = strcspn(name, "[");
    int element = name[length] ? atoi(name + length + 1) : 0;
    if (program && program->isLinked) for (const ShaderField *field = program->shaders[1]->outputs; field; field = field->next) if (strncmp(field->name, name, length) == 0 && !field->name[length] && element >= 0 && element < field->count && (!name[length] || field->isArray)) found = field->slot / 4 + element;
    JS_FreeCString(context, name);
    return JS_NewInt32(context, found);
}
// What is asked of each of several uniforms.
GL(getActiveUniforms) {
    SELF;
    const GlProgram *program = THING(0, ThingProgram);
    static Word numbers[1024];
    int wanted = program && count > 1 ? readNumbers(context, values[1], numbers, 1024, KindWhole) : 0;
    if (!program || count < 2) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    if (N(2) < 0x8A37 || N(2) > 0x8A3E || N(2) == 0x8A39) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    for (int index = 0; index < wanted; index++) if (numbers[index].i < 0 || numbers[index].i >= program->uniformCount) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    JSValue list = JS_NewArray(context);
    for (int index = 0; index < wanted; index++) {
        const GlUniform *uniform = &program->uniformList[numbers[index].i];
        const ShaderField *field = fieldOf(uniform);
        int isInBlock = field->block >= 0, block = -1;
        for (int one = 0; isInBlock && one < program->blockCount; one++) if (program->blocks[one].numbers[!uniform->fields[0]] == field->block) block = one;
        int value = N(2) == 0x8A37 ? uniform->type : N(2) == 0x8A38 ? uniform->count : !isInBlock ? -1 : N(2) == 0x8A3A ? block : N(2) == 0x8A3B ? field->offset : N(2) == 0x8A3C ? field->isArray ? field->stride : 0 : field->columns > 1 ? 16 : 0;
        JS_SetPropertyUint32(context, list, (uint32_t)index, N(2) == 0x8A3E ? JS_NewBool(context, field->isTurned) : JS_NewInt32(context, value));
    }
    return list;
}

GL(getUniformLocation) {
    SELF;
    GlProgram *program = THING(0, ThingProgram);
    const char *name = TEXT(1);
    int element = 0, found = -1;
    if (!name) return JS_EXCEPTION;
    size_t length = strlen(name);
    if (length > 2 && name[length - 1] == ']') { const char *open = strrchr(name, '['); if (open) { element = atoi(open + 1); length = (size_t)(open - name); } }
    for (int index = 0; program && index < program->uniformCount; index++) {
        const GlUniform *uniform = &program->uniformList[index];
        if (strncmp(uniform->name, name, length) == 0 && !uniform->name[length] && fieldOf(uniform)->block < 0 && element >= 0 && element < uniform->count && (!name[length] || fieldOf(uniform)->isArray)) found = index;
    }
    JS_FreeCString(context, name);
    if (found < 0) return JS_NULL;
    GlPlace *place = addThing(gl, ThingPlace, sizeof *place);
    if (!place) return JS_NULL;
    place->program = program; place->uniform = found; place->element = element;
    return objectOf(context, &place->thing);
}

static void setUniform(Gl *gl, const GlPlace *place, const Word *words, int have, int size, enum BasicKind kind) {
    GlProgram *program = place->program;
    if (program != gl->program || place->uniform >= program->uniformCount) { glFail(gl, GL_INVALID_OPERATION); return; }
    const GlUniform *uniform = &program->uniformList[place->uniform];
    const ShaderField *any = fieldOf(uniform);
    if (uniform->words != size || (any->kind == KindFloat && kind != KindFloat) || (any->kind == KindSampler && kind != KindWhole) || ((any->kind == KindWhole || any->kind == KindUnsigned) && any->kind != kind)) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (have < size || have % size) { glFail(gl, GL_INVALID_VALUE); return; }
    for (int side = 0; side < 2; side++) {
        const ShaderField *field = uniform->fields[side];
        if (!field) continue;
        Word *to = program->uniforms[side] + field->slot;
        for (int index = 0; index < have && place->element * size + index < uniform->count * size; index++) to[place->element * size + index] = any->kind == KindTruth ? (Word){ .u = kind == KindFloat ? words[index].f != 0 : words[index].u != 0 } : words[index];
    }
}

#define WORDS_MOST 4096
static JSValue setNumbers(JSContext *context, JSValueConst this, int count, JSValueConst *values, int given) {
    SELF;
    const GlPlace *place = THING(0, ThingPlace);
    int size = given & 15;
    enum BasicKind kind = (enum BasicKind)(given >> 5);
    if (!place) return JS_UNDEFINED;
    if (!(given & 16)) {
        Word four[4];
        for (int part = 0; part < size; part++) if (kind == KindFloat) four[part].f = F(part + 1); else four[part].i = N(part + 1);
        setUniform(gl, place, four, size, size, kind);
        return JS_UNDEFINED;
    }
    static Word words[WORDS_MOST];
    int have = count > 1 ? readNumbers(context, values[1], words, WORDS_MOST, kind) : 0, from = N(2), wanted = N(3);
    if (from < 0 || from > have) FAIL(GL_INVALID_VALUE);
    setUniform(gl, place, words + from, wanted > 0 && wanted < have - from ? wanted : have - from, size, kind);
    return JS_UNDEFINED;
}
static JSValue setMatrix(JSContext *context, JSValueConst this, int count, JSValueConst *values, int shape) { // columns * 8 + rows
    SELF;
    const GlPlace *place = THING(0, ThingPlace);
    static Word words[WORDS_MOST], turned[WORDS_MOST];
    int columns = shape >> 3, rows = shape & 7, size = rows * columns;
    if (!place || count < 3) return JS_UNDEFINED;
    int have = readNumbers(context, values[2], words, WORDS_MOST, KindFloat), from = N(3), wanted = N(4);
    if (from < 0 || from > have) FAIL(GL_INVALID_VALUE);
    have = wanted > 0 && wanted < have - from ? wanted : have - from;
    const Word *own = words + from;
    if (JS_ToBool(context, values[1]) > 0) { for (int index = 0; index + size <= have; index += size) for (int column = 0; column < columns; column++) for (int row = 0; row < rows; row++) turned[index + column * rows + row] = own[index + row * columns + column]; own = turned; }
    setUniform(gl, place, own, have, size, KindFloat);
    return JS_UNDEFINED;
}
GL(getUniform) {
    const GlProgram *program = THING(0, ThingProgram);
    const GlPlace *place = THING(1, ThingPlace);
    if (!program || !place || place->program != program || place->uniform >= program->uniformCount) return JS_NULL;
    const GlUniform *uniform = &program->uniformList[place->uniform];
    int side = !uniform->fields[0];
    const ShaderField *field = uniform->fields[side];
    const Word *from = program->uniforms[side] + field->slot + place->element * uniform->words;
    JSValue list[16];
    for (int index = 0; index < uniform->words; index++) list[index] = field->kind == KindFloat ? JS_NewFloat64(context, from[index].f) : field->kind == KindTruth ? JS_NewBool(context, from[index].u != 0) : field->kind == KindUnsigned ? JS_NewUint32(context, from[index].u) : JS_NewInt32(context, from[index].i);
    if (uniform->words == 1) return list[0];
    JSValue made = JS_NewArrayFrom(context, uniform->words, list);
    if (field->kind != KindFloat) return made;
    JSValue floats = JS_NewTypedArray(context, 1, (JSValueConst *)&made, JS_TYPED_ARRAY_FLOAT32);
    JS_FreeValue(context, made);
    return floats;
}
GL(getUniformBlockIndex) {
    const GlProgram *program = THING(0, ThingProgram);
    const char *name = TEXT(1);
    uint32_t found = 0xFFFFFFFF;
    if (!name) return JS_EXCEPTION;
    for (int index = 0; program && index < program->blockCount; index++) if (strcmp(program->blocks[index].name, name) == 0) found = (uint32_t)index;
    JS_FreeCString(context, name);
    return JS_NewUint32(context, found);
}
GL(uniformBlockBinding) { SELF; GlProgram *program = THING(0, ThingProgram); int index = N(1), binding = N(2); if (!program || index < 0 || index >= program->blockCount || binding < 0 || binding >= UNIFORM_BINDINGS) FAIL(GL_INVALID_VALUE); program->blocks[index].binding = binding; return JS_UNDEFINED; }
GL(getActiveUniformBlockName) { const GlProgram *program = THING(0, ThingProgram); int index = N(1); return program && index >= 0 && index < program->blockCount ? JS_NewString(context, program->blocks[index].name) : JS_NULL; }
GL(getActiveUniformBlockParameter) {
    const GlProgram *program = THING(0, ThingProgram);
    int index = N(1);
    if (!program || index < 0 || index >= program->blockCount) return JS_NULL;
    const GlBlock *block = &program->blocks[index];
    JSValue list = JS_UNDEFINED;
    uint32_t length = 0;
    if (N(2) == 0x8A43) list = JS_NewArray(context);
    for (int one = 0; one < program->uniformCount; one++) for (int side = 0; side < 2; side++) { const ShaderField *field = program->uniformList[one].fields[side]; if (field && field->block >= 0 && field->block == block->firsts[side]) { if (!JS_IsUndefined(list)) JS_SetPropertyUint32(context, list, length, JS_NewInt32(context, one)); length++; break; } }
    switch (N(2)) {
    case 0x8A3F: return JS_NewInt32(context, block->binding);
    case 0x8A40: return JS_NewInt32(context, block->size);
    case 0x8A42: return JS_NewInt32(context, (int)length);
    case 0x8A43: return list;
    default: return JS_NewBool(context, block->isUsed[N(2) == 0x8A46]);
    }
}

// MARK: - Textures

static GlTexture **textureFor(Gl *gl, int target) {
    switch (target) {
    case GL_TEXTURE_2D: return &gl->units[gl->unit].flat;
    case GL_TEXTURE_3D: return &gl->units[gl->unit].deep;
    case GL_TEXTURE_2D_ARRAY: return &gl->units[gl->unit].layers;
    case GL_TEXTURE_CUBE_MAP: return &gl->units[gl->unit].cube;
    default: return target >= GL_CUBE_FACES && target < GL_CUBE_FACES + 6 ? &gl->units[gl->unit].cube : NULL;
    }
}
static int faceFor(int target) { return target >= GL_CUBE_FACES && target < GL_CUBE_FACES + 6 ? target - GL_CUBE_FACES : 0; }
GL(activeTexture) { SELF; int unit = N(0) - 0x84C0; if (unit < 0 || unit >= UNITS) FAIL(GL_INVALID_ENUM); gl->unit = unit; return JS_UNDEFINED; }
GL(bindTexture) {
    SELF;
    GlTexture **place = textureFor(gl, N(0)), *texture = THING(1, ThingTexture);
    if (!place) FAIL(GL_INVALID_ENUM);
    if (texture && texture->target && texture->target != N(0)) FAIL(GL_INVALID_OPERATION);
    if (texture) texture->target = N(0);
    *place = texture;
    return JS_UNDEFINED;
}
GL(bindSampler) { SELF; int unit = N(0); if (unit < 0 || unit >= UNITS) FAIL(GL_INVALID_VALUE); gl->units[unit].sampler = THING(1, ThingSampler); return JS_UNDEFINED; }

static int changeLooking(Looking *looking, int what, double value) {
    int whole = value > -2e9 && value < 2e9 ? (int)value : 0;
    switch (what) {
    case GL_MAG_FILTER: looking->magnified = whole; return 1;
    case GL_MIN_FILTER: looking->minimum = whole; return 1;
    case GL_WRAP_S: case GL_WRAP_T: looking->wrap[what - GL_WRAP_S] = whole; return 1;
    case GL_WRAP_R: looking->wrap[2] = whole; return 1;
    case GL_MIN_LOD: looking->leastLevel = (float)value; return 1;
    case GL_MAX_LOD: looking->mostLevel = (float)value; return 1;
    case GL_BASE_LEVEL: looking->base = whole < 0 ? 0 : whole; return 1;
    case GL_MAX_LEVEL: looking->most = whole < 0 ? 0 : whole; return 1;
    case GL_COMPARE_MODE: looking->compares = whole != 0; return 1;
    case GL_COMPARE_FUNC: looking->compareFunction = whole; return 1;
    default: return what == 0x84FE;     // how slanted it may be seen: it makes no difference here
    }
}
static JSValue changeTexture(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isSampler) {
    SELF;
    GlTexture **place = isSampler ? NULL : textureFor(gl, N(0));
    GlSampler *sampler = isSampler ? THING(0, ThingSampler) : NULL;
    if (isSampler ? !sampler : !place || !*place) FAIL(GL_INVALID_OPERATION);
    if (!changeLooking(isSampler ? &sampler->looking : &(*place)->looking, N(1), realAt(context, count, values, 2))) FAIL(GL_INVALID_ENUM);
    return JS_UNDEFINED;
}
static JSValue tellLooking(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isSampler) {
    SELF;
    GlTexture **place = isSampler ? NULL : textureFor(gl, N(0));
    const GlSampler *sampler = isSampler ? THING(0, ThingSampler) : NULL;
    if (isSampler ? !sampler : !place || !*place) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
    const Looking *looking = isSampler ? &sampler->looking : &(*place)->looking;
    int what = N(1);
    switch (what) {
    case GL_MAG_FILTER: return JS_NewInt32(context, looking->magnified);
    case GL_MIN_FILTER: return JS_NewInt32(context, looking->minimum);
    case GL_WRAP_S: case GL_WRAP_T: return JS_NewInt32(context, looking->wrap[what - GL_WRAP_S]);
    case GL_WRAP_R: return JS_NewInt32(context, looking->wrap[2]);
    case GL_MIN_LOD: return JS_NewFloat64(context, looking->leastLevel);
    case GL_MAX_LOD: return JS_NewFloat64(context, looking->mostLevel);
    case GL_COMPARE_MODE: return JS_NewInt32(context, looking->compares ? 0x884E : 0);
    case GL_COMPARE_FUNC: return JS_NewInt32(context, looking->compareFunction);
    }
    if (!isSampler) switch (what) {
    case GL_BASE_LEVEL: return JS_NewInt32(context, looking->base);
    case GL_MAX_LEVEL: return JS_NewInt32(context, looking->most);
    case 0x912F: return JS_NewBool(context, (*place)->fixedLevels != 0);
    case 0x82DF: return JS_NewInt32(context, (*place)->fixedLevels);
    }
    glFail(gl, GL_INVALID_ENUM);
    return JS_NULL;
}

// Where the pixels of a texture come from.
typedef struct { const uint8_t *bytes; size_t length; const uint32_t *pixels; uint32_t *owned; int width, height, isNone, isBad; } Source;
static Source sourceOf(JSContext *context, Gl *gl, int count, JSValueConst *values, int index, int from) {
    Source source = { 0 };
    if (index >= count || JS_IsNull(values[index]) || JS_IsUndefined(values[index])) { source.isNone = 1; return source; }
    if (JS_IsNumber(values[index])) {
        double offset = realAt(context, count, values, index);
        if (!gl->unpackBuffer || !(offset >= 0) || offset > (double)gl->unpackBuffer->length) { source.isBad = GL_INVALID_OPERATION; return source; }
        source.bytes = gl->unpackBuffer->bytes + (size_t)(uint32_t)offset;
        source.length = gl->unpackBuffer->length - (size_t)(uint32_t)offset;
        return source;
    }
    Node *node = nodeOfValue(context, values[index]);
    if (node) {
        int isForeign = 0;
        if (!pixelsOfNode(context, node, &source.pixels, &source.width, &source.height, &source.owned, &isForeign)) { source.isBad = GL_INVALID_VALUE; return source; }
        if (isForeign) { free(source.owned); source.owned = NULL; source.isBad = -1; JS_ThrowDOMException(context, "SecurityError", "The picture is another site's"); }
        return source;
    }
    source.bytes = partOfView(context, count, values, index, from, &source.length);
    if (!source.bytes) source.isBad = GL_INVALID_VALUE;
    return source;
}
#define USE_SOURCE(source) if ((source).isBad) { if ((source).isBad < 0) return JS_EXCEPTION; FAIL((source).isBad); }

static int fillPart(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int depth, int format, int type, const Source *source) {
    useHere(plane, 1);
    if (source->pixels) { readPicture(gl, plane, x, y, z, width, height, format, source->pixels, source->width); return 1; }
    return readTexels(gl, plane, x, y, z, width, height, depth, format, type, source->bytes, source->length);
}

// texImage2D and texImage3D; what a page may leave out is put in by Page.js. target, level, format inside, width, height, depth, format, type, from
GL(texImage) {
    SELF;
    int target = N(0), level = N(1), width = N(3), height = N(4), depth = N(5);
    GlTexture **place = textureFor(gl, target);
    if (!place || target == GL_TEXTURE_CUBE_MAP) FAIL(GL_INVALID_ENUM);
    if (!*place) FAIL(GL_INVALID_OPERATION);
    if (level < 0 || level >= LEVELS) FAIL(GL_INVALID_VALUE);
    if ((*place)->fixedLevels || packedExtension(N(2))) FAIL(GL_INVALID_OPERATION);
    Source source = sourceOf(context, gl, count, values, 8, 9);
    USE_SOURCE(source);
    if (source.pixels) { if (width < 0) width = source.width; if (height < 0) height = source.height; if (width > source.width || height > source.height) { free(source.owned); FAIL(GL_INVALID_VALUE); } depth = 1; }
    Plane *plane = &(*place)->levels[faceFor(target)][level];
    if (makePlane(gl, plane, width, height, depth, 1, N(2), N(7)) && !source.isNone) fillPart(gl, plane, 0, 0, 0, width, height, depth, N(6), N(7), &source);
    free(source.owned);
    return JS_UNDEFINED;
}
// target, level, x, y, z, width, height, depth, format, type, from
GL(texSubImage) {
    SELF;
    int target = N(0), level = N(1), width = N(5), height = N(6), depth = N(7);
    GlTexture **place = textureFor(gl, target);
    if (!place) FAIL(GL_INVALID_ENUM);
    if (!*place || level < 0 || level >= LEVELS || !(*place)->levels[faceFor(target)][level].data || packedExtension((*place)->levels[faceFor(target)][level].format)) FAIL(GL_INVALID_OPERATION);
    Source source = sourceOf(context, gl, count, values, 10, 11);
    USE_SOURCE(source);
    if (source.isNone) FAIL(GL_INVALID_VALUE);
    if (source.pixels) { if (width < 0) width = source.width; if (height < 0) height = source.height; if (width > source.width || height > source.height) { free(source.owned); FAIL(GL_INVALID_VALUE); } depth = 1; }
    fillPart(gl, &(*place)->levels[faceFor(target)][level], N(2), N(3), N(4), width, height, depth, N(8), N(9), &source);
    free(source.owned);
    return JS_UNDEFINED;
}
// Which packed textures are known from now on.
GL(allowPacked) { SELF; gl->packedKinds |= N(0); return JS_UNDEFINED; }
static int isInBlocks(int target, int level, int width, int height) { return target != GL_TEXTURE_3D && !((width | height) << level & 3); }
static int isAllowed(const Gl *gl, int format) { return (packedExtension(format) & gl->packedKinds) != 0; }
// target, level, format inside, width, height, depth, border, how long it is if it is in a buffer, from
GL(packedImage) {
    SELF;
    int target = N(0), level = N(1), format = N(2), width = N(3), height = N(4), depth = N(5);
    GlTexture **place = textureFor(gl, target);
    if (!place || target == GL_TEXTURE_CUBE_MAP || !isAllowed(gl, format)) FAIL(GL_INVALID_ENUM);
    if (!*place || (*place)->fixedLevels) FAIL(GL_INVALID_OPERATION);
    if (level < 0 || level >= LEVELS || width < 0 || height < 0 || depth < 0 || N(6)) FAIL(GL_INVALID_VALUE);
    if (!isInBlocks(target, level, width, height)) FAIL(GL_INVALID_OPERATION);
    Source source = sourceOf(context, gl, count, values, 8, 9);
    USE_SOURCE(source);
    double wanted = packedLength(format, width, height, depth);
    if (!source.bytes || wanted != (JS_IsNumber(values[8]) ? N(7) : (double)source.length)) FAIL(GL_INVALID_VALUE);
    if (wanted > (double)source.length) FAIL(GL_INVALID_OPERATION);
    Plane *plane = &(*place)->levels[faceFor(target)][level];
    if (makePlane(gl, plane, width, height, depth, 1, format, 0)) readPacked(plane, 0, 0, 0, width, height, depth, source.bytes);
    return JS_UNDEFINED;
}
// target, level, x, y, z, width, height, depth, format, how long it is if it is in a buffer, from
GL(packedPart) {
    SELF;
    int target = N(0), level = N(1), x = N(2), y = N(3), z = N(4), width = N(5), height = N(6), depth = N(7), format = N(8);
    GlTexture **place = textureFor(gl, target);
    if (!place || target == GL_TEXTURE_CUBE_MAP || !isAllowed(gl, format)) FAIL(GL_INVALID_ENUM);
    if (!*place || level < 0 || level >= LEVELS) FAIL(GL_INVALID_OPERATION);
    Plane *plane = &(*place)->levels[faceFor(target)][level];
    if (!plane->data || plane->format != format) FAIL(GL_INVALID_OPERATION);
    if (x < 0 || y < 0 || z < 0 || width < 0 || height < 0 || depth < 0 || x > plane->width - width || y > plane->height - height || z > plane->depth - depth) FAIL(GL_INVALID_VALUE);
    if (x % 4 || y % 4 || (width % 4 && x + width != plane->width) || (height % 4 && y + height != plane->height)) FAIL(GL_INVALID_OPERATION);
    Source source = sourceOf(context, gl, count, values, 10, 11);
    USE_SOURCE(source);
    double wanted = packedLength(format, width, height, depth);
    if (!source.bytes || wanted != (JS_IsNumber(values[10]) ? N(9) : (double)source.length)) FAIL(GL_INVALID_VALUE);
    if (wanted > (double)source.length) FAIL(GL_INVALID_OPERATION);
    useHere(plane, 1);
    readPacked(plane, x, y, z, width, height, depth, source.bytes);
    return JS_UNDEFINED;
}
static JSValue texStorage(JSContext *context, JSValueConst this, int count, JSValueConst *values, int isDeep) {
    SELF;
    int target = N(0), levels = N(1), width = N(3), height = N(4), depth = isDeep ? N(5) : 1;
    GlTexture **place = textureFor(gl, target);
    if (!place || !*place || (*place)->fixedLevels) FAIL(GL_INVALID_OPERATION);
    if (levels < 1 || levels > LEVELS || width < 1 || height < 1 || depth < 1) FAIL(GL_INVALID_VALUE);
    if (packedExtension(N(2)) && !isAllowed(gl, N(2))) FAIL(GL_INVALID_ENUM);
    if (packedExtension(N(2)) && !isInBlocks(target, 0, width, height)) FAIL(GL_INVALID_OPERATION);
    for (int level = 0; level < levels; level++) {
        for (int face = 0; face < (target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) if (!makePlane(gl, &(*place)->levels[face][level], width, height, depth, 1, N(2), 0)) return JS_UNDEFINED;
        width = width > 1 ? width / 2 : 1; height = height > 1 ? height / 2 : 1;
        if (target == GL_TEXTURE_3D && depth > 1) depth /= 2;
    }
    (*place)->fixedLevels = levels;
    if ((*place)->looking.most > levels - 1) (*place)->looking.most = levels - 1;
    return JS_UNDEFINED;
}
GL(generateMipmap) { SELF; GlTexture **place = textureFor(gl, N(0)); if (!place) FAIL(GL_INVALID_ENUM); if (!*place) FAIL(GL_INVALID_OPERATION); makeLevels(gl, *place); return JS_UNDEFINED; }
static JSValue copyToTexture(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) { // 0: a new one, 1: into one, 2: into a layer of one
    SELF;
    int target = N(0), level = N(1), layer, z = kind == 2 ? N(4) : 0, more = kind == 2;
    GlTexture **place = textureFor(gl, target);
    Plane *from;
    if (!place) FAIL(GL_INVALID_ENUM);
    if (!*place || level < 0 || level >= LEVELS) FAIL(GL_INVALID_OPERATION);
    if (!isComplete(gl->read) || !readPlane(gl, &from, &layer)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    Plane *plane = &(*place)->levels[faceFor(target)][level];
    if (packedExtension(kind ? plane->format : N(2))) FAIL(GL_INVALID_OPERATION);
    if (kind == 0) { if (makePlane(gl, plane, N(5), N(6), 1, 1, N(2), 0)) copyPart(gl, plane, 0, 0, 0, from, layer, N(3), N(4), N(5), N(6)); return JS_UNDEFINED; }
    if (!plane->data) FAIL(GL_INVALID_OPERATION);
    copyPart(gl, plane, z, N(2), N(3), from, layer, N(4 + more), N(5 + more), N(6 + more), N(7 + more));
    return JS_UNDEFINED;
}

// MARK: - Framebuffers

GL(bindFramebuffer) { SELF; GlFramebuffer *framebuffer = THING(1, ThingFramebuffer); int target = N(0); if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) gl->drawn = framebuffer; if (target == GL_FRAMEBUFFER || target == GL_READ_FRAMEBUFFER) gl->read = framebuffer; if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER && target != GL_READ_FRAMEBUFFER) FAIL(GL_INVALID_ENUM); return JS_UNDEFINED; }
GL(bindRenderbuffer) { SELF; gl->renderbuffer = THING(1, ThingRenderbuffer); return JS_UNDEFINED; }
static JSValue storeRenderbuffer(JSContext *context, JSValueConst this, int count, JSValueConst *values, int hasSamples) {
    SELF;
    if (!gl->renderbuffer) FAIL(GL_INVALID_OPERATION);
    if (packedExtension(N(1 + hasSamples))) FAIL(GL_INVALID_ENUM);
    int format = gl->renderbuffer->format = N(1 + hasSamples);
    if (format == 0x8D48) format = GL_DEPTH_STENCIL;
    makePlane(gl, &gl->renderbuffer->plane, N(2 + hasSamples), N(3 + hasSamples), 1, hasSamples && N(1) > 1 ? 4 : 1, format, 0);
    return JS_UNDEFINED;
}
enum { AttachTexture, AttachLayer, AttachBuffer };
static JSValue attach(JSContext *context, JSValueConst this, int count, JSValueConst *values, int what) {
    SELF;
    GlFramebuffer *framebuffer = N(0) == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn;
    int where = N(1);
    Attachment attachment = { 0 };
    if (!framebuffer) FAIL(GL_INVALID_OPERATION);
    if (what == AttachBuffer) attachment.buffer = THING(3, ThingRenderbuffer);
    if (what == AttachTexture) { attachment.texture = THING(3, ThingTexture); attachment.face = faceFor(N(2)); attachment.level = N(4); }
    if (what == AttachLayer) { attachment.texture = THING(2, ThingTexture); attachment.level = N(3); attachment.layer = N(4); }
    if (attachment.level < 0 || attachment.level >= LEVELS || attachment.layer < 0) FAIL(GL_INVALID_VALUE);
    if (where >= GL_COLOR_ATTACHMENT0 && where < GL_COLOR_ATTACHMENT0 + COLORS) framebuffer->colors[where - GL_COLOR_ATTACHMENT0] = attachment;
    else if (where == GL_DEPTH_ATTACHMENT) framebuffer->depth = attachment;
    else if (where == GL_STENCIL_ATTACHMENT) framebuffer->stencil = attachment;
    else if (where == GL_DEPTH_STENCIL_ATTACHMENT) framebuffer->depth = framebuffer->stencil = attachment;
    else FAIL(GL_INVALID_ENUM);
    return JS_UNDEFINED;
}

// How many bits there are of red, green, blue, alpha, depth and stencil, and what they are.
static const struct { int format, kind; uint8_t bits[6]; } sizes[] = {
    { GL_RGBA, 0x8C17, { 8, 8, 8, 8 } }, { GL_RGB, 0x8C17, { 8, 8, 8 } }, { 0x8058, 0x8C17, { 8, 8, 8, 8 } }, { 0x8051, 0x8C17, { 8, 8, 8 } }, { 0x8229, 0x8C17, { 8 } }, { 0x822B, 0x8C17, { 8, 8 } }, { 0x8C43, 0x8C17, { 8, 8, 8, 8 } },
    { 0x8056, 0x8C17, { 4, 4, 4, 4 } }, { 0x8057, 0x8C17, { 5, 5, 5, 1 } }, { 0x8D62, 0x8C17, { 5, 6, 5 } }, { 0x8059, 0x8C17, { 10, 10, 10, 2 } }, { 0x906F, GL_UNSIGNED_INT, { 10, 10, 10, 2 } },
    { 0x881A, GL_FLOAT, { 16, 16, 16, 16 } }, { 0x822F, GL_FLOAT, { 16, 16 } }, { 0x822D, GL_FLOAT, { 16 } }, { 0x8814, GL_FLOAT, { 32, 32, 32, 32 } }, { 0x8230, GL_FLOAT, { 32, 32 } }, { 0x822E, GL_FLOAT, { 32 } }, { 0x8C3A, GL_FLOAT, { 11, 11, 10 } },
    { 0x8D7C, GL_UNSIGNED_INT, { 8, 8, 8, 8 } }, { 0x8D8E, GL_INT, { 8, 8, 8, 8 } }, { 0x8D76, GL_UNSIGNED_INT, { 16, 16, 16, 16 } }, { 0x8D88, GL_INT, { 16, 16, 16, 16 } }, { 0x8D70, GL_UNSIGNED_INT, { 32, 32, 32, 32 } }, { 0x8D82, GL_INT, { 32, 32, 32, 32 } },
    { 0x8238, GL_UNSIGNED_INT, { 8, 8 } }, { 0x8237, GL_INT, { 8, 8 } }, { 0x823A, GL_UNSIGNED_INT, { 16, 16 } }, { 0x8239, GL_INT, { 16, 16 } }, { 0x823C, GL_UNSIGNED_INT, { 32, 32 } }, { 0x823B, GL_INT, { 32, 32 } },
    { 0x8232, GL_UNSIGNED_INT, { 8 } }, { 0x8231, GL_INT, { 8 } }, { 0x8234, GL_UNSIGNED_INT, { 16 } }, { 0x8233, GL_INT, { 16 } }, { 0x8236, GL_UNSIGNED_INT, { 32 } }, { 0x8235, GL_INT, { 32 } },
    { 0x81A5, 0x8C17, { 0, 0, 0, 0, 16 } }, { 0x81A6, 0x8C17, { 0, 0, 0, 0, 24 } }, { GL_DEPTH_COMPONENT, 0x8C17, { 0, 0, 0, 0, 24 } }, { 0x8CAC, GL_FLOAT, { 0, 0, 0, 0, 32 } }, { 0x88F0, 0x8C17, { 0, 0, 0, 0, 24, 8 } }, { GL_DEPTH_STENCIL, 0x8C17, { 0, 0, 0, 0, 24, 8 } }, { 0x8CAD, GL_FLOAT, { 0, 0, 0, 0, 32, 8 } }, { 0x8D48, GL_UNSIGNED_INT, { 0, 0, 0, 0, 0, 8 } }
};
static int sizeRowOf(int format) { for (int row = 0; row < (int)(sizeof sizes / sizeof sizes[0]); row++) if (sizes[row].format == format) return row; return -1; }

GL(getRenderbufferParameter) {
    SELF;
    const GlRenderbuffer *buffer = gl->renderbuffer;
    if (N(0) != GL_RENDERBUFFER) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    if (!buffer) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
    int what = N(1), row = sizeRowOf(buffer->format);
    switch (what) {
    case 0x8D42: return JS_NewInt32(context, buffer->plane.width);
    case 0x8D43: return JS_NewInt32(context, buffer->plane.height);
    case 0x8D44: return JS_NewInt32(context, buffer->format);
    case 0x8CAB: return JS_NewInt32(context, buffer->plane.samples > 1 ? buffer->plane.samples : 0);
    }
    if (what < 0x8D50 || what > 0x8D55) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    return JS_NewInt32(context, row < 0 || !buffer->plane.data ? 0 : sizes[row].bits[what - 0x8D50]);
}

GL(getFramebufferAttachmentParameter) {
    SELF;
    int target = N(0), where = N(1), what = N(2), format = 0, kind = 0;
    const GlFramebuffer *framebuffer = target == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn;
    const Attachment *found = NULL;
    if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER && target != GL_READ_FRAMEBUFFER) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    if (!framebuffer) { // the canvas
        if (!gl->isSecond) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
        if (where != GL_BACK && where != 0x1801 && where != 0x1802) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
        if (where == GL_BACK) { format = gl->hasAlpha ? 0x8058 : 0x8051; kind = 0x8218; } else if (where == 0x1801 ? gl->hasDepth : gl->hasStencil) { format = gl->hasDepth && gl->hasStencil ? 0x88F0 : gl->hasDepth ? 0x81A6 : 0x8D48; kind = 0x8218; }
    } else {
        if (where >= GL_COLOR_ATTACHMENT0 && where < GL_COLOR_ATTACHMENT0 + COLORS) found = &framebuffer->colors[where - GL_COLOR_ATTACHMENT0];
        else if (where == GL_DEPTH_ATTACHMENT) found = &framebuffer->depth;
        else if (where == GL_STENCIL_ATTACHMENT) found = &framebuffer->stencil;
        else if (where == GL_DEPTH_STENCIL_ATTACHMENT) {
            found = &framebuffer->depth;
            if (found->texture != framebuffer->stencil.texture || found->buffer != framebuffer->stencil.buffer || what == 0x8211) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
        } else { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
        if (found->texture) { kind = 0x1702; format = found->texture->levels[found->face][found->level].format; } else if (found->buffer) { kind = GL_RENDERBUFFER; format = found->buffer->format; }
    }
    if (what == 0x8CD0) return JS_NewInt32(context, kind);
    if (!kind) { if (what == 0x8CD1) return JS_NULL; glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
    int row = sizeRowOf(format);
    if (what >= 0x8212 && what <= 0x8217) return JS_NewInt32(context, row < 0 ? 0 : sizes[row].bits[what - 0x8212]);
    switch (what) {
    case 0x8210: return JS_NewInt32(context, format == 0x8C43 || format == 0x8C41 ? 0x8C40 : GL_LINEAR);
    case 0x8211: return JS_NewInt32(context, where == GL_STENCIL_ATTACHMENT || where == 0x1802 ? GL_UNSIGNED_INT : row < 0 ? 0x8C17 : sizes[row].kind);
    case 0x8CD1: if (found) return objectOf(context, found->texture ? &found->texture->thing : &found->buffer->thing); break;
    case 0x8CD2: if (found && found->texture) return JS_NewInt32(context, found->level); break;
    case 0x8CD3: if (found && found->texture) return JS_NewInt32(context, found->texture->target == GL_TEXTURE_CUBE_MAP ? GL_CUBE_FACES + found->face : 0); break;
    case 0x8CD4: if (found && found->texture) return JS_NewInt32(context, found->layer); break;
    }
    glFail(gl, GL_INVALID_ENUM);
    return JS_NULL;
}
GL(getInternalformatParameter) { // which numbers of samples there may be
    SELF;
    int row = sizeRowOf(N(1));
    if (N(0) != GL_RENDERBUFFER || row < 0 || N(2) != 0x80A9) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    JSValue plain = JS_NewArray(context);
    if (sizes[row].bits[5] || (sizes[row].kind != GL_INT && sizes[row].kind != GL_UNSIGNED_INT)) JS_SetPropertyUint32(context, plain, 0, JS_NewInt32(context, 4));
    JSValue made = JS_NewTypedArray(context, 1, (JSValueConst *)&plain, JS_TYPED_ARRAY_INT32);
    JS_FreeValue(context, plain);
    return made;
}
GL(checkFramebufferStatus) { SELF; return JS_NewInt32(context, isComplete(N(0) == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn) ? 0x8CD5 : 0x8CD6); }
GL(drawBuffers) {
    SELF;
    Word list[COLORS];
    int length = count ? readNumbers(context, values[0], list, COLORS, KindWhole) : 0;
    if (!gl->drawn) { gl->ownDraw = length > 0 && list[0].i == GL_BACK; return JS_UNDEFINED; }
    for (int index = 0; index < COLORS; index++) gl->drawn->draws[index] = index < length && list[index].i >= GL_COLOR_ATTACHMENT0 && list[index].i < GL_COLOR_ATTACHMENT0 + COLORS ? list[index].i - GL_COLOR_ATTACHMENT0 : -1;
    return JS_UNDEFINED;
}
GL(readBuffer) { SELF; int from = N(0); if (!gl->read) gl->ownRead = from == GL_BACK; else gl->read->reads = from >= GL_COLOR_ATTACHMENT0 && from < GL_COLOR_ATTACHMENT0 + COLORS ? from - GL_COLOR_ATTACHMENT0 : -1; return JS_UNDEFINED; }
GL(blitFramebuffer) { SELF; int from[4], to[4]; for (int index = 0; index < 4; index++) { from[index] = N(index); to[index] = N(index + 4); } blitGl(gl, from, to, N(8), N(9) == GL_LINEAR); return JS_UNDEFINED; }
GL(readPixels) {
    SELF;
    int width = N(2), height = N(3), format = N(4), type = N(5);
    size_t length = 0;
    uint8_t *bytes;
    if (count > 6 && JS_IsNumber(values[6])) {
        double offset = realAt(context, count, values, 6);
        if (!gl->packBuffer || !(offset >= 0) || offset > (double)gl->packBuffer->length) FAIL(GL_INVALID_OPERATION);
        bytes = gl->packBuffer->bytes + (size_t)(uint32_t)offset;
        length = gl->packBuffer->length - (size_t)(uint32_t)offset;
    } else bytes = (uint8_t *)partOfView(context, count, values, 6, 7, &length);
    if (!bytes) FAIL(GL_INVALID_VALUE);
    if (!isComplete(gl->read)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    if (gl->packBuffer) gl->packBuffer->isSent = 0;
    writeTexels(gl, N(0), N(1), width, height, format, type, bytes, length);
    return JS_UNDEFINED;
}

// MARK: - Drawing

GL(clear) { SELF; clearGl(gl, N(0)); touchCanvas(gl->document, gl->canvas->image); return JS_UNDEFINED; }
static JSValue clearBuffer(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) { // which, number, its values
    SELF;
    Word words[4] = { { 0 } };
    if (!isComplete(gl->drawn)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    if (kind == KindTruth) { clearOne(gl, 0, NULL, F(2), N(3), 2); clearOne(gl, 0, NULL, 0, N(3), 4); return JS_UNDEFINED; }
    if (count > 2) readNumbers(context, values[2], words, 4, (enum BasicKind)kind);
    if (N(0) == 0x1800) { if (N(1) < 0 || N(1) >= COLORS) FAIL(GL_INVALID_VALUE); clearOne(gl, N(1), words, 0, 0, 1); }
    else if (N(0) == 0x1801) clearOne(gl, 0, NULL, words[0].f, 0, 2);
    else clearOne(gl, 0, NULL, 0, words[0].i, 4);
    touchCanvas(gl->document, gl->canvas->image);
    return JS_UNDEFINED;
}
static JSValue draw(JSContext *context, JSValueConst this, int count, JSValueConst *values, int kind) { // 1: by elements, 2: several copies, 4: from a range
    SELF;
    int more = kind & 4 ? 2 : 0;
    if (kind & 1) {
        double offset = realAt(context, count, values, 3 + more);
        if (!(offset >= 0) || offset > 2e9) FAIL(GL_INVALID_VALUE);
        drawGl(gl, N(0), 0, N(1 + more), N(2 + more), (size_t)(uint32_t)offset, kind & 2 ? N(4) : 1);
    } else drawGl(gl, N(0), N(1), N(2), 0, 0, kind & 2 ? N(3) : 1);
    if (!gl->drawn) touchCanvas(gl->document, gl->canvas->image);
    return JS_UNDEFINED;
}
static GlQuery **queryFor(Gl *gl, int target) { return target == 0x8C2F || target == 0x8D6A ? &gl->query : target == 0x8C88 ? &gl->countsWritten : NULL; }
GL(beginQuery) {
    SELF;
    GlQuery **place = queryFor(gl, N(0)), *query = THING(1, ThingQuery);
    if (!place) FAIL(GL_INVALID_ENUM);
    if (!query || *place || (query->target && query->target != N(0))) FAIL(GL_INVALID_OPERATION);
    query->target = N(0);
    query->passed = 0;
    *place = query;
    return JS_UNDEFINED;
}
GL(endQuery) { SELF; GlQuery **place = queryFor(gl, N(0)); if (!place) FAIL(GL_INVALID_ENUM); if (!*place || (*place)->target != N(0)) FAIL(GL_INVALID_OPERATION); *place = NULL; return JS_UNDEFINED; }
GL(getQuery) {
    SELF;
    GlQuery **place = queryFor(gl, N(0));
    if (!place || N(1) != 0x8865) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    return objectOf(context, *place && (*place)->target == N(0) ? &(*place)->thing : NULL);
}
GL(getQueryParameter) {
    SELF;
    const GlQuery *query = THING(0, ThingQuery);
    if (!query || !query->target || query == gl->query || query == gl->countsWritten) { glFail(gl, GL_INVALID_OPERATION); return JS_NULL; }
    if (N(1) == 0x8867) return JS_TRUE;
    if (N(1) != 0x8866) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    return JS_NewUint32(context, query->target == 0x8C88 ? query->passed : query->passed != 0);
}

// MARK: - What it can do

GL(getError) { SELF; int error = gl->error; gl->error = 0; return JS_NewInt32(context, error); }

static JSValue listOf(JSContext *context, const double *numbers, int count, int type) {
    JSValue list[12];
    for (int index = 0; index < count; index++) list[index] = JS_NewFloat64(context, numbers[index]);
    JSValue plain = JS_NewArrayFrom(context, count, list), made = JS_NewTypedArray(context, 1, (JSValueConst *)&plain, (JSTypedArrayEnum)type);
    JS_FreeValue(context, plain);
    return made;
}
static JSValue fourWholes(JSContext *context, const int *from) { double numbers[4]; for (int index = 0; index < 4; index++) numbers[index] = from[index]; return listOf(context, numbers, 4, JS_TYPED_ARRAY_INT32); }
static JSValue someFloats(JSContext *context, const float *from, int count) { double numbers[4]; for (int index = 0; index < count; index++) numbers[index] = from[index]; return listOf(context, numbers, count, JS_TYPED_ARRAY_FLOAT32); }

GL(getIndexedParameter) {
    SELF;
    int what = N(0), index = N(1), isTransform = what >= 0x8C84 && what <= 0x8C8F;
    if (what != 0x8C8F && what != 0x8C84 && what != 0x8C85 && (what < 0x8A28 || what > 0x8A2A)) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; }
    if (index < 0 || index >= (isTransform ? CAPTURES : UNIFORM_BINDINGS)) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    const GlPart *part = isTransform ? &gl->transform->parts[index] : &gl->uniformBindings[index];
    if (what == 0x8C8F || what == 0x8A28) return objectOf(context, (Thing *)part->buffer);
    return JS_NewInt64(context, (int64_t)(what == 0x8C84 || what == 0x8A29 ? part->offset : part->size));
}

GL(getParameter) {
    SELF;
    static const struct { int name, value; } fixed[] = {
        { 0x0D33, 8192 }, { 0x851C, 8192 }, { 0x84E8, 8192 }, { 0x8073, 2048 }, { 0x88FF, 2048 }, { 0x8869, ATTRIBUTES }, { 0x8872, 16 }, { 0x8B4C, 16 }, { 0x8B4D, 32 }, { 0x8DFB, 1024 }, { 0x8DFD, 1024 }, { 0x8DFC, 30 }, { 0x8B49, 4096 }, { 0x8B4A, 4096 }, { 0x8B4B, 120 }, { 0x9122, 128 }, { 0x9125, 124 },
        { 0x8824, COLORS }, { 0x8CDF, COLORS }, { 0x8D57, 4 }, { 0x8A2F, UNIFORM_BINDINGS }, { 0x8A2B, 12 }, { 0x8A2D, 12 }, { 0x8A2E, 24 }, { 0x8A30, 65536 }, { 0x8A34, 4 }, { 0x80E8, 1 << 24 }, { 0x80E9, 1 << 24 }, { 0x8D6B, 0x7FFFFFFF }, { 0x84FD, 2 }, { 0x9111, 0 }, { 0x8C80, 4 }, { 0x8C8A, CAPTURED_WORDS }, { 0x8C8B, CAPTURES }, { 0x8904, -8 }, { 0x8905, 7 },
        { 0xD52, 8 }, { 0xD53, 8 }, { 0xD54, 8 }, { 0xD50, 4 }, { 0x8B9A, GL_UNSIGNED_BYTE }, { 0x8B9B, GL_RGBA }, { 0x8A33, 200000 }, { 0x8A31, 200000 } };
    int what = N(0);
    for (size_t index = 0; index < sizeof fixed / sizeof fixed[0]; index++) if (fixed[index].name == what) return JS_NewInt32(context, fixed[index].value);
    const int *turned = switchFor(gl, what);
    if (turned) return JS_NewBool(context, *turned);
    const Stencil *front = &gl->stencil[0], *back = &gl->stencil[1];
    if (what >= 0x8825 && what < 0x8825 + COLORS) { // which color goes where
        int own = gl->drawn ? gl->drawn->draws[what - 0x8825] : -1;
        return JS_NewInt32(context, gl->drawn ? own < 0 ? 0 : GL_COLOR_ATTACHMENT0 + own : what == 0x8825 && gl->ownDraw ? GL_BACK : 0);
    }
    switch (what) {
    case 0xB21: return JS_NewFloat64(context, gl->lineWidth);
    case 0xB92: return JS_NewInt32(context, front->function);
    case 0xB93: return JS_NewUint32(context, (uint32_t)front->reads);
    case 0xB94: return JS_NewInt32(context, front->fails);
    case 0xB95: return JS_NewInt32(context, front->depthFails);
    case 0xB96: return JS_NewInt32(context, front->passes);
    case 0xB97: return JS_NewInt32(context, front->reference);
    case 0xB98: return JS_NewUint32(context, (uint32_t)front->writes);
    case 0x8800: return JS_NewInt32(context, back->function);
    case 0x8801: return JS_NewInt32(context, back->fails);
    case 0x8802: return JS_NewInt32(context, back->depthFails);
    case 0x8803: return JS_NewInt32(context, back->passes);
    case 0x8CA3: return JS_NewInt32(context, back->reference);
    case 0x8CA4: return JS_NewUint32(context, (uint32_t)back->reads);
    case 0x8CA5: return JS_NewUint32(context, (uint32_t)back->writes);
    case 0x8038: return JS_NewFloat64(context, gl->offsetFactor);
    case 0x2A00: return JS_NewFloat64(context, gl->offsetUnits);
    case 0xBD0: return JS_TRUE;
    case GL_SAMPLE_COVERAGE: return JS_FALSE;
    case 0x80AA: return JS_NewInt32(context, 1);
    case 0x80AB: return JS_FALSE;
    case 0x80A8: return JS_NewInt32(context, gl->color.samples > 1);
    case 0x8192: case 0x8B8B: return JS_NewInt32(context, 0x1100);
    case 0x9243: return JS_NewInt32(context, 0x9244);
    case 0xD02: return JS_NewInt32(context, gl->packRow);
    case 0xD03: return JS_NewInt32(context, gl->packSkip[1]);
    case 0xD04: return JS_NewInt32(context, gl->packSkip[0]);
    case 0xC02: return JS_NewInt32(context, gl->read ? gl->read->reads < 0 ? 0 : GL_COLOR_ATTACHMENT0 + gl->read->reads : gl->ownRead ? GL_BACK : 0);
    case 0x806A: return objectOf(context, (Thing *)gl->units[gl->unit].deep);
    case 0x8C1D: return objectOf(context, (Thing *)gl->units[gl->unit].layers);
    case 0x8919: return objectOf(context, (Thing *)gl->units[gl->unit].sampler);
    case 0x8A28: return objectOf(context, (Thing *)gl->uniformBuffer);
    case 0x88ED: return objectOf(context, (Thing *)gl->packBuffer);
    case 0x88EF: return objectOf(context, (Thing *)gl->unpackBuffer);
    case GL_COPY_READ_BUFFER: return objectOf(context, (Thing *)gl->copyRead);
    case GL_COPY_WRITE_BUFFER: return objectOf(context, (Thing *)gl->copyWrite);
    case 0x8C8F: return objectOf(context, (Thing *)gl->transformBuffer);
    case 0x8E25: return objectOf(context, gl->transform != gl->ownTransform ? &gl->transform->thing : NULL);
    case 0x8E23: return JS_NewBool(context, gl->transform->isPaused);
    case 0x8E24: return JS_NewBool(context, gl->transform->isActive);
    case 0x1F02: return JS_NewString(context, gl->isSecond ? "WebGL 2.0 (X51)" : "WebGL 1.0 (X51)");
    case 0x8B8C: return JS_NewString(context, gl->isSecond ? "WebGL GLSL ES 3.00 (X51)" : "WebGL GLSL ES 1.0 (X51)");
    case 0x1F00: case 0x9245: return JS_NewString(context, "X51");
    case 0x1F01: case 0x9246: return JS_NewString(context, "X51, on the processor");
    case 0xBA2: return fourWholes(context, gl->viewport);
    case 0xC10: return fourWholes(context, gl->scissor);
    case 0xD3A: return listOf(context, (double[]){ 8192, 8192 }, 2, JS_TYPED_ARRAY_INT32);
    case 0x846D: return listOf(context, (double[]){ 1, 1024 }, 2, JS_TYPED_ARRAY_FLOAT32);
    case 0x846E: return listOf(context, (double[]){ 1, 16 }, 2, JS_TYPED_ARRAY_FLOAT32);
    case 0xC22: return someFloats(context, gl->clearColor, 4);
    case 0x8005: return someFloats(context, gl->blendColor, 4);
    case 0xB70: return someFloats(context, gl->depthRange, 2);
    case 0xB73: return JS_NewFloat64(context, gl->clearDepth);
    case 0xB72: return JS_NewBool(context, gl->writesDepth);
    case 0xB74: return JS_NewInt32(context, gl->depthFunction);
    case 0xB45: return JS_NewInt32(context, gl->culled);
    case 0xB46: return JS_NewInt32(context, gl->front);
    case 0xB91: return JS_NewInt32(context, gl->clearStencil);
    case 0xC23: { JSValue list[4]; for (int index = 0; index < 4; index++) list[index] = JS_NewBool(context, gl->colorMask >> index & 1); return JS_NewArrayFrom(context, 4, list); }
    case 0x80C9: return JS_NewInt32(context, gl->blendFrom[0]);
    case 0x80C8: return JS_NewInt32(context, gl->blendTo[0]);
    case 0x80CB: return JS_NewInt32(context, gl->blendFrom[1]);
    case 0x80CA: return JS_NewInt32(context, gl->blendTo[1]);
    case 0x8009: return JS_NewInt32(context, gl->blendEquation[0]);
    case 0x883D: return JS_NewInt32(context, gl->blendEquation[1]);
    case 0x84E0: return JS_NewInt32(context, 0x84C0 + gl->unit);
    case 0xCF5: return JS_NewInt32(context, gl->unpackAlignment);
    case 0xD05: return JS_NewInt32(context, gl->packAlignment);
    case 0xCF2: return JS_NewInt32(context, gl->unpackRow);
    case 0x806E: return JS_NewInt32(context, gl->unpackHeight);
    case 0xCF3: return JS_NewInt32(context, gl->unpackSkip[1]);
    case 0xCF4: return JS_NewInt32(context, gl->unpackSkip[0]);
    case 0x806D: return JS_NewInt32(context, gl->unpackSkip[2]);
    case 0x9240: return JS_NewBool(context, gl->flips);
    case 0x9241: return JS_NewBool(context, gl->weakens);
    case 0x80A9: return JS_NewInt32(context, gl->color.samples > 1 ? gl->color.samples : 0);
    case 0xD55: return JS_NewInt32(context, gl->hasAlpha ? 8 : 0);
    case 0xD56: return JS_NewInt32(context, gl->hasDepth ? 24 : 0);
    case 0xD57: return JS_NewInt32(context, gl->hasStencil ? 8 : 0);
    case 0x8B8D: return objectOf(context, gl->program ? &gl->program->thing : NULL);
    case 0x8894: return objectOf(context, gl->arrayBuffer ? &gl->arrayBuffer->thing : NULL);
    case 0x8895: return objectOf(context, gl->arrays->elements ? &gl->arrays->elements->thing : NULL);
    case 0x8CA6: return objectOf(context, gl->drawn ? &gl->drawn->thing : NULL);
    case 0x8CAA: return objectOf(context, gl->read ? &gl->read->thing : NULL);
    case 0x8CA7: return objectOf(context, gl->renderbuffer ? &gl->renderbuffer->thing : NULL);
    case 0x85B5: return objectOf(context, gl->arrays != gl->ownArrays ? &gl->arrays->thing : NULL);
    case 0x8069: return objectOf(context, gl->units[gl->unit].flat ? &gl->units[gl->unit].flat->thing : NULL);
    case 0x8514: return objectOf(context, gl->units[gl->unit].cube ? &gl->units[gl->unit].cube->thing : NULL);
    case 0x86A3: { double formats[12]; int length = packedFormats(gl, formats); return listOf(context, formats, length, JS_TYPED_ARRAY_UINT32); }
    default: glFail(gl, GL_INVALID_ENUM); return JS_NULL;
    }
}
GL(getVertexAttrib) {
    SELF;
    int index = N(0);
    if (index < 0 || index >= ATTRIBUTES) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; }
    const GlArray *array = &gl->arrays->arrays[index];
    switch (N(1)) {
    case 0x8622: return JS_NewBool(context, array->isOn);
    case 0x8623: return JS_NewInt32(context, array->size);
    case 0x8624: return JS_NewInt32(context, array->stride);
    case 0x8625: return JS_NewInt32(context, array->type);
    case 0x886A: return JS_NewBool(context, array->isNormal);
    case 0x88FE: return JS_NewInt32(context, array->divisor);
    case 0x889F: return objectOf(context, array->buffer ? &array->buffer->thing : NULL);
    case 0x88FD: return JS_NewBool(context, array->isWhole);
    case 0x8626: {
        const Word *own = gl->fixed[index];
        double four[4];
        enum BasicKind kind = gl->fixedKinds[index];
        for (int part = 0; part < 4; part++) four[part] = kind == KindFloat ? (double)own[part].f : kind == KindWhole ? (double)own[part].i : (double)own[part].u;
        return listOf(context, four, 4, kind == KindFloat ? JS_TYPED_ARRAY_FLOAT32 : kind == KindWhole ? JS_TYPED_ARRAY_INT32 : JS_TYPED_ARRAY_UINT32);
    }
    default: glFail(gl, GL_INVALID_ENUM); return JS_NULL;
    }
}

GL(getVertexAttribOffset) { SELF; int index = N(0); if (index < 0 || index >= ATTRIBUTES) { glFail(gl, GL_INVALID_VALUE); return JS_NULL; } if (N(1) != 0x8645) { glFail(gl, GL_INVALID_ENUM); return JS_NULL; } return JS_NewInt64(context, (int64_t)gl->arrays->arrays[index].offset); }

#define MAKE(name, kind) JS_CFUNC_MAGIC_DEF(name, 1, makeThing, kind)
#define END(name, kind) JS_CFUNC_MAGIC_DEF(name, 1, endThingOf, kind)
#define IS(name, kind) JS_CFUNC_MAGIC_DEF(name, 1, isThing, kind)
#define SET(name, what) JS_CFUNC_MAGIC_DEF(name, 4, setState, what)
#define PLAIN(name) JS_CFUNC_DEF(#name, 1, name)
#define UNIFORMS(name, size, kind) JS_CFUNC_MAGIC_DEF("uniform" name, 2, setNumbers, GIVEN(size, 0, kind)), JS_CFUNC_MAGIC_DEF("uniform" name "v", 2, setNumbers, GIVEN(size, 1, kind))
#define MATRIX(name, columns, rows) JS_CFUNC_MAGIC_DEF("uniformMatrix" name "fv", 3, setMatrix, (columns) << 3 | (rows))
#define FIXED(name, size, isList, kind) JS_CFUNC_MAGIC_DEF("vertexAttrib" name, 2, fixAttribute, GIVEN(size, isList, kind))
static const JSCFunctionListEntry members[] = {
    MAKE("createBuffer", ThingBuffer), MAKE("createTexture", ThingTexture), MAKE("createRenderbuffer", ThingRenderbuffer), MAKE("createFramebuffer", ThingFramebuffer), MAKE("createShader", ThingShader), MAKE("createProgram", ThingProgram), MAKE("createVertexArray", ThingArrays), MAKE("createSampler", ThingSampler), MAKE("createQuery", ThingQuery), MAKE("fenceSync", ThingSync), MAKE("createTransformFeedback", ThingTransform),
    END("deleteBuffer", ThingBuffer), END("deleteTexture", ThingTexture), END("deleteRenderbuffer", ThingRenderbuffer), END("deleteFramebuffer", ThingFramebuffer), END("deleteShader", ThingShader), END("deleteProgram", ThingProgram), END("deleteVertexArray", ThingArrays), END("deleteSampler", ThingSampler), END("deleteQuery", ThingQuery), END("deleteSync", ThingSync), END("deleteTransformFeedback", ThingTransform),
    IS("isBuffer", ThingBuffer), IS("isTexture", ThingTexture), IS("isRenderbuffer", ThingRenderbuffer), IS("isFramebuffer", ThingFramebuffer), IS("isShader", ThingShader), IS("isProgram", ThingProgram), IS("isVertexArray", ThingArrays), IS("isSampler", ThingSampler), IS("isQuery", ThingQuery), IS("isSync", ThingSync), IS("isTransformFeedback", ThingTransform),
    JS_CFUNC_MAGIC_DEF("enable", 1, turn, 1), JS_CFUNC_MAGIC_DEF("disable", 1, turn, 0), PLAIN(isEnabled),
    SET("cullFace", SetCull), SET("frontFace", SetFront), SET("depthFunc", SetDepthFunction), SET("depthMask", SetDepthMask), SET("colorMask", SetColorMask), SET("clearColor", SetClearColor), SET("clearDepth", SetClearDepth), SET("clearStencil", SetClearStencil), SET("blendColor", SetBlendColor), SET("depthRange", SetDepthRange), SET("polygonOffset", SetOffset), SET("lineWidth", SetLine),
    SET("viewport", SetViewport), SET("scissor", SetScissor), SET("blendEquation", SetBlendEquation), SET("blendEquationSeparate", SetBlendEquations), SET("blendFunc", SetBlendFunction), SET("blendFuncSeparate", SetBlendFunctions), SET("stencilFunc", SetStencilFunction), SET("stencilFuncSeparate", SetStencilFunctionOf), SET("stencilMask", SetStencilMask), SET("stencilMaskSeparate", SetStencilMaskOf), SET("stencilOp", SetStencilChange), SET("stencilOpSeparate", SetStencilChangeOf),
    PLAIN(pixelStorei), PLAIN(bindBuffer), JS_CFUNC_MAGIC_DEF("bindBufferBase", 3, bindBufferPart, 0), JS_CFUNC_MAGIC_DEF("bindBufferRange", 5, bindBufferPart, 1), PLAIN(bufferData), PLAIN(bufferSubData), PLAIN(getBufferSubData), PLAIN(copyBufferSubData), PLAIN(getBufferParameter),
    PLAIN(bindTransformFeedback), PLAIN(beginTransformFeedback), PLAIN(endTransformFeedback), JS_CFUNC_MAGIC_DEF("pauseTransformFeedback", 0, pauseTransform, 1), JS_CFUNC_MAGIC_DEF("resumeTransformFeedback", 0, pauseTransform, 0), PLAIN(transformFeedbackVaryings), PLAIN(getTransformFeedbackVarying),
    PLAIN(bindVertexArray), JS_CFUNC_MAGIC_DEF("enableVertexAttribArray", 1, useAttribute, 1), JS_CFUNC_MAGIC_DEF("disableVertexAttribArray", 1, useAttribute, 0), JS_CFUNC_MAGIC_DEF("vertexAttribPointer", 6, pointAttribute, 0), JS_CFUNC_MAGIC_DEF("vertexAttribIPointer", 5, pointAttribute, 1), PLAIN(vertexAttribDivisor), PLAIN(getVertexAttrib), PLAIN(getVertexAttribOffset),
    FIXED("1f", 1, 0, KindFloat), FIXED("2f", 2, 0, KindFloat), FIXED("3f", 3, 0, KindFloat), FIXED("4f", 4, 0, KindFloat), FIXED("1fv", 1, 1, KindFloat), FIXED("2fv", 2, 1, KindFloat), FIXED("3fv", 3, 1, KindFloat), FIXED("4fv", 4, 1, KindFloat), FIXED("I4i", 4, 0, KindWhole), FIXED("I4iv", 4, 1, KindWhole), FIXED("I4ui", 4, 0, KindUnsigned), FIXED("I4uiv", 4, 1, KindUnsigned),
    PLAIN(shaderSource), PLAIN(compileShader), PLAIN(getShaderParameter), PLAIN(getShaderInfoLog), PLAIN(getShaderSource), PLAIN(attachShader), PLAIN(detachShader), PLAIN(getAttachedShaders), PLAIN(linkProgram), JS_CFUNC_DEF("validateProgram", 1, isEnabled), PLAIN(useProgram), PLAIN(getProgramInfoLog), PLAIN(getProgramParameter), PLAIN(bindAttribLocation), PLAIN(getAttribLocation),
    PLAIN(getActiveAttrib), PLAIN(getActiveUniform), PLAIN(getUniformLocation), PLAIN(getUniform), PLAIN(getUniformBlockIndex), PLAIN(uniformBlockBinding), PLAIN(getActiveUniformBlockName), PLAIN(getActiveUniformBlockParameter), PLAIN(getActiveUniforms), PLAIN(getFragDataLocation),
    UNIFORMS("1f", 1, KindFloat), UNIFORMS("2f", 2, KindFloat), UNIFORMS("3f", 3, KindFloat), UNIFORMS("4f", 4, KindFloat), UNIFORMS("1i", 1, KindWhole), UNIFORMS("2i", 2, KindWhole), UNIFORMS("3i", 3, KindWhole), UNIFORMS("4i", 4, KindWhole), UNIFORMS("1ui", 1, KindUnsigned), UNIFORMS("2ui", 2, KindUnsigned), UNIFORMS("3ui", 3, KindUnsigned), UNIFORMS("4ui", 4, KindUnsigned),
    MATRIX("2", 2, 2), MATRIX("3", 3, 3), MATRIX("4", 4, 4), MATRIX("2x3", 2, 3), MATRIX("3x2", 3, 2), MATRIX("2x4", 2, 4), MATRIX("4x2", 4, 2), MATRIX("3x4", 3, 4), MATRIX("4x3", 4, 3),
    PLAIN(activeTexture), PLAIN(bindTexture), PLAIN(bindSampler), JS_CFUNC_MAGIC_DEF("texParameteri", 3, changeTexture, 0), JS_CFUNC_MAGIC_DEF("texParameterf", 3, changeTexture, 0), JS_CFUNC_MAGIC_DEF("samplerParameteri", 3, changeTexture, 1), JS_CFUNC_MAGIC_DEF("samplerParameterf", 3, changeTexture, 1), JS_CFUNC_MAGIC_DEF("getTexParameter", 2, tellLooking, 0), JS_CFUNC_MAGIC_DEF("getSamplerParameter", 2, tellLooking, 1), PLAIN(texImage), PLAIN(texSubImage),
    PLAIN(allowPacked), PLAIN(packedImage), PLAIN(packedPart), JS_CFUNC_MAGIC_DEF("texStorage2D", 5, texStorage, 0), JS_CFUNC_MAGIC_DEF("texStorage3D", 6, texStorage, 1), PLAIN(generateMipmap), JS_CFUNC_MAGIC_DEF("copyTexImage2D", 8, copyToTexture, 0), JS_CFUNC_MAGIC_DEF("copyTexSubImage2D", 8, copyToTexture, 1), JS_CFUNC_MAGIC_DEF("copyTexSubImage3D", 9, copyToTexture, 2),
    PLAIN(bindFramebuffer), PLAIN(bindRenderbuffer), JS_CFUNC_MAGIC_DEF("renderbufferStorage", 4, storeRenderbuffer, 0), JS_CFUNC_MAGIC_DEF("renderbufferStorageMultisample", 5, storeRenderbuffer, 1), JS_CFUNC_MAGIC_DEF("framebufferTexture2D", 5, attach, AttachTexture), JS_CFUNC_MAGIC_DEF("framebufferTextureLayer", 5, attach, AttachLayer), JS_CFUNC_MAGIC_DEF("framebufferRenderbuffer", 4, attach, AttachBuffer),
    PLAIN(checkFramebufferStatus), PLAIN(getFramebufferAttachmentParameter), PLAIN(getRenderbufferParameter), PLAIN(getInternalformatParameter), PLAIN(drawBuffers), PLAIN(readBuffer), PLAIN(blitFramebuffer), PLAIN(readPixels), PLAIN(clear), JS_CFUNC_MAGIC_DEF("clearBufferfv", 3, clearBuffer, KindFloat), JS_CFUNC_MAGIC_DEF("clearBufferiv", 3, clearBuffer, KindWhole), JS_CFUNC_MAGIC_DEF("clearBufferuiv", 3, clearBuffer, KindUnsigned), JS_CFUNC_MAGIC_DEF("clearBufferfi", 4, clearBuffer, KindTruth),
    JS_CFUNC_MAGIC_DEF("drawArrays", 3, draw, 0), JS_CFUNC_MAGIC_DEF("drawElements", 4, draw, 1), JS_CFUNC_MAGIC_DEF("drawArraysInstanced", 4, draw, 2), JS_CFUNC_MAGIC_DEF("drawElementsInstanced", 5, draw, 3), JS_CFUNC_MAGIC_DEF("drawRangeElements", 6, draw, 5), PLAIN(beginQuery), PLAIN(endQuery), PLAIN(getQuery), PLAIN(getQueryParameter), PLAIN(getError), PLAIN(getParameter), PLAIN(getIndexedParameter)
};

// The canvas, what the context is made of, whether it is WebGL 2, and as numbers: alpha, depth, stencil, antialias, premultipliedAlpha, preserveDrawingBuffer.
static JSValue makeContext(JSContext *context, JSValueConst this, int count, JSValueConst *values) {
    Node *node = nodeOfValue(context, values[0]);
    Image *image = node ? imageOf(documentOf(context), node) : NULL;
    if (count < 9 || isSlowComputer(context) || !image || !image->canvas || (image->board && image->board->gl)) return JS_NULL;
    if (!image->board) { image->board = calloc(1, sizeof *image->board); if (!image->board) return JS_NULL; emptyBoard(image); }
    if (!openCanvas(image)) return JS_NULL;
    Gl *gl = makeGl(documentOf(context), node, JS_ToBool(context, values[2]) > 0);
    if (!gl) return JS_NULL;
    int *const places[] = { &gl->hasAlpha, &gl->hasDepth, &gl->hasStencil, &gl->isSmooth, &gl->isWeakened, &gl->isKept };
    for (int index = 0; index < 6; index++) *places[index] = JS_ToBool(context, values[index + 3]) > 0;
    sizeGl(gl);
    if (!gl->color.data || (gl->hasDepth && !gl->depth.data)) { freeGl(gl); return JS_NULL; }
    JSValue object = JS_NewObjectProtoClass(context, values[1], boardsOf(context)->contextClass);
    if (JS_IsException(object)) { freeGl(gl); return object; }
    JS_SetOpaque(object, gl);
    image->board->gl = gl;
    return object;
}
static JSValue setKinds(JSContext *context, JSValueConst this, int count, JSValueConst *values) { JS_FreeValue(context, boardsOf(context)->kinds); boardsOf(context)->kinds = JS_DupValue(context, values[0]); return JS_UNDEFINED; }

void addGl(JSContext *context, JSValue native) {
    static const JSCFunctionListEntry own[] = { JS_CFUNC_DEF("makeGl", 9, makeContext), JS_CFUNC_DEF("setGlKinds", 1, setKinds) };
    Boards *boards = boardsOf(context);
    JSRuntime *runtime = JS_GetRuntime(context);
    boards->kinds = JS_UNDEFINED;
    JS_NewClassID(runtime, &boards->contextClass);
    JS_NewClassID(runtime, &boards->thingClass);
    JS_NewClass(runtime, boards->contextClass, &(JSClassDef){ .class_name = "WebGLContext" });
    JS_NewClass(runtime, boards->thingClass, &(JSClassDef){ .class_name = "WebGLObject", .finalizer = endThing });
    JSValue all = JS_NewObject(context);
    JS_SetPropertyFunctionList(context, all, members, sizeof members / sizeof *members);
    JS_SetPropertyStr(context, native, "gl", all);
    JS_SetPropertyFunctionList(context, native, own, 2);
}
